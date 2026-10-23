// Local acceptance host. This executable is never shipped with the addon.
#include <Windows.h>
#include <cstdint>
#include <string>
#include <cstdio>

struct Definition
{
    uint32_t signature, apiVersion;
    const char* name;
    uint16_t version[4];
    const char* author;
    const char* description;
    void (*load)(void*);
    void (*unload)();
};

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) { std::puts("preview.exe <absolute DLL> <isolated profile> <debug-port-or-0>"); return 2; }
    SetEnvironmentVariableW(L"WEBVIEW2_USER_DATA_FOLDER", argv[2]);
    const int port = _wtoi(argv[3]);
    if (port > 0)
    {
        const auto arguments = L"--remote-debugging-port=" + std::to_wstring(port);
        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", arguments.c_str());
    }
    const auto module = LoadLibraryW(argv[1]);
    if (!module) { std::printf("DLL load failed: %lu\n", GetLastError()); return 3; }
    const auto getDefinition = reinterpret_cast<Definition* (*)()>(GetProcAddress(module, "GetAddonDef"));
    if (!getDefinition) { FreeLibrary(module); return 4; }
    const auto definition = getDefinition();
    definition->load(nullptr);
    HWND window = nullptr;
    for (int attempt = 0; attempt < 200 && !window; ++attempt)
    {
        Sleep(100);
        const auto candidate = FindWindowW(L"YaoZhuGuideWindowClass", nullptr);
        DWORD owner = 0;
        if (candidate) GetWindowThreadProcessId(candidate, &owner);
        if (owner == GetCurrentProcessId()) window = candidate;
    }
    if (window)
    {
        std::puts("DLL_PREVIEW_READY");
        std::fflush(stdout);
        while (IsWindow(window)) Sleep(100);
    }
    definition->unload();
    FreeLibrary(module);
    std::puts("DLL_UNLOADED");
    return window ? 0 : 5;
}
