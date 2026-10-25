#include "BrowserInternal.h"
#include "BrowserPlayback.h"
#include "BrowserMediaTransport.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <vector>
#include <map>
#include <memory>
#include <utility>

namespace atlas_browser
{
using namespace winrt::Windows::Data::Json;
namespace
{
constexpr wchar_t kPlayerOrigin[] = L"https://yaozhu-player.invalid";
constexpr wchar_t kPlayerPage[] = L"https://yaozhu-player.invalid/";
constexpr wchar_t kLoginPage[] = L"https://passport.bilibili.com/login";
constexpr wchar_t kAccountPage[] = L"https://api.bilibili.com/x/web-interface/nav";

struct DeferredMedia
{
    ComPtr<ICoreWebView2WebResourceRequestedEventArgs> args;
    ComPtr<ICoreWebView2Deferral> deferral;
    std::shared_ptr<MediaRead> read;
};

enum class Surface { Guide, Official, Login, Player };
struct PlaybackState
{
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2_2> sourceView2;
    ComPtr<ICoreWebView2Controller> sourceController;
    ComPtr<ICoreWebView2> sourceView;
    std::wstring sourcePending, returnUrl;
    EventRegistrationToken sourceStarting{}, sourceDom{}, sourceMessage{}, sourceWindow{};
    bool sourceCreating = false, playerReady = false, loginResume = false;
    MediaTransport catalogTransport;
    MediaTransport transport;
    std::vector<DeferredMedia> requests;
    std::map<std::wstring, std::wstring> media;
    std::wstring home, guide, watch, pending, payload;
    uint64_t generation = 0, mediaEpoch = 0;
    ULONGLONG deadline = 0;
    Surface surface = Surface::Guide;
    bool stopped = false;
    EventRegistrationToken frame{}, starting{}, completed{}, message{}, resource{}, response{};
    ComPtr<ICoreWebView2Controller> accountController;
    ComPtr<ICoreWebView2> accountView;
    EventRegistrationToken accountStarting{}, accountCompleted{};
    std::wstring nickname;
    uint64_t accountEpoch = 0, accountNavigation = 0;
    ULONGLONG accountNextCheck = 0, accountDeadline = 0;
    bool accountBusy = false;
};
std::shared_ptr<PlaybackState> state;

void PostAccountState(const PlaybackState& session)
{
    if (!g_webView) return;
    JsonObject data;
    data.SetNamedValue(L"loggedIn", JsonValue::CreateBooleanValue(!session.nickname.empty()));
    data.SetNamedValue(L"nickname", JsonValue::CreateStringValue(session.nickname));
    g_webView->PostWebMessageAsJson(data.Stringify().c_str());
}

void FinishAccountCheck(PlaybackState& session, std::optional<std::wstring> nickname)
{
    session.accountBusy = false;
    session.accountDeadline = 0;
    session.accountNextCheck = GetTickCount64() + (session.surface == Surface::Login ? 5000 : 60000);
    const bool returnFromLogin = nickname && !nickname->empty() && session.surface == Surface::Login;
    // A timeout or malformed response cannot prove that the cookie expired.
    if (nickname) session.nickname = std::move(*nickname);
    if (g_accountLabel) SetWindowTextW(g_accountLabel, session.nickname.c_str());
    if (session.playerReady) PostAccountState(session);
    LayoutWindow(g_browserWindow.load());
    if (returnFromLogin)
    {
        if (session.loginResume && !session.watch.empty()) OpenPlaybackLink(session.watch);
        else ReturnToGuide();
    }
}

void NavigateAccountCheck(PlaybackState& session)
{
    if (FAILED(session.accountView->Navigate(kAccountPage))) FinishAccountCheck(session, {});
}

// A hidden first-party navigation shares only the existing WebView2 profile.
// No Cookie export, cross-origin fetch or account response is sent to the guide.
void CheckAccount(const std::shared_ptr<PlaybackState>& session)
{
    session->accountBusy = true;
    session->accountDeadline = GetTickCount64() + 10000;
    const auto epoch = ++session->accountEpoch;
    if (session->accountView) { NavigateAccountCheck(*session); return; }
    std::weak_ptr<PlaybackState> weak = session;
    // Controller creation cannot be cancelled. Reuse the existing shutdown
    // barrier so closing now waits for its callback before unloading the DLL.
    g_initializationComplete.store(false);
    const auto hr = session->environment->CreateCoreWebView2Controller(g_browserWindow.load(),
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [weak, epoch](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                struct InitializationGuard { ~InitializationGuard() { FinishInitialization(); } } guard;
                auto session = weak.lock();
                if (!session || state != session || epoch != session->accountEpoch || g_shutdownRequested.load())
                { if (controller) controller->Close(); return S_OK; }
                if (FAILED(result) || !controller) { FinishAccountCheck(*session, {}); return S_OK; }
                session->accountController = controller;
                controller->put_IsVisible(FALSE);
                RECT bounds{0, 0, 1, 1};
                controller->put_Bounds(bounds);
                auto hr = controller->get_CoreWebView2(&session->accountView);
                if (FAILED(hr)) { FinishAccountCheck(*session, {}); return S_OK; }
                hr = session->accountView->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                    [weak](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                        const auto session = weak.lock();
                        if (!session) { args->put_Cancel(TRUE); return S_OK; }
                        LPWSTR raw = nullptr;
                        args->get_Uri(&raw);
                        const bool expected = raw && std::wstring(raw) == kAccountPage;
                        CoTaskMemFree(raw);
                        if (!expected) args->put_Cancel(TRUE);
                        args->get_NavigationId(&session->accountNavigation);
                        return S_OK;
                    }).Get(), &session->accountStarting);
                if (SUCCEEDED(hr)) hr = session->accountView->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
                    [weak](ICoreWebView2* view, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                        const auto session = weak.lock();
                        if (!session || state != session || !session->accountBusy) return S_OK;
                        UINT64 navigation = 0;
                        args->get_NavigationId(&navigation);
                        if (navigation != session->accountNavigation) return S_OK;
                        BOOL success = FALSE;
                        args->get_IsSuccess(&success);
                        LPWSTR raw = nullptr;
                        view->get_Source(&raw);
                        const bool expected = raw && std::wstring(raw) == kAccountPage;
                        CoTaskMemFree(raw);
                        if (!success || !expected) { FinishAccountCheck(*session, {}); return S_OK; }
                        const auto epoch = session->accountEpoch;
                        const auto hr = view->ExecuteScript(L"document.body.innerText.slice(0,65537)",
                            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                                [weak, epoch](HRESULT result, LPCWSTR json) -> HRESULT {
                                    const auto session = weak.lock();
                                    if (!session || state != session || epoch != session->accountEpoch || !session->accountBusy) return S_OK;
                                    std::optional<std::wstring> name;
                                    if (SUCCEEDED(result) && json)
                                    {
                                        try { name = ParseBilibiliAccount(std::wstring(JsonValue::Parse(json).GetString())); }
                                        catch (...) {}
                                    }
                                    FinishAccountCheck(*session, std::move(name));
                                    return S_OK;
                                }).Get());
                        if (FAILED(hr)) FinishAccountCheck(*session, {});
                        return S_OK;
                    }).Get(), &session->accountCompleted);
                if (FAILED(hr))
                {
                    controller->Close();
                    session->accountView.Reset();
                    session->accountController.Reset();
                    FinishAccountCheck(*session, {});
                }
                else NavigateAccountCheck(*session);
                return S_OK;
            }).Get());
    if (FAILED(hr))
    {
        FinishAccountCheck(*session, {});
        FinishInitialization();
    }
}

