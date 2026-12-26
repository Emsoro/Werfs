// SPDX-License-Identifier: MIT
#include "Widget.h"

#include <algorithm>

// Needed for the complete StyleTriggerHost type: ~Widget resets a shared_ptr to it,
// and shared_ptr's deleter must see the full definition.
#include "VisualStates.h"
#include "../waml/StyleTriggers.h"

namespace wui {

// ---------------------------------------------------------------------------
// TextSystem
// ---------------------------------------------------------------------------
namespace {
ITextService* g_textService = nullptr;
}

void TextSystem::Set(ITextService* service) { g_textService = service; }
ITextService* TextSystem::Get() { return g_textService; }

// ---------------------------------------------------------------------------
// Widget
// ---------------------------------------------------------------------------
Widget::Widget() = default;
Widget::~Widget() {
    DetachBindings();
    // Release the trigger host while this widget is still a valid object: its
    // destructor unsubscribes from our slot observers, which needs `this`.
    triggerHost_.reset();
    for (auto& c : children_) {
        if (c) c->parent_ = nullptr;
    }
}

void Widget::SetTriggerHost(std::shared_ptr<StyleTriggerHost> host) {
    triggerHost_ = std::move(host);
}

void Widget::BindType(const TypeInfo* type) {
    type_ = type;
    if (!type_) {
        dataContextSlot_ = -1;
        return;
    }
    dataContextSlot_ = SlotOf("DataContext");
    values_.clear();
    values_.resize(static_cast<size_t>(type_->SlotCount()));
    for (int i = 0; i < type_->SlotCount(); ++i) values_[static_cast<size_t>(i)] = type_->Properties()[static_cast<size_t>(i)].defaultValue;
}

int Widget::SlotOf(std::string_view name) const {
    if (!type_) return -1;
    const auto* d = type_->FindProperty(name);
    return d ? d->slot : -1;
}

const Value& Widget::RawSlot(int slot) const {
    static const Value empty{};
    if (slot < 0 || slot >= static_cast<int>(values_.size())) return empty;
    return values_[static_cast<size_t>(slot)];
}

void Widget::SetSlotValue(int slot, const Value& value, bool fromBinding) {
    (void)fromBinding; // unused after unified value-equality check below
    if (slot < 0 || slot >= static_cast<int>(values_.size())) return;
    if (slot == dataContextSlot_) {
        // DataContext is a real WAML slot so markup can write it, but the tree
        // lives on Widget::dataContext_, not in the slot. The slot is a mirror.
        // An explicit null is a local value: it blocks inheritance (see
        // EffectiveDataContext), which is what a binding whose source object
        // disappeared should do.
        const RefPtr dc = value.type == VType::Ref ? value.ref : nullptr;
        SetDataContext(dc, true);
        return;
    }
    // Value-equality short-circuit for invalidation: re-writing the same value
    // must not bump LayoutEpoch or walk ancestors. We STILL write the slot and
    // notify observers below (fromBinding or not) so TwoWay initial pushes and
    // listeners keep working identically.
    const bool unchanged = value.Equals(values_[static_cast<size_t>(slot)]);
    values_[static_cast<size_t>(slot)] = value;
    const auto* desc = type_ ? type_->PropertyAt(slot) : nullptr;
    const uint32_t flags = desc ? desc->flags : (AffectsMeasure | AffectsRender);
    if (!unchanged && (flags & (AffectsMeasure | AffectsRender))) SetDirtyUpwards(flags);
    // Notify slot observers (bindings listening for TwoWay updates).
    auto it = slotObservers_.find(slot);
    if (it != slotObservers_.end()) {
        auto copy = it->second;
        for (auto* o : copy) {
            if (o != nullptr) o->OnSlotChanged(slot, values_[static_cast<size_t>(slot)]);
        }
    }
    OnSlotChanged(slot, values_[static_cast<size_t>(slot)]);
}

void Widget::AddSlotObserver(int slot, ISlotObserver* o) {
    if (slot < 0) return;
    auto& list = slotObservers_[slot];
    if (std::find(list.begin(), list.end(), o) == list.end()) list.push_back(o);
}

void Widget::RemoveSlotObserver(int slot, ISlotObserver* o) {
    auto it = slotObservers_.find(slot);
    if (it == slotObservers_.end()) return;
    auto& list = it->second;
    list.erase(std::remove(list.begin(), list.end(), o), list.end());
}

void Widget::AddChild(WidgetPtr child) {
    if (!child) return;
    child->parent_ = this;
    child->root_ = root_ ? root_ : Root();
    children_.push_back(std::move(child));
    SetDirtyUpwards(AffectsMeasure);
}

void Widget::InsertChild(size_t index, WidgetPtr child) {
    if (!child) return;
    child->parent_ = this;
    if (index > children_.size()) index = children_.size();
    children_.insert(children_.begin() + static_cast<long>(index), std::move(child));
    SetDirtyUpwards(AffectsMeasure);
}

void Widget::RemoveChildAt(size_t index) {
    if (index >= children_.size()) return;
    children_[index]->parent_ = nullptr;
    children_.erase(children_.begin() + static_cast<long>(index));
    SetDirtyUpwards(AffectsMeasure);
}

void Widget::ClearChildren() {
    for (auto& c : children_) c->parent_ = nullptr;
    children_.clear();
    SetDirtyUpwards(AffectsMeasure);
}

Widget* Widget::FindByName(std::string_view name) const {
    if (name_ == name) return const_cast<Widget*>(this);
    for (const auto& c : children_) {
        if (Widget* found = c->FindByName(name)) return found;
    }
    return nullptr;
}

void Widget::SetDataContext(RefPtr dc, bool own) {
    if (dataContext_ == dc && ownsDataContext_ == own) return;
    dataContext_ = std::move(dc);
    ownsDataContext_ = own;
    // Keep the WAML-visible mirror in step. Assign the vector directly rather
    // than calling SetSlotValue, which would route straight back here.
    if (dataContextSlot_ >= 0) {
        values_[static_cast<size_t>(dataContextSlot_)] =
            dataContext_ ? Value::Ref(dataContext_) : Value::Null();
    }

    // Resolve THIS widget's DataContext binding before pushing anything down.
    // Its source is the parent's effective context, so it does not depend on the
    // value just written -- and if it produces an object, the recursive
    // SetDataContext call below pushes the real object down. Pushing the
    // inherited value first would let children briefly resolve against the
    // wrong context, which used to surface as a transient binding error for a
    // perfectly valid nested card (page -> card -> badge).
    const RefPtr beforeBindings = dataContext_;
    const bool beforeOwn = ownsDataContext_;
    const RefPtr parentDc = parent_ ? parent_->EffectiveDataContext() : nullptr;
    for (auto& b : bindings_) {
        if (b->Desc().hasSource || b->Slot() != dataContextSlot_) continue;
        b->SetSource(parentDc);
    }
    if (dataContext_ != beforeBindings || ownsDataContext_ != beforeOwn) {
        // The binding wrote a different context; that recursive call has already
        // pushed and rebound the subtree. Do not overwrite it with `dc`.
        return;
    }

    // Children that own their own context keep it (local value wins), but their
    // DataContext BINDINGS still read this widget's effective context, so they
    // must be re-resolved even though their object does not change.
    for (auto& c : children_) {
        if (!c->ownsDataContext_) c->SetDataContext(dataContext_, false);
        else c->RebindDataContextBindings();
    }
    RebindAll();
    SetDirtyUpwards(AffectsMeasure | AffectsRender);
}

RefPtr Widget::EffectiveDataContext() const {
    // An owned context wins even when it is null: owning null is how a subtree
    // says "I have no data source" without falling back to an ancestor's.
    if (ownsDataContext_ || dataContext_) return dataContext_;
    return parent_ ? parent_->EffectiveDataContext() : nullptr;
}

void Widget::AddBinding(std::unique_ptr<Binding> binding) {
    if (binding) bindings_.push_back(std::move(binding));
}

void Widget::AttachBindings(ITextService* text) {
    for (auto& b : bindings_) b->Attach(text);
}

void Widget::DetachBindings() {
    for (auto& b : bindings_) b->Detach();
}

void Widget::FlushBindings() {
    // Only bindings with UpdateSourceTrigger=LostFocus have anything pending;
    // Flush is a no-op for the rest, so this can run on every focus loss.
    for (auto& b : bindings_) b->Flush();
}

void Widget::RebindAll() {
    // DataContext bindings resolve against the PARENT's effective context. If
    // they used this widget's own context, the first successful write would
    // become the source for the second resolution and the path would be looked
    // up on the wrong object (e.g. "{Binding SelectedServer}" asked of the
    // server instead of the page).
    for (auto& b : bindings_) {
        if (b->Desc().hasSource || b->Slot() != dataContextSlot_) continue;
        b->SetSource(parent_ ? parent_->EffectiveDataContext() : nullptr);
    }
    // Everything else -- including the bindings of a subtree whose DataContext
    // the pass above just replaced -- resolves against this widget's context.
    // Two passes matter: the context may change in the first one, and a single
    // cached value would then bind the rest of the page to the old object.
    for (auto& b : bindings_) {
        if (b->Desc().hasSource || b->Slot() == dataContextSlot_) continue;
        b->SetSource(EffectiveDataContext());
    }
    for (auto& c : children_) c->RebindAll();
}

void Widget::RebindDataContextBindings() {
    const RefPtr parentDc = parent_ ? parent_->EffectiveDataContext() : nullptr;
    for (auto& b : bindings_) {
        if (b->Desc().hasSource || b->Slot() != dataContextSlot_) continue;
        b->SetSource(parentDc);
    }
    for (auto& c : children_) c->RebindDataContextBindings();
}

std::wstring Widget::FontFamily() const {
    const int slot = SlotOf("FontFamily");
    return slot >= 0 ? Get<std::wstring>(slot) : std::wstring();
}
void Widget::ApplySizeConstraints() {
    // Explicit Width/Height win over content; min/max clamp all of them.
    //
    // An explicit size means the element's CONTENT box, so the margin is added on top --
    // the same convention every Measure() uses ("content + margin"). Treating it as the
    // total instead made `Height="6" Margin="0,6,0,10"` produce a widget whose own paint
    // rect was -10 high: present in layout, invisible on screen, and no diagnostic said
    // so.
    const Thickness margin = SlotOf("Margin") >= 0 ? Get<Thickness>(SlotOf("Margin"))
                                                  : Thickness{};
    struct Spec {
        const char* size;
        const char* min;
        const char* max;
        float* target;
        float marginExtra;
    };
    const Spec specs[2] = {
        {"Width", "MinWidth", "MaxWidth", &desired_.w, margin.H()},
        {"Height", "MinHeight", "MaxHeight", &desired_.h, margin.V()},
    };
    for (const auto& spec : specs) {
        const int sSize = SlotOf(spec.size);
        const int sMin = SlotOf(spec.min);
        const int sMax = SlotOf(spec.max);
        float v = *spec.target;
        if (sSize >= 0) {
            const float explicitSize = Get<float>(sSize);
            if (explicitSize > 0) v = explicitSize + spec.marginExtra;
        }
        // Min/Max, like explicit Width/Height, describe the CONTENT box, so the
        // margin is added back when clamping the margin-box desired_ extent.
        if (sMax >= 0) {
            const float maxValue = Get<float>(sMax);
            if (maxValue > 0) v = std::min(v, maxValue + spec.marginExtra);
        }
        if (sMin >= 0) {
            const float minValue = Get<float>(sMin);
            if (minValue > 0) v = std::max(v, minValue + spec.marginExtra);
        }
        *spec.target = v;
    }
}

Widget* Widget::Root() {
    Widget* w = this;
    while (w->parent_) w = w->parent_;
    return w;
}

void Widget::SetDirtyUpwards(uint32_t flags) {
    // The epoch is bumped ONCE per invalidation, and the same stamp is written to every
    // widget on the path to the root. Comparing "measured at" against "dirtied at" is
    // what lets a container skip a child whose subtree nothing touched, while still
    // re-measuring every ancestor of the widget that did change.
    const uint64_t stamp = (flags & AffectsMeasure) ? ++LayoutEpoch : LayoutEpoch;
    Widget* w = this;
    while (w != nullptr) {
        if (flags & AffectsMeasure) {
            w->layoutDirty_ = true;
            w->dirtiedAt_ = stamp;
        }
        if (flags & AffectsRender) w->paintDirty_ = true;
        w = w->parent_;
    }
}

void Widget::Invalidate(uint32_t flags) { SetDirtyUpwards(flags); }

Size Widget::MeasureCached(const Size& available) {
    const bool clean = LayoutCacheUsable() && measuredAt_ != 0 && measuredAt_ >= dirtiedAt_ &&
                       available.w == measuredWidth_ && available.h == measuredHeight_;
    if (clean) return desired_;
    const Size measured = Measure(available);
    measuredAt_ = LayoutEpoch;
    measuredWidth_ = available.w;
    measuredHeight_ = available.h;
    return measured;
}

void Widget::ArrangeCached(const Rect& finalRect) {
    // The cache is skipped for BOTH phases when the control says its layout reads
    // model state directly. Honouring the escape hatch only in MeasureCached was a
    // real bug: a page that positions its regions from its ViewModel (a sidebar
    // toggle, a find strip that opens) re-measured every frame but was then handed
    // back its stale arrangement, so the toggle changed state and nothing moved.
    const bool clean = LayoutCacheUsable() && arranged_ && arrangedAt_ >= dirtiedAt_ &&
                       finalRect.x == arrangedRect_.x && finalRect.y == arrangedRect_.y &&
                       finalRect.w == arrangedRect_.w && finalRect.h == arrangedRect_.h;
    if (clean) return;
    ++ArrangeCount;
    Arrange(finalRect);
    arranged_ = true;
    arrangedAt_ = LayoutEpoch;
    arrangedRect_ = finalRect;
}

void Widget::ForceLayout(const Size& available) {
    // The host calls this from every WM_PAINT. When nothing measure-affecting has
    // happened since the last pass and the size is the same, the tree is already laid
    // out: this used to be a full Measure+Arrange of every widget, on every frame,
    // including frames produced purely by an animation that only paints.
    const bool clean = LayoutCacheUsable() && measuredAt_ != 0 && measuredAt_ >= dirtiedAt_ &&
                       available.w == measuredWidth_ && available.h == measuredHeight_;
    if (!clean) {
        Measure(available);
        measuredAt_ = LayoutEpoch;
        measuredWidth_ = available.w;
        measuredHeight_ = available.h;
    }
    // Arrange has its own cache: a measure-affecting change has to re-arrange, but a
    // frame that only painted must not walk the tree again. ArrangeCached decides
    // from the epoch and the rectangle, so the two paths do not need to be told apart.
    ArrangeCached(Rect{0, 0, available.w, available.h});
    ClearDirty();
}

void Widget::ArrangeInSlot(Widget& child, const Rect& slot, bool fixedW, bool fixedH) {
    if (!child.IsVisible()) return;
    const int sMargin = child.SlotOf("Margin");
    const Thickness margin = sMargin >= 0 ? child.Get<Thickness>(sMargin) : Thickness{};
    const float availW = std::max(0.0f, slot.w - margin.H());
    const float availH = std::max(0.0f, slot.h - margin.V());
    const int sHA = child.SlotOf("HorizontalAlignment");
    const int sVA = child.SlotOf("VerticalAlignment");
    const int hAlign = sHA >= 0 ? child.Get<int>(sHA) : 0; // 0 Stretch, 1 Left, 2 Center, 3 Right
    const int vAlign = sVA >= 0 ? child.Get<int>(sVA) : 0; // 0 Stretch, 1 Top, 2 Center, 3 Bottom
    const float ew = child.SlotOf("Width") >= 0 ? child.Get<float>(child.SlotOf("Width")) : 0.0f;
    const float eh = child.SlotOf("Height") >= 0 ? child.Get<float>(child.SlotOf("Height")) : 0.0f;

    auto clampDim = [&](float v, const char* minName, const char* maxName) {
        const int sMax = child.SlotOf(maxName);
        if (sMax >= 0) {
            const float mx = child.Get<float>(sMax);
            if (mx > 0.0f) v = std::min(v, mx);
        }
        const int sMin = child.SlotOf(minName);
        if (sMin >= 0) {
            const float mn = child.Get<float>(sMin);
            if (mn > 0.0f) v = std::max(v, mn);
        }
        return std::max(0.0f, v);
    };

    float vw = availW;
    if (!fixedW) {
        if (ew > 0.0f) vw = ew;
        else if (hAlign != 0) vw = std::max(0.0f, child.DesiredSize().w - margin.H());
        vw = clampDim(vw, "MinWidth", "MaxWidth");
    }
    float vh = availH;
    if (!fixedH) {
        if (eh > 0.0f) vh = eh;
        else if (vAlign != 0) vh = std::max(0.0f, child.DesiredSize().h - margin.V());
        vh = clampDim(vh, "MinHeight", "MaxHeight");
    }
    const float dx = hAlign == 2 ? std::max(0.0f, (availW - vw) * 0.5f)
                    : hAlign == 3 ? std::max(0.0f, availW - vw)
                                  : 0.0f;
    const float dy = vAlign == 2 ? std::max(0.0f, (availH - vh) * 0.5f)
                    : vAlign == 3 ? std::max(0.0f, availH - vh)
                                  : 0.0f;
    // Margin-box slot: bounds_ keeps `width = visual + margin`, so OnPaint's
    // `bounds_.x + margin.l` and `bounds_.w - margin.H()` hit the exact visual box.
    child.ArrangeCached(Rect{slot.x + dx, slot.y + dy, vw + margin.H(), vh + margin.V()});
}

Size Widget::Measure(const Size& available) {
    ++LayoutCount;
    const int margin = SlotOf("Margin");
    const int pad = SlotOf("Padding");
    Thickness m = margin >= 0 ? Get<Thickness>(margin) : Thickness{};
    Thickness p = pad >= 0 ? Get<Thickness>(pad) : Thickness{};
    const Size inner{std::max(0.0f, available.w - m.H() - p.H()),
                     std::max(0.0f, available.h - m.V() - p.V())};
    float maxW = 0;
    float maxH = 0;
    for (auto& c : LayoutChildren()) {
        const Size s = c->MeasureCached(inner);
        maxW = std::max(maxW, s.w);
        maxH = std::max(maxH, s.h);
    }
    const int spacing = SlotOf("Spacing");
    (void)spacing;
    desired_ = Size{maxW + m.H() + p.H(), maxH + m.V() + p.V()};
    ApplySizeConstraints();
    return desired_;
}

void Widget::Arrange(const Rect& finalRect) {
    bounds_ = finalRect;
    const int margin = SlotOf("Margin");
    const int pad = SlotOf("Padding");
    Thickness m = margin >= 0 ? Get<Thickness>(margin) : Thickness{};
    Thickness p = pad >= 0 ? Get<Thickness>(pad) : Thickness{};
    const Rect content{finalRect.x + m.l + p.l, finalRect.y + m.t + p.t,
                       std::max(0.0f, finalRect.w - m.H() - p.H()),
                       std::max(0.0f, finalRect.h - m.V() - p.V())};
    for (auto& c : LayoutChildren()) ArrangeInSlot(*c, content);
}

void Widget::PaintTree(PaintCtx& ctx, const ThemePalette& palette) {
    PaintTreeAt(ctx, palette, Point{0, 0});
}

void Widget::PaintTreeAt(PaintCtx& ctx, const ThemePalette& palette, const Point& shift) {
    if (bounds_.w <= 0 || bounds_.h <= 0) return;
    // Collapsed means invisible as well as spaceless: a hidden widget that still
    // painted would show a ghost at its stale bounds.
    if (!IsVisible()) return;

    // PaintCtx has no transform stack and every control draws from its own
    // bounds_, so moving the rect for the duration of the paint is the only way
    // to move pixels. The rect is restored immediately afterwards: bounds_ is
    // layout geometry, and leaving a scroll shift in it would corrupt Arrange.
    const Point savedPosition{bounds_.x, bounds_.y};
    bounds_.x += shift.x;
    bounds_.y += shift.y;

    // Render-only animation state. Pushing around the WHOLE subtree (not just
    // OnPaint) is what makes a parent's Scale/Rotation apply to its children as
    // well, and keeps the properties out of layout: bounds_ never changes.
    const int opacitySlot = SlotOf("Opacity");
    const int sxSlot = SlotOf("ScaleX");
    const int sySlot = SlotOf("ScaleY");
    const int rotSlot = SlotOf("Rotation");
    const int txSlot = SlotOf("TranslateX");
    const int tySlot = SlotOf("TranslateY");
    const float opacity = opacitySlot >= 0 ? std::clamp(Get<float>(opacitySlot), 0.0f, 1.0f) : 1.0f;
    const float sx = sxSlot >= 0 ? Get<float>(sxSlot) : 1.0f;
    const float sy = sySlot >= 0 ? Get<float>(sySlot) : 1.0f;
    const float rotation = rotSlot >= 0 ? Get<float>(rotSlot) : 0.0f;
    const float tx = txSlot >= 0 ? Get<float>(txSlot) : 0.0f;
    const float ty = tySlot >= 0 ? Get<float>(tySlot) : 0.0f;
    const bool transformed = sx != 1.0f || sy != 1.0f || rotation != 0.0f || tx != 0.0f || ty != 0.0f;

    if (opacity < 1.0f) ctx.PushOpacity(opacity);
    if (transformed) {
        PaintTransform t;
        t.pivot = Point{bounds_.x + bounds_.w * 0.5f, bounds_.y + bounds_.h * 0.5f};
        t.scaleX = sx;
        t.scaleY = sy;
        t.rotation = rotation;
        t.translate = Point{tx, ty};
        ctx.PushTransform(t);
    }

    OnPaint(ctx, palette);
    // The shift is passed DOWN, not just applied to this rect. bounds_ holds
    // absolute coordinates, so translating only the direct child would leave its
    // grandchildren exactly where they were -- which is why scrolling moved the
    // panel but nothing inside it.
    PaintChildrenAt(ctx, palette, shift);

    if (transformed) ctx.PopTransform();
    if (opacity < 1.0f) ctx.PopOpacity();

    bounds_.x = savedPosition.x;
    bounds_.y = savedPosition.y;

    // Overlays are painted last, by the root, and never inside this subtree's
    // clip. Doing it here (rather than in PaintChildrenAt) is what lets a menu
    // opened from inside a ScrollViewer draw over the whole window.
    if (overlay_ && overlay_->Active() && parent_ == nullptr) {
        overlay_->Paint(ctx, palette);
    }
}

void Widget::PaintChildrenAt(PaintCtx& ctx, const ThemePalette& palette, const Point& shift) {
    for (auto& c : children_) {
        c->PaintTreeAt(ctx, palette,
                       Point{shift.x + c->paintOffset_.x, shift.y + c->paintOffset_.y});
    }
}

Point Widget::ToLocal(const Point& p) const {
    // Sum the scroll amount contributed by every scroller between this widget and
    // the root. A point in window space is ABOVE the content by that much, so it
    // moves DOWN by the same amount to reach content space.
    float scrolled = 0.0f;
    for (const Widget* w = this; w != nullptr; w = w->parent_) {
        scrolled += w->ScrollShiftForPointers();
    }
    return Point{p.x, p.y + scrolled};
}

Point Widget::ToWindow(const Point& p) const {
    // Exactly the inverse of ToLocal. bounds_ holds unscrolled layout coordinates;
    // painting temporarily shifts them up by the scroll amount. An overlay is
    // positioned in window space, so its anchor has to undo that shift -- using
    // bounds_ directly put popups in a scrolled page at the bottom of the window.
    float scrolled = 0.0f;
    for (const Widget* w = this; w != nullptr; w = w->parent_) {
        scrolled += w->ScrollShiftForPointers();
    }
    return Point{p.x, p.y - scrolled};
}

Widget* Widget::HitTest(const Point& p) {
    if (!IsVisible()) return nullptr;   // A hidden widget cannot be clicked.
    // Scrolled content: `p` arrives in this widget's unscrolled space, so undo
    // the paint offset before descending. Descending without this would make
    // every control inside a scrolled page unclickable.
    const Point local{p.x - paintOffset_.x, p.y - paintOffset_.y};
    // Reverse z-order: last child is on top.
    for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
        Widget* hit = (*it)->HitTest(local);
        if (hit) return hit;
    }
    if (!bounds_.Contains(local)) return nullptr;
    if (!children_.empty()) {
        // A container that forwards wheel input owns the gaps between its
        // children too, otherwise a wheel over panel chrome hits nothing and
        // scrolls no list at all.
        const int slot = SlotOf("WheelTarget");
        if (slot >= 0 && !Get<std::wstring>(slot).empty()) return this;
    }
    // A container whose own Background is painted (non-null token or non-zero
    // alpha) owns its chrome too: clicks on a coloured Grid / StackPanel / Border
    // must not fall through to whatever sits underneath it (WPF: a non-null
    // Background makes an element hit-testable even over empty area). Panels
    // with the default transparent Token::None background still pass through.
    const int bgSlot = SlotOf("Background");
    if (bgSlot >= 0) {
        const Color bg = Get<Color>(bgSlot);
        if (bg.token != Token::None || bg.a > 0.0f) return this;
    }
    return children_.empty() ? this : nullptr;
}

