// ==WindhawkMod==
// @id              sanitize-save-dialog-filename
// @name            保存对话框文件名清理
// @description     在 "保存 / 另存为" 对话框中按当前目录解析路径, 自动把文件名中的非法字符替换为空格并合并连续空格.
// @version         1.1
// @author          wk950
// @include         *
// @compilerOptions -luser32 -lcomdlg32 -lole32 -lshell32 -luuid
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# 保存对话框文件名清理

在 "保存 / 另存为" 对话框中自动解析路径, 把文件名中的非法字符替换为空格, 并把连续空格合并为一个, 让保存不再弹出 "文件名不能包含下列任何字符" 的错误提示.

行为：

- 打字时 `< > " | * ?` 会被替换为一个空格 (它们在路径的任何位置都非法); `\`, `/`, `:` 正常输入, 因此仍可输入完整路径 (如 `C:\Users\me\file.txt`).
- 粘贴与点击 "保存" 时会先判断文本是不是文件路径: 盘符 (`C:...`), UNC (`\\server\share` 或 `//server/share`), 根路径 (`\...` 或 `/...`), 以及 `.\` 或 `..\` 开头或含 `\` 的相对路径都算路径.
- 对盘符绝对路径和 UNC, 从根开始逐层检查目录: 已存在的目录保留, 第一个不存在 (或不是目录) 的组件开始, 剩余内容整体作为文件名. 所以 `C:\Users\me\Fate/Grand Order.txt` 在 `Fate` 不存在时会变成 `C:\Users\me\Fate Grand Order.txt`; 如果 `Fate` 目录存在, `/` 会作为目录分隔符保留.
- 文件名部分中的非法字符会被替换为空格, 包括被整体当作文件名一部分的 `/` 和 `\`; 连续空格只保留一个, 首尾空格会被去掉. 绝对路径的目录部分支持 `\` 和 `/` 两种输入; 需要清理时, 保留下来的目录前缀统一输出为 `\`.
- 相对路径会以对话框当前目录为基准做同样的逐层判断; 纯文件名直接按文件名清理. 当前目录通过 shell view 获取, 如果当前目录是虚拟文件夹或拿不到路径, 退回按最后一个分隔符拆分.
- 例如在 `C:\Users\wk950\Desktop` 下粘贴 `新建文件夹\q?weqwe.txt`: `新建文件夹` 存在时 -> `新建文件夹\q weqwe.txt`; 不存在时 -> `新建文件夹 q weqwe.txt`.
- 例如 `C:\Users\wk950\Desktop\Fate/ww/\<>':qweqwe.txt` 在 `C:\Users\wk950\Desktop\Fate` 不存在时 -> `C:\Users\wk950\Desktop\Fate ww ' qweqwe.txt`; `Rust/C++` -> `Rust C++`; `ww/<>':qweqwe.txt` -> `ww ' qweqwe.txt`.
- 从资源管理器复制的带引号路径会自动去掉引号; 盘符前缀 (`C:\` 或 `C:name`) 原样保留.

“打开”对话框完全不受影响。

更新记录:

- 1.1: 非法字符由删除改为替换为空格并合并连续空格; 绝对路径和相对路径都按目录是否存在逐层拆分; 移除非法字符提示气泡.

适用范围：适用于几乎所有 Win32 程序使用的标准“保存 / 另存为”对话框（传统的 `GetSaveFileName` API 与 `IFileSaveDialog` COM 接口均支持）；程序自行绘制的文件选择器不受影响。
*/
// ==/WindhawkModReadme==

#include <windhawk_api.h>

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>
#include <vector>
#include <cstdarg>
#include <cstdio>

namespace whsd {

// ---------------------------------------------------------------------------
// 日志
// ---------------------------------------------------------------------------
typedef void (*LogFn)(const wchar_t*);
inline LogFn g_log = nullptr;

inline void Log(const wchar_t* msg) {
    if (g_log) g_log(msg);
}

inline void LogF(const wchar_t* fmt, ...) {
    if (!g_log) return;
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, 1024, fmt, ap);
    va_end(ap);
    buf[1023] = 0;
    g_log(buf);
}

// ---------------------------------------------------------------------------
// 对话框类型与线程待处理标记（由 API 包装函数设置）
// ---------------------------------------------------------------------------
enum class Kind : int {
    Unknown = 0,
    Save = 1,
    Open = 2,
};

inline DWORD g_tlsIndex = TLS_OUT_OF_INDEXES;

inline void SetPendingKind(Kind k) {
    if (g_tlsIndex == TLS_OUT_OF_INDEXES) return;
    ULONGLONG v = ((ULONGLONG)GetTickCount64() << 2) | (ULONGLONG)k;
    TlsSetValue(g_tlsIndex, (LPVOID)v);
}

inline void ClearPendingKind() {
    if (g_tlsIndex == TLS_OUT_OF_INDEXES) return;
    TlsSetValue(g_tlsIndex, nullptr);
}

inline Kind PeekPendingKind() {
    if (g_tlsIndex == TLS_OUT_OF_INDEXES) return Kind::Unknown;
    ULONGLONG v = (ULONGLONG)TlsGetValue(g_tlsIndex);
    if (!v) return Kind::Unknown;
    Kind k = (Kind)(v & 3);
    ULONGLONG tick = v >> 2;
    if (GetTickCount64() - tick > 3000) {  // stale marker
        TlsSetValue(g_tlsIndex, nullptr);
        return Kind::Unknown;
    }
    if (k != Kind::Save && k != Kind::Open) return Kind::Unknown;
    return k;
}

// ---------------------------------------------------------------------------
// 逐字符策略
// ---------------------------------------------------------------------------
inline bool IsCommonIllegalChar(wchar_t c) {
    return c == L'<' || c == L'>' || c == L'"' || c == L'|';
}

// 输入过程中会被替换为空格并拦截的字符. 控制字符*不*会被拦截
// (它们携带 Enter / Tab / Backspace 等导航输入). 这些字符
// 在任何路径组成部分中都是非法的, 因此替换为空格是安全的.
inline bool IsForbiddenKeystroke(wchar_t c) {
    if (c < 32) return false;
    return IsCommonIllegalChar(c) || c == L'*' || c == L'?';
}

enum class PathKind {
    None,
    Backslash,
    ForwardSlash,
};

// 判断粘贴文本是否是一条文件路径, 以及路径使用的分隔符风格.
// 盘符、UNC、根相对、含 '\' 的相对路径都算路径.
inline PathKind DetectPathKind(const std::wstring& s) {
    if (s.empty()) return PathKind::None;
    if (s.size() >= 2 && s[0] == L'\\' && s[1] == L'\\') return PathKind::Backslash;
    if (s.size() >= 2 && s[0] == L'/' && s[1] == L'/') return PathKind::ForwardSlash;
    if (s.size() >= 2 &&
        ((s[0] >= L'a' && s[0] <= L'z') || (s[0] >= L'A' && s[0] <= L'Z')) &&
        s[1] == L':') {
        if (s.size() >= 3 && s[2] == L'/') return PathKind::ForwardSlash;
        return PathKind::Backslash;  // 含 C:name 这类盘符相对路径
    }
    if (s[0] == L'\\') return PathKind::Backslash;
    if (s[0] == L'/') return PathKind::ForwardSlash;
    if (s.find(L'\\') != std::wstring::npos) return PathKind::Backslash;
    if (s.rfind(L"./", 0) == 0 || s.rfind(L"../", 0) == 0) return PathKind::ForwardSlash;
    return PathKind::None;
}

inline bool IsDrivePrefix(const std::wstring& s) {
    return s.size() >= 2 &&
           ((s[0] >= L'a' && s[0] <= L'z') || (s[0] >= L'A' && s[0] <= L'Z')) &&
           s[1] == L':';
}

inline bool IsAsciiAlpha(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

// 把目录前缀里的两种斜杠统一成 sep, 并合并连续分隔符.
// 开头的 UNC 双分隔符 (\\ 或 //) 会保留.
inline void NormalizeSeparators(std::wstring& s, wchar_t sep) {
    std::wstring out;
    out.reserve(s.size());
    bool prevSep = false;
    for (size_t i = 0; i < s.size(); i++) {
        wchar_t c = s[i];
        if (c == L'/' || c == L'\\') {
            c = sep;
            if (prevSep && !(out.size() == 1 && out[0] == sep)) continue;
            prevSep = true;
        } else {
            prevSep = false;
        }
        out += c;
    }
    s.swap(out);
}

// 把文件名中的非法字符替换为空格, 合并连续空格并去掉首尾空格.
// allowedSep 是允许保留的路径分隔符; 传 0 表示两种斜杠都替换.
inline std::wstring SanitizeFilename(const std::wstring& name, wchar_t allowedSep) {
    std::wstring clean;
    clean.reserve(name.size());
    bool prevSpace = false;
    for (size_t i = 0; i < name.size(); i++) {
        wchar_t c = name[i];
        if (c < 32 || c == 127 ||
            IsCommonIllegalChar(c) || c == L'*' || c == L'?' || c == L':' ||
            (c == L'/' && allowedSep != L'/') ||
            (c == L'\\' && allowedSep != L'\\')) {
            c = L' ';
        }
        if (c == L' ') {
            if (clean.empty() || prevSpace) continue;
            prevSpace = true;
        } else {
            prevSpace = false;
        }
        clean += c;
    }
    while (!clean.empty() && clean.back() == L' ') clean.pop_back();
    return clean;
}

// 按 Windows 的行为拆分绝对路径: 从根开始逐层检查目录,
// 第一个不存在 (或不是目录) 的组件开始, 剩余文本整体作为文件名.
// 所有组件都是已存在的目录时, rest 为空.
// 只处理盘符绝对路径和 UNC; 其他形式返回 false.
inline bool SplitExistingDirPrefix(const std::wstring& s,
                                   std::wstring& prefix,
                                   std::wstring& rest) {
    prefix.clear();
    rest.clear();
    if (s.size() < 3) return false;

    std::wstring dir;
    size_t i = 0;
    if (IsAsciiAlpha(s[0]) && s[1] == L':' && (s[2] == L'\\' || s[2] == L'/')) {
        dir.assign(s, 0, 2);
        dir += L'\\';
        i = 3;
    } else if ((s[0] == L'\\' && s[1] == L'\\') ||
               (s[0] == L'/' && s[1] == L'/')) {
        // 扩展长度路径 (\\?\...) 交给后面的字符串逻辑处理.
        if (s.size() >= 4 && s[2] == L'?' && (s[3] == L'\\' || s[3] == L'/')) {
            return false;
        }
        size_t j = 2;
        size_t serverStart = j;
        while (j < s.size() && s[j] != L'\\' && s[j] != L'/') j++;
        if (j == serverStart) return false;
        std::wstring server = s.substr(serverStart, j - serverStart);
        if (j >= s.size()) return false;
        j++;
        size_t shareStart = j;
        while (j < s.size() && s[j] != L'\\' && s[j] != L'/') j++;
        if (j == shareStart) return false;
        std::wstring share = s.substr(shareStart, j - shareStart);
        dir = L"\\\\" + server + L"\\" + share;
        if (j >= s.size()) {
            prefix = dir;
            return true;
        }
        dir += L'\\';
        i = j + 1;
    } else {
        return false;
    }

    size_t compStart = i;
    while (compStart < s.size()) {
        size_t compEnd = compStart;
        while (compEnd < s.size() && s[compEnd] != L'\\' && s[compEnd] != L'/') compEnd++;
        if (compEnd == compStart) {
            compStart = compEnd + 1;
            continue;
        }
        std::wstring cand = dir;
        cand.append(s, compStart, compEnd - compStart);
        DWORD attr = GetFileAttributesW(cand.c_str());
        bool isDir = attr != INVALID_FILE_ATTRIBUTES &&
                     (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool hasMore = compEnd < s.size();
        if (isDir && hasMore) {
            dir = cand;
            dir += L'\\';
            compStart = compEnd + 1;
            continue;
        }
        if (isDir) {
            prefix = cand;
            rest.clear();
            return true;
        }
        prefix = dir;
        rest.assign(s, compStart, std::wstring::npos);
        return true;
    }
    prefix = dir;
    rest.clear();
    return true;
}

// 相对路径的存在性判定: baseDir 是对话框当前目录.
// 从 baseDir 开始逐段拼接, 第一个不存在 (或不是目录) 的组件起作为文件名.
// 输出保留相对路径形式, 不转换成绝对路径.
inline bool SplitExistingRelativePrefix(const std::wstring& baseDir,
                                        const std::wstring& s,
                                        std::wstring& prefix,
                                        std::wstring& rest) {
    prefix.clear();
    rest.clear();
    if (baseDir.empty() || s.empty()) return false;
    if (s[0] == L'\\' || s[0] == L'/') return false;
    if (s.size() >= 2 && IsAsciiAlpha(s[0]) && s[1] == L':') return false;
    if (s.find_first_of(L"\\/") == std::wstring::npos) return false;

    std::wstring checkDir = baseDir;
    while (!checkDir.empty() &&
           (checkDir.back() == L'\\' || checkDir.back() == L'/')) {
        checkDir.pop_back();
    }
    if (!checkDir.empty()) checkDir += L'\\';

    std::wstring relPrefix;
    size_t compStart = 0;
    while (compStart < s.size()) {
        size_t compEnd = compStart;
        while (compEnd < s.size() && s[compEnd] != L'\\' && s[compEnd] != L'/') compEnd++;
        if (compEnd == compStart) {
            compStart = compEnd + 1;
            continue;
        }
        std::wstring comp = s.substr(compStart, compEnd - compStart);
        std::wstring cand = checkDir + comp;
        DWORD attr = GetFileAttributesW(cand.c_str());
        bool isDir = attr != INVALID_FILE_ATTRIBUTES &&
                     (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool hasMore = compEnd < s.size();
        if (isDir && hasMore) {
            if (!relPrefix.empty()) relPrefix += L'\\';
            relPrefix += comp;
            checkDir = cand;
            checkDir += L'\\';
            compStart = compEnd + 1;
            continue;
        }
        if (isDir) {
            if (relPrefix.empty()) prefix = comp;
            else prefix = relPrefix + L'\\' + comp;
            rest.clear();
            return true;
        }
        prefix = relPrefix;
        if (!prefix.empty()) prefix += L'\\';
        rest.assign(s, compStart, std::wstring::npos);
        return true;
    }
    prefix = relPrefix;
    rest.clear();
    return true;
}

// 把文件名中的非法字符替换为空格, 合并连续空格并去掉首尾空格.
// 绝对路径按 "已存在的目录 + 文件名" 拆分; 相对路径以 baseDir
// (对话框当前目录) 为基准做同样的判断; 纯文件名直接清理.
inline std::wstring CleanFileNamePart(const std::wstring& in,
                                      const std::wstring& baseDir = L"") {
    size_t start = 0;
    while (start < in.size() && in[start] == L'"') start++;
    std::wstring s(in, start, std::wstring::npos);

    std::wstring prefix, rest;
    if (SplitExistingDirPrefix(s, prefix, rest)) {
        std::wstring clean = SanitizeFilename(rest, L'\0');
        if (clean == rest) return s;
        return prefix + clean;
    }

    if (SplitExistingRelativePrefix(baseDir, s, prefix, rest)) {
        std::wstring clean = SanitizeFilename(rest, L'\0');
        if (clean == rest) return s;
        return prefix + clean;
    }

    PathKind kind = DetectPathKind(s);
    std::wstring name;
    if (kind == PathKind::None) {
        name = s;
    } else {
        wchar_t sep = (kind == PathKind::Backslash) ? L'\\' : L'/';
        size_t lastSep = std::wstring::npos;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == sep) lastSep = i;
            if (kind == PathKind::ForwardSlash && s[i] == L'\\') lastSep = i;
        }
        if (lastSep != std::wstring::npos) {
            prefix.assign(s, 0, lastSep + 1);
            name.assign(s, lastSep + 1, std::wstring::npos);
        } else if (IsDrivePrefix(s)) {
            prefix.assign(s, 0, 2);
            name.assign(s, 2, std::wstring::npos);
        } else {
            name = s;
        }
    }

    if (kind == PathKind::Backslash) {
        NormalizeSeparators(prefix, L'\\');
    } else if (kind == PathKind::ForwardSlash) {
        NormalizeSeparators(prefix, L'/');
    }

    wchar_t allowedSep = (kind == PathKind::Backslash) ? L'\\'
                       : (kind == PathKind::ForwardSlash) ? L'/'
                       : L'\0';
    return prefix + SanitizeFilename(name, allowedSep);
}

// ---------------------------------------------------------------------------
// 在文件对话框内定位文件名编辑框
// ---------------------------------------------------------------------------
inline bool IsBlacklistedAncestorClass(const wchar_t* cls) {
    static const wchar_t* kNames[] = {
        L"ReBarWindow32", L"ToolbarWindow32", L"Search Box",
        L"SearchEditBoxWrapperClass", L"UniversalSearchBand",
        L"Address Band Root", L"Breadcrumb Parent", L"msctls_progress32",
        L"SHELLDLL_DefView", L"SysListView32", L"ListView",
        L"NamespaceTreeControl", L"SysTreeView32",
        L"Shell Preview Extension Host",
    };
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); i++) {
        if (wcscmp(cls, kNames[i]) == 0) return true;
    }
    return false;
}

inline bool HasBlacklistedAncestor(HWND h, HWND stopAt) {
    for (HWND p = h; p && p != stopAt; p = GetParent(p)) {
        wchar_t cls[128];
        if (!GetClassNameW(p, cls, 128)) break;
        if (IsBlacklistedAncestorClass(cls)) return true;
    }
    return false;
}

inline bool IsFilenameEditCandidate(HWND e, HWND hdlg) {
    wchar_t cls[64];
    if (!GetClassNameW(e, cls, 64) || wcscmp(cls, L"Edit") != 0) return false;
    if (GetDlgCtrlID(e) == 41477) return false;  // address bar edit
    if (HasBlacklistedAncestor(e, hdlg)) return false;
    return true;
}

inline void CollectFilenameEditsRec(HWND parent, HWND hdlg,
                                    std::vector<HWND>& out, int depth) {
    if (depth > 48) return;
    for (HWND child = GetWindow(parent, GW_CHILD); child;
         child = GetWindow(child, GW_HWNDNEXT)) {
        if (IsFilenameEditCandidate(child, hdlg)) out.push_back(child);
        CollectFilenameEditsRec(child, hdlg, out, depth + 1);
    }
}

inline std::vector<HWND> CollectFilenameEdits(HWND hdlg) {
    std::vector<HWND> v;
    CollectFilenameEditsRec(hdlg, hdlg, v, 0);
    return v;
}

// 文件对话框总是包含 shell 视图 / 命名空间树。
inline bool HasFileDialogFeature(HWND hdlg) {
    static const wchar_t* kWant[] = { L"SHELLDLL_DefView", L"NamespaceTreeControl" };
    std::vector<HWND> stack;
    stack.push_back(hdlg);
    int guard = 0;
    while (!stack.empty() && guard++ < 8000) {
        HWND cur = stack.back();
        stack.pop_back();
        for (HWND c = GetWindow(cur, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            wchar_t cls[128];
            if (!GetClassNameW(c, cls, 128)) continue;
            for (size_t i = 0; i < sizeof(kWant) / sizeof(kWant[0]); i++) {
                if (wcscmp(cls, kWant[i]) == 0) return true;
            }
            stack.push_back(c);
        }
    }
    return false;
}

#ifndef WM_GETISHELLBROWSER
#define WM_GETISHELLBROWSER (WM_USER + 7)
#endif

inline HWND FindShellDefView(HWND parent) {
    std::vector<HWND> stack;
    stack.push_back(parent);
    int guard = 0;
    while (!stack.empty() && guard++ < 8000) {
        HWND cur = stack.back();
        stack.pop_back();
        for (HWND c = GetWindow(cur, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            wchar_t cls[128];
            if (!GetClassNameW(c, cls, 128)) continue;
            if (wcscmp(cls, L"SHELLDLL_DefView") == 0) return c;
            stack.push_back(c);
        }
    }
    return nullptr;
}

// 通过 shell view 获取文件对话框当前目录.
// WM_GETISHELLBROWSER 返回的是借用指针, 只能在对话框自己的线程使用.
inline bool GetDialogFolderPath(HWND hdlg, std::wstring& path) {
    path.clear();
    if (!hdlg || !IsWindow(hdlg)) return false;
    if (GetWindowThreadProcessId(hdlg, nullptr) != GetCurrentThreadId()) return false;

    // 现代文件对话框由 #32770 自己响应 WM_GETISHELLBROWSER.
    IShellBrowser* browser =
        (IShellBrowser*)SendMessageW(hdlg, WM_GETISHELLBROWSER, 0, 0);
    if (!browser) {
        // 兼容部分旧版对话框: 尝试 SHELLDLL_DefView 的父窗口.
        HWND defView = FindShellDefView(hdlg);
        HWND host = defView ? GetParent(defView) : nullptr;
        if (host && GetWindowThreadProcessId(host, nullptr) == GetCurrentThreadId()) {
            browser = (IShellBrowser*)SendMessageW(host, WM_GETISHELLBROWSER, 0, 0);
        }
    }
    if (!browser) return false;

    bool ok = false;
    IShellView* view = nullptr;
    if (SUCCEEDED(browser->QueryActiveShellView(&view)) && view) {
        IFolderView* fv = nullptr;
        if (SUCCEEDED(view->QueryInterface(IID_IFolderView, (void**)&fv)) && fv) {
            IPersistFolder2* pf = nullptr;
            if (SUCCEEDED(fv->GetFolder(IID_IPersistFolder2, (void**)&pf)) && pf) {
                PIDLIST_ABSOLUTE pidl = nullptr;
                if (SUCCEEDED(pf->GetCurFolder(&pidl)) && pidl) {
                    wchar_t buf[MAX_PATH] = {};
                    if (SHGetPathFromIDListW(pidl, buf) && buf[0]) {
                        path = buf;
                        ok = true;
                    }
                    CoTaskMemFree(pidl);
                }
                pf->Release();
            }
            fv->Release();
        }
        view->Release();
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 根据"确定"按钮文本判断是保存还是打开（本地化回退方案）
// ---------------------------------------------------------------------------
inline bool StartsWithCI(const std::wstring& s, const wchar_t* prefix) {
    size_t n = wcslen(prefix);
    if (s.size() < n) return false;
    return _wcsnicmp(s.c_str(), prefix, n) == 0;
}

inline Kind GuessKindByButtonText(HWND hdlg) {
    wchar_t raw[256] = {0};
    GetDlgItemTextW(hdlg, 1 /* IDOK */, raw, 255);
    std::wstring t;
    for (wchar_t* p = raw; *p; ++p) {
        if (*p != L'&') t += *p;
    }
    if (t.empty()) return Kind::Unknown;

    if (StartsWithCI(t, L"save")) return Kind::Save;
    if (StartsWithCI(t, L"open")) return Kind::Open;

    if (t.find(L"另存为") != std::wstring::npos) return Kind::Save;
    if (t.find(L"保存") != std::wstring::npos) return Kind::Save;    // zh / ja
    if (t.find(L"打开") != std::wstring::npos) return Kind::Open;    // zh
    if (t.find(L"開く") != std::wstring::npos) return Kind::Open;    // ja
    if (t.find(L"저장") != std::wstring::npos) return Kind::Save;    // ko
    if (t.find(L"열기") != std::wstring::npos) return Kind::Open;    // ko
    if (t.find(L"Сохранить") != std::wstring::npos) return Kind::Save; // ru
    if (t.find(L"Открыть") != std::wstring::npos) return Kind::Open; // ru
    if (t.find(L"Speichern") != std::wstring::npos) return Kind::Save; // de
    if (t.find(L"Öffnen") != std::wstring::npos) return Kind::Open;  // de
    if (t.find(L"Enregistrer") != std::wstring::npos) return Kind::Save; // fr
    if (t.find(L"Ouvrir") != std::wstring::npos) return Kind::Open;  // fr
    if (t.find(L"Guardar") != std::wstring::npos) return Kind::Save; // es
    if (t.find(L"Abrir") != std::wstring::npos) return Kind::Open;   // es
    if (t.find(L"Salvar") != std::wstring::npos) return Kind::Save;  // pt
    if (t.find(L"Salva") != std::wstring::npos) return Kind::Save;   // it
    if (t.find(L"Apri") != std::wstring::npos) return Kind::Open;    // it
    return Kind::Unknown;
}

// ---------------------------------------------------------------------------
// 对话框 / 编辑框窗口的簿记
// ---------------------------------------------------------------------------
inline const wchar_t* kPropDlgCtx  = L"whsd_save_sanitize_dlg";
inline const wchar_t* kPropOldProc = L"whsd_save_sanitize_oldproc";
inline const wchar_t* kPropEditCtx = L"whsd_save_sanitize_edit";
static const UINT_PTR kTimerId = 0x7A5B;

struct DialogContext {
    HWND hdlg = nullptr;
    Kind kind = Kind::Unknown;
    bool confirmed = false;
    bool done = false;
    int postConfirmScans = 3;
    ULONGLONG attachTick = 0;
    std::vector<HWND> edits;
};

inline std::wstring GetEditText(HWND e) {
    std::wstring t;
    int len = GetWindowTextLengthW(e);
    if (len > 0) {
        t.resize((size_t)len + 1);
        int got = GetWindowTextW(e, &t[0], len + 1);
        t.resize(got > 0 ? (size_t)got : 0);
    }
    return t;
}

// 把键入的非法字符替换为一个空格. 相邻位置已有空格时不再添加,
// 避免产生连续空格.
inline void ReplaceTypedCharWithSpace(HWND h) {
    DWORD selStart = 0, selEnd = 0;
    SendMessageW(h, EM_GETSEL, (WPARAM)&selStart, (LPARAM)&selEnd);
    std::wstring text = GetEditText(h);
    bool adjacentSpace =
        (selStart > 0 && selStart <= text.size() && text[selStart - 1] == L' ') ||
        (selEnd < text.size() && text[selEnd] == L' ');
    if (selEnd > selStart && adjacentSpace) {
        SendMessageW(h, WM_CLEAR, 0, 0);
        return;
    }
    if (!adjacentSpace) {
        SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)L" ");
    }
}

inline LRESULT CALLBACK EditSubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

inline LRESULT CALLBACK DialogSubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

inline void ScanDialog(HWND hdlg);

inline void AttachEdit(HWND hdlg, DialogContext* ctx, HWND e) {
    if (GetPropW(e, kPropEditCtx)) return;
    WNDPROC old = (WNDPROC)SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);
    if (!old) return;
    SetPropW(e, kPropOldProc, (HANDLE)old);
    SetPropW(e, kPropEditCtx, (HANDLE)ctx);
    ctx->edits.push_back(e);
    LogF(L"[whsd] attached edit 0x%p ctrlid=%d kind=%d", (void*)e, GetDlgCtrlID(e), (int)ctx->kind);
}

// 处理对话框的第一阶段。只关注保存 / 另存为对话框；
// 打开对话框会被有意跳过。
// 如果接管了对话框（对其子类化）则返回 TRUE。
inline bool AttachDialogIfPlausible(HWND hdlg) {
    if (!hdlg || !IsWindow(hdlg)) return false;
    wchar_t cls[64];
    if (!GetClassNameW(hdlg, cls, 64) || wcscmp(cls, L"#32770") != 0) return false;
    if (GetPropW(hdlg, kPropDlgCtx)) return false;

    Kind k = PeekPendingKind();
    if (k == Kind::Unknown) k = GuessKindByButtonText(hdlg);
    if (k != Kind::Save) return false;

    bool plausible = HasFileDialogFeature(hdlg) || !CollectFilenameEdits(hdlg).empty();
    if (!plausible) return false;

    DialogContext* ctx = new DialogContext();
    ctx->hdlg = hdlg;
    ctx->kind = Kind::Save;
    ctx->attachTick = GetTickCount64();
    SetPropW(hdlg, kPropDlgCtx, (HANDLE)ctx);
    WNDPROC old = (WNDPROC)SetWindowLongPtrW(hdlg, GWLP_WNDPROC, (LONG_PTR)DialogSubclassProc);
    if (!old) {
        RemovePropW(hdlg, kPropDlgCtx);
        delete ctx;
        return false;
    }
    SetPropW(hdlg, kPropOldProc, (HANDLE)old);
    SetTimer(hdlg, kTimerId, 150, nullptr);
    LogF(L"[whsd] dialog 0x%p taken over", (void*)hdlg);
    ScanDialog(hdlg);
    return true;
}

// 推进确认状态并（重新）挂接编辑框。
inline void ScanDialog(HWND hdlg) {
    DialogContext* ctx = (DialogContext*)GetPropW(hdlg, kPropDlgCtx);
    if (!ctx) return;
    if (ctx->done) return;
    if (ctx->confirmed && ctx->postConfirmScans <= 0) {
        ctx->done = true;
        return;
    }

    if (!ctx->confirmed) {
        if (!HasFileDialogFeature(hdlg)) {
            if (GetTickCount64() - ctx->attachTick > 15000) {
                ctx->done = true;
                Log(L"[whsd] not a file save dialog, standing down");
            }
            return;
        }
        ctx->confirmed = true;
        std::vector<HWND> edits = CollectFilenameEdits(hdlg);
        LogF(L"[whsd] confirmed save dialog, edits=%d", (int)edits.size());
        for (size_t i = 0; i < edits.size(); i++) AttachEdit(hdlg, ctx, edits[i]);
        return;
    }

    ctx->postConfirmScans--;
    std::vector<HWND> edits = CollectFilenameEdits(hdlg);
    for (size_t i = 0; i < edits.size(); i++) AttachEdit(hdlg, ctx, edits[i]);
}

inline void CleanupOnSaveSubmit(HWND hdlg, DialogContext* ctx) {
    std::wstring baseDir;
    GetDialogFolderPath(hdlg, baseDir);
    for (size_t i = 0; i < ctx->edits.size(); i++) {
        HWND e = ctx->edits[i];
        if (!IsWindow(e)) continue;
        if (GetPropW(e, kPropEditCtx) != (HANDLE)ctx) continue;
        int len = GetWindowTextLengthW(e);
        std::wstring text;
        if (len > 0) {
            text.resize((size_t)len + 1);
            int got = GetWindowTextW(e, &text[0], len + 1);
            text.resize(got > 0 ? (size_t)got : 0);
        }
        std::wstring cleaned = CleanFileNamePart(text, baseDir);
        if (cleaned != text) {
            LogF(L"[whsd] submit cleanup: \"%s\" -> \"%s\"", text.c_str(), cleaned.c_str());
            SetWindowTextW(e, cleaned.c_str());
        }
    }
}

inline LRESULT CALLBACK EditSubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    DialogContext* ctx = (DialogContext*)GetPropW(h, kPropEditCtx);
    WNDPROC old = (WNDPROC)GetPropW(h, kPropOldProc);
    if (!ctx || !old || !ctx->confirmed) {
        return old ? CallWindowProcW(old, h, msg, wp, lp)
                   : DefWindowProcW(h, msg, wp, lp);
    }

    switch (msg) {
        case WM_CHAR: {
            wchar_t c = (wchar_t)wp;
            if (IsForbiddenKeystroke(c)) {
                ReplaceTypedCharWithSpace(h);
                return 0;
            }
            break;
        }
        case WM_PASTE: {
            if (IsClipboardFormatAvailable(CF_UNICODETEXT) && OpenClipboard(h)) {
                HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                if (hData) {
                    const wchar_t* p = (const wchar_t*)GlobalLock(hData);
                    if (p) {
                        std::wstring txt(p);
                        GlobalUnlock(hData);
                        CloseClipboard();
                        std::wstring baseDir;
                        GetDialogFolderPath(ctx->hdlg, baseDir);
                        std::wstring cleaned = CleanFileNamePart(txt, baseDir);
                        if (cleaned != txt) {
                            LogF(L"[whsd] paste cleanup over %d chars", (int)txt.size());
                            SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)cleaned.c_str());
                            return 0;
                        }
                        break;
                    }
                }
                CloseClipboard();
            }
            break;
        }
    }
    return CallWindowProcW(old, h, msg, wp, lp);
}

inline LRESULT CALLBACK DialogSubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    DialogContext* ctx = (DialogContext*)GetPropW(h, kPropDlgCtx);
    WNDPROC old = (WNDPROC)GetPropW(h, kPropOldProc);
    if (!ctx || !old) return DefWindowProcW(h, msg, wp, lp);

    if (msg == WM_COMMAND && LOWORD(wp) == 1 /* IDOK */ && HIWORD(wp) == 0 /* BN_CLICKED */) {
        if (ctx->confirmed && ctx->kind == Kind::Save) {
            CleanupOnSaveSubmit(h, ctx);
        }
    } else if (msg == WM_TIMER && wp == kTimerId) {
        ScanDialog(h);
    }

    LRESULT r = CallWindowProcW(old, h, msg, wp, lp);

    if (msg == WM_NCDESTROY) {
        RemovePropW(h, kPropDlgCtx);
        RemovePropW(h, kPropOldProc);
        delete ctx;
    }
    return r;
}

// ---------------------------------------------------------------------------
// 模态 DialogBoxIndirectParam* 运行期间使用的线程级 CBT 钩子
// ---------------------------------------------------------------------------
inline LRESULT CALLBACK CbtProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE) {
        AttachDialogIfPlausible((HWND)wp);
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

inline HHOOK InstallCbtHook() {
    HHOOK hk = SetWindowsHookExW(WH_CBT, CbtProc, nullptr, GetCurrentThreadId());
    if (!hk) LogF(L"[whsd] SetWindowsHookEx failed: %lu", GetLastError());
    return hk;
}

inline void UninstallCbtHook(HHOOK hk) {
    if (hk) UnhookWindowsHookEx(hk);
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------
inline bool Init() {
    if (g_tlsIndex == TLS_OUT_OF_INDEXES) {
        g_tlsIndex = TlsAlloc();
    }
    return g_tlsIndex != TLS_OUT_OF_INDEXES;
}

inline void Uninit() {
    if (g_tlsIndex != TLS_OUT_OF_INDEXES) {
        TlsFree(g_tlsIndex);
        g_tlsIndex = TLS_OUT_OF_INDEXES;
    }
}

}  // namespace whsd

// ===========================================================================
// Windhawk 胶水代码
// ===========================================================================

using DialogBoxIndirectParamW_t = decltype(&DialogBoxIndirectParamW);
using DialogBoxIndirectParamA_t = decltype(&DialogBoxIndirectParamA);
using CreateDialogIndirectParamW_t = decltype(&CreateDialogIndirectParamW);
using CreateDialogIndirectParamA_t = decltype(&CreateDialogIndirectParamA);
using GetSaveFileNameW_t = decltype(&GetSaveFileNameW);
using GetSaveFileNameA_t = decltype(&GetSaveFileNameA);
using GetOpenFileNameW_t = decltype(&GetOpenFileNameW);
using GetOpenFileNameA_t = decltype(&GetOpenFileNameA);

static DialogBoxIndirectParamW_t DialogBoxIndirectParamW_Original;
static DialogBoxIndirectParamA_t DialogBoxIndirectParamA_Original;
static CreateDialogIndirectParamW_t CreateDialogIndirectParamW_Original;
static CreateDialogIndirectParamA_t CreateDialogIndirectParamA_Original;
static GetSaveFileNameW_t GetSaveFileNameW_Original;
static GetSaveFileNameA_t GetSaveFileNameA_Original;
static GetOpenFileNameW_t GetOpenFileNameW_Original;
static GetOpenFileNameA_t GetOpenFileNameA_Original;

static INT_PTR WINAPI DialogBoxIndirectParamW_Hook(HINSTANCE hInstance, LPCDLGTEMPLATEW hTemplate,
                                                   HWND hWndParent, DLGPROC lpDialogFunc,
                                                   LPARAM dwInitParam) {
    HHOOK hk = whsd::InstallCbtHook();
    INT_PTR r = DialogBoxIndirectParamW_Original(hInstance, hTemplate, hWndParent, lpDialogFunc, dwInitParam);
    whsd::UninstallCbtHook(hk);
    return r;
}

static INT_PTR WINAPI DialogBoxIndirectParamA_Hook(HINSTANCE hInstance, LPCDLGTEMPLATEA hTemplate,
                                                   HWND hWndParent, DLGPROC lpDialogFunc,
                                                   LPARAM dwInitParam) {
    HHOOK hk = whsd::InstallCbtHook();
    INT_PTR r = DialogBoxIndirectParamA_Original(hInstance, hTemplate, hWndParent, lpDialogFunc, dwInitParam);
    whsd::UninstallCbtHook(hk);
    return r;
}

static HWND WINAPI CreateDialogIndirectParamW_Hook(HINSTANCE hInstance, LPCDLGTEMPLATEW hTemplate,
                                                   HWND hWndParent, DLGPROC lpDialogFunc,
                                                   LPARAM dwInitParam) {
    HWND h = CreateDialogIndirectParamW_Original(hInstance, hTemplate, hWndParent, lpDialogFunc, dwInitParam);
    if (h) whsd::AttachDialogIfPlausible(h);
    return h;
}

static HWND WINAPI CreateDialogIndirectParamA_Hook(HINSTANCE hInstance, LPCDLGTEMPLATEA hTemplate,
                                                   HWND hWndParent, DLGPROC lpDialogFunc,
                                                   LPARAM dwInitParam) {
    HWND h = CreateDialogIndirectParamA_Original(hInstance, hTemplate, hWndParent, lpDialogFunc, dwInitParam);
    if (h) whsd::AttachDialogIfPlausible(h);
    return h;
}

static BOOL WINAPI GetSaveFileNameW_Hook(LPOPENFILENAMEW ofn) {
    whsd::SetPendingKind(whsd::Kind::Save);
    BOOL r = GetSaveFileNameW_Original(ofn);
    whsd::ClearPendingKind();
    return r;
}

static BOOL WINAPI GetSaveFileNameA_Hook(LPOPENFILENAMEA ofn) {
    whsd::SetPendingKind(whsd::Kind::Save);
    BOOL r = GetSaveFileNameA_Original(ofn);
    whsd::ClearPendingKind();
    return r;
}

static BOOL WINAPI GetOpenFileNameW_Hook(LPOPENFILENAMEW ofn) {
    whsd::SetPendingKind(whsd::Kind::Open);
    BOOL r = GetOpenFileNameW_Original(ofn);
    whsd::ClearPendingKind();
    return r;
}

static BOOL WINAPI GetOpenFileNameA_Hook(LPOPENFILENAMEA ofn) {
    whsd::SetPendingKind(whsd::Kind::Open);
    BOOL r = GetOpenFileNameA_Original(ofn);
    whsd::ClearPendingKind();
    return r;
}

// CLSID_FileSaveDialog / CLSID_FileOpenDialog
static const GUID kCLSID_FileSaveDialog = {0xC0B4E2F3, 0xBA21, 0x4773, {0x8D, 0xBA, 0x33, 0x5E, 0xC9, 0x46, 0xEB, 0x8B}};
static const GUID kCLSID_FileOpenDialog = {0xDC1C5A9C, 0xE88A, 0x4DDE, {0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7}};

using CoCreateInstance_t = decltype(&CoCreateInstance);
using CoCreateInstanceEx_t = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, struct _COSERVERINFO*, ULONG, struct _MULTI_QI*);

static CoCreateInstance_t CoCreateInstance_Original;
static CoCreateInstance_t CoCreateInstance_Combase_Original;
static CoCreateInstanceEx_t CoCreateInstanceEx_Original;
static CoCreateInstanceEx_t CoCreateInstanceEx_Combase_Original;

static void MarkDialogKindFromClsid(REFCLSID rclsid) {
    if (memcmp(&rclsid, &kCLSID_FileSaveDialog, sizeof(GUID)) == 0) {
        whsd::SetPendingKind(whsd::Kind::Save);
    } else if (memcmp(&rclsid, &kCLSID_FileOpenDialog, sizeof(GUID)) == 0) {
        whsd::SetPendingKind(whsd::Kind::Open);
    }
}

static HRESULT WINAPI CoCreateInstance_Hook(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext,
                                            REFIID riid, LPVOID* ppv) {
    MarkDialogKindFromClsid(rclsid);
    return CoCreateInstance_Original(rclsid, pUnkOuter, dwClsContext, riid, ppv);
}

static HRESULT WINAPI CoCreateInstance_Combase_Hook(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext,
                                                    REFIID riid, LPVOID* ppv) {
    MarkDialogKindFromClsid(rclsid);
    return CoCreateInstance_Combase_Original(rclsid, pUnkOuter, dwClsContext, riid, ppv);
}

static HRESULT WINAPI CoCreateInstanceEx_Hook(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext,
                                              struct _COSERVERINFO* pServerInfo, ULONG cmq, struct _MULTI_QI* pResults) {
    MarkDialogKindFromClsid(rclsid);
    return CoCreateInstanceEx_Original(rclsid, pUnkOuter, dwClsContext, pServerInfo, cmq, pResults);
}

static HRESULT WINAPI CoCreateInstanceEx_Combase_Hook(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext,
                                                      struct _COSERVERINFO* pServerInfo, ULONG cmq, struct _MULTI_QI* pResults) {
    MarkDialogKindFromClsid(rclsid);
    return CoCreateInstanceEx_Combase_Original(rclsid, pUnkOuter, dwClsContext, pServerInfo, cmq, pResults);
}

static void* FindExport(PCWSTR module, PCSTR name) {
    HMODULE h = GetModuleHandleW(module);
    if (!h) return nullptr;
    return (void*)GetProcAddress(h, name);
}

static bool HookCoreExports() {
    bool ok = true;

    void* p = FindExport(L"user32.dll", "DialogBoxIndirectParamW");
    if (p) {
        if (!Wh_SetFunctionHook(p, (void*)DialogBoxIndirectParamW_Hook,
                                (void**)&DialogBoxIndirectParamW_Original)) {
            Wh_Log(L"Hook DialogBoxIndirectParamW 失败");
            ok = false;
        }
    } else {
        ok = false;
    }

    p = FindExport(L"user32.dll", "DialogBoxIndirectParamA");
    if (p) {
        Wh_SetFunctionHook(p, (void*)DialogBoxIndirectParamA_Hook,
                           (void**)&DialogBoxIndirectParamA_Original);
    }

    p = FindExport(L"user32.dll", "CreateDialogIndirectParamW");
    if (p) {
        Wh_SetFunctionHook(p, (void*)CreateDialogIndirectParamW_Hook,
                           (void**)&CreateDialogIndirectParamW_Original);
    }

    p = FindExport(L"user32.dll", "CreateDialogIndirectParamA");
    if (p) {
        Wh_SetFunctionHook(p, (void*)CreateDialogIndirectParamA_Hook,
                           (void**)&CreateDialogIndirectParamA_Original);
    }

    p = FindExport(L"comdlg32.dll", "GetSaveFileNameW");
    if (p) {
        Wh_SetFunctionHook(p, (void*)GetSaveFileNameW_Hook, (void**)&GetSaveFileNameW_Original);
    }

    p = FindExport(L"comdlg32.dll", "GetSaveFileNameA");
    if (p) {
        Wh_SetFunctionHook(p, (void*)GetSaveFileNameA_Hook, (void**)&GetSaveFileNameA_Original);
    }

    p = FindExport(L"comdlg32.dll", "GetOpenFileNameW");
    if (p) {
        Wh_SetFunctionHook(p, (void*)GetOpenFileNameW_Hook, (void**)&GetOpenFileNameW_Original);
    }

    p = FindExport(L"comdlg32.dll", "GetOpenFileNameA");
    if (p) {
        Wh_SetFunctionHook(p, (void*)GetOpenFileNameA_Hook, (void**)&GetOpenFileNameA_Original);
    }

    // ole32（以及作为直接导入 combase 的调用方回退的 combase）
    p = FindExport(L"ole32.dll", "CoCreateInstance");
    if (p) {
        Wh_SetFunctionHook(p, (void*)CoCreateInstance_Hook, (void**)&CoCreateInstance_Original);
    }

    p = FindExport(L"ole32.dll", "CoCreateInstanceEx");
    if (p) {
        Wh_SetFunctionHook(p, (void*)CoCreateInstanceEx_Hook, (void**)&CoCreateInstanceEx_Original);
    }

    p = FindExport(L"combase.dll", "CoCreateInstance");
    if (p) {
        Wh_SetFunctionHook(p, (void*)CoCreateInstance_Combase_Hook, (void**)&CoCreateInstance_Combase_Original);
    }

    p = FindExport(L"combase.dll", "CoCreateInstanceEx");
    if (p) {
        Wh_SetFunctionHook(p, (void*)CoCreateInstanceEx_Combase_Hook, (void**)&CoCreateInstanceEx_Combase_Original);
    }

    return ok;
}

BOOL Wh_ModInit() {
    if (!whsd::Init()) {
        Wh_Log(L"TlsAlloc 失败");
        return FALSE;
    }

    whsd::g_log = [](const wchar_t* msg) { Wh_Log(L"%s", msg); };

    if (!HookCoreExports()) {
        Wh_Log(L"核心 Hook 失败");
        return FALSE;
    }

    Wh_Log(L"已初始化");
    return TRUE;
}

void Wh_ModUninit() {
    whsd::Uninit();
    Wh_Log(L"已卸载");
}
