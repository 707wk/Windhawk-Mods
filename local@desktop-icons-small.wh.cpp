// ==WindhawkMod==
// @id              desktop-icons-small
// @name            桌面图标：小图标
// @description     将桌面图标设置为小图标（复刻 desktop listview.exe 的效果）
// @version         1.0
// @author          wk950
// @include         explorer.exe
// @architecture    x86-64
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# 桌面图标：小图标

把桌面图标的视图设置为“小图标”，效果等同于运行一次 `desktop listview.exe`。

实现方式与该老工具完全一致：找到桌面上的列表视图窗口（`SysListView32`，标题为
`FolderView`），只修改其窗口样式（`GWL_STYLE`）中的视图位为 `LVS_SMALLICON`。
除此之外不做任何事：

* 不移动、不缩放桌面窗口（仍覆盖整个虚拟桌面）；
* 不修改 `LVS_NOSCROLL`（保留桌面“禁止滚动”样式）；
* 不设置列宽 / 图标间距；
* 不修改扩展样式。

每次 Explorer 启动（桌面窗口创建）后会应用一次；卸载本 mod 时会恢复原来的
图标视图。

注意：不要与其它会修改桌面图标视图的 mod（如 “Desktop icons view”）或自动
运行 `desktop listview.exe` 的 mod 同时启用，多个工具会互相覆盖。

如需临时切回大图标，可在桌面右键菜单中更改（重启 Explorer 后本 mod 会再次
把视图设为小图标）。
*/
// ==/WindhawkModReadme==

#include <commctrl.h>

HWND FindChild(HWND parent, LPCWSTR cls, LPCWSTR win) {
    if (parent == nullptr) {
        return nullptr;
    }
    return FindWindowEx(parent, nullptr, cls, win);
}

bool IsFolderViewWnd(HWND hWnd) {
    WCHAR buffer[64];

    if (!GetClassName(hWnd, buffer, ARRAYSIZE(buffer)) ||
        _wcsicmp(buffer, L"SysListView32")) {
        return false;
    }

    if (!GetWindowText(hWnd, buffer, ARRAYSIZE(buffer)) ||
        _wcsicmp(buffer, L"FolderView")) {
        return false;
    }

    HWND hParentWnd = GetAncestor(hWnd, GA_PARENT);
    if (!hParentWnd) {
        return false;
    }

    if (!GetClassName(hParentWnd, buffer, ARRAYSIZE(buffer)) ||
        _wcsicmp(buffer, L"SHELLDLL_DefView")) {
        return false;
    }

    if (GetWindowTextLength(hParentWnd) > 0) {
        return false;
    }

    HWND hParentWnd2 = GetAncestor(hParentWnd, GA_PARENT);
    if (!hParentWnd2) {
        return false;
    }

    if ((!GetClassName(hParentWnd2, buffer, ARRAYSIZE(buffer)) ||
         _wcsicmp(buffer, L"Progman")) &&
        hParentWnd2 != GetShellWindow()) {
        return false;
    }

    return true;
}

HWND GetFolderViewWnd() {
    HWND hFolderFolderViewWnd =
        FindChild(FindChild(GetShellWindow(), L"SHELLDLL_DefView", L""),
                  L"SysListView32", L"FolderView");
    if (!hFolderFolderViewWnd) {
        return nullptr;
    }

    DWORD dwProcessId = 0;
    if (!GetWindowThreadProcessId(hFolderFolderViewWnd, &dwProcessId) ||
        dwProcessId != GetCurrentProcessId()) {
        return nullptr;
    }

    return hFolderFolderViewWnd;
}

// 本 mod 修改前的桌面图标视图类型（LVS_ICON/LVS_SMALLICON/...）；
// 若本 mod 尚未修改过则为 -1。
int g_previousViewType = -1;
UINT g_applyTimer = 0;
HWND g_pendingFolderViewWnd = nullptr;