void Widget::OnPointerEnter() {
    hovered_ = true;
    UpdateVisualState();
    SetDirtyUpwards(AffectsRender);
}
void Widget::OnPointerLeave() {
    hovered_ = false;
    // Leaving also clears press: the pointer-up that would have cleared it went somewhere
    // else, and a control stuck in "Pressed" after a drag-off is the classic bug here.
    pressed_ = false;
    UpdateVisualState();
    SetDirtyUpwards(AffectsRender);
}

void Widget::UpdateVisualState(bool animate) {
    if (!visualStateHost_) return;
    // Escalation order, decided in ONE place so every control agrees:
    //   Disabled > Pressed > PointerOver > Focused > Normal
    //
    // Pressed outranks hover because a press implies the pointer is over it. Focus ranks
    // below hover because a focused control not being pointed at should not look identical
    // to one that is.
    const int slotEnabled = SlotOf("IsEnabled");
    const bool enabled = slotEnabled < 0 || Get<bool>(slotEnabled);
    const char* target = "Normal";
    if (!enabled) target = "Disabled";
    else if (pressed_) target = "Pressed";
    else if (hovered_) target = "PointerOver";
    else if (focused_) target = "Focused";
    if (animate) visualStateHost_->GoTo(target);
    else visualStateHost_->SnapTo(target);
}
void Widget::OnPointerDown(const Point&) {}
void Widget::OnPointerUp(const Point&) {}
void Widget::OnPointerMove(const Point&) {}
bool Widget::OnKeyDown(int) { return false; }
bool Widget::OnChar(wchar_t) { return false; }

