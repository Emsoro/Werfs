// SPDX-License-Identifier: MIT
//
// Text composition: the state between "the user pressed a key" and "a character exists".
//
// This exists because the framework draws its own text fields, so there is no native EDIT
// control to hand a Chinese or Japanese IME to. With a native edit box the OS owns the
// whole interaction; here the IME talks to US and we have to model the middle state
// ourselves.
//
// The three states a composition moves through:
//
//   composing   the IME is building a string ("zhong"), nothing is committed yet.
//               The field shows this text as a PREVIEW -- it is not in the value.
//   committed   the user picked a candidate ("中"). This replaces the composition in the
//               field and IS a real edit, so it writes the Text slot.
//   cancelled   the user pressed Escape or clicked away. The preview vanishes and the
//               value is untouched.
//
// Why the preview is not just "insert as you go": the composition changes on every
// keystroke (zhong -> zhongg -> zhongguo), so writing it into the value would fire the
// binding and the ViewModel on each character and require us to retract them on cancel.
// Keeping it separate means the value only ever sees committed characters.
//
// The service interface exists so this logic is testable with no IME installed: a headless
// harness drives composition text directly and asserts the slot never sees the preview.
#pragma once

#include "Core.h"

#include <string>

namespace wui {

// Where the candidate window should appear, in WINDOW coordinates (DIPs, already
// corrected for ancestor scroll). The host scales these DIPs to physical CLIENT
// pixels, which is the space IMM expects; no ClientToScreen is involved.
struct CompositionCaret {
    float x = 0.0f;
    float y = 0.0f;
    float lineHeight = 16.0f;
};

// Candidate-list top-left in the same window/DIP space as the caret. It sits one
// line BELOW the caret: placing it at the caret itself makes Microsoft Pinyin cover
// the field it is composing in.
Point ImeCandidatePosition(const CompositionCaret& caret);

// Implemented by the platform layer (Win32 IME) and by the headless harness.
class ITextInputService {
public:
    virtual ~ITextInputService() = default;

    // Moves the candidate window to follow the caret. Called on every composition update:
    // a candidate list that stays where the composition started ends up floating over the
    // wrong word as the user keeps typing.
    virtual void MoveCandidateWindow(const CompositionCaret& caret) = 0;

    // Optional: tells the platform whether a composition is needed at all. A field inside a
    // password box or a numeric box should not offer a candidate window.
    virtual void SetCompositionEnabled(bool enabled) { (void)enabled; }
};

class TextInputSystem {
public:
    static void Set(ITextInputService* service);
    static ITextInputService* Get();
};

// Clipboard is another platform service: the framework owns selection and the
// text buffer, while the host owns the system clipboard.
class IClipboardService {
public:
    virtual ~IClipboardService() = default;
    virtual std::wstring GetText() = 0;
    virtual bool SetText(const std::wstring& text) = 0;
};

class ClipboardSystem {
public:
    static void Set(IClipboardService* service);
    static IClipboardService* Get();
};

// The framework does not depend on Win32, so the platform service is created through this
// factory: declared here with a void* handle to keep windows.h out of the framework headers,
// defined in ImageWin32-style platform code.
ITextInputService* CreateWin32TextInputService(void* hwnd);
IClipboardService* CreateWin32ClipboardService();

// ---------------------------------------------------------------------------
// IME message pipeline: WM_IME_* end to end.
//
// Windows delivers one composition as four separate messages, and three details are
// what make them work -- all three are easy to lose when this code is copied into a
// host, which is exactly what happened to the first downstream consumer of Werfs:
//   * the candidate window must be placed BEFORE the first composition, because most
//     IMEs only reposition on later updates (otherwise the list appears in a corner);
//   * a result string and a preview can arrive in the SAME message, and the result
//     must win;
//   * everything sent back to the IME (ImmSet*) is answered SYNCHRONOUSLY from inside
//     the call, so a handler that re-enters itself has to be refused -- Microsoft
//     Pinyin recursed until the stack overflowed.
//
// The host owns the window and routes four messages; this object owns the state
// machine. Widget-side composition calls (SetComposition / CommitComposition /
// CancelComposition / ImeCaret) are unchanged.
// ---------------------------------------------------------------------------

// What the pipeline needs back from its host.
class IImeHost {
public:
    virtual ~IImeHost() = default;
    // The widget that currently owns keyboard focus, or null. Returned as a shared
    // pointer: a composition handler can make the focused widget destroy itself, so the
    // pipeline has to hold it for the length of the message.
    virtual std::shared_ptr<Widget> ImeFocus() = 0;
};

class ImePipeline {
public:
    virtual ~ImePipeline() = default;
    // WM_IME_STARTCOMPOSITION.
    virtual void Start() = 0;
    // WM_IME_COMPOSITION; `flags` is the message's lParam (GCS_RESULTSTR / GCS_COMPSTR).
    virtual void Compose(unsigned long long flags) = 0;
    // WM_IME_ENDCOMPOSITION: drop a preview that was never committed.
    virtual void End() = 0;
    // WM_IME_NOTIFY; `notification` is the message's wParam (IMN_*).
    virtual void Notify(unsigned notification) = 0;
};

// `hwnd` is opaque here for the same reason CreateWin32TextInputService takes void*.
// Passing a null host is a programming error, not a supported mode.
std::unique_ptr<ImePipeline> CreateWin32ImePipeline(void* hwnd, IImeHost* host);

} // namespace wui
