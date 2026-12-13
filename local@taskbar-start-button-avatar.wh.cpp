// ==WindhawkMod==
// @id              taskbar-start-button-avatar
// @name            任务栏开始按钮头像 (Windows 10)
// @description     把 Windows 10 任务栏开始按钮的图标替换为当前用户头像, 可自定义图片
// @version         1.5
// @author          wk950
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lgdiplus -ladvapi32 -lcomctl32 -lgdi32 -luser32 -lmsimg32
// ==/WindhawkMod==

// ==WindhawkModSettings==
/*
- AvatarPath: ""
  $name: 自定义头像
  $description: 头像图片的完整路径, 留空时使用当前 Windows 用户头像; 支持 PNG, JPEG, BMP, GIF 和环境变量
- Size: 30
  $name: 头像边长
  $description: 96 DPI 下的像素边长, 正方形, 会按任务栏 DPI 自动缩放; 建议 22 到 36
- DrawBorder: false
  $name: 绘制描边
  $description: 在正方形头像边缘绘制一圈半透明白色描边, 默认关闭
*/
// ==/WindhawkModSettings==

// ==WindhawkModReadme==
/*
# 任务栏开始按钮头像 (Windows 10)

把 Windows 10 原生任务栏开始按钮的 Windows 标志替换为当前用户的账户头像.
默认自动读取系统账户头像, 也可以在设置里指定一张自定义图片.

## 工作原理

* 子类化开始按钮 (`Start`), 在它自己的 `WM_PAINT` 完成之后, 用 `AlphaBlend`
  把预先渲染好的正方形头像绘制到开始按钮的 DC 上.
* 不创建额外的覆盖窗口, 鼠标点击, 右键菜单, 悬停高亮和开始菜单全部由
  开始按钮原生处理, 不需要窗口穿透技巧.
* 在开始按钮的悬停, 按下和动画重绘 (`WM_MOUSEMOVE`, `WM_TIMER` 等) 之后
  都会重新绘制头像, 因此鼠标移上去也不会把头像盖住.
* 只使用公开的 Win32 绘制 API, 不修改 Explorer 的绘制代码, 也不 hook 任何
  Explorer 内部函数, 对 Explorer 更新不敏感.
* 头像在开始按钮每次重绘后自动跟随其尺寸, DPI 和可见性, 支持任务栏自动隐藏,
  多显示器和垂直任务栏.
* 每 10 秒检查一次系统账户头像文件. 在 Windows 设置里更换头像后, 任务栏头像
  会自动更新, 不需要重启 Explorer.
* 如果找不到任何头像图片, 会绘制一个默认的人形占位图.

## 设置

* **自定义头像**: 图片完整路径. 留空使用当前 Windows 用户头像. 支持
  PNG, JPEG, BMP, GIF, 路径中可以包含 `%USERPROFILE%` 之类的环境变量.
* **头像边长**: 96 DPI 下的像素边长, 正方形, 会按任务栏 DPI 缩放. 默认 30.
  头像为带直角的正方形, 不做圆形裁剪.
* **绘制描边**: 给正方形头像加一圈半透明白边, 默认关闭.

## 限制

* 仅支持 Windows 10 原生任务栏. Windows 11 的 XAML 任务栏不支持, 安装后
  mod 会拒绝加载.
* 不支持 ExplorerPatcher, StartAllBack 等第三方任务栏替换方案.
* 头像绘制在开始按钮窗口内. 如果第三方主题把开始图标绘制在独立窗口或独立
  合成图层里, 头像可能仍会被盖住.
* 头像使用正方形裁剪, 非正方形图片会按中心裁剪.

## 安装

1. 打开 Windhawk, 点击"创建新 mod".
2. 把本文件内容粘贴到编辑器, 点击"编译 mod".
3. 编译成功后点击"安装 mod".

卸载或禁用 mod 后, 开始按钮会立即恢复成系统图标.
*/
// ==/WindhawkModReadme==

#include <windhawk_utils.h>

#include <gdiplus.h>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <new>
#include <string>
#include <vector>

using namespace Gdiplus;