// Default: no menu. The host walks up the parents itself (see AppWindow's
// WM_CONTEXTMENU), so a control only answers for pixels it owns.
bool Widget::OnContextMenuRequest(const Point&) { return false; }

// Default: bubble the wheel to the parent, so a nested control inside a
// ScrollViewer still scrolls the page.
//
// WheelTarget is an opt-in escape hatch for panel chrome: buttons and labels in a
// sidebar sit ABOVE a list, so a wheel over them would otherwise bubble past the
// list and leave the directory apparently dead. The value is a '|' separated list
// of x:Names; the first visible target that handles the wheel wins. Names are
// checked in order so a tabbed panel can point at both of its mutually exclusive
// lists without worrying about which one is currently collapsed.
bool Widget::OnPointerWheel(float deltaLines) {
    if (!forwardingWheel_) {
        const int slot = SlotOf("WheelTarget");
        if (slot >= 0) {
            const std::wstring names = Get<std::wstring>(slot);
            forwardingWheel_ = true;
            bool handled = false;
            size_t begin = 0;
            while (begin <= names.size() && !handled) {
                const size_t end = names.find(L'|', begin);
                const std::wstring part = names.substr(begin, end == std::wstring::npos
                                                                 ? std::wstring::npos
                                                                 : end - begin);
                if (!part.empty()) {
                    std::string narrow;
                    narrow.reserve(part.size());
                    for (wchar_t c : part) narrow.push_back(static_cast<char>(c));
                    Widget* target = Root()->FindByName(narrow);
                    if (target && target != this && target->IsVisible())
                        handled = target->OnPointerWheel(deltaLines);
                }
                if (end == std::wstring::npos) break;
                begin = end + 1;
            }
            forwardingWheel_ = false;
            if (handled) return true;
        }
    }
    if (parent_) return parent_->OnPointerWheel(deltaLines);
    return false;
}

