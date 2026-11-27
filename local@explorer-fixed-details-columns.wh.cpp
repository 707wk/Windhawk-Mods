// ==WindhawkMod==
// @id              explorer-fixed-details-columns
// @name            资源管理器固定详细信息列
// @description     在详细信息视图中强制使用硬编码列（名称、修改日期、类型、大小），无需任何设置。
// @version         1.1
// @author          707wk
// @include         explorer.exe
// @compilerOptions -lole32 -lshell32 -lpropsys -lcomctl32
// @license         MIT
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# 硬编码列强制 Mod（修正版）

此版本将列配置（名称、修改日期、类型、大小）及宽度直接写死在代码中，无需任何设置。
- 自动在 Details 视图下生效。
- 开机后延迟 2 秒自动应用（解决启动时接口未就绪问题）。
- 打开新文件夹时若首次失效，100ms 后重试一次（解决钩子触发过早问题）。
- 排除虚拟文件夹（回收站、此电脑等）不生效。
*/
// ==/WindhawkModReadme==

#include <initguid.h>
#include <shobjidl.h>
#include <propkey.h>
#include <propsys.h>
#include <exdisp.h>
#include <shlguid.h>
#include <servprov.h>
#include <commctrl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <unordered_set>
#include <utility>
#include <vector>
#include <windhawk_utils.h>

using Microsoft::WRL::ComPtr;

// 系统 API 声明
WINUSERAPI UINT WINAPI GetDpiForWindow(HWND hwnd);
WINUSERAPI UINT WINAPI GetDpiForSystem(VOID);
#ifndef WM_DPICHANGED_AFTERPARENT
#define WM_DPICHANGED_AFTERPARENT 0x02E3
#endif

// ---------------------------------------------------------------------------
// 硬编码的列配置（完全写死）
// ---------------------------------------------------------------------------

struct ColumnEntry {
    PROPERTYKEY key;
    int         width;  // 逻辑像素，>0 表示强制宽度
};

// 直接使用 propkey.h 中定义的 PKEY_* 常量
static const std::vector<ColumnEntry> g_columns = {
    {PKEY_ItemNameDisplay, 480},
    {PKEY_DateModified,    160},
    {PKEY_ItemTypeText,    120},
    {PKEY_Size,            100}
};

// 排序相关（禁用）
static const PROPERTYKEY g_sortKey = {};
static const bool g_sortEnabled = false;
static const bool g_sortDescending = false;

// 排除虚拟文件夹（设为 true，即不生效于回收站、此电脑等）
static const bool g_excludeVirtualFolders = true;

// 用于子类化记录的集合
static std::mutex               g_subclassedMutex;
static std::unordered_set<HWND> g_subclassed;

// ---------------------------------------------------------------------------
// 核心强制应用函数（与原版相同，但使用全局硬编码变量）
// ---------------------------------------------------------------------------

static bool ApplyForcedColumns(IUnknown* view, bool subclassForDpi);

