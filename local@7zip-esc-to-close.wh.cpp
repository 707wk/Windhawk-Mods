// ==WindhawkMod==
// @id              7zip-esc-to-close
// @name            7-Zip：Esc 关闭窗口
// @description     在 7-Zip 文件管理器中按 Esc 等同按 Ctrl+W（关闭窗口）
// @version         1.0
// @author          wk950
// @include         7zFM.exe
// @architecture    x86-64
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# 7-Zip：Esc 关闭窗口

在 7-Zip 文件管理器（`7zFM.exe`）中按 Esc 键，等同于按 Ctrl+W（关闭窗口）。
效果等同于 AutoHotkey 脚本 `7zip_esc_exit.ahk`。

* 仅当 7-Zip 窗口处于前台、且按下的 Esc 不带任何修饰键（Ctrl/Alt/Shift/Win）
  时生效，与 AutoHotkey 热键 `Esc::` 的行为一致；
* 实现方式：在 7-Zip 进程内安装低级键盘钩子，拦截 Esc 并模拟一次 Ctrl+W。

启用本 mod 后，建议移除 AutoHotkey 里的 `7zip_esc_exit.ahk`。
*/
// ==/WindhawkModReadme==

#include <windows.h>

HHOOK g_hook = nullptr;
HANDLE g_hookThread = nullptr;
DWORD g_hookThreadId = 0;
HANDLE g_hookReadyEvent = nullptr;

bool NoModifierKeysPressed() {
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0 &&
           (GetAsyncKeyState(VK_MENU) & 0x8000) == 0 &&
           (GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0 &&
           (GetAsyncKeyState(VK_LWIN) & 0x8000) == 0 &&
           (GetAsyncKeyState(VK_RWIN) & 0x8000) == 0;
}

bool IsOwnForegroundWindow() {
    HWND hWnd = GetForegroundWindow();
    if (!hWnd) {
        return false;
    }

    DWORD dwProcessId = 0;
    GetWindowThreadProcessId(hWnd, &dwProcessId);
    return dwProcessId == GetCurrentProcessId();
}

void SendCtrlW() {
    INPUT inputs[4] = {};

    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_CONTROL;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = L'W';
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = L'W';
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_CONTROL;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;

    SendInput(ARRAYSIZE(inputs), inputs, sizeof(INPUT));
}

LRESULT CALLBACK LowLevelKeyboardProc(int nCode,
                                      WPARAM wParam,
                                      LPARAM lParam) {
    if (nCode == HC_ACTION &&
        (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        auto kb = (KBDLLHOOKSTRUCT*)lParam;

        if (kb->vkCode == VK_ESCAPE && NoModifierKeysPressed() &&
            IsOwnForegroundWindow()) {
            Wh_Log(L"按下 Esc，发送 Ctrl+W");
            SendCtrlW();
            // 消费掉 Esc 键，与 AutoHotkey 热键行为一致。
            return 1;
        }
    }

    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}

DWORD WINAPI HookThreadProc(LPVOID lpParam) {
    HMODULE hModule = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&LowLevelKeyboardProc, &hModule);

    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc,
                               hModule, 0);
    if (g_hookReadyEvent) {
        SetEvent(g_hookReadyEvent);
    }

    if (!g_hook) {
        Wh_Log(L"SetWindowsHookExW 失败: %u", GetLastError());
        g_hookThreadId = 0;
        return 0;
    }

    Wh_Log(L"键盘钩子已安装");

    // 低级键盘钩子的回调投递需要消息循环。
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_hook) {
        UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    }

    g_hookThreadId = 0;
    return 0;
}

BOOL Wh_ModInit() {
    Wh_Log(L">");

    g_hookReadyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_hookReadyEvent) {
        return FALSE;
    }

    g_hookThread = CreateThread(nullptr, 0, HookThreadProc, nullptr, 0,
                                &g_hookThreadId);
    if (!g_hookThread) {
        CloseHandle(g_hookReadyEvent);
        g_hookReadyEvent = nullptr;
        return FALSE;
    }

    // 等待钩子安装结果。
    WaitForSingleObject(g_hookReadyEvent, 5000);
    CloseHandle(g_hookReadyEvent);
    g_hookReadyEvent = nullptr;

    if (!g_hook) {
        if (g_hookThread) {
            WaitForSingleObject(g_hookThread, INFINITE);
            CloseHandle(g_hookThread);
            g_hookThread = nullptr;
        }
        g_hookThreadId = 0;
        return FALSE;
    }

    return TRUE;
}

void Wh_ModUninit() {
    Wh_Log(L">");

    if (g_hookThreadId) {
        PostThreadMessageW(g_hookThreadId, WM_QUIT, 0, 0);
    }

    if (g_hookThread) {
        WaitForSingleObject(g_hookThread, 3000);
        CloseHandle(g_hookThread);
        g_hookThread = nullptr;
    }
}
