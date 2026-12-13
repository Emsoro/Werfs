// SPDX-License-Identifier: MIT
#include "Navigation.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <system_error>

namespace wui {
namespace {

ITextService* Text() { return TextSystem::Get(); }

float MeasureText(const std::wstring& text, float size, int weight, const std::wstring& family) {
    if (auto* ts = Text()) return ts->Measure(text, size, weight, family).w;
    return static_cast<float>(text.size()) * size * 0.56f;
}

// One-line fit for a fixed-pitch row. DrawText wraps by default, so a long file name
// has to be cut before it is painted or it would spill onto the row below.
std::wstring Ellipsize(const std::wstring& text, float size, int weight,
                       const std::wstring& family, float maxWidth) {
    if (maxWidth <= 0.0f) return std::wstring();
    if (MeasureText(text, size, weight, family) <= maxWidth) return text;
    const std::wstring ellipsis = L"\u2026";
    if (MeasureText(ellipsis, size, weight, family) > maxWidth) return std::wstring();
    size_t lo = 0;
    size_t hi = text.size();
    const auto cut = [&text](size_t at) {
        if (at > 0 && at < text.size() && text[at - 1] >= 0xD800 && text[at - 1] <= 0xDBFF) --at;
        return at;
    };
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (MeasureText(text.substr(0, cut(mid)) + ellipsis, size, weight, family) <= maxWidth) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return text.substr(0, cut(lo)) + ellipsis;
}

std::wstring LowerExt(std::wstring ext) {
    if (!ext.empty() && ext.front() == L'.') ext.erase(ext.begin());
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext;
}

bool ExtensionAllowed(const std::wstring& path, const std::vector<std::wstring>& allowed) {
    if (allowed.empty()) return true;
    const std::wstring ext = LowerExt(std::filesystem::path(path).extension().wstring());
    return std::find(allowed.begin(), allowed.end(), ext) != allowed.end();
}

// The platform's listing, via std::filesystem: no Win32 here, so the model is
// portable and a test binary can even use it (it simply chooses a fake instead).
class StdFileSystem final : public IFileSystem {
public:
    bool List(const std::wstring& dir, std::vector<FileEntry>& out) const override {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::directory_iterator it(fs::path(dir), ec);
        if (ec) return false;
        std::vector<FileEntry> found;
        for (fs::directory_iterator end; it != end; it.increment(ec)) {
            if (ec) break;
            const fs::path path = it->path();
            const std::wstring name = path.filename().wstring();
            // Hidden and packaging folders are noise in a project tree.
            if (name.empty() || name[0] == L'.' || name == L"build" || name == L"node_modules") {
                continue;
            }
            FileEntry entry;
            entry.path = path.wstring();
            entry.name = name;
            entry.isDirectory = it->is_directory(ec) && !ec;
            found.push_back(std::move(entry));
        }
        std::sort(found.begin(), found.end(), [](const FileEntry& a, const FileEntry& b) {
            if (a.isDirectory != b.isDirectory) return a.isDirectory;
            return a.name < b.name;
        });
        out.insert(out.end(), found.begin(), found.end());
        return true;
    }
};

IFileSystem* g_fileSystem = nullptr;

} // namespace

IFileSystem* FileSystem::Get() {
    static StdFileSystem platform;
    return g_fileSystem != nullptr ? g_fileSystem : &platform;
}

void FileSystem::Set(IFileSystem* fs) { g_fileSystem = fs; }

// ---------------------------------------------------------------------------
// FileTreeModel
// ---------------------------------------------------------------------------
void FileTreeModel::SetRoot(std::wstring dir) {
    if (root_ == dir) {
        Rebuild();
        return;
    }
    root_ = std::move(dir);
    expanded_.clear();
    Rebuild();
}

void FileTreeModel::SetExtensions(std::vector<std::wstring> extensions) {
    extensions_.clear();
    extensions_.reserve(extensions.size());
    for (auto& ext : extensions) {
        const std::wstring lower = LowerExt(std::move(ext));
        if (!lower.empty()) extensions_.push_back(lower);
    }
    Rebuild();
}

bool FileTreeModel::IsExpanded(const std::wstring& path) const {
    return std::find(expanded_.begin(), expanded_.end(), path) != expanded_.end();
}

void FileTreeModel::Toggle(const std::wstring& dir) {
    const auto it = std::find(expanded_.begin(), expanded_.end(), dir);
    if (it != expanded_.end()) expanded_.erase(it);
    else expanded_.push_back(dir);
    Rebuild();
}

void FileTreeModel::Rebuild() {
    rows_.clear();
    if (root_.empty() || FileSystem::Get() == nullptr) return;

    // Depth-first walk of the EXPANDED set only: a collapsed folder costs one row and
    // is never listed, which is what keeps a large project cheap to show.
    std::function<void(const std::wstring&, int)> walk = [&](const std::wstring& dir, int depth) {
        std::vector<FileEntry> children;
        if (!FileSystem::Get()->List(dir, children)) return;
        for (auto& child : children) {
            if (rows_.size() >= kMaxRows) return;
            if (!child.isDirectory && !ExtensionAllowed(child.path, extensions_)) continue;
            const bool expanded = child.isDirectory && IsExpanded(child.path);
            rows_.push_back(Row{child.path, child.name, depth, child.isDirectory, expanded});
            if (expanded) walk(child.path, depth + 1);
        }
    };
    walk(root_, 0);
}

// ---------------------------------------------------------------------------
// Shared pane geometry: both panes are a fixed-pitch list inside their bounds.
// ---------------------------------------------------------------------------
namespace {

float Prop(const Widget& w, const char* name, float fallback) {
    const int slot = w.SlotOf(name);
    return slot >= 0 ? w.Get<float>(slot) : fallback;
}

bool ShowScrollBarProp(const Widget& w) {
    const int slot = w.SlotOf("ShowScrollBar");
    return slot < 0 || w.Get<bool>(slot);
}

Color PropColor(const Widget& w, const char* name, const ThemePalette& palette, Token fallback) {
    const int slot = w.SlotOf(name);
    const Color c = slot >= 0 ? w.Get<Color>(slot) : Color{0, 0, 0, 1, fallback};
    return ResolveColor(c, palette);
}

Rect PaneBox(const Widget& w) {
    const Rect b = w.Bounds();
    const Thickness margin = w.Get<Thickness>(w.SlotOf("Margin"));
    return Rect{b.x + margin.l, b.y + margin.t, std::max(0.0f, b.w - margin.H()),
                std::max(0.0f, b.h - margin.V())};
}

// Both navigation panes are fixed-pitch lists, so the thumb tracks the visible
// fraction of the same row geometry. The bar is a thin inset strip on the right,
// matching ScrollViewer/ListBox so the panes look like the rest of the framework.
Rect ScrollbarTrack(const Widget& w) {
    constexpr float kBarW = 6.0f;
    constexpr float kBarInset = 2.0f;
    const Rect box = PaneBox(w);
    return Rect{box.x + box.w - kBarW - kBarInset, box.y + kBarInset, kBarW,
                std::max(0.0f, box.h - kBarInset * 2)};
}

float ScrollbarThumbHeight(const Widget& w, float contentH) {
    const Rect track = ScrollbarTrack(w);
    if (track.h <= 0 || contentH <= 0) return track.h;
    return std::max(24.0f, track.h * std::min(1.0f, PaneBox(w).h / contentH));
}

float ScrollbarThumbTop(const Widget& w, float contentH, float scroll, float maxScroll) {
    const Rect track = ScrollbarTrack(w);
    const float travel = std::max(0.0f, track.h - ScrollbarThumbHeight(w, contentH));
    const float t = maxScroll > 0 ? std::clamp(scroll / maxScroll, 0.0f, 1.0f) : 0.0f;
    return track.y + travel * t;
}

void PaintScrollbar(PaintCtx& ctx, const ThemePalette& palette, const Widget& w, float contentH,
                    float scroll, float maxScroll) {
    if (!ShowScrollBarProp(w) || maxScroll <= 0) return;
    const Rect track = ScrollbarTrack(w);
    if (track.h <= 0) return;
    const Color trackColor = ResolveColor(Color{0, 0, 0, 1, Token::CardBorder}, palette);
    ctx.FillRoundRect(track, track.w * 0.5f,
                      Color{trackColor.r, trackColor.g, trackColor.b, 0.35f});
    const Color thumbColor = ResolveColor(Color{0, 0, 0, 1, Token::TextSecondary}, palette);
    ctx.FillRoundRect(Rect{track.x, ScrollbarThumbTop(w, contentH, scroll, maxScroll), track.w,
                           ScrollbarThumbHeight(w, contentH)},
                      track.w * 0.5f, Color{thumbColor.r, thumbColor.g, thumbColor.b, 0.55f});
}

// Pointer events arrive in the same unscrolled layout space as ScrollbarTrack()
// and RowBounds(): widget-local in the sense of "after ancestor scroll shifts",
// not relative to this widget's own origin. Do not subtract Bounds() here -- the
// track rect already includes the origin, so doing so made every pane away from
// (0,0) miss the bar entirely.
void ScrollbarPointerState(const Point& local, float& y, float& x) {
    x = local.x;
    y = local.y;
}

bool ScrollbarHit(const Widget& w, const Point& local) {
    if (!ShowScrollBarProp(w)) return false;
    float x = 0;
    float y = 0;
    ScrollbarPointerState(local, y, x);
    return ScrollbarTrack(w).Contains(Point{x, y});
}

} // namespace

// ---------------------------------------------------------------------------
// FileTreeView
// ---------------------------------------------------------------------------
FileTreeView::FileTreeView() {
    BindType(TypeRegistry::Instance().Find("wui/FileTreeView"));
    model_ = std::make_shared<FileTreeModel>();
}

void FileTreeView::SetModel(std::shared_ptr<FileTreeModel> model) {
    model_ = std::move(model);
    if (!model_) model_ = std::make_shared<FileTreeModel>();
    Invalidate(AffectsMeasure | AffectsRender);
}

void FileTreeView::SetRoot(std::wstring dir) {
    if (model_) model_->SetRoot(std::move(dir));
    scroll_ = 0.0f;
    selected_ = -1;
    Invalidate(AffectsMeasure | AffectsRender);
}

void FileTreeView::Refresh() {
    if (model_) model_->Refresh();
    Invalidate(AffectsMeasure | AffectsRender);
}

float FileTreeView::Pitch() const { return std::max(16.0f, Prop(*this, "ItemHeight", 24.0f)); }
size_t FileTreeView::RowCount() const { return model_ ? model_->Rows().size() : 0; }

float FileTreeView::MaxScroll() const {
    const Rect b = Bounds();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    return std::max(0.0f, static_cast<float>(RowCount()) * Pitch() - std::max(0.0f, b.h - margin.V()));
}

bool FileTreeView::ShowScrollBar() const { return ShowScrollBarProp(*this); }

void FileTreeView::ScrollTo(float offset) {
    const float clamped = std::clamp(offset, 0.0f, MaxScroll());
    if (std::abs(clamped - scroll_) < 0.01f) return;
    scroll_ = clamped;
    Invalidate(AffectsRender);
}

Rect FileTreeView::ScrollbarTrack() const { return wui::ScrollbarTrack(*this); }

float FileTreeView::ScrollbarThumbHeight() const {
    return wui::ScrollbarThumbHeight(*this, static_cast<float>(RowCount()) * Pitch());
}

float FileTreeView::ScrollbarThumbTop() const {
    return wui::ScrollbarThumbTop(*this, static_cast<float>(RowCount()) * Pitch(), scroll_,
                                  MaxScroll());
}

void FileTreeView::BeginScrollbarDrag(const Point& local) {
    if (!ShowScrollBar() || MaxScroll() <= 0) return;
    float x = 0;
    float y = 0;
    ScrollbarPointerState(local, y, x);
    const Rect track = ScrollbarTrack();
    if (!track.Contains(Point{x, y})) return;
    const float thumbH = ScrollbarThumbHeight();
    const float thumbTop = ScrollbarThumbTop();
    if (thumbH > 0 && y >= thumbTop && y <= thumbTop + thumbH) {
        scrollbarGrab_ = y - thumbTop;
    } else {
        scrollbarGrab_ = std::max(1.0f, thumbH) * 0.5f;
        const float travel = std::max(1.0f, track.h - thumbH);
        const float t = std::clamp((y - track.y - scrollbarGrab_) / travel, 0.0f, 1.0f);
        ScrollTo(t * MaxScroll());
    }
    scrollbarDragging_ = true;
    Invalidate(AffectsRender);
}

void FileTreeView::UpdateScrollbarDrag(const Point& local) {
    if (!scrollbarDragging_) return;
    float x = 0;
    float y = 0;
    ScrollbarPointerState(local, y, x);
    const Rect track = ScrollbarTrack();
    const float travel = std::max(1.0f, track.h - ScrollbarThumbHeight());
    const float t = std::clamp((y - track.y - scrollbarGrab_) / travel, 0.0f, 1.0f);
    ScrollTo(t * MaxScroll());
}

void FileTreeView::EndScrollbarDrag() {
    if (!scrollbarDragging_) return;
    scrollbarDragging_ = false;
    Invalidate(AffectsRender);
}

Size FileTreeView::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float contentH = static_cast<float>(RowCount()) * Pitch();
    // A pane fills what it is given; the content height only matters when the parent
    // offers an unbounded height (a stack panel sizing to its children).
    const float w = available.w > 0 ? available.w : 200.0f;
    const float h = available.h > 0 ? available.h : contentH;
    desired_ = Size{w + margin.H(), std::max(h, 0.0f) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void FileTreeView::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    scroll_ = std::min(scroll_, MaxScroll());
}

Rect FileTreeView::RowBounds(size_t index) const {
    const Rect b = Bounds();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float x = b.x + margin.l;
    const float w = std::max(0.0f, b.w - margin.H());
    const float y = b.y + margin.t + static_cast<float>(index) * Pitch() - scroll_;
    return Rect{x, y, w, Pitch()};
}

int FileTreeView::RowAtPoint(const Point& local) const {
    if (!Bounds().Contains(local)) return -1;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float y = local.y - Bounds().y - margin.t + scroll_;
    if (y < 0.0f) return -1;
    const int index = static_cast<int>(y / Pitch());
    return index >= 0 && static_cast<size_t>(index) < RowCount() ? index : -1;
}

void FileTreeView::SetSelectedIndex(int index) {
    const int clamped = (index >= 0 && static_cast<size_t>(index) < RowCount()) ? index : -1;
    if (clamped == selected_) return;
    selected_ = clamped;
    Invalidate(AffectsRender);
}

void FileTreeView::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Rect b = Bounds();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{b.x + margin.l, b.y + margin.t, std::max(0.0f, b.w - margin.H()),
                   std::max(0.0f, b.h - margin.V())};
    if (box.w <= 0.0f || box.h <= 0.0f) return;
    const Color bg = PropColor(*this, "Background", palette, Token::None);
    if (bg.a > 0.0f) ctx.FillRect(box, bg);

