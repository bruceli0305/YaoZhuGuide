#include <winsock2.h>
#include <ws2tcpip.h>
#include "Bilibili.h"
#include "Catalog.h"
#include "Diagnostics.h"
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <span>

namespace yaozhu {
namespace {

using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonArray;
using atlas_browser::IsPlaybackMediaUrl;
using atlas_browser::MediaRoute;
using atlas_browser::MediaRouteName;

constexpr wchar_t kBilibiliApi[] = L"api.bilibili.com";
constexpr wchar_t kPassport[] = L"passport.bilibili.com";
constexpr wchar_t kWebReferer[] = L"https://www.bilibili.com/";
constexpr int64_t kCreatorId = 1846648930;
constexpr double kMaxExactInteger = 9007199254740991.0;
constexpr std::array<std::wstring_view, 4> kCookieNames{L"SESSDATA", L"DedeUserID", L"DedeUserID__ckMd5", L"bili_jct"};

struct HttpHandle {
    HINTERNET value;
    ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};

bool IsAlphaNumeric(wchar_t ch)
{
    return (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z');
}

bool ValidKey(std::wstring_view key)
{
    return key.size() >= 20 && key.size() <= 100 && std::ranges::all_of(key, [](wchar_t ch) {
        return IsAlphaNumeric(ch) || ch == L'-' || ch == L'_';
    });
}

struct Cookies {
    std::array<std::wstring, kCookieNames.size()> values;

    void Set(std::wstring_view name, std::wstring_view value)
    {
        const auto target = std::ranges::find(kCookieNames, name);
        if (target == kCookieNames.end() || value.empty() || value.size() > 4096) return;
        if (!std::ranges::all_of(value, [](wchar_t ch) {
            return IsAlphaNumeric(ch) || std::wstring_view(L"%._,:~+=/-").find(ch) != std::wstring_view::npos;
        })) return;
        values[static_cast<size_t>(target - kCookieNames.begin())] = value;
    }

    std::wstring Header() const
    {
        if (values[0].empty()) return {};
        std::wstring result;
        for (size_t i = 0; i < values.size(); ++i) {
            if (values[i].empty()) continue;
            if (!result.empty()) result += L"; ";
            result += kCookieNames[i];
            result += L'=';
            result += values[i];
        }
        return result;
    }
};

void ReadCookies(HINTERNET request, Cookies& cookies)
{
    DWORD index = 0;
    for (unsigned count = 0; count < 16; ++count) {
        wchar_t buffer[4608]{};
        DWORD bytes = sizeof(buffer);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_SET_COOKIE, nullptr, buffer, &bytes, &index)) return;
        std::wstring_view pair(buffer);
        pair = pair.substr(0, pair.find(L';'));
        const auto equals = pair.find(L'=');
        if (equals != std::wstring_view::npos) cookies.Set(pair.substr(0, equals), pair.substr(equals + 1));
    }
}

std::span<const unsigned char> AddressBytes(const SOCKADDR_STORAGE& address)
{
    if (address.ss_family == AF_INET) {
        const auto& bytes = reinterpret_cast<const SOCKADDR_IN&>(address).sin_addr;
        return {reinterpret_cast<const unsigned char*>(&bytes), sizeof(bytes)};
    }
    if (address.ss_family == AF_INET6) {
        const auto& bytes = reinterpret_cast<const SOCKADDR_IN6&>(address).sin6_addr;
        return {reinterpret_cast<const unsigned char*>(&bytes), sizeof(bytes)};
    }
    return {};
}

const char* AddressKind(std::span<const unsigned char> bytes)
{
    if (bytes.size() == 4) return bytes.front() == 127 ? "ipv4-loopback" : "ipv4";
    if (bytes.size() == 16)
        return bytes.back() == 1 && std::ranges::all_of(bytes.first(15), [](unsigned char b) { return b == 0; })
            ? "ipv6-loopback" : "ipv6";
    return "unavailable";
}

uint32_t AddressTag(std::span<const unsigned char> bytes)
{
    uint32_t tag = bytes.empty() ? 0u : 2166136261u;
    for (const auto byte : bytes) tag = (tag ^ byte) * 16777619u;
    return tag;
}

bool IsPublicIpv4(std::span<const unsigned char> address)
{
    if (address.size() != 4) return false;
    const auto first = address[0], second = address[1], third = address[2];
    return first != 0 && first != 10 && first != 127 && first < 224
        && !(first == 100 && second >= 64 && second <= 127)
        && !(first == 169 && second == 254) && !(first == 172 && second >= 16 && second <= 31)
        && !(first == 192 && (second == 168 || (second == 0 && (third == 0 || third == 2))))
        && !(first == 198 && (second == 18 || second == 19 || (second == 51 && third == 100)))
        && !(first == 203 && second == 0 && third == 113);
}

std::wstring ResolveProbeAddress(uint32_t defaultPeerTag)
{
    WSADATA winsock{};
    const int initialized = WSAStartup(MAKEWORD(2, 2), &winsock);
    if (initialized != 0) {
        LogDiagnostic(NexusLogLevel::Warning, "dns stage=initialize error=%d", initialized);
        return {};
    }
    struct Winsock { ~Winsock() { WSACleanup(); } } cleanup;
    ADDRINFOEXW hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    OVERLAPPED query{};
    query.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!query.hEvent) {
        LogDiagnostic(NexusLogLevel::Warning, "dns stage=event win32=%lu", GetLastError());
        return {};
    }
    struct Event { HANDLE value; ~Event() { CloseHandle(value); } } event{query.hEvent};
    ADDRINFOEXW* results = nullptr;
    HANDLE cancel = nullptr;
    int status = GetAddrInfoExW(kBilibiliApi, L"443", NS_DNS, nullptr,
        &hints, &results, nullptr, &query, nullptr, &cancel);
    if (status == WSA_IO_PENDING) {
        if (WaitForSingleObject(event.value, 3000) != WAIT_OBJECT_0) {
            if (cancel) GetAddrInfoExCancel(&cancel);
            WaitForSingleObject(event.value, INFINITE);
        }
        status = GetAddrInfoExOverlappedResult(&query);
    }
    const std::unique_ptr<ADDRINFOEXW, decltype(&FreeAddrInfoExW)> addresses(results, FreeAddrInfoExW);
    if (status != 0) {
        LogDiagnostic(NexusLogLevel::Warning, "dns stage=resolve error=%d", status);
        return {};
    }
    std::wstring firstPublic, alternate;
    uint32_t firstPublicTag = 0, alternateTag = 0;
    unsigned count = 0;
    for (const auto* item = addresses.get(); item && count < 8; item = item->ai_next) {
        if (!item->ai_addr || item->ai_family != AF_INET || item->ai_addrlen < sizeof(SOCKADDR_IN)) continue;
        const auto& address = reinterpret_cast<const SOCKADDR_IN&>(*item->ai_addr).sin_addr;
        const std::span<const unsigned char> bytes{reinterpret_cast<const unsigned char*>(&address), sizeof(address)};
        const auto tag = AddressTag(bytes);
        const bool publicAddress = IsPublicIpv4(bytes);
        wchar_t text[INET_ADDRSTRLEN]{};
        if (publicAddress && InetNtopW(AF_INET, &address, text, ARRAYSIZE(text))) {
            if (firstPublic.empty()) {
                firstPublic = text;
                firstPublicTag = tag;
            }
            if (defaultPeerTag && tag != defaultPeerTag && alternate.empty()) {
                alternate = text;
                alternateTag = tag;
            }
        }
        LogDiagnostic(NexusLogLevel::Info, "dns stage=candidate index=%u peer_tag=%08x public=%d",
            ++count, tag, publicAddress);
    }
    if (firstPublic.empty()) LogDiagnostic(NexusLogLevel::Warning, "dns stage=no-public-ipv4");
    else LogDiagnostic(NexusLogLevel::Info, "dns stage=target peer_tag=%08x", alternate.empty() ? firstPublicTag : alternateTag);
    return alternate.empty() ? firstPublic : alternate;
}

