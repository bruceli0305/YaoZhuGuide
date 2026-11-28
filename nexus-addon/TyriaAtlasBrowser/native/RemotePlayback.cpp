#include "RemotePlayback.h"
#include "Diagnostics.h"
#include <mfapi.h>
#include <mferror.h>
#include <wrl/implements.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>

namespace yaozhu {
namespace {

using namespace Microsoft::WRL;
using atlas_browser::MediaRead;
using atlas_browser::MediaTransport;

constexpr uint64_t kFirstBlock = 1024 * 1024, kBlock = 512 * 1024;

uint64_t BlockSize(uint64_t offset) { return offset == 0 ? kFirstBlock : kBlock; }

class RangeStream : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IStream, FtmBase> {
public:
    RangeStream(std::shared_ptr<MediaTransport> transport, std::wstring url, std::wstring referer, uint64_t generation,
        const char* track, bool readAhead)
        : transport_(std::move(transport)), url_(std::move(url)), referer_(std::move(referer)), generation_(generation),
          track_(track), readAhead_(readAhead) {}

    HRESULT BeginOpen() { return QueueBlock(0, openingRead_); }

    HRESULT FinishOpen()
    {
        const auto read = std::move(openingRead_);
        return read ? FinishBlock(*read) : E_UNEXPECTED;
    }

    STDMETHODIMP Read(void* buffer, ULONG requested, ULONG* transferred) override
    {
        if (!buffer && requested) return STG_E_INVALIDPOINTER;
        if (transferred) *transferred = 0;
        std::lock_guard lock(mutex_);
        if (transport_->Generation() != generation_) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        ULONG read = 0;
        while (read < requested && position_ < length_) {
            const uint64_t start = position_ < kFirstBlock ? 0 : position_ / kBlock * kBlock;
            auto* block = CachedBlock(start);
            if (!block) {
                const auto hr = LoadBlock(start, requested - read);
                if (FAILED(hr)) return hr;
                block = CachedBlock(start);
            }
            if (!block) return STG_E_READFAULT;
            const auto withinBlock = static_cast<size_t>(position_ - start);
            const auto count = std::min<size_t>(requested - read, block->size() - withinBlock);
            std::memcpy(static_cast<BYTE*>(buffer) + read, block->data() + withinBlock, count);
            read += static_cast<ULONG>(count);
            position_ += count;
            if (transferred) *transferred = read;
            if (readAhead_) PrefetchNext(start);
        }
        return read == requested ? S_OK : S_FALSE;
    }

    STDMETHODIMP Seek(LARGE_INTEGER offset, DWORD origin, ULARGE_INTEGER* result) override
    {
        std::lock_guard lock(mutex_);
        uint64_t base = 0;
        switch (origin) {
        case STREAM_SEEK_SET: break;
        case STREAM_SEEK_CUR: base = position_; break;
        case STREAM_SEEK_END: base = length_; break;
        default: return STG_E_INVALIDFUNCTION;
        }
        if (offset.QuadPart < 0) {
            const auto backward = static_cast<uint64_t>(-(offset.QuadPart + 1)) + 1;
            if (backward > base) return STG_E_INVALIDFUNCTION;
            position_ = base - backward;
        } else {
            const auto forward = static_cast<uint64_t>(offset.QuadPart);
            if (forward > std::numeric_limits<uint64_t>::max() - base) return STG_E_INVALIDFUNCTION;
            position_ = base + forward;
        }
        if (result) result->QuadPart = position_;
        return S_OK;
    }

    STDMETHODIMP Stat(STATSTG* stat, DWORD) override
    {
        if (!stat) return STG_E_INVALIDPOINTER;
        std::lock_guard lock(mutex_);
        *stat = {};
        stat->type = STGTY_STREAM;
        stat->grfMode = STGM_READ;
        stat->cbSize.QuadPart = length_;
        return S_OK;
    }

