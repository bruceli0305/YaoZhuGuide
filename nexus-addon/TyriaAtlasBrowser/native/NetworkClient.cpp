#include "NetworkClient.h"
#include "Diagnostics.h"
#include "NetworkHostHash.h"
#include <bcrypt.h>
#include <roapi.h>
#include <winhttp.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <utility>

#define WIDEN_INNER(x) L##x
#define WIDEN(x) WIDEN_INNER(x)

namespace yaozhu {
namespace {

using namespace atlas_browser;
using Byte = unsigned char;
constexpr size_t maxExe = 2 * 1024 * 1024;
constexpr size_t maxFrame = 1024 * 1024 + 32768;
constexpr wchar_t sha[] = WIDEN(COS_NETWORK_SHA);
constexpr std::wstring_view assetRoot = L"/downloads/plugins/cos-network/";
constexpr wchar_t latestPath[] = L"/downloads/plugins/cos-network/latest";
constexpr wchar_t pinnedPath[] = L"/downloads/plugins/cos-network/" WIDEN(COS_NETWORK_SHA) L"/CoSNetwork.exe";
static_assert(std::size(sha) == 65);
enum Command : uint32_t { Hello = 1, Login, Tracks, Media };

struct Handle {
    HANDLE value = nullptr;
    ~Handle() { Reset(); }
    void Reset(HANDLE replacement = nullptr)
    {
        if (*this) CloseHandle(value);
        value = replacement;
    }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
};

struct HttpHandle {
    HINTERNET value;
    ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
};

struct Frame {
    std::vector<Byte> bytes;
    size_t offset = 0;
    bool valid = true;

    template<class T> void Put(T value)
    {
        const auto* data = reinterpret_cast<const Byte*>(&value);
        bytes.insert(bytes.end(), data, data + sizeof(value));
    }
    template<class T> T Get()
    {
        T value{};
        if (sizeof(value) > bytes.size() - offset) { valid = false; return value; }
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        offset += sizeof(value);
        return value;
    }
    template<class T> void PutString(std::basic_string_view<T> text)
    {
        Put(static_cast<uint32_t>(text.size()));
        if (text.empty()) return;
        const auto* data = reinterpret_cast<const Byte*>(text.data());
        bytes.insert(bytes.end(), data, data + text.size() * sizeof(T));
    }
    template<class T> std::basic_string<T> GetString(size_t limit)
    {
        const auto length = Get<uint32_t>();
        if (length > limit || length > (bytes.size() - offset) / sizeof(T)) {
            valid = false;
            return {};
        }
        if (!length) return {};
        std::basic_string<T> result(length, T{});
        std::memcpy(result.data(), bytes.data() + offset, length * sizeof(T));
        offset += length * sizeof(T);
        return result;
    }
    bool End() const { return valid && offset == bytes.size(); }
};

bool Transfer(HANDLE pipe, void* data, DWORD length, bool write, ULONGLONG deadline = 0)
{
    auto* target = static_cast<Byte*>(data);
    while (length) {
        DWORD available = length;
        if (deadline) {
            if (GetTickCount64() >= deadline || !PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return false;
            if (!available) { Sleep(2); continue; }
        }
        DWORD count = 0;
        const bool succeeded = write ? WriteFile(pipe, target, length, &count, nullptr)
            : ReadFile(pipe, target, (std::min)(length, available), &count, nullptr);
        if (!succeeded || !count) return false;
        length -= count;
        target += count;
    }
    return true;
}

bool Send(HANDLE pipe, Frame& frame)
{
    if (frame.bytes.size() > maxFrame) return false;
    DWORD size = static_cast<DWORD>(frame.bytes.size());
    return Transfer(pipe, &size, sizeof(size), true) && Transfer(pipe, frame.bytes.data(), size, true);
}

bool Receive(HANDLE pipe, Frame& frame, ULONGLONG deadline = 0)
{
    DWORD size = 0;
    if (!Transfer(pipe, &size, sizeof(size), false, deadline) || size > maxFrame) return false;
    frame.bytes.resize(size);
    return Transfer(pipe, frame.bytes.data(), size, false, deadline);
}

bool MatchesHash(std::vector<Byte>& bytes)
{
    if (bytes.empty() || bytes.size() > maxExe) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    std::array<Byte, 32> digest;
    const auto status = BCryptHash(algorithm, nullptr, 0, bytes.data(), static_cast<ULONG>(bytes.size()),
        digest.data(), static_cast<ULONG>(digest.size()));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) return false;
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    for (size_t i = 0; i < digest.size(); ++i) {
        if (sha[2 * i] != hex[digest[i] >> 4] || sha[2 * i + 1] != hex[digest[i] & 15]) return false;
    }
    return true;
}

bool ValidFile(HANDLE file)
{
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > static_cast<LONGLONG>(maxExe)) return false;
    std::vector<Byte> bytes(static_cast<size_t>(size.QuadPart));
    return Transfer(file, bytes.data(), static_cast<DWORD>(bytes.size()), false) && MatchesHash(bytes);
}

std::wstring AssetRedirect(HINTERNET request)
{
    wchar_t location[256]{};
    DWORD size = sizeof(location);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, nullptr, location, &size, nullptr)) return {};
    constexpr std::wstring_view filename = L"/CoSNetwork.exe";
    const std::wstring_view path(location, size / sizeof(wchar_t));
    if (path.size() <= assetRoot.size() + filename.size() || !path.starts_with(assetRoot) || !path.ends_with(filename)) return {};
    const auto version = path.substr(assetRoot.size(), path.size() - assetRoot.size() - filename.size());
    const auto alnum = [](wchar_t ch) {
        return (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
    };
    if (!alnum(version.front()) || !std::ranges::all_of(version, [&](wchar_t ch) {
        return alnum(ch) || ch == L'.' || ch == L'_' || ch == L'+' || ch == L'-';
    })) return {};
    return std::wstring(path);
}

