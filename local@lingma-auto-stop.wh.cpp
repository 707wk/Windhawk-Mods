// ==WindhawkMod==
// @id              lingma-auto-stop
// @name            Lingma 自动停止
// @description     当配置的 IDE（默认 VS Code / Visual Studio）都未运行时，自动结束 Lingma（通义灵码）进程
// @version         1.1
// @author          wk950
// @include         Lingma.exe
// @architecture    x86-64
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Lingma 自动停止

当配置的 IDE 进程（默认为 `Code.exe` 和 `devenv.exe`）都没有在运行时，自动结束
Lingma 进程（通义灵码的后台进程）。效果等同于 AutoHotkey 脚本
`auto_stop_Lingma.ahk`：

* Lingma 启动后立即检查一次；
* 之后与系统时间对齐，在每个整分钟（秒 = 0）时检查一次；
* 只要配置的 IDE 进程中任意一个在运行，就保留 Lingma；
* 全部都不在运行时，直接结束 Lingma 进程本身。

如果你还会用其它编辑器（如 Cursor、VSCodium、JetBrains IDE 等），把对应的进程名
追加到 “IDE 进程名” 设置（逗号分隔）即可。

注意：启用本 mod 后，建议同时移除 AutoHotkey 里的 `auto_stop_Lingma.ahk` 启动项，
避免两者重复工作。
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- ides: Code.exe,devenv.exe
  $name: IDE 进程名
  $description: 逗号分隔的进程名列表；其中任一进程在运行时不会结束 Lingma
*/
// ==/WindhawkModSettings==

#include <tlhelp32.h>

#define MAX_IDES 16
#define IDE_NAME_MAX 64

WCHAR g_ides[MAX_IDES][IDE_NAME_MAX];
int g_ideCount = 0;

HANDLE g_stopEvent = nullptr;
HANDLE g_monitorThread = nullptr;

void AddIdeName(PCWSTR name, size_t length) {
    if (g_ideCount >= MAX_IDES || length == 0) {
        return;
    }

    if (length >= IDE_NAME_MAX) {
        length = IDE_NAME_MAX - 1;
    }

    memcpy(g_ides[g_ideCount], name, length * sizeof(WCHAR));
    g_ides[g_ideCount][length] = 0;
    g_ideCount++;
}

void ParseIdeList(PCWSTR str) {
    g_ideCount = 0;

    WCHAR current[IDE_NAME_MAX];
    size_t currentLength = 0;

    for (PCWSTR p = str;; p++) {
        WCHAR c = *p;

        if (c == L',' || c == L';' || c == 0) {
            if (currentLength > 0) {
                AddIdeName(current, currentLength);
                currentLength = 0;
            }

            if (c == 0) {
                break;
            }
        } else if (c == L' ' || c == L'\t' || c == L'"') {
            // 跳过空白和引号。
        } else if (currentLength < IDE_NAME_MAX - 1) {
            current[currentLength++] = c;
        }
    }

    if (g_ideCount == 0) {
        // 设置为空时回退到默认值。
        AddIdeName(L"Code.exe", 8);
        AddIdeName(L"devenv.exe", 10);
    }
}

void LoadSettings() {
    PCWSTR ides = Wh_GetStringSetting(L"ides");
    ParseIdeList(ides);
    Wh_FreeStringSetting(ides);

    for (int i = 0; i < g_ideCount; i++) {
        Wh_Log(L"正在监视 IDE 进程: %s", g_ides[i]);
    }
}

// 如果配置的 IDE 进程中有任意一个在运行则返回 true。出错时也返回 true
//（保守处理：不确定时不要结束 Lingma）。
bool IsAnyIdeRunning() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        Wh_Log(L"CreateToolhelp32Snapshot 失败: %u", GetLastError());
        return true;
    }

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);

    bool found = false;
    BOOL more = Process32FirstW(snapshot, &entry);
    while (more) {
        for (int i = 0; i < g_ideCount; i++) {
            if (_wcsicmp(entry.szExeFile, g_ides[i]) == 0) {
                found = true;
                break;
            }
        }

        if (found) {
            break;
        }

        more = Process32NextW(snapshot, &entry);
    }

    DWORD lastError = more ? ERROR_SUCCESS : GetLastError();
    CloseHandle(snapshot);

    if (!found && lastError != ERROR_NO_MORE_FILES) {
        Wh_Log(L"进程枚举失败: %u", lastError);
        return true;
    }

    return found;
}

// 返回距离下一个整分钟（秒 == 0）的毫秒数，与原来的 AutoHotkey 脚本一致。
DWORD GetMsToNextWholeMinute() {
    SYSTEMTIME st;
    GetLocalTime(&st);

    int wait = (60 - (int)st.wSecond) * 1000 - (int)st.wMilliseconds;
    if (wait <= 0) {
        wait = 60000;
    }
    return (DWORD)wait;
}

void CheckAndKillLingma() {
    if (!IsAnyIdeRunning()) {
        Wh_Log(L"没有 IDE 进程在运行，结束 Lingma");
        TerminateProcess(GetCurrentProcess(), 0);
    }
}

DWORD WINAPI MonitorThread(LPVOID lpParam) {
    Wh_Log(L"监视线程已启动");

    // 与原脚本一样，先立即检查一次。
    CheckAndKillLingma();

    for (;;) {
        // 把检查时间与整分钟（秒 == 0）对齐。每次循环重新计算等待时间，
        // 避免检查时间逐渐漂移。
        DWORD wait = GetMsToNextWholeMinute();
        if (WaitForSingleObject(g_stopEvent, wait) != WAIT_TIMEOUT) {
            break;
        }

        CheckAndKillLingma();
    }

    Wh_Log(L"监视线程退出");
    return 0;
}

BOOL Wh_ModInit() {
    Wh_Log(L">");

    LoadSettings();

    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stopEvent) {
        Wh_Log(L"CreateEventW 失败: %u", GetLastError());
        return FALSE;
    }

    g_monitorThread =
        CreateThread(nullptr, 0, MonitorThread, nullptr, 0, nullptr);
    if (!g_monitorThread) {
        Wh_Log(L"CreateThread 失败: %u", GetLastError());
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
        return FALSE;
    }

    return TRUE;
}

void Wh_ModUninit() {
    Wh_Log(L">");

    if (g_stopEvent) {
        SetEvent(g_stopEvent);
    }

    if (g_monitorThread) {
        WaitForSingleObject(g_monitorThread, 10000);
        CloseHandle(g_monitorThread);
        g_monitorThread = nullptr;
    }

    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
}

BOOL Wh_ModSettingsChanged(BOOL* bReload) {
    Wh_Log(L">");
    *bReload = TRUE;
    return TRUE;
}