    scroll_ = std::min(scroll_, MaxScroll());
    const float fontSize = Prop(*this, "FontSize", 12.0f);
    const float indent = Prop(*this, "Indent", 14.0f);
    const Color text = PropColor(*this, "Foreground", palette, Token::TextSecondary);
    const Color selectedText = palette.colors[static_cast<int>(Token::TextPrimary)];
    const Color hoverFill = palette.colors[static_cast<int>(Token::ControlFillHover)];
    const Color selectedFill = PropColor(*this, "SelectionFill", palette, Token::ControlFill);
    const std::wstring family = FontFamily();

    ctx.PushClip(Rect{box.x, box.y,
                      ShowScrollBar() && MaxScroll() > 0 ? std::max(0.0f, box.w - 8.0f) : box.w,
                      box.h});
    static const std::vector<FileTreeModel::Row> kNoRows;
    const auto& rows = model_ ? model_->Rows() : kNoRows;
    for (size_t i = 0; i < rows.size(); ++i) {
        const Rect row = RowBounds(i);
        if (row.y + row.h < box.y) continue;
        if (row.y > box.Bottom()) break;
        const bool isSelected = static_cast<int>(i) == selected_;
        const bool isHot = static_cast<int>(i) == hover_;
        if (isSelected) ctx.FillRect(row, selectedFill);
        else if (isHot) ctx.FillRect(row, hoverFill);

        const float x = row.x + 8.0f + static_cast<float>(rows[i].depth) * indent;
        if (rows[i].isDirectory) {
            // A two-segment chevron rather than a glyph: it centres on the row and
            // does not move with the font's ink box.
            const float cx = x + 5.0f;
            const float cy = row.y + row.h * 0.5f;
            const Color ink = palette.colors[static_cast<int>(Token::TextDisabled)];
            if (rows[i].expanded) {
                ctx.DrawLine(Point{cx - 4.0f, cy - 2.0f}, Point{cx, cy + 2.0f}, ink, 1.4f);
                ctx.DrawLine(Point{cx, cy + 2.0f}, Point{cx + 4.0f, cy - 2.0f}, ink, 1.4f);
            } else {
                ctx.DrawLine(Point{cx - 2.0f, cy - 4.0f}, Point{cx + 2.0f, cy}, ink, 1.4f);
                ctx.DrawLine(Point{cx + 2.0f, cy}, Point{cx - 2.0f, cy + 4.0f}, ink, 1.4f);
            }
        }
        const float textX = x + 14.0f;
        const float textW = std::max(0.0f, row.Right() - textX - 8.0f);
        ctx.DrawText(Ellipsize(rows[i].name, fontSize, WeightNormal, family, textW),
                     Rect{textX, row.y, textW, row.h}, isSelected ? selectedText : text, fontSize,
                     WeightNormal, TextAlign::Left, family);
    }
    ctx.PopClip();
    PaintScrollbar(ctx, palette, *this, static_cast<float>(RowCount()) * Pitch(), scroll_, MaxScroll());
}

