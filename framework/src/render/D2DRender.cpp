// SPDX-License-Identifier: MIT
#include "D2DRender.h"

#include "Widget.h"

#include <windows.h>
#include <wincodec.h>

#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

// winuser.h maps DrawText to DrawTextW under UNICODE; our paint context uses
// the name as a plain virtual method, so drop the macro here.
#undef DrawText

using Microsoft::WRL::ComPtr;

namespace wui {

// ---------------------------------------------------------------------------
// COM / factory bootstrap
// ---------------------------------------------------------------------------
namespace {
struct ComScope {
    HRESULT hr = E_FAIL;
    ComScope() { hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); }
    ~ComScope() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

// Native antialiased polygon fill shared by the D2D paint contexts.
void FillPolygonD2D(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush,
                    const Point* pts, size_t count) {
    if (!target || !brush || !pts || count < 3) return;
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    if (!factory) return;
    ComPtr<ID2D1PathGeometry> geometry;
    if (FAILED(factory->CreatePathGeometry(geometry.GetAddressOf()))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geometry->Open(sink.GetAddressOf()))) return;
    std::vector<D2D1_POINT_2F> dpts(count);
    for (size_t i = 0; i < count; ++i) dpts[i] = D2D1::Point2F(pts[i].x, pts[i].y);
    sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
    sink->BeginFigure(dpts[0], D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(dpts.data() + 1, static_cast<UINT32>(count - 1));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return;
    target->FillGeometry(geometry.Get(), brush);
}
} // namespace

D2D1_COLOR_F ToD2DColor(const Color& c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }

// ---------------------------------------------------------------------------
// DWriteTextService
// ---------------------------------------------------------------------------
struct DWriteTextService::Impl {
    // The apartment outlives the factory on purpose: member order puts the
    // ComScope first, so ~Impl releases the factory while COM is still
    // initialized. Releasing after CoUninitialize crashed the process at exit
    // (the static service destructs after its constructor's scope is long gone).
    ComScope com;
    ComPtr<IDWriteFactory> factory;
    std::map<std::wstring, ComPtr<IDWriteTextLayout>> layouts;
};

DWriteTextService::DWriteTextService() : impl_(std::make_unique<Impl>()) {
    ComScope com;
    HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                     reinterpret_cast<IUnknown**>(impl_->factory.GetAddressOf()));
    if (FAILED(hr)) {
        impl_.reset();
        return;
    }
    factory_ = impl_->factory.Get();
}

DWriteTextService::~DWriteTextService() = default;

Size DWriteTextService::Measure(const std::wstring& text, float fontSize, int weight,
                                  const std::wstring& family, bool italic) {
    if (!impl_ || !impl_->factory) {
        return FakeTextService{}.Measure(text, fontSize, weight, family, italic);
    }
    if (text.empty()) return Size{0, fontSize * 1.33f};
    const std::wstring key = text + L"|" + std::to_wstring(static_cast<int>(fontSize)) + L"|" +
                             std::to_wstring(weight) + (italic ? L"|i" : L"|n");
    auto it = impl_->layouts.find(key);
    if (it == impl_->layouts.end()) {
        if (impl_->layouts.size() > 512) impl_->layouts.clear(); // Simple LRU-ish bound.
        ComPtr<IDWriteTextFormat> format;
        HRESULT hr = impl_->factory->CreateTextFormat(family.empty() ? L"Segoe UI" : family.c_str(), nullptr,
                                                      static_cast<DWRITE_FONT_WEIGHT>(FontWeightToDWrite(weight)),
                                                      italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                      fontSize, L"", format.GetAddressOf());
        if (FAILED(hr)) return FakeTextService{}.Measure(text, fontSize, weight, family, italic);
        ComPtr<IDWriteTextLayout> layout;
        hr = impl_->factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                              format.Get(), 10000.0f, 1000.0f, layout.GetAddressOf());
        if (FAILED(hr)) return FakeTextService{}.Measure(text, fontSize, weight, family, italic);
        it = impl_->layouts.emplace(key, layout).first;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(it->second->GetMetrics(&metrics))) return FakeTextService{}.Measure(text, fontSize, weight, family, italic);
    return Size{metrics.width, metrics.height};
}

float DWriteTextService::LineHeight(float fontSize, const std::wstring&) {
    // Kept as a constant multiple rather than measured: line height varies by font, but a
    // layout that jitters when a family changes is worse than one that is slightly loose.
    return fontSize * 1.33f;
}

