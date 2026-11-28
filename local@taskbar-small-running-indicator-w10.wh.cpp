// ==WindhawkMod==
// @id              taskbar-small-running-indicator-w10
// @name            任务栏小运行指示器 (Windows 10)
// @description     把任务栏按钮的满宽运行指示线改为图标下方的小长条, 补齐按钮高亮的顶部两行, 并可关闭按钮闪烁
// @version         6.4.11
// @author          giedriuslt, wk950
// @github          https://github.com/giedriuslt
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lgdi32 -lversion
// ==/WindhawkMod==

// ==WindhawkModSettings==
/*
- IndicatorLength: 8
  $name: 指示条长度
  $description: 非活动窗口指示条的长度(像素), 活动窗口为其 2.5 倍
- EnableFlashing: false
  $name: 保留按钮闪烁
  $description: 开启后任务栏按钮仍会在窗口请求注意时变成橙色并闪烁; 关闭时按钮保持正常配色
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
  * 在图标正下方绘制指示条. 活动窗口 20px 宽, 深色任务栏为白色, 浅色任务栏为
    近黑色; 非活动窗口 8px 宽深灰色. 均为直角矩形. 长度均按设置项缩放.
* 顶部两行用 `BitBlt` 从按钮内紧邻下方整块复制, 连同 32 位像素的 Alpha 通道
  一起保留, 因此进度条、活动高亮、悬停和自定义任务栏颜色都能自动跟随, 不需要
  按状态配置颜色. 注意不能用 `GetPixel` + `FillRect`: 那样会丢 Alpha, 颜色比
  实际偏暗 20-30 级.
* 指示条水平中心按"按钮左边缘 + 22px"定位(按 DPI 缩放), 与该按钮图标中心对齐.
* 监听 `EVENT_SYSTEM_FOREGROUND`, 活动窗口切换时主动刷新任务栏, 避免按钮停留在
  旧状态直到鼠标划过.
* 深色/浅色主题通过注册表 `SystemUsesLightTheme` 区分.
* hook `CTaskBtnGroup::_GetStatesFromRenderInfo`, 在系统算出渲染状态后清掉
  `data[3]`(闪烁标志). 按钮因此不再使用橙色的注意色, 闪烁动画也失去了绘制依据.
  `data[2]`(运行状态)保持不变, 不影响指示条.
* hook `CTaskThumbnail::IsFlashing` 和 `CTaskListThumbnailWnd::_GetThumbnailStates`,
  让任务栏缩略图预览也按非闪烁状态绘制, 预览弹窗不会出现橙色边框. 预览边框的颜色
  取自状态结构的第 9 个字节(偏移 8), 清掉后边框恢复常规配色.

## 设置

* **指示条长度**: 非活动窗口指示条长度(像素), 活动窗口为其 2.5 倍.
* **保留按钮闪烁**: 默认关闭. 关闭时, 窗口请求注意不会让任务栏按钮变成橙色并闪烁,
  缩略图预览也不会出现橙色边框.

## 限制

* 只支持原生 Windows 10 任务栏(水平, 顶部或底部). 不支持 Windows 11 的 XAML
  任务栏、ExplorerPatcher 经典任务栏和垂直任务栏.
* 指示条位置按 DPI 缩放; 如果任务栏使用小图标, 代码里的 `kIndicatorIconOffset`
  需要相应调整.
* 原生进度条和闪烁效果仍由系统绘制, 但原生指示条矩形会被隐藏.
* 关闭闪烁后, 请求注意的窗口在任务栏上不再有任何视觉提示(按钮和缩略图预览都不再变色).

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

std::atomic<int> g_indicatorLength{8};
std::atomic<bool> g_disableFlashing{true};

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
    // right below the top rows as a block. BitBlt keeps the source pixels as
    // they are, including any alpha, unlike GetPixel + FillRect which loses it.
    int gapHeight = pRenderInfo->r1.bottom - pRenderInfo->r1.top;
    int srcY = buttonRect.top + gapHeight;
    if (gapHeight > 0 && gapHeight < 10 && srcY < buttonRect.bottom)
    {
        int width = buttonRect.right - buttonRect.left;
        int height = gapHeight;
        if (srcY + height > buttonRect.bottom)
        {
            height = buttonRect.bottom - srcY;
        }

        BitBlt(hdc, buttonRect.left, buttonRect.top, width, height,
               hdc, buttonRect.left, srcY, SRCCOPY);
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

    FillSolidRect(hdc, bar, color);
}

/* The render states carry a flashing flag, and the button painter picks the
   orange attention colors from it. Clear the flag so buttons keep their normal
   look, which also stops the flashing because nothing is left to animate. */
