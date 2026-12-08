// SPDX-License-Identifier: MIT
// Native Switch 2 System Control Center module (/kaihen/modules/sysctrl.nso).
// Freestanding (-nostdlib) drop-in module using libinject ABI v3.
#include "sysctrl_state.hpp"

namespace sysctrl {

State g{};

namespace {

void onInit(const LibInjectApi* api, void*) {
    g.power_confirm_action = -1;
    g.brightness           = 0.5f;
    scCopy(g.cur_dir, sizeof(g.cur_dir), "/kaihen/logs");
    api->sys.log("sysctrl", "System Control Center ready (ABI v%u)", (unsigned)api->abi_version);
}

void onOverlayOpen(const LibInjectApi*, void*) {
    g.brightness_loaded    = false;
    g.lfs_loaded           = false;
    g.power_confirm_action = -1;
}

void onDrawEntry(const LibInjectApi* api, void*) {
    if (api->abi_version < 3u) {
        api->ui.text_colored(1.0f, 0.4f, 0.3f, 1.0f, "Requires libinject ABI v3+");
        return;
    }

    if (api->ui.begin_tab_bar("sysctrl_tabs")) {
        if (api->ui.begin_tab_item("Clocks & Thermals")) {
            drawClocksTab(api);
            api->ui.end_tab_item();
        }
        if (api->ui.begin_tab_item("System & Services")) {
            drawSystemTab(api);
            api->ui.end_tab_item();
        }
        if (api->ui.begin_tab_item("SD Logs & Files")) {
            drawSdLogsTab(api);
            api->ui.end_tab_item();
        }
        api->ui.end_tab_bar();
    }
}

} // namespace

} // namespace sysctrl

extern "C" __attribute__((visibility("hidden")))
void libinjectModMain(const LibInjectApi* api) {
    if (!api) return;
    LibInjectModuleDesc desc{};
    desc.struct_size     = sizeof(desc);
    desc.id              = "sysctrl";
    desc.title           = "System Control";
    desc.version         = "1.0.0";
    desc.author          = "libinject";
    desc.flags           = OUNCE_ENTRY_HAS_MENU;
    desc.sort_order      = 20;
    desc.on_init         = sysctrl::onInit;
    desc.on_overlay_open = sysctrl::onOverlayOpen;
    desc.on_draw_entry   = sysctrl::onDrawEntry;
    api->register_entry(&desc);
}
