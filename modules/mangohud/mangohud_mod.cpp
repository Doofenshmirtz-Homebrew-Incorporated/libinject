// SPDX-License-Identifier: MIT
// Example libinject module: MangoHud performance overlay & settings tab.
// Demonstrates how ANY module uses ONLY include/libinject.h to provide:
//   - an interactive ImGui tab in the Base Hub
//   - standalone / persisted configuration via api->cfg
//   - in-game Console logging via api->sys.log
//   - an always-on corner HUD over the game via api->hud
#include "mangohud_mod.hpp"

#include <cstdio>

namespace {

// Telemetry validity & sentinel constants (matches common/libinject_ipc.h).
constexpr uint8_t  kTelValidClocks  = 1u << 0;
constexpr uint8_t  kTelValidTemps   = 1u << 1;
constexpr uint8_t  kTelValidFan     = 1u << 2;
constexpr uint8_t  kTelValidBattery = 1u << 3;
constexpr uint8_t  kTelValidLoad    = 1u << 4;
constexpr int32_t  kTempNa          = static_cast<int32_t>(0x80000000u);
constexpr uint16_t kU16Na           = 0xFFFFu;

// Exact 1:1 flightlessmango/MangoHud default color palette (0xRRGGBB).
constexpr uint32_t kColBg      = 0x020202u;
constexpr uint32_t kColGraphBg = 0x181818u;
constexpr uint32_t kColGpu     = 0x2E9762u;
constexpr uint32_t kColCpu     = 0x2E97CBu;
constexpr uint32_t kColRam     = 0xC26693u;
constexpr uint32_t kColApi     = 0xEB5B5Bu;
constexpr uint32_t kColBat     = 0xFF9078u;
constexpr uint32_t kColText    = 0xFFFFFFu;
constexpr uint32_t kColMuted   = 0xC3C3C3u;
constexpr uint32_t kColGraphLn = 0x00FF00u;

struct MangoHudState {
    bool visible      = true;
    int  preset       = 3; // 0=FPS Only, 1=Minimal, 2=Standard, 3=Full
    int  position     = OUNCE_HUD_TOP_LEFT;
    bool show_gpu     = true;
    bool show_cpu     = true;
    bool show_ram     = true;
    bool show_low1    = true;
    bool show_graph   = true;
    bool show_bat_fan = true;
    bool show_res     = true;
};

MangoHudState g_mh{};

void saveConfig(const LibInjectApi* api) {
    if (!api) return;
    api->cfg.set_bool("mangohud", "visible",      g_mh.visible);
    api->cfg.set_int ("mangohud", "preset",       g_mh.preset);
    api->cfg.set_int ("mangohud", "position",     g_mh.position);
    api->cfg.set_bool("mangohud", "show_gpu",     g_mh.show_gpu);
    api->cfg.set_bool("mangohud", "show_cpu",     g_mh.show_cpu);
    api->cfg.set_bool("mangohud", "show_ram",     g_mh.show_ram);
    api->cfg.set_bool("mangohud", "show_low1",    g_mh.show_low1);
    api->cfg.set_bool("mangohud", "show_graph",   g_mh.show_graph);
    api->cfg.set_bool("mangohud", "show_bat_fan", g_mh.show_bat_fan);
    api->cfg.set_bool("mangohud", "show_res",     g_mh.show_res);
}

void applyPreset(int preset) {
    g_mh.preset = (preset + 4) % 4;
    switch (g_mh.preset) {
    case 0: // FPS Only
        g_mh.show_gpu = false; g_mh.show_cpu = false; g_mh.show_ram = false;
        g_mh.show_low1 = false; g_mh.show_graph = false;
        g_mh.show_bat_fan = false; g_mh.show_res = false;
        break;
    case 1: // Minimal
        g_mh.show_gpu = true; g_mh.show_cpu = true; g_mh.show_ram = false;
        g_mh.show_low1 = false; g_mh.show_graph = false;
        g_mh.show_bat_fan = false; g_mh.show_res = false;
        break;
    case 2: // Standard
        g_mh.show_gpu = true; g_mh.show_cpu = true; g_mh.show_ram = true;
        g_mh.show_low1 = true; g_mh.show_graph = false;
        g_mh.show_bat_fan = true; g_mh.show_res = true;
        break;
    case 3: // Full
    default:
        g_mh.show_gpu = true; g_mh.show_cpu = true; g_mh.show_ram = true;
        g_mh.show_low1 = true; g_mh.show_graph = true;
        g_mh.show_bat_fan = true; g_mh.show_res = true;
        break;
    }
}

void mhOnInit(const LibInjectApi* api, void*) {
    g_mh = MangoHudState{};
    bool bv = true;
    int32_t iv = 0;
    if (api->cfg.get_bool("mangohud", "visible",      true, &bv)) g_mh.visible      = bv;
    if (api->cfg.get_int ("mangohud", "preset",       3,    &iv)) g_mh.preset       = (iv >= 0 && iv < 4) ? iv : 3;
    if (api->cfg.get_int ("mangohud", "position",     0,    &iv)) g_mh.position     = (iv >= 0 && iv < 4) ? iv : 0;
    if (api->cfg.get_bool("mangohud", "show_gpu",     true, &bv)) g_mh.show_gpu     = bv;
    if (api->cfg.get_bool("mangohud", "show_cpu",     true, &bv)) g_mh.show_cpu     = bv;
    if (api->cfg.get_bool("mangohud", "show_ram",     true, &bv)) g_mh.show_ram     = bv;
    if (api->cfg.get_bool("mangohud", "show_low1",    true, &bv)) g_mh.show_low1    = bv;
    if (api->cfg.get_bool("mangohud", "show_graph",   true, &bv)) g_mh.show_graph   = bv;
    if (api->cfg.get_bool("mangohud", "show_bat_fan", true, &bv)) g_mh.show_bat_fan = bv;
    if (api->cfg.get_bool("mangohud", "show_res",     true, &bv)) g_mh.show_res     = bv;
    api->sys.log("mangohud", "Initialized (preset=%d pos=%d)", g_mh.preset, g_mh.position);
}

void mhOnDrawEntry(const LibInjectApi* api, void*) {
    static const char* kPresets[4]   = { "FPS Only", "Minimal", "Standard", "Full" };
    static const char* kPositions[4] = { "Top-Left", "Top-Right", "Bottom-Left", "Bottom-Right" };

    bool dirty = false;
    if (api->ui.checkbox("HUD Visible", &g_mh.visible))
        dirty = true;

    char btn[64];
    std::snprintf(btn, sizeof(btn), "Preset: %s##mh_preset", kPresets[g_mh.preset]);
    if (api->ui.button(btn, -1.0f, 0.0f)) {
        applyPreset(g_mh.preset + 1);
        api->sys.log("mangohud", "Preset -> %s", kPresets[g_mh.preset]);
        dirty = true;
    }

    std::snprintf(btn, sizeof(btn), "Position: %s##mh_pos", kPositions[g_mh.position]);
    if (api->ui.button(btn, -1.0f, 0.0f)) {
        g_mh.position = (g_mh.position + 1) % 4;
        dirty = true;
    }

    api->ui.separator();

    if (api->ui.checkbox("Show GPU", &g_mh.show_gpu)) dirty = true;
    api->ui.same_line(200.0f, 0.0f);
    if (api->ui.checkbox("Show CPU", &g_mh.show_cpu)) dirty = true;

    if (api->ui.checkbox("Show RAM", &g_mh.show_ram)) dirty = true;
    api->ui.same_line(200.0f, 0.0f);
    if (api->ui.checkbox("Show 1% Low", &g_mh.show_low1)) dirty = true;

    if (api->ui.checkbox("Frametime Graph", &g_mh.show_graph)) dirty = true;
    api->ui.same_line(200.0f, 0.0f);
    if (api->ui.checkbox("Battery / Fan", &g_mh.show_bat_fan)) dirty = true;

    if (api->ui.checkbox("Resolution", &g_mh.show_res)) dirty = true;

    if (dirty)
        saveConfig(api);
}

void mhOnDrawHud(const LibInjectApi* api, void*) {
    if (!g_mh.visible)
        return;

    LibInjectFrameInfo fi{};
    LibInjectTelemetry tel{};
    api->sys.get_frame_info(&fi);
    api->sys.get_telemetry(&tel);

    constexpr int kMangoW   = 352;
    constexpr int padX      = 12;
    constexpr int col2Right = 212;
    constexpr int rowH      = 26;
    constexpr int rightX    = kMangoW - padX;

    int total_h = 8;
    if (g_mh.show_gpu) total_h += rowH;
    if (g_mh.show_cpu) total_h += rowH;
    if (g_mh.show_ram) total_h += rowH;
    total_h += rowH; // API FPS / ms row
    if (g_mh.show_low1) total_h += rowH;
    if (g_mh.show_bat_fan && ((tel.valid_mask & kTelValidBattery) ||
                              (tel.valid_mask & kTelValidFan)))
        total_h += rowH;
    if (g_mh.show_res) total_h += 22;
    if (g_mh.show_graph) total_h += 76;
    total_h += 8;
    if (total_h > 340) total_h = 340;

    if (!api->hud.begin_panel(kMangoW, total_h, g_mh.position, kColBg))
        return;

    int y = 8;
    char buf[64];

    if (g_mh.show_gpu) {
        api->hud.draw_text(padX, y, "GPU", kColGpu, false);
        if ((tel.valid_mask & kTelValidTemps) && tel.soc_temp_mc != kTempNa) {
            std::snprintf(buf, sizeof(buf), "%d\xC2\xB0""C", tel.soc_temp_mc / 1000);
            api->hud.draw_text_right(col2Right, y, buf, kColText, false);
        }
        if ((tel.valid_mask & kTelValidClocks) && tel.gpu_mhz > 0) {
            std::snprintf(buf, sizeof(buf), "%uMHz", tel.gpu_mhz);
            api->hud.draw_text_right(rightX, y, buf, kColText, false);
        }
        y += rowH;
    }

    if (g_mh.show_cpu) {
        api->hud.draw_text(padX, y, "CPU", kColCpu, false);
        if ((tel.valid_mask & kTelValidTemps) && tel.pcb_temp_mc != kTempNa) {
            std::snprintf(buf, sizeof(buf), "%d\xC2\xB0""C", tel.pcb_temp_mc / 1000);
            api->hud.draw_text_right(col2Right, y, buf, kColText, false);
        } else if ((tel.valid_mask & kTelValidLoad) && tel.cpu_load_permille != kU16Na) {
            std::snprintf(buf, sizeof(buf), "%u%%", static_cast<unsigned>(tel.cpu_load_permille / 10u));
            api->hud.draw_text_right(col2Right, y, buf, kColText, false);
        }
        if ((tel.valid_mask & kTelValidClocks) && tel.cpu_mhz > 0) {
            std::snprintf(buf, sizeof(buf), "%uMHz", tel.cpu_mhz);
            api->hud.draw_text_right(rightX, y, buf, kColText, false);
        }
        y += rowH;
    }

    if (g_mh.show_ram) {
        api->hud.draw_text(padX, y, "RAM", kColRam, false);
        const float used_gb = static_cast<float>(fi.mem_used_bytes) / (1024.0f * 1024.0f * 1024.0f);
        std::snprintf(buf, sizeof(buf), "%.1fGB", used_gb);
        api->hud.draw_text_right(col2Right, y, buf, kColText, false);
        const float tot_gb = static_cast<float>(fi.mem_total_bytes) / (1024.0f * 1024.0f * 1024.0f);
        std::snprintf(buf, sizeof(buf), "/%.1fGB", tot_gb);
        api->hud.draw_text_right(rightX, y, buf, kColMuted, true);
        y += rowH;
    }

    const char* api_tag = fi.graphics_api == 2 ? "NVN2" :
                          fi.graphics_api == 3 ? "VK"   : "NVN";
    api->hud.draw_text(padX, y, api_tag, kColApi, false);
    std::snprintf(buf, sizeof(buf), "%.0fFPS", fi.fps_avg);
    api->hud.draw_text_right(col2Right, y, buf, kColText, false);
    std::snprintf(buf, sizeof(buf), "%.1fms", fi.frametime_avg_ms);
    api->hud.draw_text_right(rightX, y, buf, kColText, false);
    y += rowH;

    if (g_mh.show_low1) {
        api->hud.draw_text(padX, y, "1%", kColText, false);
        std::snprintf(buf, sizeof(buf), "%.0fFPS", fi.fps_1pct_low);
        api->hud.draw_text_right(col2Right, y, buf, kColText, false);
        y += rowH;
    }

    if (g_mh.show_bat_fan && ((tel.valid_mask & kTelValidBattery) ||
                              (tel.valid_mask & kTelValidFan))) {
        api->hud.draw_text(padX, y, "BAT", kColBat, false);
        if ((tel.valid_mask & kTelValidBattery) && tel.battery_permille != kU16Na) {
            std::snprintf(buf, sizeof(buf), "%u%%", static_cast<unsigned>(tel.battery_permille / 10u));
            api->hud.draw_text_right(col2Right, y, buf, kColText, false);
        }
        if ((tel.valid_mask & kTelValidFan) && tel.fan_duty_permille != kU16Na) {
            std::snprintf(buf, sizeof(buf), "FAN %u%%", static_cast<unsigned>(tel.fan_duty_permille / 10u));
            api->hud.draw_text_right(rightX, y, buf, kColText, true);
        }
        y += rowH;
    }

    if (g_mh.show_res) {
        api->hud.draw_text(padX, y, "RES", kColMuted, true);
        std::snprintf(buf, sizeof(buf), "%ux%u", fi.swapchain_width, fi.swapchain_height);
        api->hud.draw_text_right(rightX, y, buf, kColText, true);
        y += 22;
    }

    if (g_mh.show_graph) {
        api->hud.draw_text(padX, y, "Frametime", kColText, true);
        std::snprintf(buf, sizeof(buf), "%.1fms", fi.frametime_avg_ms);
        api->hud.draw_text_right(rightX, y, buf, kColText, true);
        y += 20;

        float samples[120];
        const int n = api->sys.copy_frametime_history(samples, 120);
        const int gh = total_h - y - 8;
        api->hud.draw_graph(padX, y, kMangoW - 2 * padX, gh,
                            samples, n, 0.0f, 50.0f, kColGraphBg, kColGraphLn);
    }
}

} // namespace

extern "C" void libinjectRegisterMangoHudModule(const LibInjectApi* api) {
    if (!api || api->abi_version != LIBINJECT_ABI_VERSION)
        return;

    LibInjectModuleDesc d{};
    d.struct_size   = sizeof(d);
    d.id            = "mangohud";
    d.title         = "MangoHud";
    d.version       = "1.0";
    d.author        = "libinject-example";
    d.flags         = OUNCE_ENTRY_HAS_MENU | OUNCE_ENTRY_HAS_HUD;
    d.sort_order    = 10;
    d.on_init       = mhOnInit;
    d.on_draw_entry = mhOnDrawEntry;
    d.on_draw_hud   = mhOnDrawHud;
    api->register_entry(&d);
}

#if defined(LIBINJECT_STANDALONE_MODULE)
extern "C" void libinjectModMain(const LibInjectApi* api) {
    libinjectRegisterMangoHudModule(api);
}
#endif