static LRESULT CALLBACK ViewSubclassProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                         LPARAM lParam, DWORD_PTR dwRefData) {
    if (uMsg == WM_DPICHANGED_AFTERPARENT) {
        ApplyForcedColumns((IUnknown*)dwRefData, false);
    } else if (uMsg == WM_NCDESTROY) {
        std::lock_guard<std::mutex> lock(g_subclassedMutex);
        g_subclassed.erase(hWnd);
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

static bool IsVirtualFolder(IFolderView2* folderView) {
    PIDLIST_ABSOLUTE pidl;
    if (FAILED(SHGetIDListFromObject(folderView, &pidl)))
        return false;

    ComPtr<IShellItem> item;
    SFGAOF attributes = 0;
    HRESULT hr = SHCreateItemFromIDList(pidl, IID_PPV_ARGS(&item));
    if (SUCCEEDED(hr))
        hr = item->GetAttributes(SFGAO_FILESYSTEM, &attributes);
    CoTaskMemFree(pidl);

    return SUCCEEDED(hr) && !(attributes & SFGAO_FILESYSTEM);
}

static bool ApplyForcedColumns(IUnknown* view, bool subclassForDpi) {
    if (g_columns.empty())
        return false;

    ComPtr<IShellView> shellView;
    ComPtr<IFolderView2> folderView;
    ComPtr<IColumnManager> columnManager;
    if (FAILED(view->QueryInterface(IID_PPV_ARGS(&shellView))) ||
        FAILED(view->QueryInterface(IID_PPV_ARGS(&folderView))) ||
        FAILED(view->QueryInterface(IID_PPV_ARGS(&columnManager))))
        return false;

    FOLDERVIEWMODE viewMode = FVM_AUTO;
    int iconSize;
    if (FAILED(folderView->GetViewModeAndIconSize(&viewMode, &iconSize)) ||
        viewMode != FVM_DETAILS)
        return false;

    if (g_excludeVirtualFolders && IsVirtualFolder(folderView.Get())) {
        // 静默跳过虚拟文件夹
        return false;
    }

    bool changed = false;

    // 强制列集合及顺序
    UINT count = 0;
    bool setColumns =
        FAILED(columnManager->GetColumnCount(CM_ENUM_VISIBLE, &count)) ||
        count != g_columns.size();
    if (!setColumns) {
        std::vector<PROPERTYKEY> current(count);
        setColumns = FAILED(
            columnManager->GetColumns(CM_ENUM_VISIBLE, current.data(), count));
        for (UINT i = 0; !setColumns && i < count; i++)
            setColumns = !(current[i] == g_columns[i].key);
    }
    if (setColumns) {
        std::vector<PROPERTYKEY> keys;
        std::vector<std::pair<PROPERTYKEY, UINT>> keptWidths;
        for (const auto& col : g_columns) {
            keys.push_back(col.key);
            // 对于未强制宽度的列，保留当前宽度（本硬编码版本所有列都强制，但保留逻辑）
            CM_COLUMNINFO ci = {sizeof(ci), CM_MASK_WIDTH};
            if (col.width == 0 &&
                SUCCEEDED(columnManager->GetColumnInfo(col.key, &ci)) &&
                ci.uWidth)
                keptWidths.push_back({col.key, ci.uWidth});
        }
        changed |= SUCCEEDED(
            columnManager->SetColumns(keys.data(), (UINT)keys.size()));
        for (const auto& [key, width] : keptWidths) {
            CM_COLUMNINFO ci = {sizeof(ci), CM_MASK_WIDTH};
            ci.uWidth = width;
            columnManager->SetColumnInfo(key, &ci);
        }
    }

    // 强制宽度
    HWND hwnd = nullptr;
    shellView->GetWindow(&hwnd);
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : GetDpiForSystem();

    for (const auto& col : g_columns) {
        if (col.width == 0)
            continue;

        CM_COLUMNINFO ci = {sizeof(ci), CM_MASK_WIDTH};
        if (FAILED(columnManager->GetColumnInfo(col.key, &ci)))
            continue;

        UINT width = (col.width < 0) ? CM_WIDTH_AUTOSIZE : MulDiv(col.width, dpi, 96);
        if (col.width < 0 || std::abs((int)ci.uWidth - (int)width) > 1) {
            ci.uWidth = width;
            if (col.width > 0) {
                ci.dwMask |= CM_MASK_DEFAULTWIDTH | CM_MASK_IDEALWIDTH;
                ci.uDefaultWidth = ci.uIdealWidth = width;
            }
            changed |= SUCCEEDED(columnManager->SetColumnInfo(col.key, &ci));
        }
    }

    // 排序（此处禁用）
    // 若需要启用排序，可取消注释并修改 g_sortKey
    /*
    if (g_sortEnabled) {
        SORTCOLUMN sort = {g_sortKey,
                           g_sortDescending ? SORT_DESCENDING : SORT_ASCENDING};
        SORTCOLUMN current;
        int sortCount = 0;
        folderView->GetSortColumnCount(&sortCount);
        if (sortCount != 1 || FAILED(folderView->GetSortColumns(&current, 1)) ||
            !(current.propkey == sort.propkey) ||
            current.direction != sort.direction) {
            changed |= SUCCEEDED(folderView->SetSortColumns(&sort, 1));
        }
    }
    */

    if (subclassForDpi && hwnd) {
        std::lock_guard<std::mutex> lock(g_subclassedMutex);
        if (g_subclassed.insert(hwnd).second)
            WindhawkUtils::SetWindowSubclassFromAnyThread(
                hwnd, ViewSubclassProc, (DWORD_PTR)view);
    }

    return changed;
}

// ---------------------------------------------------------------------------
// 枚举所有已打开的窗口并应用
// ---------------------------------------------------------------------------

static void ApplyToAllOpenWindows() {
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        ComPtr<IShellWindows> shellWindows;
        long count = 0;
        if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr,
                                    CLSCTX_LOCAL_SERVER,
                                    IID_PPV_ARGS(&shellWindows))) ||
            FAILED(shellWindows->get_Count(&count))) {
            count = 0;
        }

        DWORD processId = GetCurrentProcessId();

        for (long i = 0; i < count; i++) {
            VARIANT index;
            index.vt = VT_I4;
            index.lVal = i;

            ComPtr<IDispatch> dispatch;
            ComPtr<IWebBrowserApp> browser;
            if (FAILED(shellWindows->Item(index, &dispatch)) || !dispatch ||
                FAILED(dispatch.As(&browser)))
                continue;

            SHANDLE_PTR hwndValue = 0;
            browser->get_HWND(&hwndValue);
            DWORD windowProcessId = 0;
            GetWindowThreadProcessId((HWND)hwndValue, &windowProcessId);
            if (windowProcessId != processId)
                continue;

            ComPtr<IServiceProvider> services;
            ComPtr<IShellBrowser> shellBrowser;
            ComPtr<IShellView> shellView;
            if (SUCCEEDED(browser.As(&services)) &&
                SUCCEEDED(services->QueryService(SID_STopLevelBrowser,
                                                 IID_PPV_ARGS(&shellBrowser))) &&
                SUCCEEDED(shellBrowser->QueryActiveShellView(&shellView))) {
                // 应用强制列，但不子类化（因为枚举的窗口可能不是实际视图）
                if (ApplyForcedColumns(shellView.Get(), false))
                    shellView->Refresh();
            }
        }
    }
    if (SUCCEEDED(hrInit))
        CoUninitialize();
}