namespace {

constexpr wchar_t kStateProperty[] = L"WhStartButtonAvatar.State";
constexpr wchar_t kAttachedProperty[] = L"WhStartButtonAvatar.Attached";

constexpr int kDefaultAvatarSize = 30;
constexpr int kMinAvatarSize = 16;
constexpr int kMaxAvatarSize = 64;
constexpr int kAvatarMargin = 2;
constexpr int kMinDrawSize = 8;

std::mutex g_settingsMutex;
std::mutex g_attachMutex;
std::wstring g_customAvatarPath;
int g_avatarSize96 = kDefaultAvatarSize;
bool g_drawBorder = false;

std::atomic<uint32_t> g_generation{1};
std::atomic<bool> g_stopping{false};
HANDLE g_watchThread = nullptr;
UINT g_syncMessage = 0;
UINT g_cleanupMessage = 0;
ULONG_PTR g_gdiplusToken = 0;
bool g_gdiplusStarted = false;

struct AvatarState {
    HDC memoryDc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ oldBitmap = nullptr;
    int width = 0;
    int height = 0;
    uint32_t generation = 0;
};

int GetAvatarSize96() {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    return g_avatarSize96;
}

bool GetDrawBorder() {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    return g_drawBorder;
}

std::wstring GetEnvString(const wchar_t* name) {
    DWORD length = GetEnvironmentVariableW(name, nullptr, 0);
    if (length == 0) {
        return {};
    }

    std::wstring value(length, L'\0');
    DWORD written = GetEnvironmentVariableW(name, value.data(), length);
    if (written == 0 || written >= length) {
        return {};
    }

    value.resize(written);
    return value;
}

std::wstring ExpandEnv(const std::wstring& value) {
    DWORD length = ExpandEnvironmentStringsW(value.c_str(), nullptr, 0);
    if (length == 0) {
        return value;
    }

    std::wstring expanded(length, L'\0');
    DWORD written = ExpandEnvironmentStringsW(value.c_str(), expanded.data(), length);
    if (written == 0 || written > length) {
        return value;
    }

    expanded.resize(wcslen(expanded.c_str()));
    return expanded;
}

bool FileExistsNonEmpty(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }

    WIN32_FILE_ATTRIBUTE_DATA attributes = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
        return false;
    }

    if (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        return false;
    }

    ULARGE_INTEGER size = {};
    size.LowPart = attributes.nFileSizeLow;
    size.HighPart = attributes.nFileSizeHigh;
    return size.QuadPart > 0;
}

bool HasImageExtension(const std::wstring& name) {
    std::wstring lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });

    const wchar_t* extensions[] = {L".png", L".jpg", L".jpeg", L".bmp", L".gif"};
    for (const wchar_t* extension : extensions) {
        size_t extensionLength = wcslen(extension);
        if (lower.size() >= extensionLength &&
            lower.compare(lower.size() - extensionLength, extensionLength, extension) == 0) {
            return true;
        }
    }

    return false;
}

void FindLargestImageRecursive(const std::wstring& directory,
                               int depth,
                               std::wstring* bestPath,
                               ULONGLONG* bestSize) {
    WIN32_FIND_DATAW findData = {};
    HANDLE find = FindFirstFileW((directory + L"\\*").c_str(), &findData);
    if (find == INVALID_HANDLE_VALUE) {
        return;
    }

    std::vector<std::wstring> subdirectories;
    do {
        if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0 && wcscmp(findData.cFileName, L".") != 0 &&
                wcscmp(findData.cFileName, L"..") != 0) {
                subdirectories.push_back(directory + L"\\" + findData.cFileName);
            }
            continue;
        }

        if (findData.nFileSizeHigh == 0 && findData.nFileSizeLow == 0) {
            continue;
        }

        std::wstring name = findData.cFileName;
        if (!HasImageExtension(name)) {
            continue;
        }

        ULARGE_INTEGER size = {};
        size.LowPart = findData.nFileSizeLow;
        size.HighPart = findData.nFileSizeHigh;
        if (size.QuadPart > *bestSize) {
            *bestSize = size.QuadPart;
            *bestPath = directory + L"\\" + name;
        }
    } while (FindNextFileW(find, &findData));
    FindClose(find);

    for (const std::wstring& subdirectory : subdirectories) {
        FindLargestImageRecursive(subdirectory, depth - 1, bestPath, bestSize);
    }
}

