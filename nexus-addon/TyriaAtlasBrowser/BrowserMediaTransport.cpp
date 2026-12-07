#include "BrowserMediaTransport.h"
#include <Windows.h>
#include <winhttp.h>
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <limits>

namespace atlas_browser
{
namespace
{
struct HttpHandle
{
    HINTERNET value = nullptr;
    ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};

bool Number(const std::wstring& text, uint64_t& value)
{
    if (text.empty() || text.size() > 16) return false;
    value = 0;
    for (const wchar_t digit : text)
    {
        if (digit < L'0' || digit > L'9') return false;
        value = value * 10 + (digit - L'0');
    }
    return value <= 9007199254740991ULL;
}
}

struct MediaTransport::HttpSessions
{
    HttpHandle direct, automatic;
};

bool IsPlaybackMediaUrl(const std::wstring& uri)
{
    if (uri.size() > 8192 || uri.find_first_of(L"\r\n\\#") != std::wstring::npos) return false;
    URL_COMPONENTS parts{sizeof(parts)};
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(uri.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS
        || parts.nPort != INTERNET_DEFAULT_HTTPS_PORT || parts.dwUserNameLength || parts.dwPasswordLength) return false;
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::transform(host.begin(), host.end(), host.begin(), towlower);
    constexpr wchar_t suffix[] = L".bilivideo.com";
    return host.size() > std::size(suffix) - 1 && host.ends_with(suffix);
}

bool ParseMediaRange(const std::wstring& header, uint64_t& start, uint64_t& end)
{
    if (!header.starts_with(L"bytes=")) return false;
    const size_t dash = header.find(L'-', 6);
    if (dash == std::wstring::npos || !Number(header.substr(6, dash - 6), start)) return false;
    uint64_t requested = 0;
    if (dash + 1 == header.size()) requested = 9007199254740991ULL;
    else if (!Number(header.substr(dash + 1), requested)) return false;
    if (requested < start || start > 9007199253692415ULL) return false;
    end = std::min(start + 1024 * 1024 - 1, requested);
    return true;
}

std::wstring CatalogApiUrl(const std::wstring& path)
{
    constexpr wchar_t base[] = L"https://v2.gw2.org.cn/api/internal/content/guides";
    if (path == L"/catalog") return std::wstring(base) + L"?topic=bilibili";
    if (!path.starts_with(L"/catalog/")) return {};
    const auto parts = path.substr(9);
    const auto slash = parts.find(L'/');
    const auto category = parts.substr(0, slash);
    const std::wstring prefix = L"bilibili-1846648930-c-";
    if (!category.starts_with(prefix) || category.size() <= prefix.size() || category.size() > prefix.size() + 20) return {};
    for (size_t i = prefix.size(); i < category.size(); ++i) if (category[i] < L'0' || category[i] > L'9') return {};
    if (slash == std::wstring::npos) return std::wstring(base) + L"?category=" + category;
    const auto slug = parts.substr(slash + 1);
    if (!slug.starts_with(L"bilibili-bv") || slug.size() != 21) return {};
    for (const auto ch : slug) if (!((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'-')) return {};
    return std::wstring(base) + L"/" + category + L"/" + slug;
}

MediaTransport::MediaTransport(MediaRoute mediaRoute, MediaFetcher fetchMedia)
    : m_mediaRoute(mediaRoute), m_fetchMedia(fetchMedia)
{
    try { for (int index = 0; index < 2; ++index) m_workers.emplace_back([this] { Run(); }); }
    catch (...) { Stop(); throw; }
}

MediaTransport::~MediaTransport() { Stop(); }

bool IsMediaConnectionError(unsigned error)
{
    return error == ERROR_WINHTTP_TIMEOUT || error == ERROR_WINHTTP_NAME_NOT_RESOLVED
        || error == ERROR_WINHTTP_CANNOT_CONNECT || error == ERROR_WINHTTP_CONNECTION_ERROR;
}

bool MediaTransport::Submit(const std::shared_ptr<MediaRead>& read)
{
    std::lock_guard lock(m_mutex);
    if (m_stop || m_queue.size() >= 6) return false;
    if (read->prefetch) m_queue.push_back(read);
    else m_queue.insert(std::ranges::find_if(m_queue, [](const auto& queued) { return queued->prefetch; }), read);
    m_ready.notify_one();
    return true;
}

void MediaTransport::Cancel()
{
    std::lock_guard lock(m_mutex);
    ++m_generation;
    for (auto& read : m_queue) {
        read->result.status = 410;
        read->complete = true;
        read->complete.notify_all();
    }
    m_queue.clear();
}

void MediaTransport::Stop()
{
    Cancel();
    { std::lock_guard lock(m_mutex); m_stop = true; }
    m_ready.notify_all();
    for (auto& worker : m_workers) if (worker.joinable()) worker.join();
    m_workers.clear();
}

void MediaTransport::Run()
{
    HttpSessions sessions;
    while (true)
    {
        std::shared_ptr<MediaRead> read;
        {
            std::unique_lock lock(m_mutex);
            m_ready.wait(lock, [this] { return m_stop || !m_queue.empty(); });
            if (m_stop) return;
            read = m_queue.front();
            m_queue.pop_front();
        }
        try {
            if (!read->catalog && m_fetchMedia && read->generation == Generation()) {
                read->result = m_fetchMedia(*read, m_mediaRoute);
                if (read->generation != Generation()) {
                    read->result = {};
                    read->result.failure = "cancelled";
                }
            } else read->result = Fetch(*read, sessions);
            if (read->project && read->result.status == 200 && read->generation == Generation()) {
                read->project(*read);
            }
        }
        catch (...) { read->result = {}; read->result.failure = "exception"; }
        if (!read->catalog && !read->prefetch && read->generation == Generation() && read->result.connectionFailed)
            m_connectionFailed = true;
        read->complete = true;
        read->complete.notify_all();
    }
}

MediaBytes MediaTransport::Fetch(const MediaRead& read, HttpSessions& sessions)
{
    MediaBytes result;
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::seconds(15);
    const auto elapsed = [&] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    };
    const auto failure = [&](const char* stage, unsigned error = 0) {
        result.failure = stage;
        result.nativeError = error;
        result.connectionFailed = IsMediaConnectionError(error) || std::string_view(stage) == "deadline";
        result.elapsedMs = elapsed();
        result.bytes.clear();
        return result;
    };
    const auto cancelled = [&] { return read.generation != Generation() || std::chrono::steady_clock::now() > deadline; };
    const auto catalogPath = read.url.starts_with(L"https://v2.gw2.org.cn/api/internal/content/guides")
        ? read.url.substr(std::wstring(L"https://v2.gw2.org.cn/api/internal/content/guides").size()) : L"invalid";
    const bool allowedCatalog = read.url == CatalogApiUrl(L"/catalog")
        || (catalogPath.starts_with(L"?category=") && read.url == CatalogApiUrl(L"/catalog/" + catalogPath.substr(10)))
        || (catalogPath.starts_with(L"/") && read.url == CatalogApiUrl(L"/catalog" + catalogPath));
    if (cancelled()) return failure("cancelled");
    if (read.catalog ? !allowedCatalog : !IsPlaybackMediaUrl(read.url)) return failure("url-policy");
    URL_COMPONENTS parts{sizeof(parts)};
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(read.url.c_str(), 0, 0, &parts)) return failure("parse-url", GetLastError());
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    const bool direct = !read.catalog && m_mediaRoute == MediaRoute::Direct;
    auto& session = direct ? sessions.direct : sessions.automatic;
    if (!session.value) {
        session.value = WinHttpOpen(L"YaoZhuGuide/2.0", direct ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            nullptr, nullptr, 0);
        if (!session.value) return failure("open-session", GetLastError());
        if (!WinHttpSetTimeouts(session.value, 3000, 3000, 5000, 5000)) {
            const auto error = GetLastError();
            WinHttpCloseHandle(session.value);
            session.value = nullptr;
            return failure("set-timeouts", error);
        }
    }
    HttpHandle connection{WinHttpConnect(session.value, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.value) return failure("connect", GetLastError());
    HttpHandle request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr, read.referer.c_str(), WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request.value) return failure("open-request", GetLastError());
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) return failure("set-options", GetLastError());
    const std::wstring headers = read.catalog ? L"Accept: application/json\r\nCache-Control: no-cache\r\n"
        : L"Range: bytes=" + std::to_wstring(read.start) + L"-" + std::to_wstring(read.end) + L"\r\n";
    if (cancelled()) return failure(read.generation != Generation() ? "cancelled" : "deadline");
    if (!WinHttpSendRequest(request.value, headers.c_str(), static_cast<DWORD>(headers.size()), nullptr, 0, 0, 0)) return failure("send", GetLastError());
    if (cancelled()) return failure(read.generation != Generation() ? "cancelled" : "deadline");
    if (!WinHttpReceiveResponse(request.value, nullptr)) return failure("receive-headers", GetLastError());
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr)) return failure("status-header", GetLastError());
    result.upstreamStatus = status;
    if (read.catalog)
    {
        if (status != 200) { result.status = status == 404 ? 404 : 502; return failure("http-status"); }
        wchar_t contentType[128]{};
        size = sizeof(contentType);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_CONTENT_TYPE, nullptr, contentType, &size, nullptr)
            || !std::wstring(contentType).starts_with(L"application/json")) return failure("content-type");
        char buffer[8192];
        DWORD received = 0;
        while (!cancelled())
        {
            if (!WinHttpReadData(request.value, buffer, sizeof(buffer), &received)) return failure("read-body", GetLastError());
            if (!received) { result.status = 200; return result; }
            if (result.bytes.size() + received > 2 * 1024 * 1024) return failure("body-limit");
            result.bytes.insert(result.bytes.end(), buffer, buffer + received);
        }
        return failure(read.generation != Generation() ? "cancelled" : "deadline");
    }
    if (status != 206) { result.status = status == 403 || status == 401 ? 403 : 502; return failure("http-status"); }
    wchar_t contentRange[128]{};
    size = sizeof(contentRange);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_CONTENT_RANGE, nullptr, contentRange, &size, nullptr)) return failure("range-header", GetLastError());
    result.contentRange = contentRange;
    const auto dash = result.contentRange.find(L'-'), slash = result.contentRange.find(L'/');
    uint64_t actualStart = 0, actualEnd = 0, total = 0;
    if (!result.contentRange.starts_with(L"bytes ") || dash == std::wstring::npos || slash == std::wstring::npos || slash <= dash
        || !Number(result.contentRange.substr(6, dash - 6), actualStart)
        || !Number(result.contentRange.substr(dash + 1, slash - dash - 1), actualEnd)
        || !Number(result.contentRange.substr(slash + 1), total)
        || actualStart != read.start || actualEnd < actualStart || actualEnd > read.end || actualEnd >= total) return failure("range-validation");
    const size_t expected = static_cast<size_t>(actualEnd - actualStart + 1);
    if (expected > 1024 * 1024) return failure("body-limit");
    result.bytes.resize(expected);
    size_t offset = 0;
    while (offset < expected && !cancelled())
    {
        DWORD received = 0;
        if (!WinHttpReadData(request.value, result.bytes.data() + offset, static_cast<DWORD>(expected - offset), &received)) return failure("read-body", GetLastError());
        if (!received) return failure("truncated-body");
        offset += received;
        result.transferred = offset;
    }
    if (cancelled()) return failure(read.generation != Generation() ? "cancelled" : "deadline");
    if (offset != expected) return failure("truncated-body");
    result.status = 206;
    result.totalLength = total;
    result.elapsedMs = elapsed();
    return result;
}
}
