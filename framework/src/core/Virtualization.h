// SPDX-License-Identifier: MIT
// Virtualisation primitives.
//
// A virtualized list has to answer three questions without walking the model: how
// far is item N from the start, which items are inside a viewport, and how far may
// the content scroll. Those questions are pure arithmetic over a prefix sum, so they
// live here rather than inside one control -- the same index serves a vertical list,
// a horizontal strip and anything else whose items have extents.
//
// Height (or width) comes from a provider, not from measuring the item template:
// measuring every item to discover the geometry is the one pass virtualisation
// exists to avoid. A model that answers `RowHeight` is therefore enough, and an item
// without it is exactly `fallbackExtent` tall, which degrades to the fixed-pitch
// arithmetic instead of breaking.
#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace wui {

// Sizes one item along the scroll axis, in DIPs.
class IItemExtentProvider {
public:
    virtual ~IItemExtentProvider() = default;
    // Must answer for any index in [0, Count). 0 or negative is clamped to 1: a
    // zero-extent item is invisible, and it would also break the binary search that
    // maps a scroll offset back to an index.
    virtual float ItemExtent(std::size_t index) const = 0;
};

// The slice of items that a viewport shows, plus the content coordinates it spans.
struct ItemWindow {
    std::size_t first = 0;
    std::size_t last = 0; // exclusive
    float start = 0.0f;   // content coordinate of item `first`
    float end = 0.0f;     // content coordinate just past item `last - 1`
    std::size_t Count() const { return last > first ? last - first : 0; }
    bool Empty() const { return last <= first; }
};

// Prefix index over item extents, with the window arithmetic built in.
//
// The array is a plain prefix sum rather than a Fenwick tree on purpose: extents
// change when the MODEL changes (a row's RowHeight, an insert), and that path already
// rebuilds the whole list. A tree would only pay for itself under per-row edits at a
// scale where the rebuild is not the bottleneck, and it would make every offset query
// a loop instead of an array read.
class Virtualizer {
public:
    void Reset(std::size_t count, const IItemExtentProvider& provider, float fallback) {
        count_ = count;
        fallback_ = fallback > 0.0f ? fallback : 1.0f;
        offsets_.clear();
        offsets_.reserve(count + 1);
        offsets_.push_back(0.0f);
        for (std::size_t i = 0; i < count; ++i) {
            offsets_.push_back(offsets_.back() + ClampExtent(provider.ItemExtent(i)));
        }
    }

    // Same, but every item has the same extent (ListBox's fast path).
    void ResetUniform(std::size_t count, float extent) {
        count_ = count;
        fallback_ = extent > 0.0f ? extent : 1.0f;
        offsets_.clear();
        offsets_.reserve(count + 1);
        offsets_.push_back(0.0f);
        for (std::size_t i = 0; i < count; ++i) offsets_.push_back(offsets_.back() + fallback_);
    }

    void Clear() {
        count_ = 0;
        offsets_.clear();
    }

    std::size_t Count() const { return count_; }
    bool Empty() const { return count_ == 0; }

    float Extent(std::size_t index) const {
        if (index + 1 >= offsets_.size()) return fallback_;
        return offsets_[index + 1] - offsets_[index];
    }

    // Content coordinate where item `index` starts. Count() maps to the end.
    float OffsetOf(std::size_t index) const {
        if (offsets_.empty()) return 0.0f;
        return offsets_[std::min(index, offsets_.size() - 1)];
    }

    float ContentExtent() const { return offsets_.empty() ? 0.0f : offsets_.back(); }

    // Largest scroll offset that still shows content. A viewport larger than the
    // content does not scroll at all, which is what keeps a short list from jumping.
    float MaxOffset(float viewportExtent) const {
        if (viewportExtent <= 0.0f) return 0.0f;
        return std::max(0.0f, ContentExtent() - viewportExtent);
    }

    float ClampOffset(float offset, float viewportExtent) const {
        return std::min(std::max(0.0f, offset), MaxOffset(viewportExtent));
    }

    // Index of the item that contains `offset`. Returns Count() once the offset is at
    // or past the end, so callers can tell "no item here" from "the last item".
    std::size_t IndexAt(float offset) const {
        if (offsets_.size() < 2) return 0;
        if (offset <= 0.0f) return 0;
        if (offset >= offsets_.back()) return count_;
        const auto it = std::upper_bound(offsets_.begin(), offsets_.end(), offset);
        return static_cast<std::size_t>(it - offsets_.begin()) - 1;
    }

    // Which items a viewport shows.
    //
    // `overscan` extends the window by that many DIPs on BOTH sides, in content
    // coordinates, so a small scroll does not immediately re-realize a row that is
    // about to come back into view. Items are included when any part of them is
    // inside the extended range, so a tall row straddling the top edge is kept.
    ItemWindow Compute(float scrollOffset, float viewportExtent, float overscan = 0.0f) const {
        ItemWindow window;
        if (count_ == 0) return window;
        const float pad = std::max(0.0f, overscan);
        const float top = std::max(0.0f, scrollOffset - pad);
        const float bottom = std::max(0.0f, scrollOffset) + std::max(0.0f, viewportExtent) + pad;

        std::size_t first = IndexAt(top);
        first = std::min(first, count_ - 1);
        std::size_t last = IndexAt(bottom);
        if (last < count_) ++last; // the item containing `bottom` is partly visible
        if (last <= first) last = first + 1;
        last = std::min(last, count_);

        window.first = first;
        window.last = last;
        window.start = OffsetOf(first);
        window.end = OffsetOf(last);
        return window;
    }

    // Replaces one item's extent and shifts everything after it. O(n - index); the
    // model normally changes a whole list at once, which Reset handles instead.
    void SetExtent(std::size_t index, float extent) {
        if (index >= count_ || offsets_.size() < 2) return;
        const float next = ClampExtent(extent);
        const float delta = next - Extent(index);
        if (delta == 0.0f) return;
        for (std::size_t i = index + 1; i < offsets_.size(); ++i) offsets_[i] += delta;
    }

private:
    static float ClampExtent(float extent) { return extent > 1.0f ? extent : 1.0f; }

    std::size_t count_ = 0;
    float fallback_ = 1.0f;
    // offsets_[i] is the start of item i; size is count_ + 1 and the last element is
    // the total content extent.
    std::vector<float> offsets_;
};

} // namespace wui
