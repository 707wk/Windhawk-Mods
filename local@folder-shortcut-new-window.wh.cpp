// ==WindhawkMod==
// @id              folder-shortcut-new-window
// @name            文件夹快捷方式：在新标签页打开
// @description     双击指向文件夹的快捷方式（.lnk）时，在 QTTabBar 的新标签页中打开（而不替换当前标签/导航）。普通文件夹双击不受影响。
// @version         3.3
// @author          wk950
// @include         explorer.exe
// @compilerOptions -lole32 -loleaut32 -luuid -lshell32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# 文件夹快捷方式：在新标签页打开

双击指向文件夹的快捷方式（.lnk）时，默认行为会用当前窗口/标签导航到目标文件夹
（开启 QTTabBar 后表现为“替换/占用当前标签”）。本 mod 把它改为：在 QTTabBar 的
**新标签页**中打开目标文件夹（等效于右键菜单“在新标签页中打开”）。

## 原理

1. 窗口内双击文件时，Explorer 经 `CDefView::_OnDefaultCommand`（默认命令入口）
   执行打开动作（此路径不经过 ShellExecuteEx，无法从 API 层拦截）。本 mod
   钩住该入口，并通过公开接口链（IShellWindows → IShellBrowser →
   IShellView/IFolderView）取得“当前聚焦项”。
2. 若聚焦项是指向文件夹的 .lnk，则改为调用 QTTabBar 的 `QTTabBar.openNewTab`
   命令（与右键菜单“在新标签页中打开”完全相同的调用路径，且在该窗口的 UI
   线程上执行），实现在同一窗口的新标签页中打开目标文件夹；调用成功则吞掉
   原默认命令。
3. 其它情况（普通文件、普通文件夹、桌面、非文件夹快捷方式）完全放行；任何
   一步失败都自动回退为系统默认行为（绝不会出现“没反应”）。

## 依赖与回退

- 需要安装 QTTabBar（其注册 `QTTabBar.openNewTab` 动词）；未安装或调用失败时
  自动回退为原有行为。
- 停用/卸载：直接使用 Windhawk 界面（禁用或卸载本 mod）。

## 日志

- 相关事件（双击入口、钥匙调用、改写结果）输出到 Windhawk 日志；
  本 mod 不产生任何文件产物。
*/
// ==/WindhawkModReadme==

#include <windows.h>
#include <shlobj.h>
#include <exdisp.h>
#include <strsafe.h>

#include <windhawk_utils.h>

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
// .lnk 目标解析（判断快捷方式是否指向文件夹）
// ---------------------------------------------------------------------------

static bool ResolveLnkTarget(LPCWSTR lnkPath, std::wstring& target,
                             bool& isFolder) {
    target.clear();
    isFolder = false;
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr,
                                  CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                  (void**)&link);
    bool resolved = false;
    if (SUCCEEDED(hr) && link) {
        IPersistFile* persist = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&persist)) &&
            persist) {
            if (SUCCEEDED(persist->Load(lnkPath, STGM_READ))) {
                WCHAR buf[1024] = {};
                WIN32_FIND_DATAW fd = {};
                if (SUCCEEDED(link->GetPath(buf, ARRAYSIZE(buf), &fd, 0)) &&
                    buf[0]) {
                    target = buf;
                    resolved = true;
                } else {
                    PIDLIST_ABSOLUTE pidl = nullptr;
                    if (SUCCEEDED(link->GetIDList(&pidl)) && pidl) {
                        if (SHGetPathFromIDListW(pidl, buf) && buf[0]) {
                            target = buf;
                            resolved = true;
                        }
                        CoTaskMemFree(pidl);
                    }
                }
            }
            persist->Release();
        }
        link->Release();
    }
    if (SUCCEEDED(hrInit))
        CoUninitialize();

    if (resolved) {
        DWORD attr = GetFileAttributesW(target.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES &&
            (attr & FILE_ATTRIBUTE_DIRECTORY))
            isFolder = true;
    }
    return resolved;
}

// ---------------------------------------------------------------------------
// 经由 IContextMenu 执行 QTTabBar.openNewTab（在目标窗口 UI 线程上）
// ---------------------------------------------------------------------------

