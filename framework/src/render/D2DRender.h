// SPDX-License-Identifier: MIT
// Real backend: DirectWrite text metrics + Direct2D rendering into a WIC
// bitmap. Used by the snapshot tool to prove the abstraction works with the
// production graphics stack (no HWND required).
#pragma once

#include "Core.h"
#include "SoftwareRender.h"

#include <cstdint>
#include <string>
#include <vector>

// Forward-declared at GLOBAL scope: a `struct X` inside the parameter list below
// would declare wui::X and then never match the ::X the host passes in (COM
// interfaces live in the global namespace).
struct ID2D1HwndRenderTarget;
struct IDWriteFactory;

namespace wui {

// DirectWrite-backed text service.
class DWriteTextService final : public ITextService {
public:
    DWriteTextService();
    ~DWriteTextService() override;
    bool Valid() const { return factory_ != nullptr; }

    Size Measure(const std::wstring& text, float fontSize, int weight,
                  const std::wstring& family, bool italic = false) override;
    float LineHeight(float fontSize, const std::wstring& family) override;

    struct Impl;
    Impl* GetImpl() { return impl_.get(); }

private:
    struct ImplHandle;
    std::unique_ptr<struct Impl> impl_;
    void* factory_ = nullptr;
};

// ---------------------------------------------------------------------------
// Production PaintCtx: an ID2D1HwndRenderTarget backend.
//
// This belongs to the framework rather than to a sample host, because every host
// otherwise rewrites it and the copies drift: the first consumer (Jmark) copied it
// and lost the transform stack, so ScaleY/Rotation silently did nothing; the same
// copy also re-created a D2D bitmap per DrawBitmap call.
//
// Ownership is deliberately split: the HOST owns the HWND and the render target
// (it is the only one that sees WM_SIZE and D2DERR_RECREATE_TARGET), and this
// object owns the caches that must die with the target. Attaching a new target
// drops them, so a lost device cannot leave stale brushes behind.
//
// DIPs in, pixels out: every rect and size handed to this class is in DIPs and the
// target's DPI matrix does the scaling, exactly like the widget layout assumes.
// ---------------------------------------------------------------------------
class HwndPaintContext final : public PaintCtx {
public:
    HwndPaintContext();
    ~HwndPaintContext() override;
    HwndPaintContext(const HwndPaintContext&) = delete;
    HwndPaintContext& operator=(const HwndPaintContext&) = delete;

    // `target` must outlive the calls made before the next Attach. `dwrite` may be
    // null: text is then laid out but not drawn, which is what the headless probes
    // need. Passing a null target detaches and releases every cached resource.
    void Attach(ID2D1HwndRenderTarget* target, IDWriteFactory* dwrite);
    // The palette for the next frame. Cached brushes are keyed on the RESOLVED
    // colour, so a theme switch misses the cache once instead of needing a purge.
    void SetPalette(const ThemePalette& palette);
    // A DPI change invalidates cache entries: brushes carry no DPI, but nothing
    // keys them on it, and cached text formats are sized in DIPs that the target
    // now rasterises at a different scale.
    void SetDpi(float dpi);
    void ClearCaches();
    bool Valid() const;

    void FillRect(const Rect& r, const Color& c) override;
    void FillRoundRect(const Rect& r, float radius, const Color& c) override;
    void StrokeRect(const Rect& r, const Color& c, float width, float radius) override;
    void FillEllipse(const Rect& r, const Color& c) override;
    void FillPolygon(const Point* pts, size_t count, const Color& c) override;
    void DrawLine(const Point& a, const Point& b, const Color& c, float width) override;
    void DrawBitmap(const Bitmap* bitmap, const Rect& dest, const Rect* clip) override;
    void DrawText(const std::wstring& text, const Rect& r, const Color& c, float fontSize,
                  int weight, TextAlign align, const std::wstring& family,
                  bool italic = false) override;
    void DrawTextSingleLine(const std::wstring& text, const Rect& r, const Color& c,
                            float fontSize, int weight, TextAlign align,
                            const std::wstring& family, bool italic = false) override;
    void PushClip(const Rect& r) override;
    void PopClip() override;
    void PushOpacity(float multiplier) override;
    void PopOpacity() override;
    void PushTransform(const PaintTransform& t) override;
    void PopTransform() override;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

// Direct2D renderer that draws a widget tree into a WIC bitmap and saves PNG.
class D2DSnapshotRenderer {
public:
    D2DSnapshotRenderer(int width, int height, ThemeKind theme);
    ~D2DSnapshotRenderer();
    bool Valid() const;
    const char* ErrorMessage() const;

    // Renders and returns the raw BGRA pixels (top-down).
    bool Render(class Widget& root, std::vector<uint32_t>& pixels);
    bool SavePng(const std::wstring& path);
    uint64_t HashPixels(const std::vector<uint32_t>& pixels) const;
    // Returns true when WIC reports the saved file can be decoded.
    static bool VerifyPng(const std::wstring& path, int& width, int& height);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace wui