// ---------------------------------------------------------------------------
// 钩子：CDefView::UIActivate 和 SetCurrentViewMode
// ---------------------------------------------------------------------------

using CDefView_UIActivate_t = HRESULT(__thiscall*)(void*, UINT);
CDefView_UIActivate_t CDefView_UIActivate_orig;

// 定时器回调函数（用于延迟重试）
static VOID CALLBACK TimerProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime) {
    KillTimer(hwnd, idEvent);
    IUnknown* pView = reinterpret_cast<IUnknown*>(idEvent);
    ApplyForcedColumns(pView, true);
    pView->Release();
}

// 改进后的钩子：首次尝试失败后延迟 100ms 重试
HRESULT __thiscall CDefView_UIActivate_hook(void* pThis, UINT uState) {
    HRESULT hr = CDefView_UIActivate_orig(pThis, uState);
    if (SUCCEEDED(hr) &&
        (uState == SVUIA_ACTIVATE_FOCUS || uState == SVUIA_ACTIVATE_NOFOCUS)) {
        // 立即尝试
        bool applied = ApplyForcedColumns((IUnknown*)pThis, true);
        // 若失败，延迟重试（使用定时器）
        if (!applied) {
            HWND hwnd = nullptr;
            ComPtr<IShellView> shellView;
            if (SUCCEEDED(((IUnknown*)pThis)->QueryInterface(IID_PPV_ARGS(&shellView))) &&
                SUCCEEDED(shellView->GetWindow(&hwnd)) && hwnd) {
                IUnknown* pView = (IUnknown*)pThis;
                pView->AddRef();
                // 将 pView 指针作为定时器 ID 传递（在 64 位下 UINT_PTR 足够容纳指针）
                SetTimer(hwnd, (UINT_PTR)pView, 100, TimerProc);
            }
        }
    }
    return hr;
}

