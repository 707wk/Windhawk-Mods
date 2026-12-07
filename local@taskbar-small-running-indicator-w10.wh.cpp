// ==WindhawkMod==
// @id              taskbar-small-running-indicator-w10
// @name            任务栏小运行指示器 (Windows 10)
// @description     把任务栏按钮的满宽运行指示线改为图标下方的小长条, 补齐按钮高亮的顶部两行, 保留系统原生的按钮闪烁
// @version         6.5.1
// @author          giedriuslt, wk950
// @github          https://github.com/giedriuslt
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lgdi32
// ==/WindhawkMod==

// ==WindhawkModSettings==
/*
- IndicatorLength: 8
  $name: 指示条长度
  $description: 非活动窗口指示条的长度(像素), 活动窗口为其 2.5 倍
*/
// ==/WindhawkModSettings==

// ==WindhawkModReadme==
/*
# 任务栏小运行指示器 (Windows 10)

把 Windows 10 任务栏按钮下方那条和按钮等宽的运行指示线, 改成图标正下方的小长条,
并补齐按钮高亮顶部缺失的两行, 让高亮完整覆盖整个按钮. 活动窗口的指示条更宽更亮.
窗口请求注意时保留系统原生的橙色按钮闪烁.

## 工作原理

* hook `CTaskBtnGroup::_DrawBar`, 在原函数绘制前把原生指示条矩形 (`r1/r2/r3`)
  压平成零厚度, 系统因此不再绘制那条满宽的指示线.
* 原函数绘制完成后:
  * 补齐按钮顶部两行. 系统的高亮从指示条区域下方开始绘制, 隐藏指示条后这两行
    会露出任务栏底色.
  * 在图标正下方绘制指示条. 活动窗口 20px 宽, 深色任务栏为白色, 浅色任务栏为
    近黑色; 非活动窗口 8px 宽深灰色. 均为直角矩形. 长度均按设置项缩放.
* 顶部两行在整帧绘制结束 (`ReleaseDC`/`EndPaint`) 时用 `BitBlt` 从按钮内紧邻
  下方整块复制, 连同 32 位像素的 Alpha 通道一起保留. 此时闪烁动画的注意色已
  覆盖按钮主体, 复制到的就是最终颜色, 所以进度条、活动高亮、悬停、闪烁和自定义
  任务栏颜色都能自动跟随, 不需要按状态配置颜色. 如果在 `_DrawBar` 内立即复制,
  闪烁时顶部两行会停留在动画叠加前的纯 attention 色, 与主体产生色差. 注意不能
  用 `GetPixel` + `FillRect`: 那样会丢 Alpha, 颜色比实际偏暗 20-30 级.
* 指示条水平中心按"按钮左边缘 + 22px"定位(按 DPI 缩放), 与该按钮图标中心对齐.
* 监听 `EVENT_SYSTEM_FOREGROUND`, 活动窗口切换时主动刷新任务栏, 避免按钮停留在
  旧状态直到鼠标划过.
* 深色/浅色主题通过注册表 `SystemUsesLightTheme` 区分.
* 不修改系统的闪烁 (attention) 状态, 窗口请求注意时按钮照常变橙并闪烁, 顶部两行
  和指示条都会跟随当前帧的配色.

## 设置

* **指示条长度**: 非活动窗口指示条长度(像素), 活动窗口为其 2.5 倍.

## 限制

* 只支持原生 Windows 10 任务栏(水平, 顶部或底部). 不支持 Windows 11 的 XAML
  任务栏、ExplorerPatcher 经典任务栏和垂直任务栏.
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

std::atomic<int> g_indicatorLength{8};

constexpr int kMinIndicatorLength = 4;
constexpr int kIndicatorIconOffset = 22;
constexpr int kIndicatorHeight = 2;
constexpr int kIndicatorGap = 2;

constexpr int kMaxTrackedButtons = 64;

/* Top row fills are queued in _DrawBar and applied at the end of the paint
   pass. The attention animation paints over the button after _DrawBar, so
   copying the rows right away would keep the pre-animation color. */
struct TopFillRequest {
    RECT buttonRect;
    int srcY;
    int height;
};

thread_local TopFillRequest tl_pendingTopFills[kMaxTrackedButtons];
thread_local int tl_pendingTopFillCount = 0;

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
    // outside of _DrawBar, so it can not be extended here. Copy the pixel rows
    // right below the top rows as a block once the paint pass is over, so that
    // layers painted after _DrawBar (the flashing attention animation) are
    // included. BitBlt keeps the source pixels as they are, including any
    // alpha, unlike GetPixel + FillRect which loses it.
    int gapHeight = pRenderInfo->r1.bottom - pRenderInfo->r1.top;
    int srcY = buttonRect.top + gapHeight;
    if (gapHeight > 0 && gapHeight < 10 && srcY < buttonRect.bottom)
    {
        int height = gapHeight;
        if (srcY + height > buttonRect.bottom)
        {
            height = buttonRect.bottom - srcY;
        }

        if (tl_pendingTopFillCount < kMaxTrackedButtons)
        {
            tl_pendingTopFills[tl_pendingTopFillCount++] =
                {buttonRect, srcY, height};
        }
    }

    int indicatorLength = g_indicatorLength.load();
    if (active)
    {
        indicatorLength = indicatorLength * 5 / 2;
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
        color = light ? RGB(0x50, 0x50, 0x50) : RGB(0x98, 0x98, 0x98);
    }

    HBRUSH brush = CreateSolidBrush(color);
    if (brush)
    {
        FillRect(hdc, &bar, brush);
        DeleteObject(brush);
    }
}

