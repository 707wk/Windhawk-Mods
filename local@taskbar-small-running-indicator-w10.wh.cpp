// ==WindhawkMod==
// @id              taskbar-small-running-indicator-w10
// @name            任务栏小运行指示器 (Windows 10)
// @description     把任务栏按钮的满宽运行指示线改为图标下方的小长条, 并补齐按钮高亮的顶部两行
// @version         5.3.0
// @author          giedriuslt, wk950
// @github          https://github.com/giedriuslt
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lgdi32 -lversion
// ==/WindhawkMod==

// ==WindhawkModSettings==
/*
- IndicatorLength: 16
  $name: 指示条长度
  $description: 非活动窗口指示条的长度(像素), 活动窗口为其 1.5 倍
- DarkActiveColor: "#525252"
  $name: 深色主题 - 活动窗口
  $description: 顶部两行的颜色, 十六进制 RGB
- DarkActiveHoverColor: "#636363"
  $name: 深色主题 - 活动窗口悬停
  $description: 顶部两行的颜色, 十六进制 RGB
- DarkInactiveHoverColor: "#3C3C3C"
  $name: 深色主题 - 非活动窗口悬停
  $description: 顶部两行的颜色, 十六进制 RGB
- LightActiveColor: "#525252"
  $name: 浅色主题 - 活动窗口
  $description: 顶部两行的颜色, 十六进制 RGB
- LightActiveHoverColor: "#636363"
  $name: 浅色主题 - 活动窗口悬停
  $description: 顶部两行的颜色, 十六进制 RGB
- LightInactiveHoverColor: "#3C3C3C"
  $name: 浅色主题 - 非活动窗口悬停
  $description: 顶部两行的颜色, 十六进制 RGB
*/
// ==/WindhawkModSettings==

// ==WindhawkModReadme==
/*
# 任务栏小运行指示器 (Windows 10)

把 Windows 10 任务栏按钮下方那条和按钮等宽的运行指示线, 改成图标正下方的小长条,
并补齐按钮高亮顶部缺失的两行, 让高亮完整覆盖整个按钮. 活动窗口的指示条更宽更亮.

## 工作原理

* hook `CTaskBtnGroup::_DrawBar`, 在原函数绘制前把原生指示条矩形 (`r1/r2/r3`)
  压平成零厚度, 系统因此不再绘制那条满宽的指示线.
* 原函数绘制完成后:
  * 补齐按钮顶部两行. 系统的高亮从指示条区域下方开始绘制, 隐藏指示条后这两行
    会露出任务栏底色.
  * 在图标正下方绘制指示条. 活动窗口 24px 宽白色, 非活动窗口 16px 宽灰色,
    均为直角矩形.
* 指示条水平中心按"按钮左边缘 + 22px"定位(按 DPI 缩放), 与该按钮图标中心对齐.
* 监听 `EVENT_SYSTEM_FOREGROUND`, 活动窗口切换时主动刷新任务栏, 避免按钮停留在
  旧状态直到鼠标划过.
* 深色/浅色主题通过注册表 `SystemUsesLightTheme` 区分.

## 限制

* 只支持原生 Windows 10 任务栏(水平, 顶部或底部). 不支持 Windows 11 的 XAML
  任务栏、ExplorerPatcher 经典任务栏和垂直任务栏.
* 顶部两行使用固定颜色, 不随强调色或自定义任务栏颜色自动变化. 换主题或改了
  任务栏颜色后, 在设置里按实测值调整浅色/深色两组颜色即可.
* 指示条位置按 DPI 缩放; 如果任务栏使用小图标, 代码里的 `kIndicatorIconOffset`
  需要相应调整.
* 原生进度条和闪烁效果仍由系统绘制, 但原生指示条矩形会被隐藏.

## 安装

1. 打开 Windhawk, 点击"创建新 mod".
2. 把本文件内容粘贴到编辑器, 点击"编译 mod".
3. 编译成功后点击"安装 mod".
*/
// ==/WindhawkModReadme==

#include <windhawk_utils.h>

#include <psapi.h>

#include <atomic>
#include <cstddef>
#include <cwchar>

#ifdef _WIN64
#define CALCON __cdecl
#define SCALCON L"__cdecl"
#else
#define CALCON __thiscall
#define SCALCON L"__thiscall"
#endif