void FileTreeView::OnPointerDown(const Point& local) {
    if (ScrollbarHit(*this, local)) {
        BeginScrollbarDrag(local);
        return;
    }
    pressed_ = RowAtPoint(local);
    if (pressed_ >= 0) SetSelectedIndex(pressed_);
}

void FileTreeView::OnPointerUp(const Point& local) {
    if (scrollbarDragging_) {
        EndScrollbarDrag();
        return;
    }
    const int hit = RowAtPoint(local);
    const int pressed = pressed_;
    pressed_ = -1;
    if (hit < 0 || hit != pressed || !model_) return;
    const auto& rows = model_->Rows();
    if (static_cast<size_t>(hit) >= rows.size()) return;
    const FileTreeModel::Row row = rows[static_cast<size_t>(hit)];
    if (row.isDirectory) {
        model_->Toggle(row.path);
        scroll_ = std::min(scroll_, MaxScroll());
        Invalidate(AffectsMeasure | AffectsRender);
    } else if (OnOpen) {
        OnOpen(row.path);
    }
}

void FileTreeView::OnPointerMove(const Point& local) {
    if (scrollbarDragging_) {
        UpdateScrollbarDrag(local);
        return;
    }
    const int hit = RowAtPoint(local);
    if (hit != hover_) {
        hover_ = hit;
        Invalidate(AffectsRender);
    }
}

