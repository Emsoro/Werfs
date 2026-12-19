// SPDX-License-Identifier: MIT
// AppWindow implementation. See AppWindow.h for the contract.
#include "AppWindow.h"

#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <wrl/client.h>

// Same promise the sample host made, and it has to keep holding now that the code
// lives in the framework: compiling this translation unit is enough to link, so a
// downstream build file never has to discover a new library when it upgrades.
// DwmSetWindowAttribute is what rounds a borderless window's corners; the shell
// drag-and-drop entry points are shell32.
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// winuser.h maps DrawText onto DrawTextW. Every PaintCtx override below lives in a
// header that declares a method with that name, so the macro has to go before any
// of them are parsed -- including it afterwards turns `override` into a function
// that overrides nothing.
#undef DrawText

#include "Animation.h"
#include "D2DRender.h"
#include "Mvvm.h"
#include "Overlay.h"
#include "Telemetry.h"
#include "TextInput.h"
#include "Theme.h"
#include "Types.h"
#include "UiaProvider.h"
#include "Widget.h"

using Microsoft::WRL::ComPtr;

namespace wui {
namespace {

constexpr wchar_t kWindowClass[] = L"WuiAppWindow";
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT kFrameIntervalMs = 16;
// Window-level dirty grid. The widget tree tracks only boolean dirty flags, so
// regions that come from a known local event are accumulated here while every
// unknown/global change still falls back to a full-window invalidation.
constexpr int kDirtyTileSizePx = 64;

// The frame pump reports REAL elapsed time, measured rather than assumed: the
// timer fires every 16 ms but Windows does not guarantee it, and easing against a
// drifting clock makes a 200 ms fade take 300 ms under load.
struct FrameClock {
    LARGE_INTEGER last{};
    LARGE_INTEGER frequency{};

    float Tick() {
        if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = 1.0f / 60.0f;
        if (last.QuadPart != 0 && frequency.QuadPart != 0) {
            dt = static_cast<float>(static_cast<double>(now.QuadPart - last.QuadPart) /
                                    static_cast<double>(frequency.QuadPart));
            // Clamp: a window that was dragged or resumed can report a
            // seconds-long delta, which would jump every animation to its end.
            dt = std::clamp(dt, 0.0f, 0.1f);
        }
        last = now;
        return dt;
    }
};

// Application-wide shortcuts, resolved once at startup. Parsing at startup rather
// than per keypress means a malformed spec is reported once and then ignored,
// instead of being silently re-parsed on every keystroke.
struct AcceleratorEntry {
    int vk = 0;
    int modifiers = 0;
    RefPtr command;
    std::wstring spec;
};

// A saved rectangle is only restorable if a drag strip of it is still on a monitor:
// the display it was saved on may have been unplugged or rearranged, and a window
// restored to nowhere is a window the user cannot get back.
bool RectIsReachable(const RECT& rect) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &info)) return false;
    RECT visible{};
    if (!IntersectRect(&visible, &rect, &info.rcWork)) return false;
    return (visible.right - visible.left) >= 120 && (visible.bottom - visible.top) >= 32;
}

// "<step> 0x80070005": the HRESULT is the whole diagnostic when a factory refuses
// to come up, so it is kept next to the step that asked for it.
std::string HResultText(const char* step, HRESULT hr) {
    char buffer[96];
    std::snprintf(buffer, sizeof(buffer), "%s 0x%08lx", step,
                  static_cast<unsigned long>(hr));
    return buffer;
}

// The text service is process-wide rather than per window, because TextSystem is a
// global: a widget can measure a string after the window that first asked for one is
// gone (a document compiled while shutting down, an embedded interpreter tearing
// down after RunSample returned). A per-window service would leave that global
// pointing at freed memory, which is exactly the lifetime the sample host had.
DWriteTextService& SharedTextService() {
    static DWriteTextService service;
    return service;
}

size_t CountWidgets(const Widget* widget) {
    if (!widget) return 0;
    size_t count = 1;
    for (const auto& child : widget->Children()) count += CountWidgets(child.get());
    return count;
}

} // namespace

// All window state lives here rather than in a file-scope singleton, so two
// windows can exist at once. (The animation clock is still process-wide:
// AnimationHost::AdvanceAll is a framework global, so two windows advance
// animations twice as fast.)
struct AppWindow::Impl final : IImeHost {
    WindowDesc desc;
    AppHooks hooks;
    std::string error;

    HWND hwnd = nullptr;
    void* instance = nullptr;
    int showCommand = SW_SHOWNORMAL;
    // True while a saved placement is being applied: the SetWindowPos that moves
    // the window to a different-DPI monitor triggers WM_DPICHANGED with a
    // suggested rect scaled by the DPI ratio (doubling a 100%->200% restore).
    // The saved physical rect already has the right size, so skip that suggestion.
    bool restoringPlacement = false;
    // Icons loaded for the window class. A class icon is not what the taskbar reads
    // on every shell version, so they are re-sent as WM_SETICON once the HWND
    // exists.
    HICON classIcon = nullptr;
    HICON classIconSmall = nullptr;

    // The production PaintCtx and the factories behind it. Ownership is split on
    // purpose: this object owns the HWND and therefore sees WM_SIZE and
    // D2DERR_RECREATE_TARGET, while HwndPaintContext owns the caches that must die
    // with the target. The text service is NOT owned here -- see SharedTextService.
    ComPtr<ID2D1Factory> d2d;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<IDWriteFactory> dwrite;
    HwndPaintContext paint;

    WidgetPtr root;
    std::shared_ptr<RefObject> vm;

    // Weak, not raw: a virtualized ListBox frees the row widgets that leave its
    // window, and a hover/press can be sitting on one of them when that happens.
    // A raw pointer then survives its widget and the next mouse message calls into
    // freed memory -- an easy, repeatable crash while scrolling the list.
    std::weak_ptr<Widget> hovered;
    std::weak_ptr<Widget> pressed;
    // Middle-button drags (canvas panning) get their own capture target: the
    // widget that saw the middle press keeps the moves until the button is
    // released, including moves outside its own bounds.
    std::weak_ptr<Widget> middlePressed;
    std::weak_ptr<Widget> focused;

    ThemeKind theme = ThemeKind::Light;
    bool mouseTracking = false;
    // An overlay (a menu, a dialog) owns the pointer between these two events.
    // Tracked rather than inferred, because a press on a menu item must not
    // deliver its release to whatever is now underneath it.
    bool overlayCapture = false;
    // Modifier state for key dispatch. The framework keeps no keyboard state: it
    // is the window's, and passing it in is what lets Ctrl+S reach a shortcut
    // table without every control tracking the keyboard globally.
    int modifiers = 0;
    // DIP scale factor (dpi / 96). Layout and hit testing run in DIPs; window
    // messages carry physical pixels, so every coordinate crosses this scale.
    float scale = 1.0f;
    int exitCode = 0;

    // The IME state machine (WM_IME_* end to end, re-entrancy guard included) is
    // framework code in platform/TextInputWin32.cpp; this object only implements
    // the one thing the pipeline cannot know -- which widget has the caret.
    std::unique_ptr<ImePipeline> ime;
    std::vector<AcceleratorEntry> accelerators;
    FrameClock clock;

    // Dirty-region state. `dirtyAll` wins over `dirtyTiles`: widget-level
    // invalidation carries no bounds, so those changes must repaint everything.
    bool dirtyAll = true;
    bool frameTimerActive = false;
    int dirtyTilesX = 0;
    int dirtyTilesY = 0;
    std::vector<uint64_t> dirtyTiles;
    uint32_t lastDirtyTiles = 0;
    int lastHoverX = -1;
    int lastHoverY = -1;
    FrameTelemetry telemetry;
    // F12 opens a lightweight in-window diagnostics panel. It is host state, not
    // document state, so WAML and the ViewModel never see it.
    bool inspectorVisible = false;