    STDMETHODIMP Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    STDMETHODIMP Commit(DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP Revert() override { return E_NOTIMPL; }
    STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP Clone(IStream**) override { return E_NOTIMPL; }

private:
    struct Chunk {
        uint64_t offset = 0, accessed = 0;
        std::vector<unsigned char> bytes;
    };

    const std::vector<unsigned char>* CachedBlock(uint64_t start)
    {
        if (!start) return firstBytes_.empty() ? nullptr : &firstBytes_;
        const auto chunk = std::ranges::find(cache_, start, &Chunk::offset);
        if (chunk == cache_.end()) return nullptr;
        chunk->accessed = ++access_;
        return &chunk->bytes;
    }

    void PrefetchNext(uint64_t start)
    {
        if (prefetch_ && prefetch_->complete.load()) {
            const auto finished = std::move(prefetch_);
            FinishBlock(*finished);
        }
        const auto next = start + BlockSize(start);
        if (!prefetch_ && next < length_ && position_ - start >= BlockSize(start) * 3 / 8 && !CachedBlock(next))
            QueueBlock(next, prefetch_, true, !CachedBlock(next + kBlock));
    }

    HRESULT LoadBlock(uint64_t start, ULONG requested)
    {
        if (prefetch_ && prefetch_->start == start) {
            const auto pending = std::move(prefetch_);
            const auto hr = FinishBlock(*pending);
            if (SUCCEEDED(hr) || transport_->Generation() != generation_) return hr;
        }
        std::shared_ptr<MediaRead> read;
        const bool spanTwoBlocks = start && requested > start + kBlock - position_ && !CachedBlock(start + kBlock);
        const auto hr = QueueBlock(start, read, false, spanTwoBlocks);
        return FAILED(hr) ? hr : FinishBlock(*read);
    }

    HRESULT QueueBlock(uint64_t start, std::shared_ptr<MediaRead>& pending, bool speculative = false, bool adjacent = false) try
    {
        if (transport_->Generation() != generation_) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        auto read = std::make_shared<MediaRead>();
        read->generation = generation_;
        read->prefetch = speculative;
        read->url = url_;
        read->referer = referer_;
        read->start = start;
        const auto count = BlockSize(start) + (adjacent ? kBlock : 0);
        read->end = length_ ? std::min(length_, start + count) - 1 : kFirstBlock - 1;
        if (!transport_->Submit(read)) return STG_E_READFAULT;
        pending = std::move(read);
        return S_OK;
    }
    catch (...) { return E_OUTOFMEMORY; }

    void StoreBlock(uint64_t start, std::vector<unsigned char> data)
    {
        auto entry = std::ranges::find(cache_, start, &Chunk::offset);
        if (entry == cache_.end()) entry = std::ranges::min_element(cache_, {}, &Chunk::accessed);
        *entry = {start, ++access_, std::move(data)};
    }

    HRESULT FinishBlock(MediaRead& read) try
    {
        const auto started = std::chrono::steady_clock::now();
        read.complete.wait(false);
        if (transport_->Generation() != generation_) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        const auto start = read.start;
        auto& result = read.result;
        if (result.status != 206 || result.bytes.empty() || !result.totalLength
            || (length_ && length_ != result.totalLength) || start >= result.totalLength
            || result.bytes.size() != std::min(read.end + 1, result.totalLength) - start) {
            if (!read.prefetch && !reportedFailure_) {
                reportedFailure_ = true;
                LogDiagnostic(NexusLogLevel::Warning,
                    "cdn track=%s stage=%s http=%u route=%s winhttp=%u offset=%llu bytes=%llu elapsed_ms=%llu",
                    track_, result.status == 206 ? "range-validation" : result.failure, result.upstreamStatus,
                    atlas_browser::MediaRouteName(transport_->Route()), result.nativeError, static_cast<unsigned long long>(start),
                    static_cast<unsigned long long>(result.transferred), static_cast<unsigned long long>(result.elapsedMs));
            }
            return STG_E_READFAULT;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - started >= std::chrono::milliseconds(400) && now >= nextSlowLog_) {
            LogDiagnostic(NexusLogLevel::Info, "cdn track=%s stage=slow-read offset=%llu bytes=%zu wait_ms=%lld",
                track_, static_cast<unsigned long long>(start), result.bytes.size(),
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(now - started).count()));
            nextSlowLog_ = now + std::chrono::seconds(5);
        }
        if (!length_) {
            LogDiagnostic(NexusLogLevel::Info, "cdn track=%s stage=initial-range http=206 bytes=%zu route=%s",
                track_, result.bytes.size(), atlas_browser::MediaRouteName(transport_->Route()));
        }
        length_ = result.totalLength;
        if (start == 0) firstBytes_ = std::move(result.bytes);
        else {
            if (result.bytes.size() > kBlock) {
                const auto boundary = result.bytes.begin() + kBlock;
                StoreBlock(start + kBlock, {boundary, result.bytes.end()});
                result.bytes.resize(kBlock);
            }
            StoreBlock(start, std::move(result.bytes));
        }
        return S_OK;
    }
    catch (...) { return E_OUTOFMEMORY; }

