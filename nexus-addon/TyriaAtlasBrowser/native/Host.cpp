#include "../NexusApi.h"
#include "Bilibili.h"
#include "Catalog.h"
#include "Diagnostics.h"
#include "LoginQr.h"
#include "Playback.h"
#include "PreviewOptions.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <winrt/base.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

using namespace yaozhu;
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;

NexusRenderFn render;
NexusRenderFn renderOptions;
NexusKeybindHandlerFn keybind;
NexusKeybindHandlerFn mouseBind;
bool* visibility;
bool optionsVisible;
std::string settingsPath;
constexpr char kMouseBind[] = "KB_YAOZHUGUIDE_MOUSE_PASSTHROUGH";
constexpr WPARAM kPreviewOptionsCommand = 0x1ff0;

void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void Hr(HRESULT result, const char* message)
{
    if (FAILED(result)) {
        std::fprintf(stderr, "%s (0x%08lX)\n", message, static_cast<unsigned long>(result));
        throw std::runtime_error(message);
    }
}

void WaitFor(const auto& condition, const char* message, std::chrono::milliseconds limit = 20s)
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    do {
        if (condition()) return;
        std::this_thread::sleep_for(16ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error(message);
}

LRESULT CALLBACK PreviewWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam)) return 1;
    return DefWindowProcW(window, message, wParam, lParam);
}

struct Graphics {
    HWND window = nullptr;
    ComPtr<IDXGISwapChain> chain;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    Graphics()
    {
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = PreviewWindowProc;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hInstance = instance;
        windowClass.lpszClassName = L"YaoZhuGuideNativePreview";
        Check(RegisterClassW(&windowClass) != 0, "Register preview window");
        window = CreateWindowExW(0, windowClass.lpszClassName, L"小夭竺宝典 · 原生预览", WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, 1024, 650, nullptr, nullptr, instance, nullptr);
        Check(window, "CreateWindow");
        DXGI_SWAP_CHAIN_DESC description{};
        description.BufferDesc.Width = 1024;
        description.BufferDesc.Height = 650;
        description.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 1;
        description.SampleDesc.Count = 1;
        description.OutputWindow = window;
        description.Windowed = TRUE;
        Hr(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &description, &chain, &device, nullptr, &context), "Create D3D11 device");
    }

    ~Graphics()
    {
        chain.Reset();
        if (window) DestroyWindow(window);
    }
};

void CheckCatalog()
{
    Check(Matches("激战2 Fractal", " fractAL ") && !Matches("小夭竺", "特性"), "Search");
    Check(WatchUrl("BV12NhC62EVk", 2) == L"https://www.bilibili.com/video/BV12NhC62EVk?p=2"
        && WatchUrl("BV/2NhC62EVk", 1).empty(), "Watch URL");
    const auto sample = R"({"entries":[
      {"category":"bilibili-1846648930-c-1","slug":"bilibili-bv12nhc62evk","title":"正确视频"},
      {"category":"bilibili-1846648930-c-2","slug":"bilibili-bv12nhc62evk","title":"其他选集"},
      {"category":"bilibili-1846648930-c-1","slug":"x/y","title":"无效视频"}
    ]})";
    Check(ParseCatalog(Page::Videos, sample, "bilibili-1846648930-c-1").rows.size() == 1, "Validate catalog rows");
    atlas_browser::MediaTransport transport;
    const auto load = [&](Page page, std::string_view category = {}, std::string_view slug = {}) {
        auto request = Request(transport, page, category, slug);
        WaitFor([&] { return request->complete.load(); }, "Catalog request timed out");
        if (request->result.status != 200)
            std::fprintf(stderr, "catalog status %u upstream %u stage %s Windows %u\n", request->result.status,
                request->result.upstreamStatus, request->result.failure, request->result.nativeError);
        Check(request->result.status == 200, "Catalog request failed");
        return std::move(request->data);
    };
    const auto directory = load(Page::Collections);
    Check(!directory.rows.empty(), "No collections");
    const auto& category = directory.rows.front().id;
    const auto list = load(Page::Videos, category);
    Check(!list.rows.empty(), "No videos");
    const auto detail = load(Page::Detail, category, list.rows.front().id);
    Check(detail.detail && !detail.detail->parts.empty(), "No video parts");
    std::printf("catalog: %zu collections, %zu videos in first collection, %zu parts in first detail\n",
        directory.rows.size(), list.rows.size(), detail.detail->parts.size());
}

void CheckQr()
{
    const auto fingerprint = [](std::string_view text) {
        const auto qr = EncodeLoginQr(text);
        Check(qr.has_value(), "QR code fixture did not encode");
        uint32_t hash = 0x811c9dc5;
        for (const auto dark : qr->dark) hash = (hash ^ static_cast<uint32_t>(dark)) * 0x01000193u;
        return hash;
    };
    // Compared against the repository's existing uqr encoder in byte mode, version 10-L, mask 0.
    Check(fingerprint("https://account.bilibili.com/h5/account-h5/auth/scan-web?qrcode_key=fixtureOnly20261126") == 0xdfe348d9,
        "QR code did not match independent fixture");
    Check(fingerprint(std::string(271, 'x')) == 0x728a1ad5 && !EncodeLoginQr(std::string(272, 'x')),
        "QR code capacity or maximum-size matrix changed");
    std::puts("login QR: reference and maximum-capacity matrices match");
}