    // A bool ViewModel property drives the theme. The source is kept so the
    // subscription can be dropped in the destructor: a still-subscribed observer
    // is a dangling pointer waiting for the page's next toggle.
    IPropertySource* themeSource = nullptr;

    struct ThemeObserver final : IPropertyObserver {
        Impl* owner = nullptr;
        void OnSourceChanged(const Value& value) override;
    } themeObserver;

    WidgetPtr ImeFocus() override { return KeyboardTarget(); }

    float Dip(int pixels) const { return static_cast<float>(pixels) / scale; }
    int Pixels(float dip) const { return static_cast<int>(dip * scale + 0.5f); }

    bool RegisterWindowClass();
    bool CreateWindowHandle();
    void EnsureTarget();
    void RequestFrame();
    void StopFrame();
    void ApplyCursor();
    void EnsureDirtyTiles();
    void MarkDirtyAll();
    void MarkDirtyRectPx(int x, int y, int w, int h);
    void MarkDirtyAround(int x, int y, int radiusPx);
    void FlushDirtyRegion();
    bool Paint();
    void PaintInspector(PaintCtx& ctx, const ThemePalette& palette, const Size& viewport);
    bool SavePlacementFile() const;
    bool LoadPlacementFile();
    void ApplyWindowCorners();
    void BuildAccelerators();
    int CurrentModifiers() const;
    bool HandleAcceleratorKey(int vk, int mods);
    std::weak_ptr<Widget> Track(Widget* w);
    void UpdateHover(Widget* next, int x, int y);
    void SetFocusTo(Widget* next);
    OverlayLayer* CurrentOverlay();
    WidgetPtr KeyboardTarget();
    void PrepareOverlay(OverlayLayer* layer);
    Point LocalPoint(int sx, int sy) const { return Point{Dip(sx), Dip(sy)}; }
    Widget* Hit(int x, int y);
    void ReleaseTree();
    bool ApplyThemeProperty();
    void OnThemeValue(const Value& value);

    // `wnd` rather than `hwnd`: the HWND is also a member, and a parameter of the
    // same name silently made "did the window die during this hook?" check the
    // argument, which is never null.
    bool HandleMessage(HWND wnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& out);
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
};

void AppWindow::Impl::RequestFrame() {
    if (!hwnd || frameTimerActive) return;
    if (SetTimer(hwnd, kFrameTimer, kFrameIntervalMs, nullptr) != 0) {
        frameTimerActive = true;
        // A restarted pump must not hand an animation the whole idle gap.
        clock.last = {};
    }
}

void AppWindow::Impl::StopFrame() {
    if (!hwnd || !frameTimerActive) return;
    KillTimer(hwnd, kFrameTimer);
    frameTimerActive = false;
}

void AppWindow::Impl::ApplyCursor() {
    if (!hwnd) return;
    HCURSOR cursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!CurrentOverlay()) {
        Widget* target = nullptr;
        if (WidgetPtr pressedWidget = pressed.lock()) {
            target = pressedWidget.get();
        } else {
            POINT pt{};
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                target = Hit(pt.x, pt.y);
            }
        }
        if (target) {
            PointerCursor shape = target->Cursor();
            POINT pt{};
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                shape = target->CursorAt(target->ToLocal(LocalPoint(pt.x, pt.y)));
            }
            switch (shape) {
            case PointerCursor::HorizontalResize:
                cursor = LoadCursorW(nullptr, IDC_SIZEWE);
                break;
            case PointerCursor::VerticalResize:
                cursor = LoadCursorW(nullptr, IDC_SIZENS);
                break;
            case PointerCursor::Hand:
                cursor = LoadCursorW(nullptr, IDC_HAND);
                break;
            default:
                break;
            }
        }
    }
    ::SetCursor(cursor);
}

void AppWindow::Impl::EnsureDirtyTiles() {
    if (!hwnd) return;
    RECT client{};
    if (!GetClientRect(hwnd, &client)) return;
    const int tilesX = std::max(1, static_cast<int>((client.right + kDirtyTileSizePx - 1) /
                                                   kDirtyTileSizePx));
    const int tilesY = std::max(1, static_cast<int>((client.bottom + kDirtyTileSizePx - 1) /
                                                   kDirtyTileSizePx));
    if (tilesX == dirtyTilesX && tilesY == dirtyTilesY) return;
    dirtyTilesX = tilesX;
    dirtyTilesY = tilesY;
    dirtyTiles.assign(static_cast<size_t>(tilesX) *
                          static_cast<size_t>((tilesY + 63) / 64),
                      0);
}

void AppWindow::Impl::MarkDirtyAll() {
    if (!hwnd) return;
    dirtyAll = true;
    RequestFrame();
}

void AppWindow::Impl::MarkDirtyRectPx(int x, int y, int w, int h) {
    if (!hwnd || w <= 0 || h <= 0) return;
    RECT client{};
    if (!GetClientRect(hwnd, &client)) return;
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(x + w, static_cast<int>(client.right));
    const int y1 = std::min(y + h, static_cast<int>(client.bottom));
    if (x0 >= x1 || y0 >= y1) return;
    EnsureDirtyTiles();
    if (dirtyTiles.empty()) return;
    const int tx0 = x0 / kDirtyTileSizePx;
    const int ty0 = y0 / kDirtyTileSizePx;
    const int tx1 = (x1 - 1) / kDirtyTileSizePx;
    const int ty1 = (y1 - 1) / kDirtyTileSizePx;
    const size_t wordsPerRow = static_cast<size_t>((dirtyTilesX + 63) / 64);
    for (int ty = ty0; ty <= ty1 && ty < dirtyTilesY; ++ty) {
        for (int tx = tx0; tx <= tx1 && tx < dirtyTilesX; ++tx) {
            const size_t word = static_cast<size_t>(ty) * wordsPerRow +
                                static_cast<size_t>(tx / 64);
            if (word < dirtyTiles.size()) dirtyTiles[word] |= (uint64_t{1} << (tx % 64));
        }
    }
    RequestFrame();
}

void AppWindow::Impl::MarkDirtyAround(int x, int y, int radiusPx) {
    MarkDirtyRectPx(x - radiusPx, y - radiusPx, radiusPx * 2, radiusPx * 2);
}

void AppWindow::Impl::FlushDirtyRegion() {
    if (!hwnd) return;
    if (dirtyAll) {
        lastDirtyTiles = static_cast<uint32_t>(dirtyTilesX * dirtyTilesY);
        InvalidateRect(hwnd, nullptr, FALSE);
        dirtyAll = false;
        return;
    }
    if (dirtyTiles.empty()) return;
    uint32_t dirtyCount = 0;
    RECT client{};
    if (!GetClientRect(hwnd, &client)) return;
    const size_t wordsPerRow = static_cast<size_t>((dirtyTilesX + 63) / 64);
    for (int ty = 0; ty < dirtyTilesY; ++ty) {
        for (int tx = 0; tx < dirtyTilesX; ++tx) {
            const size_t word = static_cast<size_t>(ty) * wordsPerRow +
                                static_cast<size_t>(tx / 64);
            if (word >= dirtyTiles.size() ||
                (dirtyTiles[word] & (uint64_t{1} << (tx % 64))) == 0)
                continue;
            RECT rc{};
            rc.left = tx * kDirtyTileSizePx;
            rc.top = ty * kDirtyTileSizePx;
            rc.right = std::min((tx + 1) * kDirtyTileSizePx, static_cast<int>(client.right));
            rc.bottom = std::min((ty + 1) * kDirtyTileSizePx, static_cast<int>(client.bottom));
            InvalidateRect(hwnd, &rc, FALSE);
            ++dirtyCount;
        }
    }
    lastDirtyTiles = dirtyCount;
    std::fill(dirtyTiles.begin(), dirtyTiles.end(), 0);
}

