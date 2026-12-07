#pragma once

#include "RemotePlayback.h"
#include <optional>
#include <string_view>

namespace yaozhu {

enum class BilibiliLoginState { Waiting, Scanned, Expired, SignedIn, Error };

struct BilibiliAccount {
    uint64_t uid = 0;
    std::string nickname;
};

struct BilibiliLogin {
    BilibiliLoginState state = BilibiliLoginState::Error;
    std::string link;
    std::wstring key;
    std::wstring cookie;
    BilibiliAccount account;
};

BilibiliLogin StartBilibiliLogin(atlas_browser::MediaRoute route = atlas_browser::MediaRoute::Direct, bool* connectionFailed = nullptr);
BilibiliLogin PollBilibiliLogin(std::wstring_view key, atlas_browser::MediaRoute route = atlas_browser::MediaRoute::Direct);
bool ProbeBilibiliDns(std::wstring_view referenceAddress = {});
std::optional<RemoteTracks> FetchBilibiliTracks(std::string_view video, unsigned part, std::wstring_view cookie,
    const atlas_browser::MediaTransport* transport = nullptr, uint64_t generation = 0, unsigned* failedHttpStatus = nullptr,
    unsigned preferredHeight = 0, bool* connectionFailed = nullptr);

}