std::vector<Byte> ReadAsset(HINTERNET request)
{
    std::vector<Byte> bytes;
    const auto deadline = GetTickCount64() + 15000;
    for (;;) {
        if (GetTickCount64() >= deadline) return {};
        std::array<Byte, 16384> buffer;
        DWORD received = 0;
        if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &received)
            || bytes.size() + received > maxExe) return {};
        if (!received) break;
        bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + received);
    }
    if (!MatchesHash(bytes)) {
        LogDiagnostic(NexusLogLevel::Warning, "network-helper stage=hash-mismatch");
        return {};
    }
    return bytes;
}

std::vector<Byte> FetchAsset(HINTERNET connection, std::wstring path, bool latest)
{
    for (;;) {
        const HttpHandle request{WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE)};
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
        if (!request.value || !WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))
            || !WinHttpSendRequest(request.value, nullptr, 0, nullptr, 0, 0, 0)
            || !WinHttpReceiveResponse(request.value, nullptr)) return {};
        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr))
            return {};
        if (status == 200) return ReadAsset(request.value);
        if (!(latest && status == 302)) {
            LogDiagnostic(NexusLogLevel::Warning, "network-helper stage=download-http http=%lu", status);
            return {};
        }
        path = AssetRedirect(request.value);
        if (path.empty()) {
            LogDiagnostic(NexusLogLevel::Warning, "network-helper stage=download-redirect-rejected");
            return {};
        }
        latest = false;
    }
}

