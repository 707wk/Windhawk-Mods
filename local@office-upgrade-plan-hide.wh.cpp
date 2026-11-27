// ==WindhawkMod==
// @id              office-upgrade-plan-hide
// @name            Office 隐藏"升级计划"按钮文字
// @description     隐藏 Microsoft Office 2021 标题栏"升级计划"按钮上的文字
// @version         1.1
// @author          wk950
// @include         EXCEL.EXE
// @include         ONENOTE.EXE
// @include         WINWORD.EXE
// @include         POWERPNT.EXE
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
隐藏 Office 2021 标题栏"升级计划"按钮上的文字。

原理: hook IDWriteFactory::CreateGdiCompatibleTextLayout,
命中"升级计划"时改用空文本创建布局,文字不再绘制。

注意: 按钮的白色底框和钻石图标由 Office 的 NetUI 用
Direct2D 自绘,不经过 GDI/GDI+/文本 API,本 mod 无法隐藏。
*/
// ==/WindhawkModReadme==

#include <windhawk_api.h>
#include <windows.h>
#include <wchar.h>
#include <dwrite.h>

static const GUID kIID_IDWriteFactory = {
    0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 }
};

static bool ContainsUpgradePlan(const WCHAR* s, int len) {
    if (!s || len < 4 || len > 64) return false;
    for (int i = 0; i + 3 < len; i++) {
        if (s[i] == L'升' && s[i + 1] == L'级' && s[i + 2] == L'计' && s[i + 3] == L'划') return true;
    }
    return false;
}

using CreateGdiTextLayout_t = HRESULT (STDMETHODCALLTYPE*)(IDWriteFactory*, const WCHAR*, UINT32, IDWriteTextFormat*, FLOAT, FLOAT, FLOAT, const DWRITE_MATRIX*, BOOL, IDWriteTextLayout**);
static CreateGdiTextLayout_t CreateGdiTextLayout_Original;
static int g_logCount = 0;

static HRESULT STDMETHODCALLTYPE CreateGdiTextLayout_Hook(IDWriteFactory* factory, const WCHAR* str, UINT32 len, IDWriteTextFormat* format, FLOAT layoutWidth, FLOAT layoutHeight, FLOAT pixelsPerDip, const DWRITE_MATRIX* transform, BOOL useGdiNatural, IDWriteTextLayout** out) {
    if (str && len > 0 && ContainsUpgradePlan(str, (int)len)) {
        if (g_logCount < 3) {
            g_logCount++;
            Wh_Log(L"hidden upgrade-plan text");
        }
        return CreateGdiTextLayout_Original(factory, L"", 0, format, 0.0f, 0.0f, pixelsPerDip, transform, useGdiNatural, out);
    }
    return CreateGdiTextLayout_Original(factory, str, len, format, layoutWidth, layoutHeight, pixelsPerDip, transform, useGdiNatural, out);
}

BOOL Wh_ModInit() {
    HMODULE dwrite = LoadLibraryW(L"dwrite.dll");
    if (!dwrite) return FALSE;
    auto pCreateFactory = (HRESULT (WINAPI*)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**))GetProcAddress(dwrite, "DWriteCreateFactory");
    if (!pCreateFactory) return FALSE;
    IDWriteFactory* factory = nullptr;
    if (FAILED(pCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIID_IDWriteFactory, (IUnknown**)&factory)) || !factory) return FALSE;
    void** vtbl = *(void***)factory;
    BOOL ok = Wh_SetFunctionHook(vtbl[19], (void*)CreateGdiTextLayout_Hook, (void**)&CreateGdiTextLayout_Original);
    factory->Release();
    return ok;
}
