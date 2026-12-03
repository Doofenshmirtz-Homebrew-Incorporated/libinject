// SPDX-License-Identifier: MIT
// libinject (OunceOverlay) Host Runtime:
//   - Module/tab registry (lazy-safe for sibling subsdks)
//   - ABI-safe Dear ImGui widget table + compact 2-pane CET-style Base Hub
//   - Always-on HUD canvas rasterizer (api->hud) usable by any module
//   - Built-in in-game log ring buffer (Console) & standalone KV config store
#pragma once

#include "../../../include/libinject.h"
#include <cstdint>

namespace ounce_overlay {

constexpr int kHubMinW      = 480;
constexpr int kHubMinH      = 340;
constexpr int kHubW         = 620;
constexpr int kHubH         = 440;
constexpr int kHubMaxW      = 1240;
constexpr int kHubMaxH      = 880;
constexpr int kDrawerMinW   = 320;
constexpr int kDrawerMinH   = 420;
constexpr int kDrawerW      = 380;
constexpr int kDrawerH      = 600;
constexpr int kDrawerMaxW   = 760;
constexpr int kDrawerMaxH   = 1000;
constexpr int kHubMaxPixels = kHubMaxW * kHubMaxH;
constexpr int kUiScaleMin   = 100;
constexpr int kUiScaleMax   = 200;
static_assert(kDrawerMaxW * kDrawerMaxH <= kHubMaxPixels,
              "Tesla Left-Drawer max size must fit inside Hub staging buffer");
constexpr int kHudMaxW = 360;
constexpr int kHudMaxH = 340;

enum class HubLayout : int {
    CetTwoPane  = 0, ///< Centered 620x440 CyberEngineTweaks-style 2-pane hub
    TeslaDrawer = 1, ///< Left-anchored 380x600 Tesla-style drill-in drawer
};

enum class FlipYMode : int {
    Auto    = 0, ///< Auto-detect via nvnDeviceGetWindowOriginMode (LOWER_LEFT -> flip)
    Normal  = 1, ///< Force top-down (UPPER_LEFT)
    Flipped = 2, ///< Force vertically flipped (LOWER_LEFT / OpenGL)
};

/// Platform callbacks supplied by subsdk9 (or test mocks on Linux host).
struct HostCallbacks {
    uintptr_t (*resolve_symbol)(const char* name) = nullptr;
    uint32_t  (*write_code)(uintptr_t addr, const void* data, size_t size) = nullptr;
    void      (*log_line)(const char* line) = nullptr;
    uint32_t  (*get_module_count)() = nullptr;
    bool      (*get_module_info)(uint32_t idx, uintptr_t* out_base, uint32_t* out_nsyms, bool* out_has_hash) = nullptr;
    bool      (*cfg_get_int)(const char* mod_id, const char* key, int32_t def, int32_t* out) = nullptr;
    bool      (*cfg_set_int)(const char* mod_id, const char* key, int32_t val) = nullptr;
};

/// Initializes the libinject host, Dear ImGui 1.91.8 context + Karla font atlas.
/// Preserves any modules already registered via libinjectGetApi() prior to hostInit()
/// and fires their on_init() callbacks once platform callbacks are bound.
bool hostInit(const HostCallbacks& cbs);

/// Resets registry, config cache, log buffer & ImGui state (for host unit tests).
void hostShutdown();

/// Pushes a raw frame delta (in microseconds) into the shared 120-sample ring buffer
/// and computes FPS / avg / 1% low / min / max metrics.
void hostRecordFrametimeUs(uint32_t dt_us,
                           float* out_fps,
                           float* out_avg_ms,
                           float* out_low1_fps,
                           float* out_min_ms,
                           float* out_max_ms);

/// Updates per-frame state (frame stats, telemetry, controller buttons, dt) and
/// runs entry on_update() callbacks + (+ & -) overlay toggle handling.
void hostBeginFrame(const OunceFrameInfo& frame_info,
                    const OunceTelemetry& telemetry,
                    uint64_t buttons,
                    float dt_sec);

/// Runs all registered entries' on_draw_hud() callbacks (even when Base Hub is closed).
/// If any module draws a HUD panel via api->hud.begin_panel(), populates out_rgb
/// (width * height * 3 bytes, tightly packed RGB888) and returns true.
bool hostRenderHud(uint8_t* out_rgb, int* out_w, int* out_h, int* out_corner);

/// Returns true while the Base Hub is open (used by nn::hid input blocker).
bool hostIsOverlayOpen();

/// Sets overlay open/closed state, firing on_overlay_open/close on all entries.
void hostSetOverlayOpen(bool open);

/// Switch 2 Joy-Con 2 (nmouse) / USB mouse input passed per frame while overlay is open.
struct HostMouseInput {
    int32_t  delta_x = 0;
    int32_t  delta_y = 0;
    int32_t  wheel_y = 0;
    uint32_t buttons = 0; ///< bit0=Left, bit1=Right, bit2=Middle
    bool     active  = false;
};

/// Feeds relative Switch 2 mouse / Joy-Con 2 pointer input into the overlay host.
void hostSetMouseInput(const HostMouseInput& mouse);

/// Renders the active Hub (CET 2-Pane or Tesla Left-Drawer) into out_rgb.
/// Returns true if pixels were rendered (false if overlay closed).
/// Optional out_w/out_h/out_left_anchor/out_pos_x/out_pos_y report rendered size & screen placement.
bool hostRenderHub(uint8_t* out_rgb,
                   int* out_w = nullptr,
                   int* out_h = nullptr,
                   bool* out_left_anchor = nullptr,
                   int* out_pos_x = nullptr,
                   int* out_pos_y = nullptr);

/// Configurable open/close hotkey combo (persisted in overlay.key_combo).
uint64_t hostGetToggleCombo();
void     hostSetToggleCombo(uint64_t mask);
void     hostFormatCombo(uint64_t mask, char* out, size_t out_cap);
void     hostStartComboRebind();
bool     hostIsRebindingCombo();

/// Hub layout mode (persisted in overlay.layout).
HubLayout hostGetLayout();
void      hostSetLayout(HubLayout layout);

/// Hub dimensions (for active layout) & UI scale (persisted in overlay.*).
void hostGetHubSize(int* out_w, int* out_h);
void hostSetHubSize(int w, int h);
int  hostGetUiScalePercent();
void hostSetUiScalePercent(int pct);
void hostApplySizePreset(int preset_idx); // 0=Small, 1=Medium, 2=Large, 3=XL

/// Vertical orientation override (persisted in overlay.flip_y; default Auto).
FlipYMode hostGetFlipYMode();
void      hostSetFlipYMode(FlipYMode mode);

/// Introspection for the built-in Modules overview tab.
struct HostEntrySummary {
    char     id[40];
    char     title[48];
    char     version[24];
    char     author[40];
    uint32_t flags;
    bool     hud_enabled;
    int32_t  slot;
};
int  hostListEntries(HostEntrySummary* out, int max_out);
bool hostSetEntryHudEnabled(int32_t slot, bool enabled);
bool hostSelectEntrySlot(int32_t slot);

/// Returns the singleton OunceOverlayApi* (same pointer returned by libinjectGetApi()).
const OunceOverlayApi* hostGetApi();

} // namespace ounce_overlay
