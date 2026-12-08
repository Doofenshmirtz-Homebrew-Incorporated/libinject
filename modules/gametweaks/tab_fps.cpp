// SPDX-License-Identifier: MIT
#include "gametweaks_state.hpp"

namespace gametweaks {

namespace {

constexpr const char* kIntervalLabels[] = {
    "Game Default",
    "Uncapped (0)",
    "60 Hz (1)",
    "30 Hz (2)",
};

constexpr uint32_t kFpsPresets[] = { 0u, 30u, 40u, 45u, 60u };
constexpr const char* kFpsLabels[] = { "Off", "30", "40", "45", "60" };

void applyAndSaveInterval(const LibInjectApi* api, int interval) {
    g.present_interval = interval;
    if (api->ctrl.set_present_interval)
        api->ctrl.set_present_interval(interval);
    if (g.cfg_mod_id[0])
        api->cfg.set_int(g.cfg_mod_id, "present_interval", interval);
}

void applyAndSaveFpsCap(const LibInjectApi* api, uint32_t fps) {
    g.fps_cap = fps;
    if (api->ctrl.set_fps_cap)
        api->ctrl.set_fps_cap(fps);
    if (g.cfg_mod_id[0])
        api->cfg.set_int(g.cfg_mod_id, "fps_cap", static_cast<int32_t>(fps));
}

} // namespace

void ensureTitleConfigLoaded(const LibInjectApi* api, uint64_t tid) {
    if (tid == 0 || (g.cfg_loaded && g.program_id == tid))
        return;

    g.program_id = tid;
    snprintf(g.cfg_mod_id, sizeof(g.cfg_mod_id), "gt_%016llx",
             static_cast<unsigned long long>(tid));

    int32_t saved_interval = -1;
    int32_t saved_cap      = 0;
    api->cfg.get_int(g.cfg_mod_id, "present_interval", -1, &saved_interval);
    api->cfg.get_int(g.cfg_mod_id, "fps_cap", 0, &saved_cap);
    if (saved_interval < -1 || saved_interval > 2) saved_interval = -1;
    if (saved_cap < 0 || saved_cap > 240)          saved_cap = 0;

    g.present_interval = saved_interval;
    g.fps_cap          = static_cast<uint32_t>(saved_cap);
    if (api->ctrl.set_present_interval && saved_interval >= 0)
        api->ctrl.set_present_interval(saved_interval);
    if (api->ctrl.set_fps_cap && saved_cap > 0)
        api->ctrl.set_fps_cap(static_cast<uint32_t>(saved_cap));

    g.cfg_loaded = true;
}

void drawFpsTab(const LibInjectApi* api, const OunceFrameInfo& fi) {
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Live Frame Pacing");
    api->ui.separator();

    api->ui.text("FPS: %.1f   1%% Low: %.1f", fi.fps_avg, fi.fps_1pct_low);
    api->ui.text("Frametime: %.2f ms  (min %.2f / max %.2f)",
                 fi.frametime_avg_ms, fi.frametime_min_ms, fi.frametime_max_ms);

    const int n = api->sys.copy_frametime_history(g.ft_history, 120);
    if (n > 1) {
        api->ui.plot_lines("Frametime (ms)", g.ft_history, n, 0.0f, 50.0f, 0.0f, 64.0f);
    }

    api->ui.spacing();
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "NVN Present Interval (VSync)");
    api->ui.separator();

    int combo_idx = g.present_interval + 1; // -1 -> 0, 0 -> 1, 1 -> 2, 2 -> 3
    if (combo_idx < 0 || combo_idx > 3) combo_idx = 0;
    if (api->ui.combo("Present Interval", &combo_idx, kIntervalLabels, 4)) {
        applyAndSaveInterval(api, combo_idx - 1);
    }

    api->ui.spacing();
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Software FPS Cap (Frame Pacer)");
    api->ui.separator();

    int cap_val = static_cast<int>(g.fps_cap);
    if (api->ui.slider_int("FPS Cap (0=Off)", &cap_val, 0, 120)) {
        applyAndSaveFpsCap(api, static_cast<uint32_t>(cap_val));
    }

    api->ui.text("Quick:");
    for (int i = 0; i < 5; ++i) {
        api->ui.same_line(0.0f, 6.0f);
        char lbl[24];
        snprintf(lbl, sizeof(lbl), "%s##fps%d", kFpsLabels[i], i);
        if (api->ui.small_button(lbl)) {
            applyAndSaveFpsCap(api, kFpsPresets[i]);
        }
    }

    api->ui.spacing();
    if (g.cfg_mod_id[0])
        api->ui.text_disabled("Saved per-title: %s.ini", g.cfg_mod_id);
    else
        api->ui.text_disabled("Waiting for game Title ID...");
}

} // namespace gametweaks
