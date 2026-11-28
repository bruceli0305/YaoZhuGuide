#pragma once

#include <d3d11.h>
#include <mfmediaengine.h>
#include <wrl/client.h>
#include "RemotePlayback.h"
#include <functional>
#include <string>

namespace yaozhu {

// Local verification of Media Foundation's frame-server mode.
class Playback {
public:
    Playback() = default;
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;
    ~Playback();
    HRESULT OpenLocal(const std::wstring& path, const std::wstring& audioPath = {}, UINT64 duration = 0);
    HRESULT OpenRemote(const RemoteTracks& tracks, const std::shared_ptr<atlas_browser::MediaTransport>& transport);
    void Close();
    HRESULT Seek(double seconds);
    HRESULT UpdateFrame(ID3D11Device* device, ID3D11DeviceContext* context);
    IMFMediaEngine* Engine() const { return engine_.Get(); }
    ID3D11ShaderResourceView* Texture() const { return texture_.Get(); }
    SIZE FrameSize() const { return {static_cast<LONG>(width_), static_cast<LONG>(height_)}; }
    HRESULT MediaError() const;
    LONGLONG PresentedTime() const { return presentedTime_; }

private:
    using CreateSource = std::function<HRESULT(IMFMediaSource**)>;
    struct CpuFrame {
        std::vector<BYTE> pixels;
        DWORD width = 0, height = 0;
        LONGLONG time = -1;
    };
    HRESULT Open(const std::wstring& path, UINT64 duration, const CreateSource& createSource);
    HRESULT PrepareOutput(ID3D11Device* device, DWORD width, DWORD height);
    void CaptureFrames(std::stop_token stop) noexcept;
    bool started_ = false;
    DWORD width_ = 0, height_ = 0;
    LONGLONG presentedTime_ = -1;
    Microsoft::WRL::ComPtr<IMFMediaEngine> engine_;
    Microsoft::WRL::ComPtr<IMFMediaSource> aggregate_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> frame_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_;
    std::mutex frameMutex_;
    std::condition_variable_any frameReady_;
    bool frameRequested_ = false, framePending_ = false;
    uint64_t frameRevision_ = 0;
    CpuFrame pendingFrame_, uploadFrame_;
    std::atomic<HRESULT> captureError_ = S_OK;
    std::jthread frameWorker_;
};

}
