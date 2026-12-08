// SPDX-License-Identifier: MIT
#include "builtin_mods.hpp"
#include "overlay_host.hpp"
#if defined(__SWITCH2__)
#include "nvn_hud.hpp"
#include "../lib/kaihen/mangohud_client.h"
#include "../lib/kaihen/ovlloader_client.h"
#endif

#include <cstdio>
#include <cstring>

namespace ounce_overlay {

namespace {

// ============================================================================
// 0. Loaded Overlays / Modules Overview Tab (shows every active module!)
// ============================================================================

bool isBuiltinId(const char* id) {
    return std::strcmp(id, "modules_list") == 0 ||
           std::strcmp(id, "console") == 0 ||
           std::strcmp(id, "kaihen_plugins") == 0 ||
           std::strcmp(id, "module_inspector") == 0 ||
           std::strcmp(id, "overlay_settings") == 0;
}

void modulesListOnDrawEntry(const OunceOverlayApi* api, void*) {
    HostEntrySummary list[OUNCE_OVERLAY_MAX_ENTRIES];
    const int total = hostListEntries(list, static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES));

    int external_count = 0;
    for (int i = 0; i < total; ++i) {
        if (!isBuiltinId(list[i].id))
            ++external_count;
    }

    api->ui.text("Active Overlays: %d external  (%d total)", external_count, total);
    api->ui.text_disabled("Drop overlay .nso modules in sdmc:/kaihen/modules/");
    api->ui.separator();

