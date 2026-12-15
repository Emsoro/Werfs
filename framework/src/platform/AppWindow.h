// SPDX-License-Identifier: MIT
//
// Framework-level application window.
//
// Every app that hosts a widget tree needs the same Win32 plumbing: class
// registration, a render target that survives WM_SIZE and device loss, DPI
// conversion, pointer/keyboard/IME dispatch, a 16 ms frame pump, and -- for a
// page-drawn frame -- WM_NCCALCSIZE / WM_NCHITTEST / WM_GETMINMAXINFO. That code
// used to live in samples/shared/SampleHost.cpp, which meant the first
// downstream consumer copied it and the copies drifted: Jmark's lost
// WM_IME_NOTIFY and its re-entrancy guard, and it re-created a D2D bitmap per
// DrawBitmap. A sample is not a place where framework behaviour can be fixed.
//
// This is that host as a framework object. The app supplies a widget tree, a
// palette and a few hooks; AppWindow owns the HWND and everything that talks to
// Windows. Markup loading is deliberately NOT here: which WAML payload to load
// (or whether to use WAML at all) is application policy, and an app that builds
// its tree in C++ must be able to use this too.
//
// The header stays free of <windows.h>: HINSTANCE/HWND cross the boundary as
// void*, the same convention CreateWin32ImePipeline uses.
#pragma once

// winuser.h maps DrawText onto DrawTextW. PaintCtx declares a method with that
// name, so leaving the macro in place would rename every `override` in the
// render backend and silently stop it overriding anything. This header is
// included after <windows.h> by some consumers, so the macro is removed here
// rather than asking each of them to remember.
#ifdef DrawText
#undef DrawText
#endif

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Core.h"

namespace wui {

class Widget;
class ITextService;
class RefObject;
class FrameTelemetry;

// What an app asks for: properties of the WINDOW, never seen by the page.
struct WindowDesc {
    // Shown in the title bar. Titles name the app, not the build: a version
    // belongs in VERSIONINFO and the README, where it does not cover the page.
    std::wstring title = L"Werfs";
    // Icon from the host executable's resources, used for the title bar and the
    // taskbar. 0 keeps the default application icon.
    int iconResourceId = 0;
    // Initial size in DIPs, so the layout has the same apparent size at 100% and
    // at 200%. Physical pixels would be cramped or huge on the other display.
    float widthDip = 420.0f;
    float heightDip = 560.0f;
    // Smallest size the user may drag the window to, in DIPs. A borderless window
    // has no frame to stop them, so the floor has to be stated.
    float minWidthDip = 360.0f;
    float minHeightDip = 240.0f;

    // --- page-drawn window chrome -------------------------------------------
    //
    // A borderless window: the client area covers the whole window, so the page
    // draws its own title bar. This is a WINDOW capability rather than a page
    // trick because the parts Windows owns -- snap, resize edges, double-click
    // to maximise, the DWM shadow -- cannot be re-implemented correctly from
    // inside the widget tree. The page owns only the pixels and the buttons.
    bool borderless = false;
    // Height of the drag strip measured from the top edge, in DIPs. Zero leaves a
    // borderless window with no drag area at all.
    float titleBarHeightDip = 0.0f;
    // Asked for every hit test inside the drag strip, in client DIPs: return false
    // where the page drew an interactive control, so the click reaches the button
    // instead of starting a window drag. Empty means "the whole strip drags".
    std::function<bool(const Point&)> titleBarDragTest;

    // Where to remember the window rectangle between runs (a small text file).
    // Empty disables persistence, which is what a self test wants: it must not
    // leave state behind that changes the next run.
    std::wstring placementPath;
};

// What an app hands to the window. The page's palette, its per-frame work and
// its shortcuts are application policy, injected rather than linked.
struct AppHooks {
    // Optional palette provider. Apps with their own colours return one of their
    // own palettes each frame (so runtime theme switches keep working); null gets
    // the framework Light/Dark palettes.
    std::function<const ThemePalette*()> paletteProvider;

    // Name of a bool ViewModel property that drives the theme: true = dark.
    // Resolved once in SetRoot, so a typo is a startup error instead of a button
    // that does nothing. Empty means "stay on the initial theme".
    std::wstring themeProperty;