enum class WinVersion {
    Unsupported,
    Win10,
    Win11,
    Win11_24H2,
};

WinVersion g_winVersion;

std::atomic<int> g_indicatorLength{16};

std::atomic<COLORREF> g_darkActive{RGB(0x52, 0x52, 0x52)};
std::atomic<COLORREF> g_darkActiveHover{RGB(0x63, 0x63, 0x63)};
std::atomic<COLORREF> g_darkInactiveHover{RGB(0x3C, 0x3C, 0x3C)};
std::atomic<COLORREF> g_lightActive{RGB(0x52, 0x52, 0x52)};
std::atomic<COLORREF> g_lightActiveHover{RGB(0x63, 0x63, 0x63)};
std::atomic<COLORREF> g_lightInactiveHover{RGB(0x3C, 0x3C, 0x3C)};

constexpr int kMinIndicatorLength = 4;
constexpr int kIndicatorIconOffset = 22;
constexpr int kIndicatorHeight = 2;
constexpr int kIndicatorGap = 2;

typedef struct tagBUTTONRENDERINFO {
    DWORD flags;              // 0x00, unknown flags
    RECT buttonRect;          // 0x04, button rectangle for the current draw pass
    unsigned char data[0x80]; // 0x14 - 0x93, unknown data
    RECT r1; // Size of the main running indicator rectangle 
    RECT r2; // Size of the additional running indicators
    RECT r3;
} BUTTONRENDERINFO, *PBUTTONRENDERINFO;

static_assert(offsetof(BUTTONRENDERINFO, r1) == 0x94);

typedef struct tagBUTTONRENDERINFOSTATES {
    unsigned char data[12];
} BUTTONRENDERINFOSTATES, *PBUTTONRENDERINFOSTATES;

static int g_cachedDpi = 0;

static int GetDpi()
{
    if (g_cachedDpi == 0)
    {
        HDC hdc = GetDC(nullptr);
        int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(nullptr, hdc);
        g_cachedDpi = dpi > 0 ? dpi : 96;
    }
    return g_cachedDpi;
}

static bool g_themeCached = false;
static bool g_lightTheme = false;

static bool IsLightTheme()
{
    if (!g_themeCached)
    {
        DWORD value = 0;
        DWORD size = sizeof(value);
        HKEY key;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
                          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                          0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
        {
            RegQueryValueExW(key, L"SystemUsesLightTheme", nullptr, nullptr,
                             (LPBYTE)&value, &size);
            RegCloseKey(key);
        }
        g_lightTheme = value != 0;
        g_themeCached = true;
    }
    return g_lightTheme;
}

static void FillSolidRect(HDC hdc, const RECT &rect, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    if (brush)
    {
        FillRect(hdc, &rect, brush);
        DeleteObject(brush);
    }
}

/* Collapse a rectangle to zero thickness, keeping its span so that the
   original drawing code still sees a valid indicator area */
static void FlattenRect(RECT &rect)
{
    if (rect.right - rect.left >= rect.bottom - rect.top)
    {
        if (rect.bottom > rect.top)
        {
            rect.bottom = rect.top;
        }
    }
    else if (rect.right > rect.left)
    {
        rect.right = rect.left;
    }
}

/* Find the task list window of the main taskbar */
static HWND GetTaskListWindow()
{
    HWND hwndTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!hwndTray)
    {
        return nullptr;
    }
    HWND hwndRebar = FindWindowExW(hwndTray, nullptr, L"RebarWindow32", nullptr);
    if (!hwndRebar)
    {
        return nullptr;
    }
    HWND hwndTaskBand = FindWindowExW(hwndRebar, nullptr, L"MSTaskSwWClass", nullptr);
    if (!hwndTaskBand)
    {
        return nullptr;
    }
    return FindWindowExW(hwndTaskBand, nullptr, L"MSTaskListWClass", nullptr);
}

/* Check whether the mouse cursor is over the given taskbar button */
static bool IsCursorOverButton(const RECT &buttonRect)
{
    POINT pt;
    if (!GetCursorPos(&pt))
    {
        return false;
    }

    HWND hwndTaskList = GetTaskListWindow();
    if (!hwndTaskList)
    {
        return false;
    }

    if (!ScreenToClient(hwndTaskList, &pt))
    {
        return false;
    }

    RECT rect = buttonRect;
    return PtInRect(&rect, pt) != 0;
}