bool Download(const std::filesystem::path& executable)
{
    const HttpHandle session{WinHttpOpen(L"YaoZhuGuide/CoSNetwork", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session.value || !WinHttpSetTimeouts(session.value, 3000, 3000, 5000, 5000)) return false;
    const HttpHandle connection{WinHttpConnect(session.value, L"gw2.org.cn", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.value) return false;
    auto bytes = FetchAsset(connection.value, latestPath, true);
    // New releases can move the latest pointer while older DLLs still need their matching binary.
    if (bytes.empty()) bytes = FetchAsset(connection.value, pinnedPath, false);
    if (bytes.empty()) return false;
    auto temp = executable;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    Handle file{CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    const bool saved = file && Transfer(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), true)
        && FlushFileBuffers(file.value);
    file.Reset();
    if (saved && MoveFileExW(temp.c_str(), executable.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        LogDiagnostic(NexusLogLevel::Info, "network-helper stage=installed");
        return true;
    }
    DeleteFileW(temp.c_str());
    return false;
}

std::mutex installMutex;
std::filesystem::path executable, plugin;
ULONGLONG nextAttempt = 0;
std::atomic<NetworkHostState> networkState = NetworkHostState::Unavailable;

void Install()
{
    std::lock_guard lock(installMutex);
    try {
        if (executable.empty() || GetTickCount64() < nextAttempt) return;
        const Handle existing{CreateFileW(executable.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (existing && ValidFile(existing.value)) return;
    } catch (...) { return; }
    try {
        std::filesystem::create_directories(executable.parent_path());
        if (Download(executable)) return;
    } catch (...) {}
    nextAttempt = GetTickCount64() + 10000;
    LogDiagnostic(NexusLogLevel::Warning, "network-helper stage=install-failed");
}

class Channel {
public:
    std::mutex mutex;

    void Close()
    {
        output_.Reset();
        input_.Reset();
        if (process_ && WaitForSingleObject(process_.value, 100) == WAIT_TIMEOUT) TerminateProcess(process_.value, 1);
        process_.Reset();
    }

    bool Exchange(Frame& request, Frame& reply)
    {
        Frame diagnostics;
        if ((!process_ && !Launch()) || !Send(output_.value, request)
            || !Receive(input_.value, diagnostics, GetTickCount64() + 20000)
            || !Receive(input_.value, reply, GetTickCount64() + 2000)) {
            Close();
            LogDiagnostic(NexusLogLevel::Warning, "network-helper stage=request-failed");
            return false;
        }
        for (unsigned count = 0; count < 32 && diagnostics.valid && !diagnostics.End(); ++count) {
            const auto level = diagnostics.Get<uint32_t>();
            const auto message = diagnostics.GetString<char>(255);
            if (diagnostics.valid)
                LogDiagnostic(level == static_cast<uint32_t>(NexusLogLevel::Warning)
                    ? NexusLogLevel::Warning : NexusLogLevel::Info, "%s", message.c_str());
        }
        return true;
    }

private:
    bool Launch()
    {
        Install();
        const Handle verified{CreateFileW(executable.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (!verified || !ValidFile(verified.value)) return false;
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
        Handle childInput, childOutput;
        if (!CreatePipe(&childInput.value, &output_.value, &attributes, 32768)
            || !SetHandleInformation(output_.value, HANDLE_FLAG_INHERIT, 0)
            || !CreatePipe(&input_.value, &childOutput.value, &attributes, 65536)
            || !SetHandleInformation(input_.value, HANDLE_FLAG_INHERIT, 0)) return false;

        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = childInput.value;
        startup.StartupInfo.hStdOutput = childOutput.value;
        const Handle null{CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes, OPEN_EXISTING, 0, nullptr)};
        if (!null) return false;
        startup.StartupInfo.hStdError = null.value;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<Byte> buffer(size);
        startup.lpAttributeList = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size)) return false;
        const struct Cleanup {
            PPROC_THREAD_ATTRIBUTE_LIST attributes;
            ~Cleanup() { DeleteProcThreadAttributeList(attributes); }
        } cleanup{startup.lpAttributeList};
        HANDLE inherited[]{childInput.value, childOutput.value, null.value};
        if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            inherited, sizeof(inherited), nullptr, nullptr)) return false;
        std::wstring command = L"\"" + executable.wstring() + L"\" \"" + plugin.wstring() + L"\"";
        PROCESS_INFORMATION info{};
        if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, executable.parent_path().c_str(),
            &startup.StartupInfo, &info)) {
            LogDiagnostic(NexusLogLevel::Warning, "network-helper stage=start-failed win32=%lu", GetLastError());
            return false;
        }
        CloseHandle(info.hThread);
        process_.Reset(info.hProcess);
        LogDiagnostic(NexusLogLevel::Info, "network-helper stage=started pid=%lu", info.dwProcessId);
        return true;
    }

    Handle process_, output_, input_;
};

Channel control;
Channel mediaOne, mediaTwo;

Frame Request(Command command, MediaRoute route = MediaRoute::Direct)
{
    Frame request;
    request.Put(static_cast<uint32_t>(command));
    request.Put(static_cast<uint32_t>(route));
    return request;
}

bool ExchangeControl(Frame& request, Frame& reply)
{
    const bool starting = networkState != NetworkHostState::Ready;
    if (starting) networkState = NetworkHostState::Installing;
    const bool exchanged = control.Exchange(request, reply);
    networkState = exchanged ? NetworkHostState::Ready : NetworkHostState::Unavailable;
    if (exchanged && starting) LogDiagnostic(NexusLogLevel::Info, "network-helper stage=ready");
    return exchanged;
}

void PutLogin(Frame& response, const BilibiliLogin& login)
{
    response.Put(static_cast<uint32_t>(login.state));
    response.PutString<char>(login.link);
    response.PutString<wchar_t>(login.key);
    response.PutString<wchar_t>(login.cookie);
    response.Put(login.account.uid);
    response.PutString<char>(login.account.nickname);
}