CompositionCaret Widget::ImeCaret() const {
    // A control that takes no text still has a position; returning its top-left means a host
    // that asks anyway puts the candidate window somewhere sane rather than at (0,0).
    CompositionCaret caret;
    caret.x = bounds_.x;
    caret.y = bounds_.y;
    caret.lineHeight = bounds_.h > 0 ? bounds_.h : 16.0f;
    return caret;
}

void Widget::SetPressed(bool pressed) {
    if (pressed_ == pressed) return;
    pressed_ = pressed;
    UpdateVisualState();
    SetDirtyUpwards(AffectsRender);
}

void Widget::SetHovered(bool hovered) {
    if (hovered_ == hovered) return;
    hovered_ = hovered;
    UpdateVisualState();
    SetDirtyUpwards(AffectsRender);
}

void Widget::SetFocused(bool focused) {
    if (focused_ == focused) return;
    focused_ = focused;
    UpdateVisualState();
    // Losing focus is what UpdateSourceTrigger=LostFocus names. Flushing here
    // (rather than in the host) keeps the rule true for every focus owner,
    // including keyboard focus moved by a control itself.
    if (!focused_) FlushBindings();
    SetDirtyUpwards(AffectsRender);
}

void Widget::SetOverlay(OverlayLayer* layer) {
    // The root owns it, so the overlay survives painting as a child of any
    // control and is drawn after the whole tree (never inside a clip).
    Widget* root = Root();
    if (!root) return;
    root->overlay_ = layer;
    root->SetDirtyUpwards(AffectsRender);
}

OverlayLayer* Widget::Overlay() const {
    const Widget* root = this;
    while (root->parent_) root = root->parent_;
    return root->overlay_;
}

void Widget::OnSlotChanged(int, const Value&) {}

// ---------------------------------------------------------------------------
// Registry helpers
// ---------------------------------------------------------------------------
WidgetPtr CreateWidget(const std::string& qualifiedTypeName) {
    const TypeInfo* info = TypeRegistry::Instance().Find(qualifiedTypeName);
    if (!info) return nullptr;
    WidgetPtr w = info->Create();
    if (w) BindWidgetType(*w, qualifiedTypeName);
    return w;
}

void BindWidgetType(Widget& widget, const std::string& qualifiedTypeName) {
    const TypeInfo* info = TypeRegistry::Instance().Find(qualifiedTypeName);
    if (info) widget.BindType(info);
}

} // namespace wui
