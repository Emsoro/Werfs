// SPDX-License-Identifier: MIT
//
// Win32 IME plumbing.
//
// This is the platform half of text composition: it turns WM_IME_* messages into calls on
// the focused TextBox, and it moves the candidate window to follow the caret.
//
// One decision matters more than the rest and is worth stating: we call
// ImmAssociateContext / ImmSetCompositionWindow by hand rather than hosting a native EDIT
// control. The "native EDIT island" the plan mentioned as a fallback would have worked, but
// it would have meant the editor's text field was a different control from every other text
// field in the framework -- a second code path for focus, painting, scrolling and theming,
// for one feature. Talking to the IME directly keeps ONE text field.
//
// What this file deliberately does NOT do: draw the composition itself. The IME client
// (Microsoft Pinyin, Microsoft IME) draws its own candidate list in its own window. We only
// position it. Drawing candidates ourselves would mean reimplementing every IME's UI.
#include "TextInput.h"

#include "Widget.h" // the pipeline talks to the focused widget's composition contract

#include <windows.h>
#include <imm.h>

#include <cstring>
#include <string>

#pragma comment(lib, "imm32.lib")

namespace wui {

namespace {

// Clears the "already positioning" flag on every exit path.
struct ReentryGuard {
    bool& flag;
    explicit ReentryGuard(bool& f) : flag(f) { flag = true; }
    ~ReentryGuard() { flag = false; }
    ReentryGuard(const ReentryGuard&) = delete;
    ReentryGuard& operator=(const ReentryGuard&) = delete;
};

// Converts a DIP caret rect into the IMESetCompositionWindow form. IMM window positions
// are CLIENT pixels of the target window -- NOT screen coordinates -- so the only
// conversion needed is DIP -> physical pixels. (Adding ClientToScreen here shifted the
// candidate list by the window's whole screen origin: down and right by wherever the
// window happened to sit.)
void ApplyCaretToIme(HWND hwnd, const CompositionCaret& caret) {
    if (hwnd == nullptr) return;
    HIMC context = ImmGetContext(hwnd);
    if (context == nullptr) return;

    const UINT dpi = GetDpiForWindow(hwnd);
    const float scale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;

    COMPOSITIONFORM form{};
    // CFS_POINT is enough for most IMEs and is what keeps the candidate list anchored to the
    // caret rather than to the field's corner. CFS_FORCE_POSITION is added because some IMEs
    // ignore CFS_POINT alone when the composition has not started yet.
    form.dwStyle = CFS_POINT | CFS_FORCE_POSITION;
    form.ptCurrentPos.x = static_cast<LONG>(caret.x * scale);
    form.ptCurrentPos.y = static_cast<LONG>(caret.y * scale);
    ImmSetCompositionWindow(context, &form);

    // The candidate list needs its own position; without it some IMEs put the list at
    // the top left of the screen. CFS_CANDIDATEPOS takes the list's top-left, so it
    // must be one line BELOW the composition caret or the list covers the field.
    const Point candidatePos = ImeCandidatePosition(caret);
    CANDIDATEFORM candidate{};
    candidate.dwIndex = 0;
    candidate.dwStyle = CFS_CANDIDATEPOS;
    candidate.ptCurrentPos.x = static_cast<LONG>(candidatePos.x * scale);
    candidate.ptCurrentPos.y = static_cast<LONG>(candidatePos.y * scale);
    ImmSetCandidateWindow(context, &candidate);

    ImmReleaseContext(hwnd, context);
}

class Win32TextInputService final : public ITextInputService {
public:
    void MoveCandidateWindow(const CompositionCaret& caret) override {
        if (hwnd_ == nullptr) return;
        // ImmSetCompositionWindow and ImmSetCandidateWindow are not silent setters: the IME
        // answers each one with WM_IME_NOTIFY (IMN_SETCOMPOSITIONWINDOW / IMN_SETCANDIDATEPOS)
        // and it dispatches that message SYNCHRONOUSLY, from inside the ImmSet* call, before
        // the call returns. A host that repositions the window from that notification
        // therefore re-enters this function from inside itself, and the reply to the nested
        // call re-enters again. Microsoft Pinyin does exactly this: one "zhong" grew the
        // stack ~760 frames deep and the process died with 0xC00000FD (stack overflow).
        //
        // The placement is one operation, so a nested request has nothing left to say -- the
        // outer call is already positioning the caret it was asked about. Guarding here
        // rather than in the host keeps every host safe, including a future one that makes
        // the same reasonable-looking mistake.
        if (positioning_) return;
        ReentryGuard guard(positioning_);
        // The default IME window paints the composition string at our caret if we tell it
        // where the caret is; without this call the IME draws at the field's origin.
        ApplyCaretToIme(hwnd_, caret);
    }

    void SetCompositionEnabled(bool enabled) override {
        if (hwnd_ == nullptr) return;
        HIMC context = ImmGetContext(hwnd_);
        if (context == nullptr) return;
        ImmSetOpenStatus(context, enabled ? TRUE : FALSE);
        ImmReleaseContext(hwnd_, context);
    }

    void Attach(HWND hwnd) { hwnd_ = hwnd; }

private:
    HWND hwnd_ = nullptr;
    bool positioning_ = false;
};

class Win32ClipboardService final : public IClipboardService {
public:
    std::wstring GetText() override {
        if (!OpenClipboard(nullptr)) return {};
        HANDLE data = GetClipboardData(CF_UNICODETEXT);
        if (data == nullptr) {
            CloseClipboard();
            return {};
        }
        std::wstring result;
        wchar_t* text = static_cast<wchar_t*>(GlobalLock(data));
        if (text != nullptr) {
            result = text;
            GlobalUnlock(data);
        }
        CloseClipboard();
        return result;
    }

