// ==WindhawkMod==
// @id              hide-show-desktop-button
// @name            隐藏任务栏"显示桌面"按钮
// @description     隐藏 Windows 10 任务栏最右端的"显示桌面"按钮(TrayShowDesktopButtonWClass)
// @version         1.1
// @author          wk950
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lcomctl32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# 隐藏任务栏"显示桌面"按钮

隐藏 Windows 10 任务栏最右端的"显示桌面"按钮。

* 只支持 Windows 10 / Windows Server 的经典 Win32 任务栏. Windows 11 22H2 及
  之后的 XAML 任务栏请改用商店 mod "Taskbar tray system icon tweaks", 把
  "Show desktop" button width 设为 0.
* 按钮窗口只是被隐藏, 没有从任务栏布局中移除, 因此最右端会留下几个像素的
  空白(本机实测 5px, 深色任务栏上基本看不出来).
* 隐藏后按钮的悬停热区消失, 不能再通过悬停预览桌面, `Win`+`D` 仍然可用.
* 卸载本 mod 会恢复按钮.
* mod 加载时会立即处理已经存在的按钮, 不需要重启 Explorer.

实现方式: hook `CreateWindowExW` 捕获类名为 `TrayShowDesktopButtonWClass` 的
窗口, 创建后立即 `ShowWindow(SW_HIDE)`; 同时枚举现有任务栏 (含副显示器) 上的
按钮做同样处理, 并子类化该窗口, 拦截 `WM_SHOWWINDOW` /
`WM_WINDOWPOSCHANGED`, 防止 Explorer 重新显示它.
*/
// ==/WindhawkModReadme==

#include <windhawk_utils.h>  // 内含 commctrl.h

#define SHOW_DESKTOP_BUTTON_CLASS L"TrayShowDesktopButtonWClass"

void HideShowDesktopButton(HWND hWnd) {
    if (GetWindowLongPtr(hWnd, GWL_STYLE) & WS_VISIBLE) {
        ShowWindow(hWnd, SW_HIDE);
    }
}

LRESULT CALLBACK ShowDesktopButtonSubclassProc(HWND hWnd, UINT uMsg,
                                               WPARAM wParam, LPARAM lParam,
                                               DWORD_PTR dwRefData) {
    switch (uMsg) {
        case WM_SHOWWINDOW:
            if (wParam) {
                // 先让窗口完成显示, 再隐藏, 保证任务栏布局代码拿到的是有效窗口
                DefSubclassProc(hWnd, uMsg, wParam, lParam);
                HideShowDesktopButton(hWnd);
                return 0;
            }
            break;
        case WM_WINDOWPOSCHANGED:
            DefSubclassProc(hWnd, uMsg, wParam, lParam);
            HideShowDesktopButton(hWnd);
            return 0;
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

enum class TrayAction {
    Hide,
    Restore,
};

void ApplyToShowDesktopButton(HWND hButton, TrayAction action) {
    if (action == TrayAction::Hide) {
        WindhawkUtils::SetWindowSubclassFromAnyThread(
            hButton, ShowDesktopButtonSubclassProc, 0);
        HideShowDesktopButton(hButton);
    } else {
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(
            hButton, ShowDesktopButtonSubclassProc);
        ShowWindow(hButton, SW_SHOWNA);
    }
}

BOOL CALLBACK EnumTaskbarProc(HWND hWnd, LPARAM lParam) {
    TrayAction action = static_cast<TrayAction>(lParam);

    WCHAR className[64];
    if (!GetClassNameW(hWnd, className, ARRAYSIZE(className))) {
        return TRUE;
    }

    if (0 != wcscmp(className, L"Shell_TrayWnd") &&
        0 != wcscmp(className, L"Shell_SecondaryTrayWnd")) {
        return TRUE;
    }

    HWND hTrayNotify = FindWindowExW(hWnd, nullptr, L"TrayNotifyWnd", nullptr);
    if (!hTrayNotify) {
        return TRUE;
    }

    HWND hButton =
        FindWindowExW(hTrayNotify, nullptr, SHOW_DESKTOP_BUTTON_CLASS, nullptr);
    if (hButton) {
        ApplyToShowDesktopButton(hButton, action);
    }

    return TRUE;
}

using CreateWindowExW_t = decltype(&CreateWindowExW);
CreateWindowExW_t CreateWindowExW_Original = nullptr;

HWND WINAPI CreateWindowExW_Hook(DWORD dwExStyle, LPCWSTR lpClassName,
                                 LPCWSTR lpWindowName, DWORD dwStyle, int X,
                                 int Y, int nWidth, int nHeight,
                                 HWND hWndParent, HMENU hMenu,
                                 HINSTANCE hInstance, LPVOID lpParam) {
    HWND hWnd = CreateWindowExW_Original(dwExStyle, lpClassName, lpWindowName,
                                         dwStyle, X, Y, nWidth, nHeight,
                                         hWndParent, hMenu, hInstance, lpParam);

    if (hWnd && lpClassName &&
        ((ULONG_PTR)lpClassName & ~(ULONG_PTR)0xffff) &&
        0 == wcscmp(lpClassName, SHOW_DESKTOP_BUTTON_CLASS)) {
        ApplyToShowDesktopButton(hWnd, TrayAction::Hide);
    }

    return hWnd;
}

BOOL Wh_ModInit() {
    if (!WindhawkUtils::SetFunctionHook(CreateWindowExW, CreateWindowExW_Hook,
                                        &CreateWindowExW_Original)) {
        Wh_Log(L"挂钩 CreateWindowExW 失败");
        return FALSE;
    }

    // Explorer 未重启时按钮窗口已经存在, 这里主动处理一次
    EnumWindows(EnumTaskbarProc, static_cast<LPARAM>(TrayAction::Hide));

    return TRUE;
}

void Wh_ModUninit() {
    EnumWindows(EnumTaskbarProc, static_cast<LPARAM>(TrayAction::Restore));
}
