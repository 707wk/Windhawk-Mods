// ==WindhawkMod==
// @id              folder-open-cli
// @name            命令行打开文件夹：导流为新标签
// @description     把“explorer.exe <文件夹>”命令行打开文件夹的请求改写为 shell 打开，交由 QTTabBar 捕获为新标签（例如桌面右键“打开桌面文件夹”）；带开关（/select、/e 等）的用法不受影响。
// @version         1.0
// @author          wk950
// @include         *
// @exclude         conhost.exe
// @exclude         backgroundTaskHost.exe
// @exclude         LockApp.exe
// @exclude         SearchHost.exe
// @exclude         ShellExperienceHost.exe
// @exclude         StartMenuExperienceHost.exe
// @exclude         msedgewebview2.exe
// @exclude         windhawk.exe
// @exclude         windhawk-ui.exe
// @exclude         VSCodium.exe
// @compilerOptions -lshell32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# 命令行打开文件夹：导流为新标签

某些入口（如桌面右键菜单“打开桌面文件夹”）通过 `explorer.exe "<文件夹>"`
命令行方式打开文件夹。这种启动绕过 shell、直接弹出独立窗口，QTTabBar 的
捕获机制（基于 shell 请求）对其无能为力。

本 mod 拦截 `CreateProcessW/A`：识别到“explorer.exe + 单个文件夹绝对路径”
的请求时，改写为对文件夹发起 shell 打开（与桌面双击文件夹同路径，可被
QTTabBar 捕获为新标签），并用一个瞬退的占位进程合法回答调用方；任何一步
失败都回退为原生行为。

## 放行（不处理）的情况

- 带开关的命令行（/select、/e、/n 等）；
- 多参数、相对路径、非文件夹路径；
- 目标程序不是 explorer.exe。

## 覆盖范围

注入所有进程（`*`；排除 Windhawk 自身与系统壳进程，见文件头部），因此任何
软件用命令行方式打开文件夹都会被导流为标签。若某个软件不希望被处理（或
出现兼容问题），在头部加一行排除即可：

    // @exclude foo.exe
*/
// ==/WindhawkModReadme==

#include <windows.h>
#include <shellapi.h>
#include <strsafe.h>

#include <string>

// ---------------------------------------------------------------------------
// 日志（输出到 Windhawk 日志；不产生任何文件）
// ---------------------------------------------------------------------------

static void LogF(const WCHAR* fmt, ...) {
    WCHAR buf[2048];
    va_list args;
    va_start(args, fmt);
    StringCchVPrintfW(buf, ARRAYSIZE(buf), fmt, args);
    va_end(args);
    Wh_Log(L"%s", buf);
}

// ---------------------------------------------------------------------------
// 识别“explorer.exe + 单个文件夹绝对路径”的命令行
// ---------------------------------------------------------------------------

static bool IsWsCh(WCHAR c) { return c == L' ' || c == L'\t'; }

// 从命令行提取第一个 token（支持引号）；其余部分（已去前导空白）返回为 rest。
static bool StripFirstToken(const std::wstring& line, std::wstring& first,
                            std::wstring& rest) {
    size_t i = 0;
    while (i < line.size() && IsWsCh(line[i]))
        i++;
    if (i >= line.size())
        return false;
    if (line[i] == L'"') {
        size_t e = line.find(L'"', i + 1);
        if (e == std::wstring::npos)
            return false;
        first = line.substr(i + 1, e - i - 1);
        rest = line.substr(e + 1);
    } else {
        size_t e = i;
        while (e < line.size() && !IsWsCh(line[e]))
            e++;
        first = line.substr(i, e - i);
        rest = line.substr(e);
    }
    size_t j = 0;
    while (j < rest.size() && IsWsCh(rest[j]))
        j++;
    rest = rest.substr(j);
    return true;
}

static bool IsExplorerExeName(LPCWSTR path) {
    if (!path || !path[0])
        return false;
    const WCHAR* base = path;
    for (const WCHAR* p = path; *p; p++) {
        if (*p == L'\\' || *p == L'/')
            base = p + 1;
    }
    return _wcsicmp(base, L"explorer.exe") == 0;
}

