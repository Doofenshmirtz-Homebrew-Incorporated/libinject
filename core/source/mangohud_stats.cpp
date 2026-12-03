// SPDX-License-Identifier: MIT
#include "mangohud_stats.hpp"

#include <algorithm>
#include <cstring>

namespace mangohud {

void FrametimeTracker::reset() {
    std::memset(m_window_us, 0, sizeof(m_window_us));
    m_window_head = 0;
    m_window_count = 0;
    std::memset(m_graph_ms, 0, sizeof(m_graph_ms));
    m_graph_head = 0;
    m_graph_count = 0;
    m_total_frames = 0;
}

void FrametimeTracker::pushFrametimeUs(uint32_t dt_us) {
    if (dt_us == 0)
        dt_us = 1;
    // Clamp absurd pauses (> 5 s) so resume from sleep doesn't corrupt averages.
    if (dt_us > 5000000u)
        dt_us = 5000000u;

    m_window_us[m_window_head] = dt_us;
    m_window_head = (m_window_head + 1) % kWindowSize;
    if (m_window_count < kWindowSize)
        ++m_window_count;

    m_graph_ms[m_graph_head] = static_cast<float>(dt_us) * 0.001f;
    m_graph_head = (m_graph_head + 1) % kGraphSize;
    if (m_graph_count < kGraphSize)
        ++m_graph_count;

    ++m_total_frames;
}

FrameStats FrametimeTracker::computeStats() const {
    FrameStats out{};
    out.total_frames = m_total_frames;
    if (m_window_count == 0)
        return out;

    uint32_t sorted[kWindowSize];
    uint64_t sum_us = 0;
    uint32_t min_us = UINT32_MAX;
    uint32_t max_us = 0;

    for (size_t i = 0; i < m_window_count; ++i) {
        const uint32_t v = m_window_us[i];
        sorted[i] = v;
        sum_us += v;
        if (v < min_us) min_us = v;
        if (v > max_us) max_us = v;
    }

    const double avg_us = static_cast<double>(sum_us) / static_cast<double>(m_window_count);
    out.frametime_avg_ms = static_cast<float>(avg_us * 0.001);
    out.frametime_min_ms = static_cast<float>(min_us) * 0.001f;
    out.frametime_max_ms = static_cast<float>(max_us) * 0.001f;
    out.fps_avg = avg_us > 0.0 ? static_cast<float>(1000000.0 / avg_us) : 0.0f;

    // Sort ascending so highest frametimes (slowest frames) are at the tail.
    std::sort(sorted, sorted + m_window_count);

    // 1% low = 99th percentile frametime; 0.1% low = 99.9th percentile frametime.
    const size_t idx_1pct  = std::min(m_window_count - 1, (m_window_count * 99u) / 100u);
    const size_t idx_01pct = std::min(m_window_count - 1, (m_window_count * 999u) / 1000u);

    out.fps_1pct_low  = sorted[idx_1pct]  > 0 ? 1000000.0f / static_cast<float>(sorted[idx_1pct])  : 0.0f;
    out.fps_01pct_low = sorted[idx_01pct] > 0 ? 1000000.0f / static_cast<float>(sorted[idx_01pct]) : 0.0f;
    return out;
}

size_t FrametimeTracker::copyGraphMs(float* out, size_t max_count) const {
    if (!out || max_count == 0 || m_graph_count == 0)
        return 0;
    const size_t n = std::min(m_graph_count, max_count);
    const size_t start = (m_graph_head + kGraphSize - n) % kGraphSize;
    for (size_t i = 0; i < n; ++i)
        out[i] = m_graph_ms[(start + i) % kGraphSize];
    return n;
}

} // namespace mangohud