    // Called once per frame with the real elapsed time in seconds, before the
    // repaint decision. Animations advance on their own clock; "append a sample
    // every 16 ms and repaint" is application behaviour the host cannot guess.
    // Returning true means "I changed something, repaint me".
    std::function<bool(float)> onFrame;

    // Called once after the main tree is instantiated AND its root DataContext is
    // attached, before the first measure/paint. Apps that compose a second WAML
    // document with a different ViewModel attach it to a named ContentHost here;
    // the host remains the only owner of the root.
    std::function<void(Widget*)> onRootCreated;

    // Called when the user tries to close the window. Return false to cancel (for
    // example after an "unsaved changes" prompt).
    std::function<bool()> onClosing;

    // Called with the full path list when files are dragged onto the window. The
    // window owns only the shell plumbing; deciding what to open stays with the
    // app. Null means the window is not a drop target at all.
    std::function<void(const std::vector<std::wstring>&)> onFilesDropped;

    // Application-wide shortcuts: "Ctrl+S" -> the command to run. Dispatch order
    // is focused control first, then this table, so Ctrl+S in a TextBox is
    // handled by the box if the box wants it and reaches the table otherwise.
    //
    // A table rather than WAML attributes because shortcuts are application-wide:
    // two controls declaring the same chord would otherwise both fire, and which
    // one fired would depend on tree order.
    std::vector<std::pair<std::wstring, RefPtr>> accelerators;
};

class AppWindow {
public:
    AppWindow();
    ~AppWindow();
    AppWindow(const AppWindow&) = delete;
    AppWindow& operator=(const AppWindow&) = delete;

    // Creates the window class and the window, settles the render target's
    // factories and installs the platform services (text, clipboard, IME).
    // `instance` is where the icon and window class come from (null means the
    // process module).
    //
    // Returns null only when the object could not be allocated. Every other
    // failure is reported through Ok()/LastError() instead, because a null return
    // would throw away the one thing the caller needs: WHICH step failed.
    static std::unique_ptr<AppWindow> Create(void* instance, const WindowDesc& desc,
                                             AppHooks hooks);

    // True when Create got as far as a live HWND.
    bool Ok() const;

    // Installs the widget tree. Nothing is painted before this succeeds: the tree
    // needs the text service this window owns (Text()), plus the DataContext and
    // the theme binding, all of which are attached here. Returns false when
    // AppHooks::themeProperty does not name a bool property.
    bool SetRoot(std::shared_ptr<Widget> root, std::shared_ptr<RefObject> vm);

    // Why the last Create/SetRoot failed. Empty when it did not.
    const std::string& LastError() const;

    void* Hwnd() const;
    // The text service to instantiate the tree with (doc->Instantiate(Text())).
    ITextService* Text() const;
    // dpi / 96, read from the system DPI. Layout and hit testing run in DIPs;
    // window messages carry physical pixels, so every coordinate crosses this.
    float Scale() const;
    // Rolling frame timings for this window. Header-only ring, no per-frame heap.
    const FrameTelemetry& Telemetry() const;

    // Shows the window and paints it once. Separate from Run so a self test can
    // prove the windowed path without an interactive desktop.
    bool Show();
    // Forces one synchronous paint. False when there is no render target (device
    // creation failed) -- which is exactly what a self test needs to know.
    bool RenderFrame();
    // Shows the window, then pumps messages until it closes.
    int Run();
    // Same as the user clicking the close button: asks onClosing first.
    void Close();

    void Invalidate();
    void SetTheme(ThemeKind kind);
    // Switches to a registered theme by id (see core/Theme.h) and repaints. Returns
    // false for an unknown id, leaving the current theme alone. This is the entry
    // point for a consumer's own palettes: register them, then ask for one by name.
    bool SetThemeId(std::string_view id);

    // Placement memory across runs. Restore is called automatically by Create
    // when WindowDesc::placementPath is set; these are for apps that keep their
    // own state file. A saved rectangle that no longer lands on a monitor is
    // ignored rather than restored off screen.
    bool RestorePlacement();
    bool SavePlacement() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace wui