void AppWindow::Impl::ThemeObserver::OnSourceChanged(const Value& value) {
    if (owner) owner->OnThemeValue(value);
}

void AppWindow::Impl::OnThemeValue(const Value& value) {
    bool dark = false;
    if (!ValueCodec<bool>::From(value, dark)) return;
    const ThemeKind next = dark ? ThemeKind::Dark : ThemeKind::Light;
    if (theme == next) return;
    theme = next;
    // Brushes are keyed by resolved colour, so a different palette naturally
    // misses the cache; no brush table needs clearing.
    if (root) root->Invalidate(AffectsRender);
    if (hwnd) MarkDirtyAll();
}

float AppWindow::Scale() const { return impl_ ? impl_->scale : 1.0f; }

const FrameTelemetry& AppWindow::Telemetry() const {
    static const FrameTelemetry empty{};
    return impl_ ? impl_->telemetry : empty;
}

void* AppWindow::Hwnd() const { return impl_ ? impl_->hwnd : nullptr; }
ITextService* AppWindow::Text() const { return &SharedTextService(); }
const std::string& AppWindow::LastError() const {
    static const std::string kEmpty;
    return impl_ ? impl_->error : kEmpty;
}

// ---------------------------------------------------------------------------
// Creation
// ---------------------------------------------------------------------------

void AppWindow::Impl::BuildAccelerators() {
    accelerators.clear();
    for (const auto& pair : hooks.accelerators) {
        AcceleratorEntry entry;
        if (!ParseAccelerator(WideToUtf8(pair.first), entry.vk, entry.modifiers)) {
            OutputDebugStringW((L"[wui] accelerator '" + pair.first + L"' is not valid\n").c_str());
            continue;
        }
        entry.command = pair.second;
        entry.spec = pair.first;
        accelerators.push_back(std::move(entry));
    }
}

bool AppWindow::Impl::RegisterWindowClass() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &AppWindow::Impl::WindowProc;
    wc.hInstance = static_cast<HINSTANCE>(instance);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClass;
    // A class without an icon falls back to the generic system icon, even when the
    // executable carries its own. Load it so the title bar matches the exe.
    if (desc.iconResourceId > 0) {
        wc.hIcon = static_cast<HICON>(LoadImageW(static_cast<HINSTANCE>(instance),
                                                MAKEINTRESOURCEW(desc.iconResourceId), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXICON),
                                                GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
        wc.hIconSm = static_cast<HICON>(LoadImageW(static_cast<HINSTANCE>(instance),
                                                  MAKEINTRESOURCEW(desc.iconResourceId), IMAGE_ICON,
                                                  GetSystemMetrics(SM_CXSMICON),
                                                  GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    }
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        error = "RegisterClassExW " + std::to_string(GetLastError());
        return false;
    }
    if (wc.hIcon || wc.hIconSm) {
        // Record them for WM_CREATE's WM_SETICON pass (a class icon alone is not
        // what the taskbar reads for every shell version).
        classIcon = wc.hIcon;
        classIconSmall = wc.hIconSm;
    }
    return true;
}

bool AppWindow::Impl::CreateWindowHandle() {
    // Window size in DIPs: a fixed pixel size would be cramped at 200%. A
    // borderless window's client area IS the window, so there is no frame to add --
    // adding it there would make the page 16x39 px larger than the app asked for.
    const int frameW = desc.borderless ? 0 : 16;
    const int frameH = desc.borderless ? 0 : 39;
    const int winW = Pixels(desc.widthDip) + frameW;
    const int winH = Pixels(desc.heightDip) + frameH;

    HWND created = CreateWindowExW(0, kWindowClass, desc.title.c_str(), WS_OVERLAPPEDWINDOW,
                                   CW_USEDEFAULT, CW_USEDEFAULT, winW, winH, nullptr, nullptr,
                                   static_cast<HINSTANCE>(instance), this);
    if (!created) {
        error = "CreateWindowExW " + std::to_string(GetLastError());
        return false;
    }
    // WM_NCCREATE stored `this`, so `hwnd` is already set; keep the local result as
    // the authoritative check.
    hwnd = created;
    ApplyWindowCorners();
    if (classIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(classIcon));
    if (classIconSmall)
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(classIconSmall));
    // Explorer drag-and-drop is opt-in through the hook: a window that has no
    // onFilesDropped installed as a drop target swallows the shell's drop without
    // doing anything, which looks like the app ignored the file.
    if (hooks.onFilesDropped) DragAcceptFiles(hwnd, TRUE);
    return true;
}

void AppWindow::Impl::ApplyWindowCorners() {
    if (!desc.borderless || !hwnd) return;
    // DWMWCP_DONOTROUND while maximised: rounding a full-screen window clips its
    // own edges and shows the desktop through the corners. The attribute simply
    // fails on Windows 10, which is why the result is not checked.
    const DWORD preference = IsZoomed(hwnd) ? 1u : 2u;
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &preference,
                          sizeof(preference));
}

std::unique_ptr<AppWindow> AppWindow::Create(void* instance, const WindowDesc& desc,
                                             AppHooks hooks) {
    auto window = std::make_unique<AppWindow>();
    Impl& s = *window->impl_;
    s.desc = desc;
    s.hooks = std::move(hooks);
    s.instance = instance;

    // COM before any D2D/DWrite object; apartment threaded because the shell's
    // drag-drop and the file dialogs share this thread.
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // DPI must be read AFTER the awareness call, otherwise it reports a virtualised
    // 96 and the scale factor is silently wrong.
    const UINT dpi = GetDpiForSystem();
    s.scale = (dpi == 0) ? 1.0f : static_cast<float>(dpi) / 96.0f;

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, s.d2d.GetAddressOf());
    if (FAILED(hr)) {
        s.error = HResultText("D2D1CreateFactory", hr);
        return window;
    }
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(s.dwrite.GetAddressOf()));
    if (FAILED(hr)) {
        s.error = HResultText("DWriteCreateFactory", hr);
        return window;
    }
    if (!SharedTextService().Valid()) {
        s.error = "DWriteTextService: no DirectWrite factory";
        return window;
    }
    s.BuildAccelerators();

    // The tree is instantiated with this service, so it has to be the process-wide
    // one before any control measures a string.
    TextSystem::Set(&SharedTextService());

    if (!s.RegisterWindowClass()) return window;
    if (!s.CreateWindowHandle()) return window;
    // Placement is restored before the first show, so the window never appears at
    // the default rectangle and then jumps.
    if (!s.desc.placementPath.empty()) window->RestorePlacement();
    return window;
}

bool AppWindow::Ok() const { return impl_ && impl_->hwnd != nullptr; }

// ---------------------------------------------------------------------------
// Root / theme
// ---------------------------------------------------------------------------