    if (external_count == 0) {
        api->ui.text_colored(0.95f, 0.80f, 0.30f, 1.0f, "No external overlays loaded.");
        api->ui.text_disabled("Enable overlays (e.g. mangohud-overlay.nso) in libinject Manager.");
    } else {
        for (int i = 0; i < total; ++i) {
            const HostEntrySummary& e = list[i];
            if (isBuiltinId(e.id))
                continue;
            const bool has_hud  = (e.flags & OUNCE_ENTRY_HAS_HUD) != 0;
            const bool has_menu = (e.flags & OUNCE_ENTRY_HAS_MENU) != 0;
            api->ui.text_colored(0.28f, 0.85f, 0.56f, 1.0f, "%s", e.title);
            if (e.version[0]) {
                api->ui.same_line(0.0f, 6.0f);
                api->ui.text_disabled("v%s", e.version);
            }
            if (e.author[0]) {
                api->ui.same_line(0.0f, 6.0f);
                api->ui.text_disabled("by %s", e.author);
            }
            if (has_hud) {
                bool hud_on = e.hud_enabled;
                char chk[48];
                std::snprintf(chk, sizeof(chk), "HUD##hud_%d", e.slot);
                if (api->ui.checkbox(chk, &hud_on))
                    hostSetEntryHudEnabled(e.slot, hud_on);
                if (has_menu)
                    api->ui.same_line(0.0f, 10.0f);
            }
            if (has_menu) {
                char btn[48];
                std::snprintf(btn, sizeof(btn), "Open Tab##open_%d", e.slot);
                if (api->ui.small_button(btn))
                    hostSelectEntrySlot(e.slot);
            }
            api->ui.separator();
        }
    }

#if defined(__SWITCH2__)
    api->ui.spacing();
    api->ui.text_colored(0.45f, 0.78f, 1.0f, 1.0f, "Ultrahand Native (Switch 2 / libtesla-ounce)");
    api->ui.text_disabled("Hotkey: D-Right + ZR  |  Hosted in libinject-plugin.nso");
    if (!ovlloaderClientIsConnected()) {
        api->ui.text_colored(0.95f, 0.65f, 0.25f, 1.0f, "Status: libinject-plugin not connected");
        if (api->ui.button("Connect & Open Ultrahand", 0.0f, 0.0f)) {
            if (ovlloaderClientConnect() == 0) {
                uint32_t active = 0;
                ovlloaderClientSetVisible(1, &active);
                mangohud::nvnHudNotifyOverlayVisible(true);
                hostSetOverlayOpen(false);
            } else {
                api->sys.log("ultrahand", "Failed to connect to libinject-plugin.nso");
            }
        }
        api->ui.same_line(0.0f, 8.0f);
        if (api->ui.small_button("Restart Plugin")) {
            const uint32_t rrc = ovlloaderClientRestartPlugin();
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Restart libinject-plugin requested (rc=0x%x)", rrc);
            api->sys.log("ultrahand", msg);
        }
    } else {
        static OvlDisplayState s_cached_ovl_st{};
        static bool            s_cached_ovl_ok = false;
        static uint32_t        s_ovl_ui_poll   = 0;
        if ((s_ovl_ui_poll++ % 30u) == 0u) {
            OvlInputState in{};
            s_cached_ovl_ok = (ovlloaderClientGetState(&in, &s_cached_ovl_st) == 0);
            if (!s_cached_ovl_ok)
                ovlloaderClientDisconnect();
        }
        if (s_cached_ovl_ok) {
            api->ui.text("Status: Connected  |  State: %s  |  Frames: %u",
                         s_cached_ovl_st.active ? "Visible" : (s_cached_ovl_st.ovl_loaded ? "Ready (Hidden)" : "Idle"),
                         s_cached_ovl_st.frame_seq);
        } else {
            api->ui.text("Status: Connected (reconnecting...)");
        }

        if (api->ui.button("Open Ultrahand", 0.0f, 0.0f)) {
            uint32_t active = 0;
            ovlloaderClientSetVisible(1, &active);
            mangohud::nvnHudNotifyOverlayVisible(true);
            api->sys.log("ultrahand", "Opening native Switch 2 Ultrahand");
            hostSetOverlayOpen(false);
        }
        api->ui.same_line(0.0f, 8.0f);
        if (api->ui.small_button("Hide")) {
            uint32_t active = 0;
            ovlloaderClientSetVisible(0, &active);
            mangohud::nvnHudNotifyOverlayVisible(false);
        }
        api->ui.same_line(0.0f, 8.0f);
        if (api->ui.small_button("Restart Plugin")) {
            const uint32_t rrc = ovlloaderClientRestartPlugin();
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Restart libinject-plugin requested (rc=0x%x)", rrc);
            api->sys.log("ultrahand", msg);
        }
    }
#endif
}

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
// 4. Overlay Settings Tab (Layout, Hotkey Rebind, LayeredFS Auto-Inject)
// ============================================================================

#if defined(__SWITCH2__)
bool     g_lfs_loaded = false;
bool     g_lfs_available = false;
uint32_t g_lfs_mask = 0;
char     g_lfs_status[64] = "";

void refreshLayeredFsModules() {
    g_lfs_loaded = true;
    g_lfs_available = mangohudClientGetLayeredFsModules(&g_lfs_mask);
    if (!g_lfs_available)
        std::snprintf(g_lfs_status, sizeof(g_lfs_status), "Requires libinject-plugin.nso");
    else
        g_lfs_status[0] = '\0';
}

void overlaySettingsOnOpen(const OunceOverlayApi*, void*) {
    refreshLayeredFsModules();
}
#endif

void overlaySettingsOnDrawEntry(const OunceOverlayApi* api, void*) {
    api->ui.text("libinject API v%u  (%u / %u modules)",
                 api->abi_version, api->get_entry_count(), OUNCE_OVERLAY_MAX_ENTRIES);

    // Resizable ImGui window dimensions, crisp font/UI scale & mouse sensitivity.
    int cur_w = kHubW, cur_h = kHubH;
    hostGetHubSize(&cur_w, &cur_h);
    int cur_scale = hostGetUiScalePercent();
    int cur_mouse_sens = hostGetMouseSensPercent();

    api->ui.text("Window Size: %dx%d  (Scale %d%%)", cur_w, cur_h, cur_scale);
    if (api->ui.small_button("Small"))
        hostApplySizePreset(0);
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button("Medium"))
        hostApplySizePreset(1);
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button("Large"))
        hostApplySizePreset(2);
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button("XL"))
        hostApplySizePreset(3);

    bool size_changed = false;
    if (api->ui.slider_int("Width", &cur_w, kHubMinW, kHubMaxW))
        size_changed = true;
    if (api->ui.slider_int("Height", &cur_h, kHubMinH, kHubMaxH))
        size_changed = true;
    if (size_changed)
        hostSetHubSize(cur_w, cur_h);
    if (api->ui.slider_int("UI Scale (%)", &cur_scale, kUiScaleMin, kUiScaleMax))
        hostSetUiScalePercent(cur_scale);
    if (api->ui.slider_int("Mouse Sensitivity (%)", &cur_mouse_sens, kMouseSensMin, kMouseSensMax))
        hostSetMouseSensPercent(cur_mouse_sens);

    static constexpr const char* kFlipModes[] = {"Auto (NVN Origin)", "Normal", "Flipped"};
    int flip_idx = static_cast<int>(hostGetFlipYMode());
    if (api->ui.combo("Vertical Flip", &flip_idx, kFlipModes, 3)) {
        hostSetFlipYMode(flip_idx == 1 ? FlipYMode::Normal :
                         flip_idx == 2 ? FlipYMode::Flipped : FlipYMode::Auto);
    }
    api->ui.separator();

    // Configurable hotkey combo + presets + live recorder.
    char combo_str[48];
    hostFormatCombo(hostGetToggleCombo(), combo_str, sizeof(combo_str));
    api->ui.text("Open/Close Hotkey: %s", combo_str);
    if (hostIsRebindingCombo()) {
        api->ui.text_colored(0.95f, 0.80f, 0.25f, 1.0f, "Hold 2+ buttons, then release...");
    } else {
        if (api->ui.small_button("Rebind..."))
            hostStartComboRebind();
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("L+DDOWN+RS"))
            hostSetToggleCombo(OUNCE_BTN_L | OUNCE_BTN_DOWN | OUNCE_BTN_RSTICK);
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("L+R+DDOWN"))
            hostSetToggleCombo(OUNCE_BTN_L | OUNCE_BTN_R | OUNCE_BTN_DOWN);
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("+ & -"))
            hostSetToggleCombo(OUNCE_BTN_PLUS | OUNCE_BTN_MINUS);
    }