Frame Dispatch(Frame& request, std::unique_ptr<MediaTransport>& transport)
{
    const auto command = request.Get<uint32_t>();
    const auto routeValue = request.Get<uint32_t>();
    Frame response;
    if (!request.valid || routeValue > static_cast<uint32_t>(MediaRoute::Direct)) return response;
    const auto route = static_cast<MediaRoute>(routeValue);
    const auto getTransport = [&]() -> MediaTransport& {
        if (!transport || transport->Route() != route) transport = std::make_unique<MediaTransport>(route);
        return *transport;
    };
    if (command == Hello && request.End()) response.Put<uint32_t>(1);
    else if (command == Login) {
        const auto key = request.GetString<wchar_t>(128);
        if (request.End()) {
            bool connectionFailed = false;
            PutLogin(response, key.empty() ? StartBilibiliLogin(route, &connectionFailed) : PollBilibiliLogin(key, route));
            if (connectionFailed) response.Put<uint32_t>(1);
        }
    } else if (command == Tracks) {
        const auto bvid = request.GetString<char>(12);
        const auto part = request.Get<unsigned>();
        const auto cookie = request.GetString<wchar_t>(4096);
        const auto preferredHeight = request.End() ? 0 : request.Get<unsigned>();
        if (!request.End() || preferredHeight > 1080 || cookie.find_first_of(L"\r\n") != std::wstring::npos) return response;
        unsigned http = 0;
        bool connectionFailed = false;
        const auto& network = getTransport();
        const auto tracks = FetchBilibiliTracks(bvid, part, cookie, &network, network.Generation(), &http, preferredHeight,
            &connectionFailed);
        response.Put(http);
        if (!tracks) {
            if (connectionFailed) response.Put<uint32_t>(1);
            return response;
        }
        response.PutString<wchar_t>(tracks->video);
        response.PutString<wchar_t>(tracks->audio);
        response.Put(tracks->durationMs);
        response.Put(tracks->height);
        response.PutString<wchar_t>(tracks->referer);
        response.Put(static_cast<unsigned>(tracks->qualities.size()));
        for (const auto height : tracks->qualities) response.Put(height);
    } else if (command == Media) {
        auto read = std::make_shared<MediaRead>();
        read->url = request.GetString<wchar_t>(8192);
        read->referer = request.GetString<wchar_t>(128);
        read->start = request.Get<uint64_t>();
        read->end = request.Get<uint64_t>();
        if (!request.End() || read->end < read->start || read->end - read->start >= 1024 * 1024
            || !read->referer.starts_with(L"https://www.bilibili.com/video/BV")
            || read->referer.find_first_of(L"\r\n") != std::wstring::npos) return response;
        auto& network = getTransport();
        read->generation = network.Generation();
        if (!network.Submit(read)) return response;
        read->complete.wait(false);
        const auto& result = read->result;
        response.Put(result.status);
        response.Put(result.connectionFailed && !result.nativeError ? static_cast<unsigned>(ERROR_WINHTTP_TIMEOUT) : result.nativeError);
        response.Put(result.upstreamStatus);
        response.Put(result.transferred);
        response.Put(result.totalLength);
        response.PutString<wchar_t>(result.contentRange);
        response.bytes.insert(response.bytes.end(), result.bytes.begin(), result.bytes.end());
    }
    return response;
}

thread_local Frame* diagnosticFrame = nullptr;
}

