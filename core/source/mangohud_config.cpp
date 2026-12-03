// SPDX-License-Identifier: MIT
#include "mangohud_config.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mangohud {

namespace {

bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool parseHexColor(const char* s, Color& out) {
    if (!s)
        return false;
    if (*s == '#')
        ++s;
    if (std::strlen(s) < 6)
        return false;
    char* end = nullptr;
    unsigned long v = std::strtoul(s, &end, 16);
    if (!end || end - s < 6)
        return false;
    out.r = static_cast<float>((v >> 16) & 0xFFu) / 255.0f;
    out.g = static_cast<float>((v >> 8) & 0xFFu) / 255.0f;
    out.b = static_cast<float>(v & 0xFFu) / 255.0f;
    out.a = 1.0f;
    return true;
}

bool parseBoolValue(const char* val, bool default_val) {
    if (!val || !*val)
        return default_val;
    if (std::strcmp(val, "0") == 0 || std::strcmp(val, "false") == 0 || std::strcmp(val, "off") == 0)
        return false;
    return true;
}

} // namespace

void applyPreset(Config& cfg, uint8_t preset) {
    cfg.preset = preset;
    switch (preset) {
    case 0:
        cfg.enabled = false;
        break;
    case 1: // FPS only
        cfg.enabled = true;
        cfg.horizontal = false;
        cfg.show_fps = true;
        cfg.show_frametime = false;
        cfg.show_frame_graph = false;
        cfg.show_percentiles = false;
        cfg.show_cpu_stats = false;
        cfg.show_gpu_stats = false;
        cfg.show_ram = false;
        cfg.show_battery = false;
        cfg.show_fan = false;
        cfg.show_resolution = false;
        cfg.show_api = false;
        break;
    case 2: // Compact horizontal bar
        cfg.enabled = true;
        cfg.horizontal = true;
        cfg.show_fps = true;
        cfg.show_frametime = true;
        cfg.show_frame_graph = false;
        cfg.show_percentiles = false;
        cfg.show_cpu_stats = true;
        cfg.show_cpu_temp = true;
        cfg.show_cpu_mhz = false;
        cfg.show_gpu_stats = true;
        cfg.show_gpu_temp = true;
        cfg.show_gpu_mhz = false;
        cfg.show_ram = true;
        cfg.show_battery = true;
        cfg.show_fan = false;
        cfg.show_resolution = false;
        cfg.show_api = true;
        break;
    case 3: // Extended vertical (default MangoHud look)
        cfg.enabled = true;
        cfg.horizontal = false;
        cfg.show_fps = true;
        cfg.show_frametime = true;
        cfg.show_frame_graph = true;
        cfg.show_percentiles = true;
        cfg.show_cpu_stats = true;
        cfg.show_cpu_temp = true;
        cfg.show_cpu_mhz = true;
        cfg.show_gpu_stats = true;
        cfg.show_gpu_temp = true;
        cfg.show_gpu_mhz = true;
        cfg.show_ram = true;
        cfg.show_battery = true;
        cfg.show_battery_watt = false;
        cfg.show_fan = false;
        cfg.show_resolution = true;
        cfg.show_api = true;
        break;
    default: // 4+: Full
        cfg.enabled = true;
        cfg.horizontal = false;
        cfg.show_fps = true;
        cfg.show_frametime = true;
        cfg.show_frame_graph = true;
        cfg.show_percentiles = true;
        cfg.show_cpu_stats = true;
        cfg.show_cpu_temp = true;
        cfg.show_cpu_mhz = true;
        cfg.show_gpu_stats = true;
        cfg.show_gpu_temp = true;
        cfg.show_gpu_mhz = true;
        cfg.show_ram = true;
        cfg.show_battery = true;
        cfg.show_battery_watt = true;
        cfg.show_fan = true;
        cfg.show_resolution = true;
        cfg.show_api = true;
        break;
    }
}