void FileTreeView::OnPointerLeave() {
    Widget::OnPointerLeave();
    EndScrollbarDrag();
    if (hover_ != -1) {
        hover_ = -1;
        Invalidate(AffectsRender);
    }
}

bool FileTreeView::OnPointerWheel(float deltaLines) {
    const float next = std::clamp(scroll_ - deltaLines * Pitch(), 0.0f, MaxScroll());
    if (std::abs(next - scroll_) < 0.01f) return false; // let an ancestor scroll instead
    scroll_ = next;
    Invalidate(AffectsRender);
    return true;
}

bool FileTreeView::OnKeyDown(int vk) {
    if (!model_ || model_->Rows().empty()) return false;
    const auto& rows = model_->Rows();
    const int count = static_cast<int>(rows.size());
    if (vk == KeyDown) {
        SetSelectedIndex(std::min(selected_ + 1, count - 1));
        return true;
    }
    if (vk == KeyUp) {
        SetSelectedIndex(std::max(selected_ - 1, 0));
        return true;
    }
    if (vk == KeyReturn && selected_ >= 0 && static_cast<size_t>(selected_) < rows.size()) {
        const FileTreeModel::Row row = rows[static_cast<size_t>(selected_)];
        if (row.isDirectory) {
            model_->Toggle(row.path);
            Invalidate(AffectsMeasure | AffectsRender);
        } else if (OnOpen) {
            OnOpen(row.path);
        }
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// OutlineView
// ---------------------------------------------------------------------------
OutlineView::OutlineView() { BindType(TypeRegistry::Instance().Find("wui/OutlineView")); }

void OutlineView::SetEntries(std::vector<OutlineEntry> entries) {
    entries_ = std::move(entries);
    if (selected_ >= static_cast<int>(entries_.size())) selected_ = -1;
    scroll_ = 0.0f;
    Invalidate(AffectsMeasure | AffectsRender);
}

void OutlineView::SetSelectedLine(size_t line) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].line == line) {
            SetSelectedIndex(static_cast<int>(i));
            return;
        }
    }
}

