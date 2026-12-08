// SPDX-License-Identifier: MIT
// Minimal ABI v3 example showing how any standalone /kaihen/modules/*.nso or
// sibling exlaunch-ounce subsdk adds its own ImGui tab, persistent config,
// live Console logging, HUD badge, symbol lookup, and ABI v3 display/FPS
// controls using ONLY include/libinject.h — no kaiHEN plugin boilerplate needed!
#include "../../include/libinject.h"

#include <stdio.h>

typedef struct SampleModState {
    bool      god_mode;
    bool      show_badge;
    float     game_speed;
    int       clicks;
    uintptr_t nvn_sym;
} SampleModState;

static SampleModState g_state = { false, false, 1.0f, 0, 0 };

static void sampleOnInit(const LibInjectApi* api, void* user_data) {
    SampleModState* st = (SampleModState*)user_data;
    api->cfg.get_bool ("sample_mod", "god_mode",   false, &st->god_mode);
    api->cfg.get_bool ("sample_mod", "show_badge", false, &st->show_badge);
    api->cfg.get_float("sample_mod", "game_speed", 1.0f,  &st->game_speed);
    if (api->hook.resolve_symbol)
        st->nvn_sym = api->hook.resolve_symbol("nvnBootstrapLoader");
    api->sys.log("sample_mod", "Loaded ABI v%u (speed=%.2fx)",
                 (unsigned)api->abi_version, st->game_speed);
}

static void sampleOnDrawEntry(const LibInjectApi* api, void* user_data) {
    SampleModState* st = (SampleModState*)user_data;
    api->ui.text("External libinject ABI v%u module", (unsigned)api->abi_version);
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
    api->ui.text_disabled("Total clicks: %d  |  nvnBootstrapLoader: 0x%lx",
                          st->clicks, (unsigned long)st->nvn_sym);

    if (api->abi_version >= 3u && api->ctrl.get_fps_cap) {
        api->ui.separator();
        const uint32_t cap = api->ctrl.get_fps_cap();
        const int32_t  iv  = api->ctrl.get_present_interval ? api->ctrl.get_present_interval() : -1;
        api->ui.text_disabled("ABI v3 Ctrl: FPS Cap=%u  PresentInterval=%d",
                              (unsigned)cap, (int)iv);
    }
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
    if (!api || api->abi_version < OUNCE_OVERLAY_ABI_MIN_VERSION)
        return;

    LibInjectModuleDesc desc = {0};
    desc.struct_size   = sizeof(desc);
    desc.id            = "sample_mod";
    desc.title         = "Sample Mod";
    desc.version       = "0.3";
    desc.author        = "Community";
    desc.flags         = OUNCE_ENTRY_HAS_MENU | OUNCE_ENTRY_HAS_HUD;
    desc.sort_order    = 50;
    desc.user_data     = &g_state;
    desc.on_init       = sampleOnInit;
    desc.on_draw_entry = sampleOnDrawEntry;
    desc.on_draw_hud   = sampleOnDrawHud;
    api->register_entry(&desc);
}