bool AppWindow::Impl::ApplyThemeProperty() {
    // A second SetRoot replaces the ViewModel, and the property source lives
    // inside it: the old subscription has to go before the old tree does.
    if (themeSource) {
        themeSource->Unsubscribe(&themeObserver);
        themeSource = nullptr;
    }
    if (hooks.themeProperty.empty()) return true;
    PropertyTable* table = vm ? vm->GetPropertyTable() : nullptr;
    const auto* entry = table ? table->Find(WideToUtf8(hooks.themeProperty)) : nullptr;
    if (!entry || !entry->source || entry->source->Type() != VType::Bool) {
        error = "themeProperty '" + WideToUtf8(hooks.themeProperty) +
                "' is not a bool ViewModel property";
        return false;
    }
    themeSource = entry->source;
    themeObserver.owner = this;
    themeSource->Subscribe(&themeObserver);
    Value initial;
    bool dark = false;
    if (themeSource->Read(initial) && ValueCodec<bool>::From(initial, dark))
        theme = dark ? ThemeKind::Dark : ThemeKind::Light;
    return true;
}

bool AppWindow::SetRoot(std::shared_ptr<Widget> root, std::shared_ptr<RefObject> vm) {
    if (!impl_) return false;
    Impl& s = *impl_;
    s.error.clear();
    // Detach the theme subscription BEFORE the old tree and ViewModel go: the
    // property source lives inside the ViewModel.
    if (s.themeSource) {
        s.themeSource->Unsubscribe(&s.themeObserver);
        s.themeSource = nullptr;
    }
    s.ReleaseTree();
    s.root = std::move(root);
    s.vm = std::move(vm);
    if (!s.root) {
        s.error = "SetRoot: the tree is null";
        return false;
    }
    if (s.vm) s.root->SetDataContext(std::static_pointer_cast<RefObject>(s.vm));
    if (s.hooks.onRootCreated) s.hooks.onRootCreated(s.root.get());
    if (!s.ApplyThemeProperty()) {
        s.root.reset();
        return false;
    }
    return true;
}

void AppWindow::SetTheme(ThemeKind kind) {
    if (!impl_) return;
    // The two original looks are registry entries too, so there is exactly one place
    // that says what the current theme is.
    ThemeRegistry::Instance().SetCurrent(kind == ThemeKind::Dark ? "Dark" : "Light");
    const ThemeKind next = kind;
    if (impl_->theme == next) {
        Invalidate();
        return;
    }
    impl_->theme = next;
    if (impl_->root) impl_->root->Invalidate(AffectsRender);
    Invalidate();
}

bool AppWindow::SetThemeId(std::string_view id) {
    if (!impl_) return false;
    ThemeRegistry& registry = ThemeRegistry::Instance();
    if (!registry.SetCurrent(id)) return false;
    // A registered dark look must also flip the host's own dark flag: the palette
    // does not cover captions, scrims or the D2D clear colour.
    impl_->theme = registry.Current().dark ? ThemeKind::Dark : ThemeKind::Light;
    if (impl_->root) impl_->root->Invalidate(AffectsRender);
    Invalidate();
    return true;
}

void AppWindow::Invalidate() {
    if (impl_ && impl_->hwnd) impl_->MarkDirtyAll();
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

void AppWindow::Impl::EnsureTarget() {
    if (target || !hwnd) return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const D2D1_SIZE_U size = D2D1::SizeU(static_cast<UINT32>(rc.right - rc.left),
                                         static_cast<UINT32>(rc.bottom - rc.top));
    // A per-monitor-aware process keeps GetDpiForSystem() at the PRIMARY monitor's
    // DPI. Creating the HWND target with DPI 0 would then draw one DIP as one
    // physical pixel on a 200% secondary monitor, leaving the UI in the top-left
    // quarter of the window. Seed both the target and the DIP scale from the DPI
    // of the monitor that actually owns the window.
    const UINT dpi = GetDpiForWindow(hwnd);
    const float targetDpi = dpi > 0 ? static_cast<float>(dpi) : scale * 96.0f;
    if (dpi > 0) scale = targetDpi / 96.0f;
    d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
                                D2D1::HwndRenderTargetProperties(hwnd, size),
                                target.GetAddressOf());
    if (target) {
        target->SetDpi(targetDpi, targetDpi);
        // Line segments and curves antialias as geometry; icons and vector borders
        // come out smoother.
        target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        // Attaching the target also drops every cached brush and text format: they
        // were created BY the old target and a lost device invalidates them.
        paint.Attach(target.Get(), dwrite.Get());
        paint.SetDpi(targetDpi);
    }
}

void AppWindow::Impl::PaintInspector(PaintCtx& ctx, const ThemePalette& palette,
                                     const Size& viewport) {
    const float width = std::min(440.0f, std::max(260.0f, viewport.w - 24.0f));
    const Rect panel{viewport.w - width - 12.0f, 12.0f, width, 148.0f};
    Color background = palette.colors[static_cast<int>(Token::CardBackground)];
    background.a = 0.94f;
    Color border = palette.colors[static_cast<int>(Token::CardBorder)];
    border.a = 0.85f;
    const Color text = palette.colors[static_cast<int>(Token::TextPrimary)];
    const Color muted = palette.colors[static_cast<int>(Token::TextSecondary)];

    ctx.FillRoundRect(panel, 8.0f, background);
    ctx.StrokeRect(panel, border, 1.0f, 8.0f);
    ctx.DrawTextSingleLine(L"WERFS INSPECTOR  [F12]",
                           Rect{panel.x + 12.0f, panel.y + 8.0f, panel.w - 24.0f, 20.0f},
                           text, 12.0f, WeightBold, TextAlign::Left);

    OverlayLayer* overlay = root ? root->Overlay() : nullptr;
    const bool overlayActive = overlay && overlay->Active();
    std::wstring overlayName = overlayActive ? overlay->AutomationName() : std::wstring{};
    if (overlayName.empty()) overlayName = overlayActive ? L"layer" : L"none";
    Widget* focus = focused.lock().get();
    Widget* hover = hovered.lock().get();
    const auto widgetName = [](Widget* widget) -> std::wstring {
        if (!widget) return L"-";
        if (!widget->Name().empty()) return a11y_detail::NarrowToWide(widget->Name());
        return a11y_detail::NarrowToWide(widget->TypeName());
    };

    wchar_t line[256]{};
    std::swprintf(line, sizeof(line) / sizeof(line[0]), L"frames=%llu  p95=%.1f ms  fps=%.1f",
                  static_cast<unsigned long long>(telemetry.frame_count()),
                  telemetry.p95_frame_ms(), telemetry.estimated_fps());
    ctx.DrawTextSingleLine(line, Rect{panel.x + 12.0f, panel.y + 32.0f, panel.w - 24.0f, 16.0f},
                           text, 11.0f, WeightNormal, TextAlign::Left);

    std::swprintf(line, sizeof(line) / sizeof(line[0]),
                  L"layout=%.2f ms  paint=%.2f ms  frame=%.2f ms",
                  telemetry.avg_layout_ms(), telemetry.avg_paint_ms(),
                  telemetry.avg_frame_ms());
    ctx.DrawTextSingleLine(line, Rect{panel.x + 12.0f, panel.y + 48.0f, panel.w - 24.0f, 16.0f},
                           text, 11.0f, WeightNormal, TextAlign::Left);

    std::swprintf(line, sizeof(line) / sizeof(line[0]), L"dirty tiles=%u  binding errors=%zu",
                  telemetry.last().dirty_tiles, BindingErrorCount());
    ctx.DrawTextSingleLine(line, Rect{panel.x + 12.0f, panel.y + 64.0f, panel.w - 24.0f, 16.0f},
                           text, 11.0f, WeightNormal, TextAlign::Left);

    std::swprintf(line, sizeof(line) / sizeof(line[0]), L"widgets=%zu  overlay=%ls  modal=%ls",
                  CountWidgets(root.get()), overlayName.c_str(),
                  overlayActive && overlay->IsModal() ? L"yes" : L"no");
    ctx.DrawTextSingleLine(line, Rect{panel.x + 12.0f, panel.y + 80.0f, panel.w - 24.0f, 16.0f},
                           text, 11.0f, WeightNormal, TextAlign::Left);

    std::swprintf(line, sizeof(line) / sizeof(line[0]), L"focus=%ls  hover=%ls",
                  widgetName(focus).c_str(), widgetName(hover).c_str());
    ctx.DrawTextSingleLine(line, Rect{panel.x + 12.0f, panel.y + 96.0f, panel.w - 24.0f, 16.0f},
                           text, 11.0f, WeightNormal, TextAlign::Left);

    ctx.DrawTextSingleLine(L"Native Win32 UIA provider active on demand",
                           Rect{panel.x + 12.0f, panel.y + 118.0f, panel.w - 24.0f, 16.0f},
                           muted, 10.0f, WeightNormal, TextAlign::Left);
}

