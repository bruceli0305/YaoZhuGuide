// Run from the addon directory; see README.md for the build command.
#include "../YaoZhuGuide.cpp"
#include "../BrowserMediaTransport.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

int main()
{
    assert(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
    assert(ParseBilibiliNickname(LR"({"code":0,"data":{"isLogin":true,"uname":"测试昵称<&>"}})") == L"测试昵称<&>");
    for (const auto* invalid : {
        LR"({"code":-101,"data":{"isLogin":false,"uname":"stale"}})",
        LR"({"code":0,"data":{"isLogin":false,"uname":"stale"}})",
        LR"({"code":0,"data":{"isLogin":true,"uname":""}})",
        LR"({"code":0,"data":{"isLogin":true,"uname":"bad\nname"}})",
        LR"({"code":0,"data":{"isLogin":"true","uname":"bad"}})", L"not JSON"})
        assert(ParseBilibiliNickname(invalid).empty());
    assert(ParseBilibiliNickname(L"{\"code\":0,\"data\":{\"isLogin\":true,\"uname\":\"" + std::wstring(65, L'x') + L"\"}}").empty());
    assert(ParseBilibiliNickname(std::wstring(65537, L'x')).empty());
    assert(!ParseBilibiliAccount(L"not JSON").has_value());
    assert(!ParseBilibiliAccount(LR"({"code":-500,"message":"network error"})").has_value());
    assert(!ParseBilibiliAccount(LR"({"code":0,"data":{"isLogin":true,"uname":""}})").has_value());
    const auto signedOut = ParseBilibiliAccount(LR"({"code":-101})");
    assert(signedOut.has_value() && signedOut->empty());
    const auto anonymous = ParseBilibiliAccount(LR"({"code":0,"data":{"isLogin":false}})");
    assert(anonymous.has_value() && anonymous->empty());
    const auto knownAccount = ParseBilibiliAccount(LR"({"code":0,"data":{"isLogin":true,"uname":"verified"}})");
    assert(knownAccount.has_value() && *knownAccount == L"verified");
    assert(IsBilibiliLoginUrl(L"https://passport.bilibili.com/login?gourl=https%3A%2F%2Fwww.bilibili.com"));
    assert(IsBilibiliLoginUrl(L"https://passport.bilibili.com/pc/passport/login/"));
    for (const auto* invalid : {L"https://passport.bilibili.com.evil/login", L"https://passport.bilibili.com@evil/login",
        L"http://passport.bilibili.com/login", L"https://passport.bilibili.com/register", L"https://www.bilibili.com/"}) assert(!IsBilibiliLoginUrl(invalid));
    assert(CatalogApiUrl(L"/catalog") == L"https://v2.gw2.org.cn/api/internal/content/guides?topic=bilibili");
    assert(CatalogApiUrl(L"/catalog/bilibili-1846648930-c-1501296").ends_with(L"?category=bilibili-1846648930-c-1501296"));
    assert(CatalogApiUrl(L"/catalog/bilibili-1846648930-c-1501296/bilibili-bv1mvee6cego").ends_with(L"/bilibili-bv1mvee6cego"));
    for (const auto* invalid : {L"/catalog/../guides", L"/catalog/bilibili-1-c-1", L"/catalog/bilibili-1846648930-c-1?x=1",
        L"/catalog/bilibili-1846648930-c-1/bilibili-bv1mvee6cego/other", L"/catalog?url=https://evil"}) assert(CatalogApiUrl(invalid).empty());
    PlaybackLink link;
    assert(ParsePlaybackLink(L"https://player.bilibili.com/player.html?bvid=BV1mVee6cEgo&p=1&autoplay=0", link));
    assert(link.bvid == L"BV1mVee6cEgo" && link.part == 1);
    assert(ParsePlaybackLink(L"https://www.bilibili.com/video/BV1mVee6cEgo/?p=1", link));
    for (const auto* invalid : {
        L"https://www.bilibili.com.evil/video/BV1mVee6cEgo/", L"https://www.bilibili.com@evil/video/BV1mVee6cEgo/",
        L"http://www.bilibili.com/video/BV1mVee6cEgo/", L"https://www.bilibili.com/video/BV1mVee6cEgo/?p=2",
        L"https://www.bilibili.com/video/BV1mVee6cEgo/other", L"https://www.bilibili.com/video/BV1mVee6cEgo/?p=1&p=2",
        L"https://player.bilibili.com/player.html?bvid=BV1mVee6cEgo&cid=123",
        L"https://player.bilibili.com/player.html?bvid=BV1mVee6cEgo&page=2",
        L"https://player.bilibili.com/player.html?bvid=BV1mVee6cEgo%22", L"javascript:alert(1)"})
        assert(!ParsePlaybackLink(invalid, link));
    assert(IsPlaybackMediaUrl(L"https://upos.example.bilivideo.com/path?token=fixture"));
    for (const auto* invalid : {L"http://upos.bilivideo.com/path", L"https://bilivideo.com.evil/path",
        L"https://evil@upos.bilivideo.com/path", L"https://upos.bilivideo.com:444/path", L"https://upos.bilivideo.com/path\r\nX:1"})
        assert(!IsPlaybackMediaUrl(invalid));
    uint64_t start = 0, end = 0;
    assert(ParseMediaRange(L"bytes=0-", start, end) && start == 0 && end == 1048575);
    assert(ParseMediaRange(L"bytes=100-199", start, end) && start == 100 && end == 199);
    assert(ParseMediaRange(L"bytes=1048576-9000000", start, end) && end == 2097151);
    for (const auto* invalid : {L"bytes=-100", L"bytes=9-1", L"bytes=0-2,4-8", L"bytes=99999999999999999999-", L"bytes=1-2\r\nX:1"})
        assert(!ParseMediaRange(invalid, start, end));

    // Read the actual release DLL without executing its entry point.
    wchar_t dllPath[MAX_PATH]{};
    const auto pathLength = GetFullPathNameW(L"build\\x64\\Release\\YaoZhuGuide.dll", MAX_PATH, dllPath, nullptr);
    assert(pathLength > 0 && pathLength < MAX_PATH);
    g_module = LoadLibraryExW(dllPath, nullptr, LOAD_LIBRARY_AS_DATAFILE);
    assert(g_module);
    const auto resource = FindResourceW(g_module,
        MAKEINTRESOURCEW(IDR_YAOZHU_ICON), L"PNG");
    assert(resource);
    const auto bytes = LockResource(LoadResource(g_module, resource));
    assert(bytes);
    std::ifstream input("assets/YaoZhuGuideIcon.png", std::ios::binary);
    const std::vector<char> original{
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    assert(!original.empty());
    assert(SizeofResource(g_module, resource) == original.size());
    assert(std::memcmp(bytes, original.data(), original.size()) == 0);

    for (const auto& asset : {std::pair{IDR_YAOZHU_PLAYER_HTML, "playback-prototype/player.html"},
                             std::pair{IDR_YAOZHU_LIBRARY_JS, "playback-prototype/library.js"},
                             std::pair{IDR_YAOZHU_LOGIN_JS, "playback-prototype/login.js"},
                             std::pair{IDR_YAOZHU_WINDOW_JS, "playback-prototype/window.js"},
                             std::pair{IDR_YAOZHU_PLAYER_JS, "playback-prototype/player.js"}})
    {
        const auto embedded = FindResourceW(g_module, MAKEINTRESOURCEW(asset.first), RT_RCDATA);
        assert(embedded);
        const auto content = LockResource(LoadResource(g_module, embedded));
        std::ifstream assetInput(asset.second, std::ios::binary);
        const std::vector<char> expected{std::istreambuf_iterator<char>(assetInput), std::istreambuf_iterator<char>()};
        assert(!expected.empty() && content);
        assert(SizeofResource(g_module, embedded) == expected.size());
        assert(std::memcmp(content, expected.data(), expected.size()) == 0);
    }

    const auto addonModule = g_module;
    g_module = GetModuleHandleW(nullptr);
    const auto configPath = GetConfigPath();
    assert(GetFileAttributesW(configPath.c_str()) == INVALID_FILE_ATTRIBUTES);
    assert(ReadConfiguredUrl() == kDefaultUrl);
    assert(WritePrivateProfileStringW(L"Browser", L"Url",
        L"https://v2.gw2.org.cn/guides/bilibili-1846648930-c-8136102",
        configPath.c_str()));
    assert(ReadConfiguredUrl() == kDefaultUrl);
    assert(WritePrivateProfileStringW(L"Browser", L"Url",
        L"https://example.com/custom", configPath.c_str()));
    assert(ReadConfiguredUrl() == L"https://example.com/custom");
    assert(DeleteFileW(configPath.c_str()));
    g_module = addonModule;

    static std::string selectedTexture;
    static int textureRequests = 0;
    AddonAPI_t api{};
    api.InputBinds_RegisterWithString = [](const char*, NexusKeybindHandlerFn, const char*) {};
    api.InputBinds_Deregister = [](const char*) {};
    api.QuickAccess_Remove = [](const char*) {};
    api.QuickAccess_Add = [](const char*, const char* normal, const char* hover,
        const char*, const char*) {
        assert(std::strcmp(normal, hover) == 0);
        selectedTexture = normal;
    };
    api.Textures_GetOrCreateFromResource = [](const char* id, unsigned resourceId,
        HMODULE module) -> NexusTexture_t* {
        assert(std::strcmp(id, kNexusTextureIdentifier) == 0);
        assert(resourceId == IDR_YAOZHU_ICON && module == g_module);
        ++textureRequests;
        return nullptr; // Normal first-load behavior: GPU creation is queued.
    };
    g_nexusApi = &api;
    RegisterQuickAccess();
    assert(textureRequests == 1 && selectedTexture == kNexusTextureIdentifier);

    g_module = GetModuleHandleW(nullptr); // Test executable has no PNG resource.
    RegisterQuickAccess();
    assert(textureRequests == 1 && selectedTexture == kNexusIconIdentifier);
    g_module = addonModule;
    api.Textures_GetOrCreateFromResource = nullptr;
    RegisterQuickAccess();
    assert(selectedTexture == kNexusIconIdentifier);
    g_nexusApi = nullptr;
    FreeLibrary(g_module);
    g_module = nullptr;

    const auto liveModule = LoadLibraryW(dllPath);
    assert(liveModule);
    const auto liveDefinition = reinterpret_cast<AddonDefinition_t* (*)()>(
        GetProcAddress(liveModule, "GetAddonDef"));
    assert(liveDefinition);
    const auto definition = liveDefinition();
    assert(definition->Signature == 0xEA4022D7u);
    assert(definition->Version.Major == 1 && definition->Version.Minor == 1
        && definition->Version.Build == 8 && definition->Version.Revision == 0);
    assert(static_cast<int>(definition->Provider) == 2);
    assert(definition->UpdateLink && std::strcmp(definition->UpdateLink,
        "https://github.com/bruceli0305/YaoZhuGuide") == 0);
    FreeLibrary(liveModule);
    CoUninitialize();
    std::puts("PASS: playback, account, embedded resources, config migration and production signature/version");
}