std::wstring CheckBilibiliLogin(const std::filesystem::path& qrFile)
{
    const auto login = StartBilibiliLogin();
    const auto qr = EncodeLoginQr(login.link);
    Check(login.state == BilibiliLoginState::Waiting && qr, "Failed to generate Bilibili login QR");
    {
        constexpr int scale = 8, padding = 4;
        constexpr int width = (LoginQr::size + 2 * padding) * scale;
        std::ofstream output(qrFile, std::ios::binary | std::ios::trunc);
        Check(output.good(), "Failed to open QR image file");
        output << "P5\n" << width << ' ' << width << "\n255\n";
        for (int y = 0; y < width; ++y) for (int x = 0; x < width; ++x) {
            const auto column = x / scale - padding, row = y / scale - padding;
            const auto dark = column >= 0 && row >= 0 && column < LoginQr::size && row < LoginQr::size
                && qr->dark[static_cast<size_t>(row * LoginQr::size + column)];
            output.put(static_cast<char>(dark ? 0 : 255));
        }
        Check(output.good(), "Failed to save QR image");
    }
    std::puts("login QR: ready for confirmation");
    std::fflush(stdout);
    std::wstring cookie;
    const auto deadline = GetTickCount64() + 177000;
    while (GetTickCount64() < deadline) {
        std::this_thread::sleep_for(2s);
        auto result = PollBilibiliLogin(login.key);
        if (result.state == BilibiliLoginState::SignedIn) {
            cookie = std::move(result.cookie);
            break;
        }
        if (result.state == BilibiliLoginState::Error || result.state == BilibiliLoginState::Expired) break;
    }
    Check(!cookie.empty(), "Bilibili login was not confirmed");
    std::puts("login QR: Bilibili confirmed the session");
    std::fflush(stdout);
    return cookie;
}

RemoteTracks CheckPublishedTracks(std::wstring_view cookie, std::string_view slug = "bilibili-bv1mvee6cego",
    atlas_browser::MediaRoute route = atlas_browser::MediaRoute::Direct)
{
    atlas_browser::MediaTransport transport(route);
    const auto guide = Request(transport, Page::Detail, "bilibili-1846648930-c-9129286", slug);
    WaitFor([&] { return guide->complete.load(); }, "Published sample timed out");
    if (guide->result.status != 200)
        std::fprintf(stderr, "catalog status %u upstream %u stage %s Windows %u\n", guide->result.status,
            guide->result.upstreamStatus, guide->result.failure, guide->result.nativeError);
    Check(guide->result.status == 200 && guide->data.detail && !guide->data.detail->parts.empty()
        && guide->data.detail->parts.front().number == 1,
        "Published sample or part unavailable");
    const auto tracks = FetchBilibiliTracks(guide->data.detail->bvid, 1, cookie, &transport, transport.Generation());
    Check(tracks.has_value(), "Bilibili did not return playable tracks for the published sample");
    std::printf("published Bilibili sample: %up\n", tracks->height);
    return *tracks;
}

void DrawOptionsWindow()
{
    if (!optionsVisible || !renderOptions) return;
    const auto room = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({room.x * 0.5f, room.y * 0.5f}, ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(room.x - 18, 430.0f), std::min(room.y - 18, 300.0f)}, ImGuiCond_Appearing);
    if (ImGui::Begin("Nexus - YaoZhu Guide###GuideOptionsPreview", &optionsVisible)) renderOptions();
    ImGui::End();
}

void Frame(ImVec2 mouse = {-1, -1}, bool held = false)
{
    auto& io = ImGui::GetIO();
    io.MousePos = mouse;
    io.MouseDown[0] = held;
    ImGui::NewFrame();
    render();
    DrawOptionsWindow();
    ImGui::Render();
}

ImGuiWindow* ActiveChild(const char* name)
{
    for (auto* window : GImGui->Windows) {
        if (window->Active && std::strstr(window->Name, name))
            return window;
    }
    return nullptr;
}

void ClickAt(ImVec2 position)
{
    Frame(position);
    Frame(position, true);
    Frame(position);
}

struct PreviewWindow {
    HWND window;
    LONG_PTR normalExtended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    PreviewHotkeyStatus hotkey;
    int hotkeyId = 0;
    unsigned hotkeyRevision = 0;
    bool passMouse = false;
    int opacity = 100;

    explicit PreviewWindow(HWND handle) : window(handle) { ConfigureHotkey({}); }
    ~PreviewWindow() { if (hotkeyId) UnregisterHotKey(window, hotkeyId); }

    void ConfigureHotkey(PreviewHotkey next)
    {
        hotkey.conflict = false;
        if (hotkey.available && hotkey.current == next) return;
        const int nextId = hotkeyId == 1 ? 2 : 1;
        if (!RegisterHotKey(window, nextId, next.modifiers | MOD_NOREPEAT, next.key)) {
            hotkey.conflict = true;
            return;
        }
        if (hotkeyId) UnregisterHotKey(window, hotkeyId);
        hotkeyId = nextId;
        hotkey.current = next;
        hotkey.available = true;
    }

