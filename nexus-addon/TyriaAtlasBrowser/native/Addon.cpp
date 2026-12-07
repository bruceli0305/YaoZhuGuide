#include "../NexusApi.h"
#include "../resource.h"
#include "../../ChatTranslator/PluginFonts.h"
#include "Bilibili.h"
#include "Catalog.h"
#include "OfflineCatalog.h"
#include "Diagnostics.h"
#include "LoginQr.h"
#include "NetworkClient.h"
#include "Playback.h"
#include "SearchInput.h"
#include <imgui_internal.h>
#ifdef YAOZHU_INTERACTIVE_PREVIEW
#include "PreviewOptions.h"
#endif
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <Shellapi.h>
#include <roapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>

namespace {

using namespace yaozhu;
using Microsoft::WRL::ComPtr;

constexpr char kWindow[] = "小夭竺宝典###YaoZhuGuide";
constexpr char kShortcut[] = "QAS_YAOZHUGUIDE";
constexpr char kKeybind[] = "KB_YAOZHUGUIDE_TOGGLE";
constexpr char kMouseBind[] = "KB_YAOZHUGUIDE_MOUSE_PASSTHROUGH";
constexpr char kMouseChord[] = "ALT+SHIFT+P";
constexpr char kIcon[] = "YAOZHUGUIDE_ICON";
static_assert(IMGUI_VERSION_NUM == 18000);

HMODULE module;
AddonAPI_t* api;
bool visible, wasVisible, shortcutRegistered, bindsRegistered, focusRequested;
std::atomic_bool openRequested, mouseToggleRequested;
bool fullscreen, mousePassthrough;
int opacity = 100;
int savedOpacity = 100;
std::filesystem::path settingsFile;
bool settingsWriteFailed;
chat::PluginFonts fonts;
std::unique_ptr<atlas_browser::MediaTransport> transport;
SearchInput searchInput;

const ImVec4 kBackground{0.048f, 0.073f, 0.103f, 1};
const ImVec4 kPanel{0.072f, 0.109f, 0.145f, 1};
const ImVec4 kField{0.111f, 0.164f, 0.203f, 1};
const ImVec4 kLine{0.168f, 0.240f, 0.279f, 1};
const ImVec4 kText{0.916f, 0.949f, 0.965f, 1};
const ImVec4 kMuted{0.650f, 0.747f, 0.789f, 1};
const ImVec4 kAccent{0.341f, 0.867f, 0.758f, 1};
const ImVec4 kAccentDark{0.119f, 0.309f, 0.304f, 1};

struct GuideStyle {
    explicit GuideStyle(bool fadeOverlay = true)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14, 13});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {9, 6});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {9, 7});
        ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, 14);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 9);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 5);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 9);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1);
#ifndef YAOZHU_INTERACTIVE_PREVIEW
        if (fadeOverlay) {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * opacity / 100.0f);
            ++vars;
        }
#else
        (void)fadeOverlay;
#endif
        for (const auto& [slot, color] : colors) ImGui::PushStyleColor(slot, color);
    }
    ~GuideStyle()
    {
        ImGui::PopStyleColor(static_cast<int>(std::size(colors)));
        ImGui::PopStyleVar(vars);
    }

    int vars = 10;
    inline static const std::pair<ImGuiCol, ImVec4> colors[]{
        {ImGuiCol_Text, kText}, {ImGuiCol_TextDisabled, kMuted}, {ImGuiCol_WindowBg, kBackground},
        {ImGuiCol_ChildBg, kPanel}, {ImGuiCol_PopupBg, kPanel}, {ImGuiCol_Border, kLine},
        {ImGuiCol_TitleBg, kPanel}, {ImGuiCol_TitleBgActive, kPanel}, {ImGuiCol_Separator, kLine},
        {ImGuiCol_FrameBg, kField}, {ImGuiCol_FrameBgHovered, kLine}, {ImGuiCol_FrameBgActive, kAccentDark},
        {ImGuiCol_Button, kField}, {ImGuiCol_ButtonHovered, kLine}, {ImGuiCol_ButtonActive, kAccentDark},
        {ImGuiCol_Header, kAccentDark}, {ImGuiCol_HeaderHovered, kField}, {ImGuiCol_HeaderActive, kAccentDark},
        {ImGuiCol_SliderGrab, kAccent}, {ImGuiCol_SliderGrabActive, kText}, {ImGuiCol_NavHighlight, kAccent},
        {ImGuiCol_ScrollbarBg, kPanel}, {ImGuiCol_ScrollbarGrab, kLine}, {ImGuiCol_ScrollbarGrabHovered, kMuted},
    };
};

ImGuiWindowFlags MouseFlags()
{
    return mousePassthrough ? ImGuiWindowFlags_NoInputs : ImGuiWindowFlags_None;
}

OfflineCatalog offlineCatalog;

struct View {
    SearchInput::Query query{};
    std::string category, slug;
    std::optional<VideoDetail> detail;
    std::shared_ptr<CatalogRead> detailRequest;
    unsigned detailStatus = 0;
    size_t part = 0;
    bool browserError = false;
} view;

#ifdef YAOZHU_INTERACTIVE_PREVIEW
std::wstring previewMedia;
constexpr char kSampleCategory[] = "bilibili-1846648930-c-9129286";
constexpr char kSampleSlug[] = "bilibili-bv1mvee6cego";
std::optional<RemoteTracks> remoteSample;
bool revealSample = false;
PreviewHotkeyStatus previewHotkeyStatus;
PreviewHotkey draftHotkey, requestedHotkey;
unsigned hotkeyRevision = 0;
#endif

std::unique_ptr<Playback> previewPlayback;
using atlas_browser::MediaTransport;
enum class PlaybackPath { Direct, Helper };

PlaybackPath Alternate(PlaybackPath path)
{
    return path == PlaybackPath::Direct ? PlaybackPath::Helper : PlaybackPath::Direct;
}

const char* PlaybackPathName(PlaybackPath path)
{
    return path == PlaybackPath::Direct ? "dll-direct" : "network-helper";
}

struct PreviewRequest {
    std::atomic_bool cancelled = false;
    std::atomic<PlaybackPath> path = PlaybackPath::Direct;

    bool UseTransport(const std::shared_ptr<MediaTransport>& next)
    {
        std::lock_guard lock(mutex);
        if (cancelled) return false;
        media = next;
        return true;
    }

    void Cancel()
    {
        std::lock_guard lock(mutex);
        cancelled = true;
        if (media) media->Cancel();
    }

    bool ConnectionFailed()
    {
        std::lock_guard lock(mutex);
        return media && media->ConnectionFailed();
    }

private:
    std::mutex mutex;
    std::shared_ptr<MediaTransport> media;
};

std::shared_ptr<PreviewRequest> previewRequest;
PlaybackPath preferredPlaybackPath = PlaybackPath::Direct;
std::optional<PlaybackPath> recoveryPath;
bool recoveryAttempted = false;
struct RemoteOpenResult {
    std::unique_ptr<Playback> player;
    unsigned failedHttpStatus = 0;
    unsigned height = 0;
    std::vector<unsigned> qualities{};
    PlaybackPath path = PlaybackPath::Direct;
    bool connectionFailed = false;
    bool helperUnavailable = false;
};
std::future<RemoteOpenResult> previewOpening;
std::future<void> playbackClosing;
float previewSeek = 0;
int previewVolume = 50, lastAudibleVolume = 50;
unsigned previewHeight = 0, preferredHeight = 0;
std::vector<unsigned> previewQualities;
struct PlaybackResume { double seconds = 0, rate = 1; };
std::optional<PlaybackResume> previewResume;
bool previewError = false, previewStop = false;
bool previewHelperUnavailable = false;
unsigned previewHttpStatus = 0;
bool previewLoadPending = false, playWhenReady = false;
std::wstring biliCookie, qrKey;
using atlas_browser::MediaRoute;
using atlas_browser::MediaRouteName;
constexpr auto kBilibiliRoute = MediaRoute::Direct;
BilibiliAccount biliAccount;
std::optional<LoginQr> loginQr;
std::optional<BilibiliLoginState> loginStatus;
PlaybackPath loginPath = PlaybackPath::Direct;
struct LoginResult {
    BilibiliLogin login;
    PlaybackPath path = PlaybackPath::Direct;
};
std::future<LoginResult> loginRequest;
ULONGLONG nextLoginPoll, loginDeadline;
bool loginAbandoned, loginRestartRequested;

void LogCatalogFailure(const char* operation, const atlas_browser::MediaBytes& result)
{
    if (result.status == 410) return;
    LogDiagnostic(NexusLogLevel::Warning, "catalog operation=%s stage=%s status=%u http=%u winhttp=%u elapsed_ms=%llu",
        operation, result.failure, result.status, result.upstreamStatus, result.nativeError,
        static_cast<unsigned long long>(result.elapsedMs));
}

