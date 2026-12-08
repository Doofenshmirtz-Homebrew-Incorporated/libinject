// SPDX-License-Identifier: MIT
// Host ASan/UBSan unit tests for libinject (OunceOverlay) C ABI:
//   - Lazy registration before hostInit() (sibling subsdk init order safety)
//   - Standalone config (int/bool/float) & Console log ring buffer (no plugin)
//   - Always-on HUD canvas API (api->hud) driven by MangoHud example module
//   - External C sample_mod.c + Dear ImGui 1.91.8 + Karla Base Hub rasterizer
#include "../../include/libinject.hpp"
#include "../../common/libinject_ipc.h"
#include "../../hook/source/program/overlay_host.hpp"
#include "../../hook/source/program/builtin_mods.hpp"
#include "../../modules/mangohud/mangohud_mod.hpp"
#include "../../third_party/imgui/imgui.h"
#include "../../third_party/imgui/imgui_internal.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

extern "C" void ounceOverlayModMain(const OunceOverlayApi* api);

namespace {

std::map<std::string, int32_t> g_mock_cfg;
std::vector<std::string>       g_mock_logs;

bool mockCfgGet(const char* mod_id, const char* key, int32_t def, int32_t* out) {
    std::string k = std::string(mod_id) + "." + key;
    auto it = g_mock_cfg.find(k);
    if (it == g_mock_cfg.end()) {
        if (out) *out = def;
        return false;
    }
    if (out) *out = it->second;
    return true;
}

bool mockCfgSet(const char* mod_id, const char* key, int32_t val) {
    g_mock_cfg[std::string(mod_id) + "." + key] = val;
    return true;
}

void mockLog(const char* line) {
    g_mock_logs.emplace_back(line ? line : "");
}

uint32_t mockModCount() { return 2; }
bool mockModInfo(uint32_t idx, uintptr_t* base, uint32_t* nsyms, bool* has_hash) {
    if (idx >= 2) return false;
    if (base) *base = 0x7100000000ULL + idx * 0x1000000ULL;
    if (nsyms) *nsyms = idx == 0 ? 932u : 28673u;
    if (has_hash) *has_hash = (idx == 1);
    return true;
}

struct LifecycleProbe {
    int inits = 0;
    int shutdowns = 0;
    int opens = 0;
    int closes = 0;
    int updates = 0;
    int huds = 0;
    int draws = 0;
};

void probeInit(const OunceOverlayApi* api, void* ud) {
    static_cast<LifecycleProbe*>(ud)->inits++;
    api->sys.log("probe", "Deferred init fired!");
}
void probeShut(const OunceOverlayApi*, void* ud)       { static_cast<LifecycleProbe*>(ud)->shutdowns++; }
void probeOpen(const OunceOverlayApi*, void* ud)       { static_cast<LifecycleProbe*>(ud)->opens++; }
void probeClose(const OunceOverlayApi*, void* ud)      { static_cast<LifecycleProbe*>(ud)->closes++; }
void probeUpd(const OunceOverlayApi*, float, void* ud) { static_cast<LifecycleProbe*>(ud)->updates++; }
void probeHud(const OunceOverlayApi*, void* ud)        { static_cast<LifecycleProbe*>(ud)->huds++; }
void probeDraw(const OunceOverlayApi* api, void* ud) {
    static_cast<LifecycleProbe*>(ud)->draws++;
    api->ui.text("Probe entry active");
}

void testStandaloneNoPluginMode() {
    // Verify config & Console logging work cleanly with ZERO plugin callbacks!
    ounce_overlay::HostCallbacks empty_cbs{};
    assert(ounce_overlay::hostInit(empty_cbs));
    const LibInjectApi* api = libinjectGetApi(LIBINJECT_ABI_VERSION);
    assert(api != nullptr);

    assert(api->cfg.set_int("solo", "count", 42));
    int32_t iv = 0;
    assert(api->cfg.get_int("solo", "count", 0, &iv) && iv == 42);

    assert(api->cfg.set_bool("solo", "enabled", true));
    bool bv = false;
    assert(api->cfg.get_bool("solo", "enabled", false, &bv) && bv);

    assert(api->cfg.set_float("solo", "scale", 2.5f));
    float fv = 0.0f;
    assert(api->cfg.get_float("solo", "scale", 1.0f, &fv) && std::fabs(fv - 2.5f) < 1e-5f);

    api->sys.clear_logs();
    api->sys.log("solo", "Hello standalone console %d", 7);
    assert(api->sys.get_log_count() == 1);
    char line[128] = {};
    assert(api->sys.get_log_line(0, line, sizeof(line)));
    assert(std::strcmp(line, "[solo] Hello standalone console 7") == 0);
    api->sys.clear_logs();
    assert(api->sys.get_log_count() == 0);

    ounce_overlay::hostShutdown();
}

struct CppWrapperMod : public libinject::Module {
    libinject::ConfigVar<bool>  enabled{"cpp_mod", "enabled", true};
    libinject::ConfigVar<float> scale{"cpp_mod", "scale", 1.5f};
    int inits = 0;
    int draws = 0;
    void onInit(const LibInjectApi* api) override {
        ++inits;
        api->sys.log("cpp_mod", "C++ header-only wrapper init");
    }
    void onDrawMenu(const LibInjectApi* api) override {
        ++draws;
        enabled.checkbox(api, "Enable C++ Wrapper Feature");
        scale.slider(api, "Scale", 0.5f, 3.0f, "%.1fx");
    }
};

} // namespace