static void FlushPendingTopFills(HWND hwnd, HDC hdc)
{
    if (tl_pendingTopFillCount == 0 || !hdc)
    {
        return;
    }

    wchar_t className[32];
    if (!GetClassNameW(hwnd, className, ARRAYSIZE(className)) ||
        wcscmp(className, L"MSTaskListWClass"))
    {
        return;
    }

    int count = tl_pendingTopFillCount;
    tl_pendingTopFillCount = 0;
    for (int i = 0; i < count; i++)
    {
        const TopFillRequest &request = tl_pendingTopFills[i];
        const RECT &buttonRect = request.buttonRect;
        BitBlt(hdc, buttonRect.left, buttonRect.top,
               buttonRect.right - buttonRect.left, request.height, hdc,
               buttonRect.left, request.srcY, SRCCOPY);
    }
}

/* The taskbar paints its buttons with a window DC obtained by GetDC, so the
   top rows are filled right before that DC is released */
typedef int (WINAPI *ReleaseDC_t)(HWND, HDC);
ReleaseDC_t ReleaseDC_orig;

int WINAPI ReleaseDC_hook(HWND hwnd, HDC hdc)
{
    FlushPendingTopFills(hwnd, hdc);
    return ReleaseDC_orig(hwnd, hdc);
}

/* Kept as a fallback for paint passes that do use BeginPaint/EndPaint */
typedef BOOL (WINAPI *EndPaint_t)(HWND, const PAINTSTRUCT *);
EndPaint_t EndPaint_orig;

BOOL WINAPI EndPaint_hook(HWND hwnd, const PAINTSTRUCT *pPaintStruct)
{
    if (pPaintStruct)
    {
        FlushPendingTopFills(hwnd, pPaintStruct->hdc);
    }
    return EndPaint_orig(hwnd, pPaintStruct);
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
    HWND hwnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (hwnd) hwnd = FindWindowExW(hwnd, nullptr, L"RebarWindow32", nullptr);
    if (hwnd) hwnd = FindWindowExW(hwnd, nullptr, L"MSTaskSwWClass", nullptr);
    if (hwnd) hwnd = FindWindowExW(hwnd, nullptr, L"MSTaskListWClass", nullptr);
    if (hwnd) InvalidateRect(hwnd, nullptr, false);
}

/* Redraw the taskbar when the foreground window changes, otherwise buttons
   keep their cached look until the mouse hovers over them */
static HWINEVENTHOOK g_foregroundHook = nullptr;

static void CALLBACK ForegroundEventProc(
    HWINEVENTHOOK,
    DWORD event,
    HWND,
    LONG idObject,
    LONG,
    DWORD,
    DWORD)
{
    if (event != EVENT_SYSTEM_FOREGROUND || idObject != OBJID_WINDOW)
    {
        return;
    }

    g_themeCached = false;
    RefreshTaskListWnd();
}

/* The mod only works with the native Windows 10 taskbar, so check the OS
   build. RtlGetVersion reports the real build without needing a manifest. */
static bool IsWin10()
{
    typedef LONG (WINAPI *RtlGetVersion_t)(OSVERSIONINFOW *);

    auto rtlGetVersion = (RtlGetVersion_t)GetProcAddress(
        GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (!rtlGetVersion)
    {
        return false;
    }

    OSVERSIONINFOW versionInfo = {};
    versionInfo.dwOSVersionInfoSize = sizeof(versionInfo);
    if (rtlGetVersion(&versionInfo) != 0)
    {
        return false;
    }

    Wh_Log(L"Version: %lu.%lu.%lu", versionInfo.dwMajorVersion,
           versionInfo.dwMinorVersion, versionInfo.dwBuildNumber);

    return versionInfo.dwMajorVersion == 10 &&
           versionInfo.dwBuildNumber < 22000;
}

void LoadSettings()
{
    int indicatorLength = Wh_GetIntSetting(L"IndicatorLength");
    if (indicatorLength < kMinIndicatorLength)
    {
        indicatorLength = kMinIndicatorLength;
    }
    g_indicatorLength = indicatorLength;
}

BOOL Wh_ModInit(void)
{
    LoadSettings();

    if (!IsWin10())
    {
        Wh_Log(L"Only the native Windows 10 taskbar is supported");
        return FALSE;
    }

    if (!HookWin10TaskbarSymbols())
    {
        return FALSE;
    }

    // EndPaint only covers paint passes that do not use GetDC/ReleaseDC, so a
    // failure here must not prevent the mod from loading
    EndPaint_t endPaint =
        (EndPaint_t)GetProcAddress(GetModuleHandleW(L"user32.dll"), "EndPaint");
    if (!endPaint ||
        !WindhawkUtils::SetFunctionHook(endPaint, EndPaint_hook, &EndPaint_orig))
    {
        Wh_Log(L"Failed to hook EndPaint");
    }

    ReleaseDC_t releaseDC =
        (ReleaseDC_t)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ReleaseDC");
    if (!releaseDC ||
        !WindhawkUtils::SetFunctionHook(releaseDC, ReleaseDC_hook, &ReleaseDC_orig))
    {
        Wh_Log(L"Failed to hook ReleaseDC");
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

    RefreshTaskListWnd();
}