void LogPlaybackFailure(const char* stage, HRESULT result)
{
    LogDiagnostic(NexusLogLevel::Warning, "playback stage=%s hresult=0x%08lX", stage, static_cast<unsigned long>(result));
}

void ApplyVolume(IMFMediaEngine& engine)
{
    const auto volume = engine.SetVolume(previewVolume / 100.0);
    const auto mute = engine.SetMuted(previewVolume == 0 ? TRUE : FALSE);
    if (FAILED(volume)) LogPlaybackFailure("set-volume", volume);
    if (FAILED(mute)) LogPlaybackFailure("set-mute", mute);
}

void SetPlaybackSpeed(IMFMediaEngine& engine, double rate)
{
    const auto defaultRate = engine.SetDefaultPlaybackRate(rate);
    const auto currentRate = engine.SetPlaybackRate(rate);
    if (FAILED(defaultRate)) LogPlaybackFailure("set-default-rate", defaultRate);
    if (FAILED(currentRate)) LogPlaybackFailure("set-rate", currentRate);
}

void StopPreview()
{
    if (previewRequest) previewRequest->Cancel();
    auto request = std::move(previewRequest);
    if (previewPlayback) {
        try {
            playbackClosing = std::async(std::launch::async,
                [player = std::move(previewPlayback), request = std::move(request)]() mutable {
                const auto initialized = RoInitialize(RO_INIT_MULTITHREADED);
                player.reset();
                request.reset();
                if (SUCCEEDED(initialized)) RoUninitialize();
            });
        } catch (...) { previewPlayback.reset(); }
    }
    previewError = previewStop = false;
    previewHelperUnavailable = recoveryAttempted = false;
    recoveryPath.reset();
    previewHttpStatus = 0;
    playWhenReady = false;
    previewHeight = 0;
    previewQualities.clear();
    previewResume.reset();
}

std::optional<PlaybackResume> CurrentPlaybackResume()
{
    if (previewResume) return previewResume;
    auto* engine = previewPlayback ? previewPlayback->Engine() : nullptr;
    if (!engine) return {};
    const auto position = engine->GetCurrentTime();
    return PlaybackResume{std::isfinite(position) && !engine->IsEnded() ? position : 0, engine->GetPlaybackRate()};
}

void ReloadRemoteQuality(unsigned height)
{
    auto* engine = previewPlayback ? previewPlayback->Engine() : nullptr;
    const auto resume = CurrentPlaybackResume();
    const bool wasPlaying = playWhenReady || (engine && !engine->IsPaused() && !engine->IsEnded());
    if (engine && !engine->IsPaused()) engine->Pause();
    StopPreview();
    preferredHeight = height;
    previewResume = resume;
    playWhenReady = wasPlaying;
    previewLoadPending = true;
}

void OpenRemotePreview(bool freshlyVerified = false)
{
    if (previewOpening.valid() || playbackClosing.valid() || !view.detail || view.detail->parts.empty()) return;
    try {
        const unsigned part = view.detail->parts[view.part].number;
        const auto recovery = std::exchange(recoveryPath, std::nullopt);
        const auto firstPath = recovery.value_or(preferredPlaybackPath);
        recoveryAttempted = recovery.has_value();
        LogDiagnostic(NexusLogLevel::Info, "playback stage=request bvid=%s part=%u signed_in=%d route=%s path=%s",
            view.detail->bvid.c_str(), part, !biliCookie.empty(), MediaRouteName(kBilibiliRoute), PlaybackPathName(firstPath));
        std::optional<RemoteTracks> seed;
#ifdef YAOZHU_INTERACTIVE_PREVIEW
        if (view.category == kSampleCategory && view.slug == kSampleSlug && part == 1)
            seed = std::exchange(remoteSample, std::nullopt);
#endif
        previewError = false;
        previewHelperUnavailable = false;
        previewHttpStatus = 0;
        previewRequest = std::make_shared<PreviewRequest>();
        previewOpening = std::async(std::launch::async, [category = view.category, slug = view.slug, part,
            bvid = freshlyVerified ? view.detail->bvid : std::string{},
            cookie = biliCookie, seed = std::move(seed), request = previewRequest,
            quality = preferredHeight, firstPath, allowFallback = !recovery]() mutable -> RemoteOpenResult {
            const auto initialized = RoInitialize(RO_INIT_MULTITHREADED);
            if (FAILED(initialized)) {
                LogPlaybackFailure("initialize", initialized);
                return {};
            }
            struct Apartment { ~Apartment() { RoUninitialize(); } } apartment;
            if (request->cancelled) return {};
            if (bvid.empty()) {
                const auto catalog = std::make_shared<MediaTransport>();
                if (!request->UseTransport(catalog)) return {};
                const auto admission = Request(*catalog, Page::Detail, category, slug, false);
                admission->complete.wait(false);
                if (request->cancelled) return {};
                if (admission->result.status != 200) {
                    LogCatalogFailure("verify-video", admission->result);
                    return {};
                }
                if (!admission->data.detail
                    || std::ranges::find(admission->data.detail->parts, part, &VideoPart::number) == admission->data.detail->parts.end()) {
                    LogDiagnostic(NexusLogLevel::Warning, "catalog operation=verify-video stage=missing-part part=%u", part);
                    return {};
                }
                bvid = std::move(admission->data.detail->bvid);
            }
            const auto attempt = [&](PlaybackPath path) -> RemoteOpenResult {
                const bool useHelper = path == PlaybackPath::Helper;
                request->path = path;
                const auto media = std::make_shared<MediaTransport>(kBilibiliRoute, useHelper ? NetworkMedia : nullptr);
                const auto generation = media->Generation();
                if (!request->UseTransport(media)) return {};
                RemoteOpenResult result;
                result.path = path;
                auto tracks = seed ? std::exchange(seed, std::nullopt) : useHelper
                    ? NetworkTracks(bvid, part, cookie, *media, generation, result.failedHttpStatus, quality, &result.connectionFailed)
                    : FetchBilibiliTracks(bvid, part, cookie, media.get(), generation, &result.failedHttpStatus, quality,
                        &result.connectionFailed);
                if (request->cancelled) return {};
                if (tracks) {
                    auto player = std::make_unique<Playback>();
                    const auto opened = player->OpenRemote(*tracks, media);
                    if (request->cancelled) return {};
                    if (SUCCEEDED(opened)) {
                        result.player = std::move(player);
                        result.height = tracks->height;
                        result.qualities = std::move(tracks->qualities);
                    } else {
                        LogPlaybackFailure("open", opened);
                        result.connectionFailed = media->ConnectionFailed();
                    }
                }
                if (!result.player) {
                    media->Cancel();
                    request->UseTransport(nullptr);
                }
                result.helperUnavailable = useHelper && result.connectionFailed
                    && NetworkHostStatus() == NetworkHostState::Unavailable;
                return result;
            };
            auto result = attempt(firstPath);
            if (!result.connectionFailed || !allowFallback || request->cancelled) return result;
            const auto alternate = Alternate(firstPath);
            LogDiagnostic(NexusLogLevel::Info, "playback stage=route-fallback from=%s to=%s",
                PlaybackPathName(firstPath), PlaybackPathName(alternate));
            return attempt(alternate);
        });
    } catch (...) {
        LogDiagnostic(NexusLogLevel::Warning, "playback stage=schedule-exception");
        previewRequest.reset();
        previewError = true;
    }
}

