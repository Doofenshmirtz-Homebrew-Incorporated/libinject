// SPDX-License-Identifier: MIT
#include "../include/mangohud_config.hpp"
#include "../include/mangohud_stats.hpp"
#include "../../common/libinject_ipc.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

int main() {
    // 1. Config parser tests
    mangohud::Config cfg{};
    const char* sample =
        "# Switch 2 MangoHud config\n"
        "preset=3\n"
        "position=top-right\n"
        "font_size=20\n"
        "background_alpha=0.75\n"
        "round_corners=8\n"
        "fan=1\n"
        "battery_watt=1\n"
        "gpu_color=FF00AA\n";
    mangohud::parseConfigText(cfg, sample, std::strlen(sample));
    assert(cfg.enabled);
    assert(cfg.position == mangohud::Position::TopRight);
    assert(std::fabs(cfg.font_size - 20.0f) < 0.01f);
    assert(std::fabs(cfg.background_alpha - 0.75f) < 0.01f);
    assert(cfg.show_fan);
    assert(cfg.show_battery_watt);
    assert(cfg.gpu_color.r > 0.99f && cfg.gpu_color.g < 0.01f);

    mangohud::applyPreset(cfg, 1);
    assert(cfg.enabled && cfg.show_fps && !cfg.show_frame_graph && !cfg.show_gpu_stats);

    // 2. Frametime stats & 1%/0.1% low tests
    mangohud::FrametimeTracker tracker;
    // 98 frames at 16.667ms (60 FPS) + 2 hitch frames at 50ms (20 FPS)
    for (int i = 0; i < 98; ++i)
        tracker.pushFrametimeUs(16667);
    tracker.pushFrametimeUs(50000);
    tracker.pushFrametimeUs(50000);

    const mangohud::FrameStats stats = tracker.computeStats();
    assert(stats.total_frames == 100);
    assert(stats.fps_avg > 55.0f && stats.fps_avg < 60.0f);
    assert(std::fabs(stats.fps_1pct_low - 20.0f) < 0.5f);
    assert(std::fabs(stats.fps_01pct_low - 20.0f) < 0.5f);

    float graph[100];
    const size_t n = tracker.copyGraphMs(graph, 100);
    assert(n == 100);
    assert(std::fabs(graph[99] - 50.0f) < 0.01f);

    std::printf("mangohud-core host tests: PASS (avg=%.1f FPS, 1%%=%.1f FPS)\n",
                stats.fps_avg, stats.fps_1pct_low);
    return 0;
}
