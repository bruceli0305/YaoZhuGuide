#pragma once

#include <Windows.h>
#include <array>
#include <atomic>
#include <mutex>
#include <thread>

namespace yaozhu {

class SearchInput {
public:
    using Query = std::array<char, 768>;

    void Attach(HWND owner, HINSTANCE module);
    bool Available() const { return owner_ && !failed_.load(); }
    bool Read(Query& query);
    void Update(const Query& query, RECT bounds, int fontHeight, bool focus);
    void Hide();
    void Stop();

private:
    static LRESULT CALLBACK PopupProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK EditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Run(std::stop_token stop);
    void Apply();
    void CommitText();
    void Dismiss(bool restoreFocus);

    HWND owner_ = nullptr;
    HINSTANCE module_ = nullptr;
    std::atomic<HWND> popup_ = nullptr;
    std::atomic_bool failed_ = false;
    std::mutex mutex_;
    RECT bounds_{};
    int fontHeight_ = 14;
    bool visible_ = false, focusPending_ = false, changed_ = false;
    Query initial_{}, text_{};
    HWND editor_ = nullptr;
    WNDPROC defaultEdit_ = nullptr;
    HFONT font_ = nullptr;
    HBRUSH background_ = nullptr;
    int appliedFontHeight_ = 0;
    bool composing_ = false, editing_ = false;
    std::jthread worker_;
};

}
