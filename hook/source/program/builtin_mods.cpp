// SPDX-License-Identifier: MIT
#include "builtin_mods.hpp"
#include "../modules/mangohud_mod.hpp"
#if defined(__SWITCH2__)
#include "../lib/kaihen/mangohud_client.h"
#endif

#include <cstdio>
#include <cstring>

namespace ounce_overlay {

namespace {

// ============================================================================
// 1. In-Game Console / Log Viewer (CET-style, works with zero kaiHEN plugin!)
// ============================================================================

void consoleOnDrawEntry(const OunceOverlayApi* api, void*) {
    const uint32_t total = api->sys.get_log_count();
    if (api->ui.small_button("Clear Logs"))
        api->sys.clear_logs();
    api->ui.same_line(0.0f, 10.0f);
    api->ui.text_disabled("%u log line(s)", total);
    api->ui.separator();

    if (total == 0) {
        api->ui.text_disabled("No logs yet. Modules call api->sys.log(tag, fmt, ...).");
        return;
    }

    // Show the most recent 14 lines (newest at bottom, like CyberEngineTweaks).
    constexpr uint32_t kMaxVisible = 14;
    const uint32_t start = total > kMaxVisible ? (total - kMaxVisible) : 0u;
    char line[160];
    for (uint32_t i = start; i < total; ++i) {
        if (api->sys.get_log_line(i, line, sizeof(line)))
            api->ui.text("%s", line);
    }
}

// ============================================================================
// 2. kaiHEN Plugins Auto-Bridge Tab (optional; works if resident plugins exist)
// ============================================================================

#if defined(__SWITCH2__)
OunceBridgedPlugin g_bridged[OUNCE_MAX_BRIDGED_PLUGINS]{};
int                g_bridged_count = 0;
char               g_bridged_status[80] = "Press Refresh to scan plugins";

void refreshBridgedPlugins() {
    g_bridged_count = mangohudClientListKaihenPlugins(g_bridged, OUNCE_MAX_BRIDGED_PLUGINS);
    std::snprintf(g_bridged_status, sizeof(g_bridged_status),
                  "Loaded %d kaiHEN plugin(s)", g_bridged_count);
}

void pluginsOnOpen(const OunceOverlayApi*, void*) {
    if (g_bridged_count == 0)
        refreshBridgedPlugins();
}

void pluginsOnDrawEntry(const OunceOverlayApi* api, void*) {
    if (api->ui.small_button("Refresh Plugins"))
        refreshBridgedPlugins();
    api->ui.same_line(0.0f, 10.0f);
    api->ui.text_disabled("%s", g_bridged_status);
    api->ui.separator();

    if (g_bridged_count == 0) {
        api->ui.text_disabled("No kaiHEN plugins with settings found.");
        return;
    }

    for (int p = 0; p < g_bridged_count; ++p) {
        OunceBridgedPlugin& plug = g_bridged[p];
        char hdr[96];
        std::snprintf(hdr, sizeof(hdr), "%.48s (%d)##plug_%d", plug.name, plug.option_count, p);
        if (!api->ui.collapsing_header(hdr, p == 0))
            continue;
        for (int o = 0; o < plug.option_count; ++o) {
            OunceBridgedOption& opt = plug.options[o];
            char lbl[80];
            std::snprintf(lbl, sizeof(lbl), "%.32s##p%d_o%d", opt.label, p, o);
            if (opt.type == 0) {
                bool val = (opt.value != 0);
                if (api->ui.checkbox(lbl, &val)) {
                    const uint8_t nv = val ? 1u : 0u;
                    if (mangohudClientSetKaihenPluginSetting(plug.reg_name, opt.key, nv)) {
                        opt.value = nv;
                        std::snprintf(g_bridged_status, sizeof(g_bridged_status),
                                      "%s.%s = %u", plug.reg_name, opt.key, static_cast<unsigned>(nv));
                    } else {
                        std::snprintf(g_bridged_status, sizeof(g_bridged_status),
                                      "Failed to set %s.%s", plug.reg_name, opt.key);
                    }
                }
            } else {
                int iv = static_cast<int>(opt.value);
                if (api->ui.slider_int(lbl, &iv, static_cast<int>(opt.min_val), static_cast<int>(opt.max_val))) {
                    const uint8_t nv = static_cast<uint8_t>(iv);
                    if (mangohudClientSetKaihenPluginSetting(plug.reg_name, opt.key, nv))
                        opt.value = nv;
                }
            }
        }
    }
}
#endif

// ============================================================================
// 3. Module & Runtime Inspector Tab
// ============================================================================

void inspectorOnDrawEntry(const OunceOverlayApi* api, void*) {
    OunceFrameInfo fi{};
    OunceTelemetry tel{};
    api->sys.get_frame_info(&fi);
    api->sys.get_telemetry(&tel);

    const char* api_name = fi.graphics_api == 1 ? "NVN1" :
                           fi.graphics_api == 2 ? "NVN2" :
                           fi.graphics_api == 3 ? "Vulkan" : "Unknown";

    api->ui.text("Program ID: %016llX", static_cast<unsigned long long>(fi.program_id));
    api->ui.text("Swapchain:  %ux%u  (%s  fmt=0x%X)",
                 fi.swapchain_width, fi.swapchain_height, api_name, fi.swapchain_format);
    api->ui.text("Framerate:  %.1f FPS  (%.1f ms, 1%%: %.1f)",
                 fi.fps_avg, fi.frametime_avg_ms, fi.fps_1pct_low);

    if (fi.mem_total_bytes > 0) {
        const float used_gb = static_cast<float>(fi.mem_used_bytes) / (1024.0f * 1024.0f * 1024.0f);
        const float tot_gb  = static_cast<float>(fi.mem_total_bytes) / (1024.0f * 1024.0f * 1024.0f);
        char ram_txt[48];
        std::snprintf(ram_txt, sizeof(ram_txt), "RAM %.2f / %.2f GB", used_gb, tot_gb);
        api->ui.progress_bar(used_gb / tot_gb, -1.0f, 0.0f, ram_txt);
    }

    api->ui.separator();
    const uint32_t mod_n = api->sys.get_module_count();
    api->ui.text_disabled("Loaded MOD0 Modules (%u):", mod_n);
    for (uint32_t i = 0; i < mod_n && i < 16u; ++i) {
        uintptr_t base = 0;
        uint32_t nsyms = 0;
        bool has_hash = false;
        if (api->sys.get_module_info(i, &base, &nsyms, &has_hash)) {
            api->ui.text("  m%u  0x%012llX  syms=%u  %s",
                         i, static_cast<unsigned long long>(base),
                         nsyms, has_hash ? "DT_HASH" : "GNU_HASH");
        }
    }
}

// ============================================================================
// 4. Overlay Settings Tab
// ============================================================================

void overlaySettingsOnDrawEntry(const OunceOverlayApi* api, void*) {
    api->ui.text("libinject API v%u", api->abi_version);
    api->ui.text("Registered Modules: %u / %u",
                 api->get_entry_count(), OUNCE_OVERLAY_MAX_ENTRIES);
    api->ui.separator();
    api->ui.text_disabled("Controls:");
    api->ui.text("  + and - together : Open / Close Hub");
    api->ui.text("  ZL / ZR          : Switch Module Tab");
    api->ui.text("  D-Pad + A        : Navigate & Toggle");
    api->ui.text("  B                : Close Hub");
    api->ui.separator();
    api->ui.text_disabled("External modules attach without a kaiHEN plugin via:");
    api->ui.text("  libinjectGetApi(%u)", LIBINJECT_ABI_VERSION);
    api->ui.spacing();
    if (api->ui.button("Close Overlay", -1.0f, 0.0f))
        api->set_overlay_open(false);
}

} // namespace

void registerBuiltinEntries(const OunceOverlayApi* api, bool include_kaihen_plugins) {
    if (!api) return;

    // Register MangoHud purely as an example module using the public C ABI.
    libinjectRegisterMangoHudModule(api);

    {
        OunceOverlayEntryDesc d{};
        d.struct_size   = sizeof(d);
        d.id            = "console";
        d.title         = "Console";
        d.version       = "1.0";
        d.author        = "libinject";
        d.flags         = OUNCE_ENTRY_HAS_MENU;
        d.sort_order    = 15;
        d.on_draw_entry = consoleOnDrawEntry;
        api->register_entry(&d);
    }

#if defined(__SWITCH2__)
    if (include_kaihen_plugins) {
        OunceOverlayEntryDesc d{};
        d.struct_size     = sizeof(d);
        d.id              = "kaihen_plugins";
        d.title           = "kaiHEN Plugins";
        d.version         = "1.0";
        d.author          = "kaiHEN";
        d.flags           = OUNCE_ENTRY_HAS_MENU;
        d.sort_order      = 20;
        d.on_overlay_open = pluginsOnOpen;
        d.on_draw_entry   = pluginsOnDrawEntry;
        api->register_entry(&d);
    }
#else
    (void)include_kaihen_plugins;
#endif

    {
        OunceOverlayEntryDesc d{};
        d.struct_size   = sizeof(d);
        d.id            = "module_inspector";
        d.title         = "Inspector";
        d.version       = "1.0";
        d.author        = "libinject";
        d.flags         = OUNCE_ENTRY_HAS_MENU;
        d.sort_order    = 30;
        d.on_draw_entry = inspectorOnDrawEntry;
        api->register_entry(&d);
    }

    {
        OunceOverlayEntryDesc d{};
        d.struct_size   = sizeof(d);
        d.id            = "overlay_settings";
        d.title         = "Overlay";
        d.version       = "1.0";
        d.author        = "libinject";
        d.flags         = OUNCE_ENTRY_HAS_MENU;
        d.sort_order    = 100;
        d.on_draw_entry = overlaySettingsOnDrawEntry;
        api->register_entry(&d);
    }
}

} // namespace ounce_overlay
