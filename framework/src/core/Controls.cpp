// SPDX-License-Identifier: MIT
#include "Controls.h"

#include "Animation.h" // Ease: the dots' wrap hop uses the same curve as transitions.
#include "Image.h" // IImageService: the control asks for a decoder, it never decodes.
#include "Overlay.h"
#include "Resources.h"
#include "TextInput.h"
#include <lunasvg.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace wui {

// ---------------------------------------------------------------------------
// TextBlock
// ---------------------------------------------------------------------------

// Greedy word wrap. Splits on spaces, keeps words whole, and honours explicit
// newlines. Falls back to per-character breaking for a single word that is
// wider than the line, so a long path never overflows.
static std::vector<std::wstring> WrapText(ITextService* svc, const std::wstring& text, float fontSize,
                                          int weight, float maxWidth,
                                          const std::wstring& family = L"") {
    std::vector<std::wstring> lines;
    if (!svc || maxWidth <= 0) {
        lines.push_back(text);
        return lines;
    }
    std::wstring current;
    size_t i = 0;
    while (i <= text.size()) {
        // Take the next word (up to a space or the explicit newline).
        size_t end = i;
        while (end < text.size() && text[end] != L' ' && text[end] != L'\n') ++end;
        const std::wstring word = text.substr(i, end - i);
        const bool newline = end < text.size() && text[end] == L'\n';

        const std::wstring candidate = current.empty() ? word : current + L" " + word;
        if (current.empty() || svc->Measure(candidate, fontSize, weight, family).w <= maxWidth) {
            current = candidate;
        } else {
            lines.push_back(current);
            current = word;
        }
        // A single word wider than the line: break it by character.
        if (!current.empty() && svc->Measure(current, fontSize, weight, family).w > maxWidth) {
            std::wstring piece;
            for (wchar_t ch : current) {
                const std::wstring test = piece + ch;
                if (!piece.empty() && svc->Measure(test, fontSize, weight, family).w > maxWidth) {
                    lines.push_back(piece);
                    piece = std::wstring(1, ch);
                } else {
                    piece = test;
                }
            }
            current = piece;
        }
        if (newline) {
            lines.push_back(current);
            current.clear();
        }
        if (end >= text.size()) break;
        i = end + 1;
    }
    if (!current.empty() || lines.empty()) lines.push_back(current);
    return lines;
}

static std::wstring TrimToWidth(const std::wstring& text, ITextService* svc, float fontSize,
                                int weight, float maxWidth, const std::wstring& family) {
    if (!svc || maxWidth <= 0) return text;
    if (svc->Measure(text, fontSize, weight, family).w <= maxWidth) return text;
    const std::wstring ellipsis = L"…";
    if (svc->Measure(ellipsis, fontSize, weight, family).w > maxWidth) return std::wstring();
    size_t lo = 0;
    size_t hi = text.size();
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (svc->Measure(text.substr(0, mid) + ellipsis, fontSize, weight, family).w <= maxWidth) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return text.substr(0, lo) + ellipsis;
}

static float EffectiveLineHeight(const Widget& widget, float fontSize, const std::wstring& family) {
    const int slot = widget.SlotOf("LineHeight");
    const float requested = slot >= 0 ? widget.Get<float>(slot) : 0.0f;
    if (requested > 0.0f) return requested;
    ITextService* svc = TextSystem::Get();
    return svc ? svc->LineHeight(fontSize, family) : fontSize * 1.33f;
}

Size TextBlock::Measure(const Size& available) {
    const int slotText = SlotOf("Text");
    const int slotSize = SlotOf("FontSize");
    const int slotPad = SlotOf("Padding");
    const int slotMargin = SlotOf("Margin");
    const int slotWeight = SlotOf("FontWeight");
    const std::wstring text = slotText >= 0 ? Get<std::wstring>(slotText) : L"";
    const float fontSize = slotSize >= 0 ? Get<float>(slotSize) : 14.0f;
    const int weight = slotWeight >= 0 ? Get<int>(slotWeight) : WeightNormal;
    // The wrapped lines must be measured with the same family that will draw them;
    // measuring with the default and drawing with Consolas breaks mid-word.
    const std::wstring family = FontFamily();
    const Thickness pad = slotPad >= 0 ? Get<Thickness>(slotPad) : Thickness{};
    const Thickness margin = slotMargin >= 0 ? Get<Thickness>(slotMargin) : Thickness{};
    const bool wrap = Get<int>(SlotOf("TextWrapping")) == 1;

    ITextService* svc = TextSystem::Get();
    // Unwrapped text ignores the constraint: it sizes to its content and the
    // parent decides whether to clip it. Wrapped text needs the width, so the
    // available space is what bounds it.
    const float maxWidth = std::max(0.0f, available.w - pad.H() - margin.H());

    if (wrap && maxWidth > 0 && !text.empty()) {
        wrappedWidth_ = maxWidth;
        wrappedLines_ = WrapText(svc, text, fontSize, weight, maxWidth, family);
        float w = 0;
        for (const auto& line : wrappedLines_) {
            const float lineW = svc ? svc->Measure(line, fontSize, weight, family).w
                                    : static_cast<float>(line.size()) * fontSize * 0.55f;
            w = std::max(w, lineW);
        }
        const float lineH = EffectiveLineHeight(*this, fontSize, family);
        desired_ = Size{w + pad.H() + margin.H(),
                        lineH * static_cast<float>(wrappedLines_.size()) + pad.V() + margin.V()};
        ApplySizeConstraints();
        return desired_;
    }

    wrappedLines_.clear();
    wrappedWidth_ = -1.0f;
    Size t{0, fontSize * 1.33f};
    if (svc) {
        if (!text.empty()) t = svc->Measure(text, fontSize, weight, family);
    } else {
        t.w = static_cast<float>(text.size()) * fontSize * 0.55f;
    }
    desired_ = Size{t.w + pad.H() + margin.H(),
                    std::max(t.h, EffectiveLineHeight(*this, fontSize, family)) + pad.V() + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void TextBlock::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    // Re-wrap when the final slot width differs from the width used at Measure
    // time (e.g. measured inside an Auto column or unbounded stack, then arranged
    // into a narrower cell). Without this, wrapped lines overflowed the box.
    if (Get<int>(SlotOf("TextWrapping")) != 1) return;
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float wrapW = std::max(0.0f, finalRect.w - margin.H() - pad.H());
    if (wrapW <= 0.0f || std::abs(wrapW - wrappedWidth_) <= 0.5f) return;
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const int weight = Get<int>(SlotOf("FontWeight"));
    const std::wstring family = FontFamily();
    wrappedLines_ = text.empty()
                        ? std::vector<std::wstring>{}
                        : WrapText(TextSystem::Get(), text, fontSize, weight, wrapW, family);
    wrappedWidth_ = wrapW;
}

void TextBlock::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const int slotPad = SlotOf("Padding");
    const int slotMargin = SlotOf("Margin");
    const Thickness pad = slotPad >= 0 ? Get<Thickness>(slotPad) : Thickness{};
    const Thickness margin = slotMargin >= 0 ? Get<Thickness>(slotMargin) : Thickness{};
    Rect box{bounds_.x + margin.l + pad.l, bounds_.y + margin.t + pad.t,
             bounds_.w - margin.H() - pad.H(), bounds_.h - margin.V() - pad.V()};
    if (box.w <= 0) return;
    std::wstring text = Get<std::wstring>(SlotOf("Text"));
    if (text.empty()) return;
    const Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    const TextAlign align = static_cast<TextAlign>(Get<int>(SlotOf("TextAlignment")));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const int weight = Get<int>(SlotOf("FontWeight"));
    const std::wstring family = FontFamily();
    if (wrappedLines_.size() > 1) {
        const float lineH = EffectiveLineHeight(*this, fontSize, family);
        float y = box.y;
        for (const auto& line : wrappedLines_) {
            ctx.DrawText(line, Rect{box.x, y, box.w, lineH}, fg, fontSize, weight, align, family);
            y += lineH;
        }
        return;
    }
    const int trimSlot = SlotOf("TextTrimming");
    if (trimSlot >= 0 && Get<int>(trimSlot) == 1) {
        text = TrimToWidth(text, TextSystem::Get(), fontSize, weight, box.w, family);
    }
    ctx.DrawText(text, box, fg, fontSize, weight, align, family);
}

// ---------------------------------------------------------------------------
// RichText / Run
// ---------------------------------------------------------------------------

Size Run::Measure(const Size&) {
    // A Run is a declaration, not a control: its text is measured by the
    // paragraph that owns it, so asking it for a size must not invent one.
    desired_ = Size{0, 0};
    return desired_;
}

namespace {

// Everything a span needs at paint time, resolved once per run rather than per
// piece: a piece may be one word, and re-reading six slots per word would make a
// long paragraph the slowest thing on the page.
struct SpanStyle {
    float fontSize = 14.0f;
    int weight = WeightNormal;
    std::wstring family;
    Color color;
    bool code = false;
};

SpanStyle StyleOfSpan(const Widget& run, float defaultSize, const std::wstring& defaultFamily) {
    SpanStyle s;
    const int sizeSlot = run.SlotOf("FontSize");
    // 0 means "inherit": a span that says nothing about size is exactly as large
    // as the paragraph around it, which is what keeps prose readable when one
    // word is emphasised.
    const float size = sizeSlot >= 0 ? run.Get<float>(sizeSlot) : 0.0f;
    s.fontSize = size > 0.0f ? size : defaultSize;
    const int weightSlot = run.SlotOf("FontWeight");
    s.weight = weightSlot >= 0 ? run.Get<int>(weightSlot) : WeightNormal;
    s.family = run.FontFamily();
    if (s.family.empty()) s.family = defaultFamily;
    const int fgSlot = run.SlotOf("Foreground");
    s.color = fgSlot >= 0 ? run.Get<Color>(fgSlot) : Color{0, 0, 0, 1, Token::TextPrimary};
    const int codeSlot = run.SlotOf("IsCode");
    s.code = codeSlot >= 0 && run.Get<bool>(codeSlot);
    return s;
}

} // namespace

void RichText::BuildLayout(float wrapWidth) {
    runs_ = LayoutChildren();
    lines_.clear();
    builtWidth_ = wrapWidth;
    ITextService* svc = TextSystem::Get();
    if (runs_.empty()) return;

    const int sizeSlot = SlotOf("FontSize");
    const float defaultSize = sizeSlot >= 0 ? Get<float>(sizeSlot) : 14.0f;
    const std::wstring defaultFamily = FontFamily();

    Line current;
    float cursor = 0.0f;
    auto flush = [&]() {
        lines_.push_back(current);
        current = Line{};
        cursor = 0.0f;
    };
    // Appends one slice of one run. Adjacent slices of the same run merge, so a
    // wrapped word and the space after it stay one DrawText call.
    auto append = [&](size_t run, size_t offset, size_t length, float width) {
        if (!current.pieces.empty()) {
            Piece& last = current.pieces.back();
            if (last.run == run && last.offset + last.length == offset) {
                last.length += length;
                last.width += width;
                cursor += width;
                return;
            }
        }
        Piece piece;
        piece.run = run;
        piece.offset = offset;
        piece.length = length;
        piece.x = cursor;
        piece.width = width;
        current.pieces.push_back(piece);
        cursor += width;
    };
    auto measure = [&](const std::wstring& text, const SpanStyle& style) {
        if (!svc) return static_cast<float>(text.size()) * style.fontSize * 0.55f;
        // Measured with a sentinel glyph appended and subtracted again: DWrite's
        // text metrics EXCLUDE trailing whitespace, so a space token measures as
        // zero and every later piece on the line drifts left by one space -- which
        // reads as spans overlapping each other. The sentinel gives the trailing
        // whitespace something to sit in front of.
        const std::wstring sentinel = L"x";
        const float withSentinel =
            svc->Measure(text + sentinel, style.fontSize, style.weight, style.family).w;
        const float sentinelWidth =
            svc->Measure(sentinel, style.fontSize, style.weight, style.family).w;
        return std::max(0.0f, withSentinel - sentinelWidth);
    };

    for (size_t r = 0; r < runs_.size(); ++r) {
        const Widget& run = *runs_[r];
        const int textSlot = run.SlotOf("Text");
        const std::wstring text = textSlot >= 0 ? run.Get<std::wstring>(textSlot) : std::wstring();
        if (text.empty()) continue;
        const SpanStyle style = StyleOfSpan(run, defaultSize, defaultFamily);

        size_t i = 0;
        while (i < text.size()) {
            if (text[i] == L'\n') {
                flush();
                ++i;
                continue;
            }
            const bool space = text[i] == L' ';
            size_t end = i + 1;
            if (!space) {
                while (end < text.size() && text[end] != L' ' && text[end] != L'\n') ++end;
            }
            const std::wstring token = text.substr(i, end - i);
            const float tokenWidth = measure(token, style);

            if (space) {
                // A space that would start a line is the one the wrap consumed.
                if (!current.pieces.empty()) append(r, i, end - i, tokenWidth);
                i = end;
                continue;
            }
            if (!current.pieces.empty() && wrapWidth > 0 && cursor + tokenWidth > wrapWidth) {
                flush();
            }
            if (wrapWidth > 0 && tokenWidth > wrapWidth) {
                // A single token wider than the line (a long path, a URL): break it
                // by character, the same rule TextBlock uses, so it cannot overflow.
                for (size_t k = i; k < end; ++k) {
                    const std::wstring ch(1, text[k]);
                    const float chWidth = measure(ch, style);
                    if (!current.pieces.empty() && cursor + chWidth > wrapWidth) flush();
                    append(r, k, 1, chWidth);
                }
                i = end;
                continue;
            }
            append(r, i, end - i, tokenWidth);
            i = end;
        }
    }
    // Always close the last line: an empty paragraph is one line tall, and a
    // trailing newline means there IS another line after it.
    flush();
}

Size RichText::Measure(const Size& available) {
    const int padSlot = SlotOf("Padding");
    const int marginSlot = SlotOf("Margin");
    const Thickness pad = padSlot >= 0 ? Get<Thickness>(padSlot) : Thickness{};
    const Thickness margin = marginSlot >= 0 ? Get<Thickness>(marginSlot) : Thickness{};
    const float maxWidth = std::max(0.0f, available.w - pad.H() - margin.H());
    BuildLayout(maxWidth);

    const int sizeSlot = SlotOf("FontSize");
    const float defaultSize = sizeSlot >= 0 ? Get<float>(sizeSlot) : 14.0f;
    ITextService* svc = TextSystem::Get();
    const float lineH =
        svc ? svc->LineHeight(defaultSize, FontFamily()) : defaultSize * 1.33f;

    float width = 0;
    for (const auto& line : lines_) {
        float w = 0;
        for (const auto& piece : line.pieces) w += piece.width;
        width = std::max(width, w);
    }
    desired_ = Size{width + pad.H() + margin.H(),
                    lineH * static_cast<float>(lines_.size()) + pad.V() + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void RichText::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float wrapWidth = std::max(0.0f, finalRect.w - pad.H() - margin.H());
    // The parent's final width, not the constraint Measure saw, decides where
    // lines break -- a Grid star column is routinely narrower than the space the
    // measure pass was offered.
    if (wrapWidth != builtWidth_) BuildLayout(wrapWidth);
    // Runs are declarations: there is no child geometry to arrange.
}

void RichText::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float originX = bounds_.x + margin.l + pad.l;
    const float originY = bounds_.y + margin.t + pad.t;
    const float wrapWidth = bounds_.w - margin.H() - pad.H();
    if (wrapWidth <= 0) return;
    if (wrapWidth != builtWidth_) BuildLayout(wrapWidth);

    const int sizeSlot = SlotOf("FontSize");
    const float defaultSize = sizeSlot >= 0 ? Get<float>(sizeSlot) : 14.0f;
    const std::wstring defaultFamily = FontFamily();
    ITextService* svc = TextSystem::Get();
    const float lineH =
        svc ? svc->LineHeight(defaultSize, defaultFamily) : defaultSize * 1.33f;
    const Color codeFill = ResolveColor(Color{0, 0, 0, 1, Token::ControlFill}, palette);

    // One style resolution per run, not per piece: a piece is often a single word,
    // and re-reading six slots for every word would make a long paragraph the most
    // expensive thing on the page.
    std::vector<SpanStyle> styles;
    styles.reserve(runs_.size());
    for (const auto& run : runs_) styles.push_back(StyleOfSpan(*run, defaultSize, defaultFamily));

    float y = originY;
    for (const auto& line : lines_) {
        for (const auto& piece : line.pieces) {
            if (piece.run >= runs_.size()) continue;
            const Widget& run = *runs_[piece.run];
            const int textSlot = run.SlotOf("Text");
            if (textSlot < 0) continue;
            const std::wstring source = run.Get<std::wstring>(textSlot);
            if (piece.offset >= source.size()) continue;
            const std::wstring text =
                source.substr(piece.offset, std::min(piece.length, source.size() - piece.offset));
            if (text.empty()) continue;
            const SpanStyle& style = styles[piece.run];
            const float x = originX + piece.x;
            // Draw into the REST of the line, not into a box exactly as wide as the
            // measured piece: DWrite rounds advances, so a box the exact measured
            // width is a box the text does not quite fit in, and the layout then
            // wraps the piece onto a second line INSIDE a one-line-tall rect --
            // every glyph half-clipped, lines stacked on each other. The next piece
            // paints at its own x, so a wider box costs nothing.
            const float boxWidth = std::max(piece.width + 2.0f, originX + wrapWidth - x);
            if (style.code) {
                // Inline code reads as a boxed token; the fill is what separates it
                // from the prose when the monospace face alone is not enough.
                ctx.FillRoundRect(Rect{x - 2.0f, y + 1.0f, piece.width + 4.0f, lineH - 2.0f}, 3.0f,
                                  Color{codeFill.r, codeFill.g, codeFill.b, 0.7f, Token::None});
            }
            ctx.DrawText(text, Rect{x, y, boxWidth, lineH},
                         ResolveColor(style.color, palette), style.fontSize, style.weight,
                         TextAlign::Left, style.family);
        }
        y += lineH;
    }
}

// ---------------------------------------------------------------------------
// Border
// ---------------------------------------------------------------------------
Size Border::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    // Border thickness takes space, exactly like padding. Ignoring it made a
    // bordered card clip its own content by the border width.
    const Thickness border = Get<Thickness>(SlotOf("BorderThickness"));
    const float chromeH = margin.H() + pad.H() + border.H();
    const float chromeV = margin.V() + pad.V() + border.V();
    // An explicit Width/Height (or Max*) bounds the CONTENT too, not just our own
    // desired size. Measuring the child against the whole cell let a wrapped
    // TextBlock inside `Border Width="440"` lay out as one long line; the border
    // then clamped to 440 while the text kept the one-line height, so the wrapped
    // text was squeezed into a card that was too short.
    float outerW = available.w;
    float outerH = available.h;
    const int sW = SlotOf("Width");
    if (sW >= 0 && Get<float>(sW) > 0) outerW = Get<float>(sW) + margin.H();
    const int sH = SlotOf("Height");
    if (sH >= 0 && Get<float>(sH) > 0) outerH = Get<float>(sH) + margin.V();
    const int sMaxW = SlotOf("MaxWidth");
    if (sMaxW >= 0 && Get<float>(sMaxW) > 0) outerW = std::min(outerW, Get<float>(sMaxW));
    const int sMaxH = SlotOf("MaxHeight");
    if (sMaxH >= 0 && Get<float>(sMaxH) > 0) outerH = std::min(outerH, Get<float>(sMaxH));
    const Size inner{std::max(0.0f, outerW - chromeH), std::max(0.0f, outerH - chromeV)};
    float w = 0;
    float h = 0;
    for (auto& c : LayoutChildren()) {
        const Size s = c->MeasureCached(inner);
        w = std::max(w, s.w);
        h = std::max(h, s.h);
    }
    // ApplySizeConstraints applies an explicit Width/Height on top of this.
    desired_ = Size{w + chromeH, h + chromeV};
    ApplySizeConstraints();
    return desired_;
}

void Border::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness border = Get<Thickness>(SlotOf("BorderThickness"));
    const Rect content{finalRect.x + margin.l + pad.l + border.l,
                       finalRect.y + margin.t + pad.t + border.t,
                       std::max(0.0f, finalRect.w - margin.H() - pad.H() - border.H()),
                       std::max(0.0f, finalRect.h - margin.V() - pad.V() - border.V())};
    for (auto& c : LayoutChildren()) ArrangeInSlot(*c, content);
}

void Border::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    Rect box{bounds_.x + margin.l, bounds_.y + margin.t, bounds_.w - margin.H(), bounds_.h - margin.V()};
    if (box.w <= 0 || box.h <= 0) return;
    const float radius = Get<float>(SlotOf("CornerRadius"));
    // Card shadow: concentric translucent round rects behind the background.
    // Kept in the widget layer so all PaintCtx backends work unchanged.
    const float shadowRadius = Get<float>(SlotOf("ShadowRadius"));
    const Color shadow = ResolveColor(Get<Color>(SlotOf("ShadowColor")), palette);
    if (shadowRadius > 0 && shadow.a > 0) {
        const float sx = Get<float>(SlotOf("ShadowOffsetX"));
        const float sy = Get<float>(SlotOf("ShadowOffsetY"));
        for (int i = 5; i >= 1; --i) {
            const float spread = shadowRadius * static_cast<float>(i) / 5.0f;
            Color layer = shadow;
            layer.a = shadow.a * (0.10f + 0.06f * static_cast<float>(5 - i));
            ctx.FillRoundRect(Rect{box.x + sx - spread, box.y + sy - spread,
                                   box.w + 2 * spread, box.h + 2 * spread},
                              radius + spread, layer);
        }
    }
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) {
        if (radius > 0) ctx.FillRoundRect(box, radius, bg);
        else ctx.FillRect(box, bg);
    }
    const Color border = ResolveColor(Get<Color>(SlotOf("BorderBrush")), palette);
    const Thickness thickness = Get<Thickness>(SlotOf("BorderThickness"));
    if (border.a <= 0) return;

    // Per-edge strokes, so "0,1,0,0" draws a single divider line. PaintCtx has no
    // per-edge stroke primitive, so the edges that are present are drawn as thin
    // filled strips -- correct for the 1px hairlines a divider actually uses, and
    // avoids a fourth drawing primitive for a case that only ever needs 1-2 px.
    if (thickness.t > 0) ctx.FillRect(Rect{box.x, box.y, box.w, thickness.t}, border);
    if (thickness.b > 0)
        ctx.FillRect(Rect{box.x, box.y + box.h - thickness.b, box.w, thickness.b}, border);
    if (thickness.l > 0) ctx.FillRect(Rect{box.x, box.y, thickness.l, box.h}, border);
    if (thickness.r > 0)
        ctx.FillRect(Rect{box.x + box.w - thickness.r, box.y, thickness.r, box.h}, border);
}

// ---------------------------------------------------------------------------
// ScrollViewer
//
// Layout model: the viewport width is whatever the parent hands us; the child
// is measured with an unbounded height so a vertical stack keeps its natural
// size. The difference between that and the viewport height is the scroll
// range. Painting clips to the viewport and offsets the child by -offset_, so
// the child's own Arrange stays in unscrolled coordinates -- hit testing then
// only has to add the offset back.
// ---------------------------------------------------------------------------
constexpr float kScrollBarInset = 2.0f; // gap between the bar and the viewport edges
Size ScrollViewer::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness chrome{margin.l + pad.l, margin.t + pad.t, margin.r + pad.r, margin.b + pad.b};
    const float availW = available.w >= kUnboundedMeasure
                             ? kUnboundedMeasure
                             : std::max(0.0f, available.w - chrome.H());
    float w = 0;
    float h = 0;
    for (auto& c : LayoutChildren()) {
        const Size s = c->MeasureCached(Size{availW, kUnboundedMeasure});
        w = std::max(w, s.w);
        h = std::max(h, s.h);
    }
    contentHeight_ = h;
    // An explicit Height (content box) wins; otherwise fill the height the parent
    // offers, capped at content height so short content does not report a hole.
    const float explicitH = Get<float>(SlotOf("Height"));
    const float viewportH = explicitH > 0 ? explicitH : std::max(0.0f, available.h - chrome.V());
    desired_ = Size{w + chrome.H(), std::min(contentHeight_, viewportH) + chrome.V()};
    ApplySizeConstraints();
    maxScroll_ = std::max(0.0f, contentHeight_ - std::max(0.0f, desired_.h - chrome.V()));
    if (offset_ > maxScroll_) offset_ = maxScroll_;
    if (offset_ < 0) offset_ = 0;
    SyncScrollSlot();
    return desired_;
}

Rect ScrollViewer::ViewportRect() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness all{margin.l + pad.l, margin.t + pad.t, margin.r + pad.r, margin.b + pad.b};
    return Rect{bounds_.x + all.l, bounds_.y + all.t,
                std::max(0.0f, bounds_.w - all.H()),
                std::max(0.0f, bounds_.h - all.V())};
}

void ScrollViewer::SyncScrollSlot() {
    const int slot = SlotOf("ScrollOffset");
    if (slot >= 0 && std::abs(Get<float>(slot) - offset_) > 0.001f) {
        SetSlotValue(slot, Value::Number(offset_), true);
    }
}

void ScrollViewer::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (slot == SlotOf("ScrollOffset")) {
        double v = 0;
        if (ValueCodec<double>::From(value, v)) {
            // Do NOT clamp to maxScroll_ here: markup can write ScrollOffset before
            // the first Measure computes maxScroll_. Measure/Arrange clamps it.
            const float next = std::max(0.0f, static_cast<float>(v));
            if (std::abs(next - offset_) > 0.001f) {
                offset_ = next;
                Invalidate(AffectsRender);
            }
        }
    }
}

void ScrollViewer::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    // A direct ArrangeCached/ForceLayout on the ScrollViewer (or a legacy parent
    // that gives the full remaining height) must still respect an explicit
    // Height rather than only shrinking the internal viewport while leaving
    // bounds_.h large. Containers using ArrangeInSlot already pass the clamped
    // slot height, so this is a no-op for them and keeps bounds_ self-consistent.
    const float explicitH = Get<float>(SlotOf("Height"));
    if (explicitH > 0.0f && desired_.h > 0.0f && bounds_.h > desired_.h) {
        bounds_.h = desired_.h;
    }
    const Rect viewport = ViewportRect();
    maxScroll_ = std::max(0.0f, contentHeight_ - viewport.h);
    if (offset_ > maxScroll_) offset_ = maxScroll_;
    if (offset_ < 0) offset_ = 0;
    SyncScrollSlot();
    // Children are arranged in their own (unscrolled) space; the paint offset
    // and HitTest move them by -offset_ / +offset_ respectively. Slot height is
    // max(content, viewport) and ArrangeInSlot lets Stretch fill the viewport
    // while explicit child Width/Height and alignment still win.
    const Rect content{viewport.x, viewport.y, viewport.w, std::max(contentHeight_, viewport.h)};
    for (auto& c : LayoutChildren()) ArrangeInSlot(*c, content);
}

Rect ScrollViewer::ScrollbarTrack() const {
    const Rect viewport = ViewportRect();
    constexpr float kBarW = 6.0f;
    return Rect{viewport.x + viewport.w - kBarW - kScrollBarInset, viewport.y + kScrollBarInset,
                kBarW, std::max(0.0f, viewport.h - kScrollBarInset * 2)};
}

Rect ScrollViewer::ScrollbarThumb() const {
    const Rect track = ScrollbarTrack();
    if (track.h <= 0 || maxScroll_ <= 0) return Rect{track.x, track.y, track.w, 0.0f};
    const float visible = track.h + 2 * kScrollBarInset; // viewport height
    const float thumbH = std::max(24.0f, track.h * (visible / (visible + maxScroll_)));
    const float travel = std::max(0.0f, track.h - thumbH);
    const float t = offset_ / maxScroll_;
    return Rect{track.x, track.y + travel * t, track.w, thumbH};
}

void ScrollViewer::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    // Only the scrollbar is drawn here. The content is drawn by PaintChildrenAt,
    // which PaintTree calls right after this returns -- painting children from
    // inside OnPaint would paint them twice, once shifted and once not.
    const int showBar = SlotOf("ShowScrollBar");
    if (showBar >= 0 && !Get<bool>(showBar)) return;
    if (maxScroll_ <= 0) return;
    const Rect track = ScrollbarTrack();
    const Rect thumb = ScrollbarThumb();
    if (track.h <= 0) return;
    const Color trackColor = ResolveColor(Color{0, 0, 0, 1, Token::CardBorder}, palette);
    ctx.FillRoundRect(track, track.w * 0.5f, Color{trackColor.r, trackColor.g, trackColor.b, 0.35f});
    const Color thumbColor = ResolveColor(Color{0, 0, 0, 1, Token::TextSecondary}, palette);
    ctx.FillRoundRect(thumb, thumb.w * 0.5f, Color{thumbColor.r, thumbColor.g, thumbColor.b, 0.55f});
}

void ScrollViewer::PaintChildrenAt(PaintCtx& ctx, const ThemePalette& palette, const Point& shift) {
    const Rect viewport = ViewportRect();
    if (viewport.w <= 0 || viewport.h <= 0) return;

    // Clip so content outside the viewport is never drawn, then offset the
    // subtree upward by the scroll amount. Both are needed: without the clip the
    // page paints over things below it, without the offset the page never
    // appears to move.
    //
    // The offset is added to the incoming shift rather than replacing it, so a
    // scroller nested inside another scrolled page still composes correctly.
    ctx.PushClip(viewport);
    Widget::PaintChildrenAt(ctx, palette, Point{shift.x, shift.y - offset_});
    ctx.PopClip();
}

void ScrollViewer::ScrollTo(float offset) {
    offset_ = std::min(std::max(0.0f, offset), maxScroll_);
    SyncScrollSlot();
    Invalidate(AffectsRender);
}

Widget* ScrollViewer::HitTest(const Point& p) {
    // Honour Collapsed like the base Widget does: a hidden scroller must not
    // claim clicks over a sibling that shares its row (e.g. a tabbed pane that
    // switches between an outline and an annotation list).
    if (!IsVisible()) return nullptr;
    const Rect viewport = ViewportRect();

    // Content scrolled out of view must not receive clicks: the paint path clips
    // it, so a hit there would land on something the user cannot see.
    if (!viewport.Contains(p)) return nullptr;

    // The scrollbar strip belongs to the scroller itself, even when a child sits
    // underneath it -- otherwise the thumb could never be dragged over rows.
    const int showBar = SlotOf("ShowScrollBar");
    if (maxScroll_ > 0 && (showBar < 0 || Get<bool>(showBar)) &&
        ScrollbarTrack().Contains(p)) {
        return this;
    }

    // Children are arranged in unscrolled coordinates, so a point in screen space
    // has to move DOWN by the scroll amount before descending. Without this every
    // control inside a scrolled page is unclickable the moment you scroll.
    const Point inContent{p.x, p.y + offset_};

    // Children first, so a button inside the page still gets its own click.
    for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
        if (Widget* hit = (*it)->HitTest(inContent)) return hit;
    }
    // Nothing under the cursor, but it is inside the viewport: claim it. Scrolling
    // has to work over the gaps between children and over the empty area past the
    // content -- the base class returned null there, the wheel went to the page,
    // and scrolling looked dead unless the cursor happened to be over a control.
    return this;
}

void ScrollViewer::OnPointerDown(const Point& local) {
    const int showBar = SlotOf("ShowScrollBar");
    if (maxScroll_ <= 0 || (showBar >= 0 && !Get<bool>(showBar))) return;
    const Rect track = ScrollbarTrack();
    const Rect thumb = ScrollbarThumb();
    // Dispatch hands out content-space coordinates: ToLocal added our own scroll
    // shift on top of the window point. The scrollbar is painted in viewport
    // space (unshifted), so undo the own shift before the thumb math -- keeping
    // it would feed every scroll step back into the pointer, dragging the thumb
    // into a runaway that slams it to the bottom.
    const float y = local.y - ScrollShiftForPointers();
    if (!track.Contains(Point{local.x, y})) return;
    if (thumb.h > 0 && thumb.Contains(Point{local.x, y})) {
        scrollbarGrab_ = y - thumb.y;
    } else {
        // Track click past the thumb: jump so the thumb centres on the cursor,
        // then keep dragging from there.
        scrollbarGrab_ = std::max(1.0f, thumb.h) * 0.5f;
        const float travel = std::max(1.0f, track.h - thumb.h);
        const float t = std::clamp((y - track.y - scrollbarGrab_) / travel, 0.0f, 1.0f);
        ScrollTo(t * maxScroll_);
    }
    scrollbarDragging_ = true;
    Invalidate(AffectsRender);
}

void ScrollViewer::OnPointerMove(const Point& local) {
    if (!scrollbarDragging_) return;
    const Rect track = ScrollbarTrack();
    const Rect thumb = ScrollbarThumb();
    const float travel = std::max(1.0f, track.h - thumb.h);
    const float y = local.y - ScrollShiftForPointers();
    const float t = std::clamp((y - track.y - scrollbarGrab_) / travel, 0.0f, 1.0f);
    ScrollTo(t * maxScroll_);
}

void ScrollViewer::OnPointerUp(const Point& local) {
    (void)local;
    if (!scrollbarDragging_) return;
    scrollbarDragging_ = false;
    Invalidate(AffectsRender);
}

bool ScrollViewer::OnPointerWheel(float deltaLines) {
    if (maxScroll_ <= 0) {
        // Nothing to scroll here; let an outer scroller handle it.
        return Widget::OnPointerWheel(deltaLines);
    }
    constexpr float kLineHeight = 48.0f;
    ScrollTo(offset_ - deltaLines * kLineHeight);
    return true;
}

bool ScrollViewer::OnKeyDown(int vk) {
    // Keyboard scrolling, so the gallery is usable without a wheel.
    constexpr float kPage = 0.9f;
    switch (vk) {
        case 0x21: // VK_PRIOR
            ScrollTo(offset_ - maxScroll_ * kPage * 0.5f - 100);
            return true;
        case 0x22: // VK_NEXT
            ScrollTo(offset_ + maxScroll_ * kPage * 0.5f + 100);
            return true;
        case 0x24: // VK_HOME
            ScrollTo(0);
            return true;
        case 0x23: // VK_END
            ScrollTo(maxScroll_);
            return true;
        case 0x26: // VK_UP
            ScrollTo(offset_ - 48);
            return true;
        case 0x28: // VK_DOWN
            ScrollTo(offset_ + 48);
            return true;
        default:
            return Widget::OnKeyDown(vk);
    }
}

// ---------------------------------------------------------------------------
// Page
// ---------------------------------------------------------------------------
void Page::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_.Deflate(Get<Thickness>(SlotOf("Margin"))), bg);
}

Size Page::Measure(const Size& available) {
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Size inner{std::max(0.0f, available.w - pad.H() - margin.H()),
                     std::max(0.0f, available.h - pad.V() - margin.V())};
    // A page is a vertical column of regions: menu bar, toolbar, content, status.
    // Every child is measured, and the tallest arrangement wins -- the page fills
    // what it is given, so a page taller than the window simply clips like a
    // window does rather than growing a scrollbar nobody asked for.
    float totalH = 0;
    float maxW = 0;
    for (auto& c : LayoutChildren()) {
        const Size s = c->MeasureCached(Size{inner.w, inner.h});
        totalH += s.h;
        maxW = std::max(maxW, s.w);
    }
    desired_ = Size{available.w > 0 ? available.w : maxW + pad.H() + margin.H(),
                    totalH + pad.V() + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Page::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Thickness selfMargin = Get<Thickness>(SlotOf("Margin"));
    const float contentW = std::max(0.0f, finalRect.w - selfMargin.H() - pad.H());
    const float contentH = std::max(0.0f, finalRect.h - selfMargin.V() - pad.V());

    // Children stack vertically. Children WITH an explicit Height keep it; the
    // leftover height is shared equally among the children that have none.
    //
    // Explicit height is the signal because it is what markup already says: a menu
    // bar is Height="34" and must stay 34, while the content region declares no
    // height and is the one that should fill. "The last child grows" was the first
    // attempt and it is wrong for the ordinary page shape -- with a status line last,
    // the status line would absorb every spare pixel.
    //
    // When every child has a height, nothing grows and the page simply does not
    // fill the window; that is a deliberate page, not an accident.
    const auto kids = LayoutChildren();
    if (kids.empty()) return;

    const float slotLeft = finalRect.x + selfMargin.l + pad.l;
    const float innerContentH = contentH;
    float fixedH = 0;
    int flexible = 0;
    for (auto& c : kids) {
        const Thickness cm = c->SlotOf("Margin") >= 0
                                 ? c->Get<Thickness>(c->SlotOf("Margin"))
                                 : Thickness{};
        const float explicitH = c->SlotOf("Height") >= 0 ? c->Get<float>(c->SlotOf("Height")) : 0.0f;
        if (explicitH > 0) fixedH += explicitH + cm.V();
        else {
            fixedH += c->DesiredSize().h;
            ++flexible;
        }
    }
    const float slack = flexible > 0 ? std::max(0.0f, innerContentH - fixedH) / flexible : 0.0f;

    float y = finalRect.y + selfMargin.t + pad.t;
    for (auto& c : kids) {
        const Thickness cm = c->SlotOf("Margin") >= 0
                                 ? c->Get<Thickness>(c->SlotOf("Margin"))
                                 : Thickness{};
        const float explicitH = c->SlotOf("Height") >= 0 ? c->Get<float>(c->SlotOf("Height")) : 0.0f;
        const float h = explicitH > 0 ? explicitH + cm.V() : c->DesiredSize().h + slack;
        // Slot height is fixed by Page's distribution rule on the main axis; the
        // cross axis honours Stretch / alignment / explicit Width and Margin.
        ArrangeInSlot(*c, Rect{slotLeft, y, contentW, h}, false, true);
        y += h;
    }
}

// ---------------------------------------------------------------------------
// StackPanel
// ---------------------------------------------------------------------------
Size StackPanel::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const int orientation = Get<int>(SlotOf("Orientation"));
    const Size inner{std::max(0.0f, available.w - margin.H() - pad.H()),
                     std::max(0.0f, available.h - margin.V() - pad.V())};

    float mainExtent = 0;
    float crossExtent = 0;
    bool first = true;
    for (auto& c : children_) {
        if (!c->IsVisible()) continue;   // Collapsed takes no space at all.
        // WPF / WinUI measure children with infinity on the main (stacking) axis
        // and the available cross extent on the cross axis.
        const Size s = orientation == 0
                           ? c->MeasureCached(Size{inner.w, kUnboundedMeasure})
                           : c->MeasureCached(Size{kUnboundedMeasure, inner.h});
        const float main = orientation == 0 ? s.h : s.w;
        const float cross = orientation == 0 ? s.w : s.h;
        if (!first) mainExtent += spacing;
        first = false;
        mainExtent += main;
        crossExtent = std::max(crossExtent, cross);
    }
    if (orientation == 0)
        desired_ = Size{crossExtent + margin.H() + pad.H(), mainExtent + margin.V() + pad.V()};
    else
        desired_ = Size{mainExtent + margin.H() + pad.H(), crossExtent + margin.V() + pad.V()};
    // Without this an explicit Width/Height on the panel was ignored outright:
    // a StackPanel Height="600" still reported its children's extent, so nothing
    // that sized itself against the panel (a ScrollViewer's scroll range, for
    // one) ever saw the declared size.
    ApplySizeConstraints();
    return desired_;
}

void StackPanel::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const int orientation = Get<int>(SlotOf("Orientation"));
    const Rect content{finalRect.x + margin.l + pad.l, finalRect.y + margin.t + pad.t,
                       std::max(0.0f, finalRect.w - margin.H() - pad.H()),
                       std::max(0.0f, finalRect.h - margin.V() - pad.V())};
    float cursor = orientation == 0 ? content.y : content.x;
    bool first = true;
    for (auto& c : LayoutChildren()) {
        if (!first) cursor += spacing;
        first = false;
        const Size want = c->DesiredSize();
        // Main axis extent comes from Measure (want.h / want.w, which already
        // includes the child's Margin and explicit size), so fixedH / fixedW is
        // locked; cross axis resolves explicit Width/Height, Min/Max, Margin and
        // alignment through the shared helper.
        if (orientation == 0) {
            ArrangeInSlot(*c, Rect{content.x, cursor, content.w, want.h}, false, true);
            cursor += want.h;
        } else {
            ArrangeInSlot(*c, Rect{cursor, content.y, want.w, content.h}, true, false);
            cursor += want.w;
        }
    }
}

void StackPanel::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const int bgSlot = SlotOf("Background");
    if (bgSlot < 0) return;
    const Color bg = ResolveColor(Get<Color>(bgSlot), palette);
    if (bg.a <= 0.0f) return;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   bounds_.w - margin.H(), bounds_.h - margin.V()};
    if (box.w <= 0 || box.h <= 0) return;
    ctx.FillRect(box, bg);
}

// ---------------------------------------------------------------------------
// Button
// ---------------------------------------------------------------------------
Size Button::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    Size t{static_cast<float>(text.size()) * fontSize * 0.55f, fontSize * 1.33f};
    if (ITextService* svc = TextSystem::Get()) t = svc->Measure(text, fontSize, Get<int>(SlotOf("FontWeight")));
    desired_ = Size{std::max(32.0f, t.w + pad.H() + margin.H()), std::max(28.0f, t.h + pad.V() + margin.V())};
    (void)available;
    ApplySizeConstraints();
    return desired_;
}

void Button::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t, bounds_.w - margin.H(),
                   bounds_.h - margin.V()};
    if (box.w <= 0 || box.h <= 0) return;
    Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (!Get<bool>(SlotOf("IsEnabled"))) {
        bg.a *= 0.4f;
    } else if (pressed_) {
        bg.r *= 0.85f;
        bg.g *= 0.85f;
        bg.b *= 0.85f;
    } else if (hovered_) {
        // A near-white surface cannot be brightened: the multiply saturates and the
        // button looks dead under the pointer, which is exactly what a white card
        // background did. What the feedback has to say is "this surface changed", and
        // on a light surface that means going slightly darker.
        const float luma = 0.2126f * bg.r + 0.7152f * bg.g + 0.0722f * bg.b;
        if (luma > 0.85f) {
            bg.r *= 0.94f;
            bg.g *= 0.94f;
            bg.b *= 0.94f;
        } else {
            bg.r = std::min(1.0f, bg.r * 1.08f + 0.02f);
            bg.g = std::min(1.0f, bg.g * 1.08f + 0.02f);
            bg.b = std::min(1.0f, bg.b * 1.08f + 0.02f);
        }
    }
    const float radius = Get<float>(SlotOf("CornerRadius"));
    ctx.FillRoundRect(box, radius, bg);
    const Color border = ResolveColor(Get<Color>(SlotOf("BorderBrush")), palette);
    const Thickness borderThickness = Get<Thickness>(SlotOf("BorderThickness"));
    const float borderWidth = std::max({borderThickness.l, borderThickness.t,
                                        borderThickness.r, borderThickness.b});
    if (border.a > 0 && borderWidth > 0) ctx.StrokeRect(box, border, borderWidth, radius);
    // Icon-only buttons can stay focused (Enter/Space still work) without keeping a
    // visible ring after a mouse click. Default true preserves keyboard feedback.
    const int focusVisualSlot = SlotOf("FocusVisual");
    const bool showFocusVisual = focusVisualSlot < 0 || Get<bool>(focusVisualSlot);
    if (focused_ && showFocusVisual) {
        ctx.StrokeRect(box.Inflate(1.0f),
                       palette.colors[static_cast<int>(Token::CardBorder)], 1.5f, radius + 1);
    }

    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect textBox{box.x + pad.l, box.y + pad.t, box.w - pad.H(), box.h - pad.V()};
    Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    if (!Get<bool>(SlotOf("IsEnabled"))) fg.a *= 0.5f;
    // DrawText centres the line box vertically (the D2D backend sets
    // DWRITE_PARAGRAPH_ALIGNMENT_CENTER); what is left of the visual difference
    // between fonts is the glyph's own ink placement, which a caller fixes with
    // Padding -- see the caption buttons in samples/showcase.
    ctx.DrawText(Get<std::wstring>(SlotOf("Content")), textBox, fg, Get<float>(SlotOf("FontSize")),
                 Get<int>(SlotOf("FontWeight")), TextAlign::Center);
    // Hover-only label for compact buttons (text or image-overlay icons). The bubble
    // is paint-only, so it never claims the pointer or changes the button's hit area.
    if (hovered_) {
        const int tipSlot = SlotOf("ToolTip");
        const std::wstring tip = tipSlot >= 0 ? Get<std::wstring>(tipSlot) : std::wstring();
        if (!tip.empty()) {
            constexpr float tipFont = 11.0f;
            constexpr float padX = 8.0f;
            constexpr float padY = 4.0f;
            ITextService* svc = TextSystem::Get();
            const float tipTextW = svc ? svc->Measure(tip, tipFont, WeightNormal).w
                                       : static_cast<float>(tip.size()) * tipFont * 0.55f;
            const float tipLineH = svc ? svc->LineHeight(tipFont) : tipFont * 1.33f;
            const float w = std::min(tipTextW + padX * 2.0f, 520.0f);
            const float h = tipLineH + padY * 2.0f;
            const Rect bubble{std::max(0.0f, box.x + box.w - w), box.y + box.h + 2.0f, w, h};
            ctx.FillRoundRect(bubble, 4.0f, palette.colors[static_cast<int>(Token::CardBackground)]);
            ctx.StrokeRect(bubble, palette.colors[static_cast<int>(Token::CardBorder)], 1.0f, 4.0f);
            ctx.DrawText(tip, bubble, palette.colors[static_cast<int>(Token::TextPrimary)],
                         tipFont, WeightNormal, TextAlign::Center);
        }
    }
}

Widget* Button::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    return bounds_.Contains(p) ? this : nullptr;
}

void Button::OnPointerDown(const Point&) { SetPressed(true); Invalidate(AffectsRender); }

void Button::OnPointerUp(const Point& local) {
    const bool wasPressed = pressed_;
    SetPressed(false);
    Invalidate(AffectsRender);
    if (wasPressed && bounds_.Contains(local)) Invoke();
}

bool Button::OnKeyDown(int vk) {
    if (vk == KeySpace || vk == KeyReturn) {
        Invoke();
        return true;
    }
    return false;
}

void Button::Invoke() {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    ICommand* cmd = static_cast<ICommand*>(Get<RefPtr>(SlotOf("Command")).get());
    if (cmd != nullptr && cmd->CanExecute()) cmd->Execute();
}

// ---------------------------------------------------------------------------
// CheckBox
// ---------------------------------------------------------------------------
Size CheckBox::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    Size t{static_cast<float>(text.size()) * fontSize * 0.55f, fontSize * 1.33f};
    if (ITextService* svc = TextSystem::Get()) t = svc->Measure(text, fontSize, WeightNormal);
    desired_ = Size{t.w + 24.0f + pad.H() + margin.H(),
                    std::max(t.h, 20.0f) + pad.V() + margin.V()};
    (void)available;
    // Explicit Width/Height must be able to override the content size, the same
    // way every other control behaves.
    ApplySizeConstraints();
    return desired_;
}

void CheckBox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t, bounds_.w - margin.H(),
                   bounds_.h - margin.V()};
    if (box.w <= 0 || box.h <= 0) return;
    // Background is painted so a style or trigger can tint the whole row. Without
    // it, "highlight the checked item" -- the most obvious use of a trigger -- has
    // nowhere to draw, and the property would have to be faked with a Border.
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0.0f) ctx.FillRoundRect(box, 4.0f, bg);
    const float size = 18.0f;
    const Rect glyph{box.x + 3, box.y + (box.h - size) * 0.5f, size, size};
    const bool checked = Get<bool>(SlotOf("IsChecked"));
    const Color checkColor = ResolveColor(Get<Color>(SlotOf("CheckColor")), palette);
    ctx.FillRoundRect(glyph, 3.0f, checked ? checkColor
                                           : palette.colors[static_cast<int>(Token::ControlFill)]);
    if (!checked) ctx.StrokeRect(glyph, palette.colors[static_cast<int>(Token::TextSecondary)], 1.0f, 3.0f);
    if (checked) {
        // Keep the mark legible on both dark and light custom check colours.
        const float luminance = checkColor.r * 0.299f + checkColor.g * 0.587f +
                                checkColor.b * 0.114f;
        const Color mark = luminance > 0.6f ? Color{0, 0, 0, 1, Token::None}
                                            : Color{1, 1, 1, 1, Token::None};
        ctx.DrawText(L"\u2713", Rect{glyph.x, glyph.y, glyph.w, glyph.h},
                     mark, size * 0.8f, WeightBold, TextAlign::Center);
    }
    const Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    ctx.DrawText(Get<std::wstring>(SlotOf("Content")),
                 Rect{glyph.Right() + 8, box.y, box.w - glyph.w - 11, box.h}, fg,
                 Get<float>(SlotOf("FontSize")), WeightNormal, TextAlign::Left);
    if (focused_) ctx.StrokeRect(box.Inflate(1.0f), palette.colors[static_cast<int>(Token::Accent)], 1.0f, 3.0f);
}

Widget* CheckBox::HitTest(const Point& p) { return bounds_.Contains(p) ? this : nullptr; }

void CheckBox::OnPointerUp(const Point& local) {
    if (bounds_.Contains(local)) Toggle();
}

bool CheckBox::OnKeyDown(int vk) {
    if (vk == KeySpace) {
        Toggle();
        return true;
    }
    return false;
}

void CheckBox::Toggle() { SetSlotValue(SlotOf("IsChecked"), Value::Bool(!Get<bool>(SlotOf("IsChecked")))); }

// ---------------------------------------------------------------------------
// TextBox
// ---------------------------------------------------------------------------
namespace {
// The scrollbar is painted inside the text area rather than in a separate
// widget: a TextBox owns its own scroll state, and a nested ScrollViewer would
// fight it for the wheel and for the layout height.
constexpr float kTextScrollbarWidth = 10.0f;
constexpr float kTextThumbMinHeight = 16.0f;
} // namespace

TextAlign TextBox::Alignment() const {
    const int slot = SlotOf("TextAlignment");
    if (slot < 0) return TextAlign::Left;
    const int value = Get<int>(slot);
    if (value < 0 || value > 2) return TextAlign::Left;
    return static_cast<TextAlign>(value);
}

int TextBox::Weight() const {
    const int slot = SlotOf("FontWeight");
    return slot >= 0 ? Get<int>(slot) : WeightNormal;
}

Size TextBox::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    std::wstring text = Get<std::wstring>(SlotOf("Text"));
    if (text.empty()) text = Get<std::wstring>(SlotOf("PlaceholderText"));
    Size t{static_cast<float>(text.size()) * fontSize * 0.55f, fontSize * 1.33f};
    if (ITextService* svc = TextSystem::Get()) t = svc->Measure(text, fontSize, Weight());
    // A text box always needs at least ONE visible line. The natural height below
    // can be many lines for a document, but the floor is one line + padding.
    const float oneLine = std::max(30.0f, fontSize * 1.33f + pad.V() + margin.V());
    // The floor is the MinWidth property (160 by default), so a compact field in
    // a Grid Auto column can opt down to its content instead of a fixed slot.
    const int sMinW = SlotOf("MinWidth");
    const float minW = sMinW >= 0 ? Get<float>(sMinW) : 160.0f;
    desired_ = Size{std::max(minW, t.w + pad.H() + margin.H()),
                    std::max(oneLine, t.h + pad.V() + margin.V())};
    // Apply the caller's width, so a text box fills the column it is given instead
    // of sizing to its own text: a single-line measurement of a long paragraph is
    // metres wide, which made every dialog containing a text box overflow.
    if (available.w > 0 && available.w < 1.0e6f) desired_.w = available.w;
    // An unbounded height constraint is "as tall as you like", not "be a million
    // pixels tall". Taking it literally produced a 999927-pixel control inside a
    // star row: the box existed, was laid out, and drew its text a million pixels
    // down, so the editor area looked empty. A text box's natural height is one
    // line unless the markup says otherwise, which ApplySizeConstraints then
    // overrides.
    if (available.h > 0 && available.h < 1.0e6f) {
        const float explicitH = SlotOf("Height") >= 0 ? Get<float>(SlotOf("Height")) : 0.0f;
        // Clamp a many-line document to what the parent offers, but NEVER below
        // one line: a tight StackPanel used to squeeze a single-line box to 23 px
        // and clip its placeholder/typed text, which looked like an empty field.
        if (explicitH <= 0) desired_.h = std::max(oneLine, std::min(desired_.h, available.h));
    }
    ApplySizeConstraints();
    // MinHeight is re-applied after the clamp above: ApplySizeConstraints already did
    // it, but the clamp can have cut the value below the minimum.
    const int sMinH = SlotOf("MinHeight");
    if (sMinH >= 0) {
        const float minH = Get<float>(sMinH);
        if (minH > 0) desired_.h = std::max(desired_.h, minH);
    }
    return desired_;
}

void TextBox::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    // A multi-line editor box is the whole point of the sample: the document text
    // needs somewhere to be drawn. Drawing starts at the top and stops at the
    // bottom edge; lines beyond it are clipped rather than overflowing the card.
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    desired_ = Size{bounds_.w, bounds_.h};
    (void)margin;
    (void)pad;
}

std::vector<std::wstring> TextBox::BuildDisplayLines(float wrapWidth, float fontSize,
                                                    int weight) const {
    // DisplayText(), not Text: this is the ONLY place the paint path reads the content,
    // so routing it through the virtual is what makes PasswordBox's mask apply to the
    // whole drawing path instead of just the placeholder branch.
    return BuildDisplayLines(DisplayText(), TextSystem::Get(), wrapWidth, bounds_.h, fontSize,
                             weight, Wrapping());
}

std::vector<std::wstring> TextBox::BuildDisplayLines(const std::wstring& text, ITextService* svc,
                                                    float wrapWidth, float boxHeight,
                                                    float fontSize, int weight, bool wrap) {
    std::vector<std::wstring> lines;
    const float lineH = svc ? svc->LineHeight(fontSize) : fontSize * 1.33f;
    if (!wrap) {
        // NoWrap still honours the lines the author typed. Only SOFT wrapping is
        // disabled: returning one giant line with '\n' inside it would paint the
        // newline as a glyph and break caret/IME row maths.
        size_t start = 0;
        while (start <= text.size()) {
            const size_t nl = text.find(L'\n', start);
            lines.push_back(nl == std::wstring::npos ? text.substr(start)
                                                     : text.substr(start, nl - start));
            if (nl == std::wstring::npos) break;
            start = nl + 1;
        }
        return lines;
    }
    // A box only one line tall has no room to wrap into; wrapping there would
    // change what a single-line field looks like.
    const bool canWrap = boxHeight >= lineH * 1.9f && wrapWidth > 0.0f;
    if (!canWrap) {
        // Single line: show as much as fits, which is the classic behaviour of a
        // one-line field with more text than room.
        lines.push_back(text);
        return lines;
    }

    std::wstring current;
    size_t i = 0;
    while (i <= text.size()) {
        // Take the next word, up to a space or an explicit newline.
        size_t end = i;
        while (end < text.size() && text[end] != L' ' && text[end] != L'\n') ++end;
        std::wstring word = text.substr(i, end - i);

        const bool hardBreak = end < text.size() && text[end] == L'\n';
        auto width = [&](const std::wstring& s) {
            return svc ? svc->Measure(s, fontSize, weight).w
                       : static_cast<float>(s.size()) * fontSize * 0.55f;
        };
        if (!current.empty() && width(current + L" " + word) > wrapWidth) {
            lines.push_back(current);
            current.clear();
        }
        // A single word longer than the line breaks by character, so a path or a
        // long identifier cannot overflow the box.
        while (width(word) > wrapWidth && wrapWidth > 0.0f) {
            size_t take = word.size();
            while (take > 1 && width(word.substr(0, take)) > wrapWidth) --take;
            if (!current.empty()) {
                lines.push_back(current);
                current.clear();
            }
            lines.push_back(word.substr(0, take));
            word = word.substr(take);
        }
        if (!word.empty()) {
            if (!current.empty()) current += L" ";
            current += word;
        }
        if (hardBreak) {
            lines.push_back(current);
            current.clear();
        }
        if (end >= text.size()) break;
        i = end + 1;
    }
    if (!current.empty()) lines.push_back(current);
    if (lines.empty()) lines.push_back(L"");
    return lines;
}

std::wstring TextBox::DisplayText() const {
    // The composition is spliced in HERE rather than written to the slot, so every paint
    // path shows it while the value stays untouched. That is the whole reason it is a
    // display concern: a preview that reached the slot would fire the binding and the
    // ViewModel on each keystroke of a word that does not exist yet.
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    if (composition_.empty()) return text;
    // caret_ counts the preview, so the preview begins BEFORE the caret: [at, caret_).
    // Using caret_ itself as the insertion point put a composition after the wrong
    // character whenever the caret was in the middle of the text (or on a later
    // line), and the commit then inserted somewhere else entirely.
    const size_t at = std::min(caret_ > composition_.size() ? caret_ - composition_.size() : 0,
                               text.size());
    return text.substr(0, at) + composition_ + text.substr(at);
}

bool TextBox::Wrapping() const {
    const int slot = SlotOf("TextWrapping");
    return slot < 0 || Get<int>(slot) == 1; // 0 = NoWrap, 1 = Wrap
}

float TextBox::LineHeight() const {
    ITextService* svc = TextSystem::Get();
    const float fontSize = Get<float>(SlotOf("FontSize"));
    return svc ? svc->LineHeight(fontSize) : fontSize * 1.33f;
}

float TextBox::MaxScroll() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float h = bounds_.h - margin.V() - pad.V();
    if (h <= 0.0f) return 0.0f;
    const float wrapWidth = lastWrapWidth_ > 0.0f ? lastWrapWidth_
                                                  : std::max(0.0f, bounds_.w - margin.H() - pad.H());
    const size_t rows = BuildDisplayLines(wrapWidth, Get<float>(SlotOf("FontSize")), Weight())
                            .size();
    return std::max(0.0f, LineHeight() * static_cast<float>(rows) - h);
}

Rect TextBox::ScrollbarTrack(const Rect& textBox) const {
    return Rect{textBox.x + textBox.w - kTextScrollbarWidth, textBox.y, kTextScrollbarWidth,
                textBox.h};
}

void TextBox::SetScrollOffset(float value, bool publish) {
    const float clamped = std::clamp(value, 0.0f, MaxScroll());
    if (std::abs(clamped - scrollOffset_) < 0.01f) return;
    scrollOffset_ = clamped;
    if (publish) {
        const int slot = SlotOf("ScrollOffset");
        if (slot >= 0) SetSlotValue(slot, Value::Number(static_cast<double>(scrollOffset_)), true);
    }
    Invalidate(AffectsRender);
}

void TextBox::UpdateFollowFromScroll() {
    // Touching the scrollbar is an explicit statement of intent. Reaching the
    // bottom re-arms follow; any other position detaches it.
    followEnd_ = scrollOffset_ >= MaxScroll() - 0.5f;
}

void TextBox::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (slot == SlotOf("Text")) {
        pendingAutoScroll_ = true;
        Invalidate(AffectsMeasure | AffectsRender);
    } else if (slot == SlotOf("ScrollOffset")) {
        double v = 0;
        if (ValueCodec<double>::From(value, v)) {
            const float clamped = std::clamp(static_cast<float>(v), 0.0f, MaxScroll());
            if (std::abs(clamped - scrollOffset_) >= 0.01f) {
                scrollOffset_ = clamped;
                Invalidate(AffectsRender);
            }
            UpdateFollowFromScroll();
        }
    } else if (slot == SlotOf("AutoScroll")) {
        followEnd_ = Get<int>(slot) == 1;
        pendingAutoScroll_ = true;
        Invalidate(AffectsRender);
    } else if (slot == SlotOf("TextWrapping")) {
        Invalidate(AffectsMeasure | AffectsRender);
    }
}

bool TextBox::OnPointerWheel(float deltaLines) {
    const float maxScroll = MaxScroll();
    if (maxScroll <= 0.0f) return Widget::OnPointerWheel(deltaLines);
    // Same convention as ScrollViewer: negative deltaLines means "wheel down",
    // which moves the content UP, i.e. increases the scroll offset.
    SetScrollOffset(scrollOffset_ - deltaLines * LineHeight(), true);
    UpdateFollowFromScroll();
    return true; // consumed: the page under the log must not scroll as well
}

void TextBox::SetCaretFromPoint(const Point& local) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect textBox{bounds_.x + margin.l + pad.l, bounds_.y + margin.t + pad.t,
                       std::max(0.0f, bounds_.w - margin.H() - pad.H()),
                       std::max(0.0f, bounds_.h - margin.V() - pad.V())};
    const float wrapWidth = lastWrapWidth_ > 0.0f
                                ? lastWrapWidth_
                                : std::max(0.0f, bounds_.w - margin.H() - pad.H());
    if (textBox.w <= 0.0f || textBox.h <= 0.0f || wrapWidth <= 0.0f) return;

    const std::wstring display = DisplayText();
    const float fontSize = Get<float>(SlotOf("FontSize"));
    ITextService* svc = TextSystem::Get();
    const float lineH = svc ? svc->LineHeight(fontSize) : fontSize * 1.33f;
    const float targetX = std::clamp(local.x - textBox.x, 0.0f, wrapWidth);
    // The painter subtracts scrollOffset_ from the line's content y, so undo that
    // here: a click on the first visible line of a scrolled log must not land on
    // the first line of the document.
    const float targetY = std::max(0.0f, local.y - textBox.y + scrollOffset_);
    const int targetLine = static_cast<int>(std::floor(targetY / lineH));

    // Caret positions are monotonic in (line, column), so find the largest text
    // index whose caret is still on an earlier line or at/before the clicked x.
    // Comparing raw y would be wrong: inside line 0 the caret y is 0 while the
    // click y is e.g. 4, making every character on that line look "above" it.
    // Reusing CaretPositionFor keeps clicking, painting and IME placement on the
    // same wrapping rule.
    size_t low = 0;
    size_t high = display.size();
    while (low < high) {
        const size_t middle = low + (high - low + 1) / 2;
        const Point caret = CaretPositionFor(display, middle);
        const int caretLine = static_cast<int>(std::floor(caret.y / lineH + 0.5f));
        if (caretLine < targetLine ||
            (caretLine == targetLine && caret.x <= targetX)) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    caret_ = low;
    Invalidate(AffectsRender);
}

size_t TextBox::SelectionStart() const {
    size_t start = 0;
    size_t end = 0;
    SelectionRange(start, end);
    return start;
}

size_t TextBox::SelectionEnd() const {
    size_t start = 0;
    size_t end = 0;
    SelectionRange(start, end);
    return end;
}

void TextBox::SelectionRange(size_t& start, size_t& end) const {
    const size_t length = Get<std::wstring>(SlotOf("Text")).size();
    const size_t a = std::min(selectionAnchor_, length);
    const size_t b = std::min(caret_, length);
    start = std::min(a, b);
    end = std::max(a, b);
}

void TextBox::DeleteSelection() {
    size_t start = 0;
    size_t end = 0;
    SelectionRange(start, end);
    if (start == end) return;
    CancelComposition();
    editing_ = Get<std::wstring>(SlotOf("Text"));
    editing_.erase(start, end - start);
    caret_ = selectionAnchor_ = start;
    SetSlotValue(SlotOf("Text"), Value::Text(editing_));
    RepaintWithPreview();
}

bool TextBox::CopySelection() const {
    size_t start = 0;
    size_t end = 0;
    SelectionRange(start, end);
    if (start == end) return false;
    IClipboardService* clipboard = ClipboardSystem::Get();
    if (clipboard == nullptr) return false;
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    return clipboard->SetText(text.substr(start, end - start));
}

void TextBox::PasteText(const std::wstring& text) {
    if (text.empty()) return;
    CancelComposition();
    editing_ = Get<std::wstring>(SlotOf("Text"));
    size_t start = 0;
    size_t end = 0;
    SelectionRange(start, end);
    editing_.replace(start, end - start, text);
    caret_ = selectionAnchor_ = start + text.size();
    SetSlotValue(SlotOf("Text"), Value::Text(editing_));
    RepaintWithPreview();
}

void TextBox::OnPointerDown(const Point& local) {
    draggingThumb_ = false;
    draggingSelection_ = false;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect textBox{bounds_.x + margin.l + pad.l, bounds_.y + margin.t + pad.t,
                       std::max(0.0f, bounds_.w - margin.H() - pad.H()),
                       std::max(0.0f, bounds_.h - margin.V() - pad.V())};
    const float maxScroll = MaxScroll();
    // Scrollbar presses keep their own behaviour; a press anywhere else is the
    // caret-placement gesture, which was missing -- arrow keys moved the caret
    // but clicking into the middle of a field did nothing.
    if (maxScroll <= 0.0f) {
        SetCaretFromPoint(local);
        selectionAnchor_ = caret_;
        draggingSelection_ = true;
        return;
    }
    const Rect track = ScrollbarTrack(textBox);
    if (!track.Contains(local)) {
        SetCaretFromPoint(local);
        selectionAnchor_ = caret_;
        draggingSelection_ = true;
        return;
    }
    const float thumbH = std::max(kTextThumbMinHeight,
                                  track.h * track.h / (maxScroll + track.h));
    const float thumbY = track.y + (scrollOffset_ / maxScroll) * (track.h - thumbH);
    if (local.y < thumbY) {
        SetScrollOffset(scrollOffset_ - track.h, true);
        UpdateFollowFromScroll();
    } else if (local.y > thumbY + thumbH) {
        SetScrollOffset(scrollOffset_ + track.h, true);
        UpdateFollowFromScroll();
    } else {
        draggingThumb_ = true;
        thumbGrabDelta_ = local.y - thumbY;
    }
}

void TextBox::OnPointerMove(const Point& local) {
    if (draggingSelection_) {
        SetCaretFromPoint(local);
        return;
    }
    if (!draggingThumb_) return;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect textBox{bounds_.x + margin.l + pad.l, bounds_.y + margin.t + pad.t,
                       std::max(0.0f, bounds_.w - margin.H() - pad.H()),
                       std::max(0.0f, bounds_.h - margin.V() - pad.V())};
    const Rect track = ScrollbarTrack(textBox);
    const float maxScroll = MaxScroll();
    if (maxScroll <= 0.0f || track.h <= kTextThumbMinHeight) return;
    const float thumbH = std::max(kTextThumbMinHeight,
                                  track.h * track.h / (maxScroll + track.h));
    const float y = local.y - thumbGrabDelta_ - track.y;
    const float ratio = std::clamp(y / (track.h - thumbH), 0.0f, 1.0f);
    SetScrollOffset(ratio * maxScroll, true);
    UpdateFollowFromScroll();
}

void TextBox::OnPointerUp(const Point&) {
    draggingThumb_ = false;
    draggingSelection_ = false;
}

void TextBox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t, bounds_.w - margin.H(),
                   bounds_.h - margin.V()};
    if (box.w <= 0 || box.h <= 0) return;
    const int bgSlot = SlotOf("Background");
    const Color bg = bgSlot >= 0 ? ResolveColor(Get<Color>(bgSlot), palette)
                                 : palette.colors[static_cast<int>(Token::ControlFill)];
    ctx.FillRect(box, bg);

    const int borderSlot = SlotOf("BorderThickness");
    const Thickness border = borderSlot >= 0 ? Get<Thickness>(borderSlot) : Thickness{1, 1, 1, 1};
    const float borderWidth = std::max({border.l, border.t, border.r, border.b});
    if (borderWidth > 0.0f) {
        const Rect strokeBox = box.Deflate(Thickness{borderWidth * 0.5f, borderWidth * 0.5f,
                                                      borderWidth * 0.5f, borderWidth * 0.5f});
        ctx.StrokeRect(strokeBox, focused_ ? palette.colors[static_cast<int>(Token::Accent)]
                                           : palette.colors[static_cast<int>(Token::CardBorder)],
                       focused_ ? std::max(1.5f, borderWidth) : borderWidth, 4.0f);
    }
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect textBox{box.x + pad.l, box.y + pad.t, box.w - pad.H(), box.h - pad.V()};
    const std::wstring text = DisplayText();
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const int weight = Weight();

    if (text.empty() && !focused_) {
        ctx.DrawText(Get<std::wstring>(SlotOf("PlaceholderText")), textBox,
                     palette.colors[static_cast<int>(Token::TextSecondary)], fontSize, weight,
                     Alignment());
        return;
    }

    const float lineH = TextSystem::Get() ? TextSystem::Get()->LineHeight(fontSize)
                                          : fontSize * 1.33f;
    const Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    // Clip to the box: content past the bottom edge belongs to a scroll offset the
    // box does not have yet, and drawing it over the card below looks like a
    // rendering bug.
    // Two passes: the scrollbar steals a few pixels, which can add one more
    // wrapped line, so decide from the full width and then re-wrap on the final
    // width. Without the second pass a long word disappears under the thumb.
    float wrapWidth = std::max(0.0f, textBox.w);
    std::vector<std::wstring> lines = BuildDisplayLines(wrapWidth, fontSize, weight);
    float contentH = lineH * static_cast<float>(lines.size());
    // A box whose inner height misses one line by a fraction (Height 26 with 12 DIP of
    // padding against a 14.63 DIP line) must not grow a scrollbar: the bar needs at least
    // half a line of actually hidden content, otherwise single-line fields show a ghost
    // thumb pinned to the right edge.
    bool needBar = contentH - textBox.h >= lineH * 0.5f;
    if (needBar) {
        wrapWidth = std::max(0.0f, textBox.w - kTextScrollbarWidth - 2.0f);
        lines = BuildDisplayLines(wrapWidth, fontSize, weight);
        contentH = lineH * static_cast<float>(lines.size());
        needBar = contentH - textBox.h >= lineH * 0.5f;
    }
    lastWrapWidth_ = wrapWidth;
    const float maxScroll = std::max(0.0f, contentH - textBox.h);
    const float beforeClamp = scrollOffset_;
    scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll);
    bool offsetChanged = std::abs(scrollOffset_ - beforeClamp) >= 0.01f;

    const int autoSlot = SlotOf("AutoScroll");
    const bool toEnd = autoSlot >= 0 && Get<int>(autoSlot) == 1;
    // Sticky follow, not a perpetual yank: a live caption stream changes Text
    // every few frames. Following unconditionally made the wheel look dead --
    // every incoming line pulled the view back to the bottom. Only follow while
    // the reader is still at the bottom; a wheel/drag away detaches, and coming
    // back to the bottom re-attaches.
    const bool shouldFollow = toEnd && followEnd_;
    if (shouldFollow && std::abs(scrollOffset_ - maxScroll) >= 0.01f) {
        scrollOffset_ = maxScroll;
        offsetChanged = true;
    }
    if (offsetChanged || pendingAutoScroll_) {
        const int slot = SlotOf("ScrollOffset");
        if (slot >= 0) SetSlotValue(slot, Value::Number(static_cast<double>(scrollOffset_)), true);
    }
    pendingAutoScroll_ = false;

    ctx.PushClip(textBox);
    const size_t selectionStart = SelectionStart();
    const size_t selectionEnd = SelectionEnd();
    if (focused_ && selectionStart < selectionEnd) {
        const std::wstring display = DisplayText();
        ITextService* svc = TextSystem::Get();
        auto lineWidth = [&](const std::wstring& line) {
            return svc ? svc->Measure(line, fontSize, weight).w
                       : static_cast<float>(line.size()) * fontSize * 0.55f;
        };
        const Point from = CaretPositionFor(display, selectionStart);
        const Point to = CaretPositionFor(display, selectionEnd);
        const int firstLine = static_cast<int>(std::floor(from.y / lineH + 0.5f));
        const int lastLine = static_cast<int>(std::floor(to.y / lineH + 0.5f));
        float selectionY = textBox.y - scrollOffset_;
        for (size_t i = 0; i < lines.size(); ++i) {
            const int lineIndex = static_cast<int>(i);
            if (lineIndex >= firstLine && lineIndex <= lastLine) {
                const float x0 = lineIndex == firstLine ? from.x : 0.0f;
                const float x1 = lineIndex == lastLine ? to.x : lineWidth(lines[i]);
                const float left = std::min(x0, x1);
                const float width = std::abs(x1 - x0);
                if (width > 0.0f) {
                    const Color accent = palette.colors[static_cast<int>(Token::Accent)];
                    ctx.FillRect(Rect{textBox.x + left, selectionY, width, lineH},
                                 Color{accent.r, accent.g, accent.b, 0.35f});
                }
            }
            selectionY += lineH;
        }
    }
    float y = textBox.y - scrollOffset_;
    for (const auto& line : lines) {
        if (y + lineH <= textBox.y) { y += lineH; continue; }
        if (y >= textBox.y + textBox.h) break;
        ctx.DrawText(line, Rect{textBox.x, y, wrapWidth, lineH}, fg, fontSize, weight,
                     Alignment());
        y += lineH;
    }
    if (focused_) {
        // The caret uses the painter's own splitter, so soft wraps do not move it
        // to the wrong row. Keeping it inside the viewport is what makes typing
        // at the end of a long log visible without a separate command.
        Point cp = CaretPosition();
        if (cp.y < scrollOffset_) {
            scrollOffset_ = cp.y;
        } else if (cp.y + lineH > scrollOffset_ + textBox.h) {
            scrollOffset_ = cp.y + lineH - textBox.h;
        }
        scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll);
        const int slot = SlotOf("ScrollOffset");
        if (slot >= 0) SetSlotValue(slot, Value::Number(static_cast<double>(scrollOffset_)), true);
        ctx.FillRect(Rect{textBox.x + cp.x, textBox.y + cp.y - scrollOffset_, 1.5f, lineH},
                     palette.colors[static_cast<int>(Token::TextPrimary)]);
    }
    ctx.PopClip();

    if (needBar) {
        const Rect track = ScrollbarTrack(textBox);
        ctx.FillRect(track, palette.colors[static_cast<int>(Token::CardBorder)]);
        const float thumbH = std::max(kTextThumbMinHeight,
                                      track.h * track.h / (maxScroll + track.h));
        const float thumbY = track.y +
                             (maxScroll > 0 ? (scrollOffset_ / maxScroll) * (track.h - thumbH) : 0);
        ctx.FillRoundRect(Rect{track.x + 2.0f, thumbY, track.w - 4.0f, thumbH}, 3.0f,
                          palette.colors[static_cast<int>(Token::TextSecondary)]);
    }
}

Widget* TextBox::HitTest(const Point& p) { return bounds_.Contains(p) ? this : nullptr; }

void TextBox::SetCaretToEnd() {
    editing_ = Get<std::wstring>(SlotOf("Text"));
    caret_ = selectionAnchor_ = editing_.size();
}

bool TextBox::OnChar(wchar_t ch) {
    if (ch < 32 && ch != L'\t') return false;
    DeleteSelection();
    // Re-read from the slot: a binding can replace Text between two keystrokes.
    editing_ = Get<std::wstring>(SlotOf("Text"));
    if (caret_ > editing_.size()) caret_ = editing_.size();
    editing_.insert(editing_.begin() + static_cast<long>(caret_), ch);
    ++caret_;
    selectionAnchor_ = caret_;
    SetSlotValue(SlotOf("Text"), Value::Text(editing_));
    return true;
}

bool TextBox::OnKeyDown(int vk) { return OnKeyDown(vk, 0); }

bool TextBox::OnKeyDown(int vk, int modifiers) {
    if (modifiers & ModCtrl) {
        switch (vk) {
        case 'A':
        case 'a':
            CancelComposition();
            selectionAnchor_ = 0;
            caret_ = Get<std::wstring>(SlotOf("Text")).size();
            Invalidate(AffectsRender);
            return true;
        case 'C':
        case 'c':
            return CopySelection();
        case 'X':
        case 'x':
            if (!CopySelection()) return false;
            DeleteSelection();
            return true;
        case 'V':
        case 'v': {
            IClipboardService* clipboard = ClipboardSystem::Get();
            if (clipboard == nullptr) return false;
            PasteText(clipboard->GetText());
            return true;
        }
        default:
            break;
        }
    }

    CancelComposition();
    // Re-read from the SLOT on every key: a binding can replace Text between two
    // keystrokes, and a stale buffer would resurrect the old value.
    editing_ = Get<std::wstring>(SlotOf("Text"));
    if (caret_ > editing_.size()) caret_ = editing_.size();
    if (selectionAnchor_ > editing_.size()) selectionAnchor_ = editing_.size();
    const bool extend = (modifiers & ModShift) != 0;
    const size_t selectionStart = SelectionStart();
    const size_t selectionEnd = SelectionEnd();

    auto moveCaret = [&](size_t next) {
        caret_ = next;
        if (!extend) selectionAnchor_ = caret_;
        Invalidate(AffectsRender);
    };

    switch (vk) {
    case KeyLeft:
        if (!extend && selectionStart != selectionEnd) {
            moveCaret(selectionStart);
        } else {
            moveCaret(caret_ > 0 ? caret_ - 1 : 0);
        }
        return true;
    case KeyRight:
        if (!extend && selectionStart != selectionEnd) {
            moveCaret(selectionEnd);
        } else {
            moveCaret(caret_ < editing_.size() ? caret_ + 1 : editing_.size());
        }
        return true;
    case KeyHome:
        moveCaret(0);
        return true;
    case KeyEnd:
        moveCaret(editing_.size());
        return true;
    case KeyBack:
        if (selectionStart != selectionEnd) {
            DeleteSelection();
        } else if (caret_ > 0) {
            editing_.erase(editing_.begin() + static_cast<long>(caret_ - 1));
            --caret_;
            selectionAnchor_ = caret_;
            SetSlotValue(SlotOf("Text"), Value::Text(editing_));
        }
        return true;
    case KeyDelete:
        if (selectionStart != selectionEnd) {
            DeleteSelection();
        } else if (caret_ < editing_.size()) {
            editing_.erase(editing_.begin() + static_cast<long>(caret_));
            SetSlotValue(SlotOf("Text"), Value::Text(editing_));
        }
        return true;
    case KeyReturn: {
        const int slotReturn = SlotOf("AcceptsReturn");
        if (slotReturn >= 0 && Get<bool>(slotReturn)) {
            DeleteSelection();
            editing_ = Get<std::wstring>(SlotOf("Text"));
            editing_.insert(caret_, L"\n");
            ++caret_;
            selectionAnchor_ = caret_;
            SetSlotValue(SlotOf("Text"), Value::Text(editing_));
            Invalidate(AffectsMeasure | AffectsRender);
            return true;
        }
        // A bound EnterCommand turns Enter into "run and keep focus" (a search box
        // cycling hits); without one Enter commits and leaves the field, as before.
        ICommand* cmd = static_cast<ICommand*>(Get<RefPtr>(SlotOf("EnterCommand")).get());
        if (cmd != nullptr && cmd->CanExecute()) {
            cmd->Execute();
            return true;
        }
        SetFocused(false);
        return true;
    }
    default:
        return false;
    }
}

void TextBox::CommitText() { SetSlotValue(SlotOf("Text"), Value::Text(editing_)); }

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// IME composition
//
// A composition is the text an IME is still building ("zhong" on the way to 中). It is a
// PREVIEW: spliced into the displayed text, but never written to the Text slot, so bindings
// and the ViewModel only ever see committed characters.
// ---------------------------------------------------------------------------
void TextBox::RepaintWithPreview() {
    // The preview changes the DISPLAYED text, so it can change the measured width (and, in
    // a wrapping box, the line count). Invalidate measure too: repainting without
    // re-measuring leaves a single-line box sized for the old string.
    Invalidate(AffectsMeasure | AffectsRender);
}

Point TextBox::CaretPosition() const { return CaretPositionFor(DisplayText(), caret_); }

Point TextBox::CaretPositionFor(const std::wstring& display, size_t index) const {
    // Lay out the text UP TO the caret with the same splitter and width the painter
    // uses for the whole field. The last display line is the caret's line: its width
    // is the caret's column and its index is the row. Counting only '\n' (the old
    // ImeCaret rule) lost soft-wrapped lines, so the candidate list and the bar
    // drifted away from the text in a wrapped multi-line box.
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    ITextService* svc = TextSystem::Get();
    const float lineH = svc ? svc->LineHeight(fontSize) : fontSize * 1.33f;
    const float wrapWidth = std::max(0.0f, bounds_.w - margin.H() - pad.H());

    const size_t at = std::min(index, display.size());
    const std::vector<std::wstring> lines =
        BuildDisplayLines(display.substr(0, at), svc, lastWrapWidth_ > 0.0f ? lastWrapWidth_
                                                                           : wrapWidth,
                          bounds_.h, fontSize, Weight(), Wrapping());
    Point p{0.0f, lineH * static_cast<float>(lines.empty() ? 0 : lines.size() - 1)};
    if (!lines.empty() && !lines.back().empty()) {
        p.x = svc ? svc->Measure(lines.back(), fontSize, Weight()).w
                  : static_cast<float>(lines.back().size()) * fontSize * 0.55f;
    }
    const TextAlign align = Alignment();
    if (align != TextAlign::Left) {
        const auto fullLines = BuildDisplayLines(display, svc, wrapWidth, bounds_.h, fontSize,
                                                 Weight(), Wrapping());
        const size_t caretLine = lines.empty() ? 0 : lines.size() - 1;
        if (caretLine < fullLines.size()) {
            const std::wstring& full = fullLines[caretLine];
            const float fullWidth = svc ? svc->Measure(full, fontSize, Weight()).w
                                        : static_cast<float>(full.size()) * fontSize * 0.55f;
            const float space = std::max(0.0f, wrapWidth - fullWidth);
            p.x += align == TextAlign::Center ? space * 0.5f : space;
        }
    }
    return p;
}

CompositionCaret TextBox::ImeCaret() const {
    // The candidate window must sit at the CARET, not at the field's corner, and it must
    // reuse the painter's own padding, splitter and line height -- computing the position a
    // second, slightly different way is how a candidate window ends up one line too high.
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const float lineH =
        TextSystem::Get() ? TextSystem::Get()->LineHeight(fontSize) : fontSize * 1.33f;

    CompositionCaret caret;
    caret.lineHeight = lineH;
    caret.x = bounds_.x + margin.l + pad.l;
    caret.y = bounds_.y + margin.t + pad.t;
    const Point cp = CaretPosition();
    caret.x += cp.x;
    caret.y += cp.y;
    // bounds_ is unscrolled layout space. A TextBox inside the basic page's
    // ScrollViewer is painted offset_ pixels higher, so the IME has to receive
    // the WINDOW position; feeding it bounds_ left candidates far above the box.
    const Point window = ToWindow(Point{caret.x, caret.y});
    caret.x = window.x;
    caret.y = window.y;
    return caret;
}

void TextBox::SetComposition(const std::wstring& text) {
    if (composition_ == text) return;
    // caret_ is the index AFTER the preview, so the insertion point is caret_ minus
    // the old preview. Recomputing it from the slot instead of adding a delta also
    // repairs a stale caret left behind when a binding replaced the text (a tab
    // switch in the editor): an out-of-range caret used to throw from OnPaint.
    const std::wstring base = Get<std::wstring>(SlotOf("Text"));
    const size_t oldLength = composition_.size();
    size_t insertAt = caret_ > oldLength ? caret_ - oldLength : 0;
    insertAt = std::min(insertAt, base.size());
    composition_ = text;
    caret_ = insertAt + composition_.size();
    RepaintWithPreview();
}

void TextBox::CommitComposition(const std::wstring& finalText) {
    if (composition_.empty() && finalText.empty()) return;
    // Take the preview back out of the caret arithmetic, then insert the real
    // characters at that same point: display and commit must agree on WHERE the
    // word was being typed, including in the middle of a multi-line document.
    const size_t previewLength = composition_.size();
    composition_.clear();
    size_t insertAt = caret_ > previewLength ? caret_ - previewLength : 0;

    // Re-read from the SLOT rather than trusting editing_. A buffer refreshed only when
    // empty cannot see a value written from outside (a binding), so committing would
    // append the IME result to a stale string and replace the model's text with
    // something the user never had -- the same class of bug as CODE_PLAN §7.27.
    editing_ = Get<std::wstring>(SlotOf("Text"));
    insertAt = std::min(insertAt, editing_.size());
    if (!finalText.empty()) {
        editing_.insert(insertAt, finalText);
        SetSlotValue(SlotOf("Text"), Value::Text(editing_));
    }
    caret_ = insertAt + finalText.size();
    RepaintWithPreview();
}

void TextBox::CancelComposition() {
    if (composition_.empty()) return;
    // The value was never touched, so cancelling is just dropping the preview. This is the
    // payoff for keeping the preview out of the slot: there is nothing to undo.
    const size_t previewLength = composition_.size();
    caret_ = caret_ > previewLength ? caret_ - previewLength : 0;
    caret_ = std::min(caret_, Get<std::wstring>(SlotOf("Text")).size());
    composition_.clear();
    RepaintWithPreview();
}
// Canvas
// ---------------------------------------------------------------------------
Size Canvas::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // WPF / WinUI Canvas measures children with unbounded width and height.
    const Size inner{kUnboundedMeasure, kUnboundedMeasure};
    // Children size themselves; the canvas only needs their desired sizes for
    // arrange. Their extents do NOT grow the canvas: an absolutely positioned
    // child may sit anywhere, including outside the canvas bounds.
    float childW = 0;
    float childH = 0;
    for (auto& c : LayoutChildren()) {
        const Size s = c->MeasureCached(inner);
        // Include the child's own offset, so a canvas without an explicit
        // Height still reports enough room for what is actually visible.
        const float left = c->SlotOf("Canvas.Left") >= 0 ? c->Get<float>(c->SlotOf("Canvas.Left")) : 0;
        const float top = c->SlotOf("Canvas.Top") >= 0 ? c->Get<float>(c->SlotOf("Canvas.Top")) : 0;
        childW = std::max(childW, left + s.w);
        childH = std::max(childH, top + s.h);
    }
    // An explicit Height wins; otherwise fill what the parent offers, falling
    // back to the children's extent when the parent offers nothing usable.
    const float explicitH = Get<float>(SlotOf("Height"));
    float h;
    if (explicitH > 0) h = explicitH;
    else if (available.h > 0 && available.h < kUnboundedMeasure) h = available.h;
    else h = childH;
    desired_ = Size{available.w > 0 && available.w < kUnboundedMeasure ? available.w : childW + margin.H(),
                    h + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Canvas::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Point origin{finalRect.x + margin.l, finalRect.y + margin.t};
    const float innerW = std::max(0.0f, finalRect.w - margin.H());
    const float innerH = std::max(0.0f, finalRect.h - margin.V());
    for (auto& c : LayoutChildren()) {
        const float left = c->SlotOf("Canvas.Left") >= 0 ? c->Get<float>(c->SlotOf("Canvas.Left")) : 0;
        const float top = c->SlotOf("Canvas.Top") >= 0 ? c->Get<float>(c->SlotOf("Canvas.Top")) : 0;
        const int sR = c->SlotOf("Canvas.Right");
        const int sB = c->SlotOf("Canvas.Bottom");
        const float right = sR >= 0 ? c->Get<float>(sR) : -1.0f;
        const float bottom = sB >= 0 ? c->Get<float>(sB) : -1.0f;
        const bool hasRight = right >= 0.0f;
        const bool hasBottom = bottom >= 0.0f;
        const Size want = c->DesiredSize();
        const float ew = c->SlotOf("Width") >= 0 ? c->Get<float>(c->SlotOf("Width")) : 0.0f;
        const float eh = c->SlotOf("Height") >= 0 ? c->Get<float>(c->SlotOf("Height")) : 0.0f;
        const int ha = c->SlotOf("HorizontalAlignment") >= 0
                           ? c->Get<int>(c->SlotOf("HorizontalAlignment"))
                           : 0;
        const int va = c->SlotOf("VerticalAlignment") >= 0
                           ? c->Get<int>(c->SlotOf("VerticalAlignment"))
                           : 0;

        // Margin-box slot. Left+Right (when child has no explicit Width and uses
        // Stretch) spans between the two edges; Right alone positions the
        // child's outer right edge at innerW - right.
        float slotW = want.w;
        float slotX = origin.x + left;
        if (hasRight) {
            if (ew <= 0.0f && ha == 0) {
                slotW = std::max(0.0f, innerW - left - right);
            } else if (left == 0.0f) {
                slotX = origin.x + std::max(0.0f, innerW - right - slotW);
            }
        }
        float slotH = want.h;
        float slotY = origin.y + top;
        if (hasBottom) {
            if (eh <= 0.0f && va == 0) {
                slotH = std::max(0.0f, innerH - top - bottom);
            } else if (top == 0.0f) {
                slotY = origin.y + std::max(0.0f, innerH - bottom - slotH);
            }
        }
        ArrangeInSlot(*c, Rect{slotX, slotY, slotW, slotH}, true, true);
    }
}

void Canvas::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_.Deflate(Get<Thickness>(SlotOf("Margin"))), bg);
}

// ---------------------------------------------------------------------------
// Grid
// ---------------------------------------------------------------------------
namespace {

// Parses "Auto,2*,1*,80" into lengths. Matching is case-insensitive: markup
// authors write both "auto" and "Auto", and a literal compare turns "auto"
// into a 0-pixel fixed track, which silently collapses the column and hides
// its content. Unknown tokens fall back to Star(1) so a typo degrades to an
// even split instead of vanishing.
std::vector<GridLength> ParseGridLengths(const std::wstring& spec) {
    std::vector<GridLength> out;
    std::wstring token;
    auto flush = [&] {
        if (token.empty()) return;
        std::wstring lower;
        lower.reserve(token.size());
        for (wchar_t ch : token) lower += static_cast<wchar_t>(towlower(ch));
        GridLength g;
        if (lower == L"auto" || lower == L"*") {
            g.kind = lower == L"*" ? GridLength::Kind::Star : GridLength::Kind::Auto;
            g.value = 1;
        } else if (!lower.empty() && lower.back() == L'*') {
            g.kind = GridLength::Kind::Star;
            const std::wstring num = lower.substr(0, lower.size() - 1);
            g.value = num.empty() ? 1.0f : std::max(0.0f, static_cast<float>(_wtof(num.c_str())));
            if (g.value <= 0) g.value = 1;
        } else {
            g.kind = GridLength::Kind::Fixed;
            g.value = std::max(0.0f, static_cast<float>(_wtof(lower.c_str())));
        }
        out.push_back(g);
        token.clear();
    };
    for (wchar_t ch : spec) {
        if (ch == L',' || ch == L' ') flush();
        else token += ch;
    }
    flush();
    return out;
}

} // namespace

void Grid::ParseDefinitions() {
    const std::wstring cols = Get<std::wstring>(SlotOf("ColumnDefinitions"));
    const std::wstring rows = Get<std::wstring>(SlotOf("RowDefinitions"));
    // Reparse only when the spec changed: strings are cheap but this runs on
    // every measure.
    if (parsed_ && cols == parsedCols_ && rows == parsedRows_) return;
    parsedCols_ = cols;
    parsedRows_ = rows;
    columns_ = ParseGridLengths(cols);
    rows_ = ParseGridLengths(rows);
    if (columns_.empty()) columns_.push_back(GridLength{1, GridLength::Kind::Star});
    if (rows_.empty()) rows_.push_back(GridLength{1, GridLength::Kind::Star});
    parsed_ = true;
}

Size Grid::Measure(const Size& available) {
    ParseDefinitions();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float barW = Get<float>(SlotOf("ColumnSpacing"));
    const float barH = Get<float>(SlotOf("RowSpacing"));
    const float availW = std::max(0.0f, available.w - margin.H() - pad.H());
    const float availH = std::max(0.0f, available.h - margin.V() - pad.V());
    const size_t nCols = columns_.size();
    const size_t nRows = rows_.size();
    const float totalColSpacing = barW * (nCols > 1 ? static_cast<float>(nCols - 1) : 0.0f);
    const float totalRowSpacing = barH * (nRows > 1 ? static_cast<float>(nRows - 1) : 0.0f);

    // Pass 1: Auto tracks take the max desired extent of the children in them;
    // Star tracks record the content extent of their children as well, so the
    // Grid's DesiredSize reflects its content (like WPF) instead of claiming
    // all of the available space whenever any track is starred.
    std::vector<float> colWidths(nCols, 0.0f);
    std::vector<float> rowHeights(nRows, 0.0f);
    std::vector<float> starDesiredW(nCols, 0.0f);
    std::vector<float> starDesiredH(nRows, 0.0f);
    float fixedW = 0;
    float starWeightW = 0;
    for (size_t i = 0; i < nCols; ++i) {
        if (columns_[i].kind == GridLength::Kind::Fixed) fixedW += columns_[i].value;
        else if (columns_[i].kind == GridLength::Kind::Star) starWeightW += columns_[i].value;
        else colWidths[i] = 0;
    }
    float fixedH = 0;
    float starWeightH = 0;
    for (size_t i = 0; i < nRows; ++i) {
        if (rows_[i].kind == GridLength::Kind::Fixed) fixedH += rows_[i].value;
        else if (rows_[i].kind == GridLength::Kind::Star) starWeightH += rows_[i].value;
    }

    // Provisional star sizes so children get a sane constraint to measure into.
    const float freeW = std::max(0.0f, availW - fixedW - totalColSpacing);
    const float freeH = std::max(0.0f, availH - fixedH - totalRowSpacing);

    for (auto& c : LayoutChildren()) {
        const int row = c->SlotOf("Grid.Row") >= 0 ? c->Get<int>(c->SlotOf("Grid.Row")) : 0;
        const int col = c->SlotOf("Grid.Column") >= 0 ? c->Get<int>(c->SlotOf("Grid.Column")) : 0;
        const int rowSpan = std::max(1, c->SlotOf("Grid.RowSpan") >= 0
                                            ? c->Get<int>(c->SlotOf("Grid.RowSpan"))
                                            : 1);
        const int colSpan = std::max(1, c->SlotOf("Grid.ColumnSpan") >= 0
                                            ? c->Get<int>(c->SlotOf("Grid.ColumnSpan"))
                                            : 1);
        const size_t r0 = static_cast<size_t>(std::min<int>(std::max(0, row), static_cast<int>(nRows) - 1));
        const size_t c0 = static_cast<size_t>(std::min<int>(std::max(0, col), static_cast<int>(nCols) - 1));
        const size_t r1 = std::min(nRows - 1, r0 + static_cast<size_t>(rowSpan) - 1);
        const size_t c1 = std::min(nCols - 1, c0 + static_cast<size_t>(colSpan) - 1);

        // Constraint available to this child in its spanned area.
        //
        // An Auto track has no size yet -- that is exactly what we are about to
        // measure. Passing its current 0 would measure the child into zero
        // width, so every Auto track would stay collapsed and its content would
        // never appear. Auto therefore measures unconstrained and the result
        // becomes the track size.
        bool hasAuto = false;
        float cw = 0;
        for (size_t i = c0; i <= c1; ++i) {
            if (columns_[i].kind == GridLength::Kind::Fixed) cw += columns_[i].value;
            else if (columns_[i].kind == GridLength::Kind::Star)
                cw += starWeightW > 0 ? freeW * (columns_[i].value / starWeightW) : freeW / nCols;
            else { hasAuto = true; cw += colWidths[i]; }
        }
        cw += barW * static_cast<float>(c1 - c0);
        if (hasAuto && cw <= 0) cw = availW;

        bool hasAutoRow = false;
        float ch = 0;
        for (size_t i = r0; i <= r1; ++i) {
            if (rows_[i].kind == GridLength::Kind::Fixed) ch += rows_[i].value;
            else if (rows_[i].kind == GridLength::Kind::Star)
                ch += starWeightH > 0 ? freeH * (rows_[i].value / starWeightH) : freeH / nRows;
            else { hasAutoRow = true; ch += rowHeights[i]; }
        }
        ch += barH * static_cast<float>(r1 - r0);
        if (hasAutoRow && ch <= 0) ch = availH;

        // An Auto track sizes to its child's natural width, so the child has to
        // be measured without a width limit. Using the column's current (zero)
        // size would collapse every Auto column, which is how list item
        // templates lost their right-hand column.
        const Size want = c->MeasureCached(Size{hasAuto ? kUnboundedMeasure : std::max(0.0f, cw),
                                          std::max(0.0f, ch)});

        // Track sizing from the child's desired size.
        //
        // Auto tracks grow to the child's desired size, divided across the
        // tracks it spans (a spanning child does not get its whole width in
        // each track). A child that also spans a Star track does not grow the
        // Auto tracks: the Star track absorbs the remainder instead. Before
        // this, an overlay spanning an Auto toolbar row and the Star content
        // row inflated the toolbar row to half of the (infinite) measure
        // constraint, pushing the dialog off screen and clipping it.
        //
        // Star tracks keep a content-based desired extent so DesiredSize is
        // meaningful (a Grid with "*" rows inside an Auto row or a centered
        // Border used to report the whole window height). Arrange still
        // distributes the final rect across the Star tracks.
        const float spanCols = static_cast<float>(c1 - c0 + 1);
        const float spanRows = static_cast<float>(r1 - r0 + 1);
        bool spanStarCol = false;
        bool spanStarRow = false;
        for (size_t i = c0; i <= c1; ++i)
            if (columns_[i].kind == GridLength::Kind::Star) spanStarCol = true;
        for (size_t i = r0; i <= r1; ++i)
            if (rows_[i].kind == GridLength::Kind::Star) spanStarRow = true;

        if (!spanStarCol) {
            for (size_t i = c0; i <= c1; ++i) {
                if (columns_[i].kind == GridLength::Kind::Auto)
                    colWidths[i] = std::max(colWidths[i], std::ceil(want.w / spanCols));
            }
        } else {
            float taken = 0;
            float starWeight = 0;
            for (size_t i = c0; i <= c1; ++i) {
                if (columns_[i].kind == GridLength::Kind::Fixed) taken += columns_[i].value;
                else if (columns_[i].kind == GridLength::Kind::Auto) taken += colWidths[i];
                else starWeight += columns_[i].value;
            }
            const float remaining = std::max(0.0f, want.w - taken);
            if (starWeight > 0) {
                for (size_t i = c0; i <= c1; ++i) {
                    if (columns_[i].kind == GridLength::Kind::Star)
                        starDesiredW[i] = std::max(starDesiredW[i],
                            std::ceil(remaining * (columns_[i].value / starWeight)));
                }
            }
        }
        if (!spanStarRow) {
            for (size_t i = r0; i <= r1; ++i) {
                if (rows_[i].kind == GridLength::Kind::Auto)
                    rowHeights[i] = std::max(rowHeights[i], std::ceil(want.h / spanRows));
            }
        } else {
            float taken = 0;
            float starWeight = 0;
            for (size_t i = r0; i <= r1; ++i) {
                if (rows_[i].kind == GridLength::Kind::Fixed) taken += rows_[i].value;
                else if (rows_[i].kind == GridLength::Kind::Auto) taken += rowHeights[i];
                else starWeight += rows_[i].value;
            }
            const float remaining = std::max(0.0f, want.h - taken);
            if (starWeight > 0) {
                for (size_t i = r0; i <= r1; ++i) {
                    if (rows_[i].kind == GridLength::Kind::Star)
                        starDesiredH[i] = std::max(starDesiredH[i],
                            std::ceil(remaining * (rows_[i].value / starWeight)));
                }
            }
        }
    }

    // Pass 2: final track sizes. Auto is now known; Star splits the remainder.
    float autoW = 0;
    for (size_t i = 0; i < nCols; ++i)
        if (columns_[i].kind == GridLength::Kind::Auto) autoW += colWidths[i];
    const float starSpaceW = std::max(0.0f, availW - fixedW - autoW - totalColSpacing);
    colOffsets_.assign(nCols, 0.0f);
    for (size_t i = 0; i < nCols; ++i) {
        float w = 0;
        switch (columns_[i].kind) {
            case GridLength::Kind::Fixed: w = columns_[i].value; break;
            case GridLength::Kind::Auto: w = colWidths[i]; break;
            case GridLength::Kind::Star:
                w = starWeightW > 0 ? starSpaceW * (columns_[i].value / starWeightW) : 0;
                break;
        }
        colOffsets_[i] = w;
    }

    float autoH = 0;
    for (size_t i = 0; i < nRows; ++i)
        if (rows_[i].kind == GridLength::Kind::Auto) autoH += rowHeights[i];
    const float starSpaceH = std::max(0.0f, availH - fixedH - autoH - totalRowSpacing);
    rowOffsets_.assign(nRows, 0.0f);
    for (size_t i = 0; i < nRows; ++i) {
        float h = 0;
        switch (rows_[i].kind) {
            case GridLength::Kind::Fixed: h = rows_[i].value; break;
            case GridLength::Kind::Auto: h = rowHeights[i]; break;
            case GridLength::Kind::Star:
                h = starWeightH > 0 ? starSpaceH * (rows_[i].value / starWeightH) : 0;
                break;
        }
        rowOffsets_[i] = h;
    }

    // Desired size uses the content-based Star extents, not the space the
    // Star tracks would like to claim in Arrange: a Grid should ask for what
    // its content needs and stretch to fill when its parent hands it more.
    float starWishW = 0;
    for (size_t i = 0; i < nCols; ++i) {
        if (columns_[i].kind != GridLength::Kind::Star) continue;
        const float share = starWeightW > 0 ? starSpaceW * (columns_[i].value / starWeightW) : 0;
        starWishW += std::min(starDesiredW[i], share);
    }
    float starWishH = 0;
    for (size_t i = 0; i < nRows; ++i) {
        if (rows_[i].kind != GridLength::Kind::Star) continue;
        const float share = starWeightH > 0 ? starSpaceH * (rows_[i].value / starWeightH) : 0;
        starWishH += std::min(starDesiredH[i], share);
    }
    desired_ = Size{fixedW + autoW + starWishW + totalColSpacing + margin.H() + pad.H(),
                    fixedH + autoH + starWishH + totalRowSpacing + margin.V() + pad.V()};
    ApplySizeConstraints();
    return desired_;
}

void Grid::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float barW = Get<float>(SlotOf("ColumnSpacing"));
    const float barH = Get<float>(SlotOf("RowSpacing"));
    const float x0 = finalRect.x + margin.l + pad.l;
    const float y0 = finalRect.y + margin.t + pad.t;
    const size_t nCols = colOffsets_.size();
    const size_t nRows = rowOffsets_.size();
    if (nCols == 0 || nRows == 0) return;

    // Star tracks absorb whatever extra the parent handed us beyond desired_.
    std::vector<float> colW = colOffsets_;
    std::vector<float> rowH = rowOffsets_;
    float usedW = 0;
    float starW = 0;
    for (size_t i = 0; i < nCols; ++i) {
        usedW += colW[i];
        if (columns_[i].kind == GridLength::Kind::Star) starW += columns_[i].value;
    }
    usedW += barW * (nCols > 1 ? static_cast<float>(nCols - 1) : 0.0f);
    const float availW = std::max(0.0f, finalRect.w - margin.H() - pad.H());
    if (starW > 0 && availW != usedW) {
        // Both directions matter. Measure passes a provisional star size (auto
        // tracks are not yet known), so Arrange can be handed *less* space than
        // the child desired. Only growing here left a star row at its measured
        // height and pushed everything below it out of the window.
        const float delta = availW - usedW;
        for (size_t i = 0; i < nCols; ++i)
            if (columns_[i].kind == GridLength::Kind::Star)
                colW[i] = std::max(0.0f, colW[i] + delta * (columns_[i].value / starW));
    }
    float usedH = 0;
    float starH = 0;
    for (size_t i = 0; i < nRows; ++i) {
        usedH += rowH[i];
        if (rows_[i].kind == GridLength::Kind::Star) starH += rows_[i].value;
    }
    usedH += barH * (nRows > 1 ? static_cast<float>(nRows - 1) : 0.0f);
    const float availH = std::max(0.0f, finalRect.h - margin.V() - pad.H() * 0 - pad.V());
    if (starH > 0 && availH != usedH) {
        const float delta = availH - usedH;
        for (size_t i = 0; i < nRows; ++i)
            if (rows_[i].kind == GridLength::Kind::Star)
                rowH[i] = std::max(0.0f, rowH[i] + delta * (rows_[i].value / starH));
    }

    std::vector<float> colX(nCols, 0.0f);
    float cx = x0;
    for (size_t i = 0; i < nCols; ++i) {
        colX[i] = cx;
        cx += colW[i] + barW;
    }
    std::vector<float> rowY(nRows, 0.0f);
    float cy = y0;
    for (size_t i = 0; i < nRows; ++i) {
        rowY[i] = cy;
        cy += rowH[i] + barH;
    }

    for (auto& c : LayoutChildren()) {
        const int row = c->SlotOf("Grid.Row") >= 0 ? c->Get<int>(c->SlotOf("Grid.Row")) : 0;
        const int col = c->SlotOf("Grid.Column") >= 0 ? c->Get<int>(c->SlotOf("Grid.Column")) : 0;
        const int rowSpan = std::max(1, c->SlotOf("Grid.RowSpan") >= 0
                                            ? c->Get<int>(c->SlotOf("Grid.RowSpan"))
                                            : 1);
        const int colSpan = std::max(1, c->SlotOf("Grid.ColumnSpan") >= 0
                                            ? c->Get<int>(c->SlotOf("Grid.ColumnSpan"))
                                            : 1);
        const size_t r0 = static_cast<size_t>(std::min<int>(std::max(0, row), static_cast<int>(nRows) - 1));
        const size_t c0 = static_cast<size_t>(std::min<int>(std::max(0, col), static_cast<int>(nCols) - 1));
        const size_t r1 = std::min(nRows - 1, r0 + static_cast<size_t>(rowSpan) - 1);
        const size_t c1 = std::min(nCols - 1, c0 + static_cast<size_t>(colSpan) - 1);

        float w = barW * static_cast<float>(c1 - c0);
        for (size_t i = c0; i <= c1; ++i) w += colW[i];
        float h = barH * static_cast<float>(r1 - r0);
        for (size_t i = r0; i <= r1; ++i) h += rowH[i];

        // Unified WPF / WinUI cell resolution: deflates child Margin, resolves
        // explicit Width/Height (which override Stretch) and Min*/Max*, and
        // positions with HorizontalAlignment / VerticalAlignment.
        ArrangeInSlot(*c, Rect{colX[c0], rowY[r0], w, h});
    }
}

void Grid::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_.Deflate(Get<Thickness>(SlotOf("Margin"))), bg);
}

// ---------------------------------------------------------------------------
// WrapPanel
// ---------------------------------------------------------------------------
Size WrapPanel::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const bool horizontal = Get<int>(SlotOf("Orientation")) == 0;
    const float availW = std::max(0.0f, available.w - margin.H() - pad.H());
    const float availH = std::max(0.0f, available.h - margin.V() - pad.V());
    const float flowAvail = horizontal ? availW : availH;

    float lineExtent = 0;   // extent along the flow axis for the current line
    float crossExtent = 0;  // extent across the flow axis (max over the line)
    float totalCross = 0;
    float maxLineExtent = 0;
    int visibleCount = 0;

    for (auto& c : LayoutChildren()) {
        ++visibleCount;
        const Size s = c->MeasureCached(Size{kUnboundedMeasure, kUnboundedMeasure});
        const float along = horizontal ? s.w : s.h;
        const float across = horizontal ? s.h : s.w;
        const bool wrap = lineExtent > 0 && flowAvail > 0 && flowAvail < kUnboundedMeasure &&
                          (lineExtent + spacing + along) > flowAvail;
        if (wrap) {
            totalCross += crossExtent + spacing;
            maxLineExtent = std::max(maxLineExtent, lineExtent);
            lineExtent = 0;
            crossExtent = 0;
        }
        lineExtent += (lineExtent > 0 ? spacing : 0) + along;
        crossExtent = std::max(crossExtent, across);
    }
    if (visibleCount > 0) totalCross += crossExtent;
    maxLineExtent = std::max(maxLineExtent, lineExtent);

    desired_ = horizontal
        ? Size{maxLineExtent + margin.H() + pad.H(), totalCross + margin.V() + pad.V()}
        : Size{totalCross + margin.H() + pad.H(), maxLineExtent + margin.V() + pad.V()};
    ApplySizeConstraints();
    return desired_;
}

void WrapPanel::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const bool horizontal = Get<int>(SlotOf("Orientation")) == 0;
    const float x0 = finalRect.x + margin.l + pad.l;
    const float y0 = finalRect.y + margin.t + pad.t;
    const float availW = std::max(0.0f, finalRect.w - margin.H() - pad.H());
    const float availH = std::max(0.0f, finalRect.h - margin.V() - pad.V());
    const float flowAvail = horizontal ? availW : availH;

    // Group visible children into lines first so every line gets a cross extent
    // equal to its tallest item, letting cross-axis alignment and Stretch work.
    struct Line {
        std::vector<Widget*> items;
        float cross = 0;
    };
    std::vector<Line> lines(1);
    float cursor = 0;
    for (auto& c : LayoutChildren()) {
        const Size s = c->DesiredSize();
        const float along = horizontal ? s.w : s.h;
        const float across = horizontal ? s.h : s.w;
        if (!lines.back().items.empty() && flowAvail > 0 && flowAvail < kUnboundedMeasure &&
            (cursor + spacing + along) > flowAvail) {
            lines.emplace_back();
            cursor = 0;
        }
        if (!lines.back().items.empty()) cursor += spacing;
        lines.back().items.push_back(c.get());
        lines.back().cross = std::max(lines.back().cross, across);
        cursor += along;
    }

    float crossPos = 0;
    for (const auto& line : lines) {
        float flowPos = 0;
        for (Widget* c : line.items) {
            const Size s = c->DesiredSize();
            const float along = horizontal ? s.w : s.h;
            const Rect slot = horizontal
                                  ? Rect{x0 + flowPos, y0 + crossPos, along, line.cross}
                                  : Rect{x0 + crossPos, y0 + flowPos, line.cross, along};
            ArrangeInSlot(*c, slot, horizontal, !horizontal);
            flowPos += along + spacing;
        }
        crossPos += line.cross + spacing;
    }
}

void WrapPanel::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_.Deflate(Get<Thickness>(SlotOf("Margin"))), bg);
}

// ---------------------------------------------------------------------------
// VariableSizedWrapGrid
//
// Cells of a fixed size, flow left-to-right and wrap; a child with
// VariableSizedWrapGrid.ColumnSpan / RowSpan occupies a rectangle of cells.
// Unlike Grid there is no track sizing -- cell size is declared and children
// are clipped into it, which is what makes the "size varies per item" case
// cheap.
// ---------------------------------------------------------------------------
Size VariableSizedWrapGrid::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float cellW = std::max(1.0f, Get<float>(SlotOf("ItemWidth")));
    const float cellH = std::max(1.0f, Get<float>(SlotOf("ItemHeight")));
    const float availW = std::max(0.0f, available.w - margin.H() - pad.H());
    const int perRow = std::max(1, static_cast<int>(availW / cellW));

    const auto cells = PlanCells(perRow);
    int maxRow = 0;
    int maxCol = 0;
    for (size_t i = 0; i < children_.size() && i < cells.size(); ++i) {
        if (!children_[i]->IsVisible()) continue;
        const auto& cell = cells[i];
        children_[i]->MeasureCached(Size{cellW * static_cast<float>(cell.colSpan),
                                   cellH * static_cast<float>(cell.rowSpan)});
        maxRow = std::max(maxRow, cell.row + cell.rowSpan);
        maxCol = std::max(maxCol, cell.col + cell.colSpan);
    }
    desired_ = Size{std::max(1, maxCol) * cellW + margin.H() + pad.H(),
                    std::max(1, maxRow) * cellH + margin.V() + pad.V()};
    ApplySizeConstraints();
    return desired_;
}

// Assigns each child a cell, honouring spans.
//
// A plain "advance a cursor" loop breaks as soon as a child spans rows: the
// next child lands on a column the tall child already occupies, and items
// overlap. This walks a boolean occupancy grid instead, which is what makes the
// mixed-size case actually correct.
std::vector<VariableSizedWrapGrid::Cell> VariableSizedWrapGrid::PlanCells(int perRow) const {
    std::vector<Cell> cells(children_.size());
    if (perRow < 1) perRow = 1;
    // Occupancy grid, grown on demand. Generous initial height: the row count is
    // bounded by children * maxRowSpan.
    const int estRows = static_cast<int>(children_.size()) * 4 + 4;
    std::vector<std::vector<bool>> used(static_cast<size_t>(estRows),
                                        std::vector<bool>(static_cast<size_t>(perRow), false));

    auto ensureRow = [&](int r) {
        while (static_cast<int>(used.size()) <= r) {
            used.emplace_back(static_cast<size_t>(perRow), false);
        }
    };
    auto fits = [&](int r, int c, int cs, int rs) {
        if (c + cs > perRow) return false;
        for (int y = r; y < r + rs; ++y) {
            ensureRow(y);
            for (int x = c; x < c + cs; ++x) {
                if (used[static_cast<size_t>(y)][static_cast<size_t>(x)]) return false;
            }
        }
        return true;
    };

    int cursorRow = 0;
    int cursorCol = 0;
    for (size_t i = 0; i < children_.size(); ++i) {
        const Widget& c = *children_[i];
        if (!c.IsVisible()) continue; // Collapsed takes no cell and leaves no hole.
        const int cs = std::max(1, c.SlotOf("VariableSizedWrapGrid.ColumnSpan") >= 0
                                       ? c.Get<int>(c.SlotOf("VariableSizedWrapGrid.ColumnSpan"))
                                       : 1);
        const int rs = std::max(1, c.SlotOf("VariableSizedWrapGrid.RowSpan") >= 0
                                       ? c.Get<int>(c.SlotOf("VariableSizedWrapGrid.RowSpan"))
                                       : 1);
        // Scan forward for the first free rectangle.
        int r = cursorRow;
        int col = cursorCol;
        for (;;) {
            if (col + cs > perRow) { col = 0; ++r; continue; }
            if (fits(r, col, cs, rs)) break;
            ++col;
            if (col >= perRow) { col = 0; ++r; }
        }
        for (int y = r; y < r + rs; ++y) {
            ensureRow(y);
            for (int x = col; x < col + cs; ++x) used[static_cast<size_t>(y)][static_cast<size_t>(x)] = true;
        }
        cells[i] = Cell{r, col, cs, rs};
        cursorRow = r;
        cursorCol = col + cs;
        if (cursorCol >= perRow) { cursorCol = 0; ++cursorRow; }
    }
    return cells;
}

void VariableSizedWrapGrid::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float cellW = std::max(1.0f, Get<float>(SlotOf("ItemWidth")));
    const float cellH = std::max(1.0f, Get<float>(SlotOf("ItemHeight")));
    const float x0 = finalRect.x + margin.l + pad.l;
    const float y0 = finalRect.y + margin.t + pad.t;
    const float availW = std::max(0.0f, finalRect.w - margin.H() - pad.H());
    const int perRow = std::max(1, static_cast<int>(availW / cellW));

    const auto cells = PlanCells(perRow);
    for (size_t i = 0; i < children_.size() && i < cells.size(); ++i) {
        if (!children_[i]->IsVisible()) continue;
        const auto& cell = cells[i];
        ArrangeInSlot(*children_[i],
                      Rect{x0 + static_cast<float>(cell.col) * cellW,
                           y0 + static_cast<float>(cell.row) * cellH,
                           cellW * static_cast<float>(cell.colSpan),
                           cellH * static_cast<float>(cell.rowSpan)});
    }
}

void VariableSizedWrapGrid::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_.Deflate(Get<Thickness>(SlotOf("Margin"))), bg);
}

// ---------------------------------------------------------------------------
// Viewbox
// ---------------------------------------------------------------------------
Size Viewbox::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    float w = 0;
    float h = 0;
    for (auto& c : LayoutChildren()) {
        // Unbounded both axes: the child measures at natural size and the box
        // scales its rendering rather than reflowing it into the constraint.
        const Size s = c->MeasureCached(Size{kUnboundedMeasure, kUnboundedMeasure});
        w = std::max(w, s.w);
        h = std::max(h, s.h);
    }
    desired_ = Size{w + margin.H() + pad.H(), h + margin.V() + pad.V()};
    ApplySizeConstraints();
    return desired_;
}

void Viewbox::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect box{finalRect.x + margin.l + pad.l, finalRect.y + margin.t + pad.t,
                   std::max(0.0f, finalRect.w - margin.H() - pad.H()),
                   std::max(0.0f, finalRect.h - margin.V() - pad.V())};
    for (auto& c : LayoutChildren()) {
        const Size natural = c->DesiredSize();
        if (natural.w <= 0.0f || natural.h <= 0.0f) {
            c->ArrangeCached(box);
            continue;
        }
        // Child layout stays at natural size (including its Margin) anchored at
        // the content box origin; PaintChildrenAt applies scale + centering.
        c->ArrangeCached(Rect{box.x, box.y, natural.w, natural.h});
    }
}

void Viewbox::PaintChildrenAt(PaintCtx& ctx, const ThemePalette& palette, const Point& shift) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    // bounds_ already carries this frame's scroll shift (applied in PaintTreeAt).
    const Rect box{std::max(0.0f, bounds_.x + margin.l + pad.l),
                   std::max(0.0f, bounds_.y + margin.t + pad.t),
                   std::max(0.0f, bounds_.w - margin.H() - pad.H()),
                   std::max(0.0f, bounds_.h - margin.V() - pad.V())};
    if (box.w <= 0.0f || box.h <= 0.0f) return;

    const int stretch = Get<int>(SlotOf("Stretch")); // 0 None, 1 Fill, 2 Uniform, 3 UniformToFill
    const int dir = Get<int>(SlotOf("StretchDirection")); // 0 UpOnly, 1 DownOnly, 2 Both

    ctx.PushClip(box);
    for (auto& c : LayoutChildren()) {
        const Size natural = c->DesiredSize();
        if (natural.w <= 0.0f || natural.h <= 0.0f) {
            c->PaintTreeAt(ctx, palette, Point{shift.x + c->PaintOffset().x,
                                               shift.y + c->PaintOffset().y});
            continue;
        }
        const float sx = box.w / natural.w;
        const float sy = box.h / natural.h;
        float scaleX = 1.0f;
        float scaleY = 1.0f;
        if (stretch == 1) { scaleX = sx; scaleY = sy; }              // Fill
        else if (stretch == 2) { scaleX = scaleY = std::min(sx, sy); } // Uniform
        else if (stretch == 3) { scaleX = scaleY = std::max(sx, sy); } // UniformToFill
        // None -> scaleX = scaleY = 1

        auto applyDir = [](float s, int d) {
            if (d == 0) return std::max(1.0f, s); // UpOnly: never shrink below 1
            if (d == 1) return std::min(1.0f, s); // DownOnly: never grow above 1
            return s;
        };
        scaleX = applyDir(scaleX, dir);
        scaleY = applyDir(scaleY, dir);

        // Visual offset of the scaled child inside box, computed about the
        // child's margin-box origin (box.x, box.y), where the child sits unscaled.
        const float offsetX = (box.w - natural.w * scaleX) * 0.5f;
        const float offsetY = (box.h - natural.h * scaleY) * 0.5f;
        PaintTransform t;
        t.pivot = Point{box.x, box.y};
        t.scaleX = scaleX;
        t.scaleY = scaleY;
        t.rotation = 0.0f;
        t.translate = Point{offsetX, offsetY};

        ctx.PushTransform(t);
        // Child paints itself (and its subtree) with its own bounds_ + shift; the
        // active transform maps them into the scaled, centred rect. Same shift
        // composition as Widget::PaintChildrenAt.
        c->PaintTreeAt(ctx, palette, Point{shift.x + c->PaintOffset().x,
                                           shift.y + c->PaintOffset().y});
        ctx.PopTransform();
    }
    ctx.PopClip();
}

void Viewbox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_.Deflate(Get<Thickness>(SlotOf("Margin"))), bg);
}

// ---------------------------------------------------------------------------
// Expander
// ---------------------------------------------------------------------------
void Expander::SetExpanded(bool value) {
    if (expanded_ == value) return;
    expanded_ = value;
    Invalidate(AffectsMeasure | AffectsRender);
    const int slot = SlotOf("IsExpanded");
    // fromBinding=true: the user toggled the header, so a TwoWay binding must
    // publish it. OnSlotChanged sees the value already adopted and stops.
    if (slot >= 0) SetSlotValue(slot, Value::Bool(value), true);
}

Rect Expander::HeaderBounds() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float headerH = Get<float>(SlotOf("HeaderHeight"));
    return Rect{bounds_.x + margin.l, bounds_.y + margin.t,
                std::max(0.0f, bounds_.w - margin.H()), headerH};
}

Size Expander::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float headerH = Get<float>(SlotOf("HeaderHeight"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const std::wstring header = Get<std::wstring>(SlotOf("Header"));
    float headerW = static_cast<float>(header.size()) * fontSize * 0.55f;
    if (ITextService* svc = TextSystem::Get()) {
        if (!header.empty()) headerW = svc->Measure(header, fontSize, Get<int>(SlotOf("FontWeight"))).w;
    }
    const float indent = headerH + 8.0f;
    const Size inner{std::max(0.0f, available.w - margin.H() - pad.H() - indent), 1.0e6f};

    float bodyW = 0;
    float bodyH = 0;
    if (expanded_) {
        for (auto& c : LayoutChildren()) {
            const Size s = c->MeasureCached(inner);
            bodyW = std::max(bodyW, s.w);
            bodyH += s.h;
        }
    }
    const float w = std::max(headerW + indent, bodyW + indent) + pad.H() + margin.H();
    const float h = headerH + (expanded_ ? bodyH + pad.V() : 0.0f) + margin.V();
    desired_ = Size{w, h};
    ApplySizeConstraints();
    return desired_;
}

void Expander::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float headerH = Get<float>(SlotOf("HeaderHeight"));
    const float indent = headerH + 8.0f;
    if (!expanded_) return;
    float y = finalRect.y + margin.t + headerH;
    const float x = finalRect.x + margin.l + indent;
    const float w = std::max(0.0f, finalRect.w - margin.H() - pad.H() - indent);
    const float bodyW = w;
    for (auto& c : LayoutChildren()) {
        const float h = c->DesiredSize().h;
        ArrangeInSlot(*c, Rect{x + pad.l, y, bodyW, h}, false, true);
        y += h;
    }
}

void Expander::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Rect header = HeaderBounds();
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRoundRect(header, 4.0f, bg);

    // Chevron: ">" collapsed, "v" expanded -- drawn as text so no new
    // primitive is needed for a glyph.
    const float headerH = Get<float>(SlotOf("HeaderHeight"));
    const Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    const float fontSize = Get<float>(SlotOf("FontSize"));
    ctx.DrawText(expanded_ ? L"v" : L">", Rect{header.x + 6, header.y, headerH - 8, headerH}, fg,
                 fontSize, Get<int>(SlotOf("FontWeight")), TextAlign::Left);
    const std::wstring text = Get<std::wstring>(SlotOf("Header"));
    if (!text.empty()) {
        ctx.DrawText(text, Rect{header.x + headerH, header.y,
                                std::max(0.0f, header.w - headerH - 8), headerH},
                     fg, fontSize, Get<int>(SlotOf("FontWeight")), TextAlign::Left);
    }
}

Widget* Expander::HitTest(const Point& p) {
    // Only the header toggles; the body behaves like a normal container.
    if (HeaderBounds().Contains(p)) return this;
    for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
        if (Widget* hit = (*it)->HitTest(p)) return hit;
    }
    return nullptr;
}

void Expander::OnPointerUp(const Point&) { SetExpanded(!expanded_); }

bool Expander::OnKeyDown(int vk) {
    if (vk == 0x20 || vk == 0x0D) { // VK_SPACE / VK_RETURN
        SetExpanded(!expanded_);
        return true;
    }
    return Widget::OnKeyDown(vk);
}


// ---------------------------------------------------------------------------
// ListBox
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Selector
//
// The index is the source of truth and SelectedItem is derived from it. Keeping
// two independent fields would let them disagree -- a classic bug where the
// programmatic path sets one and the click path sets the other.
// ---------------------------------------------------------------------------
int Selector::ClampIndex(int index) const {
    const int count = static_cast<int>(ItemCount());
    if (index < 0) return -1;
    if (index >= count) return count > 0 ? count - 1 : -1;
    return index;
}

RefPtr Selector::SelectedItem() const {
    if (selectedIndex_ < 0) return nullptr;
    return ItemAt(static_cast<size_t>(selectedIndex_));
}

void Selector::SetSelectedIndex(int index) {
    const int clamped = ClampIndex(index);
    if (clamped == selectedIndex_) return;
    selectedIndex_ = clamped;
    // Tell the ViewModel, unless we are already reacting to it. Without the
    // guard, a TwoWay binding would echo: target change -> source change ->
    // target change -> ...
    if (!settingIndex_ && slotSelectedIndex_ >= 0) {
        settingIndex_ = true;
        SetSlotValue(slotSelectedIndex_, Value::Number(clamped), true);
        settingIndex_ = false;
    }
    OnSelectionChanged();
    Invalidate(AffectsRender);
}

void Selector::OnSlotChanged(int slot, const Value& value) {
    if (slot == slotSelectedIndex_) {
        const int wanted = value.type == VType::Number ? static_cast<int>(value.num) : -1;
        if (settingIndex_) return; // came from us; do not bounce back
        const int clamped = ClampIndex(wanted);
        if (clamped != selectedIndex_) {
            selectedIndex_ = clamped;
            OnSelectionChanged();
            Invalidate(AffectsRender);
        }
        return;
    }
    if (slot == slotSelectedItem_) {
        // Resolve the item back to an index so both entry points agree.
        auto item = Get<RefPtr>(slotSelectedItem_);
        int resolved = -1;
        if (item) {
            const size_t count = ItemCount();
            for (size_t i = 0; i < count; ++i) {
                if (ItemAt(i) == item) {
                    resolved = static_cast<int>(i);
                    break;
                }
            }
        }
        if (resolved != selectedIndex_) {
            selectedIndex_ = resolved;
            // Push the index too, so a VM bound to SelectedIndex stays in sync.
            if (slotSelectedIndex_ >= 0) {
                settingIndex_ = true;
                SetSlotValue(slotSelectedIndex_, Value::Number(resolved), true);
                settingIndex_ = false;
            }
            OnSelectionChanged();
            Invalidate(AffectsRender);
        }
    }
}

// How many row widgets a virtualized list keeps for reuse. A viewport holds a few
// dozen rows, so this is roughly "one screen either way": enough to make a scroll
// free, small enough that the pool can never become a second copy of the model.
constexpr std::size_t kRowPoolLimit = 64;

ListBox::ListBox() {
    BindType(TypeRegistry::Instance().Find("wui/ListBox"));
    slotItems_ = SlotOf("ItemsSource");
    slotTemplate_ = SlotOf("ItemTemplate");
    slotSelectedIndex_ = SlotOf("SelectedIndex");
    slotSelectedItem_ = SlotOf("SelectedItem");
    slotRealized_ = SlotOf("RealizedCount");
    slotVirtualized_ = SlotOf("IsVirtualized");
    slotFirstVisible_ = SlotOf("FirstVisibleIndex");
    slotScrollOffset_ = SlotOf("ScrollOffset");
    slotScrollMax_ = SlotOf("ScrollMax");
    slotAutoScroll_ = SlotOf("AutoScroll");
}

ListBox::~ListBox() { UnsubscribeSource(); }

void ListBox::SubscribeSource() {
    auto ref = Get<RefPtr>(slotItems_);
    auto* list = dynamic_cast<ObservableListBase*>(ref.get());
    if (list == list_) return;
    UnsubscribeSource();
    list_ = list;
    listRef_ = ref;
    if (list_) list_->Subscribe(this);
    RebuildItems(text_);
}

void ListBox::UnsubscribeSource() {
    if (list_) list_->Unsubscribe(this);
    list_ = nullptr;
    listRef_.reset();
}

void ListBox::OnSlotChanged(int slot, const Value& value) {
    if (slot == slotItems_) SubscribeSource();
    if (slot == slotAutoScroll_) {
        stickToEnd_ = Get<int>(slotAutoScroll_) == 1;
        if (stickToEnd_) ScrollTo(maxScroll_);
        Invalidate(AffectsRender);
    }
    if (slot == slotTemplate_) RebuildItems(text_);
    // A different row height moves every row, so the window has to be recomputed
    // as well as re-measured.
    if (slot == SlotOf("ItemHeight")) {
        // A row-height change can shrink or grow the content below the reader;
        // if they were at the end, keep them there.
        const bool wasAtEnd = maxScroll_ <= 0 || offset_ >= maxScroll_ - 0.5f;
        stickToEnd_ = slotAutoScroll_ >= 0 && Get<int>(slotAutoScroll_) == 1 && wasAtEnd;
        itemHeight_ = std::max(1.0f, Get<float>(slot));
        ClampScroll();
        UpdateWindow();
        if (virtualized_ && modelCount_ > 0 && wasAtEnd) ScrollTo(maxScroll_);
        Invalidate(AffectsMeasure | AffectsRender);
    }
    // ScrollOffset is the one virtualisation property that is also an input: a
    // ViewModel may scroll the list by setting it. Writing it from inside ScrollTo
    // would otherwise echo straight back here and fight the value we just applied.
    if (slot == slotScrollOffset_ && !writingScrollOffset_) {
        ScrollTo(static_cast<float>(value.num));
    }
    Selector::OnSlotChanged(slot, value);
}

size_t ListBox::ItemCount() const {
    // The MODEL count, not the realized count: a virtualized list reports 10 000
    // items while holding twenty widgets. Reporting the widget count would make
    // selection clamp at the end of the window, so arrowing past the bottom of the
    // viewport would silently stop.
    return modelCount_;
}

RefPtr ListBox::ItemAt(size_t index) const {
    if (!list_ || index >= list_->Count()) return nullptr;
    return list_->ItemAt(index);
}

Widget* ListBox::ItemWidgetAt(size_t i) const {
    // `i` is a MODEL index, not an offset into the realized window: callers ask
    // "row 4 000", and a virtualized list has no widget for it. Returning null is
    // the answer -- see the contract in Controls.h.
    if (i < realizedFirst_) return nullptr;
    const size_t local = i - realizedFirst_;
    return local < itemWidgets_.size() ? itemWidgets_[local].get() : nullptr;
}

void ListBox::OnSelectionChanged() {
    // Keep the visual highlight and any scroll position consistent with the
    // selection: a selection the user cannot see is indistinguishable from no
    // selection at all. On a virtualized list the selected row may not even be
    // realized yet, so this is also what brings it into the window.
    ScrollIntoView(selectedIndex_);
    Invalidate(AffectsRender);
}

bool ListBox::OnKeyDown(int vk) {
    const int count = static_cast<int>(ItemCount());
    if (count == 0) return Widget::OnKeyDown(vk);
    switch (vk) {
    case KeyDown:
        SetSelectedIndex(std::min(selectedIndex_ + 1, count - 1));
        return true;
    case KeyUp:
        SetSelectedIndex(std::max(selectedIndex_ - 1, 0));
        return true;
    case KeyHome:
        SetSelectedIndex(0);
        return true;
    case KeyEnd:
        SetSelectedIndex(count - 1);
        return true;
    case KeyPageDown:
        SetSelectedIndex(PageStep());
        return true;
    case KeyPageUp:
        SetSelectedIndex(std::max(0, selectedIndex_ - PageStep()));
        return true;
    default:
        return Widget::OnKeyDown(vk);
    }
}

int ListBox::PageStep() const {
    // At least 1: a viewport shorter than one row would otherwise make PageDown a
    // no-op, which reads as "the key is broken".
    const float usable = viewportH_ > 0 ? viewportH_ : 0.0f;
    return std::max(1, static_cast<int>(usable / std::max(1.0f, itemHeight_)));
}

void ListBox::OnPointerDown(const Point& local) {
    const Rect viewport = ViewportRect();
    if (virtualized_ && maxScroll_ > 0 && viewport.w > 0 &&
        local.x >= viewport.x + viewport.w - 10.0f && local.x <= viewport.x + viewport.w) {
        // `local` is in content space; convert back to viewport space for the
        // scrollbar, which is fixed to the viewport rather than the rows.
        const float viewY = local.y - offset_;
        const Rect track = ScrollbarTrack();
        const float thumbTop = ScrollbarThumbTop();
        const float thumbH = ScrollbarThumbHeight();
        if (viewY >= thumbTop && viewY <= thumbTop + thumbH) {
            draggingThumb_ = true;
            thumbGrabDelta_ = viewY - thumbTop;
            return;
        }
        const float ratio = std::clamp((viewY - track.y) / std::max(1.0f, track.h), 0.0f, 1.0f);
        ScrollTo(ratio * maxScroll_ - viewportH_ * 0.5f);
        return;
    }
    // Selection happens on press, matching how lists behave everywhere else --
    // press-and-drag-off still leaves the row selected.
    //
    // `local` is already in CONTENT space: Widget::ToLocal adds back every scroll
    // shift between the root and here, and HitTest did the same on the way down.
    // Rows are arranged in that same space, so no further adjustment belongs here
    // -- adding offset_ a second time would offset the click by twice the scroll.
    for (size_t i = 0; i < itemWidgets_.size(); ++i) {
        Widget* item = itemWidgets_[i].get();
        if (item && item->Bounds().Contains(local)) {
            SetSelectedIndex(static_cast<int>(realizedFirst_ + i));
            break;
        }
    }
}

void ListBox::OnPointerMove(const Point& local) {
    Widget::OnPointerMove(local);
    if (!draggingThumb_ || maxScroll_ <= 0) return;
    const Rect track = ScrollbarTrack();
    const float travel = std::max(1.0f, track.h - ScrollbarThumbHeight());
    const float viewY = local.y - offset_;
    const float ratio = std::clamp((viewY - thumbGrabDelta_ - track.y) / travel, 0.0f, 1.0f);
    ScrollTo(ratio * maxScroll_);
}

void ListBox::OnPointerUp(const Point& local) {
    draggingThumb_ = false;
    Widget::OnPointerUp(local);
}

void ListBox::OnListChanged(const ListChange& change) {
    // Stickiness belongs to the control, not the page: while the reader is parked
    // at the end, appended rows must still be the visible last row (toend).
    const bool wasAtEnd = maxScroll_ <= 0 || offset_ >= maxScroll_ - 0.5f;
    stickToEnd_ = slotAutoScroll_ >= 0 && Get<int>(slotAutoScroll_) == 1 && wasAtEnd;
    RebuildItems(text_);
    if (virtualized_ && modelCount_ > 0 && wasAtEnd) ScrollTo(maxScroll_);
    // Reselecting through the model keeps SelectedIndex valid after a removal in
    // front of it; without this the highlight would stay on whatever row now
    // occupies the old index.
    (void)change;
}

void ListBox::RebuildItems(ITextService* text) {
    text_ = text;
    // A template change invalidates the pool; anything else recycles it.
    const std::shared_ptr<DataTemplate> previousTemplate = template_;
    template_ = std::dynamic_pointer_cast<DataTemplate>(Get<RefPtr>(slotTemplate_));
    RecycleRows(previousTemplate == template_);
    realizedFirst_ = 0;
    modelCount_ = list_ ? list_->Count() : 0;
    itemHeight_ = std::max(1.0f, Get<float>(SlotOf("ItemHeight")));
    // The window cannot be computed before there is a viewport; UpdateWindow()
    // falls back to "realize everything" until one is known, which is what keeps
    // a list that has never been laid out (the common case in tests) usable.
    ClampScroll();
    UpdateWindow();
    Invalidate(AffectsMeasure | AffectsRender);
}

WidgetPtr ListBox::TakePooledRow() {
    if (pooled_.empty()) return nullptr;
    WidgetPtr w = std::move(pooled_.back());
    pooled_.pop_back();
    return w;
}

void ListBox::RecycleRows(bool keepForReuse) {
    // The no-template fallback writes the item's text into a slot, so it cannot be
    // re-pointed at another item: only template-built rows are pooled.
    const bool canPool = keepForReuse && template_ && template_->instantiate;
    for (auto& w : itemWidgets_) {
        w->DetachBindings();
        w->SetHovered(false);
        w->SetPressed(false);
        if (canPool && pooled_.size() < kRowPoolLimit) pooled_.push_back(w);
    }
    itemWidgets_.clear();
    ClearChildren();
}

WidgetPtr ListBox::CreateItemWidget(size_t index) {
    RefPtr item = list_ ? list_->ItemAt(index) : nullptr;
    if (WidgetPtr pooled = TakePooledRow()) {
        // Reuse: only the data source moves, so a scroll no longer pays template
        // instantiation once per row per frame.
        pooled->SetDataContext(item);
        pooled->AttachBindings(text_);
        return pooled;
    }
    WidgetPtr w;
    if (template_ && template_->instantiate) w = template_->instantiate();
    if (!w) {
        // No template: show the item itself. A list with no template is still a
        // list, and a blank row would be a hole rather than a fallback.
        auto tb = std::make_shared<TextBlock>();
        tb->BindType(TypeRegistry::Instance().Find("wui/TextBlock"));
        tb->SetSlotValue(tb->SlotOf("Text"), Value::Text(FormatValueText(Value::Ref(item))));
        w = tb;
    }
    w->SetDataContext(item);
    w->AttachBindings(text_);
    return w;
}

void ListBox::SetWindow(size_t first, size_t last) {
    first = std::min(first, modelCount_);
    last = std::min(std::max(last, first), modelCount_);
    // Nothing to do for the overwhelmingly common case: the window did not move.
    if (first == realizedFirst_ && last - first == itemWidgets_.size()) return;

    RecycleRows(true);
    realizedFirst_ = first;
    itemWidgets_.reserve(last - first);
    for (size_t i = first; i < last; ++i) {
        WidgetPtr w = CreateItemWidget(i);
        itemWidgets_.push_back(w);
        AddChild(w);
    }
    PublishState();
    Invalidate(AffectsMeasure | AffectsRender);
}

void ListBox::UpdateWindow() {
    if (!virtualized_) {
        // Not windowed: every row exists. Rebuild items also lands here when the
        // viewport is unknown.
        SetWindow(0, modelCount_);
        return;
    }
    if (modelCount_ == 0) {
        SetWindow(0, 0);
        return;
    }
    constexpr size_t kOverscan = 1;
    const float rowH = std::max(1.0f, itemHeight_);
    const size_t firstVisible = std::min(static_cast<size_t>(offset_ / rowH),
                                         modelCount_ - 1);
    const size_t visible = static_cast<size_t>((viewportH_ > 0 ? viewportH_ : rowH) / rowH) + 1;
    size_t first = firstVisible >= kOverscan ? firstVisible - kOverscan : 0;
    size_t last = std::min(modelCount_, firstVisible + visible + kOverscan);
    SetWindow(first, last);
}

void ListBox::ClampScroll() {
    const float rowH = std::max(1.0f, itemHeight_);
    const float contentH = rowH * static_cast<float>(modelCount_);
    // Before the first Arrange there is no viewport, so there is no valid
    // scroll range. Reporting contentH as the max here allowed an early wheel
    // step to jump past the rows and leave an empty virtual window (white list).
    maxScroll_ = viewportH_ > 0 ? std::max(0.0f, contentH - viewportH_) : 0.0f;
    if (offset_ > maxScroll_) offset_ = maxScroll_;
    if (offset_ < 0) offset_ = 0;
}

void ListBox::SetViewportHeight(float h) {
    // Measure and Arrange can disagree by a few pixels (star rows, borders,
    // round-off). Letting that jitter through made maxScroll_ flap and the
    // layout loop forever. Within the tolerance we keep the SMALLER height: an
    // under-reported viewport only leaves a little slack at the end, while an
    // over-reported one pushes the last row below the clip (masked bottom line).
    const float tolerance = std::max(1.0f, itemHeight_ * 0.5f);
    h = std::max(0.0f, h);
    if (viewportH_ > 0 && std::fabs(h - viewportH_) < tolerance) {
        viewportH_ = std::min(viewportH_, h);
        return;
    }
    viewportH_ = h;
}

void ListBox::PublishState() {
    // Published to whoever binds them. These are diagnostics surfaces for the sample
    // page and the tests: the control is the source of truth for "where is my window
    // and how big is it", so it writes them, not the ViewModel.
    auto publish = [this](int slot, const Value& v) {
        if (slot < 0) return;
        if (RawSlot(slot).Equals(v)) return;
        SetSlotValue(slot, v, true);
    };
    publish(slotRealized_, Value::Number(static_cast<double>(itemWidgets_.size())));
    publish(slotVirtualized_, Value::Bool(virtualized_));
    publish(slotFirstVisible_, Value::Number(static_cast<double>(FirstVisibleIndex())));
    publish(slotScrollMax_, Value::Number(static_cast<double>(maxScroll_)));
    publish(SlotOf("ViewportWidth"), Value::Number(static_cast<double>(ViewportRect().w)));
    // Guarded: this write must not come back as a scroll request (see OnSlotChanged).
    if (slotScrollOffset_ >= 0) {
        const Value v = Value::Number(static_cast<double>(offset_));
        if (!RawSlot(slotScrollOffset_).Equals(v)) {
            writingScrollOffset_ = true;
            SetSlotValue(slotScrollOffset_, v, true);
            writingScrollOffset_ = false;
        }
    }
}

size_t ListBox::FirstVisibleIndex() const {
    if (!virtualized_) return 0;
    const float rowH = std::max(1.0f, itemHeight_);
    const size_t first = static_cast<size_t>(offset_ / rowH);
    return std::min(first, modelCount_);
}

void ListBox::ScrollTo(float offset) {
    // A wheel step can arrive between a data change and the next layout, when
    // ClampScroll's cached range is stale. Refresh it before applying the move.
    ClampScroll();
    const float target = std::min(std::max(0.0f, offset), maxScroll_);
    if (target == offset_) return;
    offset_ = target;
    // Scrolling is how the reader leaves (or returns to) the end, but only in
    // ToEnd mode; a plain list must stay wherever the reader put it.
    if (slotAutoScroll_ >= 0 && Get<int>(slotAutoScroll_) == 1) {
        stickToEnd_ = target >= maxScroll_ - 0.5f;
    }
    UpdateWindow();
    // A transient out-of-range window must never leave the viewport blank.
    if (virtualized_ && modelCount_ > 0 && itemWidgets_.empty()) {
        offset_ = 0;
        ClampScroll();
        SetWindow(0, std::min<size_t>(modelCount_, 1));
    }
    // Report every scroll, not only those that moved the virtual window: a
    // ViewModel's sticky-follow state must detach on a small wheel step too.
    PublishState();
    Invalidate(AffectsRender);
}

void ListBox::ScrollIntoView(int index) {
    if (!virtualized_ || index < 0) return;
    const float rowH = std::max(1.0f, itemHeight_);
    const float top = rowH * static_cast<float>(index);
    const float bottom = top + rowH;
    float target = offset_;
    if (top < offset_) target = top;
    else if (bottom > offset_ + viewportH_) target = bottom - viewportH_;
    ScrollTo(target);
}

bool ListBox::OnPointerWheel(float deltaLines) {
    // Only a windowed list scrolls itself. A non-virtualized one has no viewport of
    // its own (its height is its content), so the wheel belongs to the scroller
    // around it -- bubbling up is what makes a page with a long list scroll.
    if (!virtualized_) return Widget::OnPointerWheel(deltaLines);
    if (maxScroll_ <= 0) return Widget::OnPointerWheel(deltaLines);
    constexpr float kLineHeight = 48.0f;
    ScrollTo(offset_ - deltaLines * kLineHeight);
    return true;
}

Size ListBox::Measure(const Size& available) {
    const float marginH = Get<Thickness>(SlotOf("Margin")).H();
    const float marginV = Get<Thickness>(SlotOf("Margin")).V();
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    itemHeight_ = std::max(1.0f, Get<float>(SlotOf("ItemHeight")));
    if (list_) modelCount_ = list_->Count();

    // A bounded height means "I am the viewport": window the rows. An unbounded
    // one (a ScrollViewer measures its child at 1e6) means "grow to fit": realize
    // everything and let the outer scroller do the scrolling. Deriving this from
    // the constraint rather than from a flag is what keeps existing pages working
    // unchanged -- list inside a ScrollViewer, as every sample is, still shows
    // every row.
    constexpr float kUnbounded = 1.0e6f;
    const float offeredH = std::max(0.0f, available.h - marginV - pad.V());
    const float explicitH = Get<float>(SlotOf("Height"));
    const bool bounded = explicitH > 0 || (available.h > 0 && available.h < kUnbounded * 0.5f);
    const Size inner{std::max(0.0f, available.w - marginH - pad.H()),
                     bounded ? offeredH : available.h};

    if (bounded) {
        // The viewport is what the parent offered, so there is no need to measure
        // an unknowable number of rows: measure the representative rows that are
        // realized (the window is refreshed from the new viewport right after).
        SetViewportHeight(explicitH > 0 ? explicitH : offeredH);
        virtualized_ = true;
        ClampScroll();
        if (stickToEnd_) offset_ = maxScroll_;
        UpdateWindow();
    } else {
        viewportH_ = 0;
        const bool wasVirtualized = virtualized_;
        virtualized_ = false;
        if (wasVirtualized) UpdateWindow();
    }

    float maxW = 0;
    for (auto& w : itemWidgets_) maxW = std::max(maxW, w->MeasureCached(inner).w);
    if (virtualized_) {
        // Windowed: the height the parent offered IS the viewport, and the width is
        // the offered width rather than the widest realized row. Measuring only what
        // is realized would otherwise make the list's width (and therefore every
        // row's) jump as different rows scroll through the window.
        const float h = explicitH > 0 ? explicitH : offeredH;
        const float w = inner.w > 0 ? inner.w : maxW;
        desired_ = Size{std::max(200.0f, w + marginH + pad.H()), h + marginV + pad.V()};
    } else {
        // Not windowed: report the honest content height (every row's height), not
        // just the rows that happen to exist. The rows do all exist here, but saying
        // "rowHeight * modelCount" is the same statement without depending on the
        // window having been refreshed first.
        const float h = itemHeight_ * static_cast<float>(modelCount_);
        desired_ = Size{std::max(200.0f, maxW + marginH + pad.H()), h + marginV + pad.V()};
    }
    ApplySizeConstraints();
    if (virtualized_) {
        // The viewport is the CONTENT box, so an explicit Height still leaves room
        // for margin and padding; reading it back from desired_ keeps the two in step
        // when ApplySizeConstraints clamped the height.
        SetViewportHeight(std::max(0.0f, desired_.h - marginV - pad.V()));
        ClampScroll();
        if (stickToEnd_) offset_ = maxScroll_;
        UpdateWindow();
    }
    PublishState();
    return desired_;
}

void ListBox::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    // An explicit Height declares the VIEWPORT. A parent is free to hand a taller
    // slot (a Grid star row, the last child of a Page, a host that fills the
    // window), and honouring that instead would silently turn Height="300" into
    // "300 requested, as tall as you like" -- the window would then hold twice the
    // rows and MaxScroll would be wrong by the difference. ScrollViewer already
    // does exactly this, for the same reason.
    if (virtualized_ && desired_.h > 0 && desired_.h < bounds_.h) bounds_.h = desired_.h;
    const Rect content = ViewportRect();
    SetViewportHeight(content.h);
    ClampScroll();
    if (stickToEnd_) offset_ = maxScroll_;
    // Refresh before arranging: the viewport height is only known now, so a list
    // whose first layout happens here must still get the right rows.
    UpdateWindow();
    const float rowH = std::max(1.0f, itemHeight_);
    for (size_t i = 0; i < itemWidgets_.size(); ++i) {
        // Rows are laid out in unscrolled coordinates; paint and hit testing move
        // them by offset_, the same split ScrollViewer uses.
        const float y = content.y + rowH * static_cast<float>(realizedFirst_ + i);
        itemWidgets_[i]->ArrangeCached(Rect{content.x, y, content.w, rowH});
    }
    PublishState();
}

Rect ListBox::ViewportRect() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    return Rect{bounds_.x + margin.l + pad.l, bounds_.y + margin.t + pad.t,
                std::max(0.0f, bounds_.w - margin.H() - pad.H()),
                std::max(0.0f, bounds_.h - margin.V() - pad.V())};
}

Rect ListBox::ScrollbarTrack() const {
    constexpr float kBarW = 6.0f;
    constexpr float kBarInset = 2.0f;
    const Rect viewport = ViewportRect();
    return Rect{viewport.x + viewport.w - kBarW - kBarInset,
                viewport.y + kBarInset, kBarW,
                std::max(0.0f, viewport.h - kBarInset * 2)};
}

float ListBox::ScrollbarThumbHeight() const {
    const Rect track = ScrollbarTrack();
    const float contentH = viewportH_ + maxScroll_;
    if (contentH <= 0) return track.h;
    return std::max(24.0f, track.h * viewportH_ / contentH);
}

float ListBox::ScrollbarThumbTop() const {
    const Rect track = ScrollbarTrack();
    const float travel = std::max(0.0f, track.h - ScrollbarThumbHeight());
    const float t = maxScroll_ > 0 ? std::clamp(offset_ / maxScroll_, 0.0f, 1.0f) : 0.0f;
    return track.y + travel * t;
}

void ListBox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_, bg);
    const Rect viewport = ViewportRect();
    // Selection highlight is painted in PaintChildrenAt, AFTER the rows. A
    // template is free to give each row an opaque Background (the Earthvo voice
    // list does), and a highlight underneath that background is invisible --
    // which reads as a selection that never happened.

    // A virtualised list scrolls inside its own viewport. Without a visible
    // thumb the reader cannot tell where they are when captions exceed a screen.
    if (virtualized_ && maxScroll_ > 0 && viewport.w > 0 && viewport.h > 0) {
        const Rect track = ScrollbarTrack();
        const Color trackColor = ResolveColor(Color{0, 0, 0, 1, Token::CardBorder}, palette);
        ctx.FillRoundRect(track, track.w * 0.5f,
                          Color{trackColor.r, trackColor.g, trackColor.b, 0.35f});
        const Color thumbColor = ResolveColor(Color{0, 0, 0, 1, Token::TextSecondary}, palette);
        ctx.FillRoundRect(Rect{track.x, ScrollbarThumbTop(), track.w, ScrollbarThumbHeight()},
                          track.w * 0.5f,
                          Color{thumbColor.r, thumbColor.g, thumbColor.b, 0.55f});
    }

    // Rows are drawn by PaintChildrenAt (below), so that the scroll shift is
    // applied once to the whole window and the clip is installed in one place.
}

void ListBox::PaintChildrenAt(PaintCtx& ctx, const ThemePalette& palette, const Point& shift) {
    const Rect viewport = ViewportRect();
    if (viewport.w <= 0 || viewport.h <= 0) return;
    const Point childShift = maxScroll_ > 0 ? Point{shift.x, shift.y - offset_} : shift;
    const bool clipped = maxScroll_ > 0;
    if (clipped) ctx.PushClip(viewport);
    Widget::PaintChildrenAt(ctx, palette, childShift);

    if (selectedIndex_ >= 0) {
        const int local = selectedIndex_ - static_cast<int>(realizedFirst_);
        if (local >= 0 && static_cast<size_t>(local) < itemWidgets_.size()) {
            const Rect row = itemWidgets_[static_cast<size_t>(local)]->Bounds();
            const Rect painted{row.x + childShift.x, row.y + childShift.y, row.w, row.h};
            const Color accent = ResolveColor(palette.colors[static_cast<int>(Token::Accent)],
                                              palette);
            ctx.FillRoundRect(painted, 6.0f,
                              Color{accent.r, accent.g, accent.b, 0.18f});
            ctx.StrokeRect(painted.Deflate(Thickness{0.75f, 0.75f, 0.75f, 0.75f}),
                           accent, 1.5f, 6.0f);
            ctx.FillRect(Rect{painted.x, painted.y + 4.0f, 3.0f,
                              std::max(0.0f, painted.h - 8.0f)}, accent);
        }
    }
    if (clipped) ctx.PopClip();
}

Widget* ListBox::HitTest(const Point& p) {
    const Rect viewport = ViewportRect();
    if (!viewport.Contains(p)) return nullptr;

    // Claim every point inside the viewport. Rows are drawn by this control and
    // their selection is handled HERE, not by the template widgets. Returning a
    // TextBlock/Border from the template made the host dispatch WM_LBUTTONDOWN to
    // that leaf, so OnPointerDown never reached the ListBox and a row needed
    // several clicks (only gaps between rows worked). Interactive controls inside
    // a row are not supported; a ListBox selection is a property of the row.
    return this;
}


// ---------------------------------------------------------------------------
// VariableList
// ---------------------------------------------------------------------------

VariableList::VariableList() {
    BindType(TypeRegistry::Instance().Find("wui/VariableList"));
    slotItems_ = SlotOf("ItemsSource");
    slotTemplate_ = SlotOf("ItemTemplate");
    slotSelectedIndex_ = SlotOf("SelectedIndex");
    slotSelectedItem_ = SlotOf("SelectedItem");
}

VariableList::~VariableList() { UnsubscribeSource(); }

void VariableList::SubscribeSource() {
    auto ref = Get<RefPtr>(slotItems_);
    auto* list = dynamic_cast<ObservableListBase*>(ref.get());
    if (list == list_) return;
    UnsubscribeSource();
    list_ = list;
    listRef_ = ref;
    if (list_) list_->Subscribe(this);
    RebuildRows();
}

void VariableList::UnsubscribeSource() {
    if (list_) list_->Unsubscribe(this);
    list_ = nullptr;
    listRef_.reset();
}

void VariableList::OnSlotChanged(int slot, const Value& value) {
    if (slot == slotItems_) SubscribeSource();
    if (slot == slotTemplate_ || slot == SlotOf("ItemHeight")) RebuildRows();
    Selector::OnSlotChanged(slot, value);
}

void VariableList::OnListChanged(const ListChange&) {
    // The offsets are a prefix sum over the model, so ANY change invalidates them.
    // Rebuilding is linear in the model size, but it replaces what would otherwise
    // be a per-scroll linear scan -- and an insert can shift every row below it.
    RebuildRows();
}

RefPtr VariableList::ItemAt(size_t index) const {
    if (!list_ || index >= list_->Count()) return nullptr;
    return list_->ItemAt(index);
}

float VariableList::HeightOf(size_t index) const {
    // The model answers, through an optional RowHeight property. Measuring the
    // template instead would require measuring the whole model, which is exactly
    // what virtualisation exists to avoid.
    if (RefPtr item = list_ ? list_->ItemAt(index) : nullptr) {
        if (PropertyTable* table = item->GetPropertyTable()) {
            if (const auto* entry = table->Find("RowHeight")) {
                Value value;
                double height = 0;
                if (entry->source->Read(value) && ValueCodec<double>::From(value, height) &&
                    height > 0) {
                    return static_cast<float>(height);
                }
            }
        }
    }
    return itemHeight_;
}

float VariableList::RowExtents::ItemExtent(size_t index) const {
    return owner ? owner->HeightOf(index) : 1.0f;
}

float VariableList::RowTop(size_t index) const { return virt_.OffsetOf(index); }

void VariableList::RebuildOffsets() {
    RowExtents extents;
    extents.owner = this;
    virt_.Reset(modelCount_, extents, itemHeight_);
}

void VariableList::RebuildRows() {
    // Pooled rows belong to the template that created them, so a template change
    // invalidates the pool; anything else recycles it.
    const std::shared_ptr<DataTemplate> previousTemplate = template_;
    template_ = std::dynamic_pointer_cast<DataTemplate>(Get<RefPtr>(slotTemplate_));
    RecycleRows(previousTemplate == template_);
    realizedFirst_ = 0;
    modelCount_ = list_ ? list_->Count() : 0;
    itemHeight_ = std::max(1.0f, Get<float>(SlotOf("ItemHeight")));
    RebuildOffsets();
    ClampScroll();
    UpdateWindow();
    Invalidate(AffectsMeasure | AffectsRender);
}

WidgetPtr VariableList::TakePooledRow() {
    if (pooled_.empty()) return nullptr;
    WidgetPtr w = std::move(pooled_.back());
    pooled_.pop_back();
    return w;
}

void VariableList::RecycleRows(bool keepForReuse) {
    // A row built by the no-template fallback carries its text in a slot rather than
    // in a binding, so it cannot be re-pointed at another item: only template-built
    // rows are pooled.
    const bool canPool = keepForReuse && template_ && template_->instantiate;
    for (auto& w : itemWidgets_) {
        w->DetachBindings();
        w->SetHovered(false);
        w->SetPressed(false);
        if (canPool && pooled_.size() < kRowPoolLimit) pooled_.push_back(w);
    }
    itemWidgets_.clear();
    ClearChildren();
}

void VariableList::SetWindow(size_t first, size_t last) {
    first = std::min(first, modelCount_);
    last = std::min(std::max(last, first), modelCount_);
    // Nothing to do for the overwhelmingly common case: the window did not move.
    if (first == realizedFirst_ && last - first == itemWidgets_.size()) return;
    RecycleRows(true);
    realizedFirst_ = first;
    itemWidgets_.reserve(last - first);
    for (size_t i = first; i < last; ++i) {
        WidgetPtr w = CreateRowWidget(i);
        itemWidgets_.push_back(w);
        AddChild(w);
    }
    Invalidate(AffectsMeasure | AffectsRender);
}

WidgetPtr VariableList::CreateRowWidget(size_t index) {
    RefPtr item = list_ ? list_->ItemAt(index) : nullptr;
    if (WidgetPtr pooled = TakePooledRow()) {
        // Reuse: the subtree, its slots and its bindings already exist, so only the
        // data source moves. This is what keeps a scroll from paying template
        // instantiation once per row per frame.
        pooled->SetDataContext(item);
        pooled->AttachBindings(text_);
        return pooled;
    }
    WidgetPtr w;
    if (template_ && template_->instantiate) w = template_->instantiate();
    if (!w) {
        auto tb = std::make_shared<TextBlock>();
        tb->BindType(TypeRegistry::Instance().Find("wui/TextBlock"));
        tb->SetSlotValue(tb->SlotOf("Text"), Value::Text(FormatValueText(Value::Ref(item))));
        w = tb;
    }
    w->SetDataContext(item);
    w->AttachBindings(text_);
    return w;
}

void VariableList::UpdateWindow() {
    if (!virtualized_) {
        // Not windowed: the list's height is its content, so every row exists.
        SetWindow(0, modelCount_);
        return;
    }
    if (modelCount_ == 0) {
        SetWindow(0, 0);
        return;
    }
    if (virt_.Count() != modelCount_) return;

    // One row of overscan on both sides: a scroll of a few pixels must not throw away
    // and immediately re-create the row that is about to come back into view. The
    // binary search inside Compute is what a variable pitch buys -- row 4 000 is found
    // in ~12 comparisons instead of 4 000 additions.
    const ItemWindow window =
        virt_.Compute(offset_, viewportH_ > 0 ? viewportH_ : itemHeight_, itemHeight_);
    SetWindow(window.first, window.last);
}

void VariableList::ClampScroll() {
    maxScroll_ = virt_.MaxOffset(viewportH_);
    offset_ = virt_.ClampOffset(offset_, viewportH_);
}

Rect VariableList::ViewportRect() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    return Rect{bounds_.x + margin.l + pad.l, bounds_.y + margin.t + pad.t,
                std::max(0.0f, bounds_.w - margin.H() - pad.H()),
                std::max(0.0f, bounds_.h - margin.V() - pad.V())};
}

Size VariableList::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    itemHeight_ = std::max(1.0f, Get<float>(SlotOf("ItemHeight")));
    if (list_) modelCount_ = list_->Count();
    if (virt_.Count() != modelCount_) RebuildOffsets();

    constexpr float kUnbounded = 1.0e6f;
    const float offeredH = std::max(0.0f, available.h - margin.V() - pad.V());
    const float explicitH = Get<float>(SlotOf("Height"));
    const bool bounded = explicitH > 0 || (available.h > 0 && available.h < kUnbounded * 0.5f);
    const Size inner{std::max(0.0f, available.w - margin.H() - pad.H()),
                     bounded ? offeredH : available.h};

    virtualized_ = bounded;
    if (bounded) {
        // The viewport is what the parent offered; the realized rows are then
        // measured only to answer "how wide is the content".
        viewportH_ = explicitH > 0 ? explicitH : offeredH;
    } else {
        viewportH_ = 0;
    }
    ClampScroll();
    UpdateWindow();

    float maxW = 0;
    for (auto& w : itemWidgets_) maxW = std::max(maxW, w->MeasureCached(inner).w);
    if (virtualized_) {
        const float h = explicitH > 0 ? explicitH : offeredH;
        const float w = inner.w > 0 ? inner.w : maxW;
        desired_ = Size{std::max(120.0f, w + margin.H() + pad.H()), h + margin.V() + pad.V()};
    } else {
        const float contentH = virt_.ContentExtent();
        desired_ = Size{std::max(120.0f, maxW + margin.H() + pad.H()),
                        contentH + margin.V() + pad.V()};
    }
    ApplySizeConstraints();
    if (virtualized_) {
        viewportH_ = std::max(0.0f, desired_.h - margin.V() - pad.V());
        ClampScroll();
        UpdateWindow();
    }
    return desired_;
}

void VariableList::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    // An explicit Height declares the viewport; a parent offering a taller slot
    // must not silently turn it into "as tall as you like" (see ListBox::Arrange).
    if (virtualized_ && desired_.h > 0 && desired_.h < bounds_.h) bounds_.h = desired_.h;
    const Rect content = ViewportRect();
    viewportH_ = content.h;
    ClampScroll();
    UpdateWindow();
    for (size_t i = 0; i < itemWidgets_.size(); ++i) {
        const size_t model = realizedFirst_ + i;
        // Rows are laid out in unscrolled coordinates; paint and hit testing move
        // them by offset_, the same split ScrollViewer and ListBox use.
        itemWidgets_[i]->ArrangeCached(Rect{content.x, content.y + RowTop(model), content.w,
                                      std::max(1.0f, HeightOf(model))});
    }
}

void VariableList::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const int bgSlot = SlotOf("Background");
    if (bgSlot >= 0) {
        const Color bg = ResolveColor(Get<Color>(bgSlot), palette);
        if (bg.a > 0) ctx.FillRect(bounds_, bg);
    }
    // The scrollbar is painted in PaintChildrenAt, AFTER the rows: a row template is
    // free to fill its own background, and a thumb drawn underneath an opaque row is
    // simply not there.
}

Rect VariableList::ScrollbarTrack() const {
    constexpr float kBarW = 6.0f;
    constexpr float kBarInset = 2.0f;
    const Rect viewport = ViewportRect();
    return Rect{viewport.x + viewport.w - kBarW - kBarInset, viewport.y + kBarInset, kBarW,
                std::max(0.0f, viewport.h - kBarInset * 2)};
}

float VariableList::ScrollbarThumbHeight() const {
    const Rect track = ScrollbarTrack();
    const float contentH = viewportH_ + maxScroll_;
    if (contentH <= 0) return track.h;
    return std::max(24.0f, track.h * viewportH_ / contentH);
}

float VariableList::ScrollbarThumbTop() const {
    const Rect track = ScrollbarTrack();
    const float travel = std::max(0.0f, track.h - ScrollbarThumbHeight());
    const float t = maxScroll_ > 0 ? std::clamp(offset_ / maxScroll_, 0.0f, 1.0f) : 0.0f;
    return track.y + travel * t;
}

void VariableList::PaintChildrenAt(PaintCtx& ctx, const ThemePalette& palette,
                                   const Point& shift) {
    const Rect viewport = ViewportRect();
    if (viewport.w <= 0 || viewport.h <= 0) return;
    const bool clipped = maxScroll_ > 0;
    const Point childShift = clipped ? Point{shift.x, shift.y - offset_} : shift;
    if (clipped) ctx.PushClip(viewport);
    Widget::PaintChildrenAt(ctx, palette, childShift);

    if (selectedIndex_ >= 0) {
        const int local = selectedIndex_ - static_cast<int>(realizedFirst_);
        if (local >= 0 && static_cast<size_t>(local) < itemWidgets_.size()) {
            const Rect row = itemWidgets_[static_cast<size_t>(local)]->Bounds();
            const Rect painted{row.x + childShift.x, row.y + childShift.y, row.w, row.h};
            const Color accent =
                ResolveColor(palette.colors[static_cast<int>(Token::Accent)], palette);
            ctx.FillRoundRect(painted, 6.0f, Color{accent.r, accent.g, accent.b, 0.18f});
            ctx.StrokeRect(painted.Deflate(Thickness{0.75f, 0.75f, 0.75f, 0.75f}), accent, 1.5f,
                           6.0f);
            ctx.FillRect(Rect{painted.x, painted.y + 4.0f, 3.0f,
                              std::max(0.0f, painted.h - 8.0f)},
                         accent);
        }
    }
    // Scrollbar last, so an opaque row background cannot hide it (see OnPaint).
    if (virtualized_ && maxScroll_ > 0 && viewport.w > 0 && viewport.h > 0) {
        const Rect track = ScrollbarTrack();
        const Color trackColor = ResolveColor(Color{0, 0, 0, 1, Token::CardBorder}, palette);
        ctx.FillRoundRect(track, track.w * 0.5f,
                          Color{trackColor.r, trackColor.g, trackColor.b, 0.35f});
        const Color thumbColor = ResolveColor(Color{0, 0, 0, 1, Token::TextSecondary}, palette);
        ctx.FillRoundRect(Rect{track.x, ScrollbarThumbTop(), track.w, ScrollbarThumbHeight()},
                          track.w * 0.5f,
                          Color{thumbColor.r, thumbColor.g, thumbColor.b, 0.55f});
    }
    if (clipped) ctx.PopClip();
}

Widget* VariableList::HitTest(const Point& p) {
    if (!IsVisible()) return nullptr;
    // Claim the whole viewport, exactly like ListBox: rows are drawn by this
    // control and their selection is handled here, so a click must not be
    // dispatched to a template leaf that knows nothing about selection.
    return ViewportRect().Contains(p) ? this : nullptr;
}

bool VariableList::OnPointerWheel(float deltaLines) {
    if (!virtualized_ || maxScroll_ <= 0) return Widget::OnPointerWheel(deltaLines);
    constexpr float kLineHeight = 48.0f;
    ScrollTo(offset_ - deltaLines * kLineHeight);
    return true;
}

void VariableList::OnPointerDown(const Point& local) {
    const Rect viewport = ViewportRect();
    const float y = local.y - viewport.y;
    if (y < 0) return;
    // Rows are arranged unscrolled, and ToLocal already added the scroll back, so
    // the comparison is against content-space y directly. Adding offset_ again
    // would select the row a whole screen away from the click.
    const size_t index = virt_.IndexAt(y);
    if (index >= modelCount_) return;
    SetSelectedIndex(static_cast<int>(index));
}

void VariableList::OnSelectionChanged() {
    ScrollIntoView(selectedIndex_);
    Invalidate(AffectsRender);
}

bool VariableList::OnKeyDown(int vk) {
    const int count = static_cast<int>(ItemCount());
    if (count == 0) return Widget::OnKeyDown(vk);
    const int page = std::max(1, static_cast<int>(viewportH_ / std::max(1.0f, itemHeight_)));
    switch (vk) {
    case KeyDown:
        SetSelectedIndex(std::min(selectedIndex_ + 1, count - 1));
        return true;
    case KeyUp:
        SetSelectedIndex(std::max(selectedIndex_ - 1, 0));
        return true;
    case KeyHome:
        SetSelectedIndex(0);
        return true;
    case KeyEnd:
        SetSelectedIndex(count - 1);
        return true;
    case KeyPageDown:
        SetSelectedIndex(std::min(selectedIndex_ + page, count - 1));
        return true;
    case KeyPageUp:
        SetSelectedIndex(std::max(selectedIndex_ - page, 0));
        return true;
    default:
        return Widget::OnKeyDown(vk);
    }
}

void VariableList::ScrollTo(float offset) {
    ClampScroll();
    const float target = std::clamp(offset, 0.0f, maxScroll_);
    if (target == offset_) return;
    offset_ = target;
    UpdateWindow();
    Invalidate(AffectsRender);
}

void VariableList::ScrollIntoView(int index) {
    if (!virtualized_ || index < 0 || static_cast<size_t>(index) >= modelCount_) return;
    const float top = RowTop(static_cast<size_t>(index));
    const float bottom = RowTop(static_cast<size_t>(index) + 1);
    float target = offset_;
    if (top < offset_) target = top;
    else if (bottom > offset_ + viewportH_) target = bottom - viewportH_;
    ScrollTo(target);
}

// ---------------------------------------------------------------------------
// TreeView
//
// A tree is a list of the nodes that happen to be visible. The flattened row
// vector is rebuilt on layout, so an IsExpanded change made by a command is
// picked up on the next paint without the control having to observe every node.
// ---------------------------------------------------------------------------
TreeNode::TreeNode(std::wstring title) {
    Title.Set(std::move(title));
    Make("Title", Title);
    Make("IconKey", IconKey);
    Make("IsExpanded", IsExpanded);
    Make("CheckState", CheckState);
}

namespace {

// A parent is indeterminate when its children disagree. CheckState is model
// state, so this runs after a toggle rather than inside the painter.
void RefreshTreeNodeChecks(const std::shared_ptr<TreeNode>& node) {
    if (!node) return;
    const auto& children = node->Nodes();
    if (children.empty()) return;
    int checked = 0;
    int indeterminate = 0;
    for (const auto& child : children) {
        RefreshTreeNodeChecks(child);
        const int state = child->CheckState.Get();
        if (state == 1) ++checked;
        else if (state == 2) ++indeterminate;
    }
    int next = 0;
    if (indeterminate > 0 || (checked > 0 && checked < static_cast<int>(children.size())))
        next = 2;
    else if (checked == static_cast<int>(children.size()))
        next = 1;
    if (node->CheckState.Get() != next) node->CheckState.Set(next);
}

float TreeCheckX(const Rect& view, float indent, int depth) {
    return view.x + indent * static_cast<float>(depth) + 28.0f;
}

void PaintTreeCheckBox(PaintCtx& ctx, const Rect& box, int state, const Color& stroke,
                       const Color& accent) {
    ctx.StrokeRect(box, stroke, 1.0f, 2.0f);
    if (state == 1) {
        ctx.DrawLine(Point{box.x + 3.0f, box.y + 6.0f},
                     Point{box.x + 5.0f, box.y + 9.0f}, accent, 1.5f);
        ctx.DrawLine(Point{box.x + 5.0f, box.y + 9.0f},
                     Point{box.x + 10.0f, box.y + 2.0f}, accent, 1.5f);
    } else if (state == 2) {
        ctx.DrawLine(Point{box.x + 3.0f, box.y + 6.0f},
                     Point{box.x + 9.0f, box.y + 6.0f}, accent, 1.5f);
    }
}

} // namespace

void TreeNode::Add(std::shared_ptr<TreeNode> child) {
    if (child) children_.push_back(std::move(child));
}

void TreeNode::SetCell(size_t column, std::wstring text) {
    if (column == 0) {
        Title.Set(std::move(text));
        return;
    }
    const size_t index = column - 1;
    if (index >= cells_.size()) cells_.resize(index + 1);
    cells_[index] = std::move(text);
}

std::wstring TreeNode::TreeCell(size_t column) const {
    if (column == 0) return Title.Get();
    const size_t index = column - 1;
    return index < cells_.size() ? cells_[index] : std::wstring{};
}

std::vector<std::shared_ptr<ITreeItem>> TreeNode::TreeChildren() const {
    std::vector<std::shared_ptr<ITreeItem>> out;
    out.reserve(children_.size());
    for (const auto& child : children_) out.push_back(child);
    return out;
}

TreeView::TreeView() {
    BindType(TypeRegistry::Instance().Find("wui/TreeView"));
    slotItems_ = SlotOf("ItemsSource");
    slotSelected_ = SlotOf("SelectedItem");
    slotOffset_ = SlotOf("ScrollOffset");
    slotIconKey_ = SlotOf("IconKey");
    slotCheckBoxes_ = SlotOf("ShowCheckBoxes");
}

TreeView::~TreeView() { UnsubscribeSource(); }

void TreeView::SubscribeSource() {
    auto ref = Get<RefPtr>(slotItems_);
    auto* list = dynamic_cast<ObservableListBase*>(ref.get());
    if (list == list_) return;
    UnsubscribeSource();
    list_ = list;
    listRef_ = ref;
    if (list_) list_->Subscribe(this);
    Rebuild();
}

void TreeView::UnsubscribeSource() {
    if (list_) list_->Unsubscribe(this);
    list_ = nullptr;
    listRef_.reset();
}

void TreeView::OnListChanged(const ListChange&) { Rebuild(); }

void TreeView::OnSlotChanged(int slot, const Value& value) {
    if (slot == slotItems_) {
        SubscribeSource();
        return;
    }
    if (slot == slotSelected_ && !writingSelection_) {
        SetSelectedItem(Get<RefPtr>(slot));
        return;
    }
    if (slot == slotOffset_ && !writingOffset_) {
        ScrollTo(static_cast<float>(value.num));
        return;
    }
    if (slot == slotIconKey_) {
        iconCache_.clear(); // the default may be re-bound to a different path
        Invalidate(AffectsRender);
    }
    if (slot == slotCheckBoxes_ ||
        slot == SlotOf("ItemHeight") || slot == SlotOf("Indent")) {
        Invalidate(AffectsMeasure | AffectsRender);
    }
}

void TreeView::Flatten(const RefPtr& ref, int depth, size_t parent) {
    // Both limits are defensive: a cyclic model must produce a diagnostic-worthy
    // finite tree, not an infinite loop on the next layout pass.
    if (!ref || depth > 64 || rows_.size() >= 4096) return;
    auto* item = dynamic_cast<ITreeItem*>(ref.get());
    if (!item) return;
    auto children = item->TreeChildren();
    SortChildren(children);
    const size_t index = rows_.size();
    rows_.push_back(Row{ref, depth, parent, !children.empty()});
    if (!item->TreeExpanded()) return;
    for (auto& child : children) {
        RefPtr childRef = std::dynamic_pointer_cast<RefObject>(child);
        if (childRef) Flatten(childRef, depth + 1, index);
    }
}

void TreeView::Rebuild() {
    rows_.clear();
    modelCount_ = list_ ? list_->Count() : 0;
    std::vector<std::shared_ptr<ITreeItem>> roots;
    roots.reserve(modelCount_);
    for (size_t i = 0; i < modelCount_; ++i) {
        if (auto* item = dynamic_cast<ITreeItem*>(list_->ItemAt(i).get()))
            roots.push_back(std::dynamic_pointer_cast<ITreeItem>(list_->ItemAt(i)));
    }
    SortChildren(roots); // TreeDataGrid may reorder top-level rows too
    for (const auto& item : roots) {
        if (RefPtr ref = std::dynamic_pointer_cast<RefObject>(item))
            Flatten(ref, 0, size_t(-1));
    }

    // A collapsed branch takes its selection off screen, but does not change
    // WHAT is selected: the selection comes back when the branch is reopened.
    selectedRow_ = size_t(-1);
    if (selected_) {
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].item == selected_) {
                selectedRow_ = i;
                break;
            }
        }
    }
    ClampScroll();
    // Recorded so the measure cache can tell whether a node was expanded or collapsed
    // behind this control's back (see LayoutCacheUsable).
    flattenedAt_ = TreeNode::ExpansionEpoch;
    Invalidate(AffectsMeasure | AffectsRender);
}

void TreeView::ClampScroll() {
    const float contentH = itemHeight_ * static_cast<float>(rows_.size());
    maxScroll_ = std::max(0.0f, contentH - viewportH_);
    offset_ = std::clamp(offset_, 0.0f, maxScroll_);
}

std::wstring TreeView::IconKeyFor(const RefPtr& item) const {
    auto* treeItem = dynamic_cast<ITreeItem*>(item.get());
    if (!treeItem) return {};
    // A node's own icon wins; the tree-level IconKey is the fallback for models
    // whose nodes do not carry one.
    const std::wstring own = treeItem->TreeIconKey();
    return !own.empty() ? own
                        : (slotIconKey_ >= 0 ? Get<std::wstring>(slotIconKey_) : std::wstring{});
}

const Bitmap* TreeView::IconBitmap(const std::wstring& key) {
    if (key.empty()) return nullptr;
    const std::string narrow = WideToUtf8(key);
    if (const auto it = iconCache_.find(narrow); it != iconCache_.end()) return it->second.get();
    IImageService* service = ImageService();
    if (!service) return nullptr; // a service installed later can still decode this path
    auto bitmap = service->Load(narrow);
    return iconCache_.emplace(narrow, std::move(bitmap)).first->second.get();
}

Rect TreeView::ViewportRect() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    return Rect{bounds_.x + margin.l + pad.l, bounds_.y + margin.t + pad.t,
                std::max(0.0f, bounds_.w - margin.H() - pad.H()),
                std::max(0.0f, bounds_.h - margin.V() - pad.V())};
}

void TreeView::PublishState() {
    if (slotOffset_ < 0) return;
    const Value v = Value::Number(static_cast<double>(offset_));
    if (RawSlot(slotOffset_).Equals(v)) return;
    writingOffset_ = true;
    SetSlotValue(slotOffset_, v, true);
    writingOffset_ = false;
}

void TreeView::ScrollTo(float offset) {
    const float target = std::clamp(offset, 0.0f, maxScroll_);
    if (target == offset_) return;
    offset_ = target;
    PublishState();
    Invalidate(AffectsRender);
}

void TreeView::SelectRow(size_t row) {
    if (row >= rows_.size()) return;
    selectedRow_ = row;
    const RefPtr item = rows_[row].item;
    if (item != selected_) {
        selected_ = item;
        if (!writingSelection_ && slotSelected_ >= 0) {
            writingSelection_ = true;
            SetSlotValue(slotSelected_, Value::Ref(selected_), true);
            writingSelection_ = false;
        }
    }
    const float top = itemHeight_ * static_cast<float>(row);
    const float bottom = top + itemHeight_;
    if (top < offset_) ScrollTo(top);
    else if (bottom > offset_ + viewportH_) ScrollTo(bottom - viewportH_);
    Invalidate(AffectsRender);
}

void TreeView::SetSelectedItem(const RefPtr& item) {
    if (item == selected_) return;
    selected_ = item;
    selectedRow_ = size_t(-1);
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].item == item) {
            selectedRow_ = i;
            break;
        }
    }
    if (!writingSelection_ && slotSelected_ >= 0) {
        writingSelection_ = true;
        SetSlotValue(slotSelected_, Value::Ref(selected_), true);
        writingSelection_ = false;
    }
    Invalidate(AffectsRender);
}

void TreeView::SetAllExpanded(bool expanded) {
    std::vector<RefPtr> stack;
    if (list_) {
        for (size_t i = 0; i < modelCount_; ++i) stack.push_back(list_->ItemAt(i));
    }
    while (!stack.empty()) {
        const RefPtr ref = stack.back();
        stack.pop_back();
        auto* item = dynamic_cast<ITreeItem*>(ref.get());
        if (!item) continue;
        item->SetTreeExpanded(expanded);
        for (auto& child : item->TreeChildren()) {
            if (RefPtr childRef = std::dynamic_pointer_cast<RefObject>(child)) stack.push_back(childRef);
        }
    }
    Rebuild();
}

Size TreeView::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    itemHeight_ = std::max(1.0f, Get<float>(SlotOf("ItemHeight")));
    indent_ = std::max(0.0f, Get<float>(SlotOf("Indent")));
    // Rebuilt here rather than only on list changes: IsExpanded is a property of
    // the NODE, and a command may have flipped it since the last layout.
    if (list_) Rebuild();

    constexpr float kUnbounded = 1.0e6f;
    const float explicitH = Get<float>(SlotOf("Height"));
    const float contentH = itemHeight_ * static_cast<float>(rows_.size());
    const float offeredH = std::max(0.0f, available.h - margin.V() - pad.V());
    bounded_ = explicitH > 0 || (available.h > 0 && available.h < kUnbounded * 0.5f);

    if (bounded_) {
        viewportH_ = explicitH > 0 ? explicitH : offeredH;
        ClampScroll();
        desired_ = Size{std::max(200.0f, available.w), viewportH_ + margin.V() + pad.V()};
    } else {
        viewportH_ = contentH;
        offset_ = 0;
        maxScroll_ = 0;
        desired_ = Size{std::max(200.0f, available.w), contentH + margin.V() + pad.V()};
    }
    ApplySizeConstraints();
    if (bounded_) {
        viewportH_ = std::max(0.0f, desired_.h - margin.V() - pad.V());
        ClampScroll();
    }
    PublishState();
    return desired_;
}

void TreeView::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    if (bounded_ && desired_.h > 0 && desired_.h < bounds_.h) bounds_.h = desired_.h;
    const Rect content = ViewportRect();
    viewportH_ = content.h;
    ClampScroll();
}

void TreeView::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_, bg);

    const Rect view = ViewportRect();
    if (view.w <= 0 || view.h <= 0) return;
    ctx.PushClip(view);

    const Color textColor = palette.colors[static_cast<int>(Token::TextPrimary)];
    const Color muted = palette.colors[static_cast<int>(Token::TextSecondary)];
    const Color accent = palette.colors[static_cast<int>(Token::Accent)];
    const float fontSize = std::max(1.0f, Get<float>(SlotOf("FontSize")));
    const int weight = Get<int>(SlotOf("FontWeight"));
    const bool showChecks = slotCheckBoxes_ >= 0 && Get<bool>(slotCheckBoxes_);

    for (size_t i = 0; i < rows_.size(); ++i) {
        const float y = view.y + itemHeight_ * static_cast<float>(i) - offset_;
        if (y + itemHeight_ < view.y) continue;
        if (y > view.y + view.h) break;

        if (i == selectedRow_) {
            ctx.FillRect(Rect{view.x, y, view.w, itemHeight_},
                         Color{accent.r, accent.g, accent.b, 0.18f});
        }
        const float x = view.x + indent_ * static_cast<float>(rows_[i].depth);
        if (rows_[i].expandable) {
            auto* item = dynamic_cast<ITreeItem*>(rows_[i].item.get());
            const float cx = x + 8.0f;
            const float cy = y + itemHeight_ * 0.5f;
            if (item && item->TreeExpanded()) {
                ctx.DrawLine(Point{cx - 3.0f, cy - 1.0f}, Point{cx, cy + 2.0f}, muted);
                ctx.DrawLine(Point{cx, cy + 2.0f}, Point{cx + 3.0f, cy - 1.0f}, muted);
            } else {
                ctx.DrawLine(Point{cx - 2.0f, cy - 3.0f}, Point{cx + 2.0f, cy}, muted);
                ctx.DrawLine(Point{cx + 2.0f, cy}, Point{cx - 2.0f, cy + 3.0f}, muted);
            }
        }
        float textX = x + 20.0f;
        if (showChecks) {
            if (auto* check = dynamic_cast<ITreeCheckItem*>(rows_[i].item.get())) {
                const float checkX = TreeCheckX(view, indent_, rows_[i].depth);
                PaintTreeCheckBox(ctx,
                                  Rect{checkX, y + itemHeight_ * 0.5f - 6.0f, 12.0f, 12.0f},
                                  check->TreeCheckState(), muted, accent);
                textX = checkX + 16.0f;
            }
        }
        auto* item = dynamic_cast<ITreeItem*>(rows_[i].item.get());
        if (!item) continue;
        // The icon occupies the old text origin; the chevron and checkbox geometry
        // above (and therefore their hit zones) are deliberately untouched.
        if (const Bitmap* icon = IconBitmap(IconKeyFor(rows_[i].item)); icon && icon->Valid()) {
            constexpr float kIconSize = 16.0f;
            ctx.DrawBitmap(icon,
                           Rect{textX, y + (itemHeight_ - kIconSize) * 0.5f, kIconSize, kIconSize});
            textX += kIconSize + 4.0f;
        }
        ctx.DrawText(item->TreeTitle(),
                     Rect{textX, y, std::max(0.0f, view.x + view.w - textX), itemHeight_},
                     textColor, fontSize, weight, TextAlign::Left);
    }
    ctx.PopClip();
}

bool TreeView::ToggleAt(const Point& local) {
    const Rect view = ViewportRect();
    // Painted rows are shifted by -offset_, so hit testing must add it back.
    const float relY = local.y - view.y + offset_;
    if (relY < 0) return false;
    const size_t row = static_cast<size_t>(relY / itemHeight_);
    if (row >= rows_.size() || !rows_[row].expandable) return false;
    const float cx = view.x + indent_ * static_cast<float>(rows_[row].depth) + 8.0f;
    if (local.x < cx - 9.0f || local.x > cx + 9.0f) return false;
    auto* item = dynamic_cast<ITreeItem*>(rows_[row].item.get());
    if (!item) return false;
    item->SetTreeExpanded(!item->TreeExpanded());
    Rebuild();
    return true;
}

bool TreeView::ToggleCheckAt(const Point& local) {
    if (slotCheckBoxes_ < 0 || !Get<bool>(slotCheckBoxes_)) return false;
    const Rect view = ViewportRect();
    const float relY = local.y - view.y + offset_;
    if (relY < 0) return false;
    const size_t row = static_cast<size_t>(relY / itemHeight_);
    if (row >= rows_.size()) return false;
    auto* check = dynamic_cast<ITreeCheckItem*>(rows_[row].item.get());
    if (!check) return false;
    const float checkX = TreeCheckX(view, indent_, rows_[row].depth);
    if (local.x < checkX - 8.0f || local.x > checkX + 20.0f) return false;
    check->SetTreeCheckState((check->TreeCheckState() + 1) % 3);
    if (list_) {
        for (size_t i = 0; i < modelCount_; ++i)
            RefreshTreeNodeChecks(std::dynamic_pointer_cast<TreeNode>(list_->ItemAt(i)));
    }
    Invalidate(AffectsRender);
    return true;
}

void TreeView::OnPointerDown(const Point& local) {
    if (ToggleCheckAt(local)) return;
    if (ToggleAt(local)) return;
    const Rect view = ViewportRect();
    const float relY = local.y - view.y + offset_;
    if (relY < 0 || relY >= itemHeight_ * static_cast<float>(rows_.size())) return;
    SelectRow(static_cast<size_t>(relY / itemHeight_));
}

bool TreeView::OnPointerWheel(float deltaLines) {
    if (maxScroll_ <= 0) return Widget::OnPointerWheel(deltaLines);
    ScrollTo(offset_ - deltaLines * 48.0f);
    return true;
}

bool TreeView::OnKeyDown(int vk) {
    switch (vk) {
    case KeyDown:
        if (!rows_.empty()) SelectRow(std::min(selectedRow_ + 1, rows_.size() - 1));
        return true;
    case KeyUp:
        if (!rows_.empty() && selectedRow_ != size_t(-1)) SelectRow(selectedRow_ - 1);
        return true;
    case KeyHome:
        if (!rows_.empty()) SelectRow(0);
        return true;
    case KeyEnd:
        if (!rows_.empty()) SelectRow(rows_.size() - 1);
        return true;
    case KeyLeft: {
        if (selectedRow_ >= rows_.size()) return true;
        const Row row = rows_[selectedRow_]; // copy: Rebuild invalidates rows_
        auto* item = dynamic_cast<ITreeItem*>(row.item.get());
        if (item && row.expandable && item->TreeExpanded()) {
            item->SetTreeExpanded(false);
            Rebuild();
        } else if (row.parent != size_t(-1)) {
            SelectRow(row.parent);
        }
        return true;
    }
    case KeyRight: {
        if (selectedRow_ >= rows_.size()) return true;
        const Row row = rows_[selectedRow_];
        auto* item = dynamic_cast<ITreeItem*>(row.item.get());
        if (item && row.expandable && !item->TreeExpanded()) {
            item->SetTreeExpanded(true);
            Rebuild();
        } else if (selectedRow_ + 1 < rows_.size()) {
            SelectRow(selectedRow_ + 1);
        }
        return true;
    }
    case KeySpace: {
        if (slotCheckBoxes_ >= 0 && Get<bool>(slotCheckBoxes_) &&
            selectedRow_ < rows_.size()) {
            const Rect view = ViewportRect();
            const Point p{TreeCheckX(view, indent_, rows_[selectedRow_].depth) + 6.0f,
                          view.y + itemHeight_ * (static_cast<float>(selectedRow_) + 0.5f) -
                              offset_};
            if (ToggleCheckAt(p)) return true;
        }
        return Widget::OnKeyDown(vk);
    }
    default:
        return Widget::OnKeyDown(vk);
    }
}

// ---------------------------------------------------------------------------
// TreeDataGrid
//
// The tree owns the model and the viewport; this subclass only adds a header
// and draws several text columns per flattened row. No second selection state,
// no second scroll offset, no second expansion cache.
// ---------------------------------------------------------------------------
TreeDataGrid::TreeDataGrid() {
    BindType(TypeRegistry::Instance().Find("wui/TreeDataGrid"));
    const int slot = SlotOf("ColumnCount");
    if (slot >= 0) SetSlotValue(slot, Value::Number(1));
    slotCheckBoxes_ = SlotOf("ShowCheckBoxes");
    slotSortColumn_ = SlotOf("SortColumn");
    slotSortAscending_ = SlotOf("SortAscending");
    if (slotSortColumn_ >= 0) sortColumn_ = static_cast<int>(Get<float>(slotSortColumn_));
    if (slotSortAscending_ >= 0) sortAscending_ = Get<bool>(slotSortAscending_);
}

float TreeDataGrid::HeaderHeight() const { return ItemHeightPx(); }

int TreeDataGrid::ColumnCount() const {
    const int slot = SlotOf("ColumnCount");
    const int count = slot >= 0 ? static_cast<int>(Get<float>(slot)) : 1;
    return std::clamp(count, 1, 8);
}

void TreeDataGrid::OnSlotChanged(int slot, const Value& value) {
    TreeView::OnSlotChanged(slot, value);
    if (writingSort_) return;
    if (slot == slotSortColumn_) {
        sortColumn_ = static_cast<int>(Get<float>(slot));
        Rebuild();
    } else if (slot == slotSortAscending_) {
        sortAscending_ = Get<bool>(slot);
        Rebuild();
    }
}

void TreeDataGrid::PublishSort() {
    if (slotSortColumn_ >= 0 && static_cast<int>(Get<float>(slotSortColumn_)) != sortColumn_) {
        writingSort_ = true;
        SetSlotValue(slotSortColumn_, Value::Number(sortColumn_), true);
        writingSort_ = false;
    }
    if (slotSortAscending_ >= 0 && Get<bool>(slotSortAscending_) != sortAscending_) {
        writingSort_ = true;
        SetSlotValue(slotSortAscending_, Value::Bool(sortAscending_), true);
        writingSort_ = false;
    }
}

void TreeDataGrid::SortChildren(std::vector<std::shared_ptr<ITreeItem>>& children) {
    if (sortColumn_ < 0 || sortColumn_ >= ColumnCount() || children.size() < 2) return;
    const size_t column = static_cast<size_t>(sortColumn_);
    std::stable_sort(children.begin(), children.end(),
                     [column, this](const std::shared_ptr<ITreeItem>& a,
                                    const std::shared_ptr<ITreeItem>& b) {
        auto text = [column](const std::shared_ptr<ITreeItem>& item) {
            if (!item) return std::wstring{};
            if (column == 0) return item->TreeTitle();
            auto* grid = dynamic_cast<ITreeGridItem*>(item.get());
            return grid ? grid->TreeCell(column) : std::wstring{};
        };
        const std::wstring left = text(a);
        const std::wstring right = text(b);
        return sortAscending_ ? left < right : left > right;
    });
}

int TreeDataGrid::HeaderColumnAt(const Point& local) const {
    const Rect view = ViewportRect();
    if (local.y < view.y || local.y > view.y + HeaderHeight()) return -1;
    const int cols = ColumnCount();
    const float colW = view.w / static_cast<float>(cols);
    if (colW <= 0.0f || local.x < view.x || local.x >= view.x + view.w) return -1;
    const int column = static_cast<int>((local.x - view.x) / colW);
    return column >= 0 && column < cols ? column : -1;
}

void TreeDataGrid::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_, bg);

    const Rect view = ViewportRect();
    if (view.w <= 0 || view.h <= 0) return;
    ctx.PushClip(view);

    const int cols = ColumnCount();
    const float header = HeaderHeight();
    const float bodyTop = view.y + header;
    const float colW = view.w / static_cast<float>(cols);
    const Color headerBg = palette.colors[static_cast<int>(Token::CardBackground)];
    const Color border = palette.colors[static_cast<int>(Token::CardBorder)];
    const Color textColor = palette.colors[static_cast<int>(Token::TextPrimary)];
    const Color muted = palette.colors[static_cast<int>(Token::TextSecondary)];
    const Color accent = palette.colors[static_cast<int>(Token::Accent)];
    const float fontSize = std::max(1.0f, Get<float>(SlotOf("FontSize")));
    const int weight = Get<int>(SlotOf("FontWeight"));
    const bool showChecks = slotCheckBoxes_ >= 0 && Get<bool>(slotCheckBoxes_);

    ctx.FillRect(Rect{view.x, view.y, view.w, header}, headerBg);
    for (int c = 0; c < cols; ++c) {
        const float x = view.x + colW * static_cast<float>(c);
        std::wstring heading = L"Column " + std::to_wstring(c + 1);
        if (c == sortColumn_) heading += sortAscending_ ? L"  ^" : L"  v";
        ctx.DrawTextSingleLine(heading,
                               Rect{x + 6.0f, view.y, std::max(0.0f, colW - 12.0f), header},
                               muted, fontSize, weight, TextAlign::Left);
        if (c > 0) ctx.DrawLine(Point{x, view.y}, Point{x, view.y + view.h}, border, 1.0f);
    }
    ctx.DrawLine(Point{view.x, bodyTop}, Point{view.x + view.w, bodyTop}, border, 1.0f);

    const float rowH = ItemHeightPx();
    for (size_t i = 0; i < Rows().size(); ++i) {
        const float y = bodyTop + rowH * static_cast<float>(i) - ScrollPx();
        if (y + rowH < bodyTop) continue;
        if (y > view.y + view.h) break;

        if (i == SelectedRow()) {
            ctx.FillRect(Rect{view.x, y, view.w, rowH},
                         Color{accent.r, accent.g, accent.b, 0.18f});
        }
        const Row row = Rows()[i];
        auto* treeItem = dynamic_cast<ITreeItem*>(row.item.get());
        auto* gridItem = dynamic_cast<ITreeGridItem*>(row.item.get());
        if (!treeItem) continue;

        for (int c = 0; c < cols; ++c) {
            const float x = view.x + colW * static_cast<float>(c);
            float textX = x + 6.0f;
            if (c == 0) {
                const float chevronX = x + 6.0f +
                    std::max(0.0f, Get<float>(SlotOf("Indent"))) * static_cast<float>(row.depth);
                const float cy = y + rowH * 0.5f;
                if (row.expandable) {
                    if (treeItem->TreeExpanded()) {
                        ctx.DrawLine(Point{chevronX - 3.0f, cy - 1.0f}, Point{chevronX, cy + 2.0f}, muted);
                        ctx.DrawLine(Point{chevronX, cy + 2.0f}, Point{chevronX + 3.0f, cy - 1.0f}, muted);
                    } else {
                        ctx.DrawLine(Point{chevronX - 2.0f, cy - 3.0f}, Point{chevronX + 2.0f, cy}, muted);
                        ctx.DrawLine(Point{chevronX + 2.0f, cy}, Point{chevronX - 2.0f, cy + 3.0f}, muted);
                    }
                }
                textX = chevronX + 14.0f;
                if (showChecks) {
                    if (auto* check = dynamic_cast<ITreeCheckItem*>(row.item.get())) {
                        const float checkX = TreeCheckX(view, 0.0f, 0) + 6.0f;
                        PaintTreeCheckBox(ctx,
                                          Rect{checkX, y + rowH * 0.5f - 6.0f, 12.0f, 12.0f},
                                          check->TreeCheckState(), muted, accent);
                        textX = checkX + 16.0f;
                    }
                }
                if (const Bitmap* icon = IconBitmap(IconKeyFor(row.item)); icon && icon->Valid()) {
                    constexpr float kIconSize = 16.0f;
                    ctx.DrawBitmap(icon,
                                   Rect{textX, y + (rowH - kIconSize) * 0.5f, kIconSize, kIconSize});
                    textX += kIconSize + 4.0f;
                }
            }
            std::wstring text;
            if (c == 0) text = treeItem->TreeTitle();
            else if (gridItem) text = gridItem->TreeCell(static_cast<size_t>(c));
            if (!text.empty()) {
                ctx.DrawTextSingleLine(text,
                                       Rect{textX, y, std::max(0.0f, x + colW - textX), rowH},
                                       textColor, fontSize, weight, TextAlign::Left);
            }
        }
    }
    ctx.PopClip();
}

void TreeDataGrid::OnPointerDown(const Point& local) {
    if (const int column = HeaderColumnAt(local); column >= 0) {
        if (sortColumn_ == column) sortAscending_ = !sortAscending_;
        else {
            sortColumn_ = column;
            sortAscending_ = true;
        }
        PublishSort();
        Rebuild();
        Invalidate(AffectsMeasure | AffectsRender);
        return;
    }
    const Point body{local.x, local.y - HeaderHeight()};
    if (body.y < 0) return;
    if (ToggleCheckAt(body)) return;
    if (ToggleAt(body)) return;
    const float relY = body.y - ViewportRect().y + ScrollPx();
    if (relY < 0 || relY >= ItemHeightPx() * static_cast<float>(Rows().size())) return;
    SelectRow(static_cast<size_t>(relY / ItemHeightPx()));
}

// ---------------------------------------------------------------------------
// TabView
//
// Geometry is computed in one place (EnsureTabWidths) and then read by both paint
// and hit testing. Computing it twice is how a close button ends up drawn in one
// spot and clickable in another.
// ---------------------------------------------------------------------------
namespace {
constexpr float kTabHeight = 32.0f;
constexpr float kTabPadding = 12.0f;
constexpr float kCloseSize = 14.0f;
constexpr float kDirtyDot = 6.0f;
constexpr float kStripGap = 2.0f;
constexpr float kAddWidth = 32.0f;
// Shrink-to-fit floor: below this a tab is unreadable, so a normal proportional
// shrink stops here and the title ellipsizes instead. A second pass may still
// relax this when even the floored widths would overflow the strip.
constexpr float kMinTabWidth = 64.0f;
// Enough room for the × plus a sliver of title. Only reached on extreme strips.
constexpr float kHardMinTabWidth = kTabPadding + kCloseSize + 2.0f;
} // namespace

TabView::TabView() {
    BindType(TypeRegistry::Instance().Find("wui/TabView"));
    slotItems_ = SlotOf("ItemsSource");
    slotAddCommand_ = SlotOf("AddCommand");
    slotSelectedIndex_ = SlotOf("SelectedIndex");
    slotSelectedItem_ = SlotOf("SelectedItem");
    slotCloseRequested_ = SlotOf("CloseRequested");
    slotTabStyle_ = SlotOf("TabStyle");
    slotCloseOthers_ = SlotOf("CloseOthersCommand");
    slotCloseRight_ = SlotOf("CloseRightCommand");
    slotCloseAll_ = SlotOf("CloseAllCommand");
    slotCloseText_ = SlotOf("CloseText");
    slotCloseOthersText_ = SlotOf("CloseOthersText");
    slotCloseRightText_ = SlotOf("CloseRightText");
    slotCloseAllText_ = SlotOf("CloseAllText");
}

TabView::~TabView() { UnsubscribeSource(); }

void TabView::SubscribeSource() {
    auto ref = Get<RefPtr>(slotItems_);
    auto* list = dynamic_cast<ObservableListBase*>(ref.get());
    if (list == list_) return;
    UnsubscribeSource();
    list_ = list;
    listRef_ = ref;
    if (list_) list_->Subscribe(this);
    Invalidate(AffectsMeasure);
}

void TabView::UnsubscribeSource() {
    if (list_) list_->Unsubscribe(this);
    list_ = nullptr;
    listRef_.reset();
}

void TabView::OnSlotChanged(int slot, const Value& value) {
    if (slot == slotItems_) SubscribeSource();
    Selector::OnSlotChanged(slot, value);
}

void TabView::OnListChanged(const ListChange&) {
    // A tab was added or removed: the strip geometry changes, and the selection
    // may now point past the end.
    if (selectedIndex_ >= static_cast<int>(ItemCount())) {
        selectedIndex_ = static_cast<int>(ItemCount()) - 1;
    }
    tabWidths_.clear();
    Invalidate(AffectsMeasure);
}

size_t TabView::ItemCount() const { return list_ ? list_->Count() : 0; }

RefPtr TabView::ItemAt(size_t index) const {
    if (!list_ || index >= list_->Count()) return nullptr;
    return list_->ItemAt(index);
}

void TabView::OnSelectionChanged() {
    Invalidate(AffectsMeasure | AffectsRender);
}

Rect TabView::StripBounds() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    return Rect{bounds_.x + margin.l, bounds_.y + margin.t,
                std::max(0.0f, bounds_.w - margin.H()), kTabHeight};
}

// Tab titles come from the model, not from stringifying the item: a tab strip
// shows the document's name, and only the model knows what that is. TabEntryModel
// is the supplied model; a sample with its own document class binds through the
// normal binding layer instead (see samples/list), so this path covers the
// ItemsSource-of-TabEntryModel case.
std::wstring TabView::TitleFor(size_t index) {
    auto item = ItemAt(index);
    if (!item) return L"Tab";
    if (auto entry = std::dynamic_pointer_cast<TabEntryModel>(item)) return entry->Title();
    if (auto* bound = dynamic_cast<IBoundTitle*>(item.get())) return bound->BoundTitle();
    return L"Tab";
}

float TabView::TabWidthFor(size_t index) {
    const std::wstring title = TitleFor(index);
    float w = kTabPadding * 2 + kCloseSize + kStripGap + kDirtyDot;
    if (ITextService* text = TextSystem::Get()) {
        const Size m = text->Measure(title, 13.0f, WeightNormal);
        w += m.w;
    }
    return w;
}

void TabView::EnsureTabWidths() {
    const size_t count = ItemCount();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // The strip has to leave room for the + button only when it is shown; a
    // fixed side-pane tab strip can give that space back to its tabs.
    const float addReserve = AddButtonVisible() ? kAddWidth + kStripGap : 0.0f;
    const float available = std::max(0.0f, bounds_.w - margin.H()) - addReserve;
    if (tabWidths_.size() == count && widthsFor_ == available) return;

    tabWidths_.assign(count, 0.0f);
    float natural = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        tabWidths_[i] = TabWidthFor(i);
        natural += tabWidths_[i];
    }
    // Shrink to fit. Without this a strip of long document names ran past the window
    // and hid the tabs on the right -- with no scrollbar to say so. Scale by the real
    // ratio: an earlier 0.6 floor stopped six long filenames from shrinking enough,
    // pushing the last tab (and its ×) outside the strip. Titles ellipsize instead.
    if (available > 0.0f && count > 0 && natural > 0.0f) {
        const float gaps = kStripGap * static_cast<float>(count - 1);
        const float budget = std::max(0.0f, available - gaps);
        if (natural > budget) {
            const float scale = budget / natural;
            float sum = 0.0f;
            for (auto& w : tabWidths_) {
                w = std::max(kMinTabWidth, w * scale);
                sum += w;
            }
            // The readability floor can itself exceed the budget when titles are very
            // uneven. Relax widths above a hard minimum until the row really fits.
            float excess = sum - budget;
            while (excess > 0.01f) {
                float reducible = 0.0f;
                for (float w : tabWidths_)
                    reducible += std::max(0.0f, w - kHardMinTabWidth);
                if (reducible <= 0.01f) break;
                const float take = std::min(excess, reducible);
                for (float& w : tabWidths_) {
                    const float room = std::max(0.0f, w - kHardMinTabWidth);
                    if (room > 0.0f) w -= take * room / reducible;
                }
                sum = 0.0f;
                for (float w : tabWidths_) sum += w;
                excess = sum - budget;
            }
            if (sum > budget) { // Extremely narrow strip: equal shares are the only fit.
                const float each = budget / static_cast<float>(count);
                for (auto& w : tabWidths_) w = each;
            }
        }
    }
    widthsFor_ = available;
}

Rect TabView::TabBounds(size_t index) {
    EnsureTabWidths();
    const Rect strip = StripBounds();
    if (index >= tabWidths_.size()) return Rect{strip.x, strip.y, 0, 0};
    float x = strip.x - stripScroll_;
    for (size_t i = 0; i < index; ++i) x += tabWidths_[i] + kStripGap;
    return Rect{x, strip.y, tabWidths_[index], kTabHeight};
}

Rect TabView::CloseButtonBounds(size_t index) {
    const Rect tab = TabBounds(index);
    return Rect{tab.x + tab.w - kTabPadding * 0.5f - kCloseSize,
                tab.y + (kTabHeight - kCloseSize) * 0.5f, kCloseSize, kCloseSize};
}

Rect TabView::AddButtonBounds() {
    const Rect strip = StripBounds();
    float x = strip.x - stripScroll_;
    for (float w : tabWidths_) x += w + kStripGap;
    return Rect{x, strip.y, kAddWidth, kTabHeight};
}

bool TabView::AddButtonVisible() const {
    const int slot = SlotOf("ShowAddButton");
    return slot < 0 || Get<bool>(slot);
}

bool TabView::CenterTitles() const {
    const int slot = SlotOf("CenterTitles");
    return slot >= 0 && Get<bool>(slot);
}

Size TabView::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // The content is measured with the width the parent OFFERS, because that is the
    // width it will be arranged at. Capping it meant wrapping prose was laid out
    // against 320 DIPs and then stretched into a much wider tab: the lines broke
    // early and the rest of the tab was empty. The 320 default survives only for a
    // parent that offers unbounded width (a horizontal scroller), where "as wide as
    // available" would mean a million DIPs.
    constexpr float kUnbounded = 1.0e6f;
    const float outerW = (available.w > 0 && available.w < kUnbounded * 0.5f)
                             ? available.w
                             : margin.H() + 320.0f;
    const float innerW = std::max(0.0f, outerW - margin.H());
    EnsureTabWidths();
    float desired = kTabHeight;
    // The content area takes the remaining height. Asking the selected item for
    // its own height keeps a short tab from being stretched to fill the window.
    //
    // The height constraint mirrors the width one above: when the parent offers a
    // bounded height, the content is measured against what is left below the strip.
    // Measuring it unbounded made a content page with a star row report ~1e6 DIPs,
    // so the TabView asked for a million and everything under it (a find strip, a
    // status strip) was laid out past the bottom of the window.
    const float outerH = (available.h > 0 && available.h < kUnbounded * 0.5f)
                             ? available.h
                             : 0.0f;
    const float innerH = outerH > 0.0f ? std::max(0.0f, outerH - margin.V() - kTabHeight)
                                       : kUnbounded;
    if (selectedIndex_ >= 0) {
        if (Widget* content = TabContentAt(static_cast<size_t>(selectedIndex_))) {
            const Size s = content->MeasureCached(Size{innerW, innerH});
            desired += s.h;
        }
    }
    // An explicit Height wins over the content height, and the content then gets the
    // difference. Without this a TabView declared to fill a page reported only
    // tab-strip-plus-content height, so it sat at the top of its grid row and the
    // content region had nothing to fill -- the editor area was a tall empty frame
    // with the text box stuck to its top edge. ApplySizeConstraints already honours
    // Height for the DESIRED size; this makes the same number available to Arrange
    // so the child is actually stretched into it.
    const float explicitH = SlotOf("Height") >= 0 ? Get<float>(SlotOf("Height")) : 0.0f;
    if (explicitH > 0) desired = std::max(desired, explicitH);
    desired_ = Size{outerW, desired};
    ApplySizeConstraints();
    return desired_;
}

void TabView::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float contentY = finalRect.y + margin.t + kTabHeight;
    contentTop_ = contentY;
    const float w = std::max(0.0f, finalRect.w - margin.H());
    const Rect contentRect{finalRect.x + margin.l, contentY, w,
                           std::max(0.0f, finalRect.h - margin.t - kTabHeight)};
    // Exactly one content subtree is visible. When the strip has a child per item,
    // only the selected one takes part in layout -- the others keep stale bounds and
    // cannot steal clicks. When there is ONE child for every item (the "shared
    // editor rebinds to the selected document" form), it is the shown content at any
    // selection; arranging the others to an empty rect used to zero that very same
    // child, so every tab past the first drew a blank page.
    Widget* shown = selectedIndex_ >= 0 ? TabContentAt(static_cast<size_t>(selectedIndex_))
                                        : nullptr;
    for (size_t i = 0; i < ItemCount(); ++i) {
        Widget* content = TabContentAt(i);
        if (!content) continue;
        content->ArrangeCached(content == shown ? contentRect : Rect{0, 0, 0, 0});
    }
}
Widget* TabView::TabContentAt(size_t index) {
    size_t childIndex = 0;
    Widget* last = nullptr;
    for (const auto& c : children_) {
        if (!c->IsVisible()) continue;
        if (childIndex == index) return c.get();
        last = c.get();
        ++childIndex;
    }
    // One child, N tabs: the child IS the content area, not tab 0's page. This is
    // how a single editor can sit under a strip of documents.
    return childIndex == 1 ? last : nullptr;
}

int TabView::TabStyleKind() const {
    const int style = slotTabStyle_ >= 0 ? Get<int>(slotTabStyle_) : 0;
    return (style >= 0 && style <= 2) ? style : 0;
}

void TabView::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    EnsureTabWidths();

    const int skin = TabStyleKind();
    const auto token = [&palette](Token t) { return palette.colors[static_cast<int>(t)]; };
    const Color cardBg = token(Token::CardBackground);
    const Color cardBorder = token(Token::CardBorder);
    const Color pageBg = token(Token::AppBackground);
    const Color controlFill = token(Token::ControlFill);
    const Color controlHover = token(Token::ControlFillHover);
    const Color accent = token(Token::Accent);
    const Color textPrimary = token(Token::TextPrimary);
    const Color textSecondary = token(Token::TextSecondary);
    const Color textOnAccent = token(Token::TextOnAccent);

    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRoundRect(bounds_, 6.0f, bg);

    const Rect strip = StripBounds();
    ctx.PushClip(Rect{bounds_.x, bounds_.y, bounds_.w, kTabHeight});

    // The strip's own surface. Card and Segmented let whatever is behind them show
    // through; Obsidian is a toolbar-like band separated from the content by one line.
    if (skin == 2) {
        ctx.FillRect(strip, cardBg);
        ctx.DrawLine(Point{strip.x, strip.y + kTabHeight - 1.0f},
                     Point{strip.x + strip.w, strip.y + kTabHeight - 1.0f}, cardBorder, 1.0f);
    }

    ITextService* text = TextSystem::Get();

    // Geometry of the Obsidian skin, which reproduces Jmark's tab strip: a 9 DIP top
    // radius and an 8 DIP outward fillet where the tab meets the strip's baseline.
    constexpr float kObsidianRadius = 9.0f;
    constexpr float kObsidianFlare = 8.0f;
    const float baseline = strip.y + kTabHeight - 1.0f;

    const auto paintTab = [&](size_t i) {
        const Rect tab = TabBounds(i);
        const bool active = static_cast<int>(i) == selectedIndex_;
        const bool hot = static_cast<int>(i) == hoverTab_;
        const float left = tab.x;
        const float right = tab.x + tab.w;

        if (skin == 1) {
            // Segmented: a row of pills. The active one is the raised surface, the
            // others sit on a subtle fill so the row reads as one control.
            const Rect pill{tab.x, tab.y + 5.0f, tab.w, std::max(8.0f, tab.h - 10.0f)};
            const float radius = pill.h * 0.5f;
            if (active) {
                ctx.FillRoundRect(pill, radius, cardBg);
                ctx.StrokeRect(pill, cardBorder, 1.0f, radius);
            } else {
                ctx.FillRoundRect(pill, radius, hot ? controlHover : controlFill);
            }
        } else if (skin == 2) {
            const float top = tab.y + 4.0f;
            const float bottom = strip.y + kTabHeight;
            // The outward fillet is the crescent between the flare arc and the tab's own
            // edge: zero wide at the top of the flare square, a full flare wide on the
            // baseline. Painting that crescent row by row keeps it inside the flare --
            // filling the whole corner square and carving the strip colour back out would
            // repaint a hovered neighbour that shares the gap with a block of the wrong
            // colour (and that is exactly what the hover state showed).
            const auto wing = [&](bool onLeft, const Color& fill) {
                constexpr int kSlices = 12;
                const float cy = baseline - kObsidianFlare;
                for (int s = 0; s < kSlices; ++s) {
                    const float h = kObsidianFlare / kSlices;
                    const float y = cy + h * s;
                    // Width taken at the slice's lower edge, so the bottom row reaches the
                    // full flare instead of stopping one slice short of the baseline.
                    const float dy = std::min(kObsidianFlare, h * (s + 1));
                    const float span =
                        kObsidianFlare -
                        std::sqrt(std::max(0.0f, kObsidianFlare * kObsidianFlare - dy * dy));
                    if (span <= 0.0f) continue;
                    // One extra pixel of height so neighbouring slices overlap instead of
                    // leaving hairline seams at fractional DPI scales.
                    ctx.FillRect(Rect{onLeft ? left - span : right, y, span, h + 1.0f}, fill);
                }
            };
            const auto body = [&](const Color& fill) {
                ctx.FillRoundRect(Rect{left, top, tab.w, bottom - top}, kObsidianRadius, fill);
                // Square the two lower corners so the body reaches the baseline flat.
                ctx.FillRect(Rect{left, bottom - kObsidianRadius, tab.w, kObsidianRadius}, fill);
                // The fillets run along a circle whose centre is the flare square's OUTER
                // top corner (radius = flare), tangent to the tab's edge and the baseline.
                wing(true, fill);
                wing(false, fill);
            };
            if (active) {
                // The tab body IS the page surface: it continues into the content area,
                // which is what makes the active tab read as "the document is open".
                body(pageBg);
                // The outline runs along the same circle the wing follows, so the stroke
                // and the fill agree corner for corner.
                std::vector<Point> outline;
                outline.reserve(64);
                constexpr float kPi = 3.14159265f;
                const auto arc = [&outline](float cx, float cy, float radius, float a0, float a1) {
                    constexpr int kSteps = 10;
                    for (int s = 0; s <= kSteps; ++s) {
                        const float a = a0 + (a1 - a0) * static_cast<float>(s) / kSteps;
                        outline.push_back(
                            Point{cx + radius * std::cos(a), cy + radius * std::sin(a)});
                    }
                };
                arc(left - kObsidianFlare, baseline - kObsidianFlare, kObsidianFlare, kPi * 0.5f, 0.0f);
                outline.push_back(Point{left, top + kObsidianRadius});
                arc(left + kObsidianRadius, top + kObsidianRadius, kObsidianRadius, kPi, kPi * 1.5f);
                outline.push_back(Point{right - kObsidianRadius, top});
                arc(right - kObsidianRadius, top + kObsidianRadius, kObsidianRadius,
                    kPi * 1.5f, kPi * 2.0f);
                outline.push_back(Point{right, baseline - kObsidianFlare});
                arc(right + kObsidianFlare, baseline - kObsidianFlare, kObsidianFlare, kPi,
                    kPi * 0.5f);
                for (size_t k = 1; k < outline.size(); ++k)
                    ctx.DrawLine(outline[k - 1], outline[k], cardBorder, 1.0f);
            } else if (hot) {
                body(controlHover);
            }
        } else if (active) {
            // Card (the original look): the active tab is filled and sits "in front",
            // with an accent underline. Inactive ones are flat -- the affordance is
            // the fill plus that line.
            ctx.FillRoundRect(Rect{tab.x, tab.y + 4.0f, tab.w, tab.h - 4.0f}, 6.0f, cardBg);
            ctx.FillRect(Rect{tab.x + 4.0f, tab.y + tab.h - 2.0f, tab.w - 8.0f, 2.0f}, accent);
        }

        // Title comes from the model. A plain TabEntryModel is the common case;
        // a sample with its own document class supplies it through IBoundTitle.
        const std::wstring title = TitleFor(i);
        // Jmark bolds the open document's title; the weight is part of the skin, not
        // of the model, so it is decided here.
        const int weight = (skin == 2 && active) ? WeightSemiBold : WeightNormal;
        bool dirty = false;
        bool closable = true;
        std::wstring badge;
        if (auto entry = std::dynamic_pointer_cast<TabEntryModel>(ItemAt(i))) {
            dirty = entry->IsDirty();
            closable = entry->IsClosable();
            badge = entry->Badge();
        }
        float textX = tab.x + kTabPadding;
        if (text) {
            // A fixed side-pane tab knows it has no close button, so its title can
            // use both sides and be centred; document tabs keep room for the ×.
            const float rightPad = closable ? kCloseSize + kStripGap : kTabPadding;
            const float room = std::max(0.0f, tab.w - kTabPadding - rightPad);
            const std::wstring shown = TrimToWidth(title, text, 13.0f, weight, room, L"");
            const Size m = text->Measure(shown, 13.0f, weight);
            if (CenterTitles()) textX = tab.x + (tab.w - m.w) * 0.5f;
            ctx.DrawTextSingleLine(shown, Rect{textX, tab.y, m.w, tab.h},
                                   active ? textPrimary : textSecondary, 13.0f, weight,
                                   TextAlign::Left);
            textX += m.w + 6.0f;
        }

        // Dirty marker: a dot where the close button would be. Showing both at
        // once would be ambiguous, so the dot replaces the × until saved.
        if (dirty) {
            // A circle drawn as a fully rounded rect -- no ellipse primitive yet.
            const Rect dot{textX, tab.y + (tab.h - kDirtyDot) * 0.5f, kDirtyDot, kDirtyDot};
            ctx.FillRoundRect(dot, kDirtyDot * 0.5f, accent);
        } else if (closable && (skin != 2 || active || hot)) {
            // Obsidian only offers the × while the tab is active or under the pointer,
            // which is how a strip of many tabs stays readable.
            const Rect close = CloseButtonBounds(i);
            if (skin == 2) {
                // Two strokes rather than a 15 DIP glyph: the glyph was visibly heavier
                // than the 1px outline it sits inside.
                const float cx = close.x + close.w * 0.5f;
                const float cy = close.y + close.h * 0.5f;
                const Color ink = active ? textPrimary : textSecondary;
                ctx.DrawLine(Point{cx - 4.0f, cy - 4.0f}, Point{cx + 4.0f, cy + 4.0f}, ink, 1.2f);
                ctx.DrawLine(Point{cx + 4.0f, cy - 4.0f}, Point{cx - 4.0f, cy + 4.0f}, ink, 1.2f);
            } else {
                ctx.DrawText(L"\u00d7", close, textSecondary, 15.0f, WeightNormal,
                             TextAlign::Center);
            }
        }

        // Status count on the top edge, drawn last so it sits above the tab surface.
        // Empty means no badge: a zero-count pane reads cleaner without a chip.
        if (!badge.empty() && text) {
            const Size bm = text->Measure(badge, 9.0f, WeightBold);
            const float bw = std::max(16.0f, bm.w + 8.0f);
            const float bh = 12.0f;
            const Rect bubble{tab.x + tab.w - bw - 2.0f, tab.y + 1.0f, bw, bh};
            ctx.FillRoundRect(bubble, bh * 0.5f, accent);
            ctx.DrawText(badge, bubble, textOnAccent, 9.0f, WeightBold, TextAlign::Center);
        }
    };

    // The active tab paints LAST: in the Obsidian skin its fillets reach outside its
    // own cell, and a neighbour drawn afterwards would cut them off with its hover
    // fill. Inactive tabs never overlap, so their order does not matter.
    for (size_t i = 0; i < tabWidths_.size(); ++i) {
        if (static_cast<int>(i) != selectedIndex_) paintTab(i);
    }
    if (selectedIndex_ >= 0 && static_cast<size_t>(selectedIndex_) < tabWidths_.size())
        paintTab(static_cast<size_t>(selectedIndex_));

    // The + button, so "add a tab" is discoverable rather than only a menu item.
    const Rect add = AddButtonBounds();
    if (AddButtonVisible() && add.x + add.w <= bounds_.x + bounds_.w) {
        if (skin == 2) {
            if (hoverAdd_) ctx.FillRoundRect(add, 5.0f, controlHover);
            const float cx = add.x + add.w * 0.5f;
            const float cy = add.y + add.h * 0.5f;
            ctx.DrawLine(Point{cx - 5.0f, cy}, Point{cx + 5.0f, cy}, textPrimary, 1.3f);
            ctx.DrawLine(Point{cx, cy - 5.0f}, Point{cx, cy + 5.0f}, textPrimary, 1.3f);
        } else {
            ctx.FillRoundRect(add, 4.0f, controlFill);
            // A glyph's weight follows the font; draw the plus at the same 1.5 DIP
            // stroke as the app's small SVG icons so the two affordances match.
            const float cx = add.x + add.w * 0.5f;
            const float cy = add.y + add.h * 0.5f;
            ctx.DrawLine(Point{cx - 5.0f, cy}, Point{cx + 5.0f, cy}, textPrimary, 1.5f);
            ctx.DrawLine(Point{cx, cy - 5.0f}, Point{cx, cy + 5.0f}, textPrimary, 1.5f);
        }
    }
    ctx.PopClip();

    // Content background, so an empty tab still reads as a panel. Obsidian merges the
    // active tab into the page, so its content sits on the page colour instead.
    if (contentTop_ > 0 && bounds_.y + bounds_.h > contentTop_) {
        ctx.FillRect(Rect{bounds_.x, contentTop_, bounds_.w, bounds_.y + bounds_.h - contentTop_},
                     skin == 2 ? pageBg : cardBg);
    }
}

Widget* TabView::HitTest(const Point& p) {
    if (!bounds_.Contains(p)) return nullptr;

    EnsureTabWidths();
    // The strip is checked before the content, because a tab strip overlapping
    // its own content is normal.
    if (p.y >= bounds_.y && p.y < bounds_.y + kTabHeight) {
        if (AddButtonVisible() && AddButtonBounds().Contains(p)) return this;
        for (size_t i = 0; i < tabWidths_.size(); ++i) {
            const Rect tab = TabBounds(i);
            if (tab.Contains(p)) return this;
        }
        return this; // empty strip area still belongs to the TabView
    }

    if (selectedIndex_ >= 0) {
        if (Widget* content = TabContentAt(static_cast<size_t>(selectedIndex_))) {
            if (Widget* hit = content->HitTest(p)) return hit;
        }
    }
    return this;
}

void TabView::RequestClose(size_t index) {
    if (index >= ItemCount()) return;
    // closeRequested_ stays sticky so a caller (and a test) can ask "what was the
    // last close request?" after the fact.
    closeRequested_ = static_cast<int>(index);
    // Publish it. The ViewModel decides whether to remove the tab, because only
    // it knows about unsaved changes.
    //
    // Published as an edge, not a level: index first, then back to -1. A level
    // only signal breaks the second close of the same index -- the observable
    // property sees an equal value, suppresses the notification, and × appears to
    // stop working. The ViewModel's contract is "act on values >= 0, ignore the
    // reset", and doing the reset here keeps that from being something each
    // sample has to remember.
    if (slotCloseRequested_ >= 0) {
        SetSlotValue(slotCloseRequested_, Value::Number(static_cast<double>(index)), true);
        SetSlotValue(slotCloseRequested_, Value::Number(-1), true);
    }
    Invalidate(AffectsRender);
}

void TabView::OnPointerUp(const Point& local) {
    // Tabs select on press (below); the strip's ×, the + and the inactive tab
    // body are handled on release so a press-and-drag-away cancels.
    if (local.y >= bounds_.y && local.y < bounds_.y + kTabHeight) {
        if (AddButtonVisible() && AddButtonBounds().Contains(local)) {
            PushAddCommand();
            return;
        }
        for (size_t i = 0; i < tabWidths_.size(); ++i) {
            if (!TabBounds(i).Contains(local)) continue;
            // The × sits inside the tab, so it must be tested first -- otherwise
            // closing a tab would just reselect it.
            if (CloseButtonBounds(i).Contains(local)) {
                RequestClose(i);
            }
            return;
        }
    }
}

void TabView::OnPointerMove(const Point& local) {
    // Same geometry as the press path (TabBounds/AddButtonBounds), so the surface the
    // pointer highlights is the surface it will activate.
    int hover = -1;
    bool hoverAdd = false;
    if (local.y >= bounds_.y && local.y < bounds_.y + kTabHeight) {
        if (AddButtonVisible() && AddButtonBounds().Contains(local)) {
            hoverAdd = true;
        } else {
            for (size_t i = 0; i < tabWidths_.size(); ++i) {
                if (TabBounds(i).Contains(local)) {
                    hover = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    if (hover == hoverTab_ && hoverAdd == hoverAdd_) return;
    hoverTab_ = hover;
    hoverAdd_ = hoverAdd;
    Invalidate(AffectsRender);
}

void TabView::OnPointerLeave() {
    if (hoverTab_ < 0 && !hoverAdd_) return;
    hoverTab_ = -1;
    hoverAdd_ = false;
    Invalidate(AffectsRender);
}

void TabView::ShowContextMenu(int index, const Point& anchor) {
    const size_t count = ItemCount();

    std::vector<PopupMenuItem> items;
    const auto menuText = [this](int slot, const wchar_t* fallback) {
        if (slot < 0) return std::wstring(fallback);
        const std::wstring text = Get<std::wstring>(slot);
        return text.empty() ? std::wstring(fallback) : text;
    };
    // "Close" needs no page-side command: it goes through the CloseRequested channel
    // the page already handles for the ×, so a page that only wired that up still gets
    // a useful menu.
    PopupMenuItem close;
    close.text = menuText(slotCloseText_, L"Close");
    if (auto entry = std::dynamic_pointer_cast<TabEntryModel>(ItemAt(static_cast<size_t>(index))))
        close.enabled = entry->IsClosable();
    close.invoke = [this, index] { RequestClose(static_cast<size_t>(index)); };
    items.push_back(std::move(close));

    // The bulk actions are the page's decision (unsaved work in any of those tabs is
    // data loss), so they are commands the page binds. An unbound command means the
    // row is not offered at all rather than offered and doing nothing.
    const auto addCommand = [&](int slot, const std::wstring& text, bool applicable) {
        if (slot < 0 || !applicable) return;
        RefPtr command = Get<RefPtr>(slot);
        if (!command) return;
        PopupMenuItem item;
        item.text = text;
        item.command = std::move(command);
        items.push_back(std::move(item));
    };
    addCommand(slotCloseOthers_, menuText(slotCloseOthersText_, L"Close others"), count > 1);
    addCommand(slotCloseRight_, menuText(slotCloseRightText_, L"Close to the right"),
               static_cast<size_t>(index) + 1 < count);
    addCommand(slotCloseAll_, menuText(slotCloseAllText_, L"Close all"), count > 0);

    retiredLayer_.reset();
    ownedLayer_ = MakeMenuLayer(std::move(items), anchor, [this] {
        if (!ownedLayer_) return;
        if (Widget* r = Root(); r != nullptr && r->Overlay() == ownedLayer_.get())
            r->SetOverlay(nullptr);
        // This runs from inside the layer's own event handling, so the object has to
        // survive the call: hand it to the retired slot, which the next open clears.
        retiredLayer_ = std::move(ownedLayer_);
    });
    if (!ownedLayer_) return;
    SetOverlay(ownedLayer_.get());
    Invalidate(AffectsRender);
}

bool TabView::OnContextMenuRequest(const Point& local) {
    EnsureTabWidths();
    if (local.y < bounds_.y || local.y >= bounds_.y + kTabHeight) return false;
    int index = -1;
    for (size_t i = 0; i < tabWidths_.size(); ++i) {
        if (TabBounds(i).Contains(local)) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) return false;
    // Right-click selects first, like every tab strip: the bulk commands act on the
    // selection, so the page's ViewModel needs no "which tab" argument.
    SetSelectedIndex(index);
    ShowContextMenu(index, ToWindow(local));
    return true;
}

void TabView::OnPointerDown(const Point& local) {
    if (local.y < bounds_.y || local.y >= bounds_.y + kTabHeight) return;
    for (size_t i = 0; i < tabWidths_.size(); ++i) {
        if (!TabBounds(i).Contains(local)) continue;
        // Pressing the × must not change the selection.
        if (!CloseButtonBounds(i).Contains(local)) SetSelectedIndex(static_cast<int>(i));
        return;
    }
}

void TabView::PushAddCommand() {
    if (!AddButtonVisible() || slotAddCommand_ < 0) return;
    auto cmd = Get<RefPtr>(slotAddCommand_);
    if (!cmd) return;
    if (auto* relay = dynamic_cast<ICommand*>(cmd.get())) {
        if (relay->CanExecute()) relay->Execute();
    }
}

bool TabView::OnKeyDown(int vk) { return OnKeyDown(vk, 0); }

bool TabView::OnKeyDown(int vk, int modifiers) {
    const int count = static_cast<int>(ItemCount());
    if (count == 0) return Widget::OnKeyDown(vk);
    const bool ctrlTab = vk == KeyTab && (modifiers & ModCtrl) != 0;
    if (vk == KeyLeft || vk == KeyRight || ctrlTab) {
        int step = (vk == KeyRight) ? 1 : -1;
        if (ctrlTab) step = (modifiers & ModShift) ? -1 : 1;
        int next = selectedIndex_ + step;
        if (next < 0) next = count - 1;
        if (next >= count) next = 0;
        SetSelectedIndex(next);
        return true;
    }
    // Do not call Widget's modifier-aware overload: its default forwards to the
    // single-argument virtual, which would recurse back into this method.
    return Widget::OnKeyDown(vk);
}

// ---------------------------------------------------------------------------
// StatusBar
// ---------------------------------------------------------------------------
namespace {
// HorizontalAlignment / VerticalAlignment enum values, as registered by
// AddLayoutProps: 0 Stretch, 1 Left/Top, 2 Center, 3 Right/Bottom.
constexpr int kAlignRight = 3;
constexpr int kAlignCenter = 2;
constexpr int kAlignBottom = 3;
constexpr float kStatusMinHeight = 18.0f;
constexpr float kStatusSeparatorInset = 4.0f;

int AlignOf(const Widget& widget, const char* property) {
    const int slot = widget.SlotOf(property);
    return slot >= 0 ? widget.Get<int>(slot) : 0;
}
} // namespace

Size StatusBar::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const float innerW = std::max(0.0f, available.w - margin.H() - pad.H());
    const float innerH = std::max(0.0f, available.h - margin.V() - pad.V());
    float contentW = 0.0f;
    float contentH = 0.0f;
    bool first = true;
    for (auto& c : LayoutChildren()) {
        const Size s = c->MeasureCached(Size{innerW, innerH});
        if (!first) contentW += spacing;
        first = false;
        contentW += s.w;
        contentH = std::max(contentH, s.h);
    }
    // An empty strip still needs to look like a strip: a window with no status text
    // yet must not collapse its bottom edge to nothing.
    if (contentH <= 0.0f) contentH = kStatusMinHeight;
    desired_ = Size{contentW + pad.H() + margin.H(), contentH + pad.V() + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void StatusBar::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const Rect content{finalRect.x + margin.l + pad.l, finalRect.y + margin.t + pad.t,
                       std::max(0.0f, finalRect.w - margin.H() - pad.H()),
                       std::max(0.0f, finalRect.h - margin.V() - pad.V())};
    const auto kids = LayoutChildren();
    segments_.assign(kids.size(), Rect{});

    std::vector<size_t> left;
    std::vector<size_t> right;
    left.reserve(kids.size());
    for (size_t i = 0; i < kids.size(); ++i) {
        if (AlignOf(*kids[i], "HorizontalAlignment") == kAlignRight) right.push_back(i);
        else left.push_back(i);
    }

    const auto place = [&](size_t index, float x, float w) {
        Widget* child = kids[index].get();
        const int vAlign = AlignOf(*child, "VerticalAlignment");
        const float wantH = child->DesiredSize().h;
        const float h = vAlign == 0 ? content.h : std::min(wantH, content.h);
        float y = content.y;
        if (vAlign == kAlignCenter) y += (content.h - h) * 0.5f;
        else if (vAlign == kAlignBottom) y += content.h - h;
        segments_[index] = Rect{x, y, std::max(0.0f, w), h};
        child->ArrangeCached(segments_[index]);
    };

    // The right group is packed from the right edge FIRST, so a narrow window
    // squeezes the words on the left rather than the counters on the right: the eye
    // reads a status line left to right, and losing the tail is what feels broken.
    float rightEdge = content.x + content.w;
    for (size_t k = right.size(); k-- > 0;) {
        if (k + 1 < right.size()) rightEdge -= spacing;
        const float want = kids[right[k]]->DesiredSize().w;
        const float w = std::min(want, std::max(0.0f, rightEdge - content.x));
        rightEdge -= w;
        place(right[k], rightEdge, w);
    }

    // Whatever the right group left over is the left group's budget. A segment wider
    // than its share keeps its left edge and is clipped on the right, which is what
    // makes a TextBlock with TextTrimming ellipsise instead of overflowing.
    float leftEnd = content.x + content.w;
    if (!right.empty()) leftEnd = rightEdge - (left.empty() ? 0.0f : spacing);
    float x = content.x;
    for (size_t k = 0; k < left.size(); ++k) {
        if (k > 0) x += spacing;
        const float want = kids[left[k]]->DesiredSize().w;
        const float w = std::min(want, std::max(0.0f, leftEnd - x));
        place(left[k], x, w);
        x += w;
    }
}

Rect StatusBar::SegmentBounds(size_t index) const {
    return index < segments_.size() ? segments_[index] : Rect{};
}

void StatusBar::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0.0f || box.h <= 0.0f) return;

    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0.0f) ctx.FillRect(box, bg);

    const Color border = ResolveColor(Get<Color>(SlotOf("BorderBrush")), palette);
    const Thickness thickness = Get<Thickness>(SlotOf("BorderThickness"));
    if (border.a > 0.0f) {
        // Per-edge fills, the same rule Border uses: a status strip separates itself
        // from the page with one hairline ("0,1,0,0"), and PaintCtx has no per-edge
        // stroke primitive.
        if (thickness.t > 0) ctx.FillRect(Rect{box.x, box.y, box.w, thickness.t}, border);
        if (thickness.b > 0)
            ctx.FillRect(Rect{box.x, box.y + box.h - thickness.b, box.w, thickness.b}, border);
        if (thickness.l > 0) ctx.FillRect(Rect{box.x, box.y, thickness.l, box.h}, border);
        if (thickness.r > 0)
            ctx.FillRect(Rect{box.x + box.w - thickness.r, box.y, thickness.r, box.h}, border);
    }

    if (!Get<bool>(SlotOf("ShowSeparators"))) return;
    const Color separator = ResolveColor(Get<Color>(SlotOf("SeparatorBrush")), palette);
    if (separator.a <= 0.0f || box.h < kStatusSeparatorInset * 3.0f) return;
    for (size_t i = 1; i < segments_.size(); ++i) {
        const Rect& prev = segments_[i - 1];
        const Rect& cur = segments_[i];
        // A zero-width segment (the strip ran out of room) leaves no gap to fill, and
        // a segment declared after a right-aligned one can sit to its LEFT -- neither
        // is a divider.
        if (prev.w <= 0.0f || cur.w <= 0.0f) continue;
        const float gap = cur.x - prev.Right();
        if (gap <= 0.0f) continue;
        const float x = prev.Right() + gap * 0.5f;
        ctx.DrawLine(Point{x, box.y + kStatusSeparatorInset},
                     Point{x, box.y + box.h - kStatusSeparatorInset}, separator, 1.0f);
    }
}

// ---------------------------------------------------------------------------
// FindReplaceBar
// ---------------------------------------------------------------------------
namespace {
// A TextBox that lets unhandled keys bubble to the bar that composed it.
//
// The host delivers WM_KEYDOWN to the focused widget only, then to the accelerator
// table, so a composed strip would never see Escape unless the field it created
// passes it on. Escape belongs to the strip, not to the field: a find bar that
// needs a click on its x to go away is the behaviour users complain about.
//
// The MODIFIER-AWARE overload is the one the host calls, and TextBox overrides it
// itself -- overriding only the one-argument version compiled and passed a test that
// called that version directly, while the real key path never reached it. Both
// entries funnel into the two-argument one, so this single override covers both.
class FindFieldBox final : public TextBox {
public:
    bool OnKeyDown(int vk, int modifiers) override {
        if (TextBox::OnKeyDown(vk, modifiers)) return true;
        Widget* bar = Parent();
        return bar != nullptr && bar->OnKeyDown(vk);
    }
};

// Writes one property of a composed child. A missing slot is ignored rather than
// asserted, so the bar survives a child type that loses a property.
void StyleChild(Widget& child, const char* property, const Value& value) {
    const int slot = child.SlotOf(property);
    if (slot >= 0) child.SetSlotValue(slot, value);
}

Value SolidThemeColor(Token token) { return Value::MakeColor(Color{0, 0, 0, 1, token}); }
Value BackdropColor(Token token) { return Value::MakeColor(Color{0, 0, 0, 0, token}); }

bool IsStretch(const Widget& widget) {
    const int slot = widget.SlotOf("HorizontalAlignment");
    return slot < 0 || widget.Get<int>(slot) == 0;
}
} // namespace

FindReplaceBar::FindReplaceBar() {
    BindType(TypeRegistry::Instance().Find("wui/FindReplaceBar"));
    slotQuery_ = SlotOf("Query");
    slotReplacement_ = SlotOf("Replacement");
    slotMatchCase_ = SlotOf("MatchCase");
    slotWholeWord_ = SlotOf("WholeWord");
    slotUseRegex_ = SlotOf("UseRegex");
    slotShowReplace_ = SlotOf("ShowReplace");
    slotReadOnly_ = SlotOf("IsReadOnly");
    slotStatusText_ = SlotOf("StatusText");
    slotStatusBrush_ = SlotOf("StatusForeground");
    slotReplaceText_ = SlotOf("ReplaceText");
    slotReplaceAllText_ = SlotOf("ReplaceAllText");
    slotFindPrev_ = SlotOf("FindPreviousCommand");
    slotFindNext_ = SlotOf("FindNextCommand");
    slotReplace_ = SlotOf("ReplaceCommand");
    slotReplaceAll_ = SlotOf("ReplaceAllCommand");
    slotClose_ = SlotOf("CloseCommand");
    BuildChildren();
    ApplyShowReplace();
    ApplyReadOnly();
}

void FindReplaceBar::BuildChildren() {
    // The query field is the real TextBox: IME, selection, clipboard, caret and
    // EnterCommand come for free, and there is no second text-editing
    // implementation to keep in step.
    auto field = std::make_shared<FindFieldBox>();
    BindWidgetType(*field, "wui/TextBox");
    AddChild(field);
    queryBox_ = field.get();
    StyleChild(*queryBox_, "FontSize", Value::Number(12));
    StyleChild(*queryBox_, "Height", Value::Number(26));
    StyleChild(*queryBox_, "MinWidth", Value::Number(120));
    StyleChild(*queryBox_, "Padding", Value::MakeThickness(Thickness{8, 4, 8, 4}));
    StyleChild(*queryBox_, "VerticalAlignment", Value::Enum(kAlignCenter));

    // Fixed-size affordances: 28 wide is one glyph plus its padding, and the same
    // size for every one of them keeps the row on one rhythm.
    const auto makeToggle = [this](const wchar_t* label) -> Widget* {
        WidgetPtr button = CreateWidget("wui/ToggleButton");
        if (!button) return nullptr;
        AddChild(button);
        StyleChild(*button, "Content", Value::Text(label));
        StyleChild(*button, "Width", Value::Number(28));
        StyleChild(*button, "Height", Value::Number(24));
        StyleChild(*button, "FontSize", Value::Number(11));
        StyleChild(*button, "Padding", Value::MakeThickness(Thickness{0, 0, 0, 0}));
        StyleChild(*button, "CornerRadius", Value::Number(4));
        StyleChild(*button, "Background", BackdropColor(Token::ControlFill));
        StyleChild(*button, "Foreground", SolidThemeColor(Token::TextPrimary));
        StyleChild(*button, "BorderThickness", Value::MakeThickness(Thickness{0, 0, 0, 0}));
        StyleChild(*button, "HorizontalAlignment", Value::Enum(1));
        StyleChild(*button, "VerticalAlignment", Value::Enum(kAlignCenter));
        return button.get();
    };
    const auto makeButton = [this](const wchar_t* label, float width) -> Widget* {
        WidgetPtr button = CreateWidget("wui/Button");
        if (!button) return nullptr;
        AddChild(button);
        StyleChild(*button, "Content", Value::Text(label));
        if (width > 0.0f) StyleChild(*button, "Width", Value::Number(width));
        StyleChild(*button, "Height", Value::Number(24));
        StyleChild(*button, "FontSize", Value::Number(11));
        StyleChild(*button, "Padding", Value::MakeThickness(Thickness{8, 0, 8, 0}));
        StyleChild(*button, "CornerRadius", Value::Number(4));
        StyleChild(*button, "Background", BackdropColor(Token::ControlFill));
        StyleChild(*button, "Foreground", SolidThemeColor(Token::TextPrimary));
        StyleChild(*button, "BorderThickness", Value::MakeThickness(Thickness{0, 0, 0, 0}));
        StyleChild(*button, "HorizontalAlignment", Value::Enum(1));
        StyleChild(*button, "VerticalAlignment", Value::Enum(kAlignCenter));
        return button.get();
    };

    // Declaration order IS the visual order: the strip arranges its children left to
    // right and only stretches the ones that asked to stretch (the two fields).
    caseToggle_ = makeToggle(L"Aa");
    wordToggle_ = makeToggle(L"W");
    regexToggle_ = makeToggle(L".*");
    prevButton_ = makeButton(L"\u2039", 26);
    nextButton_ = makeButton(L"\u203A", 26);

    WidgetPtr label = CreateWidget("wui/TextBlock");
    if (label) {
        AddChild(label);
        statusLabel_ = label.get();
        StyleChild(*statusLabel_, "FontSize", Value::Number(11));
        StyleChild(*statusLabel_, "Foreground", SolidThemeColor(Token::TextSecondary));
        StyleChild(*statusLabel_, "TextTrimming", Value::Enum(1));
        StyleChild(*statusLabel_, "HorizontalAlignment", Value::Enum(1));
        StyleChild(*statusLabel_, "VerticalAlignment", Value::Enum(kAlignCenter));
        // Collapsed while empty: a status that has nothing to say must not reserve a
        // slot in the row and push the buttons around.
        StyleChild(*statusLabel_, "Visibility", Value::Enum(1));
    }

    WidgetPtr replacement = std::make_shared<FindFieldBox>();
    BindWidgetType(*replacement, "wui/TextBox");
    AddChild(replacement);
    replacementBox_ = static_cast<TextBox*>(replacement.get());
    StyleChild(*replacementBox_, "FontSize", Value::Number(12));
    StyleChild(*replacementBox_, "Height", Value::Number(26));
    StyleChild(*replacementBox_, "MinWidth", Value::Number(100));
    StyleChild(*replacementBox_, "Padding", Value::MakeThickness(Thickness{8, 4, 8, 4}));
    StyleChild(*replacementBox_, "VerticalAlignment", Value::Enum(kAlignCenter));

    replaceButton_ = makeButton(
        slotReplaceText_ >= 0 ? Get<std::wstring>(slotReplaceText_).c_str() : L"Replace", 0.0f);
    replaceAllButton_ = makeButton(
        slotReplaceAllText_ >= 0 ? Get<std::wstring>(slotReplaceAllText_).c_str() : L"All", 0.0f);
    closeButton_ = makeButton(L"\u2715", 26);

    // Mirror the inputs back out. Without these the bar would publish a Query nobody
    // typed into and a MatchCase nobody switched.
    queryRelay_.fn = [this](int, const Value& value) {
        if (syncing_ || value.type != VType::Text) return;
        if (slotQuery_ < 0 || value.text == Get<std::wstring>(slotQuery_)) return;
        SetSlotValue(slotQuery_, value);
    };
    replacementRelay_.fn = [this](int, const Value& value) {
        if (syncing_ || value.type != VType::Text) return;
        if (slotReplacement_ < 0 || value.text == Get<std::wstring>(slotReplacement_)) return;
        SetSlotValue(slotReplacement_, value);
    };
    caseRelay_.fn = [this](int, const Value& value) {
        if (syncing_ || value.type != VType::Bool) return;
        if (slotMatchCase_ < 0 || value.flag == Get<bool>(slotMatchCase_)) return;
        SetSlotValue(slotMatchCase_, value);
    };
    wordRelay_.fn = [this](int, const Value& value) {
        if (syncing_ || value.type != VType::Bool) return;
        if (slotWholeWord_ < 0 || value.flag == Get<bool>(slotWholeWord_)) return;
        SetSlotValue(slotWholeWord_, value);
    };
    regexRelay_.fn = [this](int, const Value& value) {
        if (syncing_ || value.type != VType::Bool) return;
        if (slotUseRegex_ < 0 || value.flag == Get<bool>(slotUseRegex_)) return;
        SetSlotValue(slotUseRegex_, value);
    };
    if (queryBox_) queryBox_->AddSlotObserver(queryBox_->SlotOf("Text"), &queryRelay_);
    if (replacementBox_)
        replacementBox_->AddSlotObserver(replacementBox_->SlotOf("Text"), &replacementRelay_);
    if (caseToggle_) caseToggle_->AddSlotObserver(caseToggle_->SlotOf("IsChecked"), &caseRelay_);
    if (wordToggle_) wordToggle_->AddSlotObserver(wordToggle_->SlotOf("IsChecked"), &wordRelay_);
    if (regexToggle_) regexToggle_->AddSlotObserver(regexToggle_->SlotOf("IsChecked"), &regexRelay_);
}

void FindReplaceBar::PushToChild(Widget* child, const char* property, const Value& value) {
    if (child == nullptr) return;
    StyleChild(*child, property, value);
}

void FindReplaceBar::ApplyShowReplace() {
    const bool show = slotShowReplace_ >= 0 && Get<bool>(slotShowReplace_);
    const Value visibility = Value::Enum(show ? 0 : 1);
    PushToChild(replacementBox_, "Visibility", visibility);
    PushToChild(replaceButton_, "Visibility", visibility);
    PushToChild(replaceAllButton_, "Visibility", visibility);
    Invalidate(AffectsMeasure | AffectsRender);
}

void FindReplaceBar::ApplyReadOnly() {
    const bool readOnly = slotReadOnly_ >= 0 && Get<bool>(slotReadOnly_);
    const Value enabled = Value::Bool(!readOnly);
    // The query stays usable: searching a read-only document is fine, replacing it
    // is not, and greying the field would say otherwise.
    PushToChild(replacementBox_, "IsEnabled", enabled);
    PushToChild(replaceButton_, "IsEnabled", enabled);
    PushToChild(replaceAllButton_, "IsEnabled", enabled);
    Invalidate(AffectsRender);
}

void FindReplaceBar::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (syncing_) return;
    // A child notification must not bounce back in while we are pushing into it.
    syncing_ = true;
    if (slot == slotQuery_) {
        if (value.type == VType::Text) PushToChild(queryBox_, "Text", value);
    } else if (slot == slotReplacement_) {
        if (value.type == VType::Text) PushToChild(replacementBox_, "Text", value);
    } else if (slot == slotMatchCase_) {
        PushToChild(caseToggle_, "IsChecked", value);
    } else if (slot == slotWholeWord_) {
        PushToChild(wordToggle_, "IsChecked", value);
    } else if (slot == slotUseRegex_) {
        PushToChild(regexToggle_, "IsChecked", value);
    } else if (slot == slotShowReplace_) {
        ApplyShowReplace();
    } else if (slot == slotReadOnly_) {
        ApplyReadOnly();
    } else if (slot == slotStatusText_) {
        const bool empty = value.type != VType::Text || value.text.empty();
        PushToChild(statusLabel_, "Text", value);
        PushToChild(statusLabel_, "Visibility", Value::Enum(empty ? 1 : 0));
    } else if (slot == slotStatusBrush_) {
        PushToChild(statusLabel_, "Foreground", value);
    } else if (slot == slotReplaceText_) {
        // The two labels are properties, not literals: a Chinese page wants 替换,
        // and a control that hard-codes its own language cannot be used there.
        PushToChild(replaceButton_, "Content", value);
    } else if (slot == slotReplaceAllText_) {
        PushToChild(replaceAllButton_, "Content", value);
    } else if (slot == slotFindNext_) {
        PushToChild(nextButton_, "Command", value);
        // Enter in the query field runs the same command and KEEPS focus, which is
        // what makes a search box cycle hits instead of leaving the field.
        PushToChild(queryBox_, "EnterCommand", value);
    } else if (slot == slotFindPrev_) {
        PushToChild(prevButton_, "Command", value);
    } else if (slot == slotReplace_) {
        PushToChild(replaceButton_, "Command", value);
        PushToChild(replacementBox_, "EnterCommand", value);
    } else if (slot == slotReplaceAll_) {
        PushToChild(replaceAllButton_, "Command", value);
    } else if (slot == slotClose_) {
        PushToChild(closeButton_, "Command", value);
    }
    syncing_ = false;
}

bool FindReplaceBar::OnKeyDown(int vk) {
    if (vk != KeyEscape) return false;
    InvokeCommand(slotClose_);
    return true;
}

bool FindReplaceBar::InvokeCommand(int slot) {
    if (slot < 0) return false;
    RefPtr ref = Get<RefPtr>(slot);
    auto* command = dynamic_cast<ICommand*>(ref.get());
    if (command == nullptr || !command->CanExecute()) return false;
    command->Execute();
    return true;
}

Size FindReplaceBar::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const float innerW = std::max(0.0f, available.w - margin.H() - pad.H());
    const float innerH = std::max(0.0f, available.h - margin.V() - pad.V());
    float fixedW = 0.0f;
    float flexibleMin = 0.0f;
    float maxH = 0.0f;
    int count = 0;
    for (auto& c : LayoutChildren()) {
        const Size s = c->MeasureCached(Size{innerW, innerH});
        if (count > 0) fixedW += spacing;
        ++count;
        if (IsStretch(*c)) flexibleMin += s.w;
        else fixedW += s.w;
        maxH = std::max(maxH, s.h);
    }
    if (maxH <= 0.0f) maxH = 26.0f;
    desired_ = Size{fixedW + flexibleMin + pad.H() + margin.H(), maxH + pad.V() + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void FindReplaceBar::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float spacing = Get<float>(SlotOf("Spacing"));
    const Rect content{finalRect.x + margin.l + pad.l, finalRect.y + margin.t + pad.t,
                       std::max(0.0f, finalRect.w - margin.H() - pad.H()),
                       std::max(0.0f, finalRect.h - margin.V() - pad.V())};
    const auto kids = LayoutChildren();

    float fixedW = 0.0f;
    int stretches = 0;
    for (auto& c : kids) {
        if (IsStretch(*c)) ++stretches;
        else fixedW += c->DesiredSize().w;
    }
    // The two fields share whatever the buttons leave. Sharing equally (rather than
    // "the first one grows") keeps the find box from swallowing the replace box when
    // the window is wide, and both shrink together when it is narrow.
    const float gaps = kids.empty() ? 0.0f : spacing * static_cast<float>(kids.size() - 1);
    const float share = stretches > 0
                            ? std::max(0.0f, (content.w - fixedW - gaps) / static_cast<float>(stretches))
                            : 0.0f;
    float x = content.x;
    for (size_t i = 0; i < kids.size(); ++i) {
        Widget* child = kids[i].get();
        float w = IsStretch(*child) ? share : child->DesiredSize().w;
        w = std::min(w, std::max(0.0f, content.Right() - x));
        const float h = std::min(child->DesiredSize().h, content.h);
        const float y = content.y + (content.h - h) * 0.5f;
        child->ArrangeCached(Rect{x, y, w, h});
        x += w + spacing;
    }
}

void FindReplaceBar::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0.0f || box.h <= 0.0f) return;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0.0f) ctx.FillRect(box, bg);
    const Color border = ResolveColor(Get<Color>(SlotOf("BorderBrush")), palette);
    const Thickness thickness = Get<Thickness>(SlotOf("BorderThickness"));
    if (border.a <= 0.0f) return;
    if (thickness.t > 0) ctx.FillRect(Rect{box.x, box.y, box.w, thickness.t}, border);
    if (thickness.b > 0)
        ctx.FillRect(Rect{box.x, box.y + box.h - thickness.b, box.w, thickness.b}, border);
    if (thickness.l > 0) ctx.FillRect(Rect{box.x, box.y, thickness.l, box.h}, border);
    if (thickness.r > 0)
        ctx.FillRect(Rect{box.x + box.w - thickness.r, box.y, thickness.r, box.h}, border);
}

// ===========================================================================
// Application shell: MenuBar, CommandBar, ContentDialog
//
// These three all need the SAME missing thing -- a layer that draws above the
// document -- so they are grouped rather than scattered through the file. Their
// common shape: they live in the layout (so they reserve space), but what they
// open does not.
// ===========================================================================

// ---------------------------------------------------------------------------
// MenuBar
// ---------------------------------------------------------------------------
namespace {
constexpr float kMenuBarHeight = 34.0f;
constexpr float kMenuTitlePad = 14.0f;
} // namespace

MenuBar::MenuBar() {
    BindType(TypeRegistry::Instance().Find("wui/MenuBar"));
}

MenuBar::~MenuBar() {
    // The overlay is owned by the root, which may already be gone; clearing our
    // pointer before the layer dies keeps a repaint during teardown from reading
    // freed memory.
    if (layer_) {
        Widget* root = Root();
        if (root && root->Overlay() == layer_) root->SetOverlay(nullptr);
    }
}

std::vector<MenuBarItem*> MenuBar::Items() const {
    std::vector<MenuBarItem*> out;
    for (const auto& c : children_) {
        if (auto* item = dynamic_cast<MenuBarItem*>(c.get())) out.push_back(item);
    }
    return out;
}

void MenuBar::UpdateWidths() {
    const std::vector<MenuBarItem*> items = Items();
    titleWidths_.resize(items.size());
    for (size_t i = 0; i < items.size(); ++i) {
        // Hold the title in a local: MenuTitle() returns by value, and calling it
        // twice per title (once to measure, once to draw) would allocate twice in
        // the common path.
        const std::wstring title = items[i]->MenuTitle();
        float w = kMenuTitlePad * 2;
        if (ITextService* svc = TextSystem::Get()) {
            w += svc->Measure(title, 13.0f, WeightNormal).w;
        } else {
            w += static_cast<float>(title.size()) * 13.0f * 0.55f;
        }
        titleWidths_[i] = w;
    }
}

Size MenuBar::Measure(const Size& available) {
    UpdateWidths();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float explicitH = Get<float>(SlotOf("Height"));
    const float h = explicitH > 0 ? explicitH : kMenuBarHeight;
    float w = margin.H();
    for (float tw : titleWidths_) w += tw;
    desired_ = Size{available.w > 0 ? available.w : w, h + margin.V()};
    ApplySizeConstraints();
    for (auto& c : children_) c->MeasureCached(Size{0, h});
    return desired_;
}

void MenuBar::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    float x = finalRect.x + margin.l;
    const float y = finalRect.y + margin.t;
    const float h = std::max(0.0f, finalRect.h - margin.V());
    for (size_t i = 0; i < children_.size(); ++i) {
        // The bar's children are not drawn; they own the item models and are given
        // the title's rect so a templated item can use it later.
        const float w = i < titleWidths_.size() ? titleWidths_[i] : 0.0f;
        children_[i]->ArrangeCached(Rect{x, y, w, h});
        x += w;
    }
}

Rect MenuBar::TitleBounds(size_t index) const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    float x = bounds_.x + margin.l;
    for (size_t i = 0; i < index && i < titleWidths_.size(); ++i) x += titleWidths_[i];
    const float w = index < titleWidths_.size() ? titleWidths_[index] : 0.0f;
    return Rect{x, bounds_.y + margin.t, w, std::max(0.0f, bounds_.h - margin.V())};
}

void MenuBar::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) {
        ctx.FillRect(bounds_, bg);
    } else {
        // With no background the bar still needs to be separated from the page,
        // otherwise the titles appear to float in the content.
        const Color line = palette.colors[static_cast<int>(Token::CardBorder)];
        ctx.FillRect(Rect{bounds_.x, bounds_.y + bounds_.h - 1.0f, bounds_.w, 1.0f},
                     Color{line.r, line.g, line.b, 0.7f});
    }

    const Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    const Color accent = palette.colors[static_cast<int>(Token::Accent)];
    const std::vector<MenuBarItem*> items = Items();
    for (size_t i = 0; i < items.size(); ++i) {
        const Rect title = TitleBounds(i);
        const bool isOpen = static_cast<int>(i) == openIndex_;
        if (isOpen) {
            ctx.FillRoundRect(Rect{title.x + 2, title.y + 4, title.w - 4, title.h - 8}, 4.0f,
                              palette.colors[static_cast<int>(Token::ControlFillHover)]);
        }
        ctx.DrawText(items[i]->MenuTitle(), title, fg, 13.0f, WeightNormal, TextAlign::Center);
        if (isOpen) {
            ctx.FillRect(Rect{title.x + 6.0f, title.y + title.h - 4.0f, title.w - 12.0f, 2.0f},
                         accent);
        }
    }
}

Widget* MenuBar::HitTest(const Point& p) { return bounds_.Contains(p) ? this : nullptr; }

void MenuBar::OnPointerDown(const Point& local) {
    const std::vector<MenuBarItem*> items = Items();
    for (size_t i = 0; i < items.size(); ++i) {
        if (TitleBounds(i).Contains(local)) {
            if (openIndex_ == static_cast<int>(i)) CloseMenu();
            else OpenMenu(i);
            return;
        }
    }
    CloseMenu();
}

void MenuBar::OnPointerMove(const Point& local) {
    // Once a menu is open, sliding across the titles switches menus without a
    // click. This is the behaviour that makes a menu bar feel native.
    if (openIndex_ < 0) return;
    const std::vector<MenuBarItem*> items = Items();
    for (size_t i = 0; i < items.size(); ++i) {
        if (TitleBounds(i).Contains(local)) {
            if (openIndex_ != static_cast<int>(i)) OpenMenu(i);
            return;
        }
    }
}

void MenuBar::OpenMenu(size_t index) {
    const std::vector<MenuBarItem*> items = Items();
    if (index >= items.size()) return;
    // Rebuilding on every open is what keeps enabled state honest: a menu built
    // once at load would show "Save" clickable with nothing to save.
    std::vector<PopupMenuItem> model = items[index]->BuildItems();
    RefreshMenuEnabled(model);
    if (model.empty()) return;

    const Rect title = TitleBounds(index);
    auto layer = MakeMenuLayer(std::move(model), ToWindow(Point{title.x, title.y + title.h}),
                               [this] { CloseMenu(); });
    SetMenuHoverOnOpen(layer.get(), true);
    // Release the previous layer only NOW, at a safe point: the previous close
    // retired it precisely so this could not happen while its stack frame lived.
    retiredLayer_.reset();
    ownedLayer_ = std::move(layer);
    layer_ = ownedLayer_.get();
    openIndex_ = static_cast<int>(index);
    SetOverlay(layer_);
    Invalidate(AffectsRender);
}

void MenuBar::RetireLayer() {
    if (!ownedLayer_) return;
    // Do not free it here: CloseMenu may be running inside this very object's
    // OnPointerDown. Handing ownership to retiredLayer_ keeps the object alive until
    // the next open (or destruction), by which time no frame of ours is on the stack.
    retiredLayer_ = std::move(ownedLayer_);
    layer_ = nullptr;
}

void MenuBar::CloseMenu() {
    if (openIndex_ < 0 && !layer_) return;
    openIndex_ = -1;
    // Clear the root's overlay BEFORE retiring the layer: a repaint in between would
    // otherwise call into a layer that is on its way out.
    if (layer_) {
        if (Widget* root = Root()) {
            if (root->Overlay() == layer_) root->SetOverlay(nullptr);
        }
        RetireLayer();
    }
    Invalidate(AffectsRender);
}

// ---------------------------------------------------------------------------
// MenuBarItem / MenuFlyout / item leaves
// ---------------------------------------------------------------------------
Size MenuBarItem::Measure(const Size& available) {
    (void)available;
    desired_ = Size{0, 0};
    return desired_;
}

Size MenuFlyout::Measure(const Size& available) {
    (void)available;
    desired_ = Size{0, 0};
    return desired_;
}

std::vector<PopupMenuItem> MenuFlyout::BuildItems() {
    std::vector<PopupMenuItem> out;
    for (const auto& child : children_) {
        if (auto* item = dynamic_cast<MenuFlyoutItem*>(child.get())) {
            out.push_back(item->Build());
        } else if (auto* sub = dynamic_cast<MenuFlyoutSubItem*>(child.get())) {
            out.push_back(sub->Build());
        } else if (dynamic_cast<MenuFlyoutSeparator*>(child.get())) {
            PopupMenuItem sep;
            sep.kind = PopupMenuItem::Kind::Separator;
            out.push_back(std::move(sep));
        }
    }
    return out;
}

std::vector<PopupMenuItem> MenuBarItemImpl::BuildItems() {
    for (const auto& child : children_) {
        if (auto* flyout = dynamic_cast<MenuFlyout*>(child.get())) return flyout->BuildItems();
    }
    return {};
}

Size MenuFlyoutItem::Measure(const Size& available) {
    (void)available;
    desired_ = Size{0, 0};
    return desired_;
}

PopupMenuItem MenuFlyoutItem::Build() {
    PopupMenuItem item;
    item.text = Get<std::wstring>(SlotOf("Text"));
    item.hint = Get<std::wstring>(SlotOf("Hint"));
    item.icon = WideToUtf8(Get<std::wstring>(SlotOf("Icon")));
    item.command = Get<RefPtr>(SlotOf("Command"));
    item.checked = Get<bool>(SlotOf("IsChecked"));
    item.kind = Get<int>(SlotOf("Kind")) == 1 ? PopupMenuItem::Kind::Toggle
                                              : PopupMenuItem::Kind::Command;
    return item;
}

Size MenuFlyoutSeparator::Measure(const Size& available) {
    (void)available;
    desired_ = Size{0, 0};
    return desired_;
}

Size MenuFlyoutSubItem::Measure(const Size& available) {
    (void)available;
    desired_ = Size{0, 0};
    return desired_;
}

PopupMenuItem MenuFlyoutSubItem::Build() {
    PopupMenuItem item;
    item.kind = PopupMenuItem::Kind::Submenu;
    item.text = Get<std::wstring>(SlotOf("Text"));
    for (const auto& child : children_) {
        if (auto* flyout = dynamic_cast<MenuFlyout*>(child.get())) {
            item.children = flyout->BuildItems();
            break;
        }
    }
    return item;
}

// ---------------------------------------------------------------------------
// AppBarButton
// ---------------------------------------------------------------------------
namespace {
constexpr float kAppBarButtonHeight = 32.0f;
constexpr float kAppBarIconOnly = 38.0f;
constexpr float kAppBarSeparatorWidth = 13.0f;
} // namespace

bool AppBarButton::IsSeparator() const {
    const int slot = SlotOf("IsSeparator");
    return slot >= 0 && Get<bool>(slot);
}

float AppBarButton::ToolbarWidth() const {
    if (IsSeparator()) return kAppBarSeparatorWidth;
    const std::wstring label = Get<std::wstring>(SlotOf("Label"));
    if (label.empty()) return kAppBarIconOnly;
    // The icon gutter (8 for inset + 16 for the glyph + 2 breathing room) plus the
    // label plus the same inset on the right. Computing this from the same numbers
    // OnPaint uses is what keeps a label from wrapping inside its own button: the
    // first version reserved only 16 px for the gutter while the paint path started
    // the label at 26, so "Reopen" wrapped to "Reo/pen".
    constexpr float kIconGutter = 26.0f; // 8 inset + 16 glyph + 2 gap
    constexpr float kTrailing = 8.0f;
    // Measured at the control's own FontSize, so a style that shrinks the text also
    // shrinks the button instead of leaving it padded out for text that is no
    // longer there.
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float labelW = static_cast<float>(label.size()) * fontSize * 0.55f;
    if (ITextService* svc = TextSystem::Get()) labelW = svc->Measure(label, fontSize, WeightNormal).w;
    return std::max(kAppBarIconOnly, kIconGutter + labelW + kTrailing);
}

Size AppBarButton::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    desired_ = Size{ToolbarWidth() + margin.H(), kAppBarButtonHeight + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void AppBarButton::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    if (IsSeparator()) {
        const float cx = bounds_.x + bounds_.w * 0.5f;
        const Color line = palette.colors[static_cast<int>(Token::CardBorder)];
        ctx.FillRect(Rect{cx, bounds_.y + 4.0f, 1.0f, std::max(0.0f, bounds_.h - 8.0f)}, line);
        return;
    }
    const bool enabled = Get<bool>(SlotOf("IsEnabled"));
    if (enabled && (hovered_ || pressed_)) {
        ctx.FillRoundRect(Rect{bounds_.x, bounds_.y, bounds_.w, bounds_.h}, 4.0f,
                          palette.colors[static_cast<int>(
                              pressed_ ? Token::ControlFillPressed : Token::ControlFillHover)]);
    }
    const Color fg = enabled ? palette.colors[static_cast<int>(Token::TextPrimary)]
                             : palette.colors[static_cast<int>(Token::TextDisabled)];

    const std::wstring icon = Get<std::wstring>(SlotOf("Icon"));
    const std::wstring label = Get<std::wstring>(SlotOf("Label"));
    if (label.empty()) {
        if (!icon.empty()) {
            ctx.DrawText(icon, bounds_, fg, 15.0f, WeightNormal, TextAlign::Center);
        }
        return;
    }
    // Icon and label share the row; the label is small so the toolbar stays a bar
    // rather than growing into a second menu. Both sizes follow FontSize so a style
    // can shrink the whole button, not just its label.
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const Color labelFg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    const Color iconFg = enabled ? fg : labelFg;
    ctx.DrawText(icon, Rect{bounds_.x + 8.0f, bounds_.y, 16.0f, bounds_.h},
                 enabled ? iconFg : fg, fontSize + 2.0f, WeightNormal, TextAlign::Center);
    ctx.DrawText(label, Rect{bounds_.x + 26.0f, bounds_.y,
                             std::max(0.0f, bounds_.w - 30.0f), bounds_.h},
                 enabled ? labelFg : fg, fontSize, WeightNormal, TextAlign::Left);
}

Widget* AppBarButton::HitTest(const Point& p) {
    if (IsSeparator()) return nullptr;     // cannot be clicked
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr; // disabled = not a hit
    return bounds_.Contains(p) ? this : nullptr;
}

void AppBarButton::OnPointerDown(const Point& local) { (void)local; }

void AppBarButton::OnPointerUp(const Point& local) {
    if (bounds_.Contains(local)) Invoke();
}

void AppBarButton::Invoke() {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    auto command = Get<RefPtr>(SlotOf("Command"));
    if (!command) return;
    if (auto* cmd = dynamic_cast<ICommand*>(command.get())) {
        if (cmd->CanExecute()) cmd->Execute();
    }
}

bool AppBarButton::OnKeyDown(int vk) {
    if (vk == KeySpace || vk == KeyReturn) {
        Invoke();
        return true;
    }
    return Widget::OnKeyDown(vk);
}

PopupMenuItem AppBarButton::BuildItem() {
    PopupMenuItem item;
    item.kind = PopupMenuItem::Kind::Command;
    // The overflow menu shows the text label; an icon-only button would be
    // anonymous there, so fall back to the tooltip.
    item.text = Get<std::wstring>(SlotOf("Label"));
    if (item.text.empty()) item.text = Get<std::wstring>(SlotOf("ToolTip"));
    item.icon = WideToUtf8(Get<std::wstring>(SlotOf("Icon")));
    item.command = Get<RefPtr>(SlotOf("Command"));
    item.enabled = Get<bool>(SlotOf("IsEnabled"));
    return item;
}

// ---------------------------------------------------------------------------
// CommandBar
// ---------------------------------------------------------------------------
CommandBar::CommandBar() {
    BindType(TypeRegistry::Instance().Find("wui/CommandBar"));
}

CommandBar::~CommandBar() {
    if (Widget* root = Root()) {
        if (ownedLayer_ && root->Overlay() == ownedLayer_.get()) root->SetOverlay(nullptr);
    }
}

std::vector<WidgetPtr> CommandBar::Buttons() const {
    std::vector<WidgetPtr> out;
    for (const auto& c : children_) {
        if (dynamic_cast<AppBarButton*>(c.get())) out.push_back(c);
    }
    return out;
}

float CommandBar::ButtonWidth(const Widget& button) const {
    if (auto* bar = dynamic_cast<const AppBarButton*>(&button)) return bar->ToolbarWidth();
    return 0.0f;
}

void CommandBar::UpdateLayoutOfButtons() {
    const std::vector<WidgetPtr> buttons = Buttons();
    widths_.resize(buttons.size());
    naturalWidth_ = 0.0f;
    for (size_t i = 0; i < buttons.size(); ++i) {
        widths_[i] = buttons[i]->DesiredSize().w > 0 ? buttons[i]->DesiredSize().w
                                                     : ButtonWidth(*buttons[i]);
        naturalWidth_ += widths_[i];
    }
}

Size CommandBar::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float explicitH = Get<float>(SlotOf("Height"));
    const float h = explicitH > 0 ? explicitH : 44.0f;
    const float availW = std::max(0.0f, available.w - margin.H() - pad.H());

    const std::vector<WidgetPtr> buttons = Buttons();
    for (const auto& b : buttons) b->MeasureCached(Size{kAppBarIconOnly, h});
    UpdateLayoutOfButtons();

    // Overflow: reserve room for the "..." button and collapse trailing buttons
    // until the rest fits. Reserving first is what stops a bar that barely
    // overflows from immediately overflowing again by one button.
    const float overflowW = kAppBarIconOnly;
    const bool needsOverflow = naturalWidth_ > availW;
    const float budget = needsOverflow ? std::max(0.0f, availW - overflowW) : availW;
    overflow_ = 0;
    float used = 0.0f;
    for (size_t i = 0; i < widths_.size(); ++i) {
        if (used + widths_[i] > budget) {
            overflow_ = static_cast<int>(widths_.size() - i);
            break;
        }
        used += widths_[i];
    }

    desired_ = Size{available.w > 0 ? available.w : naturalWidth_ + pad.H() + margin.H(),
                    h + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void CommandBar::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float h = std::max(0.0f, finalRect.h - margin.V() - pad.V());
    float x = finalRect.x + margin.l + pad.l;
    const float y = finalRect.y + margin.t + pad.t;
    const size_t visible = widths_.size() - static_cast<size_t>(std::max(0, overflow_));
    for (size_t i = 0; i < children_.size(); ++i) {
        if (i >= visible) {
            // Hidden behind the overflow button: arranged to nothing so it cannot
            // steal a click or paint over the bar.
            children_[i]->ArrangeCached(Rect{0, 0, 0, 0});
            continue;
        }
        const float w = i < widths_.size() ? widths_[i] : 0.0f;
        children_[i]->ArrangeCached(Rect{x, y, w, h});
        x += w;
    }
}

Rect CommandBar::ButtonBounds(size_t index) const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    float x = bounds_.x + margin.l + pad.l;
    const float y = bounds_.y + margin.t + pad.t;
    const float h = std::max(0.0f, bounds_.h - margin.V() - pad.V());
    for (size_t i = 0; i < index && i < widths_.size(); ++i) x += widths_[i];
    return Rect{x, y, index < widths_.size() ? widths_[index] : 0.0f, h};
}

Rect CommandBar::OverflowBounds() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float h = std::max(0.0f, bounds_.h - margin.V() - pad.V());
    const float right = bounds_.x + margin.l + bounds_.w - margin.H() - pad.r;
    return Rect{right - kAppBarIconOnly, bounds_.y + margin.t + pad.t, kAppBarIconOnly, h};
}

void CommandBar::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Color bg = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (bg.a > 0) ctx.FillRect(bounds_, bg);
    const Color line = palette.colors[static_cast<int>(Token::CardBorder)];
    ctx.FillRect(Rect{bounds_.x, bounds_.y + bounds_.h - 1.0f, bounds_.w, 1.0f},
                 Color{line.r, line.g, line.b, 0.6f});

    // Visible buttons are painted by the tree; only the overflow affordance is
    // drawn here.
    if (overflow_ > 0) {
        const Rect box = OverflowBounds();
        ctx.FillRoundRect(box, 4.0f, palette.colors[static_cast<int>(Token::ControlFill)]);
        ctx.DrawText(L"\u22ef", box, palette.colors[static_cast<int>(Token::TextPrimary)],
                     16.0f, WeightNormal, TextAlign::Center);
    }
}

Widget* CommandBar::HitTest(const Point& p) {
    if (!bounds_.Contains(p)) return nullptr;
    if (overflow_ > 0 && OverflowBounds().Contains(p)) return this;
    // Fall through to the visible buttons so their own hit rules (disabled,
    // separator) apply instead of being overridden here.
    const size_t visible = widths_.size() - static_cast<size_t>(std::max(0, overflow_));
    for (size_t i = 0; i < visible && i < children_.size(); ++i) {
        if (Widget* hit = children_[i]->HitTest(p)) return hit;
    }
    return this; // the bar itself, so clicks on padding do not reach the page
}

void CommandBar::OnPointerDown(const Point& local) {
    if (overflow_ > 0 && OverflowBounds().Contains(local)) OpenOverflow();
}

void CommandBar::OnPointerUp(const Point&) {}

void CommandBar::OnPointerMove(const Point&) {}

void CommandBar::OpenOverflow() {
    if (overflow_ <= 0) return;
    const size_t visible = widths_.size() - static_cast<size_t>(overflow_);
    std::vector<PopupMenuItem> model;
    for (size_t i = visible; i < children_.size(); ++i) {
        if (auto* button = dynamic_cast<AppBarButton*>(children_[i].get())) {
            PopupMenuItem item = button->BuildItem();
            item.enabled = Get<bool>(SlotOf("IsEnabled"));
            model.push_back(std::move(item));
        }
    }
    if (model.empty()) return;
    RefreshMenuEnabled(model);

    const Rect box = OverflowBounds();
    auto layer = MakeMenuLayer(std::move(model), ToWindow(Point{box.x, box.y + box.h}), [this] {
        if (Widget* root = Root()) {
            if (ownedLayer_ && root->Overlay() == ownedLayer_.get()) root->SetOverlay(nullptr);
        }
        // Same hazard as the menu bar: this callback runs inside the layer's own
        // OnPointerDown, so the layer must not be freed from here. Retiring it hands
        // ownership to retiredLayer_ until the next open.
        retiredLayer_ = std::move(ownedLayer_);
        Invalidate(AffectsRender);
    });
    retiredLayer_.reset();
    ownedLayer_ = std::move(layer);
    SetOverlay(ownedLayer_.get());
    Invalidate(AffectsRender);
}

// ---------------------------------------------------------------------------
// Expander: bindable IsExpanded
// ---------------------------------------------------------------------------
void Expander::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    const int own = SlotOf("IsExpanded");
    if (own < 0 || slot != own) return;
    // A binding (or markup) set the property: adopt it without echoing it back.
    const bool next = value.type == VType::Bool ? value.flag : false;
    if (expanded_ == next) return;
    expanded_ = next;
    Invalidate(AffectsMeasure | AffectsRender);
}

// ---------------------------------------------------------------------------
// AppBarToggleButton
// ---------------------------------------------------------------------------
void AppBarToggleButton::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    AppBarButton::OnPaint(ctx, palette);
    const int slot = SlotOf("IsChecked");
    if (slot < 0 || !Get<bool>(slot)) return;
    // A checked toggle keeps the toolbar's compact look but gains an accent rule
    // along the bottom edge -- the same affordance the tab strip uses.
    ctx.FillRect(Rect{bounds_.x + 4.0f, bounds_.Bottom() - 3.0f,
                      std::max(0.0f, bounds_.w - 8.0f), 2.0f},
                 palette.colors[static_cast<int>(Token::Accent)]);
}

void AppBarToggleButton::OnPointerDown(const Point& local) {
    (void)local;
    SetPressed(true);
    Invalidate(AffectsRender);
}

void AppBarToggleButton::OnPointerUp(const Point& local) {
    const bool wasPressed = pressed_;
    SetPressed(false);
    if (wasPressed && bounds_.Contains(local)) {
        Toggle();
        AppBarButton::OnPointerUp(local); // the command, if any, still runs
    }
    Invalidate(AffectsRender);
}

bool AppBarToggleButton::OnKeyDown(int vk) {
    if (vk == KeySpace || vk == KeyReturn) {
        Toggle();
        AppBarButton::Invoke();
        return true;
    }
    return AppBarButton::OnKeyDown(vk);
}

void AppBarToggleButton::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    const int own = SlotOf("IsChecked");
    if (own >= 0 && slot == own) Invalidate(AffectsRender);
}

void AppBarToggleButton::Toggle() {
    const int slot = SlotOf("IsChecked");
    if (slot < 0 || !Get<bool>(SlotOf("IsEnabled"))) return;
    SetSlotValue(slot, Value::Bool(!Get<bool>(slot)), true);
}

// ---------------------------------------------------------------------------
// RatingControl
// ---------------------------------------------------------------------------
namespace {
int RatingMax(const Widget& w) {
    const int slot = w.SlotOf("MaxRating");
    const int max = slot >= 0 ? w.Get<int>(slot) : 5;
    return std::clamp(max, 1, 10);
}

float RatingGlyphWidth(const Widget& w, float fontSize) {
    (void)w; // kept in the signature so callers read as "this widget's font metrics"
    if (ITextService* svc = TextSystem::Get()) return svc->Measure(L"★", fontSize, WeightNormal).w;
    return fontSize * 0.9f;
}

constexpr float kRatingGap = 2.0f;
} // namespace

Size RatingControl::Measure(const Size& /*available*/) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const int max = RatingMax(*this);
    const float glyph = RatingGlyphWidth(*this, fontSize);
    desired_ = Size{static_cast<float>(max) * glyph + static_cast<float>(max - 1) * kRatingGap +
                        margin.H(),
                    fontSize * 1.4f + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

int RatingControl::RatingAt(const Point& p) const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (!box.Contains(p)) return -1;
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const float glyph = RatingGlyphWidth(*this, fontSize);
    const float step = glyph + kRatingGap;
    const int index = static_cast<int>((p.x - box.x) / step);
    const int max = RatingMax(*this);
    return std::clamp(index, 0, max - 1) + 1;
}

int RatingControl::DisplayedRating() const {
    if (hovered_ > 0) return hovered_;
    const int slot = SlotOf("Value");
    const double value = slot >= 0 ? Get<double>(slot) : 0.0;
    return std::clamp(static_cast<int>(std::floor(value + 0.5)), 0, RatingMax(*this));
}

void RatingControl::Commit(int rating) {
    const int slot = SlotOf("Value");
    if (slot < 0) return;
    // fromBinding=true: clicking is the user changing the value.
    SetSlotValue(slot, Value::Number(rating), true);
    Invalidate(AffectsRender);
}

void RatingControl::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool enabled = Get<bool>(SlotOf("IsEnabled"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const float glyph = RatingGlyphWidth(*this, fontSize);
    const Color filled = enabled ? ResolveColor(Get<Color>(SlotOf("Foreground")), palette)
                                 : palette.colors[static_cast<int>(Token::TextDisabled)];
    const Color empty = palette.colors[static_cast<int>(Token::CardBorder)];
    const int shown = DisplayedRating();
    const int max = RatingMax(*this);
    for (int i = 0; i < max; ++i) {
        const Rect r{box.x + i * (glyph + kRatingGap), box.y, glyph, box.h};
        ctx.DrawText(i < shown ? L"\u2605" : L"\u2606", r, i < shown ? filled : empty,
                     fontSize, WeightNormal, TextAlign::Center);
    }
}

Widget* RatingControl::HitTest(const Point& p) {
    return Get<bool>(SlotOf("IsEnabled")) && bounds_.Contains(p) ? this : nullptr;
}

void RatingControl::OnPointerMove(const Point& local) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    const int next = RatingAt(local);
    if (next == hovered_) return;
    hovered_ = next;
    Invalidate(AffectsRender);
}

void RatingControl::OnPointerUp(const Point& local) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    const int rating = RatingAt(local);
    if (rating > 0) Commit(rating);
}

void RatingControl::OnPointerLeave() {
    Widget::OnPointerLeave();
    hovered_ = -1;
    Invalidate(AffectsRender);
}

bool RatingControl::OnKeyDown(int vk) {
    if (vk != KeyLeft && vk != KeyRight) return Widget::OnKeyDown(vk);
    const int slot = SlotOf("Value");
    if (slot < 0) return false;
    const int current = DisplayedRating();
    Commit(std::clamp(current + (vk == KeyRight ? 1 : -1), 0, RatingMax(*this)));
    return true;
}

// ---------------------------------------------------------------------------
// BreadcrumbBar
// ---------------------------------------------------------------------------
namespace {
constexpr float kBreadcrumbSeparatorWidth = 18.0f;
} // namespace

std::vector<std::wstring> BreadcrumbBar::SplitItems(const std::wstring& items) {
    return ComboBox::SplitItems(items);
}

Size BreadcrumbBar::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const auto items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    float total = 0.0f;
    for (size_t i = 0; i < items.size(); ++i) {
        float w = static_cast<float>(items[i].size()) * fontSize * 0.55f;
        if (ITextService* svc = TextSystem::Get()) w = svc->Measure(items[i], fontSize, WeightNormal).w;
        total += w;
        if (i + 1 < items.size()) total += kBreadcrumbSeparatorWidth;
    }
    desired_ = Size{total + margin.H(), fontSize * 1.5f + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

Rect BreadcrumbBar::CrumbRect(size_t index) const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const auto items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    const float height = std::max(0.0f, bounds_.h - margin.V());
    float x = bounds_.x + margin.l;
    for (size_t i = 0; i < items.size(); ++i) {
        float w = static_cast<float>(items[i].size()) * fontSize * 0.55f;
        if (ITextService* svc = TextSystem::Get()) w = svc->Measure(items[i], fontSize, WeightNormal).w;
        if (i == index) return Rect{x, bounds_.y + margin.t, w, height};
        x += w + kBreadcrumbSeparatorWidth;
    }
    return Rect{};
}

int BreadcrumbBar::IndexAt(const Point& p) const {
    const auto items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    for (size_t i = 0; i < items.size(); ++i) {
        if (CrumbRect(i).Contains(p)) return static_cast<int>(i);
    }
    return -1;
}

void BreadcrumbBar::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const auto items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    if (items.empty()) return;
    const int selected = Get<int>(SlotOf("SelectedIndex"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const Color normal = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    const Color accent = palette.colors[static_cast<int>(Token::Accent)];
    const Color muted = palette.colors[static_cast<int>(Token::TextSecondary)];
    for (size_t i = 0; i < items.size(); ++i) {
        const Rect r = CrumbRect(i);
        const bool current = static_cast<int>(i) == selected;
        ctx.DrawText(items[i], r, current ? accent : normal, fontSize, WeightNormal, TextAlign::Left);
        if (current) {
            ctx.FillRect(Rect{r.x, r.Bottom() - 2.0f, r.w, 2.0f}, accent);
        }
        if (i + 1 < items.size()) {
            ctx.DrawText(L"\u203A", Rect{r.Right(), r.y, kBreadcrumbSeparatorWidth, r.h}, muted,
                         fontSize, WeightNormal, TextAlign::Center);
        }
    }
}

Widget* BreadcrumbBar::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    return bounds_.Contains(p) ? this : nullptr;
}

void BreadcrumbBar::OnPointerMove(const Point& local) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    const int next = IndexAt(local);
    if (next == hovered_) return;
    hovered_ = next;
    Invalidate(AffectsRender);
}

void BreadcrumbBar::Commit(int index) {
    const int slot = SlotOf("SelectedIndex");
    if (slot >= 0) SetSlotValue(slot, Value::Number(index), true);
    auto command = Get<RefPtr>(SlotOf("Command"));
    if (auto* cmd = dynamic_cast<ICommand*>(command.get())) {
        if (cmd->CanExecute()) cmd->Execute();
    }
    Invalidate(AffectsRender);
}

void BreadcrumbBar::OnPointerUp(const Point& local) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    const int index = IndexAt(local);
    if (index >= 0) Commit(index);
}

void BreadcrumbBar::OnPointerLeave() {
    Widget::OnPointerLeave();
    hovered_ = -1;
    Invalidate(AffectsRender);
}

bool BreadcrumbBar::OnKeyDown(int vk) {
    if (vk != KeyLeft && vk != KeyRight) return Widget::OnKeyDown(vk);
    const int slot = SlotOf("SelectedIndex");
    if (slot < 0) return false;
    const auto items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    if (items.empty()) return false;
    const int current = std::clamp(Get<int>(slot), 0, static_cast<int>(items.size()) - 1);
    Commit(std::clamp(current + (vk == KeyRight ? 1 : -1), 0,
                      static_cast<int>(items.size()) - 1));
    return true;
}

// ---------------------------------------------------------------------------
// ContentHost
// ---------------------------------------------------------------------------
void ContentHost::SetContent(WidgetPtr content) {
    ClearChildren();
    if (content) AddChild(content);
    Invalidate(AffectsMeasure | AffectsRender);
}

void ContentHost::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (slot != SlotOf("Content")) return;
    // A page can also supply the child from a ViewModel as a Ref. Programmatic
    // SetContent (used by apps that compile a second WAML) wins on later calls.
    if (value.type == VType::Ref) {
        SetContent(std::dynamic_pointer_cast<Widget>(value.ref));
    }
}

// ---------------------------------------------------------------------------
// ContentDialog
// ---------------------------------------------------------------------------
namespace {
// Result codes published to the ViewModel. Deliberately small numbers so a
// sample can map them onto its own enum without an out-of-band table.
constexpr int kDialogPrimary = 1;
constexpr int kDialogSecondary = 2;
constexpr int kDialogClose = 0;
} // namespace

ContentDialog::ContentDialog() {
    BindType(TypeRegistry::Instance().Find("wui/ContentDialog"));
    slotIsOpen_ = SlotOf("IsOpen");
    slotResult_ = SlotOf("Result");
    slotPrimary_ = SlotOf("PrimaryButtonText");
    slotSecondary_ = SlotOf("SecondaryButtonText");
}

ContentDialog::~ContentDialog() {
    if (Widget* root = Root()) {
        if (ownedLayer_ && root->Overlay() == ownedLayer_.get()) root->SetOverlay(nullptr);
    }
}

Size ContentDialog::Measure(const Size& available) {
    (void)available;
    // A dialog is not in the flow: it reserves no space where it is declared.
    desired_ = Size{0, 0};
    return desired_;
}

void ContentDialog::OnSlotChanged(int slot, const Value& value) {
    if (slot == slotIsOpen_) {
        const bool want = value.type == VType::Bool ? value.flag : false;
        if (want && !open_) Show();
        else if (!want && open_) Close(ResultNone);
    }
}

void ContentDialog::Show() {
    if (open_) return;
    std::vector<DialogButton> buttons;
    const std::wstring primary = Get<std::wstring>(slotPrimary_);
    DialogButton p;
    p.text = primary.empty() ? L"OK" : primary;
    p.result = kDialogPrimary;
    p.isDefault = true;
    buttons.push_back(p);

    if (int secondarySlot = SlotOf("SecondaryButtonText"); secondarySlot >= 0) {
        const std::wstring secondary = Get<std::wstring>(secondarySlot);
        if (!secondary.empty()) {
            DialogButton s;
            s.text = secondary;
            s.result = kDialogSecondary;
            buttons.push_back(s);
        }
    }
    if (int closeSlot = SlotOf("CloseButtonText"); closeSlot >= 0) {
        const std::wstring close = Get<std::wstring>(closeSlot);
        if (!close.empty()) {
            DialogButton c;
            c.text = close;
            c.result = kDialogClose;
            c.isCancel = true;
            buttons.push_back(c);
        }
    }

    open_ = true;
    // Close() is invoked from the layer's own button handler, so the layer must
    // survive the call: retire it (see MenuBar::RetireLayer) rather than freeing it,
    // and release it on the next Show() or on destruction.
    retiredLayer_.reset();
    ownedLayer_ = MakeDialogLayer(Get<std::wstring>(SlotOf("Title")),
                                  Get<std::wstring>(SlotOf("Message")), std::move(buttons),
                                  [this](int result) { Close(result); },
                                  [this] { open_ = false; });
    SetOverlay(ownedLayer_.get());
    Invalidate(AffectsRender);
}

void ContentDialog::Close(int result) {
    if (!open_ && result == ResultNone) return;
    open_ = false;
    result_ = result;
    if (slotResult_ >= 0) SetSlotValue(slotResult_, Value::Number(result), true);
    if (slotIsOpen_ >= 0) SetSlotValue(slotIsOpen_, Value::Bool(false), true);
    if (ownedLayer_) {
        if (Widget* root = Root()) {
            if (root->Overlay() == ownedLayer_.get()) root->SetOverlay(nullptr);
        }
        // Not reset(): we are inside this layer's OnPointerDown. Keep it alive until
        // the next Show(), which is guaranteed not to be inside its stack frame.
        retiredLayer_ = std::move(ownedLayer_);
    }
    Invalidate(AffectsRender);
}
// ---------------------------------------------------------------------------
// ProgressBar
// ---------------------------------------------------------------------------
namespace {
// Bar geometry shared by Measure and OnPaint so the two cannot disagree about how
// tall a bar is.
constexpr float kProgressBarHeight = 6.0f;
constexpr float kProgressRingSize = 32.0f;
constexpr float kProgressThickness = 3.0f;
} // namespace

Size ProgressBar::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // Fills the width it is given. A progress bar that sized to its content would be
    // a 6-pixel-wide dot.
    const float w = available.w > 0 && available.w < 1.0e6f ? available.w : 160.0f;
    desired_ = Size{w, kProgressBarHeight + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void ProgressBar::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect track{bounds_.x + margin.l, bounds_.y + margin.t,
                     std::max(0.0f, bounds_.w - margin.H()),
                     std::max(0.0f, bounds_.h - margin.V())};
    if (track.w <= 0 || track.h <= 0) return;

    const int bgSlot = SlotOf("Background");
    const Color trackColor = bgSlot >= 0 ? ResolveColor(Get<Color>(bgSlot), palette)
                                         : palette.colors[static_cast<int>(Token::ControlFill)];
    ctx.FillRoundRect(track, track.h * 0.5f, trackColor);

    const float value = Get<float>(SlotOf("Value"));
    const int maxSlot = SlotOf("Maximum");
    const float maximum = maxSlot >= 0 ? Get<float>(maxSlot) : 1.0f;
    const float divisor = maximum > 0.0f ? maximum : 1.0f;
    // Clamped, not trusted: a ViewModel that briefly reports a value above the
    // maximum must not paint outside its own track.
    const float fraction = std::clamp(value / divisor, 0.0f, 1.0f);
    if (fraction <= 0.0f) return;
    const Color fill = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    const float w = track.w * fraction;
    ctx.FillRoundRect(Rect{track.x, track.y, w, track.h}, track.h * 0.5f, fill);
}

// ---------------------------------------------------------------------------
// ProgressRing
// ---------------------------------------------------------------------------
Size ProgressRing::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float size = Get<float>(SlotOf("Size"));
    const float side = size > 0 ? size : kProgressRingSize;
    desired_ = Size{side + margin.H(), side + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void ProgressRing::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;

    const float thickness = Get<float>(SlotOf("Thickness"));
    const float stroke = thickness > 0 ? thickness : kProgressThickness;
    const float radius = std::min(box.w, box.h) * 0.5f - stroke * 0.5f;
    if (radius <= 0) return;

    const Point center{box.x + box.w * 0.5f, box.y + box.h * 0.5f};
    const float value = std::clamp(Get<float>(SlotOf("Value")), 0.0f, 1.0f);
    Color fill = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    Color track = ResolveColor(Get<Color>(SlotOf("TrackColor")), palette);
    if (track.a <= 0) track = palette.colors[static_cast<int>(Token::ControlFill)];

    // A full ring is two anti-aliased ellipses -- no stepped-line jaggies.
    if (value >= 0.999f) {
        const float outerR = radius + stroke * 0.5f;
        const float innerR = std::max(0.0f, radius - stroke * 0.5f);
        ctx.FillEllipse(Rect{center.x - outerR, center.y - outerR, 2 * outerR, 2 * outerR}, fill);
        if (innerR > 0)
            ctx.FillEllipse(Rect{center.x - innerR, center.y - innerR, 2 * innerR, 2 * innerR}, track);
        return;
    }

    // Partial arcs: many short chords keep the edge visually round.
    constexpr int kSegments = 180;
    auto pointAt = [&](float fraction) {
        const float angle = -3.14159265f * 0.5f + fraction * 6.28318530f;
        return Point{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
    };
    for (int i = 0; i < kSegments; ++i) {
        const float f0 = static_cast<float>(i) / kSegments;
        const float f1 = static_cast<float>(i + 1) / kSegments;
        ctx.DrawLine(pointAt(f0), pointAt(f1), track, stroke);
    }
    if (value <= 0.0f) return;
    const int arcSegments = static_cast<int>(static_cast<float>(kSegments) * value + 0.5f);
    for (int i = 0; i < arcSegments; ++i) {
        const float f0 = static_cast<float>(i) / kSegments;
        const float f1 = static_cast<float>(i + 1) / kSegments;
        ctx.DrawLine(pointAt(f0), pointAt(f1), fill, stroke);
    }
}

// ---------------------------------------------------------------------------
// LoadingSpinner
// ---------------------------------------------------------------------------
namespace {
constexpr float kSpinnerPi = 3.14159265f;
constexpr float kSpinnerTwoPi = 6.28318530f;
constexpr float kSpinnerDefaultSize = 44.0f;
constexpr float kSpinnerDefaultThickness = 3.0f;

// Positive modulo. A phase may be bound to a wall clock or wrapped at 4096 by
// the page; neither a negative number nor a very large one should reverse a
// spinner or eat floating-point precision.
float Wrap(float value, float period) {
    float out = std::fmod(value, period);
    if (out < 0.0f) out += period;
    return out;
}

// The palette resolves a token once; the fading shapes then need per-primitive
// alpha on that concrete colour. Writing a token back into the slot would ask
// the painter to resolve it a second time.
Color Faded(Color c, float alpha) {
    c.token = Token::None;
    c.a = std::clamp(c.a * std::clamp(alpha, 0.0f, 1.0f), 0.0f, 1.0f);
    return c;
}
} // namespace

Size LoadingSpinner::Measure(const Size& /*available*/) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    float side = Get<float>(SlotOf("Size"));
    if (side <= 0.0f) side = kSpinnerDefaultSize;
    desired_ = Size{side + margin.H(), side + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void LoadingSpinner::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0.0f || box.h <= 0.0f) return;

    const Color base = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    // A paused spinner stays visible but dimmed: a still frame should not look
    // broken, and the pause button should have an obvious effect.
    const float dim = Get<bool>(SlotOf("IsActive")) ? 1.0f : 0.35f;
    float thickness = Get<float>(SlotOf("Thickness"));
    if (thickness <= 0.0f) thickness = kSpinnerDefaultThickness;

    const float phase = Get<float>(SlotOf("Phase"));
    const int kind = Get<int>(SlotOf("Kind"));
    const Point center{box.x + box.w * 0.5f, box.y + box.h * 0.5f};
    const float side = std::min(box.w, box.h);

    switch (kind) {
    case 1: { // Bars: four vertical rounded bars, lengths offset like a wave.
        const float barW = std::max(2.0f, thickness * 2.4f);
        const float gap = barW * 0.85f;
        const float startX = center.x - (4.0f * barW + 3.0f * gap) * 0.5f;
        const float minH = side * 0.16f;
        const float maxH = side * 0.88f;
        for (int i = 0; i < 4; ++i) {
            const float wave = 0.5f + 0.5f * std::sin(kSpinnerTwoPi * (phase * 2.0f + i * 0.17f));
            const float h = minH + (maxH - minH) * wave;
            ctx.FillRoundRect(Rect{startX + i * (barW + gap), center.y - h * 0.5f, barW, h},
                              barW * 0.5f, Faded(base, (0.42f + 0.58f * wave) * dim));
        }
        break;
    }
    case 2: { // Dots: the fifth ball arcs OVER the row and lands at its front.
        const float r = std::max(2.5f, side * 0.075f);
        const float pitch = r * 2.0f + std::max(3.0f, r * 0.95f);
        const float startX = center.x - (4.0f * pitch) * 0.5f;
        // The arc must clear the four balls still queueing on the row, so its
        // height comes from the ball radius, not from the control's box.
        const float arc = r * 3.6f;
        const float steps = phase * 5.0f;
        const int step = static_cast<int>(std::floor(steps));
        const float t = Ease(Easing::EaseInOut, steps - static_cast<float>(step));
        for (int i = 0; i < 5; ++i) {
            const int from = (i + step) % 5;
            float slot = static_cast<float>(from) + static_cast<float>((from + 1) % 5 - from) * t;
            float y = center.y;
            float scale = 0.85f + 0.3f * std::max(0.0f, 1.0f - std::fabs(slot));
            if (from == 4) {
                // The rightmost ball leaves the queue, sweeps a half circle above
                // it and arrives as the new first ball. x goes 4 -> 0 while y
                // follows sqrt(1-u^2): a real semicircle, not a sine hump or a
                // fade-out/fade-in teleport. It stays visible the whole way.
                slot = 4.0f * (1.0f - t);
                const float u = 2.0f * t - 1.0f;
                y = center.y - arc * std::sqrt(std::max(0.0f, 1.0f - u * u));
                scale = 1.0f + 0.12f * std::sin(kSpinnerPi * t);
            }
            const float rr = r * scale;
            ctx.FillEllipse(Rect{startX + slot * pitch - rr, y - rr, rr * 2.0f, rr * 2.0f},
                            Faded(base, dim));
        }
        break;
    }
    case 3: { // Bounce: three dots rising in turn (the typing indicator).
        const float r = std::max(3.0f, side * 0.085f);
        const float pitch = r * 2.8f;
        const float startX = center.x - pitch;
        const float amplitude = side * 0.24f;
        for (int i = 0; i < 3; ++i) {
            const float rise = std::max(0.0f, std::sin(kSpinnerTwoPi * (phase * 2.0f - i * 0.22f)));
            const float y = center.y + side * 0.10f - rise * amplitude;
            ctx.FillEllipse(Rect{startX + i * pitch - r, y - r, r * 2.0f, r * 2.0f},
                            Faded(base, (0.3f + 0.7f * rise) * dim));
        }
        break;
    }
    case 0:
    default: { // Ring: a comet head with a fading tail, Windows-style.
        constexpr int kSegments = 12;
        const float radius = side * 0.5f - thickness * 0.5f - 1.0f;
        if (radius <= 0.0f) break;
        const float head = Wrap(phase, 1.0f) * kSpinnerTwoPi;
        auto pointAt = [&](float theta) {
            const float angle = -kSpinnerPi * 0.5f + theta;
            return Point{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
        };
        for (int i = 0; i < kSegments; ++i) {
            const float theta = static_cast<float>(i) / kSegments * kSpinnerTwoPi;
            const float behind = Wrap(head - theta, kSpinnerTwoPi) / kSpinnerTwoPi;
            const float brightness = 0.07f + 0.93f * std::pow(1.0f - behind, 6.0f);
            const float a0 = theta + 0.04f;
            const float a1 = theta + kSpinnerTwoPi / kSegments * 0.72f;
            ctx.DrawLine(pointAt(a0), pointAt(a1), Faded(base, brightness * dim), thickness);
        }
        break;
    }
    }
}

// ---------------------------------------------------------------------------
// InfoBar
// ---------------------------------------------------------------------------
namespace {
// Severity -> the accent used for the left edge. Order matches the enum:
// Informational, Success, Warning, Error.
Token SeverityToken(int severity) {
    switch (severity) {
    case 1: return Token::Accent;  // Success -> accent in this palette
    case 2: return Token::Accent;  // Warning
    case 3: return Token::Accent;  // Error
    default: return Token::TextSecondary; // Informational
    }
}
constexpr float kInfoBarPadX = 12.0f;
constexpr float kInfoBarPadY = 10.0f;
constexpr float kInfoBarEdge = 4.0f;
constexpr float kInfoBarTitleSize = 13.0f;
constexpr float kInfoBarBodySize = 12.0f;
} // namespace

Rect InfoBar::CloseBounds() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float size = 24.0f;
    return Rect{bounds_.x + bounds_.w - margin.r - size, bounds_.y + margin.t + 4.0f, size, size};
}

Size InfoBar::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // A dismissed bar takes no space. Doing it in Measure (rather than only skipping
    // the paint) is what makes the controls below it move up -- a bar that stayed
    // reserved while invisible leaves a gap nobody can explain.
    if (!Get<bool>(SlotOf("IsOpen"))) {
        desired_ = Size{0, 0};
        return desired_;
    }
    const float w = available.w > 0 && available.w < 1.0e6f ? available.w : 320.0f;
    const std::wstring title = Get<std::wstring>(SlotOf("Title"));
    const std::wstring message = Get<std::wstring>(SlotOf("Message"));
    ITextService* svc = TextSystem::Get();
    float inner = std::max(0.0f, w - margin.H() - kInfoBarEdge - kInfoBarPadX * 2 - 28.0f);
    float h = kInfoBarPadY * 2 + margin.V();
    if (!title.empty()) h += svc ? svc->LineHeight(kInfoBarTitleSize) : kInfoBarTitleSize * 1.33f;
    if (!message.empty()) {
        // Wrapped height, estimated from the measured width so a long message makes
        // the bar taller instead of running past its own right edge.
        const float lineH = svc ? svc->LineHeight(kInfoBarBodySize) : kInfoBarBodySize * 1.33f;
        const float textW = svc ? svc->Measure(message, kInfoBarBodySize, WeightNormal).w
                                : static_cast<float>(message.size()) * kInfoBarBodySize * 0.55f;
        const int lines = inner > 0 ? std::max(1, static_cast<int>(std::ceil(textW / inner))) : 1;
        h += lineH * static_cast<float>(lines);
    }
    desired_ = Size{w, std::max(h, 40.0f)};
    ApplySizeConstraints();
    return desired_;
}

void InfoBar::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    if (!Get<bool>(SlotOf("IsOpen"))) return;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;

    ctx.FillRoundRect(box, 4.0f, palette.colors[static_cast<int>(Token::CardBackground)]);
    // Left edge carries the severity. A 4px strip rather than a full tinted
    // background: an error bar tinted edge to edge makes the body text hard to read.
    const Color edge = palette.colors[static_cast<int>(SeverityToken(Get<int>(SlotOf("Severity"))))];
    ctx.FillRoundRect(Rect{box.x, box.y, kInfoBarEdge, box.h}, 2.0f, edge);

    const float textX = box.x + kInfoBarEdge + kInfoBarPadX;
    const float textW = std::max(0.0f, box.w - (textX - box.x) - kInfoBarPadX - 28.0f);
    float y = box.y + kInfoBarPadY;
    const std::wstring title = Get<std::wstring>(SlotOf("Title"));
    const std::wstring message = Get<std::wstring>(SlotOf("Message"));
    const Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    if (!title.empty()) {
        const float lineH = TextSystem::Get() ? TextSystem::Get()->LineHeight(kInfoBarTitleSize)
                                              : kInfoBarTitleSize * 1.33f;
        ctx.DrawText(title, Rect{textX, y, textW, lineH}, fg, kInfoBarTitleSize, WeightSemiBold,
                     TextAlign::Left);
        y += lineH;
    }
    if (!message.empty()) {
        ctx.DrawText(message, Rect{textX, y, textW, box.Bottom() - y},
                     palette.colors[static_cast<int>(Token::TextSecondary)], kInfoBarBodySize,
                     WeightNormal, TextAlign::Left);
    }

    if (Get<bool>(SlotOf("IsClosable"))) {
        const Rect close = CloseBounds();
        ctx.DrawText(L"\u2715", close, palette.colors[static_cast<int>(Token::TextSecondary)],
                     12.0f, WeightNormal, TextAlign::Center);
    }
}

Widget* InfoBar::HitTest(const Point& p) {
    if (!bounds_.Contains(p)) return nullptr;
    return this;
}

void InfoBar::OnPointerUp(const Point& local) {
    if (!Get<bool>(SlotOf("IsClosable"))) return;
    // Only the close affordance closes it. Clicking the message text must not dismiss
    // a warning the user was still reading.
    const Rect close = CloseBounds();
    if (!close.Contains(local)) return;
    // Reports through IsOpen (TwoWay) instead of hiding itself: whether the bar comes
    // back is the ViewModel's decision.
    const int slot = SlotOf("IsOpen");
    if (slot >= 0) SetSlotValue(slot, Value::Bool(false), true);
}

// ---------------------------------------------------------------------------
// InfoBadge
// ---------------------------------------------------------------------------
Size InfoBadge::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    // A dot when there is no text, a pill otherwise. The minimum width keeps a single
    // digit round instead of squashed.
    if (text.empty()) {
        const float d = 8.0f;
        desired_ = Size{d + margin.H(), d + margin.V()};
        ApplySizeConstraints();
        return desired_;
    }
    float textW = static_cast<float>(text.size()) * fontSize * 0.55f;
    if (ITextService* svc = TextSystem::Get()) textW = svc->Measure(text, fontSize, WeightSemiBold).w;
    const float h = std::max(18.0f, fontSize + 8.0f);
    const float w = std::max(h, textW + 10.0f);
    desired_ = Size{w + margin.H(), h + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void InfoBadge::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const Color fill = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    ctx.FillRoundRect(box, std::min(box.w, box.h) * 0.5f, fill);
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    if (text.empty()) return;
    ctx.DrawText(text, box, ResolveColor(Get<Color>(SlotOf("Foreground")), palette),
                 Get<float>(SlotOf("FontSize")), WeightSemiBold, TextAlign::Center);
}

// ---------------------------------------------------------------------------
// Line
// ---------------------------------------------------------------------------
Size Line::Measure(const Size& available) {
    (void)available;
    // The bounding box of the two endpoints, so a diagonal reserves the space it
    // actually covers instead of reporting zero and being laid out as a point.
    const float x0 = Get<float>(SlotOf("StartX"));
    const float y0 = Get<float>(SlotOf("StartY"));
    const float x1 = Get<float>(SlotOf("EndX"));
    const float y1 = Get<float>(SlotOf("EndY"));
    const float stroke = std::max(1.0f, Get<float>(SlotOf("StrokeThickness")));
    // Origin of the coordinate space is the parent's content box, so the box starts at
    // min(x) and the extents are the absolute deltas.
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    desired_ = Size{std::abs(x1 - x0) + stroke + margin.H(),
                    std::abs(y1 - y0) + stroke + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Line::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    // Endpoints are relative to the parent content box, and this widget's bounds start
    // where the smaller coordinate is. Converting through the bounds origin is what
    // makes a line work without knowing its own layout position.
    const float x0 = Get<float>(SlotOf("StartX"));
    const float y0 = Get<float>(SlotOf("StartY"));
    const float x1 = Get<float>(SlotOf("EndX"));
    const float y1 = Get<float>(SlotOf("EndY"));
    const float minX = std::min(x0, x1);
    const float minY = std::min(y0, y1);
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float stroke = std::max(1.0f, Get<float>(SlotOf("StrokeThickness")));
    // Half the stroke sits on either side of the mathematical segment, so shift by half
    // a stroke to keep a horizontal line inside its box.
    const Point a{bounds_.x + margin.l + (x0 - minX) + stroke * 0.5f,
                  bounds_.y + margin.t + (y0 - minY) + stroke * 0.5f};
    const Point b{bounds_.x + margin.l + (x1 - minX) + stroke * 0.5f,
                  bounds_.y + margin.t + (y1 - minY) + stroke * 0.5f};
    ctx.DrawLine(a, b, ResolveColor(Get<Color>(SlotOf("Stroke")), palette), stroke);
}

// ---------------------------------------------------------------------------
// Shape
// ---------------------------------------------------------------------------
Size Shape::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // A shape has no content to size to; an unspecified one is a 40x40 placeholder so
    // it is visible in a layout rather than invisible.
    const float w = Get<float>(SlotOf("ShapeWidth"));
    const float h = Get<float>(SlotOf("ShapeHeight"));
    desired_ = Size{(w > 0 ? w : 40.0f) + margin.H(), (h > 0 ? h : 40.0f) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Shape::Arrange(const Rect& finalRect) {
    Widget::Arrange(finalRect);
    const float w = Get<float>(SlotOf("ShapeWidth"));
    const float h = Get<float>(SlotOf("ShapeHeight"));
    if (w <= 0.0f || h <= 0.0f) return;
    // Panels hand a child their whole cell. Keep the declared geometry instead
    // of stretching it, otherwise an ellipse becomes a full-height oval/line.
    bounds_ = Rect{bounds_.x + (bounds_.w - w) * 0.5f,
                   bounds_.y + (bounds_.h - h) * 0.5f, w, h};
}

void Shape::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const Color fill = ResolveColor(Get<Color>(SlotOf("Fill")), palette);
    const bool isEllipse = Get<int>(SlotOf("Kind")) == 1;
    if (isEllipse) ctx.FillEllipse(box, fill);
    else ctx.FillRoundRect(box, Get<float>(SlotOf("CornerRadius")), fill);

    const float stroke = Get<float>(SlotOf("StrokeThickness"));
    if (stroke > 0.0f) {
        const Color strokeColor = ResolveColor(Get<Color>(SlotOf("Stroke")), palette);
        // An ellipse outline is approximated by the fill of a slightly larger ellipse
        // minus the inner one; StrokeRect cannot express it and an outline built from
        // segments would need a second primitive for no benefit here.
        if (isEllipse) {
            ctx.FillEllipse(box, strokeColor);
            ctx.FillEllipse(box.Deflate(Thickness{stroke, stroke, stroke, stroke}), fill);
        } else {
            ctx.StrokeRect(box, strokeColor, stroke, Get<float>(SlotOf("CornerRadius")));
        }
    }
}

// ---------------------------------------------------------------------------
// ToggleButton
// ---------------------------------------------------------------------------
namespace {
constexpr float kToggleButtonPadX = 16.0f;
constexpr float kToggleButtonPadY = 7.0f;
} // namespace

Size ToggleButton::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float textW = static_cast<float>(text.size()) * fontSize * 0.55f;
    float lineH = fontSize * 1.33f;
    if (ITextService* svc = TextSystem::Get()) {
        const Size m = svc->Measure(text, fontSize, WeightNormal);
        textW = m.w;
        lineH = std::max(lineH, m.h);
    }
    desired_ = Size{textW + kToggleButtonPadX * 2 + margin.H(),
                    std::max(lineH, 16.0f) + kToggleButtonPadY * 2 + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void ToggleButton::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool enabled = Get<bool>(SlotOf("IsEnabled"));
    const bool checked = Get<bool>(SlotOf("IsChecked"));

    // Checked uses the accent fill, which is the whole point of a toggle: the state is
    // readable at a glance from a row of buttons. Hover/press only matter unchecked,
    // because a checked button already looks "down".
    Color fill = ResolveColor(Get<Color>(SlotOf("Background")), palette);
    if (fill.a <= 0) {
        fill = palette.colors[static_cast<int>(Token::ControlFill)];
        if (!enabled) {
            fill = palette.colors[static_cast<int>(Token::AppBackground)];
        } else if (checked) {
            fill = palette.colors[static_cast<int>(Token::Accent)];
        } else if (pressed_) {
            fill = palette.colors[static_cast<int>(Token::ControlFillPressed)];
        } else if (hovered_) {
            fill = palette.colors[static_cast<int>(Token::ControlFillHover)];
        }
    }
    const float radius = Get<float>(SlotOf("CornerRadius"));
    ctx.FillRoundRect(box, radius, fill);
    const Thickness border = Get<Thickness>(SlotOf("BorderThickness"));
    const float borderWidth = std::max({border.l, border.t, border.r, border.b});
    ctx.StrokeRect(box, palette.colors[static_cast<int>(checked ? Token::Accent : Token::CardBorder)],
                   focused_ ? std::max(1.5f, borderWidth) : borderWidth, radius);

    Color fg = palette.colors[static_cast<int>(Token::TextPrimary)];
    if (!enabled) fg = palette.colors[static_cast<int>(Token::TextDisabled)];
    else if (checked) fg = palette.colors[static_cast<int>(Token::TextOnAccent)];
    fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    if (!enabled) fg = palette.colors[static_cast<int>(Token::TextDisabled)];
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect textBox{box.x + pad.l, box.y + pad.t,
                       std::max(0.0f, box.w - pad.H()), std::max(0.0f, box.h - pad.V())};
    ctx.DrawText(Get<std::wstring>(SlotOf("Content")), textBox, fg,
                 Get<float>(SlotOf("FontSize")), Get<int>(SlotOf("FontWeight")),
                 TextAlign::Center);
}

Widget* ToggleButton::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr; // disabled = not a hit
    return bounds_.Contains(p) ? this : nullptr;
}

void ToggleButton::OnPointerDown(const Point&) { SetPressed(true); Invalidate(AffectsRender); }

void ToggleButton::OnPointerUp(const Point& local) {
    const bool wasPressed = pressed_;
    SetPressed(false);
    // Only a press that both started and ended inside counts, so dragging off cancels
    // -- the behaviour every button has and users notice immediately when missing.
    if (wasPressed && bounds_.Contains(local)) Toggle();
    Invalidate(AffectsRender);
}

bool ToggleButton::OnKeyDown(int vk) {
    if (vk == KeySpace || vk == KeyReturn) {
        Toggle();
        return true;
    }
    return false;
}

void ToggleButton::Toggle() {
    const int slot = SlotOf("IsChecked");
    if (slot < 0) return;
    // Published as a user edit (fromBinding=true) so a TwoWay binding pushes it to the
    // ViewModel: this is the user changing the value, not us echoing it back.
    SetSlotValue(slot, Value::Bool(!Get<bool>(slot)), true);
}

// ---------------------------------------------------------------------------
// ToggleSwitch
// ---------------------------------------------------------------------------
namespace {
constexpr float kSwitchTrackW = 40.0f;
constexpr float kSwitchTrackH = 20.0f;
constexpr float kSwitchKnobInset = 3.0f;
} // namespace

Size ToggleSwitch::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float textW = 0.0f;
    if (!text.empty()) {
        textW = static_cast<float>(text.size()) * fontSize * 0.55f;
        if (ITextService* svc = TextSystem::Get()) textW = svc->Measure(text, fontSize, WeightNormal).w;
        textW += 10.0f; // gap between label and track
    }
    desired_ = Size{kSwitchTrackW + textW + margin.H(),
                    std::max(kSwitchTrackH, fontSize * 1.33f) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void ToggleSwitch::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool enabled = Get<bool>(SlotOf("IsEnabled"));
    const bool on = Get<bool>(SlotOf("IsChecked"));

    // Track is vertically centred against the label.
    const Rect track{box.x, box.y + (box.h - kSwitchTrackH) * 0.5f, kSwitchTrackW, kSwitchTrackH};
    Color trackColor = ResolveColor(Get<Color>(SlotOf(on ? "OnColor" : "OffColor")), palette);
    if (trackColor.a <= 0) {
        trackColor = palette.colors[static_cast<int>(on ? Token::Accent : Token::ControlFillPressed)];
        if (!enabled) trackColor = palette.colors[static_cast<int>(Token::ControlFill)];
    }
    ctx.FillRoundRect(track, kSwitchTrackH * 0.5f, trackColor);
    ctx.StrokeRect(track, palette.colors[static_cast<int>(Token::CardBorder)], 1.0f,
                   kSwitchTrackH * 0.5f);

    // The knob's position is the state. Sliding it is what makes a switch read faster
    // than a checkbox at small sizes.
    const float knobD = kSwitchTrackH - kSwitchKnobInset * 2;
    const float knobX = on ? track.x + track.w - knobD - kSwitchKnobInset
                           : track.x + kSwitchKnobInset;
    Color knobColor = ResolveColor(Get<Color>(SlotOf("KnobColor")), palette);
    if (knobColor.a <= 0) {
        knobColor = enabled ? palette.colors[static_cast<int>(Token::CardBackground)]
                            : palette.colors[static_cast<int>(Token::AppBackground)];
    }
    ctx.FillEllipse(Rect{knobX, track.y + kSwitchKnobInset, knobD, knobD}, knobColor);

    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    if (!text.empty()) {
        Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
        if (!enabled) fg = palette.colors[static_cast<int>(Token::TextDisabled)];
        ctx.DrawText(text, Rect{track.Right() + 10.0f, box.y, box.Right() - track.Right() - 10.0f, box.h},
                     fg, Get<float>(SlotOf("FontSize")), WeightNormal, TextAlign::Left);
    }
    if (focused_) {
        ctx.StrokeRect(track.Inflate(2.0f), palette.colors[static_cast<int>(Token::Accent)], 1.0f, 12.0f);
    }
}

Widget* ToggleSwitch::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    return bounds_.Contains(p) ? this : nullptr;
}

void ToggleSwitch::OnPointerUp(const Point& local) {
    if (bounds_.Contains(local)) Toggle();
}

bool ToggleSwitch::OnKeyDown(int vk) {
    if (vk == KeySpace || vk == KeyReturn) {
        Toggle();
        return true;
    }
    return false;
}

void ToggleSwitch::Toggle() {
    const int slot = SlotOf("IsChecked");
    if (slot < 0) return;
    SetSlotValue(slot, Value::Bool(!Get<bool>(slot)), true);
}

// ---------------------------------------------------------------------------
// HyperlinkButton
// ---------------------------------------------------------------------------
Size HyperlinkButton::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float textW = static_cast<float>(text.size()) * fontSize * 0.55f;
    float lineH = fontSize * 1.33f;
    if (ITextService* svc = TextSystem::Get()) {
        const Size m = svc->Measure(text, fontSize, WeightNormal);
        textW = m.w;
        lineH = std::max(lineH, m.h);
    }
    desired_ = Size{textW + margin.H(), lineH + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void HyperlinkButton::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool enabled = Get<bool>(SlotOf("IsEnabled"));
    Color fg = enabled ? palette.colors[static_cast<int>(Token::Accent)]
                       : palette.colors[static_cast<int>(Token::TextDisabled)];
    fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    if (!enabled) fg = palette.colors[static_cast<int>(Token::TextDisabled)];

    const float fontSize = Get<float>(SlotOf("FontSize"));
    std::wstring content = Get<std::wstring>(SlotOf("Content"));
    const int trimSlot = SlotOf("TextTrimming");
    if (trimSlot >= 0 && Get<int>(trimSlot) == 1) {
        content = TrimToWidth(content, TextSystem::Get(), fontSize, WeightNormal, box.w, L"");
    }
    ctx.DrawText(content, box, fg, fontSize, WeightNormal, TextAlign::Left);
    // Underline on hover and while focused, not always: a permanent underline makes a
    // page of links look like a wall of rules, and the accent colour already carries
    // the affordance.
    if ((hovered_ || focused_) && enabled) {
        const float lineH = TextSystem::Get() ? TextSystem::Get()->LineHeight(fontSize)
                                              : fontSize * 1.33f;
        float textW = static_cast<float>(content.size()) * fontSize * 0.55f;
        if (ITextService* svc = TextSystem::Get()) {
            textW = svc->Measure(content, fontSize, WeightNormal).w;
        }
        const float y = box.y + (box.h - lineH) * 0.5f + lineH - 1.0f;
        ctx.DrawLine(Point{box.x, y}, Point{box.x + std::min(textW, box.w), y}, fg, 1.0f);

        // ToolTip is hover-only decoration on the link itself. The link keeps
        // its own hit testing, so the bubble can never swallow a click.
        const int tipSlot = SlotOf("ToolTip");
        const std::wstring tip = tipSlot >= 0 ? Get<std::wstring>(tipSlot) : std::wstring();
        if (!tip.empty()) {
            constexpr float tipFont = 11.0f;
            constexpr float padX = 8.0f;
            constexpr float padY = 4.0f;
            ITextService* svc = TextSystem::Get();
            const float tipTextW = svc ? svc->Measure(tip, tipFont, WeightNormal).w
                                       : static_cast<float>(tip.size()) * tipFont * 0.55f;
            const float tipLineH = svc ? svc->LineHeight(tipFont) : tipFont * 1.33f;
            const float w = std::min(tipTextW + padX * 2.0f, 520.0f);
            const float h = tipLineH + padY * 2.0f;
            const Rect bubble{std::max(0.0f, box.x + box.w - w), box.y + box.h + 2.0f, w, h};
            ctx.FillRoundRect(bubble, 4.0f, palette.colors[static_cast<int>(Token::CardBackground)]);
            ctx.StrokeRect(bubble, palette.colors[static_cast<int>(Token::CardBorder)], 1.0f, 4.0f);
            ctx.DrawText(tip, bubble, palette.colors[static_cast<int>(Token::TextPrimary)],
                         tipFont, WeightNormal, TextAlign::Center);
        }
    }
}

Widget* HyperlinkButton::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    return bounds_.Contains(p) ? this : nullptr;
}

void HyperlinkButton::OnPointerDown(const Point&) { SetPressed(true); Invalidate(AffectsRender); }

void HyperlinkButton::OnPointerUp(const Point& local) {
    const bool wasPressed = pressed_;
    SetPressed(false);
    if (wasPressed && bounds_.Contains(local)) Invoke();
    Invalidate(AffectsRender);
}

void HyperlinkButton::OnPointerEnter() {
    hovered_ = true;
    Invalidate(AffectsRender);
}

void HyperlinkButton::OnPointerLeave() {
    hovered_ = false;
    SetPressed(false);
    Invalidate(AffectsRender);
}

void HyperlinkButton::Invoke() {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    // Same contract as Button: the command is optional, and a link with no command is
    // legal (it still looks and focuses like one).
    ICommand* cmd = static_cast<ICommand*>(Get<RefPtr>(SlotOf("Command")).get());
    if (cmd != nullptr && cmd->CanExecute()) cmd->Execute();
}

// ---------------------------------------------------------------------------
// Slider
// ---------------------------------------------------------------------------
namespace {
constexpr float kSliderHeight = 28.0f;
constexpr float kSliderTrackH = 4.0f;
constexpr float kSliderThumbD = 14.0f;
constexpr float kSliderPadX = 8.0f;
} // namespace

Rect Slider::Track() const {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float w = std::max(0.0f, bounds_.w - margin.H() - kSliderPadX * 2);
    return Rect{bounds_.x + margin.l + kSliderPadX,
                bounds_.y + margin.t + (bounds_.h - margin.V()) * 0.5f - kSliderTrackH * 0.5f, w,
                kSliderTrackH};
}

float Slider::Fraction() const {
    const float minV = Get<float>(SlotOf("Minimum"));
    const float maxV = Get<float>(SlotOf("Maximum"));
    // A zero-width range is treated as "at minimum" rather than dividing by zero.
    if (maxV <= minV) return 0.0f;
    const float v = Get<float>(SlotOf("Value"));
    return std::clamp((v - minV) / (maxV - minV), 0.0f, 1.0f);
}

Size Slider::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // Fills the width it is given, like a progress bar: a slider sized to nothing is
    // not adjustable.
    const float w = available.w > 0 && available.w < 1.0e6f ? available.w : 200.0f;
    desired_ = Size{w, std::max(kSliderHeight, kSliderThumbD + 4.0f) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Slider::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Rect track = Track();
    if (track.w <= 0) return;
    ctx.FillRoundRect(track, kSliderTrackH * 0.5f,
                      palette.colors[static_cast<int>(Token::ControlFillPressed)]);

    // The filled portion up to the thumb is what makes the value readable without
    // doing arithmetic on the thumb position.
    const float fraction = Fraction();
    if (fraction > 0.0f) {
        ctx.FillRoundRect(Rect{track.x, track.y, track.w * fraction, track.h},
                          kSliderTrackH * 0.5f, palette.colors[static_cast<int>(Token::Accent)]);
    }

    const float cx = track.x + track.w * fraction;
    const float cy = track.y + track.h * 0.5f;
    const Color thumb = Get<bool>(SlotOf("IsEnabled"))
                            ? palette.colors[static_cast<int>(Token::Accent)]
                            : palette.colors[static_cast<int>(Token::TextDisabled)];
    // A ring around the thumb: the accent fill alone disappears against the filled
    // track it sits on.
    ctx.FillEllipse(Rect{cx - kSliderThumbD * 0.5f, cy - kSliderThumbD * 0.5f, kSliderThumbD,
                         kSliderThumbD},
                    palette.colors[static_cast<int>(Token::CardBackground)]);
    ctx.FillEllipse(Rect{cx - kSliderThumbD * 0.5f + 2.0f, cy - kSliderThumbD * 0.5f + 2.0f,
                         kSliderThumbD - 4.0f, kSliderThumbD - 4.0f},
                    thumb);
    if (focused_) {
        ctx.StrokeRect(Rect{cx - kSliderThumbD * 0.5f - 2.0f, cy - kSliderThumbD * 0.5f - 2.0f,
                            kSliderThumbD + 4.0f, kSliderThumbD + 4.0f},
                       palette.colors[static_cast<int>(Token::Accent)], 1.0f, 12.0f);
    }
}

Widget* Slider::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    // The whole row is grabbable, not just the 4px track: hunting for a 14px thumb with
    // the mouse is the most common complaint about slider implementations.
    return bounds_.Contains(p) ? this : nullptr;
}

void Slider::SetFromX(float x) {
    const Rect track = Track();
    if (track.w <= 0) return;
    const float fraction = std::clamp((x - track.x) / track.w, 0.0f, 1.0f);
    const float minV = Get<float>(SlotOf("Minimum"));
    const float maxV = Get<float>(SlotOf("Maximum"));
    float value = minV + (maxV - minV) * fraction;
    // Snap to StepFrequency when one is given, so a slider bound to a frequency list
    // cannot produce 3.7841.
    const float step = Get<float>(SlotOf("StepFrequency"));
    if (step > 0.0f) value = minV + std::round((value - minV) / step) * step;
    value = std::clamp(value, minV, maxV);
    // fromBinding=true: this is the user moving the control, so a TwoWay binding must
    // push it outward rather than have us echo it back.
    SetSlotValue(SlotOf("Value"), Value::Number(value), true);
}

void Slider::OnPointerDown(const Point& local) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    dragging_ = true;
    SetFromX(local.x);
}

void Slider::OnPointerMove(const Point& local) {
    if (!dragging_) return;
    SetFromX(local.x);
}

void Slider::OnPointerUp(const Point& local) {
    if (dragging_) SetFromX(local.x);
    dragging_ = false;
}

bool Slider::OnKeyDown(int vk) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return false;
    if (vk == KeyLeft) {
        Step(-1);
        return true;
    }
    if (vk == KeyRight) {
        Step(1);
        return true;
    }
    if (vk == KeyHome) {
        SetSlotValue(SlotOf("Value"), Value::Number(Get<float>(SlotOf("Minimum"))), true);
        return true;
    }
    if (vk == KeyEnd) {
        SetSlotValue(SlotOf("Value"), Value::Number(Get<float>(SlotOf("Maximum"))), true);
        return true;
    }
    return false;
}

void Slider::Step(int direction) {
    const float small = Get<float>(SlotOf("SmallChange"));
    const float snap = Get<float>(SlotOf("StepFrequency"));
    const float step = small > 0.0f ? small
                       : snap > 0.0f ? snap
                       : std::max(1.0f, (Get<float>(SlotOf("Maximum")) - Get<float>(SlotOf("Minimum"))) / 20.0f);
    const float value = Get<float>(SlotOf("Value")) + step * static_cast<float>(direction);
    SetSlotValue(SlotOf("Value"),
                 Value::Number(std::clamp(value, Get<float>(SlotOf("Minimum")),
                                          Get<float>(SlotOf("Maximum")))),
                 true);
}

// ---------------------------------------------------------------------------
// Splitter
// ---------------------------------------------------------------------------
Size Splitter::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    // A divider is chrome, not content: it is exactly as thick as it was told to
    // be on the split axis and takes the parent's extent on the other one (an Auto
    // Grid track sizes to this width, which is the whole point).
    const float thickness = std::max(1.0f, Get<float>(SlotOf("Thickness")));
    const bool horizontal = Get<int>(SlotOf("Orientation")) == 0;
    desired_ = horizontal ? Size{thickness + margin.H(), margin.V()}
                          : Size{margin.H(), thickness + margin.V()};
    (void)available;
    ApplySizeConstraints();
    return desired_;
}

void Splitter::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;

    Color fill = Get<Color>(SlotOf("Brush"));
    if (fill.token == Token::None && fill.a <= 0.0f) {
        // No brush declared: the divider still needs to be visible, and the palette's
        // border colour is exactly the "a line between two surfaces" colour.
        fill = Color{0, 0, 0, 1, Token::CardBorder};
    }
    if (Hovered() || dragging_) fill = Get<Color>(SlotOf("HoverBrush"));
    ctx.FillRect(box, ResolveColor(fill, palette));

    // A grip in the middle is what makes the strip read as draggable rather than
    // as a border between two panels. Drawn as three short segments because
    // PaintCtx has no path language.
    const Color grip = ResolveColor(Color{0, 0, 0, 1, Token::TextSecondary}, palette);
    const bool horizontal = Get<int>(SlotOf("Orientation")) == 0;
    const float cx = box.x + box.w * 0.5f;
    const float cy = box.y + box.h * 0.5f;
    for (int i = -1; i <= 1; ++i) {
        if (horizontal) {
            ctx.DrawLine(Point{cx - 1.0f, cy + i * 5.0f - 4.0f},
                         Point{cx + 1.0f, cy + i * 5.0f - 4.0f}, grip, 1.0f);
        } else {
            ctx.DrawLine(Point{cx + i * 5.0f - 4.0f, cy - 1.0f},
                         Point{cx + i * 5.0f - 4.0f, cy + 1.0f}, grip, 1.0f);
        }
    }
}

Widget* Splitter::HitTest(const Point& p) {
    if (!IsVisible()) return nullptr;
    const Point local{p.x - PaintOffset().x, p.y - PaintOffset().y};
    return bounds_.Contains(local) ? this : nullptr;
}

void Splitter::OnPointerDown(const Point& local) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    dragging_ = true;
    SetPressed(true);
    // Window space, deliberately: the divider moves with the layout the drag
    // causes, so a delta measured against its own (moving) bounds would stall.
    grabWindow_ = (Get<int>(SlotOf("Orientation")) == 0 ? bounds_.x : bounds_.y) +
                  (Get<int>(SlotOf("Orientation")) == 0 ? local.x : local.y);
    grabValue_ = Get<float>(SlotOf("Value"));
    Invalidate(AffectsRender);
}

void Splitter::SetFromWindow(float windowAlong) {
    float value = grabValue_ + (windowAlong - grabWindow_);
    const float minimum = Get<float>(SlotOf("Minimum"));
    const float maximum = Get<float>(SlotOf("Maximum"));
    value = std::max(value, minimum);
    if (maximum > minimum) value = std::min(value, maximum);
    // fromBinding = true: this is the user moving the divider, so a TwoWay binding
    // must push it outward rather than echo it back (see Slider::SetFromX).
    SetSlotValue(SlotOf("Value"), Value::Number(value), true);
}

void Splitter::OnPointerMove(const Point& local) {
    if (!dragging_) return;
    SetFromWindow((Get<int>(SlotOf("Orientation")) == 0 ? bounds_.x : bounds_.y) +
                  (Get<int>(SlotOf("Orientation")) == 0 ? local.x : local.y));
}

void Splitter::OnPointerUp(const Point& local) {
    if (dragging_) OnPointerMove(local);
    dragging_ = false;
    SetPressed(false);
    Invalidate(AffectsRender);
}

void Splitter::OnPointerEnter() {
    SetHovered(true);
    Invalidate(AffectsRender);
}

void Splitter::OnPointerLeave() {
    SetHovered(false);
    Invalidate(AffectsRender);
}

bool Splitter::OnKeyDown(int vk) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return false;
    const bool horizontal = Get<int>(SlotOf("Orientation")) == 0;
    const int step = std::max(1, static_cast<int>(Get<float>(SlotOf("StepFrequency"))));
    int delta = 0;
    if (vk == (horizontal ? KeyLeft : KeyUp)) delta = -step;
    else if (vk == (horizontal ? KeyRight : KeyDown)) delta = step;
    else if (vk == KeyHome) {
        SetSlotValue(SlotOf("Value"), Value::Number(Get<float>(SlotOf("Minimum"))), true);
        return true;
    } else if (vk == KeyEnd) {
        const float maximum = Get<float>(SlotOf("Maximum"));
        if (maximum > Get<float>(SlotOf("Minimum"))) {
            SetSlotValue(SlotOf("Value"), Value::Number(maximum), true);
            return true;
        }
        return false;
    } else {
        return Widget::OnKeyDown(vk);
    }
    SetSlotValue(SlotOf("Value"), Value::Number(Get<float>(SlotOf("Value")) + delta), true);
    return true;
}

// ---------------------------------------------------------------------------
// RepeatButton
// ---------------------------------------------------------------------------
Size RepeatButton::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float textW = static_cast<float>(text.size()) * fontSize * 0.55f;
    float lineH = fontSize * 1.33f;
    if (ITextService* svc = TextSystem::Get()) {
        const Size m = svc->Measure(text, fontSize, WeightNormal);
        textW = m.w;
        lineH = std::max(lineH, m.h);
    }
    desired_ = Size{textW + 32.0f + margin.H(), std::max(lineH, 16.0f) + 14.0f + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void RepeatButton::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool enabled = Get<bool>(SlotOf("IsEnabled"));
    Color fill = palette.colors[static_cast<int>(Token::ControlFill)];
    if (!enabled) fill = palette.colors[static_cast<int>(Token::AppBackground)];
    else if (pressed_) fill = palette.colors[static_cast<int>(Token::ControlFillPressed)];
    else if (hovered_) fill = palette.colors[static_cast<int>(Token::ControlFillHover)];
    ctx.FillRoundRect(box, 4.0f, fill);
    ctx.StrokeRect(box, palette.colors[static_cast<int>(Token::CardBorder)], 1.0f, 4.0f);
    Color fg = palette.colors[static_cast<int>(enabled ? Token::TextPrimary : Token::TextDisabled)];
    ctx.DrawText(Get<std::wstring>(SlotOf("Content")), box, fg, Get<float>(SlotOf("FontSize")),
                 WeightNormal, TextAlign::Center);
    if (focused_) {
        ctx.StrokeRect(box.Inflate(1.0f), palette.colors[static_cast<int>(Token::Accent)], 1.0f, 4.0f);
    }
}

Widget* RepeatButton::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    return bounds_.Contains(p) ? this : nullptr;
}

void RepeatButton::OnPointerDown(const Point&) {
    SetPressed(true);
    // Fires on press, not release: a repeat button is for stepping a value, and waiting
    // for release makes holding pointless.
    Invoke();
    Invalidate(AffectsRender);
}

void RepeatButton::OnPointerUp(const Point&) {
    SetPressed(false);
    Invalidate(AffectsRender);
}

void RepeatButton::Invoke() {
    if (!Get<bool>(SlotOf("IsEnabled"))) return;
    ICommand* cmd = static_cast<ICommand*>(Get<RefPtr>(SlotOf("Command")).get());
    if (cmd != nullptr && cmd->CanExecute()) cmd->Execute();
}


// ---------------------------------------------------------------------------
// PasswordBox
// ---------------------------------------------------------------------------
std::wstring PasswordBox::Mask(size_t count) {
    // U+2022 BULLET: present in every UI font, and unlike '*' it sits centred on the line
    // instead of raised, so a masked field does not look like it has a different baseline.
    return std::wstring(count, L'\u2022');
}

std::wstring PasswordBox::DisplayText() const {
    return Mask(Get<std::wstring>(SlotOf("Text")).size());
}

void PasswordBox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    // Everything except the character source is TextBox's: the frame, padding, focus
    // ring, clipping and caret all stay identical by construction. Only DisplayText
    // differs, which is why masking is one override rather than a parallel control.
    TextBox::OnPaint(ctx, palette);
}

// ---------------------------------------------------------------------------
// NumberBox
// ---------------------------------------------------------------------------
bool NumberBox::ParseNumber(const std::wstring& text, double& out) {
    if (text.empty()) return false;
    wchar_t* end = nullptr;
    const double value = std::wcstod(text.c_str(), &end);
    // The WHOLE string must be consumed: wcstod happily parses "12abc" as 12, which
    // would silently accept a typo as a valid number.
    if (end == nullptr || *end != L'\0') return false;
    out = value;
    return true;
}

void NumberBox::Revalidate() {
    double parsed = 0;
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    const bool ok = ParseNumber(text, parsed);
    const int slotValid = SlotOf("IsValid");
    if (slotValid >= 0) {
        // Range is checked too, but an out-of-range number is still a NUMBER: the value
        // is published either way so a ViewModel can clamp it, while IsValid reports that
        // it needs attention.
        const bool inRange = ok && parsed >= Get<float>(SlotOf("Minimum")) &&
                             parsed <= Get<float>(SlotOf("Maximum"));
        if (Get<bool>(slotValid) != inRange) SetSlotValue(slotValid, Value::Bool(inRange));
    }
    const int slotValue = SlotOf("Value");
    if (slotValue >= 0 && ok) SetSlotValue(slotValue, Value::Number(parsed));
    Invalidate(AffectsRender);
}

void NumberBox::OnSlotChanged(int slot, const Value& value) {
    TextBox::OnSlotChanged(slot, value);
    // Recompute whenever Text changes, including when a BINDING pushes a value in. Not
    // only on keystrokes: a ViewModel setting Text="abc" must also mark it invalid.
    if (slot == SlotOf("Text")) Revalidate();
}

Size NumberBox::Measure(const Size& available) {
    // Same frame as a text box; the narrow default comes from MaxWidth in the type table
    // rather than from a special case here.
    return TextBox::Measure(available);
}

void NumberBox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    TextBox::OnPaint(ctx, palette);
    // An invalid entry gets an accent border, because IsValid alone is invisible: the
    // whole point of reporting validity is that the user can see it.
    if (Get<bool>(SlotOf("IsValid"))) return;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t, bounds_.w - margin.H(),
                   bounds_.h - margin.V()};
    if (box.w <= 0 || box.h <= 0) return;
    ctx.StrokeRect(box, palette.colors[static_cast<int>(Token::Accent)], 1.5f, 4.0f);
}

// ---------------------------------------------------------------------------
// RadioButton
// ---------------------------------------------------------------------------
Size RadioButton::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring text = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float textW = static_cast<float>(text.size()) * fontSize * 0.55f;
    float lineH = fontSize * 1.33f;
    if (ITextService* svc = TextSystem::Get()) {
        const Size m = svc->Measure(text, fontSize, WeightNormal);
        textW = m.w;
        lineH = std::max(lineH, m.h);
    }
    desired_ = Size{24.0f + textW + margin.H(), std::max(lineH, 20.0f) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void RadioButton::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool checked = Get<bool>(SlotOf("IsChecked"));
    const float size = 16.0f;
    const Rect ring{box.x + 2.0f, box.y + (box.h - size) * 0.5f, size, size};
    const Color accent = palette.colors[static_cast<int>(Token::Accent)];

    // A ring plus a filled centre dot: the checked state has to be distinguishable from
    // a checkbox's tick at a glance, which a rounded square would not be.
    ctx.FillEllipse(ring, palette.colors[static_cast<int>(Token::ControlFill)]);
    ctx.StrokeRect(ring, palette.colors[static_cast<int>(checked ? Token::Accent : Token::TextSecondary)],
                   checked ? 2.0f : 1.0f, size * 0.5f);
    if (checked) {
        const float dot = size - 8.0f;
        ctx.FillEllipse(Rect{ring.x + 4.0f, ring.y + 4.0f, dot, dot}, accent);
    }

    const Color fg = ResolveColor(Get<Color>(SlotOf("Foreground")), palette);
    ctx.DrawText(Get<std::wstring>(SlotOf("Content")),
                 Rect{ring.Right() + 8.0f, box.y, box.Right() - ring.Right() - 8.0f, box.h}, fg,
                 Get<float>(SlotOf("FontSize")), WeightNormal, TextAlign::Left);
    if (focused_) {
        ctx.StrokeRect(box.Inflate(1.0f), accent, 1.0f, 4.0f);
    }
}

Widget* RadioButton::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    return bounds_.Contains(p) ? this : nullptr;
}

void RadioButton::OnPointerUp(const Point& local) {
    if (bounds_.Contains(local)) Toggle();
}

bool RadioButton::OnKeyDown(int vk) {
    if (vk == KeySpace) {
        Toggle();
        return true;
    }
    return false;
}

void RadioButton::Toggle() {
    // Clicking an already-checked radio does NOT uncheck it: a radio group always has a
    // selection, which is the whole difference from a checkbox.
    Select();
}

void RadioButton::Select() {
    const int slot = SlotOf("IsChecked");
    if (slot < 0) return;
    SetSlotValue(slot, Value::Bool(true), true);

    // Clear the rest of the group. Walking the whole tree rather than the parent is
    // deliberate: radios in one group are routinely spread across panels.
    const std::wstring group = Get<std::wstring>(SlotOf("GroupName"));
    Widget* root = Root();
    if (root == nullptr) return;
    std::vector<RadioButton*> peers;
    std::function<void(Widget*)> collect = [&](Widget* w) {
        if (w == nullptr) return;
        if (auto* radio = dynamic_cast<RadioButton*>(w)) {
            if (radio != this && radio->Get<std::wstring>(radio->SlotOf("GroupName")) == group) {
                peers.push_back(radio);
            }
        }
        for (auto& c : w->Children()) collect(c.get());
    };
    collect(root);
    for (RadioButton* peer : peers) {
        const int peerSlot = peer->SlotOf("IsChecked");
        if (peerSlot >= 0 && peer->Get<bool>(peerSlot)) {
            peer->SetSlotValue(peerSlot, Value::Bool(false), true);
        }
    }
}

// ---------------------------------------------------------------------------
// RelativePanel
// ---------------------------------------------------------------------------
namespace {
constexpr float kRelativePad = 12.0f;
} // namespace

size_t RelativePanel::IndexOfName(const std::string& name) const {
    if (name.empty()) return static_cast<size_t>(-1);
    for (size_t i = 0; i < children_.size(); ++i) {
        if (children_[i] && children_[i]->Name() == name) return i;
    }
    return static_cast<size_t>(-1);
}

Size RelativePanel::MeasureChild(size_t index, const Size& available) {
    if (index >= children_.size() || !children_[index]) return Size{0, 0};
    return children_[index]->MeasureCached(available);
}

Size RelativePanel::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float innerW = std::max(0.0f, available.w - margin.H() - pad.H());
    measured_.assign(children_.size(), Size{0, 0});
    placed_.assign(children_.size(), Rect{});
    done_.assign(children_.size(), false);

    // Measure every child with the available space, then place them to find the extent.
    // Placement is needed during Measure because a panel's desired size depends on where
    // its children landed -- RelativePanel is unique in that respect.
    for (size_t i = 0; i < children_.size(); ++i) {
        measured_[i] = MeasureChild(i, Size{innerW, available.h});
    }
    std::fill(done_.begin(), done_.end(), false);
    float maxX = 0.0f;
    float maxY = 0.0f;
    for (size_t i = 0; i < children_.size(); ++i) {
        const Rect r = PlaceChild(i, 0);
        placed_[i] = r;
        maxX = std::max(maxX, r.Right());
        maxY = std::max(maxY, r.Bottom());
    }
    desired_ = Size{maxX + pad.H() + margin.H(), maxY + pad.V() + margin.V()};
    // Fill the width it is given: a panel anchored inside a card should span the card.
    if (available.w > 0 && available.w < 1.0e6f) desired_.w = available.w;
    ApplySizeConstraints();
    return desired_;
}

Rect RelativePanel::PlaceChild(size_t index, int depth) {
    if (index >= children_.size() || !children_[index]) return Rect{};
    if (done_[index]) return placed_[index];
    // A cycle (A right-of B, B right-of A) would recurse forever. Past a small depth the
    // child is placed at the origin and left there: a wrong position is a bug the author
    // can see, an infinite loop is one they cannot diagnose.
    if (depth > 8) {
        done_[index] = true;
        placed_[index] = Rect{0, 0, measured_[index].w, measured_[index].h};
        return placed_[index];
    }
    Widget* self = children_[index].get();
    const Size size = measured_[index];
    float x = 0.0f;
    float y = 0.0f;
    auto slot = [&](const char* name) { return self->SlotOf(name); };

    // LeftOf / RightOf establish x; Above / Below establish y. Align* overrides the other
    // axis. An unknown anchor name is ignored rather than fatal: the panel keeps a usable
    // position and the validator has already reported the typo.
    // WideToUtf8, not a raw iterator range: copying wchar_t into char silently
    // truncates non-ASCII names (C4244) and breaks Chinese x:Name anchors.
    const std::string rightOf = WideToUtf8(self->Get<std::wstring>(slot("RelativePanel.RightOf")));
    const std::string leftOf = WideToUtf8(self->Get<std::wstring>(slot("RelativePanel.LeftOf")));
    const std::string below = WideToUtf8(self->Get<std::wstring>(slot("RelativePanel.Below")));
    const std::string above = WideToUtf8(self->Get<std::wstring>(slot("RelativePanel.Above")));

    const size_t kNoAnchor = static_cast<size_t>(-1);
    size_t other = IndexOfName(rightOf);
    if (other != kNoAnchor) {
        const Rect r = PlaceChild(other, depth + 1);
        done_[other] = true;
        x = r.Right() + kRelativePad;
        y = r.y;
    } else if ((other = IndexOfName(leftOf)) != kNoAnchor) {
        const Rect r = PlaceChild(other, depth + 1);
        done_[other] = true;
        x = r.x - size.w - kRelativePad;
        y = r.y;
    }
    other = IndexOfName(below);
    if (other != kNoAnchor) {
        const Rect r = PlaceChild(other, depth + 1);
        done_[other] = true;
        y = r.Bottom() + kRelativePad;
        if (rightOf.empty() && leftOf.empty()) x = r.x;
    } else if ((other = IndexOfName(above)) != kNoAnchor) {
        const Rect r = PlaceChild(other, depth + 1);
        done_[other] = true;
        y = r.y - size.h - kRelativePad;
        if (rightOf.empty() && leftOf.empty()) x = r.x;
    }

    if (self->Get<bool>(slot("RelativePanel.AlignRightWithPanel"))) {
        x = std::max(0.0f, bounds_.w - size.w);
    } else if (self->Get<bool>(slot("RelativePanel.AlignHorizontalCenterWithPanel"))) {
        x = std::max(0.0f, (bounds_.w - size.w) * 0.5f);
    }
    if (self->Get<bool>(slot("RelativePanel.AlignBottomWithPanel"))) {
        y = std::max(0.0f, bounds_.h - size.h);
    } else if (self->Get<bool>(slot("RelativePanel.AlignVerticalCenterWithPanel"))) {
        y = std::max(0.0f, (bounds_.h - size.h) * 0.5f);
    }

    placed_[index] = Rect{x, y, size.w, size.h};
    done_[index] = true;
    return placed_[index];
}

void RelativePanel::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const Rect content{finalRect.x + margin.l + pad.l, finalRect.y + margin.t + pad.t,
                       std::max(0.0f, finalRect.w - margin.H() - pad.H()),
                       std::max(0.0f, finalRect.h - margin.V() - pad.V())};
    // Re-place against the FINAL size: the panel fills its width, so AlignRight anchors
    // computed during Measure (at a possibly smaller width) would otherwise sit in the
    // wrong place.
    bounds_ = content;
    std::fill(done_.begin(), done_.end(), false);
    for (size_t i = 0; i < children_.size(); ++i) {
        const Rect r = PlaceChild(i, 0);
        if (!children_[i]) continue;
        children_[i]->ArrangeCached(Rect{content.x + r.x, content.y + r.y, r.w, r.h});
    }
}

void RelativePanel::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    (void)ctx;
    (void)palette;
    // A panel is transparent: drawing a fill here would hide whatever it is placed on.
}

// ---------------------------------------------------------------------------
// Image
// ---------------------------------------------------------------------------
namespace {
// The placeholder is a light grey box with a diagonal: recognisably "no picture" rather
// than an invisible hole, and it needs no asset.
constexpr float kImagePlaceholder = 48.0f;
} // namespace

void SvgImage::EnsureDecoded() {
    constexpr int kRasterSize = 128;
    const std::wstring source = Get<std::wstring>(SlotOf("Source"));
    if (source == decodedSource_ && decodedSize_ == kRasterSize && bitmap_) return;
    decodedSource_ = source;
    decodedSize_ = kRasterSize;
    bitmap_.reset();
    if (source.empty()) return;

    std::unique_ptr<lunasvg::Document> document;
    if (source.rfind(L"res:svg/", 0) == 0) {
        const int id = std::wcstol(source.substr(8).c_str(), nullptr, 10);
        WamlLoadResult payload = LoadWamlResource(L"SVG", id);
        if (payload.ok) document = lunasvg::Document::loadFromData(payload.text);
    } else {
        const std::wstring path = ResolveAssetPath(source);
        if (!path.empty()) document = lunasvg::Document::loadFromFile(WideToUtf8(path));
    }
    if (!document) return;
    lunasvg::Bitmap rendered = document->renderToBitmap(kRasterSize, kRasterSize, 0x00000000);
    if (rendered.isNull() || rendered.width() <= 0 || rendered.height() <= 0) return;

    auto result = std::make_shared<Bitmap>();
    result->width = rendered.width();
    result->height = rendered.height();
    result->pixels.resize(static_cast<size_t>(result->width) * result->height);
    const uint8_t* src = rendered.data();
    const int stride = rendered.stride();
    for (int y = 0; y < result->height; ++y) {
        const auto* row = reinterpret_cast<const uint32_t*>(src + static_cast<size_t>(y) * stride);
        for (int x = 0; x < result->width; ++x) {
            const uint32_t premultiplied = row[x];
            const uint32_t a = (premultiplied >> 24) & 0xFF;
            uint32_t out = 0;
            if (a != 0) {
                const auto straight = [a](uint32_t value) {
                    return std::min<uint32_t>(255, value * 255 / a);
                };
                const uint32_t r = straight((premultiplied >> 16) & 0xFF);
                const uint32_t g = straight((premultiplied >> 8) & 0xFF);
                const uint32_t b = straight(premultiplied & 0xFF);
                out = (a << 24) | (r << 16) | (g << 8) | b;
            }
            result->pixels[static_cast<size_t>(y) * result->width + x] = out;
        }
    }
    bitmap_ = result;
}

void SvgImage::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (slot == SlotOf("Source")) {
        decodedSource_.clear();
        decodedSize_ = 0;
        bitmap_.reset();
        tintedBitmap_.reset();
        tintedArgb_ = 0;
    }
}

Size SvgImage::Measure(const Size&) {
    EnsureDecoded();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float w = Get<float>(SlotOf("Width"));
    const float h = Get<float>(SlotOf("Height"));
    const float side = 30.0f;
    desired_ = Size{(w > 0 ? w : side) + margin.H(), (h > 0 ? h : side) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void SvgImage::Arrange(const Rect& finalRect) {
    Widget::Arrange(finalRect);
    const int wSlot = SlotOf("Width");
    const int hSlot = SlotOf("Height");
    const float w = wSlot >= 0 ? Get<float>(wSlot) : 0.0f;
    const float h = hSlot >= 0 ? Get<float>(hSlot) : 0.0f;
    if (w <= 0.0f || h <= 0.0f) return;
    // Grid hands every child the full cell. Keep the declared icon size and
    // centre it in that cell; otherwise Width/Height only affect Measure and the
    // bitmap is stretched back to the cell by OnPaint.
    bounds_ = Rect{bounds_.x + (bounds_.w - w) * 0.5f,
                   bounds_.y + (bounds_.h - h) * 0.5f, w, h};
}

void SvgImage::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    EnsureDecoded();
    if (!bitmap_) return;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;

    const int fgSlot = SlotOf("Foreground");
    const Color fgRaw = fgSlot >= 0 ? Get<Color>(fgSlot) : Color{};
    if (fgRaw.token == Token::None) {
        ctx.DrawBitmap(bitmap_.get(), box, nullptr);
        return;
    }
    const Color foreground = ResolveColor(fgRaw, palette);
    // Recolour the monochrome SVG to the resolved foreground, keeping the
    // per-pixel alpha (the strokes are anti-aliased). Cache by ARGB so a paint
    // does not rebuild the bitmap every frame.
    const auto toByte = [](float v) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    const uint32_t argb = (toByte(foreground.a) << 24) | (toByte(foreground.r) << 16) |
                          (toByte(foreground.g) << 8) | toByte(foreground.b);
    if (!tintedBitmap_ || tintedArgb_ != argb) {
        auto tinted = std::make_shared<Bitmap>();
        tinted->width = bitmap_->width;
        tinted->height = bitmap_->height;
        tinted->pixels.resize(bitmap_->pixels.size());
        for (size_t i = 0; i < bitmap_->pixels.size(); ++i) {
            const uint32_t a = (bitmap_->pixels[i] >> 24) & 0xFF;
            tinted->pixels[i] = (a << 24) | (argb & 0x00FFFFFF);
        }
        tintedBitmap_ = tinted;
        tintedArgb_ = argb;
    }
    ctx.DrawBitmap(tintedBitmap_.get(), box, nullptr);
}

void Image::EnsureDecoded() {
    const std::wstring source = Get<std::wstring>(SlotOf("Source"));
    if (source == decodedSource_ && bitmap_) return;
    decodedSource_ = source;
    bitmap_.reset();
    if (source.empty()) return;
    IImageService* service = ImageService();
    if (service == nullptr) return;
    // Source is a UTF-8 string on the wire; narrow it once here rather than in the
    // service, which deals only in paths-and-bytes. WideToUtf8, not a raw iterator
    // range: the latter truncates every non-ASCII path (and warns on C4244).
    const std::string narrow = WideToUtf8(source);
    bitmap_ = service->Load(narrow);
}

void Image::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (slot == SlotOf("Source")) {
        // Drop the cache so the next paint re-decodes. Doing it here rather than in paint
        // means a ViewModel that swaps the Source gets a fresh picture on the next frame.
        decodedSource_.clear();
        bitmap_.reset();
    }
}

Size Image::Measure(const Size& available) {
    (void)available;
    EnsureDecoded();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float w = Get<float>(SlotOf("Width"));
    const float h = Get<float>(SlotOf("Height"));
    // An explicit Width/Height wins (ApplySizeConstraints also honours it, but the natural
    // size has to be right first, or a missing image would report the placeholder size).
    float naturalW = kImagePlaceholder;
    float naturalH = kImagePlaceholder;
    if (bitmap_ && bitmap_->Valid()) {
        naturalW = static_cast<float>(bitmap_->width);
        naturalH = static_cast<float>(bitmap_->height);
        // Stretch fills its box; the default keeps the aspect ratio, because a squashed
        // photo is the most visible layout bug a picture can have.
        if (Get<int>(SlotOf("Stretch")) == 0 && w > 0) {
            naturalH = w * naturalH / naturalW;
            naturalW = w;
        } else if (Get<int>(SlotOf("Stretch")) == 0 && h > 0) {
            naturalW = h * naturalW / naturalH;
            naturalH = h;
        }
    }
    desired_ = Size{(w > 0 ? w : naturalW) + margin.H(), (h > 0 ? h : naturalH) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Image::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    EnsureDecoded();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    if (bitmap_ && bitmap_->Valid()) {
        const float bw = static_cast<float>(bitmap_->width);
        const float bh = static_cast<float>(bitmap_->height);
        // 0 Uniform, 1 Fill, 2 None, 3 UniformToFill.
        const int stretch = Get<int>(SlotOf("Stretch"));
        Rect dest = box;
        if (bw > 0.0f && bh > 0.0f) {
            if (stretch == 0) {
                const float s = std::min(box.w / bw, box.h / bh);
                const float dw = bw * s;
                const float dh = bh * s;
                dest = Rect{box.x + (box.w - dw) * 0.5f, box.y + (box.h - dh) * 0.5f, dw, dh};
            } else if (stretch == 2) {
                dest = Rect{box.x + (box.w - bw) * 0.5f, box.y + (box.h - bh) * 0.5f, bw, bh};
            } else if (stretch == 3) {
                const float s = std::max(box.w / bw, box.h / bh);
                const float dw = bw * s;
                const float dh = bh * s;
                dest = Rect{box.x + (box.w - dw) * 0.5f, box.y + (box.h - dh) * 0.5f, dw, dh};
            }
        }
        ctx.PushClip(box);
        ctx.DrawBitmap(bitmap_.get(), dest);
        ctx.PopClip();
        return;
    }
    // Placeholder: a muted fill with a diagonal, so an unloaded image is visible while
    // being obviously not the picture.
    const Color fill = palette.colors[static_cast<int>(Token::ControlFill)];
    ctx.FillRoundRect(box, 4.0f, fill);
    ctx.StrokeRect(box, palette.colors[static_cast<int>(Token::CardBorder)], 1.0f, 4.0f);
    ctx.DrawLine(Point{box.x + 4.0f, box.Bottom() - 4.0f},
                 Point{box.Right() - 4.0f, box.y + 4.0f},
                 palette.colors[static_cast<int>(Token::TextDisabled)], 1.0f);
}

// ---------------------------------------------------------------------------
// PersonPicture
// ---------------------------------------------------------------------------
std::wstring PersonPicture::Initials(const std::wstring& displayName) {
    std::wstring out;
    size_t i = 0;
    while (i < displayName.size() && out.size() < 2) {
        while (i < displayName.size() && displayName[i] == L' ') ++i;
        if (i >= displayName.size()) break;
        wchar_t ch = displayName[i];
        // Upper-case via towupper so a non-ASCII name gets a sensible glyph instead of a
        // raw byte.
        out.push_back(static_cast<wchar_t>(std::towupper(ch)));
        while (i < displayName.size() && displayName[i] != L' ') ++i;
    }
    if (out.empty()) out = L"?";
    return out;
}

void PersonPicture::EnsureDecoded() {
    const std::wstring source = Get<std::wstring>(SlotOf("Source"));
    if (source == decodedSource_ && bitmap_) return;
    decodedSource_ = source;
    bitmap_.reset();
    if (source.empty()) return;
    IImageService* service = ImageService();
    if (service == nullptr) return;
    const std::string narrow = WideToUtf8(source);
    bitmap_ = service->Load(narrow);
}

void PersonPicture::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (slot == SlotOf("Source")) {
        decodedSource_.clear();
        bitmap_.reset();
    }
}

Size PersonPicture::Measure(const Size& available) {
    (void)available;
    EnsureDecoded();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float d = Get<float>(SlotOf("Diameter"));
    const float side = d > 0 ? d : 40.0f;
    desired_ = Size{side + margin.H(), side + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void PersonPicture::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    EnsureDecoded();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float d = std::min(std::max(0.0f, bounds_.w - margin.H()),
                             std::max(0.0f, bounds_.h - margin.V()));
    if (d <= 0) return;
    const Rect circle{bounds_.x + margin.l, bounds_.y + margin.t, d, d};
    if (bitmap_ && bitmap_->Valid()) {
        // The circle IS the control: passing the crop rect tells the backend to mask the
        // bitmap to an ellipse rather than clip to a square.
        ctx.DrawBitmap(bitmap_.get(), circle, &circle);
        return;
    }
    ctx.FillEllipse(circle, palette.colors[static_cast<int>(Token::Accent)]);
    const std::wstring initials = Initials(Get<std::wstring>(SlotOf("DisplayName")));
    ctx.DrawText(initials, circle, palette.colors[static_cast<int>(Token::TextOnAccent)],
                 d * 0.4f, WeightSemiBold, TextAlign::Center);
}

// ---------------------------------------------------------------------------
// PopupBase
//
// The shared half of every "opens a floating card" control. Both Flyout and ComboBox used
// to carry their own copy of this, including the flag that drifted out of sync and left the
// control permanently unopenable (CODE_PLAN §7.25). It lives here once now.
// ---------------------------------------------------------------------------
namespace {
constexpr float kPopupPadX = 14.0f;
constexpr float kPopupPadY = 7.0f;
} // namespace

bool PopupBase::IsOpen() const {
    const int slot = SlotOf("IsOpen");
    return slot >= 0 && Get<bool>(slot);
}

Point PopupBase::AnchorPoint() const {
    // bounds_ is layout geometry; the page may be scrolled. The overlay lives in
    // window space, so convert before handing it the anchor.
    return ToWindow(Point{bounds_.x, bounds_.y + bounds_.h});
}

Widget* PopupBase::HitTest(const Point& p) {
    if (!Get<bool>(SlotOf("IsEnabled"))) return nullptr;
    return bounds_.Contains(p) ? this : nullptr;
}

void PopupBase::OnPointerEnter() {
    hovered_ = true;
    Invalidate(AffectsRender);
}

void PopupBase::OnPointerLeave() {
    hovered_ = false;
    SetPressed(false);
    Invalidate(AffectsRender);
}

void PopupBase::OnSlotChanged(int slot, const Value& value) {
    Widget::OnSlotChanged(slot, value);
    if (slot != SlotOf("IsOpen")) return;
    bool open = false;
    if (!ValueCodec<bool>::From(value, open)) return;
    // EVERY close path converges here: a click on the control, the layer dismissing itself,
    // and a ViewModel writing the binding. Keeping ownLayer_ in this one place is what makes
    // "close then reopen" work; each path clearing its own copy is how it broke before.
    if (open && !ownLayer_) {
        // A ViewModel set IsOpen=true. Ask the subclass what belongs in the card; if it has
        // nothing to say the write is ignored rather than opening an empty popup.
        OpenWith(BuildContentForSlotOpen(), PopupSize());
        return;
    }
    if (!open && ownLayer_) {
        ownLayer_ = false;
        OnPopupClosed();
        Invalidate(AffectsRender);
    }
}

void PopupBase::OpenWith(WidgetPtr content, Size size, int placement) {
    if (ownLayer_) return;
    Widget* root = Root();
    if (root == nullptr || root == this) return;

    // A reopen arrives with no freshly extracted child (the tree left the control
    // on the first open). Reuse the saved one instead of showing an empty card.
    if (content == nullptr) content = savedContent_;
    if (content == nullptr) content = CreateWidget("wui/StackPanel");
    savedContent_ = content;
    if (layer_ != nullptr) layer_->DetachContent();

    FlyoutRequest request;
    request.content = content.get();  // borrowed; savedContent_ owns it
    request.anchor = AnchorPoint();
    request.size = size.w > 0.0f || size.h > 0.0f ? size : PopupSize();
    request.placement = placement;
    request.lightDismiss = true;
    request.onClosed = [self = this] {
        // The layer closed itself (click outside, Escape). Report through the same slot the
        // control uses, so its appearance and any TwoWay binding agree with reality.
        self->ownLayer_ = false;
        if (self->Root() != nullptr && self->Root()->Overlay() != nullptr) {
            self->Root()->SetOverlay(nullptr);
        }
        self->OnPopupClosed();
        const int slot = self->SlotOf("IsOpen");
        if (slot >= 0) self->SetSlotValue(slot, Value::Bool(false), true);
        self->Invalidate(AffectsRender);
    };

    auto layer = MakeFlyoutLayer(std::move(request));
    ownLayer_ = true;
    layer_ = layer.get();
    root->SetOverlay(layer.release());
    const int slot = SlotOf("IsOpen");
    if (slot >= 0 && !Get<bool>(slot)) SetSlotValue(slot, Value::Bool(true), true);
    Invalidate(AffectsRender);
}

void PopupBase::ClosePopup() {
    if (!ownLayer_) return;
    ownLayer_ = false;
    OnPopupClosed();
    // Detach the layer here, not just lower the flag. Relying on the host to notice an
    // inactive layer meant the overlay stayed installed until the next input event, so an
    // immediate reopen (type two characters in a suggest box) installed nothing while the
    // stale card was still on screen.
    //
    // The comment this replaces worried about freeing the layer inside its own event handler.
    // That concern is real but belongs to the layer's own dismissal path (onClosed, which
    // clears the overlay itself); this function is only ever called from OUR code, where
    // returning into a destroyed layer is impossible.
    if (Widget* root = Root()) {
        if (root->Overlay() != nullptr) root->SetOverlay(nullptr);
    }
    const int slot = SlotOf("IsOpen");
    if (slot >= 0 && Get<bool>(slot)) SetSlotValue(slot, Value::Bool(false), true);
    Invalidate(AffectsRender);
}

// ---------------------------------------------------------------------------
// Popup -- the bare primitive
// ---------------------------------------------------------------------------
Size Popup::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring label = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float textW = static_cast<float>(label.size()) * fontSize * 0.55f;
    float lineH = fontSize * 1.33f;
    if (ITextService* svc = TextSystem::Get()) {
        const Size m = svc->Measure(label, fontSize, WeightNormal);
        textW = m.w;
        lineH = std::max(lineH, m.h);
    }
    // Same shape as the flyout button: a label plus a caret, so the two read as the same
    // kind of affordance.
    desired_ = Size{textW + kPopupPadX * 2 + 14.0f + margin.H(),
                    std::max(lineH, 16.0f) + kPopupPadY * 2 + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Popup::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool open = IsOpen();
    Color fill = palette.colors[static_cast<int>(Token::ControlFill)];
    if (Pressed()) fill = palette.colors[static_cast<int>(Token::ControlFillPressed)];
    else if (open || Hovered()) fill = palette.colors[static_cast<int>(Token::ControlFillHover)];
    ctx.FillRoundRect(box, 4.0f, fill);
    ctx.StrokeRect(box, palette.colors[static_cast<int>(open ? Token::Accent : Token::CardBorder)],
                   open ? 1.5f : 1.0f, 4.0f);

    const float fontSize = Get<float>(SlotOf("FontSize"));
    ctx.DrawText(Get<std::wstring>(SlotOf("Content")),
                 Rect{box.x + kPopupPadX, box.y, box.w - kPopupPadX * 2 - 12.0f, box.h},
                 palette.colors[static_cast<int>(Token::TextPrimary)], fontSize, WeightNormal,
                 TextAlign::Left);
    ctx.DrawText(open ? L"\u25B2" : L"\u25BC", Rect{box.Right() - 16.0f, box.y, 12.0f, box.h},
                 palette.colors[static_cast<int>(Token::TextSecondary)], 9.0f, WeightNormal,
                 TextAlign::Center);
    if (Focused()) {
        ctx.StrokeRect(box.Inflate(1.0f), palette.colors[static_cast<int>(Token::Accent)], 1.0f,
                       4.0f);
    }
}

WidgetPtr Popup::BuildContentForSlotOpen() {
    // Same extract-the-declared-child rule as the click path, so binding IsOpen and clicking
    // end up opening the same thing.
    if (Children().empty()) return nullptr;
    WidgetPtr content = Children().front();
    ClearChildren();
    return content;
}

void Popup::OnPointerDown(const Point&) { SetPressed(true); }

void Popup::OnPointerUp(const Point& local) {
    SetPressed(false);
    // A toggle only needs a release inside: a synthetic click or a keyboard activation
    // arrives without a matching press and must still work.
    if (!bounds_.Contains(local)) return;
    if (IsOpen()) {
        ClosePopup();
        return;
    }
    // The declared children ARE the card. One extraction path for clicks and for
    // ViewModel-driven opens; on a reopen there is no child left, and OpenWith
    // reuses the one the control kept alive.
    OpenWith(BuildContentForSlotOpen());
}

bool Popup::OnKeyDown(int vk) {
    if (vk == KeySpace || vk == KeyReturn) {
        if (IsOpen()) ClosePopup();
        else OnPointerUp(Point{bounds_.x + 1.0f, bounds_.y + 1.0f});
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Flyout
// ---------------------------------------------------------------------------

Size Flyout::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring label = Get<std::wstring>(SlotOf("Content"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    float textW = static_cast<float>(label.size()) * fontSize * 0.55f;
    float lineH = fontSize * 1.33f;
    if (ITextService* svc = TextSystem::Get()) {
        const Size m = svc->Measure(label, fontSize, WeightNormal);
        textW = m.w;
        lineH = std::max(lineH, m.h);
    }
    // A caret is drawn after the label, so the button is wide enough for both.
    desired_ = Size{textW + kPopupPadX * 2 + 14.0f + margin.H(),
                    std::max(lineH, 16.0f) + kPopupPadY * 2 + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void Flyout::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool open = Get<bool>(SlotOf("IsOpen"));
    Color fill = palette.colors[static_cast<int>(Token::ControlFill)];
    if (pressed_) fill = palette.colors[static_cast<int>(Token::ControlFillPressed)];
    else if (open || hovered_) fill = palette.colors[static_cast<int>(Token::ControlFillHover)];
    ctx.FillRoundRect(box, 4.0f, fill);
    ctx.StrokeRect(box, palette.colors[static_cast<int>(open ? Token::Accent : Token::CardBorder)],
                   open ? 1.5f : 1.0f, 4.0f);

    const float fontSize = Get<float>(SlotOf("FontSize"));
    ctx.DrawText(Get<std::wstring>(SlotOf("Content")),
                 Rect{box.x + kPopupPadX, box.y, box.w - kPopupPadX * 2 - 12.0f, box.h},
                 palette.colors[static_cast<int>(Token::TextPrimary)], fontSize, WeightNormal,
                 TextAlign::Left);
    // A caret, flipped while open: the button has to say which way it is pointing or the
    // user cannot tell whether the popup is already showing.
    ctx.DrawText(open ? L"\u25B2" : L"\u25BC",
                 Rect{box.Right() - 16.0f, box.y, 12.0f, box.h},
                 palette.colors[static_cast<int>(Token::TextSecondary)], 9.0f, WeightNormal,
                 TextAlign::Center);
    if (focused_) {
        ctx.StrokeRect(box.Inflate(1.0f), palette.colors[static_cast<int>(Token::Accent)], 1.0f, 4.0f);
    }
}

void Flyout::OnPointerDown(const Point&) { SetPressed(true); }

void Flyout::OnPointerUp(const Point& local) {
    SetPressed(false);
    // Only a release inside toggles. A release outside is the drag-off cancel.
    if (bounds_.Contains(local)) Toggle();
    Invalidate(AffectsRender);
}

bool Flyout::OnKeyDown(int vk) {
    if (vk == KeySpace || vk == KeyReturn) {
        Toggle();
        return true;
    }
    return false;
}

WidgetPtr Flyout::BuildContentForSlotOpen() {
    if (Children().empty()) return nullptr;
    WidgetPtr content = Children().front();
    ClearChildren();
    return content;
}

void Flyout::Toggle() {
    if (IsOpen()) {
        ClosePopup();
        return;
    }
    // Same extraction as the slot-driven path; on a reopen OpenWith reuses the
    // saved card instead of an empty one.
    OpenWith(BuildContentForSlotOpen());
}

// ---------------------------------------------------------------------------
// ToolTip
// ---------------------------------------------------------------------------
namespace {
constexpr float kTipFontSize = 11.0f;
constexpr float kTipPadX = 8.0f;
constexpr float kTipPadY = 4.0f;
} // namespace

Size ToolTip::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    float textW = static_cast<float>(text.size()) * kTipFontSize * 0.55f;
    float lineH = kTipFontSize * 1.33f;
    if (ITextService* svc = TextSystem::Get()) {
        const Size m = svc->Measure(text, kTipFontSize, WeightNormal);
        textW = m.w;
        lineH = std::max(lineH, m.h);
    }
    // Line height only: the bubble is drawn ON TOP of the content in the space the content
    // reserved, so a tooltip must not make its element taller than it would be without one.
    desired_ = Size{textW + kTipPadX * 2 + margin.H(), lineH + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void ToolTip::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    // Children are painted by PaintTree after this returns, so only the bubble is drawn
    // here. Drawing the child here too would paint it twice.
    if (!hovered_) return;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    if (text.empty()) return;
    const float textW = [&] {
        if (ITextService* svc = TextSystem::Get()) return svc->Measure(text, kTipFontSize, WeightNormal).w;
        return static_cast<float>(text.size()) * kTipFontSize * 0.55f;
    }();
    const float lineH = TextSystem::Get() ? TextSystem::Get()->LineHeight(kTipFontSize)
                                          : kTipFontSize * 1.33f;
    const float w = textW + kTipPadX * 2;
    const float h = lineH + kTipPadY * 2;
    // Below the content, inside the space the element already occupies. It may be clipped
    // by a tight parent, which is the acceptable trade for not stealing hover state.
    const Rect bubble{bounds_.x + margin.l, bounds_.y + margin.t + bounds_.h - margin.V() + 2.0f,
                      std::min(w, std::max(w, bounds_.w)), h};
    ctx.FillRoundRect(bubble, 4.0f, palette.colors[static_cast<int>(Token::CardBackground)]);
    ctx.StrokeRect(bubble, palette.colors[static_cast<int>(Token::CardBorder)], 1.0f, 4.0f);
    ctx.DrawText(text, bubble, palette.colors[static_cast<int>(Token::TextPrimary)], kTipFontSize,
                 WeightNormal, TextAlign::Center);
}

Widget* ToolTip::HitTest(const Point& p) {
    // Hits pass THROUGH to whatever is underneath: a tooltip labels a control, and making
    // it intercept clicks would break the control it describes.
    (void)p;
    return nullptr;
}

void ToolTip::OnPointerEnter() {
    hovered_ = true;
    Invalidate(AffectsRender);
}

void ToolTip::OnPointerLeave() {
    hovered_ = false;
    Invalidate(AffectsRender);
}

// ---------------------------------------------------------------------------
// ComboBox
// ---------------------------------------------------------------------------
namespace {
constexpr float kComboPadX = 10.0f;
constexpr float kComboPadY = 6.0f;
constexpr float kComboRowH = 28.0f;
constexpr float kComboMaxRows = 8.0f;
} // namespace

std::vector<std::wstring> ComboBox::SplitItems(const std::wstring& items) {
    std::vector<std::wstring> out;
    std::wstring current;
    for (wchar_t ch : items) {
        // ';' rather than ',' because item text routinely contains commas ("Paris,
        // France") and a separator that appears in real data is worse than a less pretty
        // one.
        if (ch == L';') {
            if (!current.empty()) out.push_back(current);
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    if (!current.empty()) out.push_back(current);
    return out;
}

Size ComboBox::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const std::vector<std::wstring> items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    // Wide enough for the widest item, so a longer choice is not clipped when selected.
    float widest = 0.0f;
    if (ITextService* svc = TextSystem::Get()) {
        for (const auto& item : items) {
            widest = std::max(widest, svc->Measure(item, fontSize, WeightNormal).w);
        }
    }
    if (widest <= 0.0f) widest = 80.0f;
    const float lineH = TextSystem::Get() ? TextSystem::Get()->LineHeight(fontSize)
                                          : fontSize * 1.33f;
    desired_ = Size{widest + kComboPadX * 2 + 24.0f + margin.H(),
                    std::max(lineH, 18.0f) + kComboPadY * 2 + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void ComboBox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const bool open = Get<bool>(SlotOf("IsOpen"));
    const Color accent = palette.colors[static_cast<int>(Token::Accent)];
    Color fill = palette.colors[static_cast<int>(Token::ControlFill)];
    if (hovered_ || open) fill = palette.colors[static_cast<int>(Token::ControlFillHover)];
    ctx.FillRoundRect(box, 4.0f, fill);
    ctx.StrokeRect(box, focused_ || open ? accent : palette.colors[static_cast<int>(Token::CardBorder)],
                   focused_ || open ? 1.5f : 1.0f, 4.0f);

    const std::vector<std::wstring> items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    const int index = Get<int>(SlotOf("SelectedIndex"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const std::wstring text =
        index >= 0 && index < static_cast<int>(items.size())
            ? items[static_cast<size_t>(index)]
            : Get<std::wstring>(SlotOf("PlaceholderText"));
    const Color fg = palette.colors[static_cast<int>(
        index >= 0 && index < static_cast<int>(items.size()) ? Token::TextPrimary
                                                             : Token::TextSecondary)];
    ctx.DrawText(text, Rect{box.x + kComboPadX, box.y, box.w - kComboPadX * 2 - 20.0f, box.h}, fg,
                 fontSize, WeightNormal, TextAlign::Left);
    ctx.DrawText(open ? L"\u25B2" : L"\u25BC", Rect{box.Right() - 20.0f, box.y, 14.0f, box.h},
                 palette.colors[static_cast<int>(Token::TextSecondary)], 9.0f, WeightNormal,
                 TextAlign::Center);
}


void ComboBox::OnPointerDown(const Point&) { SetPressed(true); }

void ComboBox::OnPointerUp(const Point& local) {
    if (!bounds_.Contains(local)) return;
    // Hit testing, hover and press all come from PopupBase; this only decides whether the
    // release opens or closes the list.
    if (IsOpen()) ClosePopup();
    else OpenDropDown();
}

bool ComboBox::OnKeyDown(int vk) {
    const std::vector<std::wstring> items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    if (items.empty()) return false;
    const int current = Get<int>(SlotOf("SelectedIndex"));
    // Arrows move the SELECTION directly when closed (the Windows convention), so a
    // keyboard user does not have to open the list to change the value.
    if (vk == KeyDown) {
        const int next = std::min(current + 1, static_cast<int>(items.size()) - 1);
        SetSlotValue(SlotOf("SelectedIndex"), Value::Number(next), true);
        ApplySelection();
        return true;
    }
    if (vk == KeyUp) {
        const int next = std::max(current - 1, 0);
        SetSlotValue(SlotOf("SelectedIndex"), Value::Number(next), true);
        ApplySelection();
        return true;
    }
    if (vk == KeyReturn || vk == KeySpace) {
        if (Get<bool>(SlotOf("IsOpen"))) ClosePopup();
        else OpenDropDown();
        return true;
    }
    if (vk == KeyEscape && Get<bool>(SlotOf("IsOpen"))) {
        ClosePopup();
        return true;
    }
    return false;
}
void ComboBox::OnSlotChanged(int slot, const Value& value) {
    // The base owns IsOpen, including the ownLayer_ bookkeeping that used to drift and leave
    // the box unopenable (CODE_PLAN §7.25). This only adds the derived text.
    PopupBase::OnSlotChanged(slot, value);
    if (slot == SlotOf("SelectedIndex")) ApplySelection();
}

void ComboBox::ApplySelection() {
    // SelectedText is DERIVED, so markup can bind either the index (stable across a list
    // edit) or the text (readable in a caption). Deriving it here means the two can never
    // disagree.
    const std::vector<std::wstring> items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    const int index = Get<int>(SlotOf("SelectedIndex"));
    const int slotText = SlotOf("SelectedText");
    if (slotText < 0) return;
    const std::wstring text = index >= 0 && index < static_cast<int>(items.size())
                                  ? items[static_cast<size_t>(index)]
                                  : std::wstring();
    if (Get<std::wstring>(slotText) != text) SetSlotValue(slotText, Value::Text(text));
    // The open drop-down paints its own selected row. Keyboard arrows change the
    // slot while the list stays up, so keep that row in step with the value.
    if (IsOpen()) {
        if (Widget* root = Root()) {
            if (OverlayLayer* layer = root->Overlay()) {
                if (auto* list = dynamic_cast<FlyoutList*>(layer->Content())) {
                    list->SetSelected(index);
                }
            }
        }
    }
    Invalidate(AffectsRender);
}

Rect ComboBox::DropDownBounds() const {
    const std::vector<std::wstring> items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    const float rows = std::min(static_cast<float>(items.size()), kComboMaxRows);
    // Never taller than the list needs, and never so tall it cannot fit: eight rows is the
    // usual cap before a drop-down should be a scrollable list instead.
    return Rect{bounds_.x, bounds_.y + bounds_.h + 2.0f, bounds_.w,
                std::max(kComboRowH, rows * kComboRowH) + 8.0f};
}

void ComboBox::OpenDropDown() {
    const std::vector<std::wstring> items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    if (items.empty()) return;
    // A list of rows is a real widget tree rather than a menu model: the rows need per-row
    // hit testing and the selected row needs a distinct look, and the menu layer's row model
    // has neither.
    auto list = std::make_shared<FlyoutList>();
    list->Configure(items, Get<int>(SlotOf("SelectedIndex")), [this](int chosen) {
        // Choosing is a user edit, so TwoWay bindings push it outward.
        SetSlotValue(SlotOf("SelectedIndex"), Value::Number(chosen), true);
        ApplySelection();
        // Close through the base so ownLayer_ and the slot stay in step.
        ClosePopup();
    });
    // Anchor and size come from the overrides, so the geometry lives in DropDownBounds only.
    OpenWith(list);
}

WidgetPtr ComboBox::BuildContentForSlotOpen() {
    // A ViewModel opening the list is a legitimate thing to bind, so build the same row list
    // the click path builds rather than ignoring the write.
    const std::vector<std::wstring> items = SplitItems(Get<std::wstring>(SlotOf("Items")));
    if (items.empty()) return nullptr;
    auto list = std::make_shared<FlyoutList>();
    list->Configure(items, Get<int>(SlotOf("SelectedIndex")), [this](int chosen) {
        SetSlotValue(SlotOf("SelectedIndex"), Value::Number(chosen), true);
        ApplySelection();
        ClosePopup();
    });
    return list;
}

Point ComboBox::AnchorPoint() const {
    const Rect drop = DropDownBounds();
    // One pixel of overlap with the box, so the list reads as attached to it.
    return ToWindow(Point{drop.x, drop.y - 2.0f});
}

Size ComboBox::PopupSize() const {
    const Rect drop = DropDownBounds();
    return Size{drop.w, drop.h};
}

// ---------------------------------------------------------------------------
// FlyoutList
// ---------------------------------------------------------------------------
void FlyoutList::Configure(std::vector<std::wstring> items, int selected,
                           std::function<void(int)> onChosen) {
    items_ = std::move(items);
    selected_ = selected;
    onChosen_ = std::move(onChosen);
    Invalidate(AffectsMeasure | AffectsRender);
}

Size FlyoutList::Measure(const Size& available) {
    (void)available;
    float widest = 0.0f;
    if (ITextService* svc = TextSystem::Get()) {
        for (const auto& item : items_) {
            widest = std::max(widest, svc->Measure(item, 13.0f, WeightNormal).w);
        }
    }
    desired_ = Size{widest + 24.0f, static_cast<float>(items_.size()) * kComboRowH};
    ApplySizeConstraints();
    return desired_;
}

void FlyoutList::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Rect box = bounds_.Deflate(Thickness{});
    if (box.w <= 0 || box.h <= 0) return;
    for (size_t i = 0; i < items_.size(); ++i) {
        const Rect row{box.x, box.y + static_cast<float>(i) * kComboRowH, box.w, kComboRowH};
        const bool isSelected = static_cast<int>(i) == selected_;
        const bool isHovered = static_cast<int>(i) == hovered_;
        if (isHovered) {
            ctx.FillRoundRect(row.Deflate(Thickness{2, 0, 2, 0}), 3.0f,
                              palette.colors[static_cast<int>(Token::ControlFillHover)]);
        } else if (isSelected) {
            // Selected and hovered must be distinguishable, or the pointer cannot tell the
            // user what they are about to change to.
            ctx.FillRoundRect(row.Deflate(Thickness{2, 0, 2, 0}), 3.0f,
                              palette.colors[static_cast<int>(Token::ControlFill)]);
        }
        const Color fg = palette.colors[static_cast<int>(
            isSelected ? Token::Accent : Token::TextPrimary)];
        ctx.DrawText(items_[i], Rect{row.x + 10.0f, row.y, row.w - 20.0f, row.h}, fg, 13.0f,
                     isSelected ? WeightSemiBold : WeightNormal, TextAlign::Left);
    }
}

Widget* FlyoutList::HitTest(const Point& p) {
    // Claims hits anywhere in its own rect, including the gaps between rows: a click in the
    // list must not fall through and dismiss the flyout as "outside".
    return bounds_.Contains(p) ? this : nullptr;
}

int FlyoutList::IndexAt(const Point& local) const {
    if (!bounds_.Contains(local)) return -1;
    const int index = static_cast<int>((local.y - bounds_.y) / kComboRowH);
    if (index < 0 || index >= static_cast<int>(items_.size())) return -1;
    return index;
}

void FlyoutList::OnPointerMove(const Point& local) {
    const int index = IndexAt(local);
    if (index == hovered_) return;
    hovered_ = index;
    Invalidate(AffectsRender);
}

void FlyoutList::OnPointerUp(const Point& local) {
    const int index = IndexAt(local);
    if (index < 0) return;
    if (onChosen_) onChosen_(index);
}

// ---------------------------------------------------------------------------
// AutoSuggestBox
// ---------------------------------------------------------------------------
namespace {
constexpr float kSuggestPadX = 10.0f;
constexpr float kSuggestPadY = 6.0f;
constexpr float kSuggestRowH = 26.0f;
constexpr float kSuggestFontSize = 13.0f;
constexpr float kSuggestMaxRows = 6.0f;
} // namespace

std::vector<std::wstring> AutoSuggestBox::SplitItems(const std::wstring& items) {
    // Delegated so the two controls cannot drift on what a separator is.
    return ComboBox::SplitItems(items);
}

Size AutoSuggestBox::Measure(const Size& available) {
    (void)available;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const float lineH = TextSystem::Get() ? TextSystem::Get()->LineHeight(fontSize)
                                          : fontSize * 1.33f;
    // Wide enough for the widest suggestion, so the box does not jump when the list opens.
    float widest = 120.0f;
    if (ITextService* svc = TextSystem::Get()) {
        for (const auto& item : SplitItems(Get<std::wstring>(SlotOf("Items")))) {
            widest = std::max(widest, svc->Measure(item, fontSize, WeightNormal).w);
        }
    }
    desired_ = Size{widest + kSuggestPadX * 2 + 24.0f + margin.H(),
                    std::max(lineH, 18.0f) + kSuggestPadY * 2 + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void AutoSuggestBox::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{bounds_.x + margin.l, bounds_.y + margin.t,
                   std::max(0.0f, bounds_.w - margin.H()),
                   std::max(0.0f, bounds_.h - margin.V())};
    if (box.w <= 0 || box.h <= 0) return;
    const Color accent = palette.colors[static_cast<int>(Token::Accent)];
    const bool open = IsOpen();
    ctx.FillRoundRect(box, 4.0f, palette.colors[static_cast<int>(Token::ControlFill)]);
    ctx.StrokeRect(box, Focused() || open ? accent : palette.colors[static_cast<int>(Token::CardBorder)],
                   Focused() || open ? 1.5f : 1.0f, 4.0f);

    const std::wstring text = Get<std::wstring>(SlotOf("Text"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const Rect textBox{box.x + kSuggestPadX, box.y,
                       std::max(0.0f, box.w - kSuggestPadX * 2 - 20.0f), box.h};
    if (text.empty() && composition_.empty()) {
        ctx.DrawText(Get<std::wstring>(SlotOf("PlaceholderText")),
                     Rect{box.x + kSuggestPadX, box.y, box.w - kSuggestPadX * 2, box.h},
                     palette.colors[static_cast<int>(Token::TextSecondary)], fontSize,
                     WeightNormal, TextAlign::Left);
    } else {
        // The composition preview is drawn but never written into Text: cancelling
        // must leave the model untouched, and suggestions must not react to a
        // half-finished candidate.
        if (!text.empty()) {
            ctx.DrawText(text, textBox,
                         palette.colors[static_cast<int>(Token::TextPrimary)], fontSize,
                         WeightNormal, TextAlign::Left);
        }
        if (!composition_.empty()) {
            float x = textBox.x;
            if (ITextService* svc = TextSystem::Get()) x += svc->Measure(text, fontSize, WeightNormal).w;
            ctx.DrawText(composition_, Rect{x, textBox.y, std::max(0.0f, textBox.w - (x - textBox.x)),
                                            textBox.h},
                         palette.colors[static_cast<int>(Token::Accent)], fontSize,
                         WeightNormal, TextAlign::Left);
        }
    }
    // A search glyph on the right: the box has to say it suggests, not just accept input.
    ctx.DrawText(L"\u2315", Rect{box.Right() - 22.0f, box.y, 16.0f, box.h},
                 palette.colors[static_cast<int>(Token::TextSecondary)], 12.0f, WeightNormal,
                 TextAlign::Center);
}

std::vector<std::wstring> AutoSuggestBox::Filtered() const {
    const std::wstring query = Get<std::wstring>(SlotOf("Text"));
    const std::vector<std::wstring> all = SplitItems(Get<std::wstring>(SlotOf("Items")));
    std::vector<std::wstring> out;
    if (query.empty()) return out; // nothing to suggest before the user types

    std::wstring lowerQuery = query;
    for (wchar_t& c : lowerQuery) c = static_cast<wchar_t>(std::towlower(c));
    for (const auto& item : all) {
        std::wstring lower = item;
        for (wchar_t& c : lower) c = static_cast<wchar_t>(std::towlower(c));
        // Substring rather than prefix: users type a distinctive middle word ("gal" for
        // "Seattle Galleria") far more often than they type the first letters.
        if (lower.find(lowerQuery) != std::wstring::npos) out.push_back(item);
    }
    return out;
}

WidgetPtr AutoSuggestBox::BuildContentForSlotOpen() {
    const std::vector<std::wstring> matches = Filtered();
    if (matches.empty()) return nullptr;
    auto list = std::make_shared<FlyoutList>();
    list->Configure(matches, highlighted_, [this](int chosen) { Commit(chosen); });
    return list;
}

Point AutoSuggestBox::AnchorPoint() const {
    return ToWindow(Point{bounds_.x, bounds_.y + bounds_.h + 2.0f});
}

Size AutoSuggestBox::PopupSize() const {
    const float rows = std::min(static_cast<float>(Filtered().size()), kSuggestMaxRows);
    return Size{bounds_.w, std::max(kSuggestRowH, rows * kSuggestRowH) + 8.0f};
}

void AutoSuggestBox::OnPointerDown(const Point&) { SetPressed(true); }

void AutoSuggestBox::OnPointerUp(const Point& local) {
    SetPressed(false);
    // The box does not toggle from a click: clicking into it is just focusing it, which is
    // what a text field does. The list appears as the user types.
    (void)local;
    Invalidate(AffectsRender);
}

bool AutoSuggestBox::OnChar(wchar_t ch) {
    if (ch < 32 && ch != L'\t') return false;
    // The slot is the source of truth, re-read on EVERY keystroke. A buffer refreshed only
    // when empty meant an externally written value (a binding, a reset) was invisible: the
    // text on screen changed, but the next keystroke appended to the stale buffer and
    // silently produced a string the user never typed.
    //
    // Insert at the END rather than at a caret: this control deliberately has no caret
    // model, because a suggest box you cannot see the caret in still types correctly, and a
    // caret would mean reimplementing TextBox for one feature.
    editing_ = Get<std::wstring>(SlotOf("Text"));
    editing_.push_back(ch);
    SetSlotValue(SlotOf("Text"), Value::Text(editing_));
    Refresh();
    return true;
}

bool AutoSuggestBox::OnKeyDown(int vk) {
    // Re-read for the same reason as OnChar: the slot may have been written by a binding.
    editing_ = Get<std::wstring>(SlotOf("Text"));

    if (vk == KeyEscape) {
        if (!IsOpen()) return false;
        // Dismiss WITHOUT touching the text: Escape means "stop suggesting", not "undo what
        // I typed".
        ClosePopup();
        return true;
    }
    if (vk == KeyBack) {
        if (editing_.empty()) return false;
        editing_.pop_back();
        SetSlotValue(SlotOf("Text"), Value::Text(editing_));
        Refresh();
        return true;
    }

    const std::vector<std::wstring> matches = Filtered();
    if (vk == KeyDown || vk == KeyUp) {
        if (matches.empty()) return false;
        highlighted_ = vk == KeyDown
                           ? std::min(highlighted_ + 1, static_cast<int>(matches.size()) - 1)
                           : std::max(highlighted_ - 1, 0);
        // Opening on the first arrow key is what makes the list reachable by
        // keyboard alone. Open AFTER moving so the freshly built list starts on
        // the row the user just selected.
        if (!IsOpen()) OpenSuggestions();
        // The list paints its OWN selected_ row, set when the layer was built.
        // Without this sync the highlight moves internally while the card keeps
        // painting row 0 -- Enter then commits a different row than the one the
        // user saw highlighted.
        if (Widget* root = Root()) {
            if (OverlayLayer* layer = root->Overlay()) {
                if (auto* list = dynamic_cast<FlyoutList*>(layer->Content())) {
                    list->SetSelected(highlighted_);
                }
            }
        }
        Invalidate(AffectsRender);
        return true;
    }
    if (vk == KeyReturn) {
        if (!IsOpen()) return false;
        // Enter commits the HIGHLIGHTED row; with nothing highlighted it takes the first
        // match, so typing a full word and pressing Enter does what the user expects.
        Commit(highlighted_ >= 0 ? highlighted_ : 0);
        return true;
    }
    return false;
}

// IME: this control has no caret model, so the preview is shown at the end of the
// text and a committed result is appended there. The host forwards WM_CHAR only
// when Composing() is false, so without these overrides an IME (Chinese, Japanese,
// even Latin input in a Chinese IME) could never reach the Text slot at all.
void AutoSuggestBox::SetComposition(const std::wstring& text) {
    if (composition_ == text) return;
    composition_ = text;
    Invalidate(AffectsRender);
}

void AutoSuggestBox::CommitComposition(const std::wstring& finalText) {
    if (composition_.empty() && finalText.empty()) return;
    composition_.clear();
    // Re-read the slot: a binding may have replaced the text while the user was
    // composing. Appending to a stale buffer would resurrect a value nobody typed.
    editing_ = Get<std::wstring>(SlotOf("Text"));
    if (!finalText.empty()) {
        editing_ += finalText;
        SetSlotValue(SlotOf("Text"), Value::Text(editing_));
        Refresh();  // new text means new suggestions
    }
    Invalidate(AffectsRender);
}

void AutoSuggestBox::CancelComposition() {
    if (composition_.empty()) return;
    composition_.clear();
    Invalidate(AffectsRender);
}

CompositionCaret AutoSuggestBox::ImeCaret() const {
    // Candidate window at the end of the visible text, reusing the same padding
    // and font metrics as OnPaint so it lands on the field, not at its corner.
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Thickness pad = Get<Thickness>(SlotOf("Padding"));
    const float fontSize = Get<float>(SlotOf("FontSize"));
    const float lineH =
        TextSystem::Get() ? TextSystem::Get()->LineHeight(fontSize) : fontSize * 1.33f;
    float x = bounds_.x + margin.l + pad.l + kSuggestPadX;
    if (ITextService* svc = TextSystem::Get()) {
        x += svc->Measure(Get<std::wstring>(SlotOf("Text")), fontSize, WeightNormal).w;
    }
    CompositionCaret caret;
    // Same scroll correction as TextBox::ImeCaret: the basic page hosts both
    // fields inside a ScrollViewer, and IMM positions are window-relative.
    const Point window = ToWindow(Point{x, bounds_.y + margin.t + pad.t});
    caret.x = window.x;
    caret.y = window.y;
    caret.lineHeight = lineH;
    return caret;
}

void AutoSuggestBox::Refresh() {
    const std::vector<std::wstring> matches = Filtered();
    highlighted_ = matches.empty() ? -1 : 0;
    if (matches.empty()) {
        // Nothing matches: close rather than showing an empty card. An empty popup reads as
        // a bug, and there is nothing to choose from anyway.
        if (IsOpen()) ClosePopup();
        return;
    }
    if (IsOpen()) {
        // Already open: only the contents changed, so re-open with the new list rather than
        // leaving the old rows on screen.
        ClosePopup();
    }
    OpenSuggestions();
}

void AutoSuggestBox::OpenSuggestions() {
    const std::vector<std::wstring> matches = Filtered();
    if (matches.empty()) return;
    auto list = std::make_shared<FlyoutList>();
    // The list highlights `highlighted_`, so the keyboard and the pointer agree on which row
    // is "current" instead of maintaining two independent ideas.
    list->Configure(matches, highlighted_, [this](int chosen) { Commit(chosen); });
    OpenWith(list);
}

void AutoSuggestBox::Commit(int index) {
    const std::vector<std::wstring> matches = Filtered();
    if (index < 0 || index >= static_cast<int>(matches.size())) {
        ClosePopup();
        return;
    }
    const std::wstring chosen = matches[static_cast<size_t>(index)];
    // The chosen text replaces what was typed: committing IS the point of the control, and
    // leaving the partial query in place would make Enter look like it did nothing.
    editing_ = chosen;
    SetSlotValue(SlotOf("Text"), Value::Text(chosen), true);
    highlighted_ = -1;
    ClosePopup();
    Invalidate(AffectsRender);
}

} // namespace wui