std::optional<int> ReadRejectionCode(HINTERNET request) noexcept
{
    try {
        wchar_t type[96]{};
        DWORD size = sizeof(type);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_TYPE, nullptr, type, &size, nullptr)
            || !std::wstring_view(type).starts_with(L"application/json")) return {};
        char body[4096];
        DWORD length = 0;
        size = sizeof(length);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
            nullptr, &length, &size, nullptr) || length == 0 || length > sizeof(body)) return {};
        DWORD total = 0;
        while (total < length) {
            DWORD read = 0;
            if (!WinHttpReadData(request, body + total, length - total, &read) || !read) return {};
            total += read;
        }
        JsonObject value;
        if (!JsonObject::TryParse(winrt::to_hstring(std::string_view(body, total)), value)) return {};
        const auto code = value.GetNamedNumber(L"code", NAN);
        if (code >= -1000000 && code <= 1000000 && code == std::floor(code)) return static_cast<int>(code);
    } catch (...) {}
    return {};
}

uint32_t LogVideoConnection(HINTERNET request, const char* operation, MediaRoute route, DWORD status)
{
    WINHTTP_CONNECTION_INFO connection{};
    connection.cbSize = sizeof(connection);
    DWORD size = sizeof(connection);
    const bool available = WinHttpQueryOption(request, WINHTTP_OPTION_CONNECTION_INFO, &connection, &size) != FALSE;
    const auto local = available ? AddressBytes(connection.LocalAddress) : std::span<const unsigned char>{};
    const auto peer = available ? AddressBytes(connection.RemoteAddress) : std::span<const unsigned char>{};
    const auto tag = AddressTag(peer);
    wchar_t version[16]{};
    size = sizeof(version);
    const char* protocol = "unavailable";
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_VERSION, nullptr, version, &size, nullptr)) {
        const std::wstring_view value(version);
        if (value == L"HTTP/1.1") protocol = "1.1";
        else if (value == L"HTTP/2" || value == L"HTTP/2.0") protocol = "2";
        else if (value == L"HTTP/3" || value == L"HTTP/3.0") protocol = "3";
        else protocol = "other";
    }
    LogDiagnostic(NexusLogLevel::Info,
        "connection operation=%s route=%s http=%lu protocol=%s local=%s peer=%s peer_tag=%08x",
        operation, MediaRouteName(route), status, protocol, AddressKind(local), AddressKind(peer), tag);
    if (status == 412) {
        const auto code = ReadRejectionCode(request);
        if (code) LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=%s stage=rejected http=412 code=%d", operation, *code);
    }
    return tag;
}