int main() {
    testStandaloneNoPluginMode();

    g_mock_cfg["mangohud.position"] = OUNCE_HUD_BOTTOM_LEFT;

    // Simulate a sibling subsdk registering BEFORE hostInit() runs!
    assert(libinjectGetApi(999) == nullptr);
    const LibInjectApi* early_api = libinjectGetApi(LIBINJECT_ABI_VERSION);
    assert(early_api != nullptr);
    assert(early_api == ounceOverlayGetApi(OUNCE_OVERLAY_ABI_VERSION));

    LifecycleProbe probe{};
    OunceOverlayEntryDesc pd{};
    pd.struct_size      = sizeof(pd);
    pd.id               = "probe";
    pd.title            = "Probe";
    pd.flags            = OUNCE_ENTRY_HAS_MENU | OUNCE_ENTRY_HAS_HUD;
    pd.sort_order       = 50; // after MangoHud (10) so MangoHud claims the primary HUD
    pd.user_data        = &probe;
    pd.on_init          = probeInit;
    pd.on_shutdown      = probeShut;
    pd.on_overlay_open  = probeOpen;
    pd.on_overlay_close = probeClose;
    pd.on_update        = probeUpd;
    pd.on_draw_hud      = probeHud;
    pd.on_draw_entry    = probeDraw;
    const int probe_h = early_api->register_entry(&pd);
    assert(probe_h >= 0);
    assert(probe.inits == 0); // deferred until hostInit()

    ounce_overlay::HostCallbacks cbs{};
    cbs.log_line         = mockLog;
    cbs.get_module_count = mockModCount;
    cbs.get_module_info  = mockModInfo;
    cbs.cfg_get_int      = mockCfgGet;
    cbs.cfg_set_int      = mockCfgSet;

    assert(ounce_overlay::hostInit(cbs));
    assert(probe.inits == 1); // fired automatically by hostInit()!

    const OunceOverlayApi* api = ounceOverlayGetApi(OUNCE_OVERLAY_ABI_VERSION);
    assert(api != nullptr);
    assert(api->abi_version == OUNCE_OVERLAY_ABI_VERSION);
    assert(api->struct_size == sizeof(OunceOverlayApi));
    assert(!api->is_overlay_open());

    // Register built-in runtime tabs ONLY (Overlays, Console, Inspector, Overlay) — NO MangoHud baked in!
    ounce_overlay::registerBuiltinEntries(api, false);
    assert(api->get_entry_count() == 5); // probe + 4 core builtins

    // Now register MangoHud as an independent external example module via libinject.h.
    libinjectRegisterMangoHudModule(api);

    // Register external C sample_mod via ounceOverlayModMain().
    ounceOverlayModMain(api);

    // Register C++ header-only wrapper module (include/libinject.hpp).
    CppWrapperMod cpp_mod;
    const int32_t cpp_h = libinject::detail::registerModuleInstance(
        api, &cpp_mod, "cpp_mod", "C++ Mod", "1.0", "SDK", OUNCE_ENTRY_HAS_MENU, 55);
    assert(cpp_h >= 0);
    assert(cpp_mod.inits == 1);
    assert(cpp_mod.enabled.get(api) == true);
    assert(cpp_mod.scale.get(api) > 1.49f && cpp_mod.scale.get(api) < 1.51f);

    // Core builtins (4) + probe (1) + mangohud (1) + sample_mod (1) + cpp_mod (1) = 8 modules.
    assert(api->get_entry_count() == 8);

    // Duplicate ID rejected.
    OunceOverlayEntryDesc dup{};
    dup.struct_size = sizeof(dup);
    dup.id = "sample_mod";
    dup.title = "Duplicate";
    assert(api->register_entry(&dup) == -2);

    // Feed frametimes into shared ring buffer and verify MangoHud HUD renders via api->hud!
    float fps = 0, avg_ms = 0, low1 = 0, mn = 0, mx = 0;
    for (int i = 0; i < 30; ++i)
        ounce_overlay::hostRecordFrametimeUs(16667u, &fps, &avg_ms, &low1, &mn, &mx);
    assert(fps > 59.0f && fps < 61.0f);

    OunceFrameInfo fi{};
    fi.fps_avg          = fps;
    fi.frametime_avg_ms = avg_ms;
    fi.fps_1pct_low     = low1;
    fi.frametime_min_ms = mn;
    fi.frametime_max_ms = mx;
    fi.swapchain_width  = 3840;
    fi.swapchain_height = 2160;
    fi.swapchain_format = 0x3D;
    fi.graphics_api     = 1;
    fi.program_id       = 0x0400F43008C44001ULL;
    fi.mem_used_bytes   = 2ULL * 1024 * 1024 * 1024;
    fi.mem_total_bytes  = 9ULL * 1024 * 1024 * 1024;
    OunceTelemetry tel{};

    std::vector<uint8_t> hud_rgb(ounce_overlay::kHudMaxW * ounce_overlay::kHudMaxH * 3, 0);
    std::vector<uint8_t> hub_rgb(ounce_overlay::kHubMaxPixels * 3, 0);

    // Frame 1 (closed): HUD renders via MangoHud example module, Base Hub stays closed.
    ounce_overlay::hostBeginFrame(fi, tel, 0, 1.0f / 60.0f);
    int hud_w = 0, hud_h = 0, hud_corner = -1;
    assert(ounce_overlay::hostRenderHud(hud_rgb.data(), &hud_w, &hud_h, &hud_corner));
    assert(hud_w == 352 && hud_h > 100 && hud_corner == OUNCE_HUD_BOTTOM_LEFT);
    assert(probe.updates == 1);
    assert(probe.huds == 1);
    assert(!ounce_overlay::hostRenderHub(hub_rgb.data()));

    size_t hud_lit = 0;
    for (int i = 0; i < hud_w * hud_h; ++i) {
        if (hud_rgb[i * 3 + 0] != 2 || hud_rgb[i * 3 + 1] != 2 || hud_rgb[i * 3 + 2] != 2)
            ++hud_lit;
    }
    assert(hud_lit > 2000);

    // Frame 2 (+ & - pressed): opens Base Hub, fires on_overlay_open, renders non-blank RGB pixels.
    ounce_overlay::hostBeginFrame(fi, tel, OUNCE_BTN_PLUS | OUNCE_BTN_MINUS, 1.0f / 60.0f);
    assert(api->is_overlay_open());
    assert(probe.opens == 1);
    assert(ounce_overlay::hostRenderHub(hub_rgb.data()));

    // Switch through all 8 tabs via ZR and render every tab cleanly under ASan/UBSan!
    for (int step = 0; step < 8; ++step) {
        ounce_overlay::hostBeginFrame(fi, tel, OUNCE_BTN_ZR, 1.0f / 60.0f);
        assert(ounce_overlay::hostRenderHub(hub_rgb.data()));
        ounce_overlay::hostBeginFrame(fi, tel, 0, 1.0f / 60.0f);
        assert(ounce_overlay::hostRenderHub(hub_rgb.data()));
    }
    assert(cpp_mod.draws >= 1);

    size_t non_bg = 0;
    const size_t hub_bytes = static_cast<size_t>(ounce_overlay::kHubW) *
                             static_cast<size_t>(ounce_overlay::kHubH) * 3u;
    for (size_t i = 0; i < hub_bytes; i += 3) {
        if (hub_rgb[i] != 14 || hub_rgb[i + 1] != 16 || hub_rgb[i + 2] != 20)
            ++non_bg;
    }
    assert(non_bg > 50000);

    // Test D-Pad Right moves focus INSIDE the active tab and D-Pad Left moves back OUT to sidebar!
    auto stepBtn = [&](uint64_t btn) {
        ounce_overlay::hostBeginFrame(fi, tel, btn, 1.0f / 60.0f);
        assert(ounce_overlay::hostRenderHub(hub_rgb.data()));
        ounce_overlay::hostBeginFrame(fi, tel, 0, 1.0f / 60.0f);
        assert(ounce_overlay::hostRenderHub(hub_rgb.data()));
    };
    stepBtn(OUNCE_BTN_DOWN); // highlight in sidebar
    ImGuiContext* ig = ImGui::GetCurrentContext();
    assert(ig && ig->NavWindow);
    assert(std::strstr(ig->NavWindow->Name, "EntriesSidebar") != nullptr);
    const ImGuiID sidebar_nav_id = ig->NavId;
    assert(sidebar_nav_id != 0);

    stepBtn(OUNCE_BTN_RIGHT); // must jump focus directly INSIDE EntryBody!
    assert(ig->NavWindow && std::strstr(ig->NavWindow->Name, "EntryBody") != nullptr);
    assert(ig->NavId != 0 && ig->NavId != sidebar_nav_id);

    stepBtn(OUNCE_BTN_LEFT); // at leftmost item in EntryBody -> must jump BACK OUT to EntriesSidebar!
    assert(ig->NavWindow && std::strstr(ig->NavWindow->Name, "EntriesSidebar") != nullptr);
    assert(ig->NavId != 0);

    // Test Switch 2 mouse support: reduced default sensitivity, drag title bar, drag resize!
    {
        assert(ounce_overlay::hostGetMouseSensPercent() == ounce_overlay::kMouseSensDefault);
        // Temporarily test at 50% sensitivity to verify scaling & sub-pixel accumulation.
        ounce_overlay::hostSetMouseSensPercent(50);
        assert(ounce_overlay::hostGetMouseSensPercent() == 50);

        int px0 = 0, py0 = 0, pw0 = 0, ph0 = 0;
        assert(ounce_overlay::hostRenderHub(hub_rgb.data(), &pw0, &ph0, &px0, &py0));
        // Move cursor to title bar (starts at center pw0/2, ph0/2 -> move up to y ~ 10 at 0.5x)
        ounce_overlay::HostMouseInput hm{};
        hm.active = true;
        hm.delta_x = 0;
        hm.delta_y = -(ph0) + 20;
        ounce_overlay::hostSetMouseInput(hm);
        assert(ounce_overlay::hostRenderHub(hub_rgb.data(), &pw0, &ph0, &px0, &py0));
        // Press & drag title bar (+120, +80) at 50% sensitivity -> (+60, +40)
        hm.delta_x = 120;
        hm.delta_y = 80;
        hm.buttons = 1;
        ounce_overlay::hostSetMouseInput(hm);
        int px1 = 0, py1 = 0, pw1 = 0, ph1 = 0;
        assert(ounce_overlay::hostRenderHub(hub_rgb.data(), &pw1, &ph1, &px1, &py1));
        assert(px1 == px0 + 60 && py1 == py0 + 40);
        // Release title bar, move to bottom-right grip, drag-resize (+100, +60) at 50% -> (+50, +30)
        hm.delta_x = pw1 * 3;
        hm.delta_y = ph1 * 3;
        hm.buttons = 0;
        ounce_overlay::hostSetMouseInput(hm);
        assert(ounce_overlay::hostRenderHub(hub_rgb.data(), &pw1, &ph1, &px1, &py1));
        hm.delta_x = 100;
        hm.delta_y = 60;
        hm.buttons = 1;
        ounce_overlay::hostSetMouseInput(hm);
        int pw2 = 0, ph2 = 0;
        assert(ounce_overlay::hostRenderHub(hub_rgb.data(), &pw2, &ph2));
        assert(pw2 == pw1 + 50 && ph2 == ph1 + 30);
        // Release mouse button & restore default sensitivity
        hm.delta_x = 0; hm.delta_y = 0; hm.buttons = 0;
        ounce_overlay::hostSetMouseInput(hm);
        assert(ounce_overlay::hostRenderHub(hub_rgb.data()));
        ounce_overlay::hostSetMouseSensPercent(ounce_overlay::kMouseSensDefault);
        ounce_overlay::hostApplySizePreset(0);
    }

    // Test resizable ImGui presets (Large / XL), custom size + UI scale, and 720p auto-clamping!
    ounce_overlay::hostApplySizePreset(3); // XL: 1240x880 @ 175%
    int rw = 0, rh = 0;
    assert(ounce_overlay::hostRenderHub(hub_rgb.data(), &rw, &rh));
    assert(rw == 1240 && rh == 880);
    assert(ounce_overlay::hostGetUiScalePercent() == 175);

    // On a 720p swapchain, XL (1240x880) must auto-clamp instead of failing to draw.
    OunceFrameInfo fi720 = fi;
    fi720.swapchain_width  = 1280;
    fi720.swapchain_height = 720;
    ounce_overlay::hostBeginFrame(fi720, tel, 0, 1.0f / 60.0f);
    assert(ounce_overlay::hostRenderHub(hub_rgb.data(), &rw, &rh));
    assert(rw <= 1280 - 64 && rh <= 720 - 64 && rw > 400 && rh > 300);

    // Restore 4K swapchain and Small preset, then test B closes the overlay.
    ounce_overlay::hostApplySizePreset(0);
    ounce_overlay::hostBeginFrame(fi, tel, 0, 1.0f / 60.0f);
    ounce_overlay::hostBeginFrame(fi, tel, OUNCE_BTN_B, 1.0f / 60.0f);
    assert(!api->is_overlay_open());
    assert(probe.closes == 1);

    // Test configurable key_combo (L + DDOWN + RS) + live rebind!
    ounce_overlay::hostSetToggleCombo(OUNCE_BTN_L | OUNCE_BTN_DOWN | OUNCE_BTN_RSTICK);
    char combo_name[48];
    ounce_overlay::hostFormatCombo(ounce_overlay::hostGetToggleCombo(), combo_name, sizeof(combo_name));
    assert(std::strcmp(combo_name, "L+RS+DDOWN") == 0);
    // Old + & - should no longer open it.
    ounce_overlay::hostBeginFrame(fi, tel, 0, 1.0f / 60.0f);
    ounce_overlay::hostBeginFrame(fi, tel, OUNCE_BTN_PLUS | OUNCE_BTN_MINUS, 1.0f / 60.0f);
    assert(!api->is_overlay_open());
    // New combo opens it!
    ounce_overlay::hostBeginFrame(fi, tel, OUNCE_BTN_L | OUNCE_BTN_DOWN | OUNCE_BTN_RSTICK, 1.0f / 60.0f);
    assert(api->is_overlay_open());
    // Live rebind to ZL + ZR.
    ounce_overlay::hostStartComboRebind();
    assert(ounce_overlay::hostIsRebindingCombo());
    ounce_overlay::hostBeginFrame(fi, tel, 0, 1.0f / 60.0f); // release previous buttons
    ounce_overlay::hostBeginFrame(fi, tel, OUNCE_BTN_ZL | OUNCE_BTN_ZR, 1.0f / 60.0f);
    ounce_overlay::hostBeginFrame(fi, tel, 0, 1.0f / 60.0f); // release commits
    assert(!ounce_overlay::hostIsRebindingCombo());
    assert(ounce_overlay::hostGetToggleCombo() == (OUNCE_BTN_ZL | OUNCE_BTN_ZR));
    api->set_overlay_open(false);

    // Verify Console ring buffer captured startup logs from probe, mangohud, sample_mod, cpp_mod.
    assert(api->sys.get_log_count() >= 4);

    // Verify ABI v2/v3 compatibility and ctrl table fallback + layout contracts.
    static_assert(sizeof(OunceSdDirEntry) == sizeof(MangoHudSdDirEntry), "SdDirEntry ABI match");
    static_assert(offsetof(OunceOverlayApi, ctrl) > offsetof(OunceOverlayApi, cfg), "ctrl appended after cfg");
    assert(libinjectGetApi(1) == nullptr);
    assert(libinjectGetApi(2) == api);
    assert(libinjectGetApi(3) == api);
    assert(libinjectGetApi(4) == nullptr);
    assert(api->ctrl.set_fps_cap != nullptr && api->ctrl.get_fps_cap != nullptr);
    assert(api->ctrl.set_present_interval != nullptr && api->ctrl.get_present_interval != nullptr);
    api->ctrl.set_fps_cap(40u);
    assert(api->ctrl.get_fps_cap() == 40u);
    api->ctrl.set_fps_cap(0u);
    assert(api->ctrl.get_fps_cap() == 0u);
    api->ctrl.set_present_interval(2);
    assert(api->ctrl.get_present_interval() == 2);
    api->ctrl.set_present_interval(-1);
    assert(api->ctrl.get_present_interval() == -1);
    int32_t cx = -1, cy = -1, cw = 0, ch = 0, tw = 0, th = 0;
    assert(api->ctrl.get_window_crop(&cx, &cy, &cw, &ch, &tw, &th));
    assert(cx == 0 && cy == 0 && cw == 3840 && ch == 2160 && tw == 3840 && th == 2160);

    // Unregister probe -> fires on_shutdown.
    api->unregister_entry(probe_h);
    assert(probe.shutdowns == 1);
    api->unregister_entry(cpp_h);

    ounce_overlay::hostShutdown();
    std::printf("PASS: libinject API + libinject.hpp + HUD (%zu px) + CET Hub (%zu px) + Mouse + Rebind\n",
                hud_lit, non_bg);
    return 0;
}
