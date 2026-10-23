#include "BrowserInternal.h"
#include "BrowserPlayback.h"
#include "BrowserMediaTransport.h"
#include <winhttp.h>
#include <chrono>
#include <limits>

namespace atlas_browser
{
namespace
{
struct HttpHandle
{
    HINTERNET value;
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

MediaTransport::MediaTransport()
{
    try { for (int index = 0; index < 2; ++index) m_workers.emplace_back([this] { Run(); }); }
    catch (...) { Stop(); throw; }
}

MediaTransport::~MediaTransport() { Stop(); }

bool MediaTransport::Submit(const std::shared_ptr<MediaRead>& read)
{
    std::lock_guard lock(m_mutex);
    if (m_stop || m_queue.size() >= 6) return false;
    m_queue.push_back(read);
    m_ready.notify_one();
    return true;
}

void MediaTransport::Cancel()
{
    std::lock_guard lock(m_mutex);
    ++m_generation;
    for (auto& read : m_queue) { read->result.status = 410; read->complete = true; }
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
        try { read->result = Fetch(*read); }
        catch (...) { read->result = {}; }
        read->complete = true;
    }
}

MediaBytes MediaTransport::Fetch(const MediaRead& read)
{
    MediaBytes result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    const auto cancelled = [&] { return read.generation != Generation() || std::chrono::steady_clock::now() > deadline; };
    if (cancelled() || !IsPlaybackMediaUrl(read.url)) return result;
    URL_COMPONENTS parts{sizeof(parts)};
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(read.url.c_str(), 0, 0, &parts)) return result;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    HttpHandle session{WinHttpOpen(L"YaoZhuGuide/1.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session.value) return result;
    WinHttpSetTimeouts(session.value, 3000, 3000, 5000, 5000);
    HttpHandle connection{WinHttpConnect(session.value, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.value) return result;
    HttpHandle request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr, read.referer.c_str(), WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request.value) return result;
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) return result;
    const std::wstring headers = L"Range: bytes=" + std::to_wstring(read.start) + L"-" + std::to_wstring(read.end) + L"\r\n";
    if (cancelled() || !WinHttpSendRequest(request.value, headers.c_str(), static_cast<DWORD>(headers.size()), nullptr, 0, 0, 0)
        || cancelled() || !WinHttpReceiveResponse(request.value, nullptr)) return result;
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr)) return result;
    if (status != 206) { result.status = status == 403 || status == 401 ? 403 : 502; return result; }
    wchar_t contentRange[128]{};
    size = sizeof(contentRange);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_CONTENT_RANGE, nullptr, contentRange, &size, nullptr)) return result;
    result.contentRange = contentRange;
    const auto dash = result.contentRange.find(L'-'), slash = result.contentRange.find(L'/');
    uint64_t actualStart = 0, actualEnd = 0, total = 0;
    if (!result.contentRange.starts_with(L"bytes ") || dash == std::wstring::npos || slash == std::wstring::npos || slash <= dash
        || !Number(result.contentRange.substr(6, dash - 6), actualStart)
        || !Number(result.contentRange.substr(dash + 1, slash - dash - 1), actualEnd)
        || !Number(result.contentRange.substr(slash + 1), total)
        || actualStart != read.start || actualEnd < actualStart || actualEnd > read.end || actualEnd >= total) return {};
    const size_t expected = static_cast<size_t>(actualEnd - actualStart + 1);
    if (expected > 1024 * 1024) return {};
    result.bytes.resize(expected);
    size_t offset = 0;
    while (offset < expected && !cancelled())
    {
        DWORD received = 0;
        if (!WinHttpReadData(request.value, result.bytes.data() + offset, static_cast<DWORD>(expected - offset), &received) || !received) return {};
        offset += received;
    }
    if (cancelled() || offset != expected) return {};
    result.status = 206;
    return result;
}
}