struct DnsProbeOptions {
    wchar_t* address = nullptr;
    uint32_t* observedPeer = nullptr;
};

std::optional<JsonObject> Get(const char* operation, const wchar_t* host, const std::wstring& path, const std::wstring& referer,
    MediaRoute route, std::wstring_view cookie, Cookies* incoming, unsigned* failedHttpStatus,
    DnsProbeOptions probe = {}, bool* connectionFailed = nullptr)
{
    const auto started = GetTickCount64();
    DWORD status = 0;
    const auto fail = [&](const char* stage, DWORD error = 0) -> std::optional<JsonObject> {
        if (connectionFailed)
            *connectionFailed = atlas_browser::IsMediaConnectionError(error) || std::string_view(stage) == "deadline";
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=%s stage=%s route=%s http=%lu winhttp=%lu elapsed_ms=%llu",
            operation, stage, MediaRouteName(route), status, error, GetTickCount64() - started);
        return {};
    };
    const DWORD access = route == MediaRoute::Direct ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    const HttpHandle session{WinHttpOpen(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
        L"(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36", access, nullptr, nullptr, 0)};
    if (!session.value) return fail("open-session", GetLastError());
    if (!WinHttpSetTimeouts(session.value, 3000, 3000, 4000, 4000)) return fail("set-timeouts", GetLastError());
    const HttpHandle connection{WinHttpConnect(session.value, host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.value) return fail("connect", GetLastError());
    const HttpHandle request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr, referer.c_str(), nullptr,
        WINHTTP_FLAG_SECURE)};
    if (!request.value) return fail("open-request", GetLastError());
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)))
        return fail("set-options", GetLastError());
    if (probe.address && !WinHttpSetOption(request.value, WINHTTP_OPTION_RESOLUTION_HOSTNAME, probe.address,
        static_cast<DWORD>((std::wcslen(probe.address) + 1) * sizeof(wchar_t))))
        return fail("set-resolution", GetLastError());
    std::wstring headers = L"Accept: application/json\r\nCache-Control: no-cache\r\n";
    if (!cookie.empty() && host == kBilibiliApi) {
        headers += L"Cookie: ";
        headers += cookie;
        headers += L"\r\n";
    }
    if (!WinHttpSendRequest(request.value, headers.c_str(), static_cast<DWORD>(headers.size()), nullptr, 0, 0, 0))
        return fail("send", GetLastError());
    if (!WinHttpReceiveResponse(request.value, nullptr)) return fail("receive-headers", GetLastError());
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        nullptr, &status, &size, nullptr)) return fail("status-header", GetLastError());
    const std::string_view name(operation);
    if (name.starts_with("dns-") || name == "video-view" || (name == "play-url" && status == 412)) {
        const auto tag = LogVideoConnection(request.value, operation, route, status);
        if (probe.observedPeer) *probe.observedPeer = tag;
    }
    if (status != 200) {
        if (failedHttpStatus) *failedHttpStatus = status;
        return fail("http-status");
    }
    if (incoming) ReadCookies(request.value, *incoming);
    std::string body;
    const auto deadline = GetTickCount64() + 6000;
    while (GetTickCount64() < deadline) {
        char buffer[4096];
        DWORD read = 0;
        if (!WinHttpReadData(request.value, buffer, sizeof(buffer), &read)) return fail("read-body", GetLastError());
        if (body.size() + read > 1024 * 1024) return fail("body-limit");
        if (!read) {
            JsonObject value;
            if (JsonObject::TryParse(winrt::to_hstring(body), value)) return value;
            return fail("invalid-json");
        }
        body.append(buffer, read);
    }
    return fail("deadline");
}