struct ThreadInvokeParam {
    PCIDLIST_ABSOLUTE pidl;
    const WCHAR* verbW;
    HWND owner;
    HRESULT hrBind;
    HRESULT hrUI;
    HRESULT hrInvoke;
};

static UINT g_threadCallMsg = 0;

// 核心：生成菜单 → 校验前 3 项中的 QTTabBar.openNewTab（其 id-1 为命令偏移，
// 历史已证实 id=113/offset=112）→ 按命令 ID 调用。
// 注意：仅查询前 3 项的名称——更靠后的项调用 GetCommandString 会崩溃某些
// 脆弱的 shell 扩展（曾在开发中两次触发 explorer 重启）。
static void InvokeContextMenuCore(ThreadInvokeParam* p) {
    IShellFolder* psfParent = nullptr;
    PCUITEMID_CHILD pidlChild = nullptr;
    p->hrBind = SHBindToParent(p->pidl, IID_IShellFolder, (void**)&psfParent,
                               &pidlChild);
    if (SUCCEEDED(p->hrBind) && psfParent) {
        IContextMenu* pcm = nullptr;
        p->hrUI = psfParent->GetUIObjectOf(p->owner, 1, &pidlChild,
                                           IID_IContextMenu, nullptr,
                                           (void**)&pcm);
        if (SUCCEEDED(p->hrUI) && pcm) {
            int targetId = -1;
            HMENU hmenu = CreatePopupMenu();
            if (hmenu) {
                HRESULT hrQ =
                    pcm->QueryContextMenu(hmenu, 0, 1, 0x7FFF, CMF_NORMAL);
                int cnt = GetMenuItemCount(hmenu);
                LogF(L"TAB %s menu hr=0x%08X items=%d", p->verbW, hrQ, cnt);
                for (int i = 0; i < cnt && i < 3; i++) {
                    UINT id = GetMenuItemID(hmenu, i);
                    if (id == (UINT)-1)
                        continue;
                    char vb[256] = "";
                    HRESULT hrV = pcm->GetCommandString(id - 1, 0, nullptr, vb,
                                                        ARRAYSIZE(vb));
                    LogF(L"TAB %s item[%d] id=%u hr=0x%08X verb=\"%S\"",
                         p->verbW, i, id, hrV, vb);
                    if (SUCCEEDED(hrV) &&
                        _stricmp(vb, "QTTabBar.openNewTab") == 0) {
                        targetId = (int)(id - 1);
                        break;
                    }
                }
                DestroyMenu(hmenu);
            }
            if (targetId < 0) {
                LogF(L"TAB %s aborted: QTTabBar.openNewTab not found",
                     p->verbW);
                p->hrInvoke = E_INVALIDARG;
            } else {
                LogF(L"TAB %s invoking id=%d (QTTabBar.openNewTab)", p->verbW,
                     targetId);
                CMINVOKECOMMANDINFOEX cmi = {};
                cmi.cbSize = sizeof(cmi);
                cmi.hwnd = p->owner;
                cmi.nShow = SW_SHOWNORMAL;
                cmi.lpVerb = MAKEINTRESOURCEA(targetId);
                p->hrInvoke = pcm->InvokeCommand((CMINVOKECOMMANDINFO*)&cmi);
            }
            pcm->Release();
        }
        psfParent->Release();
    }
}