std::wstring GetCurrentUserSid() {
    static const std::wstring sid = []() -> std::wstring {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            return {};
        }

        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        if (size == 0) {
            CloseHandle(token);
            return {};
        }

        std::vector<BYTE> buffer(size);
        std::wstring result;
        if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
            auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
            LPWSTR sidString = nullptr;
            if (ConvertSidToStringSidW(user->User.Sid, &sidString)) {
                result = sidString;
                LocalFree(sidString);
            }
        }

        CloseHandle(token);
        return result;
    }();

    return sid;
}

std::wstring RegGetString(HKEY root, const std::wstring& subkey, const wchar_t* valueName) {
    DWORD size = 0;
    DWORD type = 0;
    if (RegGetValueW(root, subkey.c_str(), valueName, RRF_RT_REG_SZ, &type, nullptr, &size) !=
            ERROR_SUCCESS ||
        size < sizeof(wchar_t)) {
        return {};
    }

    std::wstring value(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey.c_str(), valueName, RRF_RT_REG_SZ, &type, value.data(), &size) !=
        ERROR_SUCCESS) {
        return {};
    }

    value.resize(wcslen(value.c_str()));
    return value;
}

std::wstring ResolveAvatarPath() {
    std::wstring customPath;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        customPath = g_customAvatarPath;
    }

    if (!customPath.empty()) {
        std::wstring expanded = ExpandEnv(customPath);
        if (FileExistsNonEmpty(expanded)) {
            return expanded;
        }
    }

    const std::wstring sid = GetCurrentUserSid();
    if (!sid.empty()) {
        const std::wstring key =
            L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + sid;
        const wchar_t* values[] = {L"Image448", L"Image240", L"Image192", L"Image1080",
                                   L"Image96",  L"Image64",  L"Image48",  L"Image40",
                                   L"Image32"};
        for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
            for (const wchar_t* value : values) {
                std::wstring path = RegGetString(root, key, value);
                if (FileExistsNonEmpty(path)) {
                    return path;
                }
            }
        }

        std::wstring publicDirectory = GetEnvString(L"PUBLIC");
        if (!publicDirectory.empty()) {
            std::wstring bestPath;
            ULONGLONG bestSize = 0;
            FindLargestImageRecursive(publicDirectory + L"\\AccountPictures\\" + sid, 1, &bestPath,
                                      &bestSize);
            if (!bestPath.empty()) {
                return bestPath;
            }
        }
    }

    std::wstring appData = GetEnvString(L"APPDATA");
    if (!appData.empty()) {
        std::wstring bestPath;
        ULONGLONG bestSize = 0;
        FindLargestImageRecursive(appData + L"\\Microsoft\\Windows\\AccountPictures", 2, &bestPath,
                                  &bestSize);
        if (!bestPath.empty()) {
            return bestPath;
        }
    }

    std::wstring programData = GetEnvString(L"ProgramData");
    if (!programData.empty()) {
        const wchar_t* fallbackNames[] = {L"user-192.png", L"user.png", L"user.bmp"};
        for (const wchar_t* name : fallbackNames) {
            std::wstring path = programData + L"\\Microsoft\\User Account Pictures\\" + name;
            if (FileExistsNonEmpty(path)) {
                return path;
            }
        }
    }

    return {};
}

void LoadSettings() {
    PCWSTR pathSetting = Wh_GetStringSetting(L"AvatarPath");
    std::wstring customPath = pathSetting ? pathSetting : L"";
    Wh_FreeStringSetting(pathSetting);

    if (customPath.size() >= 2 && customPath.front() == L'"' &&
        customPath.back() == L'"') {
        customPath = customPath.substr(1, customPath.size() - 2);
    }

    int size = Wh_GetIntSetting(L"Size");
    if (size == 0) {
        size = kDefaultAvatarSize;
    }
    size = std::clamp(size, kMinAvatarSize, kMaxAvatarSize);

    int border = Wh_GetIntSetting(L"DrawBorder");

    if (!customPath.empty()) {
        std::wstring expanded = ExpandEnv(customPath);
        if (!FileExistsNonEmpty(expanded)) {
            Wh_Log(L"Custom avatar image was not found, falling back to the account picture.");
        }
    }

    std::lock_guard<std::mutex> lock(g_settingsMutex);
    g_customAvatarPath = std::move(customPath);
    g_avatarSize96 = size;
    g_drawBorder = border != 0;
}

