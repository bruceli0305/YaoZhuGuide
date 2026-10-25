#pragma once
#include <WebView2.h>
#include <string>
#include <cstdint>
#include <optional>

namespace atlas_browser
{
inline constexpr UINT_PTR kPlaybackTimer = 2001;
// All WebView2/WinRT objects stay on the browser STA. Only bounded HTTP byte
// reads run on the two joined native workers. Shutdown drains every deferral.
HRESULT InitializePlayback(ICoreWebView2Environment* environment, const std::wstring& home);
void ClosePlayback();
void TickPlayback();
bool OpenPlaybackLink(const std::wstring& uri);
void ReturnToGuide();
void LoginToBilibili();
void RetryPlayback();
bool IsBilibiliLoginUrl(const std::wstring& uri);
bool HandleBilibiliLoginPopup(const std::wstring& uri);
const std::wstring& BilibiliNickname();
std::wstring ParseBilibiliNickname(const std::wstring& response);
// nullopt means unverified/failed, empty means confirmed signed out.
std::optional<std::wstring> ParseBilibiliAccount(const std::wstring& response);

struct PlaybackLink { std::wstring bvid; unsigned part = 1; };
bool ParsePlaybackLink(const std::wstring& uri, PlaybackLink& link);
bool IsPlaybackMediaUrl(const std::wstring& uri);
bool ParseMediaRange(const std::wstring& header, uint64_t& start, uint64_t& end);
}