std::wstring_view Query(std::wstring_view url, std::wstring_view name)
{
    const auto question = url.find(L'?');
    if (question == std::wstring_view::npos) return {};
    url.remove_prefix(question + 1);
    while (!url.empty()) {
        const auto end = url.find(L'&');
        const auto pair = url.substr(0, end);
        const auto equals = pair.find(L'=');
        if (equals != std::wstring_view::npos && pair.substr(0, equals) == name) return pair.substr(equals + 1);
        if (end == std::wstring_view::npos) return {};
        url.remove_prefix(end + 1);
    }
    return {};
}

std::wstring DecodeQuery(std::wstring_view text)
{
    if (text.size() > 8192) return {};
    const auto hex = [](wchar_t c) {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        return -1;
    };
    std::wstring output;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'%') {
            if (i + 2 >= text.size()) return {};
            const auto high = hex(text[i + 1]), low = hex(text[i + 2]);
            if (high < 0 || low < 0) return {};
            output += static_cast<wchar_t>(high * 16 + low);
            i += 2;
        } else output += text[i] == L'+' ? L' ' : text[i];
    }
    return output;
}

std::optional<JsonObject> Data(const char* operation, const wchar_t* host, const std::wstring& path, const std::wstring& referer,
    MediaRoute route, std::wstring_view cookie = {}, Cookies* incoming = nullptr, unsigned* failedHttpStatus = nullptr,
    bool* connectionFailed = nullptr)
{
    const auto result = Get(operation, host, path, referer, route, cookie, incoming, failedHttpStatus, {}, connectionFailed);
    if (!result) return {};
    const auto code = result->GetNamedNumber(L"code", -1);
    if (code != 0) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=%s stage=api-code http=200 code=%.0f", operation, code);
        return {};
    }
    const auto data = result->GetNamedObject(L"data", nullptr);
    if (!data) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=%s stage=missing-data", operation);
        return {};
    }
    return data;
}

std::wstring MediaUrl(const JsonObject& value)
{
    for (const auto* name : {L"baseUrl", L"base_url"}) {
        std::wstring url(value.GetNamedString(name, L""));
        if (url.size() <= 8192 && IsPlaybackMediaUrl(url)) return url;
    }
    return {};
}

}