/* Draw the running indicator and the active button highlight */
typedef void (* CALCON CTaskBtnGroup__DrawBar_t)(void *, HDC, const BUTTONRENDERINFO *, const BUTTONRENDERINFOSTATES *);
CTaskBtnGroup__DrawBar_t CTaskBtnGroup__DrawBar_orig;
void CALCON CTaskBtnGroup__DrawBar_hook(
    void *pThis,
    HDC hdc,
    const BUTTONRENDERINFO *pRenderInfo,
    const BUTTONRENDERINFOSTATES *pRenderStates
)
{
    const bool active = pRenderStates->data[2] != 0;
    const bool light = IsLightTheme();
    const int dpi = GetDpi();
    const RECT &buttonRect = pRenderInfo->buttonRect;
    const bool validRect =
        buttonRect.right > buttonRect.left &&
        buttonRect.bottom > buttonRect.top;

    BUTTONRENDERINFO renderInfo = *pRenderInfo;
    FlattenRect(renderInfo.r1);
    FlattenRect(renderInfo.r2);
    FlattenRect(renderInfo.r3);

    CTaskBtnGroup__DrawBar_orig(pThis, hdc, &renderInfo, pRenderStates);

    if (!validRect)
    {
        return;
    }

    // The native highlight starts below the indicator area and is drawn
    // outside of _DrawBar, so it can not be extended here. Screen sampling
    // always lags one frame, so the measured native colors are used with the
    // brightening offset compensated.
    int gapHeight = pRenderInfo->r1.bottom - pRenderInfo->r1.top;
    if (gapHeight > 0 && gapHeight < 10)
    {
        bool hover = IsCursorOverButton(buttonRect);
        if (active || hover)
        {
            COLORREF target;
            if (light)
            {
                target = active ? (hover ? g_lightActiveHover.load() : g_lightActive.load())
                                : g_lightInactiveHover.load();
            }
            else
            {
                target = active ? (hover ? g_darkActiveHover.load() : g_darkActive.load())
                                : g_darkInactiveHover.load();
            }

            int r = (int)GetRValue(target) - 40;
            int g = (int)GetGValue(target) - 40;
            int b = (int)GetBValue(target) - 40;
            if (r < 0) r = 0;
            if (g < 0) g = 0;
            if (b < 0) b = 0;

            RECT gapRect = {
                buttonRect.left,
                buttonRect.top,
                buttonRect.right,
                buttonRect.top + gapHeight
            };
            FillSolidRect(hdc, gapRect, RGB(r, g, b));
        }
    }

    int indicatorLength = g_indicatorLength.load();
    if (active)
    {
        indicatorLength = indicatorLength * 3 / 2;
    }

    // A pinned button without running windows has no indicator rectangle, do
    // not draw the bar for it
    if (pRenderInfo->r1.right <= pRenderInfo->r1.left ||
        pRenderInfo->r1.bottom <= pRenderInfo->r1.top)
    {
        return;
    }

    int width = MulDiv(indicatorLength, dpi, 96);
    int height = MulDiv(kIndicatorHeight, dpi, 96);
    int gap = MulDiv(kIndicatorGap, dpi, 96);
    int centerX = buttonRect.left + MulDiv(kIndicatorIconOffset, dpi, 96);
    int top = buttonRect.bottom - gap - height;

    RECT bar = {
        centerX - width / 2,
        top,
        centerX + width / 2,
        top + height
    };
    if (bar.left < buttonRect.left)
    {
        bar.left = buttonRect.left;
    }
    if (bar.right > buttonRect.right)
    {
        bar.right = buttonRect.right;
    }

    COLORREF color;
    if (active)
    {
        color = light ? RGB(0x20, 0x20, 0x20) : RGB(0xFF, 0xFF, 0xFF);
    }
    else
    {
        color = light ? RGB(0x90, 0x90, 0x90) : RGB(0xD8, 0xD8, 0xD8);
    }

    FillSolidRect(hdc, bar, color);
}

