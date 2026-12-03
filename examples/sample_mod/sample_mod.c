// SPDX-License-Identifier: MIT
// Minimal example showing how any sibling exlaunch-ounce subsdk or NRO module
// adds its own ImGui tab, persistent config, live Console logging, and optional
// always-on HUD display using ONLY include/libinject.h — no kaiHEN plugin needed!
#include "../../include/libinject.h"

#include <stdio.h>

typedef struct SampleModState {
    bool  god_mode;
    bool  show_badge;
    float game_speed;
    int   clicks;
} SampleModState;

static SampleModState g_state = { false, false, 1.0f, 0 };

static void sampleOnInit(const LibInjectApi* api, void* user_data) {
    SampleModState* st = (SampleModState*)user_data;
    api->cfg.get_bool ("sample_mod", "god_mode",   false, &st->god_mode);
    api->cfg.get_bool ("sample_mod", "show_badge", false, &st->show_badge);
    api->cfg.get_float("sample_mod", "game_speed", 1.0f,  &st->game_speed);
    api->sys.log("sample_mod", "Loaded (speed=%.2fx)", st->game_speed);
}

static void sampleOnDrawEntry(const LibInjectApi* api, void* user_data) {
    SampleModState* st = (SampleModState*)user_data;
    api->ui.text("External libinject module (no kaiHEN plugin required!)");
    api->ui.separator();

    bool dirty = false;
    if (api->ui.checkbox("Example Toggle", &st->god_mode)) dirty = true;
    if (api->ui.checkbox("Show On-Screen Badge", &st->show_badge)) dirty = true;
    if (api->ui.slider_float("Speed Scale", &st->game_speed, 0.25f, 4.0f, "%.2fx")) dirty = true;

    if (dirty) {
        api->cfg.set_bool ("sample_mod", "god_mode",   st->god_mode);
        api->cfg.set_bool ("sample_mod", "show_badge", st->show_badge);
        api->cfg.set_float("sample_mod", "game_speed", st->game_speed);
    }

    if (api->ui.button("Trigger Action", -1.0f, 0.0f)) {
        st->clicks++;
        api->sys.log("sample_mod", "Action triggered (%d)", st->clicks);
    }
    api->ui.text_disabled("Total clicks: %d", st->clicks);
}

static void sampleOnDrawHud(const LibInjectApi* api, void* user_data) {
    SampleModState* st = (SampleModState*)user_data;
    if (!st->show_badge)
        return;
    if (!api->hud.begin_panel(220, 44, OUNCE_HUD_TOP_RIGHT, 0x081018u))
        return;
    char buf[48];
    snprintf(buf, sizeof(buf), "SAMPLE %.2fx #%d", st->game_speed, st->clicks);
    api->hud.draw_text(12, 10, buf, 0x44E590u, false);
}

void ounceOverlayModMain(const LibInjectApi* api) {
    if (!api || api->abi_version != LIBINJECT_ABI_VERSION)
        return;

    LibInjectModuleDesc desc = {0};
    desc.struct_size   = sizeof(desc);
    desc.id            = "sample_mod";
    desc.title         = "Sample Mod";
    desc.version       = "0.2";
    desc.author        = "Community";
    desc.flags         = OUNCE_ENTRY_HAS_MENU | OUNCE_ENTRY_HAS_HUD;
    desc.sort_order    = 50;
    desc.user_data     = &g_state;
    desc.on_init       = sampleOnInit;
    desc.on_draw_entry = sampleOnDrawEntry;
    desc.on_draw_hud   = sampleOnDrawHud;
    api->register_entry(&desc);
}
