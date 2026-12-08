// SPDX-License-Identifier: MIT
// Native Switch 2 Game Tweaks module (/kaihen/modules/gametweaks.nso).
// Freestanding (-nostdlib) drop-in module using libinject ABI v3.
#include "gametweaks_state.hpp"

namespace gametweaks {

State g{};

namespace {

void onInit(const LibInjectApi* api, void*) {
    g.present_interval = -1;
    g.fps_cap          = 0u;
    api->sys.log("gametweaks", "Game Tweaks ready (ABI v%u)", (unsigned)api->abi_version);
}

void onUpdate(const LibInjectApi* api, float, void*) {
    if (g.cfg_loaded)
        return;
    OunceFrameInfo fi{};
    api->sys.get_frame_info(&fi);
    if (fi.program_id != 0)
        ensureTitleConfigLoaded(api, fi.program_id);
}

void onDrawEntry(const LibInjectApi* api, void*) {
    if (api->abi_version < 3u) {
        api->ui.text_colored(1.0f, 0.4f, 0.3f, 1.0f, "Requires libinject ABI v3+");
        return;
    }

    OunceFrameInfo fi{};
    api->sys.get_frame_info(&fi);
    if (fi.program_id != 0)
        ensureTitleConfigLoaded(api, fi.program_id);

    if (api->ui.begin_tab_bar("gametweaks_tabs")) {
        if (api->ui.begin_tab_item("FPS & Pacing")) {
            drawFpsTab(api, fi);
            api->ui.end_tab_item();
        }
        if (api->ui.begin_tab_item("Display Info")) {
            drawDisplayTab(api, fi);
            api->ui.end_tab_item();
        }
        if (api->ui.begin_tab_item("Patches / Cheats")) {
            drawPatchesTab(api, fi);
            api->ui.end_tab_item();
        }
        api->ui.end_tab_bar();
    }
}

} // namespace

} // namespace gametweaks

extern "C" __attribute__((visibility("hidden")))
void libinjectModMain(const LibInjectApi* api) {
    if (!api) return;
    LibInjectModuleDesc desc{};
    desc.struct_size   = sizeof(desc);
    desc.id            = "gametweaks";
    desc.title         = "Game Tweaks";
    desc.version       = "1.0.0";
    desc.author        = "libinject";
    desc.flags         = OUNCE_ENTRY_HAS_MENU;
    desc.sort_order    = 25;
    desc.on_init       = gametweaks::onInit;
    desc.on_update     = gametweaks::onUpdate;
    desc.on_draw_entry = gametweaks::onDrawEntry;
    api->register_entry(&desc);
}