std::wstring SourceOf(ICoreWebView2* view)
{
    LPWSTR value = nullptr;
    if (!view || FAILED(view->get_Source(&value))) return {};
    std::wstring result = value ? value : L"";
    CoTaskMemFree(value);
    if (result.starts_with(kPlayerPage) && result.find(L'#') != std::wstring::npos) result.resize(result.find(L'#'));
    return result;
}

std::wstring CurrentSource() { return SourceOf(g_webView.Get()); }

void PostWindowState()
{
    if (!g_webView) return;
    JsonObject data;
    data.SetNamedValue(L"windowOpacity", JsonValue::CreateNumberValue(g_opacityPercent.load()));
    data.SetNamedValue(L"windowMaximized", JsonValue::CreateBooleanValue(IsZoomed(g_browserWindow.load()) != FALSE));
    g_webView->PostWebMessageAsJson(data.Stringify().c_str());
}

void HandleWindowMessage(const std::wstring& message)
{
    const HWND window = g_browserWindow.load();
    if (!window || !IsWindow(window)) return;
    if (message == L"window:close") { PostMessageW(window, WM_CLOSE, 0, 0); return; }
    if (message == L"window:minimize") { ShowWindow(window, SW_MINIMIZE); return; }
    if (message == L"window:maximize") ShowWindow(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
    else if (message == L"window:drag")
    {
        ReleaseCapture();
        PostMessageW(window, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
        return;
    }
    else if (message.starts_with(L"window:opacity:"))
    {
        const auto value = message.substr(15);
        if (value.empty() || value.size() > 3) return;
        int opacity = 0;
        for (const auto digit : value) { if (digit < L'0' || digit > L'9') return; opacity = opacity * 10 + digit - L'0'; }
        if (opacity < 30 || opacity > 100) return;
        ApplyWindowOpacity(window, opacity);
    }
    else if (message == L"window:save-opacity") PersistConfiguredOpacity();
    else if (message != L"window:ready") return;
    PostWindowState();
}


std::string ResourceBytes(unsigned id)
{
    const auto resource = FindResourceW(g_module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) return {};
    const auto size = SizeofResource(g_module, resource);
    const auto data = LockResource(LoadResource(g_module, resource));
    return data ? std::string(static_cast<const char*>(data), size) : std::string{};
}

void Respond(PlaybackState& session, ICoreWebView2WebResourceRequestedEventArgs* args,
    unsigned status, const void* data, unsigned size, const std::wstring& headers)
{
    ComPtr<IStream> stream;
    if (size) stream.Attach(SHCreateMemStream(static_cast<const BYTE*>(data), size));
    ComPtr<ICoreWebView2WebResourceResponse> response;
    if (SUCCEEDED(session.environment->CreateWebResourceResponse(stream.Get(), static_cast<int>(status),
            status == 206 ? L"Partial Content" : status == 200 ? L"OK" : L"Unavailable", headers.c_str(), &response)))
        args->put_Response(response.Get());
}

void Invalidate(PlaybackState& session)
{
    ++session.generation;
    session.sourcePending.clear();
    if (session.sourceView) session.sourceView->Stop();
    session.transport.Cancel();
    session.media.clear();
    session.mediaEpoch = 0;
    session.payload.clear();
    session.deadline = 0;
    session.stopped = false;
}

void PlaybackError(PlaybackState& session, const wchar_t* message)
{
    session.sourcePending.clear();
    if (session.sourceView) session.sourceView->Stop();
    session.stopped = true;
    session.deadline = 0;
    SetBrowserStatus(g_browserWindow.load(), message);
    JsonObject error;
    error.SetNamedValue(L"error", JsonValue::CreateStringValue(message));
    session.payload = error.Stringify();
    if (CurrentSource() == kPlayerPage && session.playerReady)
    {
        g_webView->PostWebMessageAsJson(error.Stringify().c_str());
    }
    else if (session.surface == Surface::Official || session.surface == Surface::Player)
    {
        session.surface = Surface::Player;
        session.pending = session.returnUrl.empty() ? kPlayerPage : session.returnUrl;
    }
}

std::wstring WatchUrl(const PlaybackLink& link)
{
    return L"https://www.bilibili.com/video/" + link.bvid + L"/?p=" + std::to_wstring(link.part);
}

// Capture the specific author/video identity alongside the projected tracks.
// This owned script runs only in the expected top-level official video page.
const wchar_t* kCollectSource = LR"JS(
(() => {
  if (window.__yaozhuCollecting) return;
  window.__yaozhuCollecting = true;
  let attempts = 0;
  const collect = () => {
    if (++attempts > 60) { clearInterval(timer); return; }
    const info = window.__INITIAL_STATE__?.videoData;
    const response = window.__yaozhuPlaybackResponse ?? window.__playinfo__;
    if (!info || !response) return;
    if (String(info.owner?.mid) !== '1846648930' || response.code !== 0) {
      clearInterval(timer);
      window.chrome.webview.postMessage(JSON.stringify({ generation: window.__yaozhuGeneration, error: 'source-error' }));
      return;
    }
    const dash = response.data?.dash;
    if (!dash) return;
    const qualityIds = [80, 64, 32, 16];
    const video = qualityIds.map(quality => {
      const track = dash.video?.find(track => track.id === quality && /^avc1\./.test(track.codecs));
      return track ? { quality, width: track.width, height: track.height, url: track.baseUrl ?? track.base_url } : null;
    }).filter(Boolean);
    const audio = dash.audio?.filter(track => /^mp4a\./.test(track.codecs)).sort((a, b) => b.bandwidth - a.bandwidth)[0];
    if (!video.length || !audio) return;
    clearInterval(timer);
    document.querySelectorAll('video,audio').forEach(element => element.pause());
    window.chrome.webview.postMessage(JSON.stringify({
      generation: window.__yaozhuGeneration, bvid: info.bvid, creator: String(info.owner.mid), part: Number(new URL(location.href).searchParams.get('p') ?? 1),
      title: String(info.title).slice(0, 300), video, audio: { url: audio.baseUrl ?? audio.base_url }
    }));
  };
  const timer = setInterval(collect, 200);
  collect();
})();
)JS";

bool ApplySource(PlaybackState& session, const std::wstring& text)
{
    if (session.surface != Surface::Official || session.stopped || text.size() > 65536 || SourceOf(session.sourceView.Get()) != session.watch) return false;
    try
    {
        const auto input = JsonObject::Parse(text);
        if (input.GetNamedNumber(L"generation") != session.generation) return false;
        PlaybackLink link;
        if (!ParsePlaybackLink(session.watch, link) || input.GetNamedString(L"bvid") != link.bvid
            || input.GetNamedString(L"creator") != L"1846648930" || input.GetNamedNumber(L"part") != 1) return false;
        JsonObject output;
        const auto title = input.GetNamedString(L"title");
        if (title.empty() || title.size() > 300) return false;
        output.SetNamedValue(L"title", JsonValue::CreateStringValue(title));
        JsonArray tracks;
        std::map<std::wstring, std::wstring> urls;
        const auto videos = input.GetNamedArray(L"video");
        if (videos.Size() > 4) return false;
        for (const auto& entry : videos)
        {
            const auto track = entry.GetObject();
            const auto number = track.GetNamedNumber(L"quality");
            if (number != 80 && number != 64 && number != 32 && number != 16) return false;
            const int id = static_cast<int>(number);
            if (id != 80 && id != 64 && id != 32 && id != 16) return false;
            const std::wstring url(track.GetNamedString(L"url"));
            if (!IsPlaybackMediaUrl(url)) return false;
            const double width = track.GetNamedNumber(L"width"), height = track.GetNamedNumber(L"height");
            if (width < 1 || width > 4096 || height < 1 || height > 2160) return false;
            const auto local = std::wstring(kPlayerOrigin) + L"/media/" + std::to_wstring(session.generation) + L"/" + std::to_wstring(id);
            if (!urls.emplace(local, url).second) return false;
            JsonObject clean;
            clean.SetNamedValue(L"quality", JsonValue::CreateNumberValue(id));
            clean.SetNamedValue(L"width", JsonValue::CreateNumberValue(width));
            clean.SetNamedValue(L"height", JsonValue::CreateNumberValue(height));
            clean.SetNamedValue(L"url", JsonValue::CreateStringValue(local));
            tracks.Append(clean);
        }
        if (!tracks.Size()) return false;
        const std::wstring audioUrl(input.GetNamedObject(L"audio").GetNamedString(L"url"));
        if (!IsPlaybackMediaUrl(audioUrl)) return false;
        const auto localAudio = std::wstring(kPlayerOrigin) + L"/media/" + std::to_wstring(session.generation) + L"/audio";
        urls.emplace(localAudio, audioUrl);
        JsonObject audio;
        audio.SetNamedValue(L"url", JsonValue::CreateStringValue(localAudio));
        output.SetNamedValue(L"video", tracks);
        output.SetNamedValue(L"audio", audio);
        output.SetNamedValue(L"autoplay", JsonValue::CreateBooleanValue(true));
        session.media = std::move(urls);
        session.payload = output.Stringify();
        session.deadline = 0;
        session.surface = Surface::Player;
        if (CurrentSource() == kPlayerPage && session.playerReady)
            g_webView->PostWebMessageAsJson(session.payload.c_str());
        else session.pending = session.returnUrl.empty() ? kPlayerPage : session.returnUrl;
        if (session.sourceView) session.sourceView->Stop();
        return true;
    }
    catch (...) { return false; }
}

std::string ProjectCatalog(const std::vector<unsigned char>& bytes)
{
    const auto input = JsonObject::Parse(winrt::to_hstring(std::string(bytes.begin(), bytes.end())));
    const auto text = [](JsonObject from, JsonObject to, const wchar_t* key, size_t limit = 2000) {
        const std::wstring value(from.GetNamedString(key, L""));
        to.SetNamedValue(key, JsonValue::CreateStringValue(value.substr(0, limit)));
    };
    JsonObject output;
    if (input.HasKey(L"categories"))
    {
        JsonArray categories, entries;
        const auto rows = input.GetNamedArray(L"categories");
        if (rows.Size() > 500) throw winrt::hresult_invalid_argument();
        for (const auto& row : rows)
        {
            const auto source = row.GetObject();
            if (CatalogApiUrl(L"/catalog/" + std::wstring(source.GetNamedString(L"category", L""))).empty()) continue;
            JsonObject item;
            for (const auto key : {L"category", L"title", L"description"}) text(source, item, key);
            item.SetNamedValue(L"count", JsonValue::CreateNumberValue(std::clamp(source.GetNamedNumber(L"count", 0), 0.0, 100000.0)));
            categories.Append(item);
        }
        const auto list = input.GetNamedArray(L"entries");
        if (list.Size() > 5000) throw winrt::hresult_invalid_argument();
        for (const auto& row : list)
        {
            const auto source = row.GetObject();
            const auto path = L"/catalog/" + std::wstring(source.GetNamedString(L"category", L"")) + L"/" + std::wstring(source.GetNamedString(L"slug", L""));
            if (CatalogApiUrl(path).empty()) continue;
            JsonObject item;
            for (const auto key : {L"category", L"slug", L"title", L"description", L"publishedAt"}) text(source, item, key);
            entries.Append(item);
        }
        output.SetNamedValue(L"categories", categories);
        output.SetNamedValue(L"entries", entries);
    }
    else
    {
        for (const auto key : {L"category", L"slug", L"title", L"description"}) text(input, output, key);
        const auto info = input.GetNamedObject(L"bilibili");
        JsonObject video;
        for (const auto key : {L"bvid", L"creatorName", L"publicationTime"}) text(info, video, key, 300);
        JsonArray parts;
        const auto rows = info.GetNamedArray(L"parts");
        if (rows.Size() > 1000) throw winrt::hresult_invalid_argument();
        for (const auto& row : rows)
        {
            const auto source = row.GetObject();
            JsonObject part;
            part.SetNamedValue(L"partNo", JsonValue::CreateNumberValue(source.GetNamedNumber(L"partNo")));
            text(source, part, L"partTitle", 300);
            parts.Append(part);
        }
        video.SetNamedValue(L"parts", parts);
        output.SetNamedValue(L"bilibili", video);
    }
    return winrt::to_string(output.Stringify());
}

HRESULT HandleResource(PlaybackState& session, ICoreWebView2WebResourceRequestedEventArgs* args)
{
    ComPtr<ICoreWebView2WebResourceRequest> request;
    if (FAILED(args->get_Request(&request))) return S_OK;
    LPWSTR raw = nullptr;
    request->get_Uri(&raw);
    const std::wstring uri = raw ? raw : L"";
    CoTaskMemFree(raw);
    const auto unavailable = [&](unsigned code) { Respond(session, args, code, nullptr, 0, L"Cache-Control: no-store\r\n"); };
    LPWSTR method = nullptr;
    request->get_Method(&method);
    const bool get = method && std::wstring(method) == L"GET";
    CoTaskMemFree(method);
    if (!get) { unavailable(405); return S_OK; }
    if (uri == kPlayerPage || uri == std::wstring(kPlayerOrigin) + L"/player.js" || uri == std::wstring(kPlayerOrigin) + L"/library.js")
    {
        const bool script = uri.ends_with(L".js");
        const auto bytes = ResourceBytes(!script ? IDR_YAOZHU_PLAYER_HTML : uri.ends_with(L"/library.js") ? IDR_YAOZHU_LIBRARY_JS : IDR_YAOZHU_PLAYER_JS);
        const auto headers = std::wstring(L"Cache-Control: no-store\r\nContent-Type: ")
            + (script ? L"text/javascript; charset=utf-8" : L"text/html; charset=utf-8")
            + L"\r\nContent-Security-Policy: default-src 'none'; script-src 'self'; style-src 'unsafe-inline'; media-src 'self'; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n";
        Respond(session, args, bytes.empty() ? 500 : 200, bytes.data(), static_cast<unsigned>(bytes.size()), headers);
        return S_OK;
    }
    if (uri.starts_with(std::wstring(kPlayerOrigin) + L"/catalog") && CurrentSource() == kPlayerPage)
    {
        const auto url = CatalogApiUrl(uri.substr(std::size(kPlayerOrigin) - 1));
        if (url.empty()) { unavailable(404); return S_OK; }
        if (session.requests.size() >= 8) { unavailable(429); return S_OK; }
        auto read = std::make_shared<MediaRead>();
        read->url = url;
        read->catalog = true;
        read->generation = session.catalogTransport.Generation();
        DeferredMedia job;
        job.args = args;
        job.read = read;
        if (FAILED(args->GetDeferral(&job.deferral))) { unavailable(500); return S_OK; }
        session.requests.push_back(std::move(job));
        if (!session.catalogTransport.Submit(read)) { read->result.status = 429; read->complete = true; }
        return S_OK;
    }
    std::wstring mediaUri = uri;
    uint64_t epoch = 0;
    const auto query = uri.find(L"?epoch=");
    if (query != std::wstring::npos)
    {
        const auto value = uri.substr(query + 7);
        if (value.empty() || value.size() > 10) { unavailable(404); return S_OK; }
        for (const auto digit : value)
        {
            if (digit < L'0' || digit > L'9') { unavailable(404); return S_OK; }
            epoch = epoch * 10 + digit - L'0';
        }
        if (!epoch || epoch > 1000000000) { unavailable(404); return S_OK; }
        mediaUri.resize(query);
    }
    if (session.surface != Surface::Player || CurrentSource() != kPlayerPage || session.stopped || !session.media.contains(mediaUri))
    { unavailable(404); return S_OK; }
    if (epoch < session.mediaEpoch) { unavailable(410); return S_OK; }
    if (epoch > session.mediaEpoch)
    {
        // Both tracks share a reload epoch. Retire obsolete ranges before the
        // new media load competes for the bounded queue; catalog reads survive.
        session.transport.Cancel();
        session.mediaEpoch = epoch;
        for (auto it = session.requests.begin(); it != session.requests.end(); )
        {
            if (it->read->catalog) { ++it; continue; }
            Respond(session, it->args.Get(), 410, nullptr, 0, L"Cache-Control: no-store\r\n");
            it->deferral->Complete();
            it = session.requests.erase(it);
        }
    }
    if (session.requests.size() >= 8) { unavailable(429); return S_OK; }
    ComPtr<ICoreWebView2HttpRequestHeaders> headers;
    request->get_Headers(&headers);
    LPWSTR range = nullptr;
    if (headers) headers->GetHeader(L"Range", &range);
    auto read = std::make_shared<MediaRead>();
    const bool valid = ParseMediaRange(range ? range : L"bytes=0-", read->start, read->end);
    CoTaskMemFree(range);
    if (!valid) { unavailable(416); return S_OK; }
    read->url = session.media.at(mediaUri);
    read->referer = session.watch;
    read->generation = session.transport.Generation();
    DeferredMedia job;
    job.args = args;
    job.read = read;
    if (FAILED(args->GetDeferral(&job.deferral))) { unavailable(500); return S_OK; }
    session.requests.push_back(std::move(job));
    if (!session.transport.Submit(read)) { read->result.status = 429; read->complete = true; }
    return S_OK;
}

HRESULT BindSource(const std::shared_ptr<PlaybackState>& session)
{
    std::weak_ptr<PlaybackState> weak = session;
    auto hr = session->sourceView.As(&session->sourceView2);
    if (FAILED(hr)) return hr;
    ComPtr<ICoreWebView2_8> audio;
    if (SUCCEEDED(session->sourceView.As(&audio))) audio->put_IsMuted(TRUE);
    hr = session->sourceView->AddScriptToExecuteOnDocumentCreated(
        LR"JS(new MutationObserver(() => document.querySelectorAll('video,audio').forEach(m => { m.autoplay=false; m.pause(); })).observe(document,{childList:true,subtree:true});)JS", nullptr);
    if (FAILED(hr)) return hr;
    hr = session->sourceView->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            const auto session = weak.lock();
            LPWSTR raw = nullptr;
            args->get_Uri(&raw);
            const bool allowed = session && raw && session->surface == Surface::Official && !session->stopped && std::wstring(raw) == session->watch;
            CoTaskMemFree(raw);
            if (!allowed) args->put_Cancel(TRUE);
            return S_OK;
        }).Get(), &session->sourceStarting);
    if (FAILED(hr)) return hr;
    hr = session->sourceView->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT { args->put_Handled(TRUE); return S_OK; }
        ).Get(), &session->sourceWindow);
    if (FAILED(hr)) return hr;
    hr = session->sourceView2->add_DOMContentLoaded(Callback<ICoreWebView2DOMContentLoadedEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2DOMContentLoadedEventArgs*) -> HRESULT {
            const auto session = weak.lock();
            if (!session || session->surface != Surface::Official || session->stopped || SourceOf(session->sourceView.Get()) != session->watch) return S_OK;
            const auto script = L"window.__yaozhuGeneration=" + std::to_wstring(session->generation) + L";" + kCollectSource;
            session->sourceView->ExecuteScript(script.c_str(), nullptr);
            return S_OK;
        }).Get(), &session->sourceDom);
    if (FAILED(hr)) return hr;
    hr = session->sourceView->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            const auto session = weak.lock();
            if (!session || state != session || session->surface != Surface::Official || session->stopped) return S_OK;
            LPWSTR rawSource = nullptr, rawMessage = nullptr;
            args->get_Source(&rawSource);
            args->TryGetWebMessageAsString(&rawMessage);
            const std::wstring source = rawSource ? rawSource : L"", message = rawMessage ? rawMessage : L"";
            CoTaskMemFree(rawSource); CoTaskMemFree(rawMessage);
            if (source != session->watch || SourceOf(session->sourceView.Get()) != session->watch || message.size() > 65536) return S_OK;
            try
            {
                const auto json = JsonObject::Parse(message);
                if (json.GetNamedNumber(L"generation") != session->generation) return S_OK;
                if (json.HasKey(L"error")) PlaybackError(*session, L"此视频不在小夭竺范围内，或当前账号没有播放权限。");
                else if (!ApplySource(*session, message)) PlaybackError(*session, L"视频信息无效，请登录后重试。");
            }
            catch (...) { PlaybackError(*session, L"视频信息无效，请登录后重试。"); }
            return S_OK;
        }).Get(), &session->sourceMessage);
    if (FAILED(hr)) return hr;
    hr = session->sourceView2->add_WebResourceResponseReceived(Callback<ICoreWebView2WebResourceResponseReceivedEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2WebResourceResponseReceivedEventArgs* args) -> HRESULT {
            auto session = weak.lock();
            if (!session || session->surface != Surface::Official || session->stopped) return S_OK;
            ComPtr<ICoreWebView2WebResourceRequest> request;
            args->get_Request(&request);
            LPWSTR raw = nullptr;
            if (request) request->get_Uri(&raw);
            const std::wstring uri = raw ? raw : L"";
            CoTaskMemFree(raw);
            if (!uri.starts_with(L"https://api.bilibili.com/x/player/wbi/playurl?")) return S_OK;
            ComPtr<ICoreWebView2WebResourceResponseView> response;
            args->get_Response(&response);
            int status = 0;
            if (!response || FAILED(response->get_StatusCode(&status)) || status != 200)
            { PlaybackError(*session, L"官方播放请求失败，请登录后重试。"); return S_OK; }
            const auto generation = session->generation;
            response->GetContent(Callback<ICoreWebView2WebResourceResponseViewGetContentCompletedHandler>(
                [weak, generation](HRESULT result, IStream* stream) -> HRESULT {
                    auto session = weak.lock();
                    if (!session || session->generation != generation || session->surface != Surface::Official || session->stopped
                        || SourceOf(session->sourceView.Get()) != session->watch || FAILED(result) || !stream) return S_OK;
                    std::string bytes;
                    char buffer[8192];
                    ULONG count = 0;
                    while (SUCCEEDED(stream->Read(buffer, sizeof(buffer), &count)) && count)
                    {
                        if (bytes.size() + count > 2 * 1024 * 1024) return S_OK;
                        bytes.append(buffer, count);
                    }
                    try
                    {
                        const auto json = JsonObject::Parse(winrt::to_hstring(bytes));
                        if (json.GetNamedNumber(L"code") != 0) { PlaybackError(*session, L"当前账号没有可用播放轨道。"); return S_OK; }
                        const auto script = std::wstring(L"window.__yaozhuPlaybackResponse=") + json.Stringify().c_str() + L";";
                        session->sourceView->ExecuteScript(script.c_str(), nullptr);
                    }
                    catch (...) { PlaybackError(*session, L"官方播放数据格式无效。"); }
                    return S_OK;
                }).Get());
            return S_OK;
        }).Get(), &session->response);
    if (FAILED(hr)) return hr;
    return S_OK;
}