UINT GetDpiForWindowSafe(HWND hwnd) {
    using GetDpiForWindow_t = UINT(WINAPI*)(HWND);
    static auto getDpiForWindow = reinterpret_cast<GetDpiForWindow_t>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));

    UINT dpi = 0;
    if (getDpiForWindow) {
        dpi = getDpiForWindow(hwnd);
    }

    if (dpi == 0) {
        HDC dc = GetDC(hwnd);
        if (dc) {
            dpi = static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX));
            ReleaseDC(hwnd, dc);
        }
    }

    return dpi ? dpi : 96;
}

bool RenderAvatarDib(AvatarState* state, int width, int height) {
    if (!state || width < kMinDrawSize || height < kMinDrawSize) {
        return false;
    }

    std::wstring path = ResolveAvatarPath();
    Bitmap* source = nullptr;
    if (!path.empty()) {
        source = Bitmap::FromFile(path.c_str(), FALSE);
        if (source && (source->GetLastStatus() != Ok || source->GetWidth() == 0 ||
                       source->GetHeight() == 0)) {
            delete source;
            source = nullptr;
        }
    }

    Bitmap canvas(width, height, PixelFormat32bppARGB);
    if (canvas.GetLastStatus() != Ok) {
        delete source;
        return false;
    }

    {
        Graphics graphics(&canvas);
        graphics.SetCompositingMode(CompositingModeSourceOver);
        graphics.SetCompositingQuality(CompositingQualityHighQuality);
        graphics.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        graphics.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        graphics.SetSmoothingMode(SmoothingModeAntiAlias);
        graphics.Clear(Color(255, 55, 65, 75));

        if (source) {
            int sourceWidth = static_cast<int>(source->GetWidth());
            int sourceHeight = static_cast<int>(source->GetHeight());
            double scale = (std::max)(static_cast<double>(width) / sourceWidth,
                                      static_cast<double>(height) / sourceHeight);
            int cropWidth =
                (std::min)(static_cast<int>(std::lround(width / scale)), sourceWidth);
            int cropHeight =
                (std::min)(static_cast<int>(std::lround(height / scale)), sourceHeight);
            int sourceX = (sourceWidth - cropWidth) / 2;
            int sourceY = (sourceHeight - cropHeight) / 2;

            ImageAttributes attributes;
            attributes.SetWrapMode(WrapModeTileFlipXY);
            graphics.DrawImage(source, Rect(0, 0, width, height), sourceX, sourceY, cropWidth,
                               cropHeight, UnitPixel, &attributes);
        } else {
            SolidBrush background(Color(255, 92, 122, 153));
            graphics.FillRectangle(&background, 0, 0, width, height);

            SolidBrush foreground(Color(255, 245, 245, 245));
            REAL unit = static_cast<REAL>((std::min)(width, height));
            REAL headSize = unit * 0.30f;
            graphics.FillEllipse(&foreground, width * 0.5f - headSize / 2, height * 0.22f,
                                 headSize, headSize);
            graphics.FillEllipse(&foreground, width * 0.5f - width * 0.34f, height * 0.62f,
                                 width * 0.68f, height * 0.55f);
        }

        if (GetDrawBorder()) {
            REAL borderWidth =
                (std::max)(1.0f, static_cast<REAL>((std::min)(width, height)) / 30.0f);
            REAL inset = borderWidth / 2.0f;
            Pen border(Color(180, 255, 255, 255), borderWidth);
            graphics.DrawRectangle(&border, inset, inset, width - borderWidth,
                                   height - borderWidth);
        }
    }
    delete source;

    Rect lockRect(0, 0, width, height);
    BitmapData sourceData = {};
    if (canvas.LockBits(&lockRect, ImageLockModeRead, PixelFormat32bppARGB, &sourceData) != Ok) {
        return false;
    }

    BITMAPINFO bitmapInfo = {};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = width;
    bitmapInfo.bmiHeader.biHeight = -height;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;

    void* dibBits = nullptr;
    HBITMAP dib = CreateDIBSection(nullptr, &bitmapInfo, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    if (!dib || !dibBits) {
        canvas.UnlockBits(&sourceData);
        if (dib) {
            DeleteObject(reinterpret_cast<HGDIOBJ>(dib));
        }
        return false;
    }

    HDC memoryDc = CreateCompatibleDC(nullptr);
    if (!memoryDc) {
        canvas.UnlockBits(&sourceData);
        DeleteObject(reinterpret_cast<HGDIOBJ>(dib));
        return false;
    }

    HGDIOBJ oldBitmap = SelectObject(memoryDc, reinterpret_cast<HGDIOBJ>(dib));

    for (int y = 0; y < height; ++y) {
        const BYTE* sourceRow =
            sourceData.Stride >= 0
                ? static_cast<const BYTE*>(sourceData.Scan0) +
                      static_cast<ptrdiff_t>(y) * sourceData.Stride
                : static_cast<const BYTE*>(sourceData.Scan0) +
                      static_cast<ptrdiff_t>(height - 1 - y) * (-sourceData.Stride);
        BYTE* destinationRow =
            static_cast<BYTE*>(dibBits) + static_cast<size_t>(y) * width * 4;

        for (int x = 0; x < width; ++x) {
            destinationRow[x * 4 + 0] = sourceRow[x * 4 + 0];
            destinationRow[x * 4 + 1] = sourceRow[x * 4 + 1];
            destinationRow[x * 4 + 2] = sourceRow[x * 4 + 2];
            destinationRow[x * 4 + 3] = 255;
        }
    }

    canvas.UnlockBits(&sourceData);

    if (state->memoryDc) {
        if (state->oldBitmap) {
            SelectObject(state->memoryDc, state->oldBitmap);
        }
        DeleteDC(state->memoryDc);
    }
    if (state->bitmap) {
        DeleteObject(reinterpret_cast<HGDIOBJ>(state->bitmap));
    }

    state->memoryDc = memoryDc;
    state->bitmap = dib;
    state->oldBitmap = oldBitmap;
    state->width = width;
    state->height = height;
    return true;
}

void DrawAvatarOnStart(HWND start) {
    auto* state = reinterpret_cast<AvatarState*>(GetPropW(start, kStateProperty));
    if (!state || !state->memoryDc || state->width <= 0 || state->height <= 0) {
        return;
    }

    RECT client = {};
    if (!GetClientRect(start, &client)) {
        return;
    }

    const int x = (client.right - state->width) / 2;
    const int y = (client.bottom - state->height) / 2;
    HDC dc = GetDC(start);
    if (!dc) {
        return;
    }

    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, x, y, state->width, state->height, state->memoryDc, 0, 0,
               state->width, state->height, blend);
    ReleaseDC(start, dc);
}

