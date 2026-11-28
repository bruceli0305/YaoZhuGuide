#include "OfflineCatalog.h"
#include "Diagnostics.h"
#include <Windows.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <stdexcept>

namespace yaozhu {
namespace {

using namespace winrt::Windows::Data::Json;
using namespace std::chrono_literals;
constexpr auto kRefreshInterval = 5min;
constexpr auto kFullInterval = 6h;
constexpr uintmax_t kMaxFile = 8 * 1024 * 1024;

int64_t Now()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

CatalogSnapshot ParseSnapshot(std::string_view json)
{
    const auto root = JsonObject::Parse(winrt::to_hstring(json));
    if (root.GetNamedNumber(L"version") != 1) throw std::invalid_argument("Unknown catalog version");
    CatalogSnapshot result;
    const auto checkedAt = root.GetNamedNumber(L"checkedAt", 0);
    if (checkedAt > 0 && checkedAt <= static_cast<double>(Now())) result.checkedAt = static_cast<int64_t>(checkedAt);
    result.collections = ParseCatalog(Page::Collections, json).rows;
    const auto categories = root.GetNamedArray(L"categories");
    if (categories.Size() != result.collections.size()) throw std::invalid_argument("Invalid cached collections");
    for (unsigned i = 0; i < categories.Size(); ++i) {
        const auto& category = result.collections[i].id;
        const auto entry = categories.GetObjectAt(i);
        const auto rows = entry.GetNamedArray(L"entries", nullptr);
        if (rows) {
            auto videos = ParseCatalog(Page::Videos, winrt::to_string(entry.Stringify()), category).rows;
            if (videos.size() != rows.Size() || !result.videos.try_emplace(category, std::move(videos)).second)
                throw std::invalid_argument("Invalid cached videos");
        }
    }
    return result;
}

std::optional<CatalogSnapshot> ReadSnapshot(const std::filesystem::path& path)
{
    if (path.empty()) return {};
    try {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error || !size || size > kMaxFile) return {};
        std::ifstream file(path, std::ios::binary);
        std::string json(static_cast<size_t>(size), '\0');
        if (file.read(json.data(), static_cast<std::streamsize>(json.size()))) return ParseSnapshot(json);
    } catch (...) {
        LogDiagnostic(NexusLogLevel::Warning, "catalog cache stage=invalid-file");
    }
    return {};
}

void WriteSnapshot(const std::filesystem::path& path, const CatalogSnapshot& snapshot)
{
    if (path.empty()) return;
    JsonObject root;
    root.SetNamedValue(L"version", JsonValue::CreateNumberValue(1));
    root.SetNamedValue(L"checkedAt", JsonValue::CreateNumberValue(static_cast<double>(snapshot.checkedAt)));
    JsonArray categories;
    for (const auto& category : snapshot.collections) {
        const auto id = JsonValue::CreateStringValue(winrt::to_hstring(category.id));
        JsonObject entry;
        entry.SetNamedValue(L"category", id);
        entry.SetNamedValue(L"title", JsonValue::CreateStringValue(winrt::to_hstring(category.title)));
        entry.SetNamedValue(L"count", JsonValue::CreateNumberValue(category.count));
        if (const auto branch = snapshot.videos.find(category.id); branch != snapshot.videos.end()) {
            JsonArray videos;
            for (const auto& video : branch->second) {
                JsonObject row;
                row.SetNamedValue(L"category", id);
                row.SetNamedValue(L"slug", JsonValue::CreateStringValue(winrt::to_hstring(video.id)));
                row.SetNamedValue(L"title", JsonValue::CreateStringValue(winrt::to_hstring(video.title)));
                videos.Append(row);
            }
            entry.SetNamedValue(L"entries", videos);
        }
        categories.Append(entry);
    }
    root.SetNamedValue(L"categories", categories);
    const auto data = winrt::to_string(root.Stringify());
    if (data.size() > kMaxFile) throw std::length_error("Catalog cache too large");
    std::filesystem::create_directories(path.parent_path());
    auto temp = path;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    file << data << '\n';
    file.close();
    if (!file || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Catalog cache save failed");
    }
}

std::shared_ptr<CatalogRead> Fetch(atlas_browser::MediaTransport& transport, Page page, std::string_view category = {})
{
    auto read = Request(transport, page, category, {}, false);
    read->complete.wait(false);
    return read;
}

}