    std::shared_ptr<MediaTransport> transport_;
    std::shared_ptr<MediaRead> openingRead_, prefetch_;
    std::wstring url_, referer_;
    uint64_t generation_;
    const char* track_;
    bool readAhead_;
    std::mutex mutex_;
    uint64_t position_ = 0, length_ = 0, access_ = 0;
    std::chrono::steady_clock::time_point nextSlowLog_{};
    bool reportedFailure_ = false;
    // The MP4 resolver can jump to the end for metadata, then return to the header.
    std::vector<unsigned char> firstBytes_;
    std::array<Chunk, 8> cache_;
};

HRESULT OpenRemoteTrack(RangeStream& stream, IMFMediaSource** output)
{
    auto hr = stream.FinishOpen();
    if (FAILED(hr)) return hr;
    ComPtr<IMFByteStream> bytes;
    hr = MFCreateMFByteStreamOnStream(&stream, &bytes);
    if (FAILED(hr)) return hr;
    ComPtr<IMFSourceResolver> resolver;
    hr = MFCreateSourceResolver(&resolver);
    if (FAILED(hr)) return hr;
    MF_OBJECT_TYPE type = MF_OBJECT_INVALID;
    ComPtr<IUnknown> track;
    hr = resolver->CreateObjectFromByteStream(bytes.Get(), L"track.mp4", MF_RESOLUTION_MEDIASOURCE, nullptr, &type, &track);
    if (FAILED(hr)) return hr;
    if (type != MF_OBJECT_MEDIASOURCE) return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
    return track.CopyTo(IID_PPV_ARGS(output));
}

}

bool ValidRemoteTracks(const RemoteTracks& tracks)
{
    return tracks.durationMs > 0 && tracks.durationMs <= 86400000 && tracks.height > 0 && tracks.height <= 1080
        && tracks.referer.starts_with(L"https://www.bilibili.com/video/BV") && tracks.referer.size() < 80
        && tracks.referer.find_first_of(L"\r\n") == std::wstring::npos
        && atlas_browser::IsPlaybackMediaUrl(tracks.video) && atlas_browser::IsPlaybackMediaUrl(tracks.audio);
}

HRESULT OpenRemoteTracks(const std::shared_ptr<MediaTransport>& transport, const RemoteTracks& tracks,
    IMFMediaSource** video, IMFMediaSource** audio)
{
    if (!transport || !video || !audio || !ValidRemoteTracks(tracks)) return E_INVALIDARG;
    const auto generation = transport->Generation();
    const auto videoStream = Make<RangeStream>(transport, tracks.video, tracks.referer, generation, "video", true);
    const auto audioStream = Make<RangeStream>(transport, tracks.audio, tracks.referer, generation, "audio", false);
    if (!videoStream || !audioStream) return E_OUTOFMEMORY;
    // Schedule both initial reads before resolving either track.
    auto hr = videoStream->BeginOpen();
    if (SUCCEEDED(hr)) hr = audioStream->BeginOpen();
    if (SUCCEEDED(hr)) hr = OpenRemoteTrack(*videoStream.Get(), video);
    if (SUCCEEDED(hr)) hr = OpenRemoteTrack(*audioStream.Get(), audio);
    return hr;
}

}