bool AppWindow::Impl::Paint() {
    EnsureTarget();
    if (!target || !root) return false;
    const auto t0 = std::chrono::steady_clock::now();
    RECT rc{};
    GetClientRect(hwnd, &rc);
    // Layout runs in DIPs, so the available size is the client size in DIPs.
    root->ForceLayout(Size{Dip(rc.right - rc.left), Dip(rc.bottom - rc.top)});
    const auto t1 = std::chrono::steady_clock::now();

    const ThemePalette palette = hooks.paletteProvider
                                     ? *hooks.paletteProvider()
                                     : ThemeRegistry::Instance().Current().palette;
    const Color bg = palette.colors[static_cast<int>(Token::AppBackground)];
    target->BeginDraw();
    target->Clear(D2D1::ColorF(bg.r, bg.g, bg.b, 1.0f));
    paint.SetPalette(palette);
    root->PaintTree(paint, palette);
    if (inspectorVisible)
        PaintInspector(paint, palette,
                       Size{Dip(rc.right - rc.left), Dip(rc.bottom - rc.top)});
    const HRESULT hr = target->EndDraw();
    const auto t2 = std::chrono::steady_clock::now();
    const auto ms = [](auto from, auto to) {
        return std::chrono::duration<float, std::milli>(to - from).count();
    };
    telemetry.record(ms(t0, t1), ms(t1, t2), ms(t0, t2), lastDirtyTiles);
    if (hr == D2DERR_RECREATE_TARGET) {
        target.Reset();
        paint.Attach(nullptr, nullptr);
        MarkDirtyAll();
    }
    return true;
}

bool AppWindow::Show() {
    if (!impl_ || !impl_->hwnd) return false;
    ShowWindow(impl_->hwnd, impl_->showCommand);
    UpdateWindow(impl_->hwnd);
    return true;
}

bool AppWindow::RenderFrame() {
    if (!impl_ || !impl_->hwnd) return false;
    impl_->EnsureTarget();
    return impl_->Paint();
}

int AppWindow::Run() {
    if (!impl_ || !impl_->hwnd) return 1;
    Show();
    // If the restored monitor has the same DPI no WM_DPICHANGED arrived above.
    impl_->restoringPlacement = false;
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return impl_->exitCode;
}

void AppWindow::Close() {
    if (impl_ && impl_->hwnd) SendMessageW(impl_->hwnd, WM_CLOSE, 0, 0);
}

// ---------------------------------------------------------------------------
// Placement
// ---------------------------------------------------------------------------

bool AppWindow::Impl::SavePlacementFile() const {
    if (desc.placementPath.empty() || !hwnd) return false;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp)) return false;
    const RECT& r = wp.rcNormalPosition;
    // The directory is the app's choice, and a first run has nothing there yet:
    // creating it here is what makes "pass a path and it persists" true. A failure
    // shows up as a failed stream below, so the error is not lost.
    std::error_code ec;
    const std::filesystem::path path(desc.placementPath);
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    // A plain text file rather than the registry: it travels with a portable
    // install, it can be inspected, and deleting it is a supported reset.
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "x " << r.left << '\n'
        << "y " << r.top << '\n'
        << "w " << (r.right - r.left) << '\n'
        << "h " << (r.bottom - r.top) << '\n'
        << "maximized " << (wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0) << '\n';
    return out.good();
}

bool AppWindow::Impl::LoadPlacementFile() {
    if (desc.placementPath.empty() || !hwnd) return false;
    std::ifstream in(std::filesystem::path(desc.placementPath));
    if (!in) return false;
    long long x = 0, y = 0, w = 0, h = 0, maximized = 0;
    std::string key;
    // Strict on purpose: a half-written or hand-edited file is ignored instead of
    // producing a window at (0,0) with a zero size.
    if (!(in >> key >> x) || key != "x") return false;
    if (!(in >> key >> y) || key != "y") return false;
    if (!(in >> key >> w) || key != "w") return false;
    if (!(in >> key >> h) || key != "h") return false;
    if (!(in >> key >> maximized) || key != "maximized") return false;
    if (w <= 0 || h <= 0 || w > 100000 || h > 100000) return false;

    const RECT candidate{static_cast<LONG>(x), static_cast<LONG>(y),
                         static_cast<LONG>(x + w), static_cast<LONG>(y + h)};
    if (!RectIsReachable(candidate)) return false;
    restoringPlacement = true;
    SetWindowPos(hwnd, nullptr, candidate.left, candidate.top, static_cast<int>(w),
                 static_cast<int>(h), SWP_NOZORDER | SWP_NOACTIVATE);
    if (maximized) showCommand = SW_SHOWMAXIMIZED;
    return true;
}

bool AppWindow::RestorePlacement() { return impl_ && impl_->LoadPlacementFile(); }
bool AppWindow::SavePlacement() const { return impl_ && impl_->SavePlacementFile(); }

// ---------------------------------------------------------------------------
// Input dispatch
// ---------------------------------------------------------------------------

std::weak_ptr<Widget> AppWindow::Impl::Track(Widget* w) {
    if (!w) return {};
    // shared_from_this works for every widget in the tree (they are all held by
    // WidgetPtr); the guard keeps a foreign widget from throwing at us.
    try {
        return w->shared_from_this();
    } catch (const std::bad_weak_ptr&) {
        return {};
    }
}

Widget* AppWindow::Impl::Hit(int x, int y) {
    return root ? root->HitTest(LocalPoint(x, y)) : nullptr;
}

// The overlay currently showing, sized to the window so it can place itself.
OverlayLayer* AppWindow::Impl::CurrentOverlay() {
    if (!root) return nullptr;
    OverlayLayer* layer = root->Overlay();
    if (!layer) return nullptr;
    if (!layer->Active()) {
        // The layer closed itself (an item was chosen, Escape, click outside).
        // Leaving the dangling pointer installed would paint a dead layer.
        root->SetOverlay(nullptr);
        return nullptr;
    }
    return layer;
}

WidgetPtr AppWindow::Impl::KeyboardTarget() {
    if (OverlayLayer* layer = CurrentOverlay()) {
        if (WidgetPtr focus = layer->FocusWidget()) return focus;
    }
    return focused.lock();
}

// The overlay must be told the window size before it can decide whether it fits;
// a menu anchored near the right edge flips left only if it knows the width.
void AppWindow::Impl::PrepareOverlay(OverlayLayer* layer) {
    if (!layer || !root) return;
    const Rect rootBounds = root->Bounds();
    const Size available{rootBounds.w, rootBounds.h};
    PrepareMenuLayerSizing(layer, available);
    PrepareDialogLayerSizing(layer, available);
}