BilibiliLogin StartBilibiliLogin(MediaRoute route, bool* connectionFailed)
{
    if (connectionFailed) *connectionFailed = false;
    const auto data = Data("login-qr", kPassport, L"/x/passport-login/web/qrcode/generate", kWebReferer, route, {}, nullptr,
        nullptr, connectionFailed);
    if (!data) return {};
    const auto key = data->GetNamedString(L"qrcode_key", L"");
    const auto url = data->GetNamedString(L"url", L"");
    const std::wstring_view link = url;
    if (!ValidKey(key) || link.size() > 271 || !std::ranges::all_of(link, [](wchar_t ch) { return ch >= 0x21 && ch <= 0x7e; })
        || !(link.starts_with(L"https://account.bilibili.com/h5/account-h5/auth/scan-web?")
            || link.starts_with(L"https://passport.bilibili.com/h5-app/passport/login/scan?"))
        || Query(link, L"qrcode_key") != std::wstring_view(key)) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login-qr stage=invalid-qr");
        return {};
    }
    return {BilibiliLoginState::Waiting, winrt::to_string(url), std::wstring(key), {}, {}};
}

BilibiliLogin PollBilibiliLogin(std::wstring_view key, MediaRoute route)
{
    if (!ValidKey(key)) return {};
    Cookies cookies;
    const auto data = Data("login-poll", kPassport, L"/x/passport-login/web/qrcode/poll?qrcode_key=" + std::wstring(key),
        kWebReferer, route, {}, &cookies);
    if (!data) return {};
    const auto code = data->GetNamedNumber(L"code", -1);
    if (code == 86101) return {BilibiliLoginState::Waiting, {}, {}, {}, {}};
    if (code == 86090) return {BilibiliLoginState::Scanned, {}, {}, {}, {}};
    if (code == 86038) return {BilibiliLoginState::Expired, {}, {}, {}, {}};
    if (code != 0) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login-poll stage=api-code code=%.0f", code);
        return {};
    }
    if (cookies.values[0].empty()) {
        const auto location = data->GetNamedString(L"url", L"");
        const std::wstring_view url = location;
        if (!(url.starts_with(L"https://passport.bilibili.com/") || url.starts_with(L"https://passport.biligame.com/"))) {
            LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login-poll stage=invalid-confirmation");
            return {};
        }
        for (const auto name : kCookieNames) cookies.Set(name, DecodeQuery(Query(url, name)));
    }
    auto cookie = cookies.Header();
    if (cookie.empty()) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login-poll stage=missing-session");
        return {};
    }
    const auto nav = Data("login-account", kBilibiliApi, L"/x/web-interface/nav", kWebReferer, route, cookie);
    if (!nav) return {};
    if (!nav->GetNamedBoolean(L"isLogin", false)) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=login-account stage=session-rejected");
        return {};
    }
    const auto uid = nav->GetNamedNumber(L"mid", 0);
    if (!(uid > 0 && uid <= kMaxExactInteger && uid == std::floor(uid))) return {};
    const auto name = nav->GetNamedString(L"uname", L"");
    auto size = std::min(name.size(), 100u);
    if (size && name[size - 1] >= 0xd800 && name[size - 1] <= 0xdbff) --size;
    std::wstring nickname(name.data(), size);
    for (auto& ch : nickname) if (ch < 0x20 || ch == 0x7f) ch = L' ';
    return {BilibiliLoginState::SignedIn, {}, {}, std::move(cookie), {static_cast<uint64_t>(uid), winrt::to_string(nickname)}};
}