void UpdatePreview()
{
    if (playbackClosing.valid() && playbackClosing.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try { playbackClosing.get(); } catch (...) {}
    }
    if (previewStop) StopPreview();
    if (!previewOpening.valid() || previewOpening.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
        return;
    try {
        auto result = previewOpening.get();
        if (!previewRequest) return;
        previewPlayback = std::move(result.player);
        previewError = !previewPlayback;
        if (previewError) {
            const auto resume = previewResume;
            StopPreview();
            previewResume = resume;
            previewError = true;
            previewHttpStatus = result.failedHttpStatus;
            previewHelperUnavailable = result.helperUnavailable;
            if (result.connectionFailed) preferredPlaybackPath = PlaybackPath::Direct;
        } else {
            ApplyVolume(*previewPlayback->Engine());
            previewHeight = result.height;
            previewQualities = std::move(result.qualities);
            preferredPlaybackPath = result.path;
            LogDiagnostic(NexusLogLevel::Info, "playback stage=engine-opened path=%s", PlaybackPathName(result.path));
        }
    } catch (...) {
        previewError = previewRequest != nullptr;
        if (previewError) LogDiagnostic(NexusLogLevel::Warning, "playback stage=open-exception");
    }
}

void SelectVideo(const std::string& category, const std::string& slug)
{
    view.category = category;
    view.slug = slug;
    view.detail.reset();
    view.detailStatus = 0;
    view.part = 0;
    view.browserError = false;
    StopPreview();
    previewLoadPending = true;
    view.detailRequest = Request(*transport, Page::Detail, category, slug, false);
}

bool AcceptDetail()
{
    if (!view.detailRequest || !view.detailRequest->complete.load()) return false;
    auto read = std::move(view.detailRequest);
    view.detailStatus = read->result.status;
    if (view.detailStatus != 200) {
        LogCatalogFailure("detail", read->result);
        return false;
    }
    view.detail = std::move(read->data.detail);
    return view.detail.has_value();
}

void Text(std::string_view value)
{
    if (value.empty()) return;
    ImGui::PushTextWrapPos();
    ImGui::TextUnformatted(value.data(), value.data() + value.size());
    ImGui::PopTextWrapPos();
}

void MutedText(std::string_view value)
{
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    Text(value);
    ImGui::PopStyleColor();
}

void RowLabel(std::string_view label, float x, ImU32 color, std::string_view count = {})
{
    const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const float y = min.y + (max.y - min.y - ImGui::GetFontSize()) * 0.5f;
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(min, max, true);
    float right = max.x - 8;
    if (!count.empty()) {
        const float countWidth = ImGui::CalcTextSize(count.data(), count.data() + count.size()).x;
        draw->AddText({right - countWidth, y}, ImGui::GetColorU32(kMuted), count.data(), count.data() + count.size());
        right -= countWidth + 9;
    }
    const bool clipped = ImGui::CalcTextSize(label.data(), label.data() + label.size()).x > right - x;
    if (right > x) {
        const float ellipsis = clipped ? ImGui::CalcTextSize("…").x : 0;
        draw->PushClipRect(min, {std::max(x, right - ellipsis), max.y}, true);
        draw->AddText({x, y}, color, label.data(), label.data() + label.size());
        draw->PopClipRect();
        if (clipped) draw->AddText({std::max(x, right - ellipsis), y}, color, "…");
    }
    draw->PopClipRect();
    if (clipped && ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
        ImGui::TextUnformatted(label.data(), label.data() + label.size());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void DrawBranch(const CatalogRow& category, const std::vector<CatalogRow>* videos)
{
    ImGui::PushID(category.id.c_str());
    const auto cursor = ImGui::GetCursorScreenPos();
    const float spacing = ImGui::GetTreeNodeToLabelSpacing();
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    if (revealSample && category.id == kSampleCategory) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
#endif
    const bool selectedBranch = view.category == category.id;
    const bool open = ImGui::TreeNodeEx("##branch", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding,
        "%s", "");
    if (selectedBranch) {
        const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled({min.x, min.y + 5}, {min.x + 2, max.y - 5}, ImGui::GetColorU32(kAccent), 1);
    }
    RowLabel(category.title, cursor.x + spacing, ImGui::GetColorU32(selectedBranch ? kAccent : kText),
        std::to_string(category.count));
    if (open) {
        if (!videos) {
            if (offlineCatalog.Loading()) MutedText("正在同步视频…");
            else if (ImGui::SmallButton("重试加载视频")) offlineCatalog.Refresh();
        } else {
            bool found = false;
            const bool collectionMatches = Matches(category.title, view.query.data());
            for (const auto& video : *videos) {
                if (!collectionMatches && !Matches(video.title, view.query.data())) continue;
                found = true;
                ImGui::PushID(video.id.c_str());
                const bool selected = selectedBranch && view.slug == video.id;
                const float rowHeight = ImGui::GetFontSize() + 8;
                const bool clicked = ImGui::Selectable("##video", selected, 0, {0, rowHeight});
                const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
                if (selected) ImGui::GetWindowDrawList()->AddRectFilled({min.x, min.y + 4},
                    {min.x + 3, max.y - 4}, ImGui::GetColorU32(kAccent), 1.5f);
                RowLabel(video.title, min.x + 10, ImGui::GetColorU32(selected ? kAccent : kText));
#ifdef YAOZHU_INTERACTIVE_PREVIEW
                if (selected && std::exchange(revealSample, false)) ImGui::SetScrollHereY(0.32f);
#endif
                if (clicked && (view.category != category.id || view.slug != video.id
                    || (!view.detailRequest && view.detailStatus != 200)))
                    SelectVideo(category.id, video.id);
                ImGui::PopID();
            }
            if (!found) MutedText(videos->empty() ? "暂无视频" : "没有匹配的视频");
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void DrawAccountShortcut();

void DrawTree(const ImVec2& size)
{
    ImGui::BeginChild("catalog-tree", size, true, MouseFlags());
    ImGui::TextUnformatted("视频选集");
    const auto snapshot = offlineCatalog.Snapshot();
    if (snapshot && !snapshot->collections.empty()) {
        const auto count = std::to_string(snapshot->collections.size()) + " 个";
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(count.c_str()).x);
        MutedText(count);
    }
    ImGui::SetNextItemWidth(-1);
    const char* hint = "搜索选集 / 视频";
    bool searchChanged = searchInput.Read(view.query);
    const bool nativeInput = searchInput.Available();
    searchChanged |= ImGui::InputTextWithHint("##search", hint, view.query.data(), view.query.size(),
        nativeInput ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None);
    if (nativeInput && !mousePassthrough && ImGui::IsItemVisible()) {
        const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const bool focus = ImGui::IsItemClicked() || ImGui::IsItemActivated();
        searchInput.Update(view.query, {static_cast<LONG>(a.x), static_cast<LONG>(a.y), static_cast<LONG>(b.x),
            static_cast<LONG>(b.y)}, static_cast<int>(ImGui::GetFontSize()), focus);
        if (focus) ImGui::ClearActiveID();
    } else searchInput.Hide();
    DrawAccountShortcut();
    ImGui::Separator();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {9, 3});
    ImGui::BeginChild("tree-results", {}, false, MouseFlags());
    if (searchChanged) ImGui::SetScrollY(0);
    if (!snapshot) {
        if (offlineCatalog.Loading()) MutedText("正在读取目录…");
        else {
            Text("选集加载失败。");
            if (ImGui::Button("重试")) offlineCatalog.Refresh();
        }
    } else {
        bool found = false;
        for (const auto& category : snapshot->collections) {
            const auto branch = snapshot->videos.find(category.id);
            const auto* videos = branch == snapshot->videos.end() ? nullptr : &branch->second;
            if (!Matches(category.title, view.query.data()) && (!videos
                || !std::ranges::any_of(*videos, [](const auto& video) { return Matches(video.title, view.query.data()); })))
                continue;
            found = true;
            if (view.query[0] && !Matches(category.title, view.query.data())) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            DrawBranch(category, videos);
        }
        if (!found) MutedText(snapshot->collections.empty() ? "暂无选集" : "没有匹配的选集或视频");
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void DrawVideoHeading()
{
    if (view.detailRequest) {
        MutedText("正在加载视频信息…");
        return;
    }
    if (!view.detail) {
        if (view.detailStatus == 404) MutedText("此视频已不可用。");
        else if (view.detailStatus != 0) {
            MutedText("视频信息加载失败。");
            if (ImGui::Button("重试")) SelectVideo(view.category, view.slug);
        }
        return;
    }
    if (const auto catalog = offlineCatalog.Snapshot()) {
        const auto collection = std::ranges::find(catalog->collections, view.category, &CatalogRow::id);
        if (collection != catalog->collections.end()) MutedText(collection->title);
    }
    const auto& detail = *view.detail;
    ImGui::SetWindowFontScale(1.28f);
    Text(detail.title);
    ImGui::SetWindowFontScale(1.0f);
    auto meta = detail.creator;
    if (!meta.empty() && !detail.publishedAt.empty()) meta += "  ·  ";
    const std::string_view published = detail.publishedAt;
    meta += published.size() > 10 && published[10] == 'T' ? published.substr(0, 10) : published;
    MutedText(meta);
}

void FitOnLine(float width)
{
    const auto& style = ImGui::GetStyle();
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
        ImGui::SameLine();
}

std::string VideoCopyright(const VideoDetail& detail)
{
    return detail.creator.empty() ? "视频版权归原 UP 主所有" : "视频版权归「" + detail.creator + "」所有";
}

void OpenBilibiliVideo(const VideoDetail& detail)
{
    const auto url = WatchUrl(detail.bvid, detail.parts.empty() ? 1 : detail.parts[view.part].number);
    view.browserError = url.empty() || reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32;
}

void DrawVideoInfo()
{
    if (!view.detail) return;
    const auto& detail = *view.detail;
    ImGui::Separator();
    if (detail.parts.size() > 1) {
        const auto label = [](const VideoPart& part) {
            return "P" + std::to_string(part.number) + "  " + part.title;
        };
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##part", label(detail.parts[view.part]).c_str())) {
            if (mousePassthrough) ImGui::CloseCurrentPopup();
            for (size_t i = 0; i < detail.parts.size(); ++i) {
                const auto title = label(detail.parts[i]);
                ImGui::PushID(detail.parts[i].number);
                if (ImGui::Selectable(title.c_str(), i == view.part) && i != view.part) {
                    view.part = i;
                    if (previewRequest) previewStop = true;
                    previewLoadPending = true;
                }
                if (i == view.part) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    const auto copyright = VideoCopyright(detail);
    if (previewHttpStatus != 412) {
        if (ImGui::Button("在 B 站打开")) OpenBilibiliVideo(detail);
        FitOnLine(ImGui::CalcTextSize(copyright.c_str()).x);
    }
    ImGui::AlignTextToFramePadding();
    MutedText(copyright);
    if (previewHttpStatus != 412 && view.browserError) Text("无法打开默认浏览器。");
    if (!detail.description.empty()) {
        ImGui::Spacing();
        ImGui::TextUnformatted("视频简介");
        MutedText(detail.description);
    }
}

void FitOnLine(const char* label)
{
    FitOnLine(ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x);
}

bool Action(const char* label, bool emphasized = false)
{
    if (emphasized) {
        ImGui::PushStyleColor(ImGuiCol_Button, kAccentDark);
        ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
    }
    const bool pressed = ImGui::Button(label);
    if (emphasized) ImGui::PopStyleColor(2);
    return pressed;
}

enum class Icon { Play, Pause, Replay, Stop, Speaker, Mute, Fullscreen, Windowed };
constexpr float kIconButtonWidth = 34.0f;

void DrawIcon(ImDrawList& draw, Icon icon, ImVec2 center, ImU32 color)
{
    const auto point = [center](float x, float y) { return ImVec2{center.x + x, center.y + y}; };
    const auto line = [&](float x, float y, float endX, float endY) {
        draw.AddLine(point(x, y), point(endX, endY), color, 1.6f);
    };
    switch (icon) {
    case Icon::Play:
        draw.AddTriangleFilled(point(-4, -7), point(7, 0), point(-4, 7), color);
        break;
    case Icon::Pause:
        draw.AddRectFilled(point(-5, -6), point(-2, 6), color, 1);
        draw.AddRectFilled(point(2, -6), point(5, 6), color, 1);
        break;
    case Icon::Replay:
        draw.PathArcTo(center, 6, -0.95f, 4.0f, 18);
        draw.PathStroke(color, false, 1.6f);
        draw.AddTriangleFilled(point(-7, -5), point(-3, -6), point(-4, -1), color);
        break;
    case Icon::Stop:
        draw.AddRectFilled(point(-5, -5), point(5, 5), color, 1.5f);
        break;
    case Icon::Speaker:
    case Icon::Mute: {
        draw.AddRectFilled(point(-8, -3), point(-5, 3), color);
        draw.AddQuadFilled(point(-5, -3), point(-1, -6), point(-1, 6), point(-5, 3), color);
        if (icon == Icon::Speaker) {
            draw.PathArcTo(point(-1, 0), 5, -0.7f, 0.7f, 8);
            draw.PathStroke(color, false, 1.4f);
            draw.PathArcTo(point(-1, 0), 8, -0.7f, 0.7f, 8);
            draw.PathStroke(color, false, 1.4f);
        } else {
            line(2, -3, 8, 3);
            line(8, -3, 2, 3);
        }
        break;
    }
    case Icon::Fullscreen:
    case Icon::Windowed:
        for (const float x : {-1.0f, 1.0f}) {
            for (const float y : {-1.0f, 1.0f}) {
                const float corner = icon == Icon::Fullscreen ? 7.0f : 3.0f;
                const float arm = icon == Icon::Fullscreen ? 3.0f : 7.0f;
                line(x * corner, y * corner, x * arm, y * corner);
                line(x * corner, y * corner, x * corner, y * arm);
            }
        }
        break;
    }
}

bool IconButton(const char* id, Icon icon, const char* tooltip, bool primary = false)
{
    if (primary) ImGui::PushStyleColor(ImGuiCol_Button, kAccentDark);
    const bool clicked = ImGui::Button(id, {kIconButtonWidth, ImGui::GetFrameHeight()});
    if (primary) ImGui::PopStyleColor();
    const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    DrawIcon(*ImGui::GetWindowDrawList(), icon, {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f},
        ImGui::GetColorU32(primary ? kAccent : kText));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    return clicked;
}

void FormatTime(double value, char (&buffer)[22])
{
    const auto seconds = static_cast<unsigned>(std::clamp(std::isfinite(value) ? value : 0.0, 0.0, 86400.0));
    if (seconds >= 3600) std::snprintf(buffer, sizeof(buffer), "%u:%02u:%02u", seconds / 3600, seconds / 60 % 60, seconds % 60);
    else std::snprintf(buffer, sizeof(buffer), "%02u:%02u", seconds / 60, seconds % 60);
}

void DrawTimeline(Playback& playback)
{
    auto& engine = *playback.Engine();
    const double duration = engine.GetDuration();
    if (!std::isfinite(duration) || duration <= 0) return;
    if (!ImGui::IsAnyItemActive() && !engine.IsSeeking()) previewSeek = static_cast<float>(engine.GetCurrentTime());
    ImGui::SetNextItemWidth(-1);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4, 3});
    ImGui::SliderFloat("##seek", &previewSeek, 0, static_cast<float>(duration), "", ImGuiSliderFlags_NoInput);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const auto seek = playback.Seek(previewSeek);
        if (FAILED(seek)) LogPlaybackFailure("seek", seek);
    }
    const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const float mid = (min.y + max.y) * 0.5f;
    const float progress = static_cast<float>(std::clamp(previewSeek / duration, 0.0, 1.0));
    ImGui::GetWindowDrawList()->AddRectFilled({min.x + 3, mid - 1}, {min.x + 3 + (max.x - min.x - 6) * progress, mid + 1},
        ImGui::GetColorU32(kAccent), 1);
    ImGui::PopStyleVar();
}

void TogglePlayback(Playback& playback)
{
    auto& engine = *playback.Engine();
    const bool replay = engine.IsEnded() != FALSE;
    if (replay) {
        const auto seek = playback.Seek(0);
        if (FAILED(seek)) LogPlaybackFailure("replay-seek", seek);
    }
    const bool play = replay || engine.IsPaused();
    const auto result = play ? engine.Play() : engine.Pause();
    if (FAILED(result)) LogPlaybackFailure(play ? "play" : "pause", result);
}

void RequestPlayback()
{
    if (previewLoadPending) {
        playWhenReady = true;
        return;
    }
    if (previewPlayback) {
        auto* engine = previewPlayback->Engine();
        if (engine->GetReadyState() >= MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA) TogglePlayback(*previewPlayback);
        else playWhenReady = true;
        return;
    }
    if (!previewOpening.valid()) OpenRemotePreview();
    playWhenReady = previewOpening.valid() && previewRequest != nullptr;
}

void DrawControls(Playback& playback)
{
    auto& engine = *playback.Engine();
    DrawTimeline(playback);
    const bool ended = engine.IsEnded() != FALSE;
    const bool paused = engine.IsPaused() != FALSE;
    if (IconButton("##play-toggle", ended ? Icon::Replay : paused ? Icon::Play : Icon::Pause,
        ended ? "重播" : paused ? "播放" : "暂停", true)) RequestPlayback();
    FitOnLine(kIconButtonWidth);
    if (IconButton("##stop", Icon::Stop, "停止播放")) previewStop = true;

    const bool muted = previewVolume == 0;
    FitOnLine(kIconButtonWidth);
    if (IconButton("##mute", muted ? Icon::Mute : Icon::Speaker, muted ? "取消静音" : "静音")) {
        previewVolume = muted ? lastAudibleVolume : 0;
        ApplyVolume(engine);
    }
    const float volumeWidth = std::clamp(ImGui::GetContentRegionAvail().x, 1.0f, 108.0f);
    FitOnLine(volumeWidth);
    ImGui::SetNextItemWidth(volumeWidth);
    if (ImGui::SliderInt("##volume", &previewVolume, 0, 100, "%d%%", ImGuiSliderFlags_NoInput)) {
        if (previewVolume > 0) lastAudibleVolume = previewVolume;
        ApplyVolume(engine);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("音量 %d%%", previewVolume);

    if (const double duration = engine.GetDuration(); std::isfinite(duration) && duration > 0) {
        char elapsed[22], total[22], label[48];
        FormatTime(previewSeek, elapsed);
        FormatTime(duration, total);
        std::snprintf(label, sizeof(label), "%s / %s", elapsed, total);
        FitOnLine(ImGui::CalcTextSize(label).x);
        ImGui::AlignTextToFramePadding();
        MutedText(label);
    }
}

std::string MouseShortcutLabel();

void DrawPlayerActions()
{
    bool hotkeyAvailable = bindsRegistered;
    const char* speed = nullptr;
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    hotkeyAvailable = hotkeyAvailable && previewHotkeyStatus.available;
#endif
    auto* engine = previewPlayback ? previewPlayback->Engine() : nullptr;
    if (engine) speed = engine->GetPlaybackRate() == 0.5 ? "0.5×" : "1×";
    const auto& style = ImGui::GetStyle();
    const auto buttonWidth = [&](const char* label) { return ImGui::CalcTextSize(label).x + 2 * style.FramePadding.x; };
    constexpr char mouseLabel[] = "鼠标透传";
    const auto qualityLabel = previewHeight ? std::to_string(previewHeight) + "P" : std::string{};
    const float qualityWidth = qualityLabel.empty() ? 0.0f
        : buttonWidth(qualityLabel.c_str()) + (previewQualities.size() > 1 ? ImGui::GetFrameHeight() : 0.0f);
    const float width = kIconButtonWidth + (hotkeyAvailable ? buttonWidth(mouseLabel) + style.ItemSpacing.x : 0)
        + (speed ? buttonWidth(speed) + style.ItemSpacing.x : 0)
        + (qualityWidth > 0 ? qualityWidth + style.ItemSpacing.x : 0);
    FitOnLine(width);
    const float right = ImGui::GetWindowContentRegionMax().x;
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - width));
    ImGui::BeginChild("player-actions", {width, ImGui::GetFrameHeight()}, false,
        MouseFlags() | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (speed) {
        if (Action(speed)) SetPlaybackSpeed(*engine, engine->GetPlaybackRate() == 0.5 ? 1 : 0.5);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("播放速度");
        ImGui::SameLine();
    }
    if (qualityWidth > 0) {
        if (previewQualities.size() > 1) {
            ImGui::SetNextItemWidth(qualityWidth);
            if (ImGui::BeginCombo("##quality", qualityLabel.c_str())) {
                if (mousePassthrough) ImGui::CloseCurrentPopup();
                unsigned selected = 0;
                for (const auto height : previewQualities) {
                    const bool current = height == previewHeight;
                    const auto label = std::to_string(height) + "P";
                    if (ImGui::Selectable(label.c_str(), current) && !current) selected = height;
                    if (current) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
                if (selected) ReloadRemoteQuality(selected);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("切换清晰度");
        } else {
            ImGui::AlignTextToFramePadding();
            Text(qualityLabel);
        }
        ImGui::SameLine();
    }
    if (hotkeyAvailable) {
        if (Action(mouseLabel, mousePassthrough)) mouseToggleRequested.store(true);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("按 %s 切换鼠标透传", MouseShortcutLabel().c_str());
        ImGui::SameLine();
    }
    if (IconButton("##fullscreen", fullscreen ? Icon::Windowed : Icon::Fullscreen, fullscreen ? "退出全屏" : "插件内全屏"))
        fullscreen = !fullscreen;
    ImGui::EndChild();
}

void DrawPlaybackLoading(ImDrawList& draw, ImVec2 origin, ImVec2 size, const char* label)
{
    const ImVec2 end{origin.x + size.x, origin.y + size.y};
    const ImVec2 center{origin.x + size.x * 0.5f, origin.y + size.y * 0.5f};
    const auto text = ImGui::CalcTextSize(label);
    const bool stacked = size.y >= 74;
    const float radius = stacked ? 14.0f : 7.0f;
    const ImVec2 spinner = stacked ? ImVec2{center.x, center.y - 12} : ImVec2{center.x - text.x * 0.5f - 7, center.y};
    const ImVec2 caption = stacked ? ImVec2{center.x - text.x * 0.5f, center.y + 12}
        : ImVec2{center.x - text.x * 0.5f + 9, center.y - text.y * 0.5f};
    draw.PushClipRect(origin, end, true);
    draw.AddRectFilled(origin, end, ImGui::GetColorU32(IM_COL32(8, 15, 23, 188)), 7);
    draw.AddCircle(spinner, radius, ImGui::GetColorU32(kLine), 32, 3);
    const auto angle = static_cast<float>(std::fmod(ImGui::GetTime() * 5.0, 6.2831853));
    draw.PathArcTo(spinner, radius, angle, angle + 4.5f, 24);
    draw.PathStroke(ImGui::GetColorU32(kAccent), false, 3);
    draw.AddText(caption, ImGui::GetColorU32(kText), label);
    draw.PopClipRect();
}

void DrawPlayer(ID3D11Device* device, bool freshlyVerified)
{
    const auto panelHeight = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("player", {}, true, MouseFlags());
    if (!fullscreen) DrawVideoHeading();
    const auto room = ImGui::GetContentRegionAvail();
    const float maxVideo = fullscreen ? room.y - 100 : panelHeight * 0.65f;
    const ImVec2 size{std::max(1.0f, room.x), std::max(1.0f, std::min(room.x * 9.0f / 16.0f, maxVideo))};
    const auto origin = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end{origin.x + size.x, origin.y + size.y};
    draw->AddRectFilled(origin, end, ImGui::GetColorU32(IM_COL32(8, 15, 23, 255)), 7);
    const bool remoteSelected = view.detail && !view.detail->parts.empty();
    UpdatePreview();
    if (previewLoadPending && remoteSelected && !previewOpening.valid() && !playbackClosing.valid()) {
        previewLoadPending = false;
        // This render just accepted the live detail response for the initial part.
        OpenRemotePreview(freshlyVerified);
    }
    if (previewPlayback && device) {
        auto* player = previewPlayback->Engine();
        if (previewResume && player->GetReadyState() >= MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA) {
            const auto resume = *std::exchange(previewResume, std::nullopt);
            SetPlaybackSpeed(*player, resume.rate);
            if (resume.seconds > 0) {
                const auto seek = previewPlayback->Seek(std::min(resume.seconds, player->GetDuration()));
                if (FAILED(seek)) LogPlaybackFailure("restore-position", seek);
            }
        }
        if (playWhenReady && !previewResume && !player->IsSeeking()
            && player->GetReadyState() >= MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA) {
            playWhenReady = false;
            const auto result = player->Play();
            if (FAILED(result)) {
                LogPlaybackFailure("play", result);
                StopPreview();
                previewError = true;
            }
        }
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        const auto frame = previewPlayback ? previewPlayback->UpdateFrame(device, context.Get()) : S_OK;
        if (FAILED(frame)) {
            LogPlaybackFailure("frame", frame);
            const bool connectionFailed = previewRequest && previewRequest->ConnectionFailed();
            const bool recover = connectionFailed && !recoveryAttempted;
            const auto resume = recover ? CurrentPlaybackResume() : std::nullopt;
            const bool resumePlaying = recover && (playWhenReady || (!player->IsPaused() && !player->IsEnded()));
            const auto alternate = recover ? Alternate(previewRequest->path.load()) : PlaybackPath::Direct;
            StopPreview();
            if (connectionFailed) preferredPlaybackPath = PlaybackPath::Direct;
            if (recover) {
                LogDiagnostic(NexusLogLevel::Info, "playback stage=route-recovery to=%s", PlaybackPathName(alternate));
                recoveryPath = alternate;
                previewResume = resume;
                playWhenReady = resumePlaying;
                previewLoadPending = true;
            } else previewError = true;
        }
    }
    auto* engine = previewPlayback ? previewPlayback->Engine() : nullptr;
    const bool canStart = remoteSelected && !previewOpening.valid() && !playbackClosing.valid();
    const bool resolving = previewOpening.valid() && previewRequest;
    const bool waitingToPreload = remoteSelected && previewLoadPending;
    bool pictureHovered = false;
    if (engine || canStart || resolving || waitingToPreload) {
        if (ImGui::InvisibleButton("##video-play-toggle", size)) RequestPlayback();
        pictureHovered = ImGui::IsItemHovered();
        if (pictureHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    } else ImGui::Dummy(size);
    const bool buffering = view.detailRequest || resolving || waitingToPreload
        || (engine && !engine->IsEnded() && (engine->IsSeeking()
            || engine->GetReadyState() < (engine->IsPaused() ? MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA
                : MF_MEDIA_ENGINE_READY_HAVE_FUTURE_DATA)));
    if (auto* texture = previewPlayback ? previewPlayback->Texture() : nullptr) {
        const auto [videoWidth, videoHeight] = previewPlayback->FrameSize();
        const float ratio = videoWidth && videoHeight ? static_cast<float>(videoWidth) / static_cast<float>(videoHeight) : 16.0f / 9.0f;
        const float width = std::min(size.x, size.y * ratio), height = width / ratio;
        const ImVec2 top{origin.x + (size.x - width) / 2, origin.y + (size.y - height) / 2};
        draw->AddImageRounded(texture, top, {top.x + width, top.y + height}, {0, 0}, {1, 1},
            ImGui::GetColorU32(IM_COL32_WHITE), 6);
        if (!buffering && !mousePassthrough && (engine->IsPaused() || engine->IsEnded())) {
            const ImVec2 center{origin.x + size.x * 0.5f, origin.y + size.y * 0.5f};
            draw->AddCircleFilled(center, 23, ImGui::GetColorU32(IM_COL32(8, 15, 23, 205)), 28);
            DrawIcon(*draw, engine->IsEnded() ? Icon::Replay : Icon::Play, center, ImGui::GetColorU32(kText));
        }
    } else if (!buffering) {
        const char* label = view.slug.empty() ? "请选择一个视频" : "暂无可用播放源";
        if (previewOpening.valid()) label = "正在取消加载…";
        else if (playbackClosing.valid()) label = "正在停止播放…";
        else if (remoteSelected) {
            if (previewHttpStatus == 412) label = "B 站拒绝了播放请求（412）";
            else if (previewError && previewHelperUnavailable) label = "直连失败，网络助手未就绪";
            else label = previewError ? "播放失败，可重试" : "视频已就绪";
        }
        const auto text = ImGui::CalcTextSize(label);
        draw->PushClipRect(origin, end, true);
        const ImVec2 center{origin.x + size.x * 0.5f, origin.y + size.y * 0.5f};
        const bool showIcon = size.y >= 95 && canStart;
        if (showIcon) {
            const ImVec2 icon{center.x, center.y - 13};
            draw->AddCircleFilled(icon, 20, ImGui::GetColorU32(pictureHovered ? kAccentDark : kField), 28);
            DrawIcon(*draw, Icon::Play, icon, ImGui::GetColorU32(kAccent));
        }
        draw->AddText({std::max(origin.x + 4, center.x - text.x * 0.5f), showIcon ? center.y + 15 : center.y - text.y * 0.5f},
            ImGui::GetColorU32(kMuted), label);
        draw->PopClipRect();
    }
    if (buffering) {
        const bool connectingHelper = resolving && previewRequest->path == PlaybackPath::Helper
            && NetworkHostStatus() != NetworkHostState::Ready;
        DrawPlaybackLoading(*draw, origin, size, connectingHelper ? "正在连接网络助手…" : "正在缓冲…");
    }
    if (engine) {
        DrawControls(*previewPlayback);
    } else if (remoteSelected && !previewOpening.valid() && !playbackClosing.valid()) {
        if (previewHttpStatus == 412) {
            if (Action("在 B 站观看", true)) OpenBilibiliVideo(*view.detail);
            FitOnLine("重试");
            if (Action("重试")) RequestPlayback();
            if (view.browserError) Text("无法打开默认浏览器。");
        } else if (Action(previewError ? "重新获取播放地址" : "播放 B 站视频", true)) RequestPlayback();
    } else if (previewOpening.valid()) {
        if (previewRequest) {
            if (playWhenReady) MutedText("缓冲完成后将播放");
            else if (Action("缓冲后播放", true)) RequestPlayback();
            FitOnLine("取消加载");
            if (ImGui::Button("取消加载")) StopPreview();
        }
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    } else if (!playbackClosing.valid() && !previewMedia.empty() && Action("播放本地测试片", true)) {
        previewPlayback = std::make_unique<Playback>();
        previewError = FAILED(previewPlayback->OpenLocal(previewMedia));
        if (!previewError) {
            auto* client = previewPlayback->Engine();
            previewVolume = 0;
            ApplyVolume(*client);
            previewError = FAILED(client->Play());
        }
        if (previewError) previewPlayback.reset();
#endif
    }
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    if (previewError && !remoteSelected && !previewMedia.empty()) Text("本地测试片播放失败。");
#endif
    DrawPlayerActions();
    if (!fullscreen && view.detail) {
        ImGui::Spacing();
        ImGui::BeginChild("video-info", {0, std::max(120.0f, ImGui::GetContentRegionAvail().y)}, false, MouseFlags());
        DrawVideoInfo();
        ImGui::EndChild();
    } else if (view.detail) MutedText(VideoCopyright(*view.detail));
    ImGui::EndChild();
}

int ReadOpacity(const std::filesystem::path& path, const wchar_t* section, int fallback)
{
    wchar_t text[32]{};
    if (path.empty() || !GetPrivateProfileStringW(section, L"Opacity", L"", text, ARRAYSIZE(text), path.c_str())) return fallback;
    wchar_t* end = nullptr;
    const auto value = std::wcstol(text, &end, 10);
    if (end == text) return fallback;
    while (*end == L' ' || *end == L'\t') ++end;
    return *end ? fallback : static_cast<int>(std::clamp(value, 20l, 100l));
}

void LoadSettings(const AddonAPI_t& host) noexcept
{
    try {
        wchar_t dllPath[32768]{};
        const auto length = GetModuleFileNameW(module, dllPath, ARRAYSIZE(dllPath));
        int previous = 100;
        if (length && length < ARRAYSIZE(dllPath)) {
            const auto legacy = std::filesystem::path(dllPath).parent_path() / L"YaoZhuGuide.ini";
            previous = ReadOpacity(legacy, L"Browser", previous);
        }
        if (host.Paths_GetAddonDirectory) {
            const auto* directory = host.Paths_GetAddonDirectory("YaoZhuGuide");
            if (directory && *directory) {
                const int lengthWide = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, directory, -1, nullptr, 0);
                if (lengthWide > 1) {
                    std::wstring path(static_cast<size_t>(lengthWide), L'\0');
                    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, directory, -1, path.data(), lengthWide)) {
                        path.pop_back();
                        const std::filesystem::path folder(path);
                        if (folder.is_absolute()) settingsFile = folder / L"settings.ini";
                    }
                }
            }
        }
        opacity = savedOpacity = ReadOpacity(settingsFile, L"Display", previous);
    } catch (...) { settingsWriteFailed = true; }
}

void SaveOpacity() noexcept
{
    if (opacity == savedOpacity) return;
    settingsWriteFailed = true;
    if (settingsFile.empty()) return;
    try {
        std::filesystem::create_directories(settingsFile.parent_path());
        const auto value = std::to_wstring(opacity);
        if (WritePrivateProfileStringW(L"Display", L"Opacity", value.c_str(), settingsFile.c_str())) {
            savedOpacity = opacity;
            settingsWriteFailed = false;
        }
    } catch (...) {}
}

void ClearBilibiliLogin()
{
    loginAbandoned = loginRequest.valid();
    loginRestartRequested = false;
    qrKey.clear();
    loginQr.reset();
    loginStatus.reset();
    biliCookie.clear();
    biliAccount = {};
}

void RequestBilibiliLogin()
{
    try {
        loginRequest = std::async(std::launch::async, [key = qrKey, path = qrKey.empty() ? preferredPlaybackPath : loginPath] {
            const auto initialized = RoInitialize(RO_INIT_MULTITHREADED);
            if (FAILED(initialized)) {
                LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login stage=initialize hresult=0x%08lX",
                    static_cast<unsigned long>(initialized));
                return LoginResult{};
            }
            struct Apartment { ~Apartment() { RoUninitialize(); } } apartment;
            if (!key.empty()) return LoginResult{path == PlaybackPath::Helper
                ? NetworkLogin(key, kBilibiliRoute) : PollBilibiliLogin(key, kBilibiliRoute), path};
            const auto start = [](PlaybackPath route, bool* connectionFailed) {
                return route == PlaybackPath::Helper ? NetworkLogin({}, kBilibiliRoute, connectionFailed)
                    : StartBilibiliLogin(kBilibiliRoute, connectionFailed);
            };
            bool connectionFailed = false;
            auto result = start(path, &connectionFailed);
            if (!connectionFailed) return LoginResult{std::move(result), path};
            const auto alternate = Alternate(path);
            LogDiagnostic(NexusLogLevel::Info, "bilibili operation=login-qr stage=route-fallback from=%s to=%s",
                PlaybackPathName(path), PlaybackPathName(alternate));
            return LoginResult{start(alternate, nullptr), alternate};
        });
    } catch (...) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login stage=schedule-exception");
        loginStatus = BilibiliLoginState::Error;
    }
}

void UpdateBilibiliLogin()
{
    const auto now = GetTickCount64();
    if (!qrKey.empty() && now >= loginDeadline && !loginRequest.valid()) {
        ClearBilibiliLogin();
        loginStatus = BilibiliLoginState::Expired;
        return;
    }
    if (loginRequest.valid()) {
        if (loginRequest.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
        LoginResult completed;
        try { completed = loginRequest.get(); }
        catch (...) {
            if (!loginAbandoned) LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login stage=request-exception");
        }
        if (std::exchange(loginAbandoned, false)) {
            if (std::exchange(loginRestartRequested, false)) RequestBilibiliLogin();
            return;
        }
        auto& result = completed.login;
        loginStatus = result.state;
        if (!result.key.empty()) {
            loginQr = EncodeLoginQr(result.link);
            if (!loginQr) {
                LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login-qr stage=encode");
                loginStatus = BilibiliLoginState::Error;
                return;
            }
            qrKey = std::move(result.key);
            loginPath = completed.path;
            loginDeadline = now + 180000;
            LogDiagnostic(NexusLogLevel::Info, "bilibili operation=login-qr stage=ready path=%s", PlaybackPathName(loginPath));
        }
        if (result.state == BilibiliLoginState::Waiting || result.state == BilibiliLoginState::Scanned) {
            nextLoginPoll = now + 2000;
        } else {
            qrKey.clear();
            loginQr.reset();
            biliCookie = std::move(result.cookie);
            biliAccount = std::move(result.account);
            if (result.state == BilibiliLoginState::SignedIn)
                LogDiagnostic(NexusLogLevel::Info, "bilibili operation=login stage=signed-in");
            if (result.state == BilibiliLoginState::SignedIn && (previewRequest || previewHttpStatus == 412))
                ReloadRemoteQuality(preferredHeight);
        }
    } else if (!qrKey.empty() && now >= nextLoginPoll) {
        RequestBilibiliLogin();
        if (!loginRequest.valid()) {
            qrKey.clear();
            loginQr.reset();
        }
    }
}

bool DrawBilibiliLogin()
{
    ImGui::TextUnformatted("B 站账号");
    if (!biliCookie.empty()) {
        Text(biliAccount.nickname);
        MutedText("UID " + std::to_string(biliAccount.uid));
        MutedText("登录在本次插件运行有效。");
        if (Action("退出 B 站登录")) {
            ClearBilibiliLogin();
            if (previewRequest) ReloadRemoteQuality(preferredHeight);
        }
        return false;
    }
    const bool loginPending = (loginRequest.valid() && !loginAbandoned) || loginRestartRequested;
    if (loginQr) {
        constexpr int quietZone = 4;
        constexpr int modules = LoginQr::size + 2 * quietZone;
        const float scale = std::clamp(std::floor(ImGui::GetContentRegionAvail().x / modules), 1.0f, 4.0f);
        const auto pos = ImGui::GetCursorScreenPos();
        auto& draw = *ImGui::GetWindowDrawList();
        draw.AddRectFilled(pos, {pos.x + modules * scale, pos.y + modules * scale}, IM_COL32_WHITE);
        for (int y = 0; y < LoginQr::size; ++y) for (int x = 0; x < LoginQr::size; ++x) {
            if (!loginQr->dark[static_cast<size_t>(y * LoginQr::size + x)]) continue;
            const ImVec2 at{pos.x + (x + quietZone) * scale, pos.y + (y + quietZone) * scale};
            draw.AddRectFilled(at, {at.x + scale, at.y + scale}, IM_COL32_BLACK);
        }
        ImGui::Dummy({modules * scale, modules * scale});
        MutedText(loginStatus == BilibiliLoginState::Scanned ? "已扫码，请在哔哩哔哩 App 中确认。" : "请用哔哩哔哩 App 扫码。");
    } else if (loginPending) {
        MutedText("正在请求登录二维码…");
    }
    if (loginQr || loginPending) {
        if (!Action("取消登录")) return false;
        ClearBilibiliLogin();
        return true;
    }
    if (loginStatus == BilibiliLoginState::Expired) MutedText("二维码已过期，请重新扫码。");
    else if (loginStatus == BilibiliLoginState::Error) MutedText("暂时无法登录，请重试。");
    if (!loginRequest.valid() && Action("扫码登录 B 站", true)) RequestBilibiliLogin();
    return false;
}

void DrawAccountShortcut()
{
    const bool signedIn = !biliCookie.empty();
    if (Action(signedIn ? "B 站账号" : "登录 B 站")) {
        ImGui::OpenPopup("##bilibili-account");
        if (!signedIn && !loginQr) {
            if (!loginRequest.valid()) RequestBilibiliLogin();
            else if (loginAbandoned) loginRestartRequested = true;
        }
    }
    if (signedIn) {
        const auto uid = "UID " + std::to_string(biliAccount.uid);
        FitOnLine(ImGui::CalcTextSize(uid.c_str()).x);
        ImGui::AlignTextToFramePadding();
        MutedText(uid);
    }
    if (ImGui::IsPopupOpen("##bilibili-account"))
        ImGui::SetNextWindowSize({std::min(300.0f, std::max(100.0f, ImGui::GetIO().DisplaySize.x - 22.0f)), 0});
    if (ImGui::BeginPopup("##bilibili-account", MouseFlags())) {
        if (mousePassthrough || DrawBilibiliLogin()) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void DrawSettings()
{
    ImGui::TextUnformatted("播放显示");
    ImGui::SetNextItemWidth(std::max(1.0f, std::min(ImGui::GetContentRegionAvail().x, 360.0f)));
    ImGui::SliderInt("##opacity", &opacity, 20, 100, "不透明度 %d%%", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) SaveOpacity();
    if (settingsWriteFailed) MutedText("无法保存不透明度，当前调整仍然有效。");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextUnformatted("鼠标透传快捷键");
    if (mousePassthrough && Action("恢复宝典鼠标交互")) openRequested.store(true);
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    MutedText(previewHotkeyStatus.available ? "当前  " + MouseShortcutLabel() : "当前未设置可用的快捷键。");
    bool ctrl = (draftHotkey.modifiers & MOD_CONTROL) != 0;
    bool alt = (draftHotkey.modifiers & MOD_ALT) != 0;
    bool shift = (draftHotkey.modifiers & MOD_SHIFT) != 0;
    ImGui::Checkbox("Ctrl", &ctrl);
    ImGui::SameLine();
    ImGui::Checkbox("Alt", &alt);
    ImGui::SameLine();
    ImGui::Checkbox("Shift", &shift);
    draftHotkey.modifiers = (ctrl ? MOD_CONTROL : 0) | (alt ? MOD_ALT : 0) | (shift ? MOD_SHIFT : 0);
    const auto keyName = [](UINT key) {
        return key >= VK_F1 && key <= VK_F12 ? "F" + std::to_string(key - VK_F1 + 1)
            : std::string(1, static_cast<char>(key));
    };
    ImGui::SetNextItemWidth(108);
    if (ImGui::BeginCombo("##hotkey", keyName(draftHotkey.key).c_str())) {
        const auto option = [&](UINT key) {
            if (ImGui::Selectable(keyName(key).c_str(), draftHotkey.key == key)) draftHotkey.key = key;
        };
        for (UINT key = 'A'; key <= 'Z'; ++key) option(key);
        for (UINT key = '0'; key <= '9'; ++key) option(key);
        for (UINT key = VK_F1; key <= VK_F12; ++key) option(key);
        ImGui::EndCombo();
    }
    if (draftHotkey.modifiers) {
        FitOnLine("应用");
        if (Action("应用", true)) {
            requestedHotkey = draftHotkey;
            ++hotkeyRevision;
        }
    } else {
        MutedText("至少选择一个修饰键。");
    }
    if (previewHotkeyStatus.conflict) MutedText("无法使用所选组合键，请换一组键。");
#else
    MutedText("在 Nexus 的按键绑定中设置。默认 Alt+Shift+P。");
    ImGui::TextUnformatted(kMouseBind);
#endif
    ImGui::Spacing();
    ImGui::Separator();
    DrawBilibiliLogin();
}

std::string MouseShortcutLabel()
{
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    const auto key = previewHotkeyStatus.current;
    std::string label;
    if (key.modifiers & MOD_CONTROL) label += "Ctrl+";
    if (key.modifiers & MOD_ALT) label += "Alt+";
    if (key.modifiers & MOD_SHIFT) label += "Shift+";
    if (key.key >= VK_F1 && key.key <= VK_F12) label += "F" + std::to_string(key.key - VK_F1 + 1);
    else label += static_cast<char>(key.key);
    return label;
#else
    return "Nexus 中绑定的快捷键";
#endif
}

void DrawPage(ID3D11Device* device, bool freshlyVerified)
{
    if (mousePassthrough) {
        ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
        Text("鼠标透传已开启 · 按 " + MouseShortcutLabel() + " 恢复交互");
        ImGui::PopStyleColor();
        ImGui::Separator();
    }
    if (!fullscreen) {
        const auto room = ImGui::GetContentRegionAvail();
        const bool stacked = room.x < 415;
        const float sidebar = room.x >= 670 ? std::clamp(room.x * 0.30f, 222.0f, 292.0f) : room.x * 0.39f;
        DrawTree(stacked ? ImVec2{0, std::max(80.0f, room.y * 0.42f)} : ImVec2{sidebar, 0});
        if (!stacked) ImGui::SameLine();
    } else searchInput.Hide();
    DrawPlayer(device, freshlyVerified);
}

ImFont* PrepareFont(ComPtr<ID3D11Device>& device)
{
    if (!api->SwapChain || FAILED(static_cast<IDXGISwapChain*>(api->SwapChain)->GetDevice(IID_PPV_ARGS(&device))))
        return nullptr;
    return fonts.EnsureTexture(device.Get()) ? fonts.Font() : nullptr;
}

void RenderOptions()
{
    ComPtr<ID3D11Device> device;
    auto* font = PrepareFont(device);
    if (!font) {
        ImGui::TextWrapped("YaoZhu Guide needs the Windows Microsoft YaHei font and a Direct3D 11 device.");
        return;
    }
    const GuideStyle style(false);
    ImGui::PushFont(font);
    ImGui::PushID("YaoZhuGuideOptions");
    DrawSettings();
    ImGui::PopID();
    ImGui::PopFont();
}

void Render()
{
    DrainDiagnostics(api->Log);
    UpdateBilibiliLogin();
    if (openRequested.exchange(false)) {
        visible = true;
        focusRequested = true;
        mousePassthrough = false;
        mouseToggleRequested.store(false);
    }
    if (!visible) {
        searchInput.Hide();
        searchInput.Read(view.query);
        if (wasVisible) {
            transport->Cancel();
            view.detailRequest.reset();
            wasVisible = false;
            fullscreen = mousePassthrough = false;
            previewLoadPending = false;
            const auto resume = view.detail ? CurrentPlaybackResume() : std::nullopt;
            StopPreview();
            previewResume = resume;
        }
        mouseToggleRequested.store(false);
        return;
    }
    if (mouseToggleRequested.exchange(false)) mousePassthrough = !mousePassthrough;
    if (!wasVisible) {
        wasVisible = true;
        if (view.detail) previewLoadPending = !view.detail->parts.empty();
        else if (!view.slug.empty() && view.detailStatus == 0)
            view.detailRequest = Request(*transport, Page::Detail, view.category, view.slug, false);
#ifdef YAOZHU_INTERACTIVE_PREVIEW
        if (remoteSample) {
            SelectVideo(kSampleCategory, kSampleSlug);
            revealSample = true;
        }
#endif
    }
    const bool freshlyVerified = AcceptDetail();
    ComPtr<ID3D11Device> device;
    auto* font = PrepareFont(device);
    if (font) ImGui::PushFont(font);
    const GuideStyle style;
    const auto display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({920, 600}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({std::min(300.0f, display.x), std::min(220.0f, display.y)}, display);
    ImGuiWindowFlags flags = MouseFlags();
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(display);
    flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
#endif
    if (std::exchange(focusRequested, false)) ImGui::SetNextWindowFocus();
    const auto* window = font ? kWindow : "YaoZhu Guide###YaoZhuGuide";
    if (ImGui::Begin(window, &visible, flags)) {
        if (font) DrawPage(device.Get(), freshlyVerified);
        else {
            searchInput.Hide();
            ImGui::TextWrapped("The YaoZhu Guide needs the Windows Microsoft YaHei font and a Direct3D 11 device.");
        }
    } else searchInput.Hide();
    ImGui::End();
    if (font) ImGui::PopFont();
}

void HandleShortcut(const char* identifier, bool released)
{
    if (released || !identifier) return;
    if (std::strcmp(identifier, kKeybind) == 0) openRequested.store(true);
    else if (std::strcmp(identifier, kMouseBind) == 0) mouseToggleRequested.store(true);
}

void Load(AddonAPI_t* host)
{
    if (api || !host || !host->ImguiContext || !host->ImguiMalloc || !host->ImguiFree
        || !host->GUI_Register || !host->GUI_Deregister) return;
    try {
        transport = std::make_unique<atlas_browser::MediaTransport>();
        ImGui::SetAllocatorFunctions(reinterpret_cast<void* (*)(size_t, void*)>(host->ImguiMalloc),
            reinterpret_cast<void (*)(void*, void*)>(host->ImguiFree));
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(host->ImguiContext));
        fonts.Build();
        LoadSettings(*host);
        const auto resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_YAOZHU_CATALOG), RT_RCDATA);
        const auto bytes = resource ? static_cast<const char*>(LockResource(LoadResource(module, resource))) : nullptr;
        const auto path = settingsFile.empty() ? std::filesystem::path{} : settingsFile.parent_path() / L"catalog-v1.json";
        offlineCatalog.Start(path, bytes ? std::string_view(bytes, SizeofResource(module, resource)) : std::string_view{});
    } catch (...) {
        fonts.Reset();
        transport.reset();
        ImGui::SetCurrentContext(nullptr);
        return;
    }
    api = host;
    if (host->SwapChain) {
        DXGI_SWAP_CHAIN_DESC swap{};
        if (SUCCEEDED(static_cast<IDXGISwapChain*>(host->SwapChain)->GetDesc(&swap)))
            searchInput.Attach(swap.OutputWindow, module);
    }
    try { PrepareNetworkHost(settingsFile.parent_path(), module); }
    catch (...) { LogDiagnostic(NexusLogLevel::Warning, "network-helper stage=schedule-failed"); }
    LogDiagnostic(NexusLogLevel::Info, "native guide loaded (playback diagnostics enabled, anonymous max=480p)");
    DrainDiagnostics(api->Log);
    api->GUI_Register(NexusRenderType::Render, Render);
    api->GUI_Register(NexusRenderType::OptionsRender, RenderOptions);
    if (api->InputBinds_RegisterWithString && api->InputBinds_Deregister) {
        api->InputBinds_RegisterWithString(kKeybind, HandleShortcut, "(null)");
        api->InputBinds_RegisterWithString(kMouseBind, HandleShortcut, kMouseChord);
        bindsRegistered = true;
    }
    if (bindsRegistered && api->QuickAccess_Add && api->QuickAccess_Remove) {
        const bool hasIcon = api->Textures_GetOrCreateFromResource
            && FindResourceW(module, MAKEINTRESOURCEW(IDR_YAOZHU_ICON), L"PNG");
        if (hasIcon) api->Textures_GetOrCreateFromResource(kIcon, IDR_YAOZHU_ICON, module);
        const auto* icon = hasIcon ? kIcon : "ICON_NEXUS";
        api->QuickAccess_Add(kShortcut, icon, icon, kKeybind, "小夭竺宝典");
        shortcutRegistered = true;
    }
}

void Unload()
{
    if (!api) return;
    SaveOpacity();
    if (shortcutRegistered) api->QuickAccess_Remove(kShortcut);
    if (bindsRegistered) {
        api->InputBinds_Deregister(kKeybind);
        api->InputBinds_Deregister(kMouseBind);
    }
    api->GUI_Deregister(Render);
    api->GUI_Deregister(RenderOptions);
    searchInput.Stop();
    StopPreview();
    if (previewOpening.valid()) {
        try { previewOpening.get(); } catch (...) {}
    }
    if (playbackClosing.valid()) {
        try { playbackClosing.get(); } catch (...) {}
    }
    ClearBilibiliLogin();
    if (loginRequest.valid()) {
        try { loginRequest.get(); } catch (...) {}
    }
    loginAbandoned = false;
    loginPath = preferredPlaybackPath = PlaybackPath::Direct;
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    remoteSample.reset();
    revealSample = false;
    previewHotkeyStatus = {};
    draftHotkey = requestedHotkey = {};
    hotkeyRevision = 0;
#endif
    previewVolume = lastAudibleVolume = 50;
    preferredHeight = 0;
    previewLoadPending = false;
    transport.reset();
    offlineCatalog.Stop();
    StopNetworkHost();
    DrainDiagnostics(api->Log);
    fonts.Reset();
    view = {};
    visible = wasVisible = focusRequested = shortcutRegistered = bindsRegistered = false;
    fullscreen = mousePassthrough = false;
    opacity = savedOpacity = 100;
    settingsFile.clear();
    settingsWriteFailed = false;
    openRequested.store(false);
    mouseToggleRequested.store(false);
    ImGui::SetCurrentContext(nullptr);
    api = nullptr;
}

}

#ifdef YAOZHU_INTERACTIVE_PREVIEW
extern "C" __declspec(dllexport) void GuidePreviewWindowOptions(PreviewOptions* options, const PreviewHotkeyStatus* status)
{
    previewHotkeyStatus = *status;
    *options = {mousePassthrough, opacity, requestedHotkey, hotkeyRevision};
}

extern "C" __declspec(dllexport) void SetGuidePreviewMedia(const wchar_t* path)
{
    previewMedia = path ? path : L"";
}

extern "C" __declspec(dllexport) bool SetGuideRemoteSample(const wchar_t* video, const wchar_t* audio,
    uint64_t durationMs, unsigned height)
{
    if (!video || !audio || api) return false;
    RemoteTracks tracks{video, audio, durationMs, height};
    if (!ValidRemoteTracks(tracks)) return false;
    remoteSample = std::move(tracks);
    return true;
}
#endif

extern "C" __declspec(dllexport) AddonDefinition_t* GetAddonDef()
{
#ifdef YAOZHU_INTERACTIVE_PREVIEW
    constexpr auto name = "小夭竺宝典（预览）";
    constexpr auto provider = UP_None;
    constexpr const char* updateLink = nullptr;
#else
    constexpr auto name = "小夭竺宝典";
    constexpr auto provider = UP_GitHub;
    constexpr auto updateLink = "https://github.com/bruceli0305/YaoZhuGuide";
#endif
    static AddonDefinition_t definition{0xEA4022D7u, 6, name,
        {2, 0, 3, 0}, "gw2.org.cn", "【激战2的小夭竺】视频攻略大全",
        Load, Unload, AF_None, provider, updateLink};
    return &definition;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) module = instance;
    return TRUE;
}