void PrepareSource(const std::shared_ptr<PlaybackState>& session)
{
    if (session->sourceView)
    {
        const auto uri = std::exchange(session->sourcePending, {});
        if (FAILED(session->sourceView->Navigate(uri.c_str()))) PlaybackError(*session, L"视频准备失败，请重试。");
        return;
    }
    if (session->sourceCreating) return;
    session->sourceCreating = true;
    g_initializationComplete.store(false);
    std::weak_ptr<PlaybackState> weak = session;
    const auto hr = session->environment->CreateCoreWebView2Controller(g_browserWindow.load(),
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [weak](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                struct Guard { ~Guard() { FinishInitialization(); } } guard;
                const auto session = weak.lock();
                if (!session || state != session || g_shutdownRequested.load())
                { if (controller) controller->Close(); return S_OK; }
                session->sourceCreating = false;
                if (FAILED(result) || !controller) { PlaybackError(*session, L"无法准备视频，请重试。"); return S_OK; }
                session->sourceController = controller;
                controller->put_IsVisible(FALSE);
                RECT bounds{0, 0, 1000, 600};
                controller->put_Bounds(bounds);
                auto hr = controller->get_CoreWebView2(&session->sourceView);
                if (SUCCEEDED(hr)) hr = BindSource(session);
                if (FAILED(hr))
                {
                    controller->Close();
                    session->sourceView.Reset(); session->sourceView2.Reset(); session->sourceController.Reset();
                    PlaybackError(*session, L"视频准备初始化失败，请重试。");
                }
                return S_OK;
            }).Get());
    if (FAILED(hr))
    {
        session->sourceCreating = false;
        PlaybackError(*session, L"无法准备视频，请重试。");
        FinishInitialization();
    }
}

}

