#pragma once
#include <Windows.h>
#include <wrl.h>
#include <WebView2.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include "resource.h"
#include "BrowserPlayback.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace atlas_browser
{
inline constexpr wchar_t kAddonDisplayName[] = L"小夭竺宝典";
extern HMODULE g_module;
extern std::atomic_bool g_shutdownRequested;
extern std::atomic_bool g_initializationComplete;
extern std::atomic<HWND> g_browserWindow;
extern HWND g_accountLabel;
extern std::atomic_int g_opacityPercent;
void ApplyWindowOpacity(HWND window, int opacityPercent);
void PersistConfiguredOpacity();
extern ComPtr<ICoreWebView2> g_webView;
void LayoutWindow(HWND window);
void SetBrowserStatus(HWND window, const wchar_t* status);
void LogPlaybackDiagnostic(const wchar_t* message);
void FinishInitialization();
}