void UpdateAvatar(HWND start) {
    if (g_stopping.load(std::memory_order_relaxed) || !IsWindow(start)) {
        return;
    }

    auto* state = reinterpret_cast<AvatarState*>(GetPropW(start, kStateProperty));
    if (!state) {
        state = new (std::nothrow) AvatarState();
        if (!state) {
            return;
        }
        SetPropW(start, kStateProperty, reinterpret_cast<HANDLE>(state));
    }

    RECT client = {};
    if (!GetClientRect(start, &client) || client.right <= 0 || client.bottom <= 0) {
        return;
    }

    const int dpi = static_cast<int>(GetDpiForWindowSafe(start));
    const int desiredSize = MulDiv(GetAvatarSize96(), dpi, 96);
    const int margin = MulDiv(kAvatarMargin, dpi, 96);
    int maxSize = (std::min)(client.right, client.bottom) - margin * 2;
    if (maxSize < kMinDrawSize) {
        maxSize = (std::min)(client.right, client.bottom);
    }
    int drawSize = (std::min)(desiredSize, maxSize);
    drawSize = std::clamp(drawSize, kMinDrawSize,
                          static_cast<int>((std::min)(client.right, client.bottom)));
    const int drawWidth = drawSize;
    const int drawHeight = drawSize;

    const uint32_t generation = g_generation.load(std::memory_order_relaxed);
    if (state->width != drawWidth || state->height != drawHeight ||
        state->generation != generation) {
        if (!RenderAvatarDib(state, drawWidth, drawHeight)) {
            return;
        }
        state->generation = generation;
        InvalidateRect(start, nullptr, FALSE);
        UpdateWindow(start);
    }
}