using CDefView_SetCurrentViewMode_t = HRESULT(__thiscall*)(void*, UINT);
CDefView_SetCurrentViewMode_t CDefView_SetCurrentViewMode_orig;

HRESULT __thiscall CDefView_SetCurrentViewMode_hook(void* pThis,
                                                    UINT viewMode) {
    HRESULT hr = CDefView_SetCurrentViewMode_orig(pThis, viewMode);
    if (SUCCEEDED(hr) && viewMode == FVM_DETAILS)
        ApplyForcedColumns((IUnknown*)pThis, true);
    return hr;
}

// ---------------------------------------------------------------------------
// 线程函数：延迟 2 秒后应用（解决开机后窗口未就绪问题）
// ---------------------------------------------------------------------------

static DWORD WINAPI DelayedApplyThread(LPVOID lpParam) {
    Sleep(2000);
    ApplyToAllOpenWindows();
    return 0;
}

// ---------------------------------------------------------------------------
// Windhawk 入口
// ---------------------------------------------------------------------------

BOOL Wh_ModInit() {
    Wh_Log(L"硬编码列 mod 初始化");
    // 无需加载设置，直接使用硬编码配置

    HMODULE shell32 = LoadLibraryW(L"shell32.dll");
    if (!shell32) {
        Wh_Log(L"加载 shell32.dll 失败");
        return FALSE;
    }

    const WindhawkUtils::SYMBOL_HOOK shell32DllHooks[] = {
        {
            {
                L"public: virtual long __cdecl CDefView::UIActivate(unsigned int)",
                L"long __cdecl CDefView::UIActivate(unsigned int)",
                L"public: virtual long __thiscall CDefView::UIActivate(unsigned int)",
                L"long __thiscall CDefView::UIActivate(unsigned int)",
            },
            &CDefView_UIActivate_orig,
            CDefView_UIActivate_hook,
        },
        {
            {
                L"public: virtual long __cdecl CDefView::SetCurrentViewMode(unsigned int)",
                L"long __cdecl CDefView::SetCurrentViewMode(unsigned int)",
                L"public: virtual long __thiscall CDefView::SetCurrentViewMode(unsigned int)",
                L"long __thiscall CDefView::SetCurrentViewMode(unsigned int)",
            },
            &CDefView_SetCurrentViewMode_orig,
            CDefView_SetCurrentViewMode_hook,
        },
    };

    if (!WindhawkUtils::HookSymbols(shell32, shell32DllHooks,
                                    ARRAYSIZE(shell32DllHooks))) {
        Wh_Log(L"Hook CDefView 符号失败");
        return FALSE;
    }
    return TRUE;
}

void Wh_ModAfterInit() {
    // 立即应用一次（碰运气）
    ApplyToAllOpenWindows();

    // 创建线程延迟 2 秒后再次应用（使用静态函数）
    HANDLE hThread = CreateThread(nullptr, 0, DelayedApplyThread, nullptr, 0, nullptr);
    if (hThread) CloseHandle(hThread);
}

void Wh_ModUninit() {
    Wh_Log(L"卸载");
    std::unordered_set<HWND> subclassed;
    {
        std::lock_guard<std::mutex> lock(g_subclassedMutex);
        subclassed.swap(g_subclassed);
    }
    for (HWND hwnd : subclassed)
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(hwnd,
                                                         ViewSubclassProc);
}

void Wh_ModSettingsChanged() {
    // 如果用户修改了什么（实际上没有），可以再次应用
    ApplyToAllOpenWindows();
}