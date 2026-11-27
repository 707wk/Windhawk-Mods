// ==WindhawkMod==
// @id block-youdao-dict-downloads
// @name 阻止有道词典创建 Downloads 文件夹
// @description 阻止 YoudaoDict.exe 在用户的“我的文档”下创建 Downloads 文件夹
// @version 1.0
// @author YourName
// @include YoudaoDict.exe
// @compilerOptions -lole32 -lshell32 -lshlwapi
// ==/WindhawkMod==

#include <windhawk_api.h>
#include <windows.h>
#include <shlwapi.h>
#include <shlobj.h>      // 提供 SHGetFolderPathW, CSIDL_PERSONAL
#include <string>

// 全局变量：存储要阻止的完整路径
std::wstring g_BlockedPath;

// 获取当前用户的“我的文档”路径（使用 SHGetFolderPathW，无需外部 GUID）
std::wstring GetMyDocumentsPath() {
    wchar_t path[MAX_PATH];
    HRESULT hr = SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, SHGFP_TYPE_CURRENT, path);
    if (SUCCEEDED(hr)) {
        return std::wstring(path);
    }
    return L"";
}

typedef BOOL (WINAPI *CreateDirectoryW_t)(LPCWSTR, LPSECURITY_ATTRIBUTES);
CreateDirectoryW_t CreateDirectoryW_Original = nullptr;

BOOL WINAPI CreateDirectoryW_Hook(LPCWSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes) {
    // 确认进程为 YoudaoDict.exe
    WCHAR processName[MAX_PATH];
    GetModuleFileNameW(NULL, processName, MAX_PATH);
    PathStripPathW(processName);
    if (_wcsicmp(processName, L"YoudaoDict.exe") != 0) {
        return CreateDirectoryW_Original(lpPathName, lpSecurityAttributes);
    }

    // 规范化路径（去除末尾反斜杠）
    std::wstring path(lpPathName);
    if (!path.empty() && path.back() == L'\\') path.pop_back();

    // 检查是否为我们要阻止的目标路径
    if (_wcsicmp(path.c_str(), g_BlockedPath.c_str()) == 0) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    return CreateDirectoryW_Original(lpPathName, lpSecurityAttributes);
}

BOOL Wh_ModInit() {
    // 动态获取“我的文档”路径
    std::wstring myDocsPath = GetMyDocumentsPath();
    if (myDocsPath.empty()) {
        Wh_Log(L"获取“我的文档”路径失败，模组将不会生效。");
        return FALSE;
    }

    // 构造完整的阻止路径：我的文档\Downloads
    g_BlockedPath = myDocsPath + L"\\Downloads";
    Wh_Log(L"将阻止创建文件夹: %s", g_BlockedPath.c_str());

    // 挂钩 CreateDirectoryW
    Wh_SetFunctionHook((void*)CreateDirectoryW, (void*)CreateDirectoryW_Hook, (void**)&CreateDirectoryW_Original);
    return TRUE;
}