typedef void (* CALCON CTaskBtnGroup__GetStatesFromRenderInfo_t)(
    void *, const BUTTONRENDERINFO *, bool, void *, BUTTONRENDERINFOSTATES *);
CTaskBtnGroup__GetStatesFromRenderInfo_t CTaskBtnGroup__GetStatesFromRenderInfo_orig;
void CALCON CTaskBtnGroup__GetStatesFromRenderInfo_hook(
    void *pThis,
    const BUTTONRENDERINFO *pRenderInfo,
    bool unknown,
    void *pTaskItem,
    BUTTONRENDERINFOSTATES *pRenderStates
)
{
    // The second parameter is 1 for every button, its meaning is unknown, so
    // it is passed through unchanged.
    CTaskBtnGroup__GetStatesFromRenderInfo_orig(
        pThis, pRenderInfo, unknown, pTaskItem, pRenderStates);

    // data[2] is the running state, data[3] is the flashing state
    if (pRenderStates && g_disableFlashing.load())
    {
        pRenderStates->data[3] = 0;
    }
}

/* The thumbnail preview paints its attention border from the same flashing
   state, so report it as not flashing as well. */
typedef int (* CALCON CTaskThumbnail__IsFlashing_t)(void *);
CTaskThumbnail__IsFlashing_t CTaskThumbnail__IsFlashing_orig;
int CALCON CTaskThumbnail__IsFlashing_hook(void *pThis)
{
    if (!g_disableFlashing.load())
    {
        return CTaskThumbnail__IsFlashing_orig(pThis);
    }
    return FALSE;
}

/* The preview border color comes from the thumbnail states, whose byte 8
   toggles between 0 and 1 while the window is flashing. */
typedef void (* CALCON CTaskListThumbnailWnd__GetThumbnailStates_t)(void *, int, void *);
CTaskListThumbnailWnd__GetThumbnailStates_t CTaskListThumbnailWnd__GetThumbnailStates_orig;
void CALCON CTaskListThumbnailWnd__GetThumbnailStates_hook(void *pThis, int index, void *pStates)
{
    CTaskListThumbnailWnd__GetThumbnailStates_orig(pThis, index, pStates);

    if (!pStates || !g_disableFlashing.load())
    {
        return;
    }

    unsigned char *states = (unsigned char *)pStates;
    if (states[8] != 0)
    {
        states[8] = 0;
    }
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
        },
        {
            {
                L"private: void "
                SCALCON
                L" CTaskBtnGroup::_GetStatesFromRenderInfo(struct BUTTONRENDERINFO const &,"
                L"bool,struct ITaskItem *,struct BUTTONRENDERINFOSTATES *)"
            },
            (void **)&CTaskBtnGroup__GetStatesFromRenderInfo_orig,
            (void *)CTaskBtnGroup__GetStatesFromRenderInfo_hook,
            TRUE
        },
        {
            {
                L"public: virtual int " SCALCON L" CTaskThumbnail::IsFlashing(void)"
            },
            (void **)&CTaskThumbnail__IsFlashing_orig,
            (void *)CTaskThumbnail__IsFlashing_hook,
            TRUE
        },
        {
            {
                L"private: void "
                SCALCON
                L" CTaskListThumbnailWnd::_GetThumbnailStates(int,struct ThumbnailStates *)"
            },
            (void **)&CTaskListThumbnailWnd__GetThumbnailStates_orig,
            (void *)CTaskListThumbnailWnd__GetThumbnailStates_hook,
            TRUE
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

/* Redraw the taskbar when the foreground window changes, otherwise buttons
   keep their cached look until the mouse hovers over them */
static HWINEVENTHOOK g_foregroundHook = nullptr;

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

void LoadSettings()
{
    int indicatorLength = Wh_GetIntSetting(L"IndicatorLength");
    if (indicatorLength < kMinIndicatorLength)
    {
        indicatorLength = kMinIndicatorLength;
    }
    g_indicatorLength = indicatorLength;
    g_disableFlashing = Wh_GetIntSetting(L"EnableFlashing") == 0;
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