// ---------------------------------------------------------------------------
// HwndPaintContext
// ---------------------------------------------------------------------------
struct HwndPaintContext::Impl {
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<IDWriteFactory> dwrite;
    ThemePalette palette = LightPalette();
    std::map<uint32_t, ComPtr<ID2D1SolidColorBrush>> brushes;
    std::map<std::wstring, ComPtr<IDWriteTextFormat>> formats;
    std::vector<float> opacities;
    std::vector<D2D1_MATRIX_3X2_F> transforms;

    static D2D1_RECT_F R(const Rect& r) { return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h); }

    // Opacity is folded into the colour at draw time rather than pushed into D2D:
    // the only colour a backend sees is already resolved, so a faded subtree is one
    // alpha multiplication instead of a layer per widget.
    Color Tint(Color c) const {
        if (c.token != Token::None) return c;
        for (float o : opacities) c.a *= o;
        return c;
    }

    ID2D1SolidColorBrush* Brush(const Color& c) {
        const uint32_t key = (static_cast<uint32_t>(c.a * 255 + 0.5f) << 24) |
                             (static_cast<uint32_t>(c.r * 255 + 0.5f) << 16) |
                             (static_cast<uint32_t>(c.g * 255 + 0.5f) << 8) |
                             static_cast<uint32_t>(c.b * 255 + 0.5f);
        auto it = brushes.find(key);
        if (it != brushes.end()) return it->second.Get();
        ComPtr<ID2D1SolidColorBrush> brush;
        if (!target || FAILED(target->CreateSolidColorBrush(D2D1::ColorF(c.r, c.g, c.b, c.a),
                                                            brush.GetAddressOf()))) {
            return nullptr;
        }
        return brushes.emplace(key, brush).first->second.Get();
    }

    IDWriteTextFormat* Format(float fontSize, int weight, const std::wstring& family,
                              bool noWrap = false, bool italic = false) {
        // Family is part of the key: two families at one size are different formats.
        // Wrapping is part of it too: a tab title and a paragraph need different
        // DWrite formats at the same size, or one of them wraps against the other.
        const std::wstring key = std::to_wstring(static_cast<int>(fontSize * 4)) + L"/" +
                                 std::to_wstring(weight) + L"/" + family +
                                 (noWrap ? L"/nowrap" : L"") +
                                 (italic ? L"/i" : L"");
        auto it = formats.find(key);
        if (it != formats.end()) return it->second.Get();
        if (!dwrite) return nullptr;
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(dwrite->CreateTextFormat(
                family.empty() ? L"Segoe UI" : family.c_str(), nullptr,
                static_cast<DWRITE_FONT_WEIGHT>(FontWeightToDWrite(weight)),
                italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSize, L"",
                format.GetAddressOf()))) {
            return nullptr;
        }
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (noWrap) format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return formats.emplace(key, format).first->second.Get();
    }
};

HwndPaintContext::HwndPaintContext() : impl_(std::make_unique<Impl>()) {}
HwndPaintContext::~HwndPaintContext() = default;

void HwndPaintContext::Attach(ID2D1HwndRenderTarget* target, IDWriteFactory* dwrite) {
    // Everything cached was created BY the previous target (or for its DPI), so a
    // new one must not inherit any of it.
    impl_->brushes.clear();
    impl_->formats.clear();
    impl_->target = target;
    impl_->dwrite = dwrite;
}

void HwndPaintContext::SetPalette(const ThemePalette& palette) { impl_->palette = palette; }

void HwndPaintContext::SetDpi(float dpi) {
    // The target keeps its pixel size; only the DIP -> pixel mapping changes, so a
    // resize is the host's business (WM_SIZE), not this call's.
    if (impl_->target) impl_->target->SetDpi(dpi, dpi);
    ClearCaches();
}

void HwndPaintContext::ClearCaches() {
    impl_->brushes.clear();
    impl_->formats.clear();
}

bool HwndPaintContext::Valid() const { return impl_->target != nullptr; }

void HwndPaintContext::FillRect(const Rect& r, const Color& c) {
    auto* b = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    if (b) impl_->target->FillRectangle(Impl::R(r), b);
}

void HwndPaintContext::FillRoundRect(const Rect& r, float radius, const Color& c) {
    auto* b = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    if (b) impl_->target->FillRoundedRectangle(D2D1::RoundedRect(Impl::R(r), radius, radius), b);
}

