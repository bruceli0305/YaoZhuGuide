#pragma once

#include "Bilibili.h"
#include <filesystem>

namespace yaozhu {
enum class NetworkHostState { Installing, Ready, Unavailable };
void PrepareNetworkHost(std::filesystem::path directory, HMODULE module);
void StopNetworkHost();
NetworkHostState NetworkHostStatus();

BilibiliLogin NetworkLogin(std::wstring_view key, atlas_browser::MediaRoute route, bool* connectionFailed = nullptr);
std::optional<RemoteTracks> NetworkTracks(std::string_view bvid, unsigned part, std::wstring_view cookie,
    const atlas_browser::MediaTransport& transport, uint64_t generation, unsigned& http, unsigned preferredHeight,
    bool* connectionFailed = nullptr);
atlas_browser::MediaBytes NetworkMedia(const atlas_browser::MediaRead& read, atlas_browser::MediaRoute route);
}