void FreeAvatarState(HWND start, bool repaint) {
    auto* state = reinterpret_cast<AvatarState*>(GetPropW(start, kStateProperty));
    if (!state) {
        return;
    }
    RemovePropW(start, kStateProperty);

    if (state->memoryDc) {
        if (state->oldBitmap) {
            SelectObject(state->memoryDc, state->oldBitmap);
        }
        DeleteDC(state->memoryDc);
    }
    if (state->bitmap) {
        DeleteObject(reinterpret_cast<HGDIOBJ>(state->bitmap));
    }
    delete state;

    if (repaint && IsWindow(start)) {
        InvalidateRect(start, nullptr, TRUE);
        UpdateWindow(start);
    }
}

LRESULT CALLBACK StartSubclass(HWND hwnd,
                               UINT message,
                               WPARAM wParam,
                               LPARAM lParam,
                               DWORD_PTR refData) {
    if (message == g_syncMessage) {
        if (!g_stopping.load(std::memory_order_relaxed)) {
            UpdateAvatar(hwnd);
        }
        return 0;
    }

    if (message == g_cleanupMessage) {
        FreeAvatarState(hwnd, true);
        return 0;
    }

    if (message == WM_NCDESTROY) {
        FreeAvatarState(hwnd, false);
        RemovePropW(hwnd, kAttachedProperty);
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }

    LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);

    if (!g_stopping.load(std::memory_order_relaxed)) {
        switch (message) {
            case WM_PAINT:
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_MOUSELEAVE:
            case WM_TIMER:
            case WM_NCPAINT:
                DrawAvatarOnStart(hwnd);
                break;
        }

        if (message == WM_WINDOWPOSCHANGED || message == WM_SIZE ||
            message == WM_SHOWWINDOW || message == WM_SETTINGCHANGE ||
            message == WM_THEMECHANGED || message == WM_DPICHANGED) {
            UpdateAvatar(hwnd);
        }
    }

    return result;
}

void AttachStart(HWND start) {
    if (g_stopping.load(std::memory_order_relaxed) || !IsWindow(start)) {
        return;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(start, &processId);
    if (processId != GetCurrentProcessId()) {
        return;
    }

    HWND taskbar = GetParent(start);
    if (!taskbar) {
        return;
    }

    wchar_t taskbarClass[64] = {};
    if (!GetClassNameW(taskbar, taskbarClass, ARRAYSIZE(taskbarClass))) {
        return;
    }
    if (wcscmp(taskbarClass, L"Shell_TrayWnd") != 0 &&
        wcscmp(taskbarClass, L"Shell_SecondaryTrayWnd") != 0) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_attachMutex);

    if (!GetPropW(start, kAttachedProperty)) {
        if (!WindhawkUtils::SetWindowSubclassFromAnyThread(start, StartSubclass, 0)) {
            Wh_Log(L"Failed to subclass the Start button.");
            return;
        }
        SetPropW(start, kAttachedProperty, reinterpret_cast<HANDLE>(1));
    }

    SendMessageTimeoutW(start, g_syncMessage, 0, 0, SMTO_ABORTIFHUNG, 1000, nullptr);
}

void DetachStart(HWND start) {
    if (!IsWindow(start)) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_attachMutex);

    SendMessageTimeoutW(start, g_cleanupMessage, 0, 0, SMTO_ABORTIFHUNG, 2000, nullptr);
    WindhawkUtils::RemoveWindowSubclassFromAnyThread(start, StartSubclass);
    RemovePropW(start, kAttachedProperty);
}

BOOL CALLBACK EnumStartProc(HWND hwnd, LPARAM lParam) {
    wchar_t className[64] = {};
    if (!GetClassNameW(hwnd, className, ARRAYSIZE(className))) {
        return TRUE;
    }
    if (wcscmp(className, L"Start") != 0) {
        return TRUE;
    }

    if (g_stopping.load(std::memory_order_relaxed)) {
        DetachStart(hwnd);
    } else {
        AttachStart(hwnd);
    }

    return TRUE;
}

BOOL CALLBACK EnumTaskbarProc(HWND hwnd, LPARAM lParam) {
    wchar_t className[64] = {};
    if (!GetClassNameW(hwnd, className, ARRAYSIZE(className))) {
        return TRUE;
    }
    if (wcscmp(className, L"Shell_TrayWnd") != 0 &&
        wcscmp(className, L"Shell_SecondaryTrayWnd") != 0) {
        return TRUE;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);
    if (processId != GetCurrentProcessId()) {
        return TRUE;
    }

    EnumChildWindows(hwnd, EnumStartProc, 0);
    return TRUE;
}

