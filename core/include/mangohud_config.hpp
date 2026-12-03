// SPDX-License-Identifier: MIT
// MangoHud.conf parser for Switch 2 (subset of upstream MangoHud overlay_params).
#pragma once

#include <cstddef>
#include <cstdint>

namespace mangohud {

enum class Position : uint8_t {
    TopLeft = 0,
    TopRight,
    BottomLeft,
    BottomRight,
};

struct Color {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

struct Config {
    bool enabled = true;
    bool horizontal = false;
    bool show_fps = true;
    bool show_frametime = true;
    bool show_frame_graph = true;
    bool show_percentiles = true;
    bool show_cpu_stats = true;
    bool show_cpu_temp = true;
    bool show_cpu_mhz = true;
    bool show_gpu_stats = true;
    bool show_gpu_temp = true;
    bool show_gpu_mhz = true;
    bool show_ram = true;
    bool show_battery = true;
    bool show_battery_watt = false;
    bool show_fan = false;
    bool show_resolution = true;
    bool show_api = true;

    Position position = Position::TopLeft;
    uint8_t preset = 2; // 0 = off, 1 = fps only, 2 = compact, 3 = extended, 4 = full
    float font_size = 18.0f;
    float background_alpha = 0.55f;
    float round_corners = 6.0f;
    uint32_t sampling_period_ms = 500;

    // MangoHud signature palette
    Color text_color      = {1.00f, 1.00f, 1.00f, 1.0f};
    Color gpu_color       = {0.18f, 0.79f, 0.44f, 1.0f}; // #2ECC71
    Color cpu_color       = {0.18f, 0.60f, 0.90f, 1.0f}; // #2E99E6
    Color ram_color       = {0.76f, 0.43f, 0.95f, 1.0f}; // #C26EF2
    Color frametime_color = {0.00f, 1.00f, 0.00f, 1.0f}; // #00FF00
    Color battery_color   = {1.00f, 0.67f, 0.00f, 1.0f}; // #FFAA00
};

/// Applies one of MangoHud's built-in presets (0..4) to @p cfg.
void applyPreset(Config& cfg, uint8_t preset);

/// Parses MangoHud.conf text into @p cfg (key=value or bare flag per line).
void parseConfigText(Config& cfg, const char* text, size_t length);

/// Loads MangoHud.conf from @p path; returns true if the file was opened.
bool loadConfigFile(Config& cfg, const char* path);

} // namespace mangohud