#if defined(__SWITCH2__)
    api->ui.separator();
    if (api->ui.collapsing_header("LayeredFS Auto-Inject (kaihen.ini)", true)) {
        if (!g_lfs_loaded)
            refreshLayeredFsModules();
        if (!g_lfs_available) {
            api->ui.text_disabled("%s", g_lfs_status);
        } else {
            bool mod_libinject = (g_lfs_mask & MANGOHUD_LFS_MOD_LIBINJECT) != 0;
            bool mod_dropin    = (g_lfs_mask & MANGOHUD_LFS_MOD_DROPIN) != 0;
            bool mod_attach    = (g_lfs_mask & MANGOHUD_LFS_MOD_ATTACH) != 0;
            bool changed = false;
            if (api->ui.checkbox("Auto-inject libinject (all 64-bit games)", &mod_libinject))
                changed = true;
            if (api->ui.checkbox("Auto-inject /kaihen/modules/*.nso", &mod_dropin))
                changed = true;
            if (api->ui.checkbox("kaiHEN attach module (Switch 2)", &mod_attach))
                changed = true;
            if (changed) {
                uint32_t next = 0;
                if (mod_attach)    next |= MANGOHUD_LFS_MOD_ATTACH;
                if (mod_libinject) next |= MANGOHUD_LFS_MOD_LIBINJECT;
                if (mod_dropin)    next |= MANGOHUD_LFS_MOD_DROPIN;
                if (mangohudClientSetLayeredFsModules(next)) {
                    g_lfs_mask = next;
                    std::snprintf(g_lfs_status, sizeof(g_lfs_status), "Saved kaihen.ini (reboot to apply)");
                } else {
                    std::snprintf(g_lfs_status, sizeof(g_lfs_status), "Failed to write kaihen.ini");
                }
            }
            if (g_lfs_status[0])
                api->ui.text_disabled("%s", g_lfs_status);
            else
                api->ui.text_disabled("Applies on next HEN boot; overrides go in [game.<id>].");
        }
    }
#endif

    api->ui.separator();
    api->ui.text_disabled("Drop-in exlaunch mods: /kaihen/modules/*.nso");
    api->ui.text_disabled("SDK headers: include/libinject.h & libinject.hpp");
    api->ui.spacing();
    if (api->ui.button("Close Overlay", -1.0f, 0.0f))
        api->set_overlay_open(false);
}

} // namespace

void registerBuiltinEntries(const OunceOverlayApi* api, bool include_kaihen_plugins) {
    if (!api) return;

    // Built-in runtime tabs only — MangoHud and other overlays load separately
    // from /kaihen/modules/*.nso so libinject works completely without MangoHud.
    {
        OunceOverlayEntryDesc d{};
        d.struct_size   = sizeof(d);
        d.id            = "modules_list";
        d.title         = "Overlays";
        d.version       = "1.0";
        d.author        = "libinject";
        d.flags         = OUNCE_ENTRY_HAS_MENU;
        d.sort_order    = 5;
        d.on_draw_entry = modulesListOnDrawEntry;
        api->register_entry(&d);
    }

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
#if defined(__SWITCH2__)
        d.on_overlay_open = overlaySettingsOnOpen;
#endif
        d.on_draw_entry = overlaySettingsOnDrawEntry;
        api->register_entry(&d);
    }
}

} // namespace ounce_overlay
