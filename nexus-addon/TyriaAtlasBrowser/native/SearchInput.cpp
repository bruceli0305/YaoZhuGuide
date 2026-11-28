#include "SearchInput.h"
#include <imm.h>
#include <ole2.h>
#include <algorithm>

namespace yaozhu {
namespace {
constexpr wchar_t kClassName[] = L"YaoZhuGuide.SearchInput";
constexpr UINT kRefresh = WM_APP + 1, kStop = WM_APP + 2;
constexpr COLORREF kBackground = RGB(28, 42, 52);
}

void SearchInput::Attach(HWND owner, HINSTANCE module)
{
    owner_ = owner;
    module_ = module;
}

bool SearchInput::Read(Query& query)
{
    const std::lock_guard lock(mutex_);
    if (!changed_) return false;
    changed_ = false;
    if (text_ == query) return false;
    query = text_;
    return true;
}

void SearchInput::Update(const Query& query, RECT bounds, int fontHeight, bool focus)
{
    if (!Available()) return;
    POINT origin{};
    if (!ClientToScreen(owner_, &origin)) { Hide(); return; }
    OffsetRect(&bounds, origin.x, origin.y);
    {
        const std::lock_guard lock(mutex_);
        if (!focus && visible_ && EqualRect(&bounds_, &bounds) && fontHeight_ == fontHeight) return;
        visible_ = true;
        bounds_ = bounds;
        fontHeight_ = fontHeight;
        if (focus) { focusPending_ = true; initial_ = query; }
    }
    if (focus && !worker_.joinable()) {
        try { worker_ = std::jthread([this](std::stop_token stop) { Run(stop); }); }
        catch (...) { failed_ = true; }
    } else if (const auto popup = popup_.load()) PostMessageW(popup, kRefresh, 0, 0);
}

void SearchInput::Hide()
{
    {
        const std::lock_guard lock(mutex_);
        if (!visible_) return;
        visible_ = focusPending_ = false;
    }
    if (const auto popup = popup_.load()) PostMessageW(popup, kRefresh, 0, 0);
}

void SearchInput::Stop()
{
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    const std::lock_guard lock(mutex_);
    visible_ = focusPending_ = changed_ = false;
    owner_ = nullptr;
    failed_ = false;
}

void SearchInput::Run(std::stop_token stop)
{
    const auto initialized = OleInitialize(nullptr);
    if (FAILED(initialized)) { failed_ = true; return; }
    WNDCLASSW type{};
    type.hInstance = module_;
    type.lpfnWndProc = PopupProc;
    type.lpszClassName = kClassName;
    type.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    const auto registered = RegisterClassW(&type);
    background_ = CreateSolidBrush(kBackground);
    // Keep the editor in its own input queue so unload can join it from the game thread.
    const auto popup = registered && background_ ? CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"", WS_POPUP | WS_CLIPCHILDREN,
        0, 0, 1, 1, nullptr, nullptr, module_, this) : nullptr;
    if (popup) {
        editor_ = CreateWindowExW(0, L"EDIT", L"", WS_VISIBLE | WS_CHILD | ES_AUTOHSCROLL,
            0, 0, 1, 1, popup, nullptr, module_, nullptr);
    }
    if (editor_) {
        SetWindowLongPtrW(editor_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        defaultEdit_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(editor_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
    }
    if (editor_ && defaultEdit_) {
        SendMessageW(editor_, EM_SETLIMITTEXT, 255, 0);
        SendMessageW(editor_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(7, 7));
        popup_ = popup;
        {
            const std::stop_callback quit(stop, [popup] { PostMessageW(popup, kStop, 0, 0); });
            if (!stop.stop_requested()) Apply();
            MSG message{};
            while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        popup_ = nullptr;
    } else failed_ = true;
    if (popup) DestroyWindow(popup);
    if (registered) UnregisterClassW(kClassName, module_);
    if (font_) DeleteObject(font_);
    if (background_) DeleteObject(background_);
    font_ = nullptr;
    background_ = nullptr;
    editor_ = nullptr;
    defaultEdit_ = nullptr;
    appliedFontHeight_ = 0;
    composing_ = editing_ = false;
    OleUninitialize();
}

void SearchInput::Apply()
{
    RECT bounds;
    Query initial;
    int fontHeight;
    bool visible, focus;
    {
        const std::lock_guard lock(mutex_);
        visible = visible_;
        focus = focusPending_;
        focusPending_ = false;
        bounds = bounds_;
        fontHeight = fontHeight_;
        if (focus) initial = initial_;
    }
    if (!visible) { Dismiss(true); return; }
    const auto popup = popup_.load();
    if (!editing_ && !focus) return;
    if (focus) {
        const auto foreground = GetForegroundWindow();
        if (!IsWindowVisible(owner_) || (foreground != owner_ && foreground != popup)) return;
        ActivateKeyboardLayout(GetKeyboardLayout(GetWindowThreadProcessId(owner_, nullptr)), 0);
    }
    SetWindowPos(popup, nullptr, bounds.left, bounds.top, std::max(1L, bounds.right - bounds.left),
        std::max(1L, bounds.bottom - bounds.top), SWP_NOACTIVATE | SWP_NOZORDER);
    if (fontHeight != appliedFontHeight_) {
        const auto next = CreateFontW(-fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        if (next) {
            SendMessageW(editor_, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
            if (font_) DeleteObject(font_);
            font_ = next;
            appliedFontHeight_ = fontHeight;
        }
    }
    if (!focus) return;
    std::array<wchar_t, 256> text{};
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, initial.data(), -1, text.data(), static_cast<int>(text.size()));
    editing_ = false;
    SetWindowTextW(editor_, text.data());
    const auto end = GetWindowTextLengthW(editor_);
    SendMessageW(editor_, EM_SETSEL, end, end);
    editing_ = true;
    ShowWindow(popup, SW_SHOWNOACTIVATE);
    if (!SetForegroundWindow(popup)) { Dismiss(false); return; }
    SetFocus(editor_);
    const auto language = PRIMARYLANGID(LOWORD(GetKeyboardLayout(0)));
    if (language == LANG_CHINESE || language == LANG_JAPANESE || language == LANG_KOREAN) {
        auto context = ImmGetContext(editor_);
        if (!context && ImmAssociateContextEx(editor_, nullptr, IACE_DEFAULT)) context = ImmGetContext(editor_);
        if (context) {
            DWORD conversion = 0, sentence = 0;
            ImmGetConversionStatus(context, &conversion, &sentence);
            ImmSetOpenStatus(context, TRUE);
            ImmSetConversionStatus(context, conversion | IME_CMODE_NATIVE, sentence);
            ImmReleaseContext(editor_, context);
        }
    }
}

void SearchInput::CommitText()
{
    if (!editing_ || composing_) return;
    std::array<wchar_t, 256> text{};
    GetWindowTextW(editor_, text.data(), static_cast<int>(text.size()));
    Query query{};
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), -1, query.data(),
        static_cast<int>(query.size()), nullptr, nullptr)) return;
    const std::lock_guard lock(mutex_);
    text_ = query;
    changed_ = true;
}

void SearchInput::Dismiss(bool restoreFocus)
{
    if (!editing_) return;
    CommitText();
    editing_ = composing_ = false;
    const auto popup = popup_.load();
    const auto foreground = GetForegroundWindow();
    ShowWindow(popup, SW_HIDE);
    if (restoreFocus && (foreground == popup || foreground == owner_) && IsWindowVisible(owner_))
        SetForegroundWindow(owner_);
}

LRESULT CALLBACK SearchInput::PopupProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<SearchInput*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case kRefresh: self->Apply(); return 0;
    case kStop: self->Dismiss(true); PostQuitMessage(0); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_CLOSE: self->Dismiss(true); return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) self->Dismiss(false);
        break;
    case WM_SIZE:
        if (self->editor_) MoveWindow(self->editor_, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
        return 0;
    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE) self->CommitText();
        return 0;
    case WM_CTLCOLOREDIT: {
        const auto dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(234, 242, 246));
        SetBkColor(dc, kBackground);
        return reinterpret_cast<LRESULT>(self->background_);
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK SearchInput::EditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* self = reinterpret_cast<SearchInput*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_IME_STARTCOMPOSITION) self->composing_ = true;
    if (message == WM_CHAR && !self->composing_ && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
        self->Dismiss(true);
        return 0;
    }
    if (message == WM_KEYDOWN && wParam == 'A' && GetKeyState(VK_CONTROL) < 0 && !self->composing_) {
        SendMessageW(window, EM_SETSEL, 0, -1);
        return 0;
    }
    const auto result = CallWindowProcW(self->defaultEdit_, window, message, wParam, lParam);
    if (message == WM_IME_ENDCOMPOSITION) { self->composing_ = false; self->CommitText(); }
    return result;
}

}
