// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace wui {

// Zero-allocation frame telemetry ring, modelled after KerneTile's
// FrameTelemetry. The host records one sample per presented frame; the window
// exposes the ring so selftest, Inspector and CI can all read the same numbers.
struct FrameTimingSample {
    float layout_ms{0.0f};
    float paint_ms{0.0f};
    float total_ms{0.0f};
    uint32_t dirty_tiles{0};
};

class FrameTelemetry {
public:
    static constexpr size_t kWindowSize = 120;

    void record(float layout_ms, float paint_ms, float total_ms,
                uint32_t dirty_tiles = 0) noexcept {
        m_samples[m_head] = FrameTimingSample{layout_ms, paint_ms, total_ms, dirty_tiles};
        m_head = (m_head + 1) % kWindowSize;
        if (m_count < kWindowSize) ++m_count;
        ++m_total_frames;
    }

    void reset() noexcept {
        m_samples = {};
        m_head = 0;
        m_count = 0;
        m_total_frames = 0;
    }

    [[nodiscard]] uint64_t frame_count() const noexcept { return m_total_frames; }
    [[nodiscard]] size_t sample_count() const noexcept { return m_count; }

    [[nodiscard]] FrameTimingSample last() const noexcept {
        if (m_count == 0) return {};
        return m_samples[(m_head + kWindowSize - 1) % kWindowSize];
    }

    [[nodiscard]] float avg_layout_ms() const noexcept { return Average(&FrameTimingSample::layout_ms); }
    [[nodiscard]] float avg_paint_ms() const noexcept { return Average(&FrameTimingSample::paint_ms); }
    [[nodiscard]] float avg_frame_ms() const noexcept { return Average(&FrameTimingSample::total_ms); }

    [[nodiscard]] float p95_frame_ms() const noexcept {
        if (m_count == 0) return 0.0f;
        std::array<float, kWindowSize> sorted{};
        for (size_t i = 0; i < m_count; ++i) sorted[i] = m_samples[i].total_ms;
        std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(m_count));
        const size_t idx = std::min(m_count - 1, (m_count * 95) / 100);
        return sorted[idx];
    }

    [[nodiscard]] float estimated_fps() const noexcept {
        const float avg = avg_frame_ms();
        return (avg > 0.001f) ? (1000.0f / avg) : 0.0f;
    }

private:
    using SampleField = float FrameTimingSample::*;

    [[nodiscard]] float Average(SampleField field) const noexcept {
        if (m_count == 0) return 0.0f;
        float sum = 0.0f;
        for (size_t i = 0; i < m_count; ++i) sum += m_samples[i].*field;
        return sum / static_cast<float>(m_count);
    }

    std::array<FrameTimingSample, kWindowSize> m_samples{};
    size_t m_head{0};
    size_t m_count{0};
    uint64_t m_total_frames{0};
};

} // namespace wui
