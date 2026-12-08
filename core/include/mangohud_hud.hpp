// SPDX-License-Identifier: MIT
// Dear ImGui MangoHud overlay layout & rendering.
#pragma once

#include "../../common/libinject_ipc.h"
#include "mangohud_config.hpp"
#include "mangohud_stats.hpp"

namespace mangohud {

struct HudState {
    Config            config{};
    FrametimeTracker  tracker{};
    MangoHudFrameSample last_frame{};
    MangoHudTelemetry telemetry{};
    bool              has_frame = false;
};

/// Draws the MangoHud Dear ImGui window for the current frame.
/// Caller must have called ImGui::NewFrame() prior to this and ImGui::Render() after.
void renderHud(const HudState& state, float display_w, float display_h);

/// Human-readable short name for MangoHudApi.
const char* apiName(uint8_t api);

} // namespace mangohud
