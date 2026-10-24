#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <thread>

namespace atlas_browser
{
struct MediaBytes
{
    unsigned status = 502;
    // Private-origin diagnostics only. Never include URLs, headers or cookies.
    const char* failure = "none";
    unsigned nativeError = 0, upstreamStatus = 0;
    uint64_t elapsedMs = 0, transferred = 0;
    std::wstring contentRange;
    std::vector<unsigned char> bytes;
};
struct MediaRead
{
    uint64_t generation = 0;
    uint64_t start = 0;
    uint64_t end = 0;
    std::wstring url;
    std::wstring referer;
    bool catalog = false;
    MediaBytes result;
    std::atomic_bool complete = false;
};

std::wstring CatalogApiUrl(const std::wstring& localPath);

class MediaTransport
{
public:
    MediaTransport();
    ~MediaTransport();
    bool Submit(const std::shared_ptr<MediaRead>& read);
    void Cancel();
    void Stop();
    uint64_t Generation() const { return m_generation.load(); }
private:
    void Run();
    MediaBytes Fetch(const MediaRead& read);
    std::atomic_uint64_t m_generation = 1;
    std::mutex m_mutex;
    std::condition_variable m_ready;
    std::deque<std::shared_ptr<MediaRead>> m_queue;
    std::vector<std::thread> m_workers;
    bool m_stop = false;
};
}