void HwndPaintContext::StrokeRect(const Rect& r, const Color& c, float width, float radius) {
    auto* b = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    if (b) impl_->target->DrawRoundedRectangle(D2D1::RoundedRect(Impl::R(r), radius, radius), b, width);
}

void HwndPaintContext::FillEllipse(const Rect& r, const Color& c) {
    auto* b = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    if (!b) return;
    impl_->target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.x + r.w * 0.5f, r.y + r.h * 0.5f),
                                             r.w * 0.5f, r.h * 0.5f),
                               b);
}

void HwndPaintContext::FillPolygon(const Point* pts, size_t count, const Color& c) {
    auto* b = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    FillPolygonD2D(impl_->target.Get(), b, pts, count);
}

void HwndPaintContext::DrawLine(const Point& a, const Point& b, const Color& c, float width) {
    auto* brush = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    if (brush) impl_->target->DrawLine(D2D1::Point2F(a.x, a.y), D2D1::Point2F(b.x, b.y), brush, width);
}

void HwndPaintContext::DrawBitmap(const Bitmap* bitmap, const Rect& dest, const Rect* clip) {
    if (bitmap == nullptr || !bitmap->Valid() || !impl_->target) return;
    // Premultiply on the way in: the decoder hands out straight alpha and D2D wants
    // premultiplied, or transparent edges show bright fringes.
    std::vector<uint32_t> premul(bitmap->pixels.size());
    for (size_t i = 0; i < bitmap->pixels.size(); ++i) {
        const uint32_t p = bitmap->pixels[i];
        const uint32_t a = (p >> 24) & 0xFF;
        const uint32_t r = ((p >> 16) & 0xFF) * a / 255;
        const uint32_t g = ((p >> 8) & 0xFF) * a / 255;
        const uint32_t b = (p & 0xFF) * a / 255;
        premul[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    ComPtr<ID2D1Bitmap> d2d;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(impl_->target->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(bitmap->width), static_cast<UINT32>(bitmap->height)),
            premul.data(), static_cast<UINT32>(bitmap->width) * 4, props, d2d.GetAddressOf()))) {
        return;
    }
    if (clip != nullptr) {
        // Circular crop for PersonPicture: an ellipse mask, not an axis-aligned clip,
        // because clipping to the bounding box would leave the picture's corners.
        ComPtr<ID2D1Factory> factory;
        impl_->target->GetFactory(factory.GetAddressOf());
        ComPtr<ID2D1EllipseGeometry> geom;
        const D2D1_RECT_F d = Impl::R(dest);
        if (factory && SUCCEEDED(factory->CreateEllipseGeometry(
                            D2D1::Ellipse(D2D1::Point2F(d.left + (d.right - d.left) * 0.5f,
                                                        d.top + (d.bottom - d.top) * 0.5f),
                                          (d.right - d.left) * 0.5f, (d.bottom - d.top) * 0.5f),
                            geom.GetAddressOf()))) {
            ComPtr<ID2D1Layer> layer;
            D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters();
            params.geometricMask = geom.Get();
            params.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
            params.contentBounds = d;
            if (SUCCEEDED(impl_->target->CreateLayer(nullptr, layer.GetAddressOf()))) {
                impl_->target->PushLayer(params, layer.Get());
                impl_->target->DrawBitmap(d2d.Get(), d, 1.0f,
                                          D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                impl_->target->PopLayer();
                return;
            }
        }
    }
    impl_->target->DrawBitmap(d2d.Get(), Impl::R(dest), 1.0f,
                              D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

void HwndPaintContext::DrawText(const std::wstring& text, const Rect& r, const Color& c,
                                float fontSize, int weight, TextAlign align,
                                const std::wstring& family, bool italic) {
    if (!impl_->target || text.empty()) return;
    auto* b = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    auto* f = impl_->Format(fontSize, weight, family, false, italic);
    if (!b || !f) return;
    f->SetTextAlignment(align == TextAlign::Center   ? DWRITE_TEXT_ALIGNMENT_CENTER
                        : align == TextAlign::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                    : DWRITE_TEXT_ALIGNMENT_LEADING);
    // DrawTextW, not DrawText: winuser.h maps DrawText onto DrawTextW under
    // UNICODE, and d2d1.h is parsed in this translation unit while that macro is
    // live -- so the interface member itself is named DrawTextW here. The #undef
    // further up only affects source text below it. (Same call the snapshot
    // renderer below already makes.)
    ID2D1RenderTarget* target = impl_->target.Get();
    target->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), f, Impl::R(r), b,
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void HwndPaintContext::DrawTextSingleLine(const std::wstring& text, const Rect& r, const Color& c,
                                          float fontSize, int weight, TextAlign align,
                                          const std::wstring& family, bool italic) {
    if (!impl_->target || text.empty()) return;
    auto* b = impl_->Brush(impl_->Tint(ResolveColor(c, impl_->palette)));
    auto* f = impl_->Format(fontSize, weight, family, true, italic);
    if (!b || !f) return;
    f->SetTextAlignment(align == TextAlign::Center   ? DWRITE_TEXT_ALIGNMENT_CENTER
                        : align == TextAlign::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                    : DWRITE_TEXT_ALIGNMENT_LEADING);
    impl_->target->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), f, Impl::R(r), b,
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void HwndPaintContext::PushClip(const Rect& r) {
    if (impl_->target) impl_->target->PushAxisAlignedClip(Impl::R(r), D2D1_ANTIALIAS_MODE_ALIASED);
}

void HwndPaintContext::PopClip() {
    if (impl_->target) impl_->target->PopAxisAlignedClip();
}

void HwndPaintContext::PushOpacity(float multiplier) { impl_->opacities.push_back(multiplier); }

void HwndPaintContext::PopOpacity() {
    if (!impl_->opacities.empty()) impl_->opacities.pop_back();
}

void HwndPaintContext::PushTransform(const PaintTransform& t) {
    if (!impl_->target) return;
    D2D1_MATRIX_3X2_F current{};
    impl_->target->GetTransform(&current);
    impl_->transforms.push_back(current);
    const D2D1_POINT_2F pivot = D2D1::Point2F(t.pivot.x, t.pivot.y);
    const D2D1_MATRIX_3X2_F local =
        D2D1::Matrix3x2F::Scale(t.scaleX, t.scaleY, pivot) *
        D2D1::Matrix3x2F::Rotation(t.rotation, pivot) *
        D2D1::Matrix3x2F::Translation(t.translate.x, t.translate.y);
    impl_->target->SetTransform(current * local);
}

void HwndPaintContext::PopTransform() {
    if (!impl_->target || impl_->transforms.empty()) return;
    impl_->target->SetTransform(impl_->transforms.back());
    impl_->transforms.pop_back();
}

// ---------------------------------------------------------------------------
// D2DSnapshotRenderer
// ---------------------------------------------------------------------------
struct D2DSnapshotRenderer::Impl {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<IDWriteFactory> dwrite;
    std::map<uint32_t, ComPtr<ID2D1SolidColorBrush>> brushes;
    std::map<std::wstring, ComPtr<IDWriteTextFormat>> formats;
    int width = 0;
    int height = 0;
    ThemeKind theme = ThemeKind::Light;
    std::string error;

    bool Init(int w, int h) {
        width = w;
        height = h;
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
        if (FAILED(hr)) {
            error = "D2D1CreateFactory failed";
            return false;
        }
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(wic.GetAddressOf()));
        if (FAILED(hr)) {
            error = "WIC factory creation failed";
            return false;
        }
        hr = wic->CreateBitmap(static_cast<UINT>(w), static_cast<UINT>(h), GUID_WICPixelFormat32bppPBGRA,
                               WICBitmapCacheOnLoad, bitmap.GetAddressOf());
        if (FAILED(hr)) {
            error = "WIC CreateBitmap failed";
            return false;
        }
        hr = d2d->CreateWicBitmapRenderTarget(
            bitmap.Get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                                       D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                                                         D2D1_ALPHA_MODE_PREMULTIPLIED)),
            target.GetAddressOf());
        if (FAILED(hr)) {
            error = "CreateWicBitmapRenderTarget failed";
            return false;
        }
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
        if (FAILED(hr)) {
            error = "DWrite create failed";
            return false;
        }
        return true;
    }

    ID2D1SolidColorBrush* Brush(const Color& c) {
        const uint32_t key = (static_cast<uint32_t>(c.a * 255.0f + 0.5f) << 24) |
                             (static_cast<uint32_t>(c.r * 255.0f + 0.5f) << 16) |
                             (static_cast<uint32_t>(c.g * 255.0f + 0.5f) << 8) |
                             static_cast<uint32_t>(c.b * 255.0f + 0.5f);
        auto it = brushes.find(key);
        if (it != brushes.end()) return it->second.Get();
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(target->CreateSolidColorBrush(ToD2DColor(c), brush.GetAddressOf()))) return nullptr;
        auto inserted = brushes.emplace(key, brush).first;
        return inserted->second.Get();
    }

    IDWriteTextFormat* Format(float fontSize, int weight, const std::wstring& family,
                              bool italic = false) {
        // The family is part of the key: two families at one size are different formats,
        // and a cache without it would silently draw the first one everywhere.
        const std::wstring key = std::to_wstring(static_cast<int>(fontSize * 4)) + L"/" +
                                 std::to_wstring(weight) + L"/" + family +
                                 (italic ? L"/i" : L"");
        auto it = formats.find(key);
        if (it != formats.end()) return it->second.Get();
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(dwrite->CreateTextFormat(
                family.empty() ? L"Segoe UI" : family.c_str(), nullptr,
                static_cast<DWRITE_FONT_WEIGHT>(FontWeightToDWrite(weight)),
                italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSize, L"",
                format.GetAddressOf())))
            return nullptr;
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        auto inserted = formats.emplace(key, format).first;
        return inserted->second.Get();
    }
};

