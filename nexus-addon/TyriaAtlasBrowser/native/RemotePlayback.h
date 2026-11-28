#pragma once

#include "../BrowserMediaTransport.h"
#include <mfidl.h>

namespace yaozhu {

inline constexpr wchar_t kRemotePreviewReferer[] = L"https://www.bilibili.com/video/BV1mVee6cEgo/?p=1";

struct RemoteTracks {
    std::wstring video, audio;
    uint64_t durationMs = 0;
    unsigned height = 0;
    std::wstring referer = kRemotePreviewReferer;
    std::vector<unsigned> qualities{};
};

bool ValidRemoteTracks(const RemoteTracks& tracks);
HRESULT OpenRemoteTracks(const std::shared_ptr<atlas_browser::MediaTransport>& transport,
    const RemoteTracks& tracks, IMFMediaSource** video, IMFMediaSource** audio);

}