std::optional<std::wstring> ParseBilibiliAccount(const std::wstring& response)
{
    if (response.size() > 65536) return std::nullopt;
    try
    {
        const auto json = JsonObject::Parse(response);
        const auto code = json.GetNamedNumber(L"code");
        if (code == -101) return std::wstring{}; // Official confirmed signed-out status.
        if (code != 0) return std::nullopt;
        const auto data = json.GetNamedObject(L"data");
        if (!data.GetNamedBoolean(L"isLogin")) return std::wstring{};
        const std::wstring name(data.GetNamedString(L"uname"));
        if (name.empty() || name.size() > 64) return std::nullopt;
        for (const auto ch : name) if (ch < 0x20 || ch == 0x7f) return std::nullopt;
        return name;
    }
    catch (...) { return std::nullopt; }
}

std::wstring ParseBilibiliNickname(const std::wstring& response)
{
    return ParseBilibiliAccount(response).value_or(std::wstring{});
}

const std::wstring& BilibiliNickname()
{
    static const std::wstring empty;
    return state ? state->nickname : empty;
}

bool ParsePlaybackLink(const std::wstring& uri, PlaybackLink& link)
{
    // Strict authority and identifiers; never treat a suffix/lookalike domain,
    // credential-bearing URL or non-HTTPS scheme as an internal playback link.
    if (uri.size() > 4096 || uri.find_first_of(L"\r\n\\") != std::wstring::npos) return false;
    std::wstring value;
    constexpr wchar_t player[] = L"https://player.bilibili.com/player.html?";
    constexpr wchar_t watch[] = L"https://www.bilibili.com/video/";
    std::map<std::wstring, std::wstring> query;
    const auto question = uri.find(L'?');
    if (question != std::wstring::npos)
    {
        auto cursor = question + 1;
        const auto fragment = uri.find(L'#', cursor);
        const auto limit = fragment == std::wstring::npos ? uri.size() : fragment;
        while (cursor < limit)
        {
            const auto next = std::min(uri.find(L'&', cursor), limit);
            const auto equals = uri.find(L'=', cursor);
            if (equals == std::wstring::npos || equals >= next) return false;
            if (!query.emplace(uri.substr(cursor, equals - cursor), uri.substr(equals + 1, next - equals - 1)).second) return false;
            cursor = next + 1;
        }
    }
    if (uri.starts_with(player))
    {
        if (!query.contains(L"bvid") || query.contains(L"cid")) return false;
        value = query.at(L"bvid");
    }
    else if (uri.starts_with(watch))
    {
        value = uri.substr(std::size(watch) - 1, 12);
        const auto end = std::size(watch) - 1 + 12;
        if (end < uri.size() && uri[end] != L'/' && uri[end] != L'?' && uri[end] != L'#') return false;
        if (end < uri.size() && uri[end] == L'/' && end + 1 < uri.size() && uri[end + 1] != L'?' && uri[end + 1] != L'#') return false;
    }
    else return false;
    if (value.size() != 12 || !value.starts_with(L"BV")) return false;
    for (const auto ch : value) if (!((ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z'))) return false;
    if (query.contains(L"p") && query.at(L"p") != L"1") return false;
    if (query.contains(L"page") && query.at(L"page") != L"1") return false;
    link = {value, 1};
    return true;
}

bool IsBilibiliLoginUrl(const std::wstring& uri)
{
    for (const auto* page : {L"https://passport.bilibili.com/login", L"https://passport.bilibili.com/login/",
        L"https://passport.bilibili.com/pc/passport/login", L"https://passport.bilibili.com/pc/passport/login/"})
    {
        if (uri == page || uri.starts_with(std::wstring(page) + L"?") || uri.starts_with(std::wstring(page) + L"#")) return true;
    }
    return false;
}

namespace
{
void OpenLoginAgreement(const std::wstring& uri)
{
    for (const auto* page : {L"https://www.bilibili.com/protocal/licence.html", L"https://www.bilibili.com/blackboard/privacy-pc.html"})
        if (uri == page || uri.starts_with(std::wstring(page) + L"#"))
        { ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
}
}

bool HandleBilibiliLoginPopup(const std::wstring& uri)
{
    if (!state || state->surface != Surface::Login) return false;
    OpenLoginAgreement(uri);
    return true;
}

bool OpenPlaybackLink(const std::wstring& uri)
{
    if (!state || g_shutdownRequested.load()) return false;
    if (IsBilibiliLoginUrl(uri))
    {
        LoginToBilibili();
        return true;
    }
    PlaybackLink link;
    if (!ParsePlaybackLink(uri, link)) return false;
    const auto current = CurrentSource();
    if (state->surface == Surface::Guide) state->guide = current;
    Invalidate(*state);
    state->watch = WatchUrl(link);
    state->surface = Surface::Official;
    state->sourcePending = state->watch;
    if (CurrentSource() == kPlayerPage && state->playerReady)
        g_webView->PostWebMessageAsJson(LR"({"loading":true})");
    else { state->playerReady = false; state->pending = state->returnUrl.empty() ? kPlayerPage : state->returnUrl; }
    state->deadline = GetTickCount64() + 20000;
    SetBrowserStatus(g_browserWindow.load(), L"小夭竺宝典 - 正在准备视频");
    return true;
}

void ReturnToGuide()
{
    if (!state) return;
    Invalidate(*state);
    state->surface = Surface::Guide;
    if (CurrentSource() == kPlayerPage && state->playerReady)
        g_webView->PostWebMessageAsJson(LR"({"view":"guide"})");
    else { state->playerReady = false; state->pending = state->returnUrl.empty() ? kPlayerPage : state->returnUrl; }
    state->accountNextCheck = 0;
    SetBrowserStatus(g_browserWindow.load(), kAddonDisplayName);
}

void LoginToBilibili()
{
    if (!state) return;
    if (!state->nickname.empty()) return;
    state->loginResume = state->surface == Surface::Official || state->surface == Surface::Player;
    LPWSTR raw = nullptr;
    if (g_webView && SUCCEEDED(g_webView->get_Source(&raw)) && raw && std::wstring(raw).starts_with(kPlayerPage)) state->returnUrl = raw;
    CoTaskMemFree(raw);
    Invalidate(*state);
    state->playerReady = false;
    state->accountNextCheck = 0;
    state->surface = Surface::Login;
    state->pending = kLoginPage;
    SetBrowserStatus(g_browserWindow.load(), L"小夭竺宝典 - 登录成功后自动返回");
}

void RetryPlayback()
{
    if (state) state->accountNextCheck = 0;
    if (state && !state->watch.empty()) OpenPlaybackLink(state->watch);
}

void TickPlayback()
{
    if (!state || g_shutdownRequested.load()) return;
    auto session = state;
    const auto now = GetTickCount64();
    if (!session->sourcePending.empty() && !session->stopped && g_initializationComplete.load()) PrepareSource(session);
    if (session->accountBusy && now > session->accountDeadline)
    {
        ++session->accountEpoch;
        FinishAccountCheck(*session, {});
        if (session->accountView) session->accountView->Stop();
    }
    if (!session->accountBusy && now >= session->accountNextCheck && g_initializationComplete.load()) CheckAccount(session);
    for (auto it = session->requests.begin(); it != session->requests.end(); )
    {
        if (!it->read->complete) { ++it; continue; }
        const auto& read = *it->read;
        if (read.catalog)
        {
            std::string json;
            auto code = read.result.status;
            if (code == 200)
            {
                try { json = ProjectCatalog(read.result.bytes); }
                catch (...) { code = 502; }
            }
            Respond(*session, it->args.Get(), code, json.data(), static_cast<unsigned>(json.size()), L"Content-Type: application/json; charset=utf-8\r\nCache-Control: no-store\r\n");
            it->deferral->Complete();
            it = session->requests.erase(it);
            continue;
        }
        const bool stale = read.generation != session->transport.Generation();
        const auto code = stale ? 410 : read.result.status;
        auto headers = code == 206 ? L"Content-Type: video/mp4\r\nAccept-Ranges: bytes\r\nCache-Control: no-store\r\nContent-Range: " + read.result.contentRange + L"\r\n" : L"Cache-Control: no-store\r\n";
        if (!stale && code != 206)
        {
            const auto diagnostic = std::wstring(L"media-read failure=") + winrt::to_hstring(std::string_view(read.result.failure)).c_str()
                + L" mapped=" + std::to_wstring(code) + L" upstream=" + std::to_wstring(read.result.upstreamStatus)
                + L" win32=" + std::to_wstring(read.result.nativeError) + L" elapsedMs=" + std::to_wstring(read.result.elapsedMs)
                + L" transferred=" + std::to_wstring(read.result.transferred);
            LogPlaybackDiagnostic(diagnostic.c_str());
            headers += std::wstring(L"X-YaoZhu-Failure: ") + winrt::to_hstring(std::string_view(read.result.failure)).c_str() + std::wstring(L"\r\n")
                + L"X-YaoZhu-Win32: " + std::to_wstring(read.result.nativeError) + L"\r\n"
                + L"X-YaoZhu-Upstream: " + std::to_wstring(read.result.upstreamStatus) + L"\r\n"
                + L"X-YaoZhu-Elapsed-Ms: " + std::to_wstring(read.result.elapsedMs) + L"\r\n"
                + L"X-YaoZhu-Transferred: " + std::to_wstring(read.result.transferred) + L"\r\n";
        }
        Respond(*session, it->args.Get(), code, code == 206 ? read.result.bytes.data() : nullptr,
            code == 206 ? static_cast<unsigned>(read.result.bytes.size()) : 0, headers);
        it->deferral->Complete();
        it = session->requests.erase(it);
        // Temporary range failures are surfaced to the media element so a
        // recent seek can recover once. Permission failures still stop here.
        if (!stale && code == 403)
        {
            session->transport.Cancel();
            PlaybackError(*session, L"视频权限已失效，请重新登录后加载视频。");
        }
    }
    if (!session->pending.empty())
    {
        const auto url = std::exchange(session->pending, {});
        g_webView->Navigate(url.c_str());
    }
    if (session->deadline && GetTickCount64() > session->deadline)
        PlaybackError(*session, L"视频准备超时，请点击“播放”重试；账号未登录时请先登录。");
}

HRESULT InitializePlayback(ICoreWebView2Environment* environment, const std::wstring& home)
{
    try { state = std::make_shared<PlaybackState>(); }
    catch (...) { return E_OUTOFMEMORY; }
    auto session = state;
    session->environment = environment;
    session->home = session->guide = kPlayerPage;
    (void)home;
    std::weak_ptr<PlaybackState> weak = session;
    const auto windowScript = ResourceBytes(IDR_YAOZHU_WINDOW_JS);
    const auto loginScript = windowScript + "\n" + ResourceBytes(IDR_YAOZHU_LOGIN_JS);
    if (windowScript.empty() || loginScript.size() <= windowScript.size() + 1) return E_FAIL;
    HRESULT hr = g_webView->AddScriptToExecuteOnDocumentCreated(winrt::to_hstring(loginScript).c_str(), nullptr);
    if (FAILED(hr)) return hr;
    hr = g_webView->AddWebResourceRequestedFilter(L"https://yaozhu-player.invalid/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    if (FAILED(hr)) return hr;
    hr = g_webView->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            auto session = weak.lock();
            if (!session) return S_OK;
            try { return HandleResource(*session, args); }
            catch (...) { Respond(*session, args, 500, nullptr, 0, L"Cache-Control: no-store\r\n"); return S_OK; }
        }).Get(), &session->resource);
    if (FAILED(hr)) return hr;
    hr = g_webView->add_FrameNavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            const auto session = weak.lock();
            if (!session || session->surface != Surface::Guide) return S_OK;
            LPWSTR uri = nullptr;
            args->get_Uri(&uri);
            if (uri && OpenPlaybackLink(uri)) args->put_Cancel(TRUE);
            CoTaskMemFree(uri);
            return S_OK;
        }).Get(), &session->frame);
    if (FAILED(hr)) return hr;
    hr = g_webView->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            auto session = weak.lock();
            if (!session) return S_OK;
            LPWSTR raw = nullptr;
            args->get_Uri(&raw);
            const std::wstring uri = raw ? raw : L"";
            CoTaskMemFree(raw);
            if (session->surface == Surface::Login && !IsBilibiliLoginUrl(uri))
            {
                args->put_Cancel(TRUE);
                session->accountNextCheck = 0;
                OpenLoginAgreement(uri);
                return S_OK;
            }
            if (uri == kPlayerPage || uri.starts_with(std::wstring(kPlayerPage) + L"#")) return S_OK;
            PlaybackLink link;
            if (ParsePlaybackLink(uri, link)) { args->put_Cancel(TRUE); OpenPlaybackLink(uri); return S_OK; }
            if (session->surface != Surface::Login)
            {
                Invalidate(*session);
                session->surface = Surface::Guide;
            }
            return S_OK;
        }).Get(), &session->starting);
    if (FAILED(hr)) return hr;
    hr = g_webView->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
            auto session = weak.lock();
            if (!session) return S_OK;
            BOOL success = FALSE;
            args->get_IsSuccess(&success);
            (void)success;
            if (session->surface == Surface::Login) session->accountNextCheck = 0;
            return S_OK;
        }).Get(), &session->completed);
    if (FAILED(hr)) return hr;
    hr = g_webView->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
        [weak](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            auto session = weak.lock();
            if (!session || g_shutdownRequested.load()) return S_OK;
            LPWSTR rawSource = nullptr, rawMessage = nullptr;
            args->get_Source(&rawSource);
            args->TryGetWebMessageAsString(&rawMessage);
            const std::wstring source = rawSource ? rawSource : L"", message = rawMessage ? rawMessage : L"";
            CoTaskMemFree(rawSource); CoTaskMemFree(rawMessage);
            const bool ownPage = (source == kPlayerPage || source.starts_with(std::wstring(kPlayerPage) + L"#")) && CurrentSource() == kPlayerPage;
            const bool officialLogin = session->surface == Surface::Login && IsBilibiliLoginUrl(source) && IsBilibiliLoginUrl(CurrentSource());
            if ((ownPage || officialLogin) && message.starts_with(L"window:")) { HandleWindowMessage(message); return S_OK; }
            if (officialLogin && message == L"guide") { ReturnToGuide(); return S_OK; }
            if (ownPage)
            {
                if (message == L"ready")
                {
                    session->playerReady = true;
                    PostAccountState(*session);
                    if (!session->payload.empty()) g_webView->PostWebMessageAsJson(session->payload.c_str());
                    else if (session->surface == Surface::Official) g_webView->PostWebMessageAsJson(LR"({"loading":true})");
                }
                else if (message == L"guide") ReturnToGuide();
                else if (message == L"login") LoginToBilibili();
                else if (message.starts_with(L"select:"))
                {
                    PlaybackLink selected;
                    if (ParsePlaybackLink(L"https://www.bilibili.com/video/" + message.substr(7) + L"/", selected)) session->watch = WatchUrl(selected);
                }
                else if (message.starts_with(L"open-original:"))
                {
                    const auto uri = L"https://www.bilibili.com/video/" + message.substr(14) + L"/";
                    PlaybackLink original;
                    if (ParsePlaybackLink(uri, original)) ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                else if (message.starts_with(L"play:")) OpenPlaybackLink(L"https://www.bilibili.com/video/" + message.substr(5) + L"/?p=1");
            }
            return S_OK;
        }).Get(), &session->message);
    if (FAILED(hr)) return hr;

    return SetTimer(g_browserWindow.load(), kPlaybackTimer, 50, nullptr) ? S_OK : E_FAIL;
}