float OutlineView::Pitch() const { return std::max(16.0f, Prop(*this, "ItemHeight", 24.0f)); }

float OutlineView::MaxScroll() const {
    const Rect b = Bounds();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    return std::max(0.0f, static_cast<float>(entries_.size()) * Pitch() - std::max(0.0f, b.h - margin.V()));
}

bool OutlineView::ShowScrollBar() const { return ShowScrollBarProp(*this); }

void OutlineView::ScrollTo(float offset) {
    const float clamped = std::clamp(offset, 0.0f, MaxScroll());
    if (std::abs(clamped - scroll_) < 0.01f) return;
    scroll_ = clamped;
    Invalidate(AffectsRender);
}

Rect OutlineView::ScrollbarTrack() const { return wui::ScrollbarTrack(*this); }

float OutlineView::ScrollbarThumbHeight() const {
    return wui::ScrollbarThumbHeight(*this, static_cast<float>(entries_.size()) * Pitch());
}

float OutlineView::ScrollbarThumbTop() const {
    return wui::ScrollbarThumbTop(*this, static_cast<float>(entries_.size()) * Pitch(), scroll_,
                                  MaxScroll());
}

void OutlineView::BeginScrollbarDrag(const Point& local) {
    if (!ShowScrollBar() || MaxScroll() <= 0) return;
    float x = 0;
    float y = 0;
    ScrollbarPointerState(local, y, x);
    const Rect track = ScrollbarTrack();
    if (!track.Contains(Point{x, y})) return;
    const float thumbH = ScrollbarThumbHeight();
    const float thumbTop = ScrollbarThumbTop();
    if (thumbH > 0 && y >= thumbTop && y <= thumbTop + thumbH) {
        scrollbarGrab_ = y - thumbTop;
    } else {
        scrollbarGrab_ = std::max(1.0f, thumbH) * 0.5f;
        const float travel = std::max(1.0f, track.h - thumbH);
        const float t = std::clamp((y - track.y - scrollbarGrab_) / travel, 0.0f, 1.0f);
        ScrollTo(t * MaxScroll());
    }
    scrollbarDragging_ = true;
    Invalidate(AffectsRender);
}

