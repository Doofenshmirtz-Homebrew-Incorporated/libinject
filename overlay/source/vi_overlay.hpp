// SPDX-License-Identifier: MIT
// Lightweight system-wide vi overlay layer renderer for mangohud.nso.
// Draws a crisp translucent MangoHud HUD (FPS, 1% low, frametime graph,
// clocks, temps, RAM, battery) into a 320x128 RGBA8888 Framebuffer on top
// of running games without touching nvdrv/GPU state.
#pragma once

#include "../../common/mangohud_ipc.h"
#include "../../core/include/mangohud_stats.hpp"
#include "vi2_global_overlay.hpp"
#include <switch.h>

namespace mangohud {

class ViOverlay {
public:
    static constexpr uint32_t kWidth  = 320;
    static constexpr uint32_t kHeight = 136;

    using LogFn = void (*)(void* user, const char* line);

    void setLogger(LogFn fn, void* user) { m_log_fn = fn; m_log_user = user; }

    /// Opens a top-level vi layer (tries Manager -> System -> Application).
    /// On Switch 2 background plugins (AppletType_None), runs the non-destructive
    /// VI2 global-overlay probe and logs its results instead of deadlocking.
    /// Returns 0 on success or the last failing Result.
    Result initialize(int* out_service_tier);
    void shutdown();

    bool isReady() const { return m_ready; }
    bool isUsingVi2Global() const { return m_use_vi2_global; }
    void setGlobalRouteEnabled(bool enable) {
        if (m_use_vi2_global) m_vi2_global.setRouteEnabled(enable);
    }
    bool isGlobalRouteEnabled() const {
        return m_use_vi2_global && m_vi2_global.isRouteEnabled();
    }
    void setVisible(bool visible) { m_visible = visible; }
    bool isVisible() const { return m_visible; }

    /// Renders one frame of the MangoHud overlay onto the vi layer.
    void draw(const FrameStats& stats, const float* graph_ms, size_t graph_count,
              const MangoHudFrameSample& frame, const MangoHudTelemetry& tel,
              bool has_game_frames);

private:
    bool        m_ready = false;
    bool        m_visible = true;
    bool        m_vi_inited = false;
    bool        m_display_open = false;
    bool        m_layer_open = false;
    bool        m_win_open = false;
    bool        m_fb_open = false;

    LogFn       m_log_fn = nullptr;
    void*       m_log_user = nullptr;

    Vi2GlobalOverlay m_vi2_global{};
    bool             m_use_vi2_global = false;

    ViDisplay   m_display{};
    ViLayer     m_layer{};
    NWindow     m_win{};
    Framebuffer m_fb{};
};

} // namespace mangohud