    bool SetText(const std::wstring& text) override {
        if (!OpenClipboard(nullptr)) return false;
        if (!EmptyClipboard()) {
            CloseClipboard();
            return false;
        }
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory == nullptr) {
            CloseClipboard();
            return false;
        }
        wchar_t* destination = static_cast<wchar_t*>(GlobalLock(memory));
        if (destination != nullptr) {
            std::memcpy(destination, text.c_str(), bytes);
            GlobalUnlock(memory);
        }
        if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
            GlobalFree(memory);
            CloseClipboard();
            return false;
        }
        CloseClipboard();
        return true;
    }
};

Win32ClipboardService& ClipboardService() {
    static Win32ClipboardService service;
    return service;
}

Win32TextInputService& Service() {
    static Win32TextInputService service;
    return service;
}

// One composition message at a time.
//
// The guard has to wrap the whole WM_IME_* handler, not just the positioning call:
// ImmSet* is answered with WM_IME_NOTIFY synchronously, from inside the call, and a
// nested reply must not run the state machine again (the nested ENDCOMPOSITION, for
// one, would cancel the preview the outer call is still building).
class ImeScope {
public:
    explicit ImeScope(bool& busy) : busy_(busy), active_(!busy) {
        if (active_) busy_ = true;
    }
    ~ImeScope() {
        if (active_) busy_ = false;
    }
    bool Active() const { return active_; }
    ImeScope(const ImeScope&) = delete;
    ImeScope& operator=(const ImeScope&) = delete;

private:
    bool& busy_;
    bool active_;
};

// Reads a composition or result string out of the IME context.
//
// The two-pass ImmGetCompositionStringW is the documented contract: ask for the size,
// then ask for the bytes. It returns the length in BYTES, not characters, which is the
// usual source of buffer overruns here.
std::wstring ReadCompositionString(HWND hwnd, DWORD which) {
    HIMC context = ImmGetContext(hwnd);
    if (context == nullptr) return {};
    const LONG bytes = ImmGetCompositionStringW(context, which, nullptr, 0);
    std::wstring result;
    if (bytes > 0) {
        result.resize(static_cast<size_t>(bytes) / sizeof(wchar_t));
        ImmGetCompositionStringW(context, which, result.data(), bytes);
    }
    ImmReleaseContext(hwnd, context);
    return result;
}

class Win32ImePipeline final : public ImePipeline {
public:
    Win32ImePipeline(HWND hwnd, IImeHost* host) : hwnd_(hwnd), host_(host) {}

    void Start() override {
        ImeScope scope(busy_);
        if (!scope.Active()) return; // nested echo from our own ImmSet*
        // Position the candidate window BEFORE the composition begins. If the first
        // position is wrong the list appears in a corner of the screen and never
        // recovers, because many IMEs only reposition on subsequent updates.
        UpdatePosition();
    }

    void Compose(unsigned long long flags) override {
        ImeScope scope(busy_);
        if (!scope.Active()) return;
        // GCS_RESULTSTR: the user picked a candidate. That is a real edit.
        // GCS_COMPSTR:   the string is still being built. That is a preview.
        // Both can arrive together, and the result must win.
        WidgetPtr focused = host_ ? host_->ImeFocus() : nullptr;
        if (focused) {
            if (flags & GCS_RESULTSTR) {
                focused->CommitComposition(ReadCompositionString(hwnd_, GCS_RESULTSTR));
            } else if (flags & GCS_COMPSTR) {
                focused->SetComposition(ReadCompositionString(hwnd_, GCS_COMPSTR));
            }
        }
        UpdatePosition();
    }

    void End() override {
        ImeScope scope(busy_);
        if (!scope.Active()) return;
        // The IME finished or gave up. If it never sent a result string, the preview
        // must not be left on screen looking like committed text.
        if (WidgetPtr focused = host_ ? host_->ImeFocus() : nullptr) {
            if (focused->Composing()) focused->CancelComposition();
        }
    }

    void Notify(unsigned notification) override {
        ImeScope scope(busy_);
        if (!scope.Active()) return;
        // Only the candidate-list notifications report something that actually moved.
        // IMN_SETCOMPOSITIONWINDOW / IMN_SETCANDIDATEPOS are the IME echoing back the
        // ImmSet* calls UpdatePosition just made; repositioning on those re-enters
        // UpdatePosition from inside itself. The service refuses the nested call, but
        // not asking for the echo keeps the intent clear: we move the list because the
        // user's composition changed, not because we moved it ourselves.
        if (notification == IMN_OPENCANDIDATE || notification == IMN_CHANGECANDIDATE) {
            UpdatePosition();
        }
    }

private:
    void UpdatePosition() {
        ITextInputService* service = TextInputSystem::Get();
        WidgetPtr focused = host_ ? host_->ImeFocus() : nullptr;
        // A widget that cannot describe its caret leaves the candidate window where it
        // was, which is the right failure: a stale position beats no IME at all.
        if (service == nullptr || !focused) return;
        service->MoveCandidateWindow(focused->ImeCaret());
    }

    HWND hwnd_ = nullptr;
    IImeHost* host_ = nullptr;
    bool busy_ = false;
};

} // namespace

// Installs the service for the life of the window. Called by the host once it has an HWND.
ITextInputService* CreateWin32TextInputService(void* hwnd) {
    Service().Attach(static_cast<HWND>(hwnd));
    return &Service();
}

IClipboardService* CreateWin32ClipboardService() { return &ClipboardService(); }

std::unique_ptr<ImePipeline> CreateWin32ImePipeline(void* hwnd, IImeHost* host) {
    if (hwnd == nullptr || host == nullptr) return nullptr;
    return std::make_unique<Win32ImePipeline>(static_cast<HWND>(hwnd), host);
}

} // namespace wui