bool HookWin10TaskbarSymbols()
{
    WindhawkUtils::SYMBOL_HOOK explorerExeHooks[] = {
        {
            {
                L"private: void "
                SCALCON
                L" CTaskBtnGroup::_DrawBar(struct HDC__ *,struct BUTTONRENDERINFO const &,struct BUTTONRENDERINFOSTATES const &)"
            },
            (void **)&CTaskBtnGroup__DrawBar_orig,
            (void *)CTaskBtnGroup__DrawBar_hook,
            FALSE
        }
    };

    return WindhawkUtils::HookSymbols(GetModuleHandle(nullptr), explorerExeHooks, ARRAYSIZE(explorerExeHooks));
}
void RefreshTaskListWnd()
{
    HWND hwndTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (hwndTray)
    {
        HWND hwndRebar = FindWindowExW(hwndTray, nullptr, L"RebarWindow32", nullptr);
        if (hwndRebar)
        {
            HWND hwndTaskBand = FindWindowExW(hwndRebar, nullptr, L"MSTaskSwWClass", nullptr);
            if (hwndTaskBand)
            {
                HWND hwndTaskListWnd = FindWindowExW(hwndTaskBand, nullptr, L"MSTaskListWClass", nullptr);
                if (hwndTaskListWnd)
                {
                    InvalidateRect(hwndTaskListWnd, nullptr, false);
                }
            }
        }
    }
}

static HANDLE g_initialRefreshTimer = nullptr;

static void CALLBACK InitialRefreshCallback(PVOID, BOOLEAN)
{
    RefreshTaskListWnd();
    if (g_initialRefreshTimer)
    {
        DeleteTimerQueueTimer(nullptr, g_initialRefreshTimer, nullptr);
        g_initialRefreshTimer = nullptr;
    }
}

static HWINEVENTHOOK g_foregroundHook = nullptr;
static HANDLE g_delayedRefreshTimer = nullptr;

static void CALLBACK DelayedRefreshCallback(PVOID, BOOLEAN)
{
    RefreshTaskListWnd();
    if (g_delayedRefreshTimer)
    {
        DeleteTimerQueueTimer(nullptr, g_delayedRefreshTimer, nullptr);
        g_delayedRefreshTimer = nullptr;
    }
}

/* Redraw the taskbar when the foreground window changes. The delayed second
   redraw lets the next draw sample the updated screen colors. */
static void CALLBACK ForegroundEventProc(
    HWINEVENTHOOK hWinEventHook,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD dwEventThread,
    DWORD dwmsEventTime)
{
    if (event != EVENT_SYSTEM_FOREGROUND || idObject != OBJID_WINDOW)
    {
        return;
    }
    g_themeCached = false;
    (void)hWinEventHook;
    (void)hwnd;
    (void)idChild;
    (void)dwEventThread;
    (void)dwmsEventTime;

    RefreshTaskListWnd();

    if (g_delayedRefreshTimer)
    {
        DeleteTimerQueueTimer(nullptr, g_delayedRefreshTimer, nullptr);
        g_delayedRefreshTimer = nullptr;
    }
    CreateTimerQueueTimer(&g_delayedRefreshTimer, nullptr, DelayedRefreshCallback,
                          nullptr, 150, 0, WT_EXECUTEONLYONCE);
}

VS_FIXEDFILEINFO* GetModuleVersionInfo(HMODULE hModule, UINT* puPtrLen)
{
    void* pFixedFileInfo = nullptr;
    UINT uPtrLen = 0;

    HRSRC hResource = FindResource(hModule, MAKEINTRESOURCE(VS_VERSION_INFO), RT_VERSION);
    if (hResource)
    {
        HGLOBAL hGlobal = LoadResource(hModule, hResource);
        if (hGlobal)
        {
            void* pData = LockResource(hGlobal);
            if (pData)
            {
                if (!VerQueryValue(pData, L"\\", &pFixedFileInfo, &uPtrLen) || uPtrLen == 0)
                {
                    pFixedFileInfo = nullptr;
                    uPtrLen = 0;
                }
            }
        }
    }

    if (puPtrLen)
    {
        *puPtrLen = uPtrLen;
    }

    return (VS_FIXEDFILEINFO*)pFixedFileInfo;
}