    void Apply(const PreviewOptions& options)
    {
        if (hotkeyRevision != options.hotkeyRevision) {
            hotkeyRevision = options.hotkeyRevision;
            ConfigureHotkey(options.hotkey);
        }
        const bool pass = options.passMouse && hotkey.available;
        const int opaque = options.opacity;
        if (passMouse == pass && opacity == opaque) return;
        const auto styles = normalExtended | ((pass || opaque < 100) ? WS_EX_LAYERED : 0)
            | (pass ? WS_EX_TRANSPARENT : 0);
        SetWindowLongPtrW(window, GWL_EXSTYLE, styles);
        if (pass || opaque < 100)
            Check(SetLayeredWindowAttributes(window, 0, static_cast<BYTE>(opaque * 255 / 100), LWA_ALPHA), "Apply preview opacity");
        if (passMouse != pass)
            Check(SetWindowPos(window, pass ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE), "Apply mouse passthrough");
        passMouse = pass;
        opacity = opaque;
    }
};

void RunPreview(const Graphics& graphics, ReadPreviewOptions readOptions)
{
    struct Backends {
        bool platform = false, renderer = false;
        ~Backends() {
            if (renderer) ImGui_ImplDX11_Shutdown();
            if (platform) ImGui_ImplWin32_Shutdown();
        }
    } backends;
    backends.platform = ImGui_ImplWin32_Init(graphics.window);
    backends.renderer = backends.platform && ImGui_ImplDX11_Init(graphics.device.Get(), graphics.context.Get());
    Check(backends.renderer, "Initialize preview backends");
    ComPtr<ID3D11RenderTargetView> target;
    UINT width = 0, height = 0;
    PreviewWindow window{graphics.window};
    PreviewOptions options;
    if (readOptions) readOptions(&options, &window.hotkey);
    AppendMenuW(GetSystemMenu(graphics.window, FALSE), MF_STRING, kPreviewOptionsCommand, L"插件配置…");
    Check(SetWindowPos(graphics.window, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW), "Show preview window");
    SetForegroundWindow(graphics.window);
    for (;;) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_SYSCOMMAND && message.wParam == kPreviewOptionsCommand) {
                optionsVisible = true;
                continue;
            }
            if (message.message == WM_HOTKEY && message.wParam == static_cast<WPARAM>(window.hotkeyId) && mouseBind) {
                if (!optionsVisible || window.passMouse) mouseBind(kMouseBind, false);
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (!IsWindow(graphics.window)) break;
        if (IsIconic(graphics.window)) {
            WaitMessage();
            continue;
        }
        RECT client{};
        Check(GetClientRect(graphics.window, &client), "Read preview window size");
        const auto nextWidth = static_cast<UINT>(client.right);
        const auto nextHeight = static_cast<UINT>(client.bottom);
        if (!nextWidth || !nextHeight) {
            WaitMessage();
            continue;
        }
        if (nextWidth != width || nextHeight != height) {
            graphics.context->OMSetRenderTargets(0, nullptr, nullptr);
            target.Reset();
            Hr(graphics.chain->ResizeBuffers(0, nextWidth, nextHeight, DXGI_FORMAT_UNKNOWN, 0), "Resize preview");
            ComPtr<ID3D11Texture2D> buffer;
            Hr(graphics.chain->GetBuffer(0, IID_PPV_ARGS(&buffer)), "Read preview back buffer");
            Hr(graphics.device->CreateRenderTargetView(buffer.Get(), nullptr, &target), "Create preview render target");
            width = nextWidth;
            height = nextHeight;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        render();
        DrawOptionsWindow();
        ImGui::Render();
        constexpr float background[]{0.075f, 0.085f, 0.11f, 1.0f};
        auto* view = target.Get();
        graphics.context->OMSetRenderTargets(1, &view, nullptr);
        graphics.context->ClearRenderTargetView(view, background);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        Hr(graphics.chain->Present(1, 0), "Present preview");
        if (readOptions) {
            readOptions(&options, &window.hotkey);
            window.Apply(options);
        }
    }
}

RemoteTracks ReadRemoteTracks()
{
    const auto read = [](size_t limit) {
        std::string line;
        for (int ch; (ch = std::cin.get()) != '\n' && ch != EOF;) {
            Check(line.size() < limit && ch >= 0x20 && ch <= 0x7e, "Invalid private playback input");
            line += static_cast<char>(ch);
        }
        Check(!line.empty(), "Missing private playback input");
        return line;
    };
    const auto video = read(8192), audio = read(8192), duration = read(10), height = read(4);
    Check(duration.find_first_not_of("0123456789") == std::string::npos
        && height.find_first_not_of("0123456789") == std::string::npos, "Invalid playback metadata");
    RemoteTracks tracks{std::wstring(video.begin(), video.end()), std::wstring(audio.begin(), audio.end()),
        std::stoull(duration), static_cast<unsigned>(std::stoul(height))};
    Check(ValidRemoteTracks(tracks), "Unsupported playback input");
    return tracks;
}

const AddonDefinition_t* CheckAddonDefinition(HMODULE library, bool interactive)
{
    const auto getDefinition = reinterpret_cast<AddonDefinition_t* (*)()>(
        reinterpret_cast<void*>(GetProcAddress(library, "GetAddonDef")));
    Check(getDefinition != nullptr, "GetAddonDef export");
    const auto* definition = getDefinition();
    Check(definition->Signature == 0xEA4022D7u && definition->APIVersion == 6
        && definition->Version.Major == 2 && definition->Version.Minor == 0
        && definition->Version.Build == 2 && definition->Version.Revision == 0, "Native addon identity and version");
    if (interactive) Check(definition->Provider == UP_None && !definition->UpdateLink, "Preview update settings");
    else Check(std::string_view(definition->Name) == "小夭竺宝典" && definition->Provider == UP_GitHub
        && definition->UpdateLink && std::string_view(definition->UpdateLink) == "https://github.com/bruceli0305/YaoZhuGuide",
        "Release identity and update settings");
    return definition;
}