namespace {

class D2DPaintContext final : public PaintCtx {
public:
    D2DPaintContext(D2DSnapshotRenderer::Impl& impl, const ThemePalette& palette)
        : impl_(impl), palette_(palette) {}

    void FillRect(const Rect& r, const Color& c) override {
        auto* brush = impl_.Brush(Tint(ResolveColor(c, palette_)));
        if (!brush) return;
        impl_.target->FillRectangle(RectF(r), brush);
    }

    void FillRoundRect(const Rect& r, float radius, const Color& c) override {
        auto* brush = impl_.Brush(Tint(ResolveColor(c, palette_)));
        if (!brush) return;
        impl_.target->FillRoundedRectangle(D2D1::RoundedRect(RectF(r), radius, radius), brush);
    }

    void StrokeRect(const Rect& r, const Color& c, float width, float radius) override {
        auto* brush = impl_.Brush(Tint(ResolveColor(c, palette_)));
        if (!brush) return;
        impl_.target->DrawRoundedRectangle(D2D1::RoundedRect(RectF(r), radius, radius), brush, width);
    }

    void FillEllipse(const Rect& r, const Color& c) override {
        auto* brush = impl_.Brush(Tint(ResolveColor(c, palette_)));
        if (!brush) return;
        impl_.target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.x + r.w * 0.5f, r.y + r.h * 0.5f),
                                                r.w * 0.5f, r.h * 0.5f),
                                  brush);
    }

    void FillPolygon(const Point* pts, size_t count, const Color& c) override {
        auto* brush = impl_.Brush(Tint(ResolveColor(c, palette_)));
        FillPolygonD2D(impl_.target.Get(), brush, pts, count);
    }

    void DrawBitmap(const Bitmap* bitmap, const Rect& dest, const Rect* clip) override {
        if (bitmap == nullptr || !bitmap->Valid()) return;
        ID2D1RenderTarget* target = impl_.target.Get();
        if (target == nullptr) return;
        // Built per call: images are painted rarely compared to text, and caching
        // D2D bitmaps per source would need a lifetime story the service already owns.
        ComPtr<ID2D1Bitmap> d2dBitmap;
        const D2D1_BITMAP_PROPERTIES props =
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                                     D2D1_ALPHA_MODE_PREMULTIPLIED),
                                   96.0f, 96.0f);
        // The decoder hands out straight (non-premultiplied) alpha; D2D wants
        // premultiplied, so convert on the way in. Getting this wrong shows up as bright
        // fringes around transparent edges.
        std::vector<uint32_t> premul(bitmap->pixels.size());
        for (size_t i = 0; i < bitmap->pixels.size(); ++i) {
            const uint32_t p = bitmap->pixels[i];
            const uint32_t a = (p >> 24) & 0xFF;
            const uint32_t r = ((p >> 16) & 0xFF) * a / 255;
            const uint32_t g = ((p >> 8) & 0xFF) * a / 255;
            const uint32_t b = (p & 0xFF) * a / 255;
            premul[i] = (a << 24) | (r << 16) | (g << 8) | b;
        }
        if (FAILED(target->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(bitmap->width),
                                                    static_cast<UINT32>(bitmap->height)),
                                        premul.data(),
                                        static_cast<UINT32>(bitmap->width) * 4, props,
                                        d2dBitmap.GetAddressOf()))) {
            return;
        }
        const D2D1_RECT_F dst = RectF(dest);
        // Plain bilinear only. The legacy ID2D1RenderTarget::DrawBitmap accepts
        // only the two D2D1_BITMAP_INTERPOLATION_MODE values; passing the
        // D2D1.1 HIGH_QUALITY_CUBIC value through it made every snapshot render
        // that blitted an image fail with E_INVALIDARG at EndDraw.
        const D2D1_BITMAP_INTERPOLATION_MODE mode = D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
        // A circular avatar needs the bitmap masked to an ellipse. D2D does that with a
        // layer + geometry mask rather than a clip, because an elliptical clip is not the
        // same thing as an axis-aligned one -- clipping to the bounding box would leave
        // the corners of the picture visible.
        if (clip != nullptr) {
            ComPtr<ID2D1Factory> factory;
            target->GetFactory(factory.GetAddressOf());
            if (factory) {
                ComPtr<ID2D1EllipseGeometry> ellipse;
                const D2D1_ELLIPSE e =
                    D2D1::Ellipse(D2D1::Point2F(dst.left + (dst.right - dst.left) * 0.5f,
                                                dst.top + (dst.bottom - dst.top) * 0.5f),
                                  (dst.right - dst.left) * 0.5f,
                                  (dst.bottom - dst.top) * 0.5f);
                if (SUCCEEDED(factory->CreateEllipseGeometry(e, ellipse.GetAddressOf()))) {
                    ComPtr<ID2D1Layer> layer;
                    D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters();
                    params.geometricMask = ellipse.Get();
                    params.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
                    params.contentBounds = dst;
                    if (SUCCEEDED(target->CreateLayer(nullptr, layer.GetAddressOf()))) {
                        target->PushLayer(params, layer.Get());
                        target->DrawBitmap(d2dBitmap.Get(), dst, 1.0f,
                                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        target->PopLayer();
                        return;
                    }
                }
            }
        }
        target->DrawBitmap(d2dBitmap.Get(), dst, 1.0f, mode);
    }

    void DrawLine(const Point& a, const Point& b, const Color& c, float width) override {
        auto* brush = impl_.Brush(Tint(ResolveColor(c, palette_)));
        if (!brush) return;
        impl_.target->DrawLine(D2D1::Point2F(a.x, a.y), D2D1::Point2F(b.x, b.y), brush, width);
    }

    void DrawText(const std::wstring& text, const Rect& r, const Color& c, float fontSize,
                  int weight, TextAlign align, const std::wstring& family,
                  bool italic = false) override {
        auto* brush = impl_.Brush(Tint(ResolveColor(c, palette_)));
        auto* format = impl_.Format(fontSize, weight, family, italic);
        if (!brush || !format) return;
        format->SetTextAlignment(align == TextAlign::Center   ? DWRITE_TEXT_ALIGNMENT_CENTER
                                 : align == TextAlign::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                             : DWRITE_TEXT_ALIGNMENT_LEADING);
        impl_.target->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, RectF(r), brush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void PushClip(const Rect& r) override { impl_.target->PushAxisAlignedClip(RectF(r), D2D1_ANTIALIAS_MODE_ALIASED); }
    void PopClip() override { impl_.target->PopAxisAlignedClip(); }

    void PushOpacity(float multiplier) override { opacities_.push_back(multiplier); }
    void PopOpacity() override {
        if (!opacities_.empty()) opacities_.pop_back();
    }

    void PushTransform(const PaintTransform& t) override {
        D2D1_MATRIX_3X2_F current{};
        impl_.target->GetTransform(&current);
        transforms_.push_back(current);
        const D2D1_POINT_2F pivot = D2D1::Point2F(t.pivot.x, t.pivot.y);
        const D2D1_MATRIX_3X2_F local =
            D2D1::Matrix3x2F::Scale(t.scaleX, t.scaleY, pivot) *
            D2D1::Matrix3x2F::Rotation(t.rotation, pivot) *
            D2D1::Matrix3x2F::Translation(t.translate.x, t.translate.y);
        impl_.target->SetTransform(current * local);
    }

    void PopTransform() override {
        if (transforms_.empty()) return;
        impl_.target->SetTransform(transforms_.back());
        transforms_.pop_back();
    }

private:
    static D2D1_RECT_F RectF(const Rect& r) {
        return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
    }

    Color Tint(Color c) const {
        if (c.token != Token::None) return c;
        for (float o : opacities_) c.a *= o;
        return c;
    }

    D2DSnapshotRenderer::Impl& impl_;
    const ThemePalette& palette_;
    std::vector<float> opacities_;
    std::vector<D2D1_MATRIX_3X2_F> transforms_;
};

} // namespace