static LRESULT CALLBACK ThreadCallWndProc(int nCode, WPARAM wParam,
                                          LPARAM lParam) {
    if (nCode == HC_ACTION) {
        const CWPSTRUCT* cwp = (const CWPSTRUCT*)lParam;
        if (g_threadCallMsg && cwp->message == g_threadCallMsg &&
            cwp->lParam) {
            InvokeContextMenuCore((ThreadInvokeParam*)cwp->lParam);
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

// 在指定窗口（或其后代）的 UI 线程上执行一次菜单动词调用。
static HRESULT InvokeContextMenuOnWindow(HWND target,
                                         PCIDLIST_ABSOLUTE pidl,
                                         const WCHAR* verbW) {
    if (!target)
        return E_FAIL;
    ThreadInvokeParam p = {};
    p.pidl = pidl;
    p.verbW = verbW;
    p.owner = target;
    DWORD targetTid = GetWindowThreadProcessId(target, nullptr);
    if (targetTid == GetCurrentThreadId()) {
        InvokeContextMenuCore(&p);
    } else {
        if (!g_threadCallMsg)
            g_threadCallMsg =
                RegisterWindowMessageW(L"WhFolderShortcutUiThreadCall");
        HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, ThreadCallWndProc,
                                       nullptr, targetTid);
        if (!hook) {
            LogF(L"TAB %s hook install failed (%lu)", verbW, GetLastError());
            return E_FAIL;
        }
        SendMessageW(target, g_threadCallMsg, 0, (LPARAM)&p);
        UnhookWindowsHookEx(hook);
    }
    LogF(L"TAB %s bind=0x%08X uiobj=0x%08X invoke=0x%08X", verbW, p.hrBind,
         p.hrUI, p.hrInvoke);
    return p.hrInvoke;
}

// ---------------------------------------------------------------------------
// 双击（默认命令）目标判定：取得“聚焦项”路径，决定是否改为新标签
// ---------------------------------------------------------------------------

// 在指定 Cabinet 窗口中取得“当前聚焦项”的绝对路径。
static bool FindFocusedItemInCabinet(HWND cabinet, std::wstring& outPath) {
    outPath.clear();
    if (!cabinet)
        return false;
    bool ok = false;
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellWindows* psw = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL,
                                  IID_IShellWindows, (void**)&psw);
    if (FAILED(hr) || !psw) {
        if (SUCCEEDED(hrInit))
            CoUninitialize();
        return false;
    }
    long count = 0;
    psw->get_Count(&count);
    for (long i = 0; i < count && i < 64 && !ok; i++) {
        VARIANT vi;
        VariantInit(&vi);
        vi.vt = VT_I4;
        vi.lVal = i;
        IDispatch* pid = nullptr;
        if (FAILED(psw->Item(vi, &pid)) || !pid)
            continue;
        IShellBrowser* sb = nullptr;
        // BHO 标准路径：IWebBrowser2 → IServiceProvider → QueryService
        IWebBrowser2* wb = nullptr;
        HRESULT hrW = pid->QueryInterface(IID_IWebBrowser2, (void**)&wb);
        if (SUCCEEDED(hrW) && wb) {
            SHANDLE_PTR wh = 0;
            if (!(SUCCEEDED(wb->get_HWND(&wh)) &&
                  (HWND)(intptr_t)wh == cabinet)) {
                wb->Release();
                pid->Release();
                continue;
            }
            IServiceProvider* sp = nullptr;
            if (SUCCEEDED(wb->QueryInterface(IID_IServiceProvider,
                                             (void**)&sp)) &&
                sp) {
                HRESULT hrQS = sp->QueryService(
                    SID_STopLevelBrowser, IID_IShellBrowser, (void**)&sb);
                if (FAILED(hrQS))
                    sb = nullptr;
                sp->Release();
            }
            wb->Release();
        }
        if (!sb) {
            pid->Release();
            continue;
        }

        IShellView* sv = nullptr;
        if (SUCCEEDED(sb->QueryActiveShellView(&sv)) && sv) {
            IFolderView* fv = nullptr;
            if (SUCCEEDED(sv->QueryInterface(IID_IFolderView, (void**)&fv)) &&
                fv) {
                int fidx = -1;
                if (SUCCEEDED(fv->GetFocusedItem(&fidx)) && fidx >= 0) {
                    PITEMID_CHILD pidl = nullptr;
                    if (SUCCEEDED(fv->Item(fidx, &pidl)) && pidl) {
                        IShellFolder* psf = nullptr;
                        if (SUCCEEDED(fv->GetFolder(IID_IShellFolder,
                                                    (void**)&psf)) &&
                            psf) {
                            IShellItem* si = nullptr;
                            if (SUCCEEDED(SHCreateItemWithParent(
                                    nullptr, psf, pidl, IID_IShellItem,
                                    (void**)&si)) &&
                                si) {
                                LPWSTR name = nullptr;
                                if (SUCCEEDED(si->GetDisplayName(
                                        SIGDN_DESKTOPABSOLUTEPARSING,
                                        &name)) &&
                                    name) {
                                    outPath = name;
                                    ok = !outPath.empty();
                                    CoTaskMemFree(name);
                                }
                                si->Release();
                            }
                            psf->Release();
                        }
                        CoTaskMemFree(pidl);
                    }
                }
                fv->Release();
            }
            sv->Release();
        }
        sb->Release();
        pid->Release();
    }
    psw->Release();
    if (SUCCEEDED(hrInit))
        CoUninitialize();
    return ok;
}

// 双击处理入口的决策：若“聚焦项”是指向文件夹的 .lnk，则改为在“同一窗口”的
// QTTabBar 新标签中打开，并吞掉原默认命令；任何一步失败都返回 false
// （调用方回退为原本行为）。
static bool TryDefCmdRedirectToNewTab() {
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(gti);
    if (!GetGUIThreadInfo(GetCurrentThreadId(), &gti) || !gti.hwndActive)
        return false;
    HWND active = gti.hwndActive;
    WCHAR cls[64] = L"";
    if (!GetClassNameW(active, cls, ARRAYSIZE(cls)))
        return false;
    // 只处理普通文件夹窗口；桌面（Progman/WorkerW）等保持系统默认行为。
    if (_wcsicmp(cls, L"CabinetWClass") != 0)
        return false;
    std::wstring itemPath;
    if (!FindFocusedItemInCabinet(active, itemPath))
        return false;
    size_t L = itemPath.size();
    if (L < 5 || _wcsicmp(itemPath.c_str() + L - 4, L".lnk") != 0)
        return false;
    std::wstring target;
    bool isFolder = false;
    if (!ResolveLnkTarget(itemPath.c_str(), target, isFolder) || !isFolder)
        return false;
    PIDLIST_ABSOLUTE tpidl = nullptr;
    if (FAILED(SHParseDisplayName(target.c_str(), nullptr, &tpidl, 0,
                                  nullptr)) ||
        !tpidl)
        return false;
    HRESULT hr =
        InvokeContextMenuOnWindow(active, tpidl, L"QTTabBar.openNewTab");
    CoTaskMemFree(tpidl);
    if (SUCCEEDED(hr)) {
        LogF(L"DEFCMD-REDIR ok: \"%s\" -> new tab (hwnd=%p)", itemPath.c_str(),
             active);
        return true;
    }
    LogF(L"DEFCMD-REDIR failed hr=0x%08X for \"%s\" (falling back)", hr,
         itemPath.c_str());
    return false;
}

// ---------------------------------------------------------------------------
// 符号挂钩：双击处理入口
// ---------------------------------------------------------------------------

using DefCmd_t = long (*)(void*);
static DefCmd_t g_CDefView_OnDefaultCommand_Original = nullptr;

static long CDefView_OnDefaultCommand_Hook(void* self) {
    LogF(L"DEFCMD self=%p", self);
    if (TryDefCmdRedirectToNewTab()) {
        LogF(L"DEFCMD redirect: swallowed default command");
        return S_OK;
    }
    return g_CDefView_OnDefaultCommand_Original(self);
}

// ---------------------------------------------------------------------------
// 初始化
// ---------------------------------------------------------------------------

BOOL Wh_ModInit() {
    LogF(L"=== folder-shortcut-new-window v3.3 init ===");

    HMODULE shell32 = GetModuleHandleW(L"shell32.dll");
    if (!shell32)
        shell32 = LoadLibraryW(L"shell32.dll");
    if (!shell32) {
        LogF(L"shell32.dll is not loaded");
        return FALSE;
    }

    WindhawkUtils::SYMBOL_HOOK shellHooks[] = {
        {
            {
                L"private: long __cdecl CDefView::_OnDefaultCommand(void)",
                L"?_OnDefaultCommand@CDefView@@AEAAJXZ",
            },
            &g_CDefView_OnDefaultCommand_Original,
            CDefView_OnDefaultCommand_Hook,
            true,
        },
    };

    bool symOk = WindhawkUtils::HookSymbols(shell32, shellHooks,
                                            ARRAYSIZE(shellHooks));
    LogF(L"symbol hooks: %s | DEFCMD=%p", symOk ? L"ok" : L"FAILED",
         (void*)g_CDefView_OnDefaultCommand_Original);
    return symOk ? TRUE : FALSE;
}

void Wh_ModUninit() {
    LogF(L"=== folder-shortcut-new-window uninit ===");
}
