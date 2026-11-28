#include "Playback.h"
#include <mfapi.h>
#include <mferror.h>
#include <wrl/implements.h>
#include <wincodec.h>
#include <array>
#include <cstring>
#include <cwchar>
#include <filesystem>

namespace yaozhu {
namespace {

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::FtmBase;

class MediaNotify : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IMFMediaEngineNotify> {
public:
    STDMETHODIMP EventNotify(DWORD, DWORD_PTR, DWORD) override { return S_OK; }
};

constexpr wchar_t splitSourceUrl[] = L"yaozhu-local:split";

class TimedSource : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IMFMediaSource, IMFGetService, FtmBase> {
public:
    TimedSource(IMFMediaSource* source, UINT64 duration) : source_(source), duration_(duration) {}

    STDMETHODIMP GetCharacteristics(DWORD* flags) override { return source_->GetCharacteristics(flags); }
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) override
    {
        ComPtr<IMFPresentationDescriptor> result;
        auto hr = source_->CreatePresentationDescriptor(&result);
        if (SUCCEEDED(hr)) hr = result->SetUINT64(MF_PD_DURATION, duration_);
        return FAILED(hr) ? hr : result.CopyTo(descriptor);
    }
    STDMETHODIMP Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat, const PROPVARIANT* time) override
    {
        return source_->Start(descriptor, timeFormat, time);
    }
    STDMETHODIMP Stop() override { return source_->Stop(); }
    STDMETHODIMP Pause() override { return source_->Pause(); }
    STDMETHODIMP Shutdown() override { return source_->Shutdown(); }
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override { return source_->GetEvent(flags, event); }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override
    {
        return source_->BeginGetEvent(callback, state);
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override
    {
        return source_->EndGetEvent(result, event);
    }
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status, const PROPVARIANT* eventData) override
    {
        return source_->QueueEvent(type, extendedType, status, eventData);
    }
    STDMETHODIMP GetService(REFGUID service, REFIID type, void** serviceObject) override
    {
        return MFGetService(source_.Get(), service, type, serviceObject);
    }

private:
    ComPtr<IMFMediaSource> source_;
    UINT64 duration_;
};

class SplitSource : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IMFMediaEngineExtension> {
public:
    explicit SplitSource(IMFMediaSource* source) : source_(source) {}

    STDMETHODIMP CanPlayType(BOOL, BSTR, MF_MEDIA_ENGINE_CANPLAY* result) override
    {
        if (!result) return E_POINTER;
        *result = MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
        return S_OK;
    }

    STDMETHODIMP BeginCreateObject(BSTR url, IMFByteStream*, MF_OBJECT_TYPE type,
        IUnknown** cancelCookie, IMFAsyncCallback* callback, IUnknown* state) override
    {
        if (cancelCookie) *cancelCookie = nullptr;
        if (type != MF_OBJECT_MEDIASOURCE || !url || std::wcscmp(url, splitSourceUrl) != 0)
            return MF_E_UNSUPPORTED_SCHEME;
        ComPtr<IMFAsyncResult> result;
        const auto hr = MFCreateAsyncResult(source_.Get(), callback, state, &result);
        return FAILED(hr) ? hr : MFInvokeCallback(result.Get());
    }

    STDMETHODIMP EndCreateObject(IMFAsyncResult* result, IUnknown** object) override
    {
        return result->GetObject(object);
    }

    STDMETHODIMP CancelObjectCreation(IUnknown*) override { return E_NOTIMPL; }

private:
    ComPtr<IMFMediaSource> source_;
};

bool LocalMp4(const std::wstring& path)
{
    const std::filesystem::path source(path);
    std::error_code error;
    return source.is_absolute() && !source.native().starts_with(L"\\\\")
        && source.extension() == L".mp4" && std::filesystem::is_regular_file(source, error);
}

HRESULT OpenLocalTrack(IMFSourceResolver& resolver, const std::wstring& path, IMFMediaSource** output)
{
    MF_OBJECT_TYPE type = MF_OBJECT_INVALID;
    ComPtr<IUnknown> track;
    const auto hr = resolver.CreateObjectFromURL(path.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &type, &track);
    if (FAILED(hr)) return hr;
    if (type != MF_OBJECT_MEDIASOURCE) return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
    return track.CopyTo(IID_PPV_ARGS(output));
}

HRESULT CombineTracks(const auto& openTracks, IMFMediaSource** output)
{
    ComPtr<IMFCollection> tracks;
    auto hr = MFCreateCollection(&tracks);
    if (FAILED(hr)) return hr;
    struct PendingSources {
        std::array<ComPtr<IMFMediaSource>, 2> members;
        bool handedOff = false;
        ~PendingSources() {
            if (!handedOff) for (const auto& source : members) if (source) source->Shutdown();
        }
    } sources;
    hr = openTracks(sources.members);
    if (FAILED(hr)) return hr;
    for (const auto& source : sources.members) {
        hr = tracks->AddElement(source.Get());
        if (FAILED(hr)) return hr;
    }
    hr = MFCreateAggregateSource(tracks.Get(), output);
    sources.handedOff = SUCCEEDED(hr);
    return hr;
}

}