struct Library { HMODULE value; ~Library() { FreeLibrary(value); } };

void RunAddon(const std::wstring& path, const Graphics& graphics, bool interactive, const wchar_t* sample,
    const RemoteTracks* remote)
{
    const auto library = LoadLibraryW(path.c_str());
    Check(library, "Load DLL");
    const Library cleanup{library};
    const auto* definition = CheckAddonDefinition(library, interactive && GetProcAddress(library, "GuidePreviewWindowOptions"));
    if (sample) {
        const auto setMedia = reinterpret_cast<void (*)(const wchar_t*)>(
            reinterpret_cast<void*>(GetProcAddress(library, "SetGuidePreviewMedia")));
        Check(setMedia != nullptr, "Load the interactive preview DLL to play a local test clip");
        setMedia(std::filesystem::absolute(sample).c_str());
    }
    if (remote) {
        const auto setRemote = reinterpret_cast<bool (*)(const wchar_t*, const wchar_t*, uint64_t, unsigned)>(
            reinterpret_cast<void*>(GetProcAddress(library, "SetGuideRemoteSample")));
        Check(setRemote && setRemote(remote->video.c_str(), remote->audio.c_str(), remote->durationMs, remote->height),
            "Load the interactive preview DLL to play the Bilibili sample");
    }
    const auto allocate = +[](size_t size, void*) { return std::malloc(size); };
    const auto release = +[](void* data, void*) { std::free(data); };
    ImGui::SetAllocatorFunctions(allocate, release);
    ImGui::CreateContext();
    struct Context { ~Context() { ImGui::DestroyContext(); } } imgui;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1024, 650};
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    struct SettingsDirectory {
        std::filesystem::path path;
        bool temporary = false;
        ~SettingsDirectory() {
            if (!temporary) return;
            std::error_code ignored;
            const auto root = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path(ignored), ignored);
            const auto target = std::filesystem::canonical(path, ignored);
            if (!ignored && !root.empty() && target.parent_path() == root
                && target.filename().wstring().starts_with(L"YaoZhuGuideTest-"))
                std::filesystem::remove_all(target, ignored);
        }
    } settingsDirectory;
    if (interactive) {
        wchar_t local[32768]{};
        const auto count = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ARRAYSIZE(local));
        if (count && count < ARRAYSIZE(local)) settingsDirectory.path = std::filesystem::path(local) / L"YaoZhuGuide" / L"NativePreview";
    } else {
        settingsDirectory.path = std::filesystem::temp_directory_path() /
            (L"YaoZhuGuideTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        Check(std::filesystem::create_directory(settingsDirectory.path), "Create isolated settings directory");
        settingsDirectory.temporary = true;
    }
    const auto encodedPath = settingsDirectory.path.u8string();
    settingsPath.assign(encodedPath.begin(), encodedPath.end());
    AddonAPI_t api{};
    api.SwapChain = graphics.chain.Get();
    api.ImguiContext = ImGui::GetCurrentContext();
    api.ImguiMalloc = reinterpret_cast<void*>(allocate);
    api.ImguiFree = reinterpret_cast<void*>(release);
    api.Log = [](NexusLogLevel, const char* channel, const char* message) { std::printf("[%s] %s\n", channel, message); };
    api.GUI_Register = [](NexusRenderType type, NexusRenderFn handler) {
        if (type == NexusRenderType::Render) render = handler;
        else if (type == NexusRenderType::OptionsRender) renderOptions = handler;
    };
    api.GUI_Deregister = [](NexusRenderFn handler) {
        if (render == handler) render = nullptr;
        if (renderOptions == handler) renderOptions = nullptr;
    };
    api.GUI_RegisterCloseOnEscape = [](const char*, bool* value) { visibility = value; };
    api.GUI_DeregisterCloseOnEscape = [](const char*) { visibility = nullptr; };
    api.Paths_GetAddonDirectory = [](const char*) { return settingsPath.c_str(); };
    api.InputBinds_RegisterWithString = [](const char* identifier, NexusKeybindHandlerFn handler, const char* chord) {
        if (std::strcmp(identifier, kMouseBind) == 0 && std::strcmp(chord, "ALT+SHIFT+P") == 0) mouseBind = handler;
        else if (std::strcmp(identifier, "KB_YAOZHUGUIDE_TOGGLE") == 0) keybind = handler;
    };
    api.InputBinds_Deregister = [](const char* identifier) {
        if (std::strcmp(identifier, kMouseBind) == 0) mouseBind = nullptr;
        else if (std::strcmp(identifier, "KB_YAOZHUGUIDE_TOGGLE") == 0) keybind = nullptr;
    };
    api.QuickAccess_Add = [](const char*, const char*, const char*, const char*, const char*) {};
    api.QuickAccess_Remove = [](const char*) {};
    definition->Load(&api);
    struct Addon {
        AddonUnloadFn unload;
        ~Addon() { if (unload) unload(); }
    } addon{definition->Unload};
    Check(render && renderOptions && keybind && mouseBind && !visibility, "Nexus registrations without global Escape close");
    keybind("KB_YAOZHUGUIDE_TOGGLE", false);
    if (interactive) {
        const auto options = reinterpret_cast<ReadPreviewOptions>(
            reinterpret_cast<void*>(GetProcAddress(library, "GuidePreviewWindowOptions")));
        RunPreview(graphics, options);
        return;
    }
    WaitFor([] {
        Frame();
        const auto* tree = ActiveChild("/tree-results_");
        return tree && tree->DC.CursorMaxPos.y - tree->DC.CursorStartPos.y > 120;
    }, "Collection tree unavailable");
    const auto origin = ActiveChild("/tree-results_")->DC.CursorStartPos;
    ClickAt({origin.x + 32, origin.y + 8});
    WaitFor([&] {
        ClickAt({origin.x + 55, origin.y + 44});
        const auto* info = ActiveChild("/video-info_");
        return info && info->DC.CursorMaxPos.y - info->DC.CursorStartPos.y > 45;
    }, "Video detail unavailable in the player pane");
    Check(ActiveChild("/tree-results_") && ActiveChild("/player_"), "Catalog and player stay visible together");
    const auto* guide = ImGui::FindWindowByName("###YaoZhuGuide");
    Check(guide, "Guide window missing");
    if (visibility) *visibility = false; // Simulate Nexus closing registered windows on game Escape.
    Frame();
    Check(ActiveChild("/tree-results_") && ActiveChild("/video-info_"), "Escape closed the guide or lost the selected video");
    const auto regular = guide->Size;
    const auto regularPos = guide->Pos;
    const float playerWidth = ActiveChild("/player_")->Size.x;
    const auto clickFullscreen = [] {
        const auto* actions = ActiveChild("/player-actions_");
        Check(actions, "Player control bar unavailable");
        ClickAt({actions->Pos.x + actions->Size.x - 16, actions->Pos.y + 12});
        Frame();
    };
    clickFullscreen();
    Check(!ActiveChild("/tree-results_") && !ActiveChild("/video-info_") && ActiveChild("/player_")->Size.x > playerWidth
        && guide->Size.x == regular.x && guide->Size.y == regular.y && guide->Pos.x == regularPos.x && guide->Pos.y == regularPos.y,
        "Fullscreen did not keep the guide window bounds");
    clickFullscreen();
    Check(ActiveChild("/tree-results_") && ActiveChild("/video-info_") && ActiveChild("/player_")->Size.x == playerWidth,
        "Guide columns were not restored");
    const auto point = ActiveChild("/player_")->Pos;
    const ImVec2 mouse{point.x + 30, point.y + 90};
    mouseBind(kMouseBind, false);
    Frame(mouse);
    Frame(mouse);
    Check((guide->Flags & ImGuiWindowFlags_NoMouseInputs) && !io.WantCaptureMouse, "Guide still intercepts the mouse");
    mouseBind(kMouseBind, true);
    Frame(mouse);
    Check(!io.WantCaptureMouse, "Shortcut release toggled mouse passthrough");
    mouseBind(kMouseBind, false);
    Frame(mouse);
    Frame(mouse);
    Check(!(guide->Flags & ImGuiWindowFlags_NoMouseInputs) && io.WantCaptureMouse, "Guide did not regain mouse input");
    const auto* actions = ActiveChild("/player-actions_");
    Check(actions, "Mouse passthrough control unavailable");
    ClickAt({actions->Pos.x + actions->Size.x - 70, actions->Pos.y + 12});
    Frame(mouse);
    Frame(mouse);
    Check((guide->Flags & ImGuiWindowFlags_NoMouseInputs) && !io.WantCaptureMouse, "Passthrough button did not activate");
    keybind("KB_YAOZHUGUIDE_TOGGLE", false);
    Frame(mouse);
    Frame(mouse);
    Check(!(guide->Flags & ImGuiWindowFlags_NoMouseInputs) && io.WantCaptureMouse, "Quick Access did not recover input");
    optionsVisible = true;
    Frame();
    Frame();
    const auto* settings = ImGui::FindWindowByName("###GuideOptionsPreview");
    Check(settings && settings->Active && ActiveChild("/tree-results_"), "Nexus settings unavailable beside the player");
    const auto slider = settings->DC.CursorStartPos;
    ClickAt({slider.x + 105, slider.y + 26});
    Frame();
    unsigned maxAlpha = 0;
    for (const auto& vertex : guide->DrawList->VtxBuffer) maxAlpha = std::max(maxAlpha, vertex.col >> IM_COL32_A_SHIFT);
    Check(maxAlpha > 50 && maxAlpha < 240, "Opacity setting did not affect the player overlay");
    optionsVisible = false;
    Frame();
    Check(ActiveChild("/tree-results_") && ActiveChild("/video-info_"), "Leaving settings lost the selected video");
    const auto title = guide->TitleBarRect();
    ClickAt({title.Max.x - 15, (title.Min.y + title.Max.y) * 0.5f});
    Frame();
    Check(!ActiveChild("/tree-results_"), "Title bar close did not hide the guide");
    keybind("KB_YAOZHUGUIDE_TOGGLE", false);
    Frame();
    Check(ActiveChild("/tree-results_") && ActiveChild("/video-info_"), "Reopening did not retain the selected video");
    io.DisplaySize = {500, 390};
    WaitFor([] { Frame(); return ActiveChild("/tree-results_") && ActiveChild("/player_"); }, "Narrow layout unavailable");
    io.DisplaySize = {340, 360};
    WaitFor([] { Frame(); return ActiveChild("/tree-results_") && ActiveChild("/player_"); }, "Stacked layout unavailable");
    definition->Unload();
    addon.unload = nullptr;
    Check(!render && !renderOptions && !keybind && !mouseBind && !visibility, "Nexus deregistration");
    const auto saved = GetPrivateProfileIntW(L"Display", L"Opacity", 0, (settingsDirectory.path / L"settings.ini").c_str());
    Check(saved >= 20 && saved < 100, "Opacity setting was not persisted");
    definition->Load(&api);
    addon.unload = definition->Unload;
    Check(render && keybind, "Reload native addon");
    keybind("KB_YAOZHUGUIDE_TOGGLE", false);
    Frame(); Frame();
    unsigned restoredAlpha = 0;
    for (const auto& vertex : guide->DrawList->VtxBuffer) restoredAlpha = std::max(restoredAlpha, vertex.col >> IM_COL32_A_SHIFT);
    Check(std::abs(static_cast<int>(restoredAlpha) - static_cast<int>(255 * saved / 100)) <= 2, "Opacity was not restored after reload");
    std::puts("addon: catalog/details; Escape keeps guide open; manual close restores selection; fullscreen; Quick Access; opacity; compact layouts");
}