void OutlineView::UpdateScrollbarDrag(const Point& local) {
    if (!scrollbarDragging_) return;
    float x = 0;
    float y = 0;
    ScrollbarPointerState(local, y, x);
    const Rect track = ScrollbarTrack();
    const float travel = std::max(1.0f, track.h - ScrollbarThumbHeight());
    const float t = std::clamp((y - track.y - scrollbarGrab_) / travel, 0.0f, 1.0f);
    ScrollTo(t * MaxScroll());
}

void OutlineView::EndScrollbarDrag() {
    if (!scrollbarDragging_) return;
    scrollbarDragging_ = false;
    Invalidate(AffectsRender);
}

Size OutlineView::Measure(const Size& available) {
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float contentH = static_cast<float>(entries_.size()) * Pitch();
    const float w = available.w > 0 ? available.w : 200.0f;
    const float h = available.h > 0 ? available.h : contentH;
    desired_ = Size{w + margin.H(), std::max(h, 0.0f) + margin.V()};
    ApplySizeConstraints();
    return desired_;
}

void OutlineView::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    scroll_ = std::min(scroll_, MaxScroll());
}

Rect OutlineView::RowBounds(size_t index) const {
    const Rect b = Bounds();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float x = b.x + margin.l;
    const float w = std::max(0.0f, b.w - margin.H());
    const float y = b.y + margin.t + static_cast<float>(index) * Pitch() - scroll_;
    return Rect{x, y, w, Pitch()};
}

int OutlineView::RowAtPoint(const Point& local) const {
    if (!Bounds().Contains(local)) return -1;
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const float y = local.y - Bounds().y - margin.t + scroll_;
    if (y < 0.0f) return -1;
    const int index = static_cast<int>(y / Pitch());
    return index >= 0 && static_cast<size_t>(index) < entries_.size() ? index : -1;
}

void OutlineView::SetSelectedIndex(int index) {
    const int clamped = (index >= 0 && static_cast<size_t>(index) < entries_.size()) ? index : -1;
    if (clamped == selected_) return;
    selected_ = clamped;
    Invalidate(AffectsRender);
}