int AppWindow::Impl::CurrentModifiers() const {
    int mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= ModCtrl;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= ModShift;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= ModAlt;
    return mods;
}

// Returns true when a shortcut ran, so the message is consumed.
bool AppWindow::Impl::HandleAcceleratorKey(int vk, int mods) {
    for (const auto& entry : accelerators) {
        if (entry.vk != vk || entry.modifiers != mods) continue;
        auto* command = dynamic_cast<ICommand*>(entry.command.get());
        if (!command || !command->CanExecute()) return true; // consumed, no-op
        command->Execute();
        MarkDirtyAll();
        return true;
    }
    return false;
}

void AppWindow::Impl::UpdateHover(Widget* next, int x, int y) {
    WidgetPtr previous = hovered.lock();
    if (previous.get() == next) {
        if (next && next->Hovered()) {
            // Content-space coordinates, same convention as the press dispatch
            // (ToLocal) and HitTest: a widget inside a scrolled page must see the
            // shifted point, or its hover math lands at the wrong row. Delivering
            // raw points here made moves flip between two coordinate spaces when
            // the hovered widget was also the pressed one -- a scrollbar thumb drag
            // alternated between raw and shifted y and flickered.
            next->OnPointerMove(next->ToLocal(LocalPoint(x, y)));
            // Same-widget moves only change the highlight near the pointer. Mark
            // both the old and the new spot so a previous glow is cleared too.
            constexpr int kHoverRadiusPx = 96;
            MarkDirtyAround(x, y, kHoverRadiusPx);
            if (lastHoverX >= 0) MarkDirtyAround(lastHoverX, lastHoverY, kHoverRadiusPx);
        }
        lastHoverX = x;
        lastHoverY = y;
        return;
    }
    if (previous) previous->OnPointerLeave();
    hovered = Track(next);
    if (WidgetPtr now = hovered.lock()) now->OnPointerEnter();
    // Enter/leave can repaint the whole control, whose bounds the window does not
    // know; keep the conservative full-window invalidation here.
    MarkDirtyAll();
    lastHoverX = next ? x : -1;
    lastHoverY = next ? y : -1;
}

void AppWindow::Impl::SetFocusTo(Widget* next) {
    WidgetPtr previous = focused.lock();
    if (previous.get() == next) return;
    if (previous) previous->SetFocused(false);
    focused = Track(next);
    if (next) next->SetFocused(true);
}

void AppWindow::Impl::ReleaseTree() {
    // Order matters: bindings in the tree hold raw pointers into the ViewModel's
    // property sources, so the tree goes first.
    root.reset();
    vm.reset();
    hovered.reset();
    pressed.reset();
    middlePressed.reset();
    focused.reset();
    overlayCapture = false;
}

// ---------------------------------------------------------------------------
// Message handling
// ---------------------------------------------------------------------------