// 参数部分必须是“单个绝对文件夹路径”：
//   "C:\path"   或   C:\path（无空格）
// 带开关（/select、/e、/n …）、多参数、相对路径、非目录的一律放行。
static bool ExtractSingleFolderPath(const std::wstring& params,
                                    std::wstring& folder) {
    if (params.empty())
        return false;
    if (params[0] == L'"') {
        size_t e = params.find(L'"', 1);
        if (e == std::wstring::npos)
            return false;
        folder = params.substr(1, e - 1);
        for (size_t i = e + 1; i < params.size(); i++) {
            if (!IsWsCh(params[i]))
                return false;
        }
    } else {
        if (params.find_first_of(L" \t") != std::wstring::npos)
            return false;
        if (params[0] == L'/' || params[0] == L'-')
            return false;
        folder = params;
    }
    while (folder.size() > 3 &&
           (folder.back() == L'\\' || folder.back() == L'/'))
        folder.pop_back();
    // 只处理绝对路径（C:\… 或 \\server\share\…），避免相对路径误判。
    bool absolute = (folder.size() >= 3 && folder[1] == L':' &&
                     (folder[2] == L'\\' || folder[2] == L'/')) ||
                    (folder.size() >= 2 && folder[0] == L'\\' &&
                     folder[1] == L'\\');
    if (!absolute)
        return false;
    DWORD attr = GetFileAttributesW(folder.c_str());
    return attr != INVALID_FILE_ATTRIBUTES &&
           (attr & FILE_ATTRIBUTE_DIRECTORY);
}

// 识别“explorer.exe + 单个文件夹路径”的启动请求。
static bool TryParseExplorerFolderCommand(LPCWSTR app, LPCWSTR cmdline,
                                          std::wstring& folder) {
    folder.clear();
    std::wstring params;
    if (app && app[0]) {
        if (!IsExplorerExeName(app))
            return false;
        // cmdline 的第一 token 通常也是 exe 名，剥掉；若没有（非常规），
        // 则把整个 cmdline 当作参数。
        if (cmdline && cmdline[0]) {
            std::wstring first, rest;
            if (StripFirstToken(cmdline, first, rest) && !rest.empty())
                params = rest;
            else
                params = cmdline;
        }
    } else {
        if (!cmdline || !cmdline[0])
            return false;
        std::wstring first, rest;
        if (!StripFirstToken(cmdline, first, rest))
            return false;
        if (!IsExplorerExeName(first.c_str()))
            return false;
        params = rest;
    }
    return ExtractSingleFolderPath(params, folder);
}

// ---------------------------------------------------------------------------
// CreateProcess 拦截与导流
// ---------------------------------------------------------------------------

using CreateProcessW_t = BOOL(WINAPI*)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES,
                                       LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                       LPVOID, LPCWSTR, LPSTARTUPINFOW,
                                       LPPROCESS_INFORMATION);
static CreateProcessW_t CreateProcessW_Original = nullptr;
static thread_local bool g_inCreateRedirect = false;

// 防抖闸（防极端的重定向回环：同一路径 2 秒内只重定向一次，其余放行原生）。
static LONG HashPathForDebounce(const std::wstring& s) {
    ULONG h = 2166136261u;
    for (WCHAR c : s) {
        h ^= (ULONG)c;
        h *= 16777619u;
    }
    return (LONG)h;
}

static volatile LONG g_lastRedirectHash = 0;
static volatile LONG g_lastRedirectTick = 0;

static bool IsRedirectDebounced(const std::wstring& folder) {
    LONG h = HashPathForDebounce(folder);
    DWORD now = GetTickCount();
    return h == g_lastRedirectHash &&
           now - (DWORD)g_lastRedirectTick < 2000;
}

static void MarkRedirected(const std::wstring& folder) {
    g_lastRedirectHash = HashPathForDebounce(folder);
    g_lastRedirectTick = (LONG)GetTickCount();
}

// 导流：对目标文件夹发起 shell 打开（与“桌面双击文件夹”同路径，可被
// QTTabBar 捕获为新标签），并用一个瞬退的占位进程合法回答调用方。
static BOOL PerformCreateRedirect(const std::wstring& folder,
                                  LPPROCESS_INFORMATION pi) {
    g_inCreateRedirect = true;
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = folder.c_str();
    sei.nShow = SW_SHOWNORMAL;
    BOOL opened = ::ShellExecuteExW(&sei);
    BOOL result = FALSE;
    if (opened) {
        LogF(L"CPS redirect \"%s\" -> shell open", folder.c_str());
        WCHAR sysdir[MAX_PATH] = L"";
        WCHAR cmdpath[MAX_PATH + 16] = L"";
        WCHAR placeholder[MAX_PATH + 32] = L"";
        GetSystemDirectoryW(sysdir, ARRAYSIZE(sysdir));
        StringCchPrintfW(cmdpath, ARRAYSIZE(cmdpath), L"%s\\cmd.exe", sysdir);
        StringCchPrintfW(placeholder, ARRAYSIZE(placeholder), L"\"%s\" /c exit",
                         cmdpath);
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        result = CreateProcessW_Original(cmdpath, placeholder, nullptr,
                                         nullptr, FALSE, CREATE_NO_WINDOW,
                                         nullptr, nullptr, &si, pi);
        if (!result)
            LogF(L"CPS placeholder failed (%lu)", GetLastError());
    } else {
        LogF(L"CPS shell open failed (err=%lu)", GetLastError());
    }
    g_inCreateRedirect = false;
    return result;
}