void OutlineView::OnPaint(PaintCtx& ctx, const ThemePalette& palette) {
    ++PaintCount;
    const Rect b = Bounds();
    const Thickness margin = Get<Thickness>(SlotOf("Margin"));
    const Rect box{b.x + margin.l, b.y + margin.t, std::max(0.0f, b.w - margin.H()),
                   std::max(0.0f, b.h - margin.V())};
    if (box.w <= 0.0f || box.h <= 0.0f) return;
    const Color bg = PropColor(*this, "Background", palette, Token::None);
    if (bg.a > 0.0f) ctx.FillRect(box, bg);

    scroll_ = std::min(scroll_, MaxScroll());
    const float fontSize = Prop(*this, "FontSize", 12.0f);
    const float indent = Prop(*this, "Indent", 14.0f);
    const Color text = PropColor(*this, "Foreground", palette, Token::TextSecondary);
    const Color selectedText = palette.colors[static_cast<int>(Token::TextPrimary)];
    const Color hoverFill = palette.colors[static_cast<int>(Token::ControlFillHover)];
    const Color selectedFill = PropColor(*this, "SelectionFill", palette, Token::ControlFill);
    const std::wstring family = FontFamily();

    ctx.PushClip(Rect{box.x, box.y,
                      ShowScrollBar() && MaxScroll() > 0 ? std::max(0.0f, box.w - 8.0f) : box.w,
                      box.h});
    for (size_t i = 0; i < entries_.size(); ++i) {
        const Rect row = RowBounds(i);
        if (row.y + row.h < box.y) continue;
        if (row.y > box.Bottom()) break;
        const bool isSelected = static_cast<int>(i) == selected_;
        if (isSelected) ctx.FillRect(row, selectedFill);
        else if (static_cast<int>(i) == hover_) ctx.FillRect(row, hoverFill);

        const float textX = row.x + 10.0f + static_cast<float>(std::max(0, entries_[i].level)) * indent;
        const float textW = std::max(0.0f, row.Right() - textX - 10.0f);
        ctx.DrawText(Ellipsize(entries_[i].text, fontSize, WeightNormal, family, textW),
                     Rect{textX, row.y, textW, row.h}, isSelected ? selectedText : text, fontSize,
                     WeightNormal, TextAlign::Left, family);
    }
    ctx.PopClip();
    PaintScrollbar(ctx, palette, *this, static_cast<float>(entries_.size()) * Pitch(), scroll_,
                   MaxScroll());
}

void OutlineView::OnPointerDown(const Point& local) {
    if (ScrollbarHit(*this, local)) {
        BeginScrollbarDrag(local);
        return;
    }
    pressed_ = RowAtPoint(local);
}

void OutlineView::OnPointerUp(const Point& local) {
    if (scrollbarDragging_) {
        EndScrollbarDrag();
        return;
    }
    const int hit = RowAtPoint(local);
    const int pressed = pressed_;
    pressed_ = -1;
    if (hit < 0 || hit != pressed) return;
    SetSelectedIndex(hit);
    if (OnJump) OnJump(entries_[static_cast<size_t>(hit)].line);
}

void OutlineView::OnPointerMove(const Point& local) {
    if (scrollbarDragging_) {
        UpdateScrollbarDrag(local);
        return;
    }
    const int hit = RowAtPoint(local);
    if (hit != hover_) {
        hover_ = hit;
        Invalidate(AffectsRender);
    }
}

void OutlineView::OnPointerLeave() {
    Widget::OnPointerLeave();
    EndScrollbarDrag();
    if (hover_ != -1) {
        hover_ = -1;
        Invalidate(AffectsRender);
    }
}

bool OutlineView::OnPointerWheel(float deltaLines) {
    const float next = std::clamp(scroll_ - deltaLines * Pitch(), 0.0f, MaxScroll());
    if (std::abs(next - scroll_) < 0.01f) return false; // let an ancestor scroll instead
    scroll_ = next;
    Invalidate(AffectsRender);
    return true;
}

bool OutlineView::OnKeyDown(int vk) {
    const int count = static_cast<int>(entries_.size());
    if (count == 0) return false;
    if (vk == KeyDown) {
        SetSelectedIndex(std::min(selected_ + 1, count - 1));
        return true;
    }
    if (vk == KeyUp) {
        SetSelectedIndex(std::max(selected_ - 1, 0));
        return true;
    }
    if (vk == KeyReturn && selected_ >= 0) {
        if (OnJump) OnJump(entries_[static_cast<size_t>(selected_)].line);
        return true;
    }
    return false;
}

} // namespace wui
