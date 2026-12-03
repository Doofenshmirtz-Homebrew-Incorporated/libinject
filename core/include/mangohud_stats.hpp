// SPDX-License-Identifier: MIT
// Lock-free frametime ring buffer and FPS / 1%-low / 0.1%-low statistics.
#pragma once

#include <cstddef>
#include <cstdint>

namespace mangohud {

struct FrameStats {
    float fps_avg = 0.0f;
    float fps_1pct_low = 0.0f;
    float fps_01pct_low = 0.0f;
    float frametime_avg_ms = 0.0f;
    float frametime_min_ms = 0.0f;
    float frametime_max_ms = 0.0f;
    uint64_t total_frames = 0;
};

class FrametimeTracker {
public:
    static constexpr size_t kWindowSize = 256;
    static constexpr size_t kGraphSize = 180;

    void reset();

    /// Records a single frame duration in microseconds.
    void pushFrametimeUs(uint32_t dt_us);

    /// Recomputes rolling FPS, average frametime, and 1% / 0.1% lows.
    FrameStats computeStats() const;

    /// Returns the frametime graph history in milliseconds (oldest -> newest).
    size_t copyGraphMs(float* out, size_t max_count) const;

private:
    uint32_t m_window_us[kWindowSize] = {};
    size_t   m_window_head = 0;
    size_t   m_window_count = 0;

    float    m_graph_ms[kGraphSize] = {};
    size_t   m_graph_head = 0;
    size_t   m_graph_count = 0;

    uint64_t m_total_frames = 0;
};

} // namespace mangohud