void PrepareNetworkHost(std::filesystem::path directory, HMODULE module)
{
    if (directory.empty()) return;
    wchar_t path[32768];
    const auto length = GetModuleFileNameW(module, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return;
    plugin = std::filesystem::path(std::wstring_view(path, length));
    executable = directory / L"network" / sha / L"CoSNetwork.exe";
}

void StopNetworkHost()
{
    control.Close();
    mediaOne.Close();
    mediaTwo.Close();
    executable.clear();
    plugin.clear();
    nextAttempt = 0;
    networkState = NetworkHostState::Unavailable;
}

NetworkHostState NetworkHostStatus() { return networkState.load(); }

BilibiliLogin NetworkLogin(std::wstring_view key, MediaRoute route, bool* connectionFailed)
{
    if (connectionFailed) *connectionFailed = false;
    auto request = Request(Login, route);
    request.PutString(key);
    Frame reply;
    std::lock_guard lock(control.mutex);
    if (!ExchangeControl(request, reply)) {
        if (connectionFailed) *connectionFailed = true;
        return {};
    }
    const auto state = reply.Get<uint32_t>();
    auto link = reply.GetString<char>(271);
    auto qrKey = reply.GetString<wchar_t>(128);
    auto cookie = reply.GetString<wchar_t>(4096);
    const auto uid = reply.Get<uint64_t>();
    auto name = reply.GetString<char>(400);
    if (state == static_cast<uint32_t>(BilibiliLoginState::Error) && !reply.End()) {
        const bool couldNotConnect = reply.Get<uint32_t>() == 1 && reply.End();
        if (connectionFailed) *connectionFailed = couldNotConnect;
        return {};
    }
    if (!reply.End() || state > static_cast<uint32_t>(BilibiliLoginState::Error)) return {};
    return {static_cast<BilibiliLoginState>(state), std::move(link), std::move(qrKey), std::move(cookie), {uid, std::move(name)}};
}

std::optional<RemoteTracks> NetworkTracks(std::string_view bvid, unsigned part, std::wstring_view cookie,
    const MediaTransport& transport, uint64_t generation, unsigned& http, unsigned preferredHeight, bool* connectionFailed)
{
    if (connectionFailed) *connectionFailed = false;
    auto request = Request(Tracks, transport.Route());
    request.PutString(bvid);
    request.Put(part);
    request.PutString(cookie);
    request.Put(preferredHeight);
    Frame reply;
    std::lock_guard lock(control.mutex);
    if (transport.Generation() != generation) return {};
    if (!ExchangeControl(request, reply)) {
        if (connectionFailed) *connectionFailed = true;
        return {};
    }
    http = reply.Get<unsigned>();
    if (reply.End()) return {};
    if (reply.bytes.size() == 2 * sizeof(uint32_t)) {
        const bool couldNotConnect = reply.Get<uint32_t>() == 1 && reply.End();
        if (connectionFailed) *connectionFailed = couldNotConnect;
        return {};
    }
    RemoteTracks tracks;
    tracks.video = reply.GetString<wchar_t>(8192);
    tracks.audio = reply.GetString<wchar_t>(8192);
    tracks.durationMs = reply.Get<uint64_t>();
    tracks.height = reply.Get<unsigned>();
    tracks.referer = reply.GetString<wchar_t>(128);
    const auto count = reply.Get<unsigned>();
    if (!count || count > 1080) return {};
    for (unsigned i = 0, previous = 1081; i < count; ++i) {
        const auto height = reply.Get<unsigned>();
        if (!height || height >= previous) return {};
        tracks.qualities.push_back(height);
        previous = height;
    }
    if (std::ranges::find(tracks.qualities, tracks.height) == tracks.qualities.end()) return {};
    if (!reply.End() || !ValidRemoteTracks(tracks) || transport.Generation() != generation) return {};
    LogDiagnostic(NexusLogLevel::Info, "network-helper stage=tracks http=%u height=%u", http, tracks.height);
    return tracks;
}

MediaBytes NetworkMedia(const MediaRead& read, MediaRoute route)
{
    auto request = Request(Media, route);
    request.PutString<wchar_t>(read.url);
    request.PutString<wchar_t>(read.referer);
    request.Put(read.start);
    request.Put(read.end);
    Frame reply;
    std::unique_lock first(mediaOne.mutex, std::try_to_lock);
    bool exchanged = false;
    if (first) exchanged = mediaOne.Exchange(request, reply);
    else {
        std::lock_guard second(mediaTwo.mutex);
        exchanged = mediaTwo.Exchange(request, reply);
    }
    MediaBytes result;
    if (!exchanged) {
        result.failure = "network-helper";
        result.connectionFailed = true;
        return result;
    }
    result.status = reply.Get<unsigned>();
    result.nativeError = reply.Get<unsigned>();
    result.upstreamStatus = reply.Get<unsigned>();
    result.transferred = reply.Get<uint64_t>();
    result.totalLength = reply.Get<uint64_t>();
    result.contentRange = reply.GetString<wchar_t>(128);
    if (!reply.valid || reply.bytes.size() - reply.offset > 1024 * 1024) result = {};
    else result.bytes.assign(reply.bytes.begin() + static_cast<ptrdiff_t>(reply.offset), reply.bytes.end());
    if (result.status != 206) result.failure = "network-helper";
    result.connectionFailed = IsMediaConnectionError(result.nativeError);
    return result;
}

extern "C" __declspec(dllexport) int CoSNetworkRun()
{
    const auto input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    const auto initialized = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(initialized)) return 1;
    try {
        std::unique_ptr<MediaTransport> transport;
        for (;;) {
            Frame request;
            if (!Receive(input, request)) break;
            auto response = Dispatch(request, transport);
            Frame diagnostics;
            diagnosticFrame = &diagnostics;
            DrainDiagnostics([](NexusLogLevel level, const char*, const char* message) {
                diagnosticFrame->Put(static_cast<uint32_t>(level));
                diagnosticFrame->PutString<char>(message);
            });
            diagnosticFrame = nullptr;
            if (!Send(output, diagnostics) || !Send(output, response)) break;
        }
    } catch (...) {
        RoUninitialize();
        return 1;
    }
    RoUninitialize();
    return 0;
}
}