ComPtr<IAudioMeterInformation> ProcessAudioMeter()
{
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices)))
        || FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint))
        || FAILED(endpoint->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
            reinterpret_cast<void**>(manager.GetAddressOf())))
        || FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count))) return {};
    for (int index = 0; index < count; ++index) {
        ComPtr<IAudioSessionControl> session;
        ComPtr<IAudioSessionControl2> identity;
        ComPtr<IAudioMeterInformation> meter;
        DWORD pid = 0;
        if (SUCCEEDED(sessions->GetSession(index, &session)) && SUCCEEDED(session.As(&identity))
            && SUCCEEDED(identity->GetProcessId(&pid)) && pid == GetCurrentProcessId()
            && SUCCEEDED(session.As(&meter))) return meter;
    }
    return {};
}

void CheckPlayback(const std::wstring& path, const Graphics& graphics, const std::wstring& audioPath = {},
    UINT64 duration = 0, const RemoteTracks* remote = nullptr, bool firstFramesOnly = false,
    atlas_browser::MediaRoute route = atlas_browser::MediaRoute::Direct)
{
    Playback playback;
    const auto transport = remote
        ? std::make_shared<atlas_browser::MediaTransport>(route) : nullptr;
    struct CancelNetwork {
        const std::shared_ptr<atlas_browser::MediaTransport>& transport;
        ~CancelNetwork() { if (transport) transport->Cancel(); }
    } cancel{transport};
    Hr(remote ? playback.OpenRemote(*remote, transport) : playback.OpenLocal(path, audioPath, duration),
        remote ? "Open online sample tracks" : "Open owned test media");
    auto* engine = playback.Engine();
    WaitFor([&] {
        Hr(playback.MediaError(), "Read video metadata");
        return engine->GetReadyState() >= MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA;
    }, "Video metadata timed out", 8s);
    if (!audioPath.empty()) std::printf("split: video=%d audio=%d duration=%.3f\n",
        engine->HasVideo(), engine->HasAudio(), engine->GetDuration());
    Check(engine->HasAudio() && engine->HasVideo() && engine->GetDuration() >= 5, "Expected an A/V test fixture");
    Hr(engine->SetMuted(remote ? FALSE : TRUE), "Set smoke test audio mode");
    Hr(engine->SetVolume(remote ? 0.15 : 0.3), "Set volume");
    Hr(engine->Play(), "Play");
    ComPtr<IAudioMeterInformation> meter;
    float audioPeak = 0;
    const auto update = [&] {
        const auto result = playback.UpdateFrame(graphics.device.Get(), graphics.context.Get());
        Hr(result, "D3D11 frame upload");
        if (meter) {
            float peak = 0;
            if (SUCCEEDED(meter->GetPeakValue(&peak))) audioPeak = std::max(audioPeak, peak);
        }
        return result == S_OK;
    };
    unsigned frames = 0;
    unsigned timedFrames = 0;
    double maxFrameSkew = 0;
    WaitFor([&] {
        if (update()) {
            ++frames;
            const auto time = engine->GetCurrentTime();
            if (time >= 0.3) {
                ++timedFrames;
                maxFrameSkew = std::max(maxFrameSkew, std::abs(time - playback.PresentedTime() / 10000000.0));
            }
        }
        return frames >= 15 && engine->GetCurrentTime() >= 0.6;
    }, "No advancing frames", 5s);
    Check(playback.Texture() && timedFrames != 0, "No renderable timed frames");
    if (firstFramesOnly) return;
    const auto startupSkew = maxFrameSkew;
    if (remote) {
        std::printf("online: startup video-to-clock skew %.0f ms\n", startupSkew * 1000);
        std::fflush(stdout);
        maxFrameSkew = 0;
        unsigned steadyFrames = 0;
        WaitFor([&] {
            if (update()) {
                const auto time = engine->GetCurrentTime();
                if (time >= 1.5) {
                    ++steadyFrames;
                    maxFrameSkew = std::max(maxFrameSkew, std::abs(time - playback.PresentedTime() / 10000000.0));
                }
            }
            return steadyFrames >= 30 && engine->GetCurrentTime() >= 3.0;
        }, "No advancing frames during steady playback", 12s);
        std::printf("online: steady video-to-clock skew %.0f ms (%u frames)\n", maxFrameSkew * 1000, steadyFrames);
        std::fflush(stdout);
    } else {
        Check(maxFrameSkew < 0.25, "Frame presentation diverged from playback clock");
    }
    ComPtr<ID3D11Resource> output;
    playback.Texture()->GetResource(&output);
    ComPtr<ID3D11Texture2D> frame;
    Hr(output.As(&frame), "Read back the output texture");
    D3D11_TEXTURE2D_DESC description{};
    frame->GetDesc(&description);
    description.BindFlags = 0;
    description.Usage = D3D11_USAGE_STAGING;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;
    Hr(graphics.device->CreateTexture2D(&description, nullptr, &readback), "Create readback texture");
    graphics.context->CopyResource(readback.Get(), frame.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Hr(graphics.context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Map decoded frame");
    const auto* pixels = static_cast<const unsigned char*>(mapped.pData);
    const auto color = [&](UINT x, UINT y) {
        const auto* pixel = pixels + static_cast<size_t>(mapped.RowPitch) * y + 4 * x;
        return (pixel[0] << 16) | (pixel[1] << 8) | pixel[2];
    };
    bool changed = false;
    const auto corner = color(0, 0);
    for (UINT row = 1; row < 8; ++row)
        for (UINT column = 1; column < 8; ++column)
            changed |= color(description.Width * column / 8, description.Height * row / 8) != corner;
    graphics.context->Unmap(readback.Get(), 0);
    Check(changed, "Decoded test frame had no visible pattern");
    readback.Reset();
    frame.Reset();
    output.Reset();
    const auto pausePosition = engine->GetCurrentTime();
    Hr(engine->Pause(), "Pause");
    auto priorPosition = pausePosition;
    auto stableSince = std::chrono::steady_clock::now();
    WaitFor([&] {
        update();
        const auto current = engine->GetCurrentTime();
        const auto now = std::chrono::steady_clock::now();
        if (std::abs(current - priorPosition) > 0.005 || !engine->IsPaused()) stableSince = now;
        priorPosition = current;
        return now - stableSince >= 150ms;
    }, "Playback clock did not stop", 2s);
    Check(std::abs(priorPosition - pausePosition) < 0.30, "Excessive pause settling drift");
    const auto forward = remote ? std::min(12.0, engine->GetDuration() * 0.5) : 3.0;
    Hr(engine->SetCurrentTime(forward), "Seek forward");
    WaitFor([&] { update(); return !engine->IsSeeking() && std::abs(engine->GetCurrentTime() - forward) < 0.15; },
        "Seek did not complete", 12s);
    Hr(engine->SetCurrentTime(0.5), "Seek backward");
    WaitFor([&] { update(); return !engine->IsSeeking() && std::abs(engine->GetCurrentTime() - 0.5) < 0.15; },
        "Rewind did not complete", 12s);
    Hr(engine->Play(), "Resume");
    WaitFor([&] { update(); return engine->GetCurrentTime() >= 0.75; }, "Resume did not progress", 5s);
    if (!audioPath.empty()) {
        ComPtr<IMFMediaEngineEx> extended;
        Hr(engine->QueryInterface(IID_PPV_ARGS(&extended)), "Check split playback rate support");
        std::printf("split: engine advertises half speed=%d\n", extended->IsPlaybackRateSupported(0.5));
    }
    Hr(engine->SetPlaybackRate(0.5), "Set half speed");
    WaitFor([&] { update(); return engine->GetPlaybackRate() == 0.5; }, "Half speed was not accepted", 3s);
    const auto transition = engine->GetCurrentTime();
    WaitFor([&] { update(); return engine->GetCurrentTime() - transition >= 0.25; }, "Half speed did not progress", 4s);
    const auto initial = engine->GetCurrentTime();
    const auto start = std::chrono::steady_clock::now();
    WaitFor([&] { update(); return std::chrono::steady_clock::now() - start >= 1500ms; }, "Half-speed sampling", 3s);
    const auto rate = (engine->GetCurrentTime() - initial) /
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("playback: measured rate %.2f, pause settling drift %.3f s, max video-to-clock skew %.0f ms\n",
        rate, priorPosition - pausePosition, maxFrameSkew * 1000);
    Check(engine->GetPlaybackRate() == 0.5 && rate >= 0.40 && rate <= 0.60, "Playback rate");
    if (remote) {
        meter = ProcessAudioMeter();
        Hr(engine->SetPlaybackRate(1.0), "Restore online playback rate");
        WaitFor([&] { update(); return engine->IsEnded() != FALSE; }, "Online sample did not finish",
            std::chrono::milliseconds(remote->durationMs + 20000));
        Check(!engine->GetMuted() && engine->HasAudio(), "Online audio render configuration");
        std::printf("online: played to end at %.2f seconds, audio active at volume %.2f\n",
            engine->GetCurrentTime(), engine->GetVolume());
        if (meter) std::printf("online: Windows playback session peak %.4f\n", static_cast<double>(audioPeak));
        else std::puts("online: Windows playback session meter unavailable");
        if (maxFrameSkew >= 0.25) std::puts("online: steady timing needs investigation");
        transport->Cancel();
    }
    playback.Close();
    Check(!playback.Engine() && !playback.Texture(), "Playback resources still present");
    std::printf("playback: %ux%u A/V, %u advancing frames, texture pixels, clock, pause, seeks, half speed and close (%s)\n",
        description.Width, description.Height, frames, remote ? "online audio enabled" : "muted");
}


}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wstring_view(argv[1]) == L"--check-release") {
        try {
            const Library library{LoadLibraryExW(std::filesystem::absolute(argv[2]).c_str(), nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)};
            Check(library.value, "Load release DLL");
            CheckAddonDefinition(library.value, false);
            CheckQr();
            std::puts("PASS: native x64 release 2.0.2, Nexus API 6 and update metadata");
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "FAIL: %s\n", error.what());
            return 1;
        }
    }
    const bool interactive = argc >= 3 && std::wstring_view(argv[2]) == L"--interactive";
    const bool interactiveRemote = argc == 3 && std::wstring_view(argv[2]) == L"--interactive-remote";
    const bool checkRemote = argc == 2 && std::wstring_view(argv[1]) == L"--online-check";
    const bool checkNative = argc == 2 && std::wstring_view(argv[1]) == L"--online-bilibili";
    const bool useSystemProxy = argc == 3 && std::wstring_view(argv[2]) == L"--system-proxy";
    const bool probe480 = (argc == 2 || useSystemProxy) && std::wstring_view(argv[1]) == L"--probe-bilibili-480";
    const bool probeDns = (argc == 2 || argc == 3) && std::wstring_view(argv[1]) == L"--probe-bilibili-dns";
    const bool checkLogin = argc == 3 && std::wstring_view(argv[1]) == L"--bilibili-login-check";
    const bool split = argc == 5 && std::wstring_view(argv[1]) == L"--split";
    if (argc < 2 || (argc > 4 && !split) || (argc == 4 && !interactive)) {
        std::fputs("GuideHost.exe <DLL> [--interactive [owned-av-test.mp4] | owned-av-test.mp4]\n"
            "GuideHost.exe --split <owned-video.mp4> <owned-audio.mp4> <duration-ms>\n"
            "GuideHost.exe --online-check | <preview DLL> --interactive-remote (private stdin)\n"
            "GuideHost.exe --probe-bilibili-dns [reference IPv4]\n"
            "GuideHost.exe --online-bilibili | --probe-bilibili-480 [--system-proxy] | --bilibili-login-check <private-qr.pgm>\n", stderr);
        return 2;
    }
    winrt::init_apartment();
    int status = 0;
    try {
        const auto graphics = probeDns ? nullptr : std::make_unique<Graphics>();
        if (probeDns) {
            Check(ProbeBilibiliDns(argc == 3 ? argv[2] : L""), "DNS comparison did not run");
        } else if (probe480) {
            const auto route = useSystemProxy ? atlas_browser::MediaRoute::SystemProxy : atlas_browser::MediaRoute::Direct;
            std::printf("probe: BV12NhC62EVk P1, signed_in=0, route=%s\n", atlas_browser::MediaRouteName(route));
            const auto tracks = CheckPublishedTracks({}, "bilibili-bv12nhc62evk", route);
            Check(tracks.height == 480, "Bilibili did not provide anonymous 480p for this sample");
            CheckPlayback({}, *graphics, {}, 0, &tracks, true, route);
            std::puts("PASS: anonymous 480p opened with audio and advancing video frames");
        } else if (checkNative || checkLogin) {
            CheckQr();
            const auto cookie = checkLogin ? CheckBilibiliLogin(std::filesystem::absolute(argv[2])) : std::wstring{};
            const auto tracks = CheckPublishedTracks(cookie);
            CheckPlayback({}, *graphics, {}, 0, &tracks);
        } else if (checkRemote || interactiveRemote) {
            const auto tracks = ReadRemoteTracks();
            if (checkRemote) CheckPlayback({}, *graphics, {}, 0, &tracks);
            else RunAddon(std::filesystem::absolute(argv[1]).wstring(), *graphics, true, nullptr, &tracks);
        } else if (split) {
            size_t parsed = 0;
            const std::wstring durationText(argv[4]);
            const auto durationMs = std::stoull(durationText, &parsed);
            Check(parsed == durationText.size() && durationMs >= 5000 && durationMs <= 86400000,
                "Expected a duration from 5 seconds to 24 hours in milliseconds");
            CheckPlayback(std::filesystem::absolute(argv[2]).wstring(), *graphics,
                std::filesystem::absolute(argv[3]).wstring(), durationMs * 10000);
        } else {
            if (!interactive) { CheckQr(); CheckCatalog(); }
            RunAddon(std::filesystem::absolute(argv[1]).wstring(), *graphics, interactive, argc == 4 ? argv[3] : nullptr, nullptr);
            if (!interactive && argc == 3) CheckPlayback(std::filesystem::absolute(argv[2]).wstring(), *graphics);
        }
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "FAIL: %s\n", winrt::to_string(error.message()).c_str());
        status = 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        status = 1;
    }
    DrainDiagnostics([](NexusLogLevel, const char* channel, const char* message) { std::printf("[%s] %s\n", channel, message); });
    winrt::uninit_apartment();
    return status;
}