static BOOL WINAPI CreateProcessW_Hook(LPCWSTR app, LPWSTR cmdline,
                                       LPSECURITY_ATTRIBUTES saProcess,
                                       LPSECURITY_ATTRIBUTES saThread,
                                       BOOL inherit, DWORD flags, LPVOID env,
                                       LPCWSTR cwd, LPSTARTUPINFOW si,
                                       LPPROCESS_INFORMATION pi) {
    if (!g_inCreateRedirect) {
        std::wstring folder;
        if (TryParseExplorerFolderCommand(app, cmdline, folder)) {
            if (IsRedirectDebounced(folder)) {
                LogF(L"CPS debounce \"%s\"", folder.c_str());
            } else if (PerformCreateRedirect(folder, pi)) {
                MarkRedirected(folder);
                return TRUE;
            }
        }
    }
    return CreateProcessW_Original(app, cmdline, saProcess, saThread, inherit,
                                   flags, env, cwd, si, pi);
}

using CreateProcessA_t = BOOL(WINAPI*)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES,
                                       LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                       LPVOID, LPCSTR, LPSTARTUPINFOA,
                                       LPPROCESS_INFORMATION);
static CreateProcessA_t CreateProcessA_Original = nullptr;

static BOOL WINAPI CreateProcessA_Hook(LPCSTR app, LPSTR cmdline,
                                       LPSECURITY_ATTRIBUTES saProcess,
                                       LPSECURITY_ATTRIBUTES saThread,
                                       BOOL inherit, DWORD flags, LPVOID env,
                                       LPCSTR cwd, LPSTARTUPINFOA si,
                                       LPPROCESS_INFORMATION pi) {
    if (!g_inCreateRedirect) {
        std::wstring wapp, wcmd, folder;
        if (app && app[0]) {
            int n = MultiByteToWideChar(CP_ACP, 0, app, -1, nullptr, 0);
            if (n > 1) {
                wapp.resize(n - 1);
                MultiByteToWideChar(CP_ACP, 0, app, -1, &wapp[0], n);
            }
        }
        if (cmdline && cmdline[0]) {
            int n = MultiByteToWideChar(CP_ACP, 0, cmdline, -1, nullptr, 0);
            if (n > 1) {
                wcmd.resize(n - 1);
                MultiByteToWideChar(CP_ACP, 0, cmdline, -1, &wcmd[0], n);
            }
        }
        if (TryParseExplorerFolderCommand(
                wapp.empty() ? nullptr : wapp.c_str(),
                wcmd.empty() ? nullptr : wcmd.c_str(), folder)) {
            if (IsRedirectDebounced(folder)) {
                LogF(L"CPS debounce \"%s\"", folder.c_str());
            } else if (PerformCreateRedirect(folder, pi)) {
                MarkRedirected(folder);
                return TRUE;
            }
        }
    }
    return CreateProcessA_Original(app, cmdline, saProcess, saThread, inherit,
                                   flags, env, cwd, si, pi);
}

// ---------------------------------------------------------------------------
// 初始化
// ---------------------------------------------------------------------------

BOOL Wh_ModInit() {
    LogF(L"=== folder-open-cli v1.0 init ===");

    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    bool cpOk = false;
    if (kernel32) {
        if (void* p = (void*)GetProcAddress(kernel32, "CreateProcessW")) {
            cpOk = !!Wh_SetFunctionHook(p, (void*)CreateProcessW_Hook,
                                        (void**)&CreateProcessW_Original);
            LogF(L"hook kernel32!CreateProcessW: %s",
                 cpOk ? L"ok" : L"FAILED");
        }
        if (void* p = (void*)GetProcAddress(kernel32, "CreateProcessA")) {
            bool okA = !!Wh_SetFunctionHook(p, (void*)CreateProcessA_Hook,
                                            (void**)&CreateProcessA_Original);
            LogF(L"hook kernel32!CreateProcessA: %s",
                 okA ? L"ok" : L"FAILED");
        }
    }
    return cpOk ? TRUE : FALSE;
}

void Wh_ModUninit() {
    LogF(L"=== folder-open-cli uninit ===");
}