WinVersion GetExplorerVersion()
{
    VS_FIXEDFILEINFO* fixedFileInfo = GetModuleVersionInfo(nullptr, nullptr);
    if (!fixedFileInfo)
    {
        return WinVersion::Unsupported;
    }

    WORD major = HIWORD(fixedFileInfo->dwFileVersionMS);
    WORD minor = LOWORD(fixedFileInfo->dwFileVersionMS);
    WORD build = HIWORD(fixedFileInfo->dwFileVersionLS);
    WORD qfe = LOWORD(fixedFileInfo->dwFileVersionLS);

    Wh_Log(L"Version: %u.%u.%u.%u", major, minor, build, qfe);

    switch (major)
    {
        case 10:
            if (build < 22000)
            {
                return WinVersion::Win10;
            }
            else if (build < 26100)
            {
                return WinVersion::Win11;
            }
            else
            {
                return WinVersion::Win11_24H2;
            }
            break;
    }

    return WinVersion::Unsupported;
}

static COLORREF ParseColorSetting(PCWSTR name, COLORREF fallback)
{
    PCWSTR value = Wh_GetStringSetting(name);
    if (!value)
    {
        return fallback;
    }

    PCWSTR p = value;
    while (*p == L' ' || *p == L'\t' || *p == L'#')
    {
        p++;
    }

    wchar_t *end = nullptr;
    unsigned long parsed = wcstoul(p, &end, 16);
    COLORREF result = fallback;
    if (end != p && parsed <= 0xFFFFFF)
    {
        result = RGB((parsed >> 16) & 0xFF, (parsed >> 8) & 0xFF, parsed & 0xFF);
    }

    Wh_FreeStringSetting(value);
    return result;
}

void LoadSettings()
{
    int indicatorLength = Wh_GetIntSetting(L"IndicatorLength");
    if (indicatorLength < kMinIndicatorLength)
    {
        indicatorLength = kMinIndicatorLength;
    }
    g_indicatorLength = indicatorLength;

    g_darkActive = ParseColorSetting(L"DarkActiveColor", RGB(0x52, 0x52, 0x52));
    g_darkActiveHover = ParseColorSetting(L"DarkActiveHoverColor", RGB(0x63, 0x63, 0x63));
    g_darkInactiveHover = ParseColorSetting(L"DarkInactiveHoverColor", RGB(0x3C, 0x3C, 0x3C));
    g_lightActive = ParseColorSetting(L"LightActiveColor", RGB(0x52, 0x52, 0x52));
    g_lightActiveHover = ParseColorSetting(L"LightActiveHoverColor", RGB(0x63, 0x63, 0x63));
    g_lightInactiveHover = ParseColorSetting(L"LightInactiveHoverColor", RGB(0x3C, 0x3C, 0x3C));
}

BOOL Wh_ModInit(void)
{
    LoadSettings();

    g_winVersion = GetExplorerVersion();
    if (g_winVersion == WinVersion::Unsupported)
    {
        Wh_Log(L"Unsupported Windows version");
        return FALSE;
    }

    if (g_winVersion != WinVersion::Win10)
    {
        Wh_Log(L"Only the native Windows 10 taskbar is supported");
        return FALSE;
    }

    if (!HookWin10TaskbarSymbols())
    {
        return FALSE;
    }

    g_foregroundHook = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, ForegroundEventProc, 0, 0, WINEVENT_INCONTEXT);
    if (!g_foregroundHook)
    {
        Wh_Log(L"SetWinEventHook failed");
    }

    return TRUE;
}

void Wh_ModAfterInit()
{
    RefreshTaskListWnd();

    // The first invalidation may still use the cached button state, refresh
    // once more shortly after
    CreateTimerQueueTimer(&g_initialRefreshTimer, nullptr, InitialRefreshCallback,
                          nullptr, 300, 0, WT_EXECUTEONLYONCE);
}

void Wh_ModSettingsChanged()
{
    LoadSettings();
    RefreshTaskListWnd();
}

void Wh_ModUninit()
{
    if (g_foregroundHook)
    {
        UnhookWinEvent(g_foregroundHook);
        g_foregroundHook = nullptr;
    }
    if (g_initialRefreshTimer)
    {
        DeleteTimerQueueTimer(nullptr, g_initialRefreshTimer, nullptr);
        g_initialRefreshTimer = nullptr;
    }
    if (g_delayedRefreshTimer)
    {
        DeleteTimerQueueTimer(nullptr, g_delayedRefreshTimer, nullptr);
        g_delayedRefreshTimer = nullptr;
    }

    RefreshTaskListWnd();
}