bool ProbeBilibiliDns(std::wstring_view referenceAddress)
{
    constexpr char sample[] = "BV12NhC62EVk";
    std::wstring reference(referenceAddress);
    uint32_t referenceTag = 0;
    if (!reference.empty()) {
        IN_ADDR address{};
        const std::span<const unsigned char> bytes{reinterpret_cast<const unsigned char*>(&address), sizeof(address)};
        if (reference.size() >= INET_ADDRSTRLEN || reference.find_first_not_of(L"0123456789.") != std::wstring::npos
            || InetPtonW(AF_INET, reference.c_str(), &address) != 1 || !IsPublicIpv4(bytes)) {
            LogDiagnostic(NexusLogLevel::Warning, "dns stage=invalid-reference expected=public-ipv4");
            return false;
        }
        referenceTag = AddressTag(bytes);
    }
    atlas_browser::MediaTransport catalog;
    const auto guide = Request(catalog, Page::Detail, "bilibili-1846648930-c-9129286", "bilibili-bv12nhc62evk");
    guide->complete.wait(false);
    if (guide->result.status != 200 || !guide->data.detail || guide->data.detail->bvid != sample) {
        LogDiagnostic(NexusLogLevel::Warning, "dns stage=catalog status=%u", guide->result.status);
        return false;
    }
    LogDiagnostic(NexusLogLevel::Info, "dns stage=begin bvid=%s signed_in=0", sample);
    const auto referer = WatchUrl(sample, 1);
    const auto path = L"/x/web-interface/view?bvid=" + std::wstring(winrt::to_hstring(sample));
    const auto check = [&](const char* operation, DnsProbeOptions options) {
        const auto result = Get(operation, kBilibiliApi, path, referer, MediaRoute::Direct, {}, nullptr, nullptr, options);
        if (!result) return;
        const auto code = result->GetNamedNumber(L"code", -1);
        const auto data = result->GetNamedObject(L"data", nullptr);
        const auto owner = data ? data.GetNamedObject(L"owner", nullptr) : nullptr;
        const bool accepted = code == 0 && data && owner && data.GetNamedString(L"bvid", L"") == winrt::to_hstring(sample)
            && owner.GetNamedNumber(L"mid", 0) == kCreatorId;
        LogDiagnostic(accepted ? NexusLogLevel::Info : NexusLogLevel::Warning,
            "dns stage=result operation=%s code=%.0f accepted=%d", operation, code, accepted);
    };
    uint32_t defaultPeerTag = 0;
    check("dns-default", {nullptr, &defaultPeerTag});
    auto address = ResolveProbeAddress(defaultPeerTag);
    if (reference.empty()) {
        if (!address.empty()) check("dns-selected", {address.data()});
    } else {
        uint32_t actualPeerTag = 0;
        LogDiagnostic(NexusLogLevel::Info, "dns stage=reference peer_tag=%08x", referenceTag);
        check("dns-reference", {reference.data(), &actualPeerTag});
        LogDiagnostic(NexusLogLevel::Info, "dns stage=reference-match matched=%d", actualPeerTag == referenceTag);
    }
    LogDiagnostic(NexusLogLevel::Info, "dns stage=done selected_attempt=%d reference_attempt=%d",
        reference.empty() && !address.empty(), !reference.empty());
    return !address.empty() || !reference.empty();
}