Playback::~Playback() { Close(); }

HRESULT Playback::OpenLocal(const std::wstring& path, const std::wstring& audioPath, UINT64 duration)
{
    Close();
    if (!LocalMp4(path) || (!audioPath.empty() && (!LocalMp4(audioPath) || duration == 0))) return E_INVALIDARG;
    if (audioPath.empty()) return Open(path, 0, {});
    return Open(path, duration, [&](IMFMediaSource** output) {
        ComPtr<IMFSourceResolver> resolver;
        const auto hr = MFCreateSourceResolver(&resolver);
        if (FAILED(hr)) return hr;
        return CombineTracks([&](auto& tracks) {
            const auto video = OpenLocalTrack(*resolver.Get(), path, tracks[0].GetAddressOf());
            return FAILED(video) ? video : OpenLocalTrack(*resolver.Get(), audioPath, tracks[1].GetAddressOf());
        }, output);
    });
}

HRESULT Playback::OpenRemote(const RemoteTracks& tracks, const std::shared_ptr<atlas_browser::MediaTransport>& transport)
{
    Close();
    if (!transport || !ValidRemoteTracks(tracks)) return E_INVALIDARG;
    return Open({}, tracks.durationMs * 10000, [&](IMFMediaSource** output) {
        return CombineTracks([&](auto& members) {
            return OpenRemoteTracks(transport, tracks, members[0].GetAddressOf(), members[1].GetAddressOf());
        }, output);
    });
}

HRESULT Playback::Open(const std::wstring& path, UINT64 duration, const CreateSource& createSource)
{
    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) return hr;
    started_ = true;
    const auto open = [&]() -> HRESULT {
        ComPtr<IMFMediaEngineClassFactory> factory;
        auto result = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory));
        if (FAILED(result)) return result;
        ComPtr<IMFAttributes> attributes;
        result = MFCreateAttributes(&attributes, 2);
        if (FAILED(result)) return result;
        const auto notify = Make<MediaNotify>();
        if (!notify) return E_OUTOFMEMORY;
        result = attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, notify.Get());
        if (FAILED(result)) return result;
        result = attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
        if (FAILED(result)) return result;
        if (createSource) {
            result = createSource(&aggregate_);
            if (FAILED(result)) return result;
            // The aggregate's default presentation descriptor has no duration.
            const auto timed = Make<TimedSource>(aggregate_.Get(), duration);
            if (!timed) return E_OUTOFMEMORY;
            const auto extension = Make<SplitSource>(timed.Get());
            if (!extension) return E_OUTOFMEMORY;
            result = attributes->SetUnknown(MF_MEDIA_ENGINE_EXTENSION, extension.Get());
            if (FAILED(result)) return result;
        }
        // Keep the prototype decoder independent of the game's immediate context.
        result = factory->CreateInstance(MF_MEDIA_ENGINE_DISABLE_LOCAL_PLUGINS, attributes.Get(), &engine_);
        if (FAILED(result)) return result;
        result = engine_->SetAutoPlay(FALSE);
        if (FAILED(result)) return result;
        const auto url = SysAllocString(aggregate_ ? splitSourceUrl : path.c_str());
        if (!url) return E_OUTOFMEMORY;
        result = engine_->SetSource(url);
        SysFreeString(url);
        if (FAILED(result)) return result;
        return engine_->Load();
    };
    hr = open();
    if (SUCCEEDED(hr)) {
        try { frameWorker_ = std::jthread([this](std::stop_token stop) { CaptureFrames(stop); }); }
        catch (...) { hr = E_OUTOFMEMORY; }
    }
    if (FAILED(hr)) Close();
    return hr;
}

void Playback::Close()
{
    if (frameWorker_.joinable()) {
        frameWorker_.request_stop();
        frameWorker_.join();
    }
    if (engine_) engine_->Shutdown();
    engine_.Reset();
    if (aggregate_) aggregate_->Shutdown();
    aggregate_.Reset();
    texture_.Reset();
    frame_.Reset();
    device_.Reset();
    frameRequested_ = framePending_ = false;
    frameRevision_ = 0;
    captureError_ = S_OK;
    pendingFrame_ = {};
    uploadFrame_ = {};
    width_ = height_ = 0;
    presentedTime_ = -1;
    if (started_) MFShutdown();
    started_ = false;
}

HRESULT Playback::MediaError() const
{
    if (!engine_) return E_UNEXPECTED;
    ComPtr<IMFMediaError> error;
    auto hr = engine_->GetError(&error);
    if (FAILED(hr) || !error) return hr;
    hr = error->GetExtendedErrorCode();
    return FAILED(hr) ? hr : E_FAIL;
}