void OfflineCatalog::Start(std::filesystem::path cacheFile, std::string_view seed)
{
    loading_ = true;
    worker_ = std::jthread([this, path = std::move(cacheFile), seed](std::stop_token stop) {
        try {
            winrt::init_apartment();
            struct Apartment {
                ~Apartment()
                {
                    // This can be the final MTA thread between Nexus reloads.
                    winrt::clear_factory_cache();
                    winrt::uninit_apartment();
                }
            } apartment;
            Run(stop, path, seed);
        } catch (...) {
            LogDiagnostic(NexusLogLevel::Warning, "catalog cache stage=worker-error");
        }
        loading_ = false;
    });
}

void OfflineCatalog::Refresh()
{
    std::lock_guard lock(mutex_);
    refreshRequested_ = true;
    ready_.notify_one();
}

void OfflineCatalog::Stop()
{
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    snapshot_ = nullptr;
    refreshRequested_ = false;
}

void OfflineCatalog::Run(std::stop_token stop, const std::filesystem::path& path, std::string_view seed)
{
    auto loaded = ReadSnapshot(path);
    bool needsSave = !loaded.has_value();
    if (!loaded && !seed.empty()) {
        try { loaded = ParseSnapshot(seed); }
        catch (...) { LogDiagnostic(NexusLogLevel::Warning, "catalog cache stage=invalid-seed"); }
    }
    auto current = loaded ? std::move(*loaded) : CatalogSnapshot{};
    if (loaded) snapshot_ = std::make_shared<const CatalogSnapshot>(current);
    const auto save = [&] {
        if (!needsSave || !snapshot_.load() || stop.stop_requested()) return;
        try { WriteSnapshot(path, current); needsSave = false; }
        catch (...) { LogDiagnostic(NexusLogLevel::Warning, "catalog cache stage=write-failed"); }
    };
    save();
    atlas_browser::MediaTransport transport;
    std::stop_callback cancel(stop, [&transport] { transport.Cancel(); });
    auto nextFullAttempt = std::chrono::steady_clock::time_point::min();
    while (!stop.stop_requested()) {
        loading_ = true;
        const auto directory = Fetch(transport, Page::Collections);
        if (directory->result.status == 200 && !stop.stop_requested()) {
            const auto now = Now();
            const auto tick = std::chrono::steady_clock::now();
            const bool full = now - current.checkedAt >= std::chrono::duration_cast<std::chrono::seconds>(kFullInterval).count()
                && tick >= nextFullAttempt;
            if (full) nextFullAttempt = tick + 30min;
            CatalogSnapshot next{std::move(directory->data.rows), {}, current.checkedAt};
            bool complete = true;
            for (const auto& category : next.collections) {
                if (stop.stop_requested()) return;
                const auto old = current.videos.find(category.id);
                if (full || old == current.videos.end() || old->second.size() != category.count) {
                    const auto branch = Fetch(transport, Page::Videos, category.id);
                    if (branch->result.status == 200) {
                        next.videos.emplace(category.id, std::move(branch->data.rows));
                        continue;
                    }
                    if (branch->result.status == 404) continue;
                    complete = false;
                }
                if (old != current.videos.end()) next.videos.emplace(category.id, old->second);
            }
            if (stop.stop_requested()) return;
            if (full && complete) next.checkedAt = now;
            if (!snapshot_.load() || current.collections != next.collections || current.videos != next.videos) {
                snapshot_ = std::make_shared<const CatalogSnapshot>(next);
                needsSave = true;
            }
            needsSave |= current.checkedAt != next.checkedAt;
            current = std::move(next);
        } else if (!stop.stop_requested()) {
            LogDiagnostic(NexusLogLevel::Warning, "catalog cache stage=refresh-failed status=%u http=%u winhttp=%u",
                directory->result.status, directory->result.upstreamStatus, directory->result.nativeError);
        }
        save();
        loading_ = false;
        std::unique_lock lock(mutex_);
        ready_.wait_for(lock, stop, kRefreshInterval, [this] { return refreshRequested_; });
        refreshRequested_ = false;
    }
}

}