std::optional<RemoteTracks> FetchBilibiliTracks(std::string_view video, unsigned part, std::wstring_view cookie,
    const atlas_browser::MediaTransport* transport, uint64_t generation, unsigned* failedHttpStatus, unsigned preferredHeight,
    bool* connectionFailed)
{
    if (failedHttpStatus) *failedHttpStatus = 0;
    if (connectionFailed) *connectionFailed = false;
    const auto cancelled = [&] { return transport && transport->Generation() != generation; };
    const auto referer = WatchUrl(video, part);
    if (referer.empty() || cancelled()) return {};
    const auto route = transport ? transport->Route() : MediaRoute::Direct;
    const std::wstring bvid(winrt::to_hstring(video));
    const auto detail = Data("video-view", kBilibiliApi, L"/x/web-interface/view?bvid=" + bvid,
        referer, route, cookie, nullptr, failedHttpStatus, connectionFailed);
    if (!detail || cancelled()) return {};
    const auto owner = detail->GetNamedObject(L"owner", nullptr);
    if (detail->GetNamedString(L"bvid", L"") != bvid || !owner || owner.GetNamedNumber(L"mid", 0) != kCreatorId) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=video-view stage=identity-mismatch");
        return {};
    }
    uint64_t cid = 0;
    for (const auto& row : detail->GetNamedArray(L"pages", JsonArray{})) {
        const auto page = row.GetObject();
        if (page.GetNamedNumber(L"page", 0) != part) continue;
        const auto value = page.GetNamedNumber(L"cid", 0);
        if (value > 0 && value <= kMaxExactInteger && value == std::floor(value)) cid = static_cast<uint64_t>(value);
        break;
    }
    if (cancelled()) return {};
    if (!cid) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=video-view stage=missing-part part=%u", part);
        return {};
    }
    const bool anonymous = cookie.empty();
    const double maxVideoHeight = anonymous ? 480 : 1080;
    const std::wstring_view requestedQuality = anonymous ? L"32" : L"80";
    std::wstring playPath = L"/x/player/playurl?bvid=" + bvid + L"&cid=" + std::to_wstring(cid) + L"&fnval=16&qn=";
    playPath += requestedQuality;
    const auto result = Data("play-url", kBilibiliApi,
        playPath, referer, route, cookie, nullptr, failedHttpStatus, connectionFailed);
    if (!result) return {};
    const auto dash = result->GetNamedObject(L"dash", nullptr);
    if (!dash) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=play-url stage=missing-dash");
        return {};
    }
    const auto length = result->GetNamedNumber(L"timelength", dash.GetNamedNumber(L"duration", 0) * 1000);
    if (!(length > 0 && length <= 86400000)) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=play-url stage=invalid-duration");
        return {};
    }
    RemoteTracks tracks;
    tracks.durationMs = static_cast<uint64_t>(std::llround(length));
    tracks.referer = referer;
    struct Variant { std::wstring url; double bandwidth = 0; };
    std::map<unsigned, Variant, std::greater<>> videoVariants;
    double audioBandwidth = 0;
    for (const auto& row : dash.GetNamedArray(L"video", JsonArray{})) {
        const auto stream = row.GetObject();
        const auto height = stream.GetNamedNumber(L"height", 0);
        const auto width = stream.GetNamedNumber(L"width", 0);
        const auto bandwidth = stream.GetNamedNumber(L"bandwidth", 0);
        if (!(height > 0 && height <= maxVideoHeight && height == std::floor(height) && width > 0 && width <= 1920)
            || !std::wstring_view(stream.GetNamedString(L"codecs", L"")).starts_with(L"avc1.")) continue;
        auto url = MediaUrl(stream);
        if (url.empty()) continue;
        auto& variant = videoVariants[static_cast<unsigned>(height)];
        if (variant.url.empty() || bandwidth > variant.bandwidth) variant = {std::move(url), bandwidth};
    }
    if (!videoVariants.empty()) {
        auto selection = videoVariants.find(preferredHeight);
        if (selection == videoVariants.end()) selection = videoVariants.begin();
        tracks.video = std::move(selection->second.url);
        tracks.height = selection->first;
        for (const auto& [height, _] : videoVariants) tracks.qualities.push_back(height);
    }
    for (const auto& row : dash.GetNamedArray(L"audio", JsonArray{})) {
        const auto stream = row.GetObject();
        const auto bandwidth = stream.GetNamedNumber(L"bandwidth", 0);
        if (!std::wstring_view(stream.GetNamedString(L"codecs", L"")).starts_with(L"mp4a.")
            || (!tracks.audio.empty() && bandwidth <= audioBandwidth)) continue;
        auto url = MediaUrl(stream);
        if (url.empty()) continue;
        tracks.audio = std::move(url);
        audioBandwidth = bandwidth;
    }
    if (!ValidRemoteTracks(tracks)) {
        LogDiagnostic(NexusLogLevel::Warning, "bilibili operation=play-url stage=unsupported-tracks video=%d audio=%d",
            !tracks.video.empty(), !tracks.audio.empty());
        return {};
    }
    if (!cancelled()) LogDiagnostic(NexusLogLevel::Info, "bilibili operation=play-url stage=tracks-selected height=%u options=%zu route=%s",
        tracks.height, tracks.qualities.size(), MediaRouteName(route));
    return tracks;
}

}