void parseConfigText(Config& cfg, const char* text, size_t length) {
    if (!text || !length)
        return;

    size_t pos = 0;
    char key[64];
    char val[64];

    while (pos < length) {
        size_t line_start = pos;
        while (pos < length && text[pos] != '\n')
            ++pos;
        size_t line_end = pos;
        if (pos < length && text[pos] == '\n')
            ++pos;

        // Strip comment '#'
        for (size_t i = line_start; i < line_end; ++i) {
            if (text[i] == '#') {
                line_end = i;
                break;
            }
        }
        while (line_start < line_end && isSpace(text[line_start]))
            ++line_start;
        while (line_end > line_start && isSpace(text[line_end - 1]))
            --line_end;
        if (line_start >= line_end)
            continue;

        // Split key=val
        size_t eq = line_end;
        for (size_t i = line_start; i < line_end; ++i) {
            if (text[i] == '=') {
                eq = i;
                break;
            }
        }

        size_t k_end = eq;
        while (k_end > line_start && isSpace(text[k_end - 1]))
            --k_end;
        size_t k_len = k_end - line_start;
        if (k_len == 0 || k_len >= sizeof(key))
            continue;
        std::memcpy(key, text + line_start, k_len);
        key[k_len] = '\0';

        val[0] = '\0';
        if (eq < line_end) {
            size_t v_start = eq + 1;
            while (v_start < line_end && isSpace(text[v_start]))
                ++v_start;
            size_t v_len = line_end - v_start;
            if (v_len >= sizeof(val))
                v_len = sizeof(val) - 1;
            std::memcpy(val, text + v_start, v_len);
            val[v_len] = '\0';
        }

        if (std::strcmp(key, "preset") == 0) {
            applyPreset(cfg, static_cast<uint8_t>(std::strtoul(val, nullptr, 10)));
        } else if (std::strcmp(key, "no_display") == 0) {
            cfg.enabled = !parseBoolValue(val, true);
        } else if (std::strcmp(key, "horizontal") == 0) {
            cfg.horizontal = parseBoolValue(val, true);
        } else if (std::strcmp(key, "fps") == 0) {
            cfg.show_fps = parseBoolValue(val, true);
        } else if (std::strcmp(key, "fps_only") == 0) {
            if (parseBoolValue(val, true))
                applyPreset(cfg, 1);
        } else if (std::strcmp(key, "frametime") == 0) {
            cfg.show_frametime = parseBoolValue(val, true);
        } else if (std::strcmp(key, "frame_timing") == 0) {
            cfg.show_frame_graph = parseBoolValue(val, true);
        } else if (std::strcmp(key, "show_fps_limit") == 0 || std::strcmp(key, "fps_metrics") == 0) {
            cfg.show_percentiles = parseBoolValue(val, true);
        } else if (std::strcmp(key, "cpu_stats") == 0) {
            cfg.show_cpu_stats = parseBoolValue(val, true);
        } else if (std::strcmp(key, "cpu_temp") == 0) {
            cfg.show_cpu_temp = parseBoolValue(val, true);
        } else if (std::strcmp(key, "cpu_mhz") == 0) {
            cfg.show_cpu_mhz = parseBoolValue(val, true);
        } else if (std::strcmp(key, "gpu_stats") == 0) {
            cfg.show_gpu_stats = parseBoolValue(val, true);
        } else if (std::strcmp(key, "gpu_temp") == 0) {
            cfg.show_gpu_temp = parseBoolValue(val, true);
        } else if (std::strcmp(key, "gpu_core_clock") == 0) {
            cfg.show_gpu_mhz = parseBoolValue(val, true);
        } else if (std::strcmp(key, "ram") == 0) {
            cfg.show_ram = parseBoolValue(val, true);
        } else if (std::strcmp(key, "battery") == 0) {
            cfg.show_battery = parseBoolValue(val, true);
        } else if (std::strcmp(key, "battery_watt") == 0) {
            cfg.show_battery_watt = parseBoolValue(val, true);
        } else if (std::strcmp(key, "fan") == 0) {
            cfg.show_fan = parseBoolValue(val, true);
        } else if (std::strcmp(key, "resolution") == 0) {
            cfg.show_resolution = parseBoolValue(val, true);
        } else if (std::strcmp(key, "engine_version") == 0 || std::strcmp(key, "vulkan_driver") == 0) {
            cfg.show_api = parseBoolValue(val, true);
        } else if (std::strcmp(key, "position") == 0) {
            if (std::strcmp(val, "top-left") == 0) cfg.position = Position::TopLeft;
            else if (std::strcmp(val, "top-right") == 0) cfg.position = Position::TopRight;
            else if (std::strcmp(val, "bottom-left") == 0) cfg.position = Position::BottomLeft;
            else if (std::strcmp(val, "bottom-right") == 0) cfg.position = Position::BottomRight;
        } else if (std::strcmp(key, "font_size") == 0) {
            float sz = std::strtof(val, nullptr);
            if (sz >= 8.0f && sz <= 48.0f) cfg.font_size = sz;
        } else if (std::strcmp(key, "background_alpha") == 0) {
            float a = std::strtof(val, nullptr);
            if (a >= 0.0f && a <= 1.0f) cfg.background_alpha = a;
        } else if (std::strcmp(key, "round_corners") == 0) {
            float r = std::strtof(val, nullptr);
            if (r >= 0.0f && r <= 24.0f) cfg.round_corners = r;
        } else if (std::strcmp(key, "fps_sampling_period") == 0) {
            unsigned long ms = std::strtoul(val, nullptr, 10);
            if (ms >= 50 && ms <= 5000) cfg.sampling_period_ms = static_cast<uint32_t>(ms);
        } else if (std::strcmp(key, "text_color") == 0) {
            parseHexColor(val, cfg.text_color);
        } else if (std::strcmp(key, "gpu_color") == 0) {
            parseHexColor(val, cfg.gpu_color);
        } else if (std::strcmp(key, "cpu_color") == 0) {
            parseHexColor(val, cfg.cpu_color);
        } else if (std::strcmp(key, "frametime_color") == 0) {
            parseHexColor(val, cfg.frametime_color);
        }
    }
}

bool loadConfigFile(Config& cfg, const char* path) {
    if (!path)
        return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f)
        return false;
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    buf[n] = '\0';
    parseConfigText(cfg, buf, n);
    return true;
}

} // namespace mangohud