HRESULT Playback::PrepareOutput(ID3D11Device* device, DWORD width, DWORD height)
{
    ComPtr<ID3D11Texture2D> frame;
    ComPtr<ID3D11ShaderResourceView> texture;
    D3D11_TEXTURE2D_DESC description{};
    description.Width = width;
    description.Height = height;
    description.MipLevels = description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    description.Usage = D3D11_USAGE_DYNAMIC;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    auto hr = device->CreateTexture2D(&description, nullptr, &frame);
    if (FAILED(hr)) return hr;
    hr = device->CreateShaderResourceView(frame.Get(), nullptr, &texture);
    if (FAILED(hr)) return hr;
    width_ = width;
    height_ = height;
    device_ = device;
    frame_ = std::move(frame);
    texture_ = std::move(texture);
    return S_OK;
}

HRESULT Playback::Seek(double seconds)
{
    if (!engine_) return E_UNEXPECTED;
    {
        std::lock_guard lock(frameMutex_);
        ++frameRevision_;
        frameRequested_ = framePending_ = false;
    }
    return engine_->SetCurrentTime(seconds);
}

void Playback::CaptureFrames(std::stop_token stop) noexcept
{
    const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialized)) { captureError_ = initialized; return; }
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    try {
        ComPtr<IWICImagingFactory> imaging;
        auto hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging));
        if (FAILED(hr)) { captureError_ = hr; return; }
        ComPtr<IWICBitmap> bitmap;
        DWORD bitmapWidth = 0, bitmapHeight = 0;
        CpuFrame work;
        const auto capture = [&]() -> HRESULT {
            auto result = MediaError();
            if (FAILED(result)) return result;
            if (engine_->GetReadyState() < MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA) return S_FALSE;
            result = engine_->OnVideoStreamTick(&work.time);
            if (result != S_OK) return result;
            result = engine_->GetNativeVideoSize(&work.width, &work.height);
            if (FAILED(result)) return result;
            if (!work.width || !work.height || work.width > 1920 || work.height > 1080) return E_INVALIDARG;
            if (!bitmap || work.width != bitmapWidth || work.height != bitmapHeight) {
                bitmap.Reset();
                result = imaging->CreateBitmap(work.width, work.height, GUID_WICPixelFormat32bppBGRA, WICBitmapCacheOnLoad, &bitmap);
                if (FAILED(result)) return result;
                bitmapWidth = work.width;
                bitmapHeight = work.height;
            }
            const RECT output{0, 0, static_cast<LONG>(work.width), static_cast<LONG>(work.height)};
            const MFARGB black{0, 0, 0, 255};
            result = engine_->TransferVideoFrame(bitmap.Get(), nullptr, &output, &black);
            if (result != S_OK) return result;
            const UINT stride = work.width * 4;
            work.pixels.resize(static_cast<size_t>(stride) * work.height);
            return bitmap->CopyPixels(nullptr, stride, static_cast<UINT>(work.pixels.size()), work.pixels.data());
        };
        while (!stop.stop_requested()) {
            uint64_t revision;
            {
                std::unique_lock lock(frameMutex_);
                if (!frameReady_.wait(lock, stop, [this] { return frameRequested_; }) || stop.stop_requested()) return;
                frameRequested_ = false;
                revision = frameRevision_;
            }
            hr = capture();
            std::lock_guard lock(frameMutex_);
            if (revision != frameRevision_) continue;
            if (FAILED(hr)) { captureError_ = hr; return; }
            if (hr == S_OK) {
                std::swap(work, pendingFrame_);
                framePending_ = true;
            }
        }
    } catch (...) { captureError_ = E_OUTOFMEMORY; }
}

HRESULT Playback::UpdateFrame(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!engine_ || !device || !context) return E_INVALIDARG;
    const auto failure = captureError_.load();
    if (FAILED(failure)) return failure;
    {
        std::lock_guard lock(frameMutex_);
        frameRequested_ = true;
        frameReady_.notify_one();
        if (!framePending_) return S_FALSE;
        framePending_ = false;
        std::swap(uploadFrame_, pendingFrame_);
    }
    const auto width = uploadFrame_.width, height = uploadFrame_.height;
    if (device_.Get() != device || width_ != width || height_ != height) {
        const auto hr = PrepareOutput(device, width, height);
        if (FAILED(hr)) return hr;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const auto hr = context->Map(frame_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr)) return hr;
    const size_t stride = width * 4;
    if (mapped.RowPitch == stride) std::memcpy(mapped.pData, uploadFrame_.pixels.data(), uploadFrame_.pixels.size());
    else {
        auto* output = static_cast<BYTE*>(mapped.pData);
        for (DWORD row = 0; row < height; ++row)
            std::memcpy(output + row * static_cast<size_t>(mapped.RowPitch), uploadFrame_.pixels.data() + row * stride, stride);
    }
    context->Unmap(frame_.Get(), 0);
    presentedTime_ = uploadFrame_.time;
    return S_OK;
}

}