void SyncAllStartButtons() {
    EnumWindows(EnumTaskbarProc, 0);
}

void DetachAllStartButtons() {
    EnumWindows(EnumTaskbarProc, 0);
}

void CheckAvatarSourceChanged() {
    static std::wstring lastPath;
    static ULONGLONG lastSize = 0;
    static FILETIME lastWriteTime = {};

    std::wstring path = ResolveAvatarPath();
    WIN32_FILE_ATTRIBUTE_DATA attributes = {};
    ULONGLONG size = 0;
    FILETIME writeTime = {};

    if (!path.empty() &&
        GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
        ULARGE_INTEGER fileSize = {};
        fileSize.LowPart = attributes.nFileSizeLow;
        fileSize.HighPart = attributes.nFileSizeHigh;
        size = fileSize.QuadPart;
        writeTime = attributes.ftLastWriteTime;
    }

    if (path != lastPath || size != lastSize ||
        CompareFileTime(&writeTime, &lastWriteTime) != 0) {
        lastPath = std::move(path);
        lastSize = size;
        lastWriteTime = writeTime;
        g_generation.fetch_add(1, std::memory_order_relaxed);
    }
}

DWORD WINAPI WatchThread(LPVOID) {
    int tick = 0;
    while (!g_stopping.load(std::memory_order_relaxed)) {
        SyncAllStartButtons();

        if ((tick % 10) == 0) {
            CheckAvatarSourceChanged();
        }
        tick++;

        for (int i = 0; i < 10 && !g_stopping.load(std::memory_order_relaxed); ++i) {
            Sleep(100);
        }
    }

    return 0;
}

void StopWatchThread() {
    if (!g_watchThread) {
        return;
    }

    WaitForSingleObject(g_watchThread, 5000);
    CloseHandle(g_watchThread);
    g_watchThread = nullptr;
}

bool IsSupportedWindows() {
    using RtlGetVersion_t = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto rtlGetVersion =
        reinterpret_cast<RtlGetVersion_t>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                         "RtlGetVersion"));
    if (!rtlGetVersion) {
        return false;
    }

    OSVERSIONINFOW version = {};
    version.dwOSVersionInfoSize = sizeof(version);
    if (rtlGetVersion(&version) != 0) {
        return false;
    }

    return version.dwMajorVersion == 10 && version.dwBuildNumber >= 10240 &&
           version.dwBuildNumber < 22000;
}

}  // namespace

BOOL Wh_ModInit() {
    if (!IsSupportedWindows()) {
        Wh_Log(L"Only the native Windows 10 taskbar is supported.");
        return FALSE;
    }

    GdiplusStartupInput gdiplusInput;
    if (GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr) != Ok) {
        Wh_Log(L"GDI+ startup failed.");
        return FALSE;
    }
    g_gdiplusStarted = true;

    g_syncMessage = RegisterWindowMessageW(L"WhStartButtonAvatar.Sync");
    g_cleanupMessage = RegisterWindowMessageW(L"WhStartButtonAvatar.Cleanup");
    if (!g_syncMessage || !g_cleanupMessage) {
        Wh_Log(L"RegisterWindowMessageW failed.");
        GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
        g_gdiplusStarted = false;
        return FALSE;
    }

    LoadSettings();
    g_stopping.store(false, std::memory_order_relaxed);

    g_watchThread = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr);
    if (!g_watchThread) {
        Wh_Log(L"Failed to create the watch thread.");
        GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
        g_gdiplusStarted = false;
        return FALSE;
    }

    return TRUE;
}

void Wh_ModAfterInit() {
    if (!g_stopping.load(std::memory_order_relaxed)) {
        SyncAllStartButtons();
    }
}

void Wh_ModSettingsChanged() {
    LoadSettings();
    g_generation.fetch_add(1, std::memory_order_relaxed);
    if (!g_stopping.load(std::memory_order_relaxed)) {
        SyncAllStartButtons();
    }
}

void Wh_ModBeforeUninit() {
    g_stopping.store(true, std::memory_order_relaxed);
    StopWatchThread();
    DetachAllStartButtons();
}

void Wh_ModUninit() {
    g_stopping.store(true, std::memory_order_relaxed);
    StopWatchThread();
    DetachAllStartButtons();

    if (g_gdiplusStarted) {
        GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
        g_gdiplusStarted = false;
    }
}