LRESULT CALLBACK AppWindow::Impl::WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Impl* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<Impl*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd = hwnd;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    LRESULT result = 0;
    if (self->HandleMessage(hwnd, msg, wp, lp, result)) return result;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool AppWindow::Impl::HandleMessage(HWND wnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& out) {
    switch (msg) {
    case WM_CREATE:
        EnsureDirtyTiles();
        MarkDirtyAll();
        // Install the platform services as soon as there is an HWND: the candidate
        // window can only be positioned once a window exists, and a composition
        // that starts before this would have nowhere to go.
        TextInputSystem::Set(CreateWin32TextInputService(hwnd));
        ClipboardSystem::Set(CreateWin32ClipboardService());
        ime = CreateWin32ImePipeline(hwnd, this);
        out = 0;
        return true;

    case WM_TIMER:
        if (wp != kFrameTimer) return false;
        {
            // The timer is now on demand. Resetting on restart would make the
            // first tick after an idle gap report a huge delta, so RequestFrame
            // clears the clock and this first tick is a normal 1/60 step.
            const float dt = clock.Tick();
            if (root) {
                AnimationHost::AdvanceAll(dt);
                // The page's own per-frame work, after the framework's animation
                // clock so a page that appends samples sees the same dt the
                // animations did. Its return value is the page telling us "I
                // changed something" -- without it a live page would either never
                // repaint or repaint every tick regardless.
                if (hooks.onFrame && hooks.onFrame(dt)) {
                    if (root) root->Invalidate(AffectsRender);
                }
            }
            // That hook is allowed to close the window or replace the tree.
            if (!hwnd) {
                out = 0;
                return true;
            }
            const bool treeDirty = root && (root->LayoutDirty() || root->PaintDirty());
            if (treeDirty) MarkDirtyAll();
            FlushDirtyRegion();
            // Stop only when nobody is animating and nothing is awaiting paint.
            // An animation that settles keeps the timer for exactly one more
            // tick; the next one sees no work and shuts the pump down.
            if (!AnimationHost::AnyBusy() && !treeDirty && !dirtyAll && dirtyTiles.empty())
                StopFrame();
            out = 0;
            return true;
        }

    case WM_DPICHANGED: {
        // DIP layout stays; only the scale factor and the render target change.
        const UINT dpi = HIWORD(wp);
        scale = static_cast<float>(dpi) / 96.0f;
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        // The suggested rect is for the RESTORED state. Applying it to a maximized
        // window clears WS_MAXIMIZE, so let WM_GETMINMAXINFO size the maximised
        // window on its new monitor instead of moving it here.
        const bool keepRestoredRect = restoringPlacement;
        restoringPlacement = false;
        if (suggested && !IsZoomed(hwnd) && !keepRestoredRect) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (target) {
            // SetDpi also drops the cached text formats: they are sized in DIPs and
            // the target now maps DIPs to a different number of pixels.
            paint.SetDpi(static_cast<float>(dpi));
        }
        if (root) root->Invalidate(AffectsMeasure | AffectsRender);
        MarkDirtyAll();
        out = 0;
        return true;
    }

    case WM_SIZE:
        ApplyWindowCorners();
        if (target) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            target->Resize(D2D1::SizeU(static_cast<UINT32>(rc.right - rc.left),
                                       static_cast<UINT32>(rc.bottom - rc.top)));
            paint.ClearCaches();
        }
        EnsureDirtyTiles();
        MarkDirtyAll();
        out = 0;
        return true;

    case WM_NCCALCSIZE:
        // A page-drawn title bar needs the client area to BE the window.
        //
        // Both forms are answered: wParam TRUE carries NCCALCSIZE_PARAMS and wParam
        // FALSE carries a bare RECT. For a window with no non-client content the
        // rect handed in is already the WINDOW rect, so "leave it alone, return 0"
        // is exactly the whole client area -- and it is derived from the rect being
        // computed rather than from GetWindowRect, which is still the PREVIOUS size
        // while a resize is in flight. Answering only the documented TRUE form left
        // a system caption above the page's own title bar at startup.
        if (!desc.borderless) return false;
        out = 0;
        return true;

    case WM_NCHITTEST: {
        if (!desc.borderless) return false;
        const int screenX = GET_X_LPARAM(lp);
        const int screenY = GET_Y_LPARAM(lp);
        POINT client{screenX, screenY};
        ScreenToClient(hwnd, &client);

        // Resize edges exist only while the window is not maximised: a maximised
        // window's edges are the monitor's, and HTLEFT there would let the user
        // resize a window Windows considers fixed.
        if (!IsZoomed(hwnd)) {
            RECT window{};
            GetWindowRect(hwnd, &window);
            const int border = Pixels(4.0f);
            const bool left = screenX < window.left + border;
            const bool right = screenX >= window.right - border;
            const bool top = screenY < window.top + border;
            const bool bottom = screenY >= window.bottom - border;
            if (top && left) { out = HTTOPLEFT; return true; }
            if (top && right) { out = HTTOPRIGHT; return true; }
            if (bottom && left) { out = HTBOTTOMLEFT; return true; }
            if (bottom && right) { out = HTBOTTOMRIGHT; return true; }
            if (left) { out = HTLEFT; return true; }
            if (right) { out = HTRIGHT; return true; }
            if (top) { out = HTTOP; return true; }
            if (bottom) { out = HTBOTTOM; return true; }
        }

        const float dipY = Dip(client.y);
        if (client.x >= 0 && dipY >= 0.0f && dipY < desc.titleBarHeightDip) {
            // A self-drawn button owns its own pixels: HTCLIENT is what makes the
            // press arrive as an ordinary WM_LBUTTONDOWN instead of a window drag.
            const Point dip{Dip(client.x), dipY};
            if (!desc.titleBarDragTest || desc.titleBarDragTest(dip)) {
                out = HTCAPTION;
                return true;
            }
        }
        out = HTCLIENT;
        return true;
    }

    case WM_GETMINMAXINFO: {
        if (!desc.borderless) return false;
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        MONITORINFO primary{};
        primary.cbSize = sizeof(primary);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor) &&
            GetMonitorInfoW(MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY), &primary)) {
            // Maximise to the WORK AREA exactly. NCCALCSIZE turns that window rect
            // back into a matching client, so the page ends flush with the taskbar
            // instead of a frame's width short of it.
            //
            // ptMaxPosition is interpreted RELATIVE TO THE PRIMARY MONITOR and the
            // window manager maps it onto the owning monitor. Passing the target
            // monitor's absolute work-area origin double-counts that offset: with
            // a 1920x1080 primary and a 4K/200% monitor to its right, the old code
            // produced a 5760x2274 rect starting at (3840,188) -- off screen.
            // Express the target work-area origin as an offset inside its own
            // monitor, then anchor it to the primary monitor's origin.
            info->ptMaxPosition.x = primary.rcMonitor.left + monitor.rcWork.left - monitor.rcMonitor.left;
            info->ptMaxPosition.y = primary.rcMonitor.top + monitor.rcWork.top - monitor.rcMonitor.top;
            info->ptMaxSize.x = monitor.rcWork.right - monitor.rcWork.left;
            info->ptMaxSize.y = monitor.rcWork.bottom - monitor.rcWork.top;
            info->ptMaxTrackSize = info->ptMaxSize;
        }
        // A borderless window has no frame to stop the user, so the floor has to be
        // stated here or it can be dragged down to nothing.
        info->ptMinTrackSize.x = Pixels(desc.minWidthDip);
        info->ptMinTrackSize.y = Pixels(desc.minHeightDip);
        out = 0;
        return true;
    }

    // UIA asks for the root provider here. Build the semantic tree at query time
    // so a screen reader sees current selection/focus state, and release our own
    // reference after UiaReturnRawElementProvider takes ownership.
    case WM_GETOBJECT:
        if (lp == UiaRootObjectId || lp == OBJID_CLIENT) {
            bool modal = false;
            auto semanticRoot = BuildSemanticTree(root, &modal);
            if (!semanticRoot) break;
            auto* provider = new Win32A11yProvider(semanticRoot, semanticRoot, hwnd, scale);
            out = UiaReturnRawElementProvider(
                hwnd, wp, lp, static_cast<IRawElementProviderSimple*>(provider));
            provider->Release();
            return true;
        }
        return false;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        Paint();
        EndPaint(hwnd, &ps);
        out = 0;
        return true;
    }

    case WM_APP + 0x51: {
        // PentPdf's XLSX background indexer posts this after swapping in a
        // completed index. Marking dirty requests a frame tick, whose onFrame
        // hook consumes the index and updates page-count bindings before paint.
        MarkDirtyAll();
        out = 0;
        return true;
    }

    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (!mouseTracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            mouseTracking = true;
        }
        // While a layer has the pointer, hover belongs to it: the document must not
        // light up its buttons underneath an open menu.
        if (OverlayLayer* layer = CurrentOverlay()) {
            PrepareOverlay(layer);
            layer->OnPointerMove(LocalPoint(x, y));
            // Overlay hover is another local visual change; the overlay owns its
            // own hit geometry, so only the neighbourhood of the pointer is marked.
            MarkDirtyAround(x, y, 96);
            out = 0;
            return true;
        }
        Widget* hit = Hit(x, y);
        // Mouse is captured by the widget that received the press. A drag that
        // leaves that widget must still reach it (text selection, slider thumb),
        // otherwise selection stops at the field edge.
        if (WidgetPtr p = pressed.lock(); p && p.get() != hit)
            p->OnPointerMove(p->ToLocal(LocalPoint(x, y)));
        if (WidgetPtr m = middlePressed.lock()) m->OnPointerMove(m->ToLocal(LocalPoint(x, y)));
        UpdateHover(hit, x, y);
        out = 0;
        return true;
    }

    case WM_MOUSELEAVE:
        mouseTracking = false;
        UpdateHover(nullptr, 0, 0);
        out = 0;
        return true;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            ApplyCursor();
            out = TRUE;
            return true;
        }
        return false;

    case WM_NCMOUSEMOVE:
        // A borderless window's drag strip is NON-CLIENT, so moving from a caption
        // button onto the strip switches to WM_NCMOUSEMOVE and WM_MOUSELEAVE never
        // arrives: the button stayed lit after the pointer had left it. Clearing the
        // hover here keeps the highlight honest at the strip boundary; the message is
        // still forwarded so DefWindowProc keeps owning the caption.
        mouseTracking = false;
        if (hovered.lock()) UpdateHover(nullptr, 0, 0);
        return false;

    case WM_DROPFILES: {
        // Explorer drops: query all paths, hand them to the app, always finish the
        // handle so the shell frees its memory.
        HDROP drop = reinterpret_cast<HDROP>(wp);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> paths;
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(drop, i, nullptr, 0);
            if (len == 0) continue;
            std::wstring path(len, L'\0');
            path.resize(DragQueryFileW(drop, i, path.data(), len + 1));
            paths.push_back(std::move(path));
        }
        DragFinish(drop);
        if (!paths.empty() && hooks.onFilesDropped) hooks.onFilesDropped(paths);
        out = 0;
        return true;
    }

    case WM_MOUSEWHEEL: {
        // Wheel goes to the widget under the cursor so nested scrollers get it.
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        Widget* hitWidget = Hit(pt.x, pt.y);
        if (!hitWidget) hitWidget = root.get();
        const int notches = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        if (hitWidget && hitWidget->OnPointerWheel(static_cast<float>(notches) * 3.0f)) {
            MarkDirtyAll();
            out = 0;
            return true;
        }
        return false;
    }

    case WM_MBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (Widget* hitWidget = Hit(x, y)) {
            middlePressed = Track(hitWidget);
            SetCapture(hwnd);
        }
        out = 0;
        return true;
    }

    case WM_MBUTTONUP: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (WidgetPtr middle = middlePressed.lock()) {
            // Deliver the final movement so the pan lands exactly at the cursor.
            middle->OnPointerMove(middle->ToLocal(LocalPoint(x, y)));
            middlePressed.reset();
        }
        ReleaseCapture();
        MarkDirtyAll();
        out = 0;
        return true;
    }

    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        // The overlay gets the press FIRST. A menu sits on top, so a click on its
        // items must never reach the control that happens to be underneath -- and a
        // click outside it dismisses the menu instead of activating a button.
        if (OverlayLayer* layer = CurrentOverlay()) {
            PrepareOverlay(layer);
            const bool consumed = layer->OnPointerDown(LocalPoint(x, y));
            overlayCapture = layer->Active();
            if (overlayCapture) SetCapture(hwnd);
            else ReleaseCapture();
            if (consumed) {
                MarkDirtyAll();
                out = 0;
                return true;
            }
        }

        Widget* hitWidget = Hit(x, y);
        // Focus the nearest focusable ancestor. Resolve the new focus before
        // touching the current one: clicking inside the box that already has focus
        // must not read as a focus loss, or a LostFocus binding would commit while
        // the caret is merely being moved.
        Widget* focusTarget = nullptr;
        for (Widget* w = hitWidget; w != nullptr; w = w->Parent()) {
            if (w->Focusable()) {
                focusTarget = w;
                break;
            }
        }
        SetFocusTo(focusTarget);
        pressed = Track(hitWidget);
        // Convert to the target's own space. Pointer coordinates are window space,
        // but every control tests bounds_, which are unscrolled -- inside a
        // scrolled page the two differ by the scroll offset, so dispatching the raw
        // point made controls ignore clicks after scrolling.
        if (hitWidget) hitWidget->OnPointerDown(hitWidget->ToLocal(LocalPoint(x, y)));
        SetCapture(hwnd);
        MarkDirtyAll();
        out = 0;
        return true;
    }

    case WM_LBUTTONUP: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        // The release goes to whoever got the press. Not to whatever is under the
        // cursor NOW: choosing a menu item removes the layer before the release
        // arrives, and re-hit-testing would then click the page underneath.
        if (overlayCapture) {
            overlayCapture = false;
            ReleaseCapture();
            // The press went to the overlay, so the release must go there too.
            // Flyout layers (ComboBox / AutoSuggestBox) commit the chosen row in
            // OnPointerUp; dropping this event left the suggestion list selectable
            // only with the keyboard -- a mouse click highlighted a row but never
            // selected it.
            if (OverlayLayer* layer = CurrentOverlay()) layer->OnPointerUp(LocalPoint(x, y));
            MarkDirtyAll();
            out = 0;
            return true;
        }
        ReleaseCapture();
        if (WidgetPtr p = pressed.lock()) {
            p->OnPointerUp(p->ToLocal(LocalPoint(x, y)));
            pressed.reset();
        }
        MarkDirtyAll();
        out = 0;
        return true;
    }

    case WM_KEYDOWN: {
        modifiers = CurrentModifiers();
        if (wp == VK_F12) {
            inspectorVisible = !inspectorVisible;
            MarkDirtyAll();
            out = 0;
            return true;
        }
        if (OverlayLayer* layer = CurrentOverlay()) {
            if (WidgetPtr focus = layer->FocusWidget();
                focus && focus->Composing()) {
                return false; // the IME owns Enter/letters while composing
            }
            if (layer->OnKeyDown(static_cast<int>(wp), modifiers)) {
                MarkDirtyAll();
                out = 0;
                return true;
            }
        }
        // Hold a strong reference for the whole dispatch: the focused widget can
        // detach itself from the tree while handling the key.
        WidgetPtr focusedNow = focused.lock();
        // While a composition is open the IME owns the keyboard: Enter picks a
        // candidate, not "insert newline" or "leave the field". DefWindowProc is
        // what forwards these keys to the IME.
        if (focusedNow && focusedNow->Composing()) return false;
        // The focused control gets the key first, so Ctrl+A inside a TextBox is
        // text selection rather than a menu shortcut. Only an unhandled key falls
        // through to the accelerator table.
        if (focusedNow && focusedNow->OnKeyDown(static_cast<int>(wp), modifiers)) {
            MarkDirtyAll();
            out = 0;
            return true;
        }
        if (HandleAcceleratorKey(static_cast<int>(wp), modifiers)) {
            out = 0;
            return true;
        }
        return false;
    }

    case WM_KEYUP:
        modifiers = CurrentModifiers();
        out = 0;
        return true;

    case WM_CHAR: {
        // An IME delivers committed characters through the composition messages,
        // not here. If a composition is in progress this key belongs to the IME and
        // must not also be inserted as a literal, or "zhong" would appear as letters
        // next to the candidate.
        WidgetPtr charTarget = KeyboardTarget();
        if (charTarget && !charTarget->Composing()) {
            if (charTarget->OnChar(static_cast<wchar_t>(wp))) {
                MarkDirtyAll();
                out = 0;
                return true;
            }
        }
        return false;
    }

    case WM_CONTEXTMENU: {
        // Windows sends this on right-button release (and on the keyboard menu key,
        // with (-1,-1) instead of a point). An open overlay owns the pointer, so a
        // right-click while a menu is showing must not stack a second one.
        if (CurrentOverlay()) {
            out = 0;
            return true;
        }
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (pt.x == -1 && pt.y == -1) return false; // keyboard: no point to hit-test
        ScreenToClient(hwnd, &pt);
        // Walk up from the deepest hit until someone claims it: a tab strip owns the
        // menu even when the click landed on the title text inside a tab.
        for (Widget* w = Hit(pt.x, pt.y); w != nullptr; w = w->Parent()) {
            if (w->OnContextMenuRequest(w->ToLocal(LocalPoint(pt.x, pt.y)))) {
                MarkDirtyAll();
                out = 0;
                return true;
            }
        }
        return false;
    }

    case WM_IME_STARTCOMPOSITION:
        if (ime) ime->Start();
        out = 0;
        return true;

    case WM_IME_COMPOSITION:
        if (ime) ime->Compose(static_cast<unsigned long long>(lp));
        MarkDirtyAll();
        out = 0;
        return true;

    case WM_IME_ENDCOMPOSITION:
        if (ime) ime->End();
        MarkDirtyAll();
        out = 0;
        return true;

    case WM_IME_NOTIFY:
        if (ime) ime->Notify(static_cast<unsigned>(wp));
        out = 0;
        return true;

    case WM_CLOSE:
        if (hooks.onClosing && !hooks.onClosing()) {
            out = 0;
            return true;
        }
        // Save before destroying: GetWindowPlacement needs a live window, and a
        // cancelled close above must not move the remembered rectangle.
        if (!desc.placementPath.empty()) SavePlacementFile();
        DestroyWindow(hwnd);
        out = 0;
        return true;

    case WM_DESTROY:
        KillTimer(hwnd, kFrameTimer);
        PostQuitMessage(exitCode);
        out = 0;
        return true;

    case WM_NCDESTROY:
        // The HWND is gone; keeping it would let Invalidate() and Paint() call into
        // a window handle the system may already have reused.
        this->hwnd = nullptr;
        SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        return false;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------

AppWindow::AppWindow() : impl_(std::make_unique<Impl>()) {}

AppWindow::~AppWindow() {
    if (!impl_) return;
    Impl& s = *impl_;
    if (s.themeSource) s.themeSource->Unsubscribe(&s.themeObserver);
    if (s.hwnd) DestroyWindow(s.hwnd);
    s.ReleaseTree();
    // Detaching first releases the cached brushes/formats, which are COM objects
    // created by the target: they must not outlive it.
    s.paint.Attach(nullptr, nullptr);
    s.ime.reset();
    s.target.Reset();
    s.d2d.Reset();
    s.dwrite.Reset();
}

} // namespace wui
