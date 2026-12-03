// SPDX-License-Identifier: MIT
#include "mangohud_hud.hpp"

#include "imgui.h"
#include <cstdio>

namespace mangohud {

namespace {

ImVec4 toImVec4(const Color& c) {
    return ImVec4(c.r, c.g, c.b, c.a);
}

} // namespace

const char* apiName(uint8_t api) {
    switch (static_cast<MangoHudApi>(api)) {
    case MangoHudApi_Nvn1:    return "NVN";
    case MangoHudApi_Nvn2:    return "NVN2";
    case MangoHudApi_Vulkan:  return "VULKAN";
    case MangoHudApi_OpenGL:  return "OPENGL";
    case MangoHudApi_Drako3d: return "DRAKO3D";
    default:                  return "SW2";
    }
}

void renderHud(const HudState& state, float display_w, float display_h) {
    const Config& cfg = state.config;
    if (!cfg.enabled)
        return;

    const FrameStats stats = state.tracker.computeStats();
    const MangoHudTelemetry& tel = state.telemetry;

    constexpr float kPad = 12.0f;
    ImVec2 win_pos(kPad, kPad);
    ImVec2 win_pivot(0.0f, 0.0f);
    switch (cfg.position) {
    case Position::TopLeft:
        win_pos = ImVec2(kPad, kPad);
        win_pivot = ImVec2(0.0f, 0.0f);
        break;
    case Position::TopRight:
        win_pos = ImVec2(display_w - kPad, kPad);
        win_pivot = ImVec2(1.0f, 0.0f);
        break;
    case Position::BottomLeft:
        win_pos = ImVec2(kPad, display_h - kPad);
        win_pivot = ImVec2(0.0f, 1.0f);
        break;
    case Position::BottomRight:
        win_pos = ImVec2(display_w - kPad, display_h - kPad);
        win_pivot = ImVec2(1.0f, 1.0f);
        break;
    }

    ImGui::SetNextWindowPos(win_pos, ImGuiCond_Always, win_pivot);
    ImGui::SetNextWindowBgAlpha(cfg.background_alpha);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, cfg.round_corners);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 3.0f));

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoInputs;

    if (ImGui::Begin("##MangoHudOunce", nullptr, flags)) {
        const ImVec4 c_text = toImVec4(cfg.text_color);
        const ImVec4 c_gpu  = toImVec4(cfg.gpu_color);
        const ImVec4 c_cpu  = toImVec4(cfg.cpu_color);
        const ImVec4 c_ram  = toImVec4(cfg.ram_color);
        const ImVec4 c_bat  = toImVec4(cfg.battery_color);

        if (cfg.horizontal) {
            bool first = true;
            auto sep = [&]() {
                if (!first) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                }
                first = false;
            };

            if (cfg.show_api) {
                sep();
                ImGui::TextColored(c_gpu, "%s", apiName(state.last_frame.api));
            }
            if (cfg.show_fps) {
                sep();
                ImGui::TextColored(c_text, "%.0f FPS", stats.fps_avg);
                if (cfg.show_frametime) {
                    ImGui::SameLine();
                    ImGui::TextColored(c_text, "%.1f ms", stats.frametime_avg_ms);
                }
            }
            if (cfg.show_gpu_stats && (tel.valid_mask & (MANGOHUD_TEL_VALID_CLOCKS | MANGOHUD_TEL_VALID_TEMPS))) {
                sep();
                ImGui::TextColored(c_gpu, "GPU");
                if (cfg.show_gpu_temp && tel.soc_temp_mc != MANGOHUD_TEMP_NA) {
                    ImGui::SameLine();
                    ImGui::TextColored(c_text, "%dC", tel.soc_temp_mc / 1000);
                }
                if (cfg.show_gpu_mhz && tel.gpu_mhz > 0) {
                    ImGui::SameLine();
                    ImGui::TextColored(c_text, "%uMHz", tel.gpu_mhz);
                }
            }
            if (cfg.show_cpu_stats && (tel.valid_mask & (MANGOHUD_TEL_VALID_CLOCKS | MANGOHUD_TEL_VALID_LOAD))) {
                sep();
                ImGui::TextColored(c_cpu, "CPU");
                if (tel.cpu_load_permille != MANGOHUD_U16_NA) {
                    ImGui::SameLine();
                    ImGui::TextColored(c_text, "%u%%", tel.cpu_load_permille / 10u);
                }
                if (cfg.show_cpu_mhz && tel.cpu_mhz > 0) {
                    ImGui::SameLine();
                    ImGui::TextColored(c_text, "%uMHz", tel.cpu_mhz);
                }
            }
            if (cfg.show_ram && state.last_frame.mem_used_bytes > 0) {
                sep();
                const float used_gb = static_cast<float>(state.last_frame.mem_used_bytes) / (1024.0f * 1024.0f * 1024.0f);
                ImGui::TextColored(c_ram, "RAM");
                ImGui::SameLine();
                ImGui::TextColored(c_text, "%.2fGB", used_gb);
            }
            if (cfg.show_battery && (tel.valid_mask & MANGOHUD_TEL_VALID_BATTERY) && tel.battery_permille != MANGOHUD_U16_NA) {
                sep();
                ImGui::TextColored(c_bat, "BAT");
                ImGui::SameLine();
                ImGui::TextColored(c_text, "%u%%", tel.battery_permille / 10u);
            }
        } else {
            // Vertical MangoHud layout
            if (cfg.show_gpu_stats && (tel.valid_mask & (MANGOHUD_TEL_VALID_CLOCKS | MANGOHUD_TEL_VALID_TEMPS | MANGOHUD_TEL_VALID_LOAD))) {
                ImGui::TextColored(c_gpu, "GPU");
                ImGui::SameLine(54.0f);
                char buf[64];
                int n = 0;
                if (tel.gpu_load_permille != MANGOHUD_U16_NA)
                    n += std::snprintf(buf + n, sizeof(buf) - n, "%3u%% ", tel.gpu_load_permille / 10u);
                if (cfg.show_gpu_temp && tel.soc_temp_mc != MANGOHUD_TEMP_NA)
                    n += std::snprintf(buf + n, sizeof(buf) - n, "%dC ", tel.soc_temp_mc / 1000);
                if (cfg.show_gpu_mhz && tel.gpu_mhz > 0)
                    n += std::snprintf(buf + n, sizeof(buf) - n, "%uMHz", tel.gpu_mhz);
                ImGui::TextColored(c_text, "%s", n > 0 ? buf : "--");
            }

            if (cfg.show_cpu_stats && (tel.valid_mask & (MANGOHUD_TEL_VALID_CLOCKS | MANGOHUD_TEL_VALID_TEMPS | MANGOHUD_TEL_VALID_LOAD))) {
                ImGui::TextColored(c_cpu, "CPU");
                ImGui::SameLine(54.0f);
                char buf[64];
                int n = 0;
                if (tel.cpu_load_permille != MANGOHUD_U16_NA)
                    n += std::snprintf(buf + n, sizeof(buf) - n, "%3u%% ", tel.cpu_load_permille / 10u);
                if (cfg.show_cpu_temp && tel.pcb_temp_mc != MANGOHUD_TEMP_NA)
                    n += std::snprintf(buf + n, sizeof(buf) - n, "%dC ", tel.pcb_temp_mc / 1000);
                if (cfg.show_cpu_mhz && tel.cpu_mhz > 0)
                    n += std::snprintf(buf + n, sizeof(buf) - n, "%uMHz", tel.cpu_mhz);
                ImGui::TextColored(c_text, "%s", n > 0 ? buf : "--");
            }

            if (cfg.show_ram && state.last_frame.mem_used_bytes > 0) {
                const float used_gb  = static_cast<float>(state.last_frame.mem_used_bytes) / (1024.0f * 1024.0f * 1024.0f);
                const float total_gb = static_cast<float>(state.last_frame.mem_total_bytes) / (1024.0f * 1024.0f * 1024.0f);
                ImGui::TextColored(c_ram, "RAM");
                ImGui::SameLine(54.0f);
                if (total_gb > 0.0f)
                    ImGui::TextColored(c_text, "%.2f / %.1f GB", used_gb, total_gb);
                else
                    ImGui::TextColored(c_text, "%.2f GB", used_gb);
            }

            if (cfg.show_fps) {
                ImGui::TextColored(c_gpu, "%s", cfg.show_api ? apiName(state.last_frame.api) : "FPS");
                ImGui::SameLine(54.0f);
                if (cfg.show_frametime)
                    ImGui::TextColored(c_text, "%.0f FPS  %.1f ms", stats.fps_avg, stats.frametime_avg_ms);
                else
                    ImGui::TextColored(c_text, "%.0f FPS", stats.fps_avg);

                if (cfg.show_percentiles && stats.total_frames >= 10) {
                    ImGui::TextColored(c_text, "1%%  %.0f   0.1%%  %.0f", stats.fps_1pct_low, stats.fps_01pct_low);
                }
            }

            if (cfg.show_frame_graph) {
                float graph[FrametimeTracker::kGraphSize];
                const size_t n = state.tracker.copyGraphMs(graph, FrametimeTracker::kGraphSize);
                ImGui::PushStyleColor(ImGuiCol_PlotLines, toImVec4(cfg.frametime_color));
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.08f, 0.08f, 0.08f, 0.65f));
                ImGui::PlotLines("##ft", graph, static_cast<int>(n), 0, nullptr, 0.0f, 50.0f, ImVec2(190.0f, 36.0f));
                ImGui::PopStyleColor(2);
            }

            if (cfg.show_resolution && state.last_frame.width > 0 && state.last_frame.height > 0) {
                ImGui::TextColored(c_text, "RES");
                ImGui::SameLine(54.0f);
                ImGui::TextColored(c_text, "%ux%u%s",
                    state.last_frame.width, state.last_frame.height,
                    state.last_frame.docked == 1 ? " (Dock)" :
                    state.last_frame.docked == 0 ? " (HH)" : "");
            }

            if (cfg.show_fan && (tel.valid_mask & MANGOHUD_TEL_VALID_FAN) && tel.fan_duty_permille != MANGOHUD_U16_NA) {
                ImGui::TextColored(c_text, "FAN");
                ImGui::SameLine(54.0f);
                ImGui::TextColored(c_text, "%u%%", tel.fan_duty_permille / 10u);
            }

            if (cfg.show_battery && (tel.valid_mask & MANGOHUD_TEL_VALID_BATTERY) && tel.battery_permille != MANGOHUD_U16_NA) {
                ImGui::TextColored(c_bat, "BAT");
                ImGui::SameLine(54.0f);
                if (cfg.show_battery_watt && tel.power_mw != MANGOHUD_TEMP_NA)
                    ImGui::TextColored(c_text, "%u%%  %.1fW", tel.battery_permille / 10u, static_cast<float>(tel.power_mw) * 0.001f);
                else
                    ImGui::TextColored(c_text, "%u%%%s", tel.battery_permille / 10u, tel.charging == 1 ? "+" : "");
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
}

} // namespace mangohud
