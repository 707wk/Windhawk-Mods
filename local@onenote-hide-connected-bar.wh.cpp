// ==WindhawkMod==
// @id              onenote-hide-connected-bar
// @name            OneNote 自动关闭"连接体验不可用"提示
// @description     保持连接体验禁用时,自动关闭 OneNote 顶部的"连接体验不可用"提示条
// @version         1.2
// @author          wk950
// @include         ONENOTE.EXE
// @compilerOptions -lole32 -loleaut32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
OneNote 在"连接体验"被禁用时,每次启动都会在顶部显示
"连接体验不可用"的黄色提示条。

本 mod 在 OneNote 进程内起一个后台线程,每 200 毫秒用 UI Automation
查找提示条上的"关闭此消息"按钮并点击,效果等同于手动点 ×。

关闭成功后线程立即退出;若 5 分钟内没找到提示条也会退出,
不会留下常驻轮询。

不会修改任何 Office 设置,"连接体验"保持禁用状态。
*/
// ==/WindhawkModReadme==

#include <windhawk_api.h>
#include <windows.h>
#include <uiautomation.h>
#include <oleauto.h>

static const GUID kCLSID_CUIAutomation = {
    0xe22ad333, 0xb25f, 0x460c, { 0x83, 0xd0, 0x05, 0x81, 0x10, 0x73, 0x95, 0xc9 }
};
static const GUID kIID_IUIAutomation = {
    0x30cbe57d, 0xd9d0, 0x452a, { 0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee }
};
static const GUID kIID_IUIAutomationInvokePattern = {
    0xfb377fbe, 0x8ea6, 0x46d5, { 0x9c, 0x73, 0x64, 0x99, 0x64, 0x2d, 0x30, 0x59 }
};

static HANDLE g_thread = nullptr;
static volatile bool g_stop = false;

static bool TryCloseBar(IUIAutomation* automation) {
    bool closed = false;
    IUIAutomationElement* root = nullptr;
    if (FAILED(automation->GetRootElement(&root)) || !root) return false;

    VARIANT pidVar;
    VariantInit(&pidVar);
    pidVar.vt = VT_I4;
    pidVar.lVal = GetCurrentProcessId();
    IUIAutomationCondition* pidCond = nullptr;
    if (SUCCEEDED(automation->CreatePropertyCondition(UIA_ProcessIdPropertyId, pidVar, &pidCond)) && pidCond) {
        IUIAutomationElement* win = nullptr;
        if (SUCCEEDED(root->FindFirst(TreeScope_Children, pidCond, &win)) && win) {
            VARIANT nameVar;
            VariantInit(&nameVar);
            nameVar.vt = VT_BSTR;
            nameVar.bstrVal = SysAllocString(L"关闭此消息");
            IUIAutomationCondition* nameCond = nullptr;
            if (nameVar.bstrVal && SUCCEEDED(automation->CreatePropertyCondition(UIA_NamePropertyId, nameVar, &nameCond)) && nameCond) {
                IUIAutomationElement* btn = nullptr;
                if (SUCCEEDED(win->FindFirst(TreeScope_Descendants, nameCond, &btn)) && btn) {
                    IUIAutomationInvokePattern* invoke = nullptr;
                    if (SUCCEEDED(btn->GetCurrentPatternAs(UIA_InvokePatternId, kIID_IUIAutomationInvokePattern, (void**)&invoke)) && invoke) {
                        invoke->Invoke();
                        Wh_Log(L"closed infobar");
                        closed = true;
                        invoke->Release();
                    }
                    btn->Release();
                }
                nameCond->Release();
            }
            VariantClear(&nameVar);
            win->Release();
        }
        pidCond->Release();
    }
    VariantClear(&pidVar);
    root->Release();
    return closed;
}

static DWORD WINAPI WorkerThread(LPVOID) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IUIAutomation* automation = nullptr;
    HRESULT hr = CoCreateInstance(kCLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, kIID_IUIAutomation, (void**)&automation);
    if (FAILED(hr) || !automation) {
        Wh_Log(L"CoCreateInstance CUIAutomation failed: 0x%08X", hr);
        CoUninitialize();
        return 0;
    }
    const ULONGLONG deadline = GetTickCount64() + 5ULL * 60 * 1000;
    while (!g_stop && GetTickCount64() < deadline) {
        if (TryCloseBar(automation)) {
            Wh_Log(L"infobar closed, worker thread exiting");
            break;
        }
        Sleep(200);
    }
    automation->Release();
    CoUninitialize();
    return 0;
}

BOOL Wh_ModInit() {
    g_stop = false;
    g_thread = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr);
    if (g_thread) {
        Wh_Log(L"started");
    } else {
        Wh_Log(L"thread create failed");
    }
    return g_thread != nullptr;
}

void Wh_ModUninit() {
    g_stop = true;
    if (g_thread) {
        WaitForSingleObject(g_thread, 3000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
}