void SetSmallIconsView(HWND hFolderViewWnd) {
    LONG_PTR style = GetWindowLongPtr(hFolderViewWnd, GWL_STYLE);
    int viewType = (int)(style & LVS_TYPEMASK);
    if (viewType == LVS_SMALLICON) {
        return;
    }

    if (g_previousViewType == -1) {
        g_previousViewType = viewType;
    }

    Wh_Log(L"设置桌面图标视图: %d -> %d", viewType, LVS_SMALLICON);
    SetWindowLongPtr(hFolderViewWnd, GWL_STYLE,
                     (style & ~(LONG_PTR)LVS_TYPEMASK) | LVS_SMALLICON);
}

void RestoreView(HWND hFolderViewWnd) {
    if (g_previousViewType == -1) {
        return;
    }

    LONG_PTR style = GetWindowLongPtr(hFolderViewWnd, GWL_STYLE);
    if ((int)(style & LVS_TYPEMASK) != g_previousViewType) {
        Wh_Log(L"恢复桌面图标视图: %d", g_previousViewType);
        SetWindowLongPtr(hFolderViewWnd, GWL_STYLE,
                         (style & ~(LONG_PTR)LVS_TYPEMASK) | g_previousViewType);
    }

    g_previousViewType = -1;
}

void CALLBACK ApplyTimerProc(HWND hWnd,
                             UINT uMsg,
                             UINT_PTR idEvent,
                             DWORD dwTime) {
    Wh_Log(L">");
    KillTimer(nullptr, g_applyTimer);
    g_applyTimer = 0;

    HWND hFolderViewWnd = g_pendingFolderViewWnd;
    g_pendingFolderViewWnd = nullptr;
    if (hFolderViewWnd && IsWindow(hFolderViewWnd)) {
        SetSmallIconsView(hFolderViewWnd);
    }
}

using CreateWindowExW_t = decltype(&CreateWindowExW);
CreateWindowExW_t CreateWindowExW_Original;

HWND WINAPI CreateWindowExW_Hook(DWORD dwExStyle,
                                 LPCWSTR lpClassName,
                                 LPCWSTR lpWindowName,
                                 DWORD dwStyle,
                                 int X,
                                 int Y,
                                 int nWidth,
                                 int nHeight,
                                 HWND hWndParent,
                                 HMENU hMenu,
                                 HINSTANCE hInstance,
                                 PVOID lpParam) {
    HWND hWnd = CreateWindowExW_Original(dwExStyle, lpClassName, lpWindowName,
                                         dwStyle, X, Y, nWidth, nHeight,
                                         hWndParent, hMenu, hInstance, lpParam);
    if (!hWnd || !IsFolderViewWnd(hWnd)) {
        return hWnd;
    }

    Wh_Log(L"FolderView 窗口已创建: %08X", (DWORD)(ULONG_PTR)hWnd);

    // 给 Explorer 一点时间完成桌面初始化，否则修改可能被覆盖。
    if (g_applyTimer) {
        KillTimer(nullptr, g_applyTimer);
    }
    g_pendingFolderViewWnd = hWnd;
    g_applyTimer = SetTimer(nullptr, 0, 1000, ApplyTimerProc);

    return hWnd;
}

BOOL Wh_ModInit() {
    Wh_Log(L">");

    Wh_SetFunctionHook((void*)CreateWindowExW, (void*)CreateWindowExW_Hook,
                       (void**)&CreateWindowExW_Original);

    return TRUE;
}

void Wh_ModAfterInit() {
    Wh_Log(L">");

    // 如果 mod 是在 Explorer 启动之后才加载的，桌面窗口可能已经存在。
    if (HWND hFolderViewWnd = GetFolderViewWnd()) {
        SetSmallIconsView(hFolderViewWnd);
    }
}

void Wh_ModUninit() {
    Wh_Log(L">");

    if (g_applyTimer) {
        KillTimer(nullptr, g_applyTimer);
        g_applyTimer = 0;
    }
    g_pendingFolderViewWnd = nullptr;

    if (HWND hFolderViewWnd = GetFolderViewWnd()) {
        RestoreView(hFolderViewWnd);
    }
}