void ClosePlayback()
{
    auto session = std::exchange(state, {});
    if (!session) return;
    KillTimer(g_browserWindow.load(), kPlaybackTimer);
    session->catalogTransport.Cancel();
    session->transport.Cancel();
    // Release WebView deferrals before closing controllers or joining HTTP
    // workers. No COM response remains blocked on a cancelled network read.
    for (auto& request : session->requests)
    {
        Respond(*session, request.args.Get(), 410, nullptr, 0, L"Cache-Control: no-store\r\n");
        request.deferral->Complete();
    }
    session->requests.clear();
    ++session->accountEpoch;
    if (session->accountView)
    {
        session->accountView->remove_NavigationStarting(session->accountStarting);
        session->accountView->remove_NavigationCompleted(session->accountCompleted);
    }
    if (session->accountController) session->accountController->Close();
    session->accountView.Reset();
    session->accountController.Reset();
    if (g_webView)
    {
        g_webView->remove_FrameNavigationStarting(session->frame);
        g_webView->remove_NavigationStarting(session->starting);
        g_webView->remove_NavigationCompleted(session->completed);
        g_webView->remove_WebMessageReceived(session->message);
        g_webView->remove_WebResourceRequested(session->resource);
        g_webView->RemoveWebResourceRequestedFilter(L"https://yaozhu-player.invalid/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    }
    if (session->sourceView)
    {
        session->sourceView->remove_NavigationStarting(session->sourceStarting);
        session->sourceView->remove_WebMessageReceived(session->sourceMessage);
        session->sourceView->remove_NewWindowRequested(session->sourceWindow);
    }
    if (session->sourceView2)
    {
        session->sourceView2->remove_DOMContentLoaded(session->sourceDom);
        session->sourceView2->remove_WebResourceResponseReceived(session->response);
    }
    if (session->sourceController) session->sourceController->Close();
    session->sourceView.Reset(); session->sourceView2.Reset(); session->sourceController.Reset();
    session->catalogTransport.Stop();
    session->transport.Stop();
}
}
