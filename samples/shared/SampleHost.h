// SPDX-License-Identifier: MIT
// Sample entry point: markup delivery, and the options a page can set.
//
// A sample provides three things and gets a running window:
//   1. the WAML payload (an RCDATA id, or a relative path for debug builds)
//   2. a ViewModel factory
//   3. a title
//
// The Win32 side of this -- window class, render target, DPI, input, IME, frame
// pump, borderless chrome -- is framework code now: wui::AppWindow
// (framework/src/platform/AppWindow.h). It used to live here, and the first
// downstream consumer copied the file and then let it drift, which is why it is
// no longer a sample. What remains here is the part that is genuinely per-app:
// which markup to load and how to report a self test.
#pragma once

// HostOptions hands an HINSTANCE through to the framework, so the windows header
// has to be visible here. NOMINMAX / WIN32_LEAN_AND_MEAN are set by the build, and
// AppWindow.h removes winuser.h's DrawText macro before any framework header is
// parsed.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// winuser.h maps DrawText onto DrawTextW under UNICODE. PaintCtx declares a
// method with that name, so the macro must be removed before any framework
// header is parsed -- otherwise every `override` of PaintCtx::DrawText turns
// into DrawTextW and stops overriding anything. This has to happen in the
// header, not just the .cpp, because this header is what pulls <windows.h> in
// ahead of Core.h.
#undef DrawText

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Core.h"

namespace wui {
class AppWindow;
class Widget;
} // namespace wui

namespace sample {

enum class MarkupSource {
    Resource, // release: RCDATA payload compiled into the exe
    File,     // debug: read from disk, honouring WUI_WAML_DIR / exe-relative search
};

struct HostOptions {
    // Where the markup comes from. PrefersLooseWamlFiles() already reports the
    // build configuration; the host uses that unless an explicit path wins.
    const wchar_t* resourceType = L"WAML_DOC";
    int resourceId = 0;
    // Relative path used in loose-file mode, e.g. "samples\\list\\List.waml".
    std::string relativePath;
    // Explicit markup file, bypassing the resource/loose-file switch. Used by
    // the Python sample: its markup travels next to main.py in both run modes.
    std::string markupPath;
    // Shown in the title bar next to the version.
    std::wstring title = L"Werfs sample";
    // Icon loaded from the host executable's resources and shown in the title
    // bar and taskbar. 0 keeps the system default application icon.
    int iconResourceId = 0;
    // Initial window size in DIPs. Sizing in DIPs keeps the layout the same
    // apparent size on 100% and 200% displays.
    float widthDip = 420.0f;
    float heightDip = 560.0f;

    // --- page-drawn window chrome -------------------------------------------
    //
    // A borderless window: the client area covers the whole window, so the page
    // draws its own title bar. This is a HOST capability rather than a page trick
    // because the parts Windows owns -- snap, resize edges, double-click to
    // maximise, the DWM shadow -- cannot be re-implemented correctly from inside
    // the widget tree. The page owns only the pixels and the buttons.
    bool borderless = false;
    // Height of the drag strip measured from the top edge, in DIPs. Zero leaves a
    // borderless window with no drag area at all.
    float titleBarHeightDip = 0.0f;
    // Asked for every hit test inside the drag strip, in client DIPs: return false
    // where the page drew an interactive control, so the click reaches the button
    // instead of starting a window drag. Empty means "the whole strip drags".
    std::function<bool(const wui::Point&)> titleBarDragTest;

    // Keyboard shortcuts: "Ctrl+S" -> the command to run. Dispatch order is
    // focused control first, then this table, so Ctrl+S in a TextBox is handled
    // by the box if the box wants it and reaches the table otherwise.
    //
    // A table rather than WAML attributes because shortcuts are application-wide:
    // two controls declaring the same chord would otherwise both fire, and the
    // one that fired would depend on tree order.
    std::vector<std::pair<std::wstring, wui::RefPtr>> accelerators;

    // Optional palette provider. Apps that need their own colours return one of
    // their own palettes each frame (so runtime theme switches still work);
    // samples leave this null and get the framework Light/Dark palettes.
    std::function<const wui::ThemePalette*()> paletteProvider;

    // Name of a bool ViewModel property that drives the theme: true = dark.
    // The host subscribes to it, so a page can switch themes with an ordinary
    // binding/command and never has to know that a host (or Win32) exists. Empty
    // means "stay on the initial theme". A missing property is a startup error,
    // not a silently ignored setting.
    std::wstring themeProperty;

    // Called once per frame with the real elapsed time in seconds, before the repaint
    // decision. This is what a LIVE page needs: animations advance on their own, but
    // "append a sample every 16 ms and repaint" is application behaviour the host
    // cannot guess. Returning true means "I changed something, repaint me".
    //
    // The host clamps and measures the delta; a page that reads a clock itself would
    // drift from the frame it is drawing.
    std::function<bool(float)> onFrame;

    // Called with the full path list when files are dragged onto the window.
    // The host only owns the shell plumbing (DragAcceptFiles/WM_DROPFILES);
    // deciding what to open stays with the app.
    // Called once after the main WAML tree is instantiated AND its root
    // DataContext is attached, before the first measure/paint. Apps that compose
    // a second WAML document with a different ViewModel use this hook to attach
    // it to a named ContentHost; the host remains the only owner of the root.
    std::function<void(wui::Widget*)> onRootCreated;

    // Called once after the window exists and before markup is compiled. This is what
    // a sample needs to reach HOST capabilities the ViewModel cannot see -- switching
    // a registered theme by id, for example.
    std::function<void(wui::AppWindow&)> onWindowReady;

    // Called when the user tries to close the window. Return false to cancel
    // (for example after an "unsaved changes" prompt).
    std::function<bool()> onClosing;
    std::function<void(const std::vector<std::wstring>&)> onFilesDropped;
    // A PDF dropped onto the exe icon arrives as a bare command-line argument,
    // which by convention is a WAML path. Give the host a chance to consume it
    // first (open the document); return true to skip the WAML interpretation.
    std::function<bool(const std::wstring&)> onLaunchFile;

    // Where to remember the window rectangle between runs. Empty (the default)
    // keeps no state, which is what every sample wants until it opts in; a self
    // test always runs as if empty so it cannot inherit a previous run's window.
    std::wstring placementPath;
};

// Runs the sample until the window closes. `makeVm` returns the root
// DataContext; it may be null for a purely static page.
//
// Returns a process exit code: 0 on success, non-zero when the markup failed to
// load or compile, or when --selftest was requested and failed.
int RunSample(HINSTANCE instance,
              const HostOptions& options,
              std::shared_ptr<wui::RefObject> (*makeVm)());

// Convenience: the same, but with a VM the caller already built.
int RunSample(HINSTANCE instance,
              const HostOptions& options,
              std::shared_ptr<wui::RefObject> vm);

// Releases the host's long-lived globals (widget tree, ViewModel, D2D objects).
// An embedded interpreter needs this before Py_FinalizeEx: a ViewModel bridge
// can hold PyObject references, and those must be dropped while Python lives.
// Ordinary samples never need it -- process exit reclaims everything.
void Shutdown();

} // namespace sample