// COM is process-wide and refcounted. Initialise once and never uninitialise
// while any COM smart pointer may still be alive: pairing CoInitializeEx with
// CoUninitialize per instance tore COM down before the previous instance's
// ComPtr members ran their destructors (observed as an access violation when
// creating the second renderer).
namespace {
void EnsureCom() {
    static const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    (void)hr;
}
} // namespace

D2DSnapshotRenderer::D2DSnapshotRenderer(int width, int height, ThemeKind theme)
    : impl_(std::make_unique<Impl>()) {
    impl_->theme = theme;
    EnsureCom();
    impl_->Init(width, height);
}

D2DSnapshotRenderer::~D2DSnapshotRenderer() = default;

bool D2DSnapshotRenderer::Valid() const { return impl_ && impl_->target && impl_->error.empty(); }
const char* D2DSnapshotRenderer::ErrorMessage() const {
    return impl_ ? impl_->error.c_str() : "no impl";
}

bool D2DSnapshotRenderer::Render(Widget& root, std::vector<uint32_t>& pixels) {
    if (!Valid()) return false;
    const ThemePalette palette = MakePalette(impl_->theme);
    impl_->target->BeginDraw();
    // Premultiplied target: clear to the page background so alpha==255 everywhere.
    impl_->target->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
    D2DPaintContext ctx(*impl_, palette);
    root.PaintTree(ctx, palette);
    const HRESULT hr = impl_->target->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) return false;
    if (FAILED(hr)) return false;

    // Copy pixels out through a WIC lock.
    ComPtr<IWICBitmapLock> lock;
    WICRect rect{0, 0, impl_->width, impl_->height};
    if (FAILED(impl_->bitmap->Lock(&rect, WICBitmapLockRead, lock.GetAddressOf()))) return false;
    UINT stride = 0;
    UINT size = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &data))) return false;
    pixels.resize(static_cast<size_t>(impl_->width) * static_cast<size_t>(impl_->height));
    for (int y = 0; y < impl_->height; ++y) {
        const uint32_t* row = reinterpret_cast<const uint32_t*>(data + static_cast<size_t>(y) * stride);
        for (int x = 0; x < impl_->width; ++x) {
            const uint32_t bgra = row[x];
            // Reorder to 0xAARRGGBB for a stable hash.
            const uint32_t a = (bgra >> 24) & 0xFF;
            const uint32_t r = (bgra >> 16) & 0xFF;
            const uint32_t g = (bgra >> 8) & 0xFF;
            const uint32_t b = bgra & 0xFF;
            pixels[static_cast<size_t>(y) * impl_->width + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    return true;
}

uint64_t D2DSnapshotRenderer::HashPixels(const std::vector<uint32_t>& pixels) const {
    uint64_t h = 1469598103934665603ull;
    for (uint32_t px : pixels) {
        for (int i = 0; i < 4; ++i) {
            h ^= (px >> (i * 8)) & 0xFF;
            h *= 1099511628211ull;
        }
    }
    return h;
}

bool D2DSnapshotRenderer::SavePng(const std::wstring& path) {
    if (!Valid()) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(impl_->wic->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(impl_->wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())))
        return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), props.GetAddressOf()))) return false;
    if (FAILED(frame->Initialize(props.Get()))) return false;
    if (FAILED(frame->SetSize(static_cast<UINT>(impl_->width), static_cast<UINT>(impl_->height))))
        return false;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppPBGRA;
    if (FAILED(frame->SetPixelFormat(&format))) return false;
    if (FAILED(frame->WriteSource(impl_->bitmap.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;
    return true;
}

bool D2DSnapshotRenderer::VerifyPng(const std::wstring& path, int& width, int& height) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(wic.GetAddressOf()))))
        return false;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())))
        return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return false;
    UINT w = 0;
    UINT h = 0;
    if (FAILED(frame->GetSize(&w, &h))) return false;
    width = static_cast<int>(w);
    height = static_cast<int>(h);
    return true;
}

} // namespace wui
