// SPDX-License-Identifier: MIT
// libinject (OunceOverlay) — CyberEngineTweaks-style General Switch 2 In-Game
// Overlay, Tabbed ImGui UI, Config, Logging, and HUD API.
//
// Versioned C99/C++20 ABI shared between the in-game overlay host (subsdk9)
// and any number of compiled-in modules, sibling exlaunch-ounce subsdks
// (resolved via `libinjectGetApi(LIBINJECT_ABI_VERSION)` /
// `ounceOverlayGetApi(OUNCE_OVERLAY_ABI_VERSION)`), or dynamically loaded NRO
// modules (`void libinjectModMain(const LibInjectApi* api)`).
//
// Modules do NOT need to be kaiHEN plugins: config, in-game logging/console,
// controller input, Dear ImGui tabs, and always-on HUD drawing are all
// provided directly by the host.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OUNCE_OVERLAY_ABI_VERSION 3u
#define OUNCE_OVERLAY_ABI_MIN_VERSION 2u
#define OUNCE_OVERLAY_MAX_ENTRIES 32u

/// Entry registration flags.
typedef enum OunceEntryFlags {
    OUNCE_ENTRY_NONE            = 0u,
    OUNCE_ENTRY_HAS_MENU        = 1u << 0, ///< Appears as a tab/entry in the Base Hub
    OUNCE_ENTRY_HAS_HUD         = 1u << 1, ///< Always-on HUD pass even when Base Hub is closed
    OUNCE_ENTRY_DETACHED_WINDOW = 1u << 2, ///< Draws an optional standalone ImGui window when open
    OUNCE_ENTRY_HIDDEN_IN_LIST  = 1u << 3, ///< Background/HUD-only entry (not shown in tab list)
} OunceEntryFlags;

/// Screen corner anchor for HUD panels drawn via api->hud.
typedef enum OunceHudCorner {
    OUNCE_HUD_TOP_LEFT     = 0,
    OUNCE_HUD_TOP_RIGHT    = 1,
    OUNCE_HUD_BOTTOM_LEFT  = 2,
    OUNCE_HUD_BOTTOM_RIGHT = 3,
} OunceHudCorner;

/// Standard Switch HidNpadButton masks exposed via api->sys.get_buttons().
typedef enum OunceButtonMask {
    OUNCE_BTN_A      = 1ULL << 0,
    OUNCE_BTN_B      = 1ULL << 1,
    OUNCE_BTN_X      = 1ULL << 2,
    OUNCE_BTN_Y      = 1ULL << 3,
    OUNCE_BTN_LSTICK = 1ULL << 4,
    OUNCE_BTN_RSTICK = 1ULL << 5,
    OUNCE_BTN_L      = 1ULL << 6,
    OUNCE_BTN_R      = 1ULL << 7,
    OUNCE_BTN_ZL     = 1ULL << 8,
    OUNCE_BTN_ZR     = 1ULL << 9,
    OUNCE_BTN_PLUS   = 1ULL << 10,
    OUNCE_BTN_MINUS  = 1ULL << 11,
    OUNCE_BTN_LEFT   = 1ULL << 12,
    OUNCE_BTN_UP     = 1ULL << 13,
    OUNCE_BTN_RIGHT  = 1ULL << 14,
    OUNCE_BTN_DOWN   = 1ULL << 15,
} OunceButtonMask;

/// Frame & swapchain statistics snapshot.
typedef struct OunceFrameInfo {
    float    fps_avg;
    float    frametime_avg_ms;
    float    fps_1pct_low;
    float    frametime_min_ms;
    float    frametime_max_ms;
    uint32_t swapchain_width;
    uint32_t swapchain_height;
    uint32_t swapchain_format;
    uint8_t  graphics_api;     ///< 1=NVN1, 2=NVN2, 3=Vulkan
    uint8_t  reserved[3];
    uint64_t program_id;
    uint64_t mem_used_bytes;
    uint64_t mem_total_bytes;
    uint64_t frame_count;
} OunceFrameInfo;

/// Hardware telemetry snapshot polled from the resident kaiHEN plugin (if present).
typedef struct OunceTelemetry {
    uint32_t cpu_mhz;
    uint32_t gpu_mhz;
    uint32_t emc_mhz;
    int32_t  soc_temp_mc;
    int32_t  pcb_temp_mc;
    int32_t  skin_temp_mc;
    uint16_t fan_duty_permille;
    uint16_t battery_permille;
    int32_t  power_mw;
    uint16_t cpu_load_permille;
    uint16_t gpu_load_permille;
    uint8_t  charging;
    uint8_t  valid_mask;
    uint16_t reserved;
} OunceTelemetry;

/// Forward declaration of the top-level API table.
typedef struct OunceOverlayApi OunceOverlayApi;

/// Descriptor passed to api->register_entry().
typedef struct OunceOverlayEntryDesc {
    uint32_t    struct_size; ///< Must be sizeof(OunceOverlayEntryDesc)
    const char* id;          ///< Unique stable key, e.g. "mangohud"
    const char* title;       ///< Tab label shown in the Base Hub
    const char* version;     ///< Optional version string
    const char* author;      ///< Optional author string
    uint32_t    flags;       ///< Bitmask of OunceEntryFlags
    int32_t     sort_order;  ///< Lower values sort first (0=default, 1000=system)
    void*       user_data;   ///< Opaque context passed back to every callback

    // CyberEngineTweaks-style lifecycle & draw callbacks (any may be NULL):
    void (*on_init)(const OunceOverlayApi* api, void* user_data);
    void (*on_shutdown)(const OunceOverlayApi* api, void* user_data);
    void (*on_overlay_open)(const OunceOverlayApi* api, void* user_data);
    void (*on_overlay_close)(const OunceOverlayApi* api, void* user_data);
    void (*on_update)(const OunceOverlayApi* api, float dt_sec, void* user_data);
    void (*on_draw_entry)(const OunceOverlayApi* api, void* user_data);  ///< Inside Base Hub tab body
    void (*on_draw_window)(const OunceOverlayApi* api, void* user_data); ///< Optional detached ImGui window
    void (*on_draw_hud)(const OunceOverlayApi* api, void* user_data);    ///< Always-on HUD pass via api->hud
} OunceOverlayEntryDesc;

/// ABI-safe Dear ImGui widget table (avoids cross-module sizeof(ImGuiIO) mismatches).
typedef struct OunceImGuiTable {
    void (*text)(const char* fmt, ...);
    void (*text_colored)(float r, float g, float b, float a, const char* fmt, ...);
    void (*text_disabled)(const char* fmt, ...);
    void (*separator)(void);
    void (*spacing)(void);
    void (*same_line)(float offset_x, float spacing_w);
    bool (*checkbox)(const char* label, bool* v);
    bool (*button)(const char* label, float w, float h);
    bool (*small_button)(const char* label);
    bool (*slider_int)(const char* label, int* v, int v_min, int v_max);
    bool (*slider_float)(const char* label, float* v, float v_min, float v_max, const char* fmt);
    bool (*combo)(const char* label, int* current_item, const char* const* items, int items_count);
    bool (*collapsing_header)(const char* label, bool default_open);
    bool (*begin_tab_bar)(const char* str_id);
    void (*end_tab_bar)(void);
    bool (*begin_tab_item)(const char* label);
    void (*end_tab_item)(void);
    void (*plot_lines)(const char* label, const float* values, int values_count,
                       float scale_min, float scale_max, float w, float h);
    void (*progress_bar)(float fraction, float w, float h, const char* overlay);
    bool (*begin_window)(const char* title, bool* p_open);
    void (*end_window)(void);
    void* (*raw_imgui_context)(void); ///< Escape hatch: returns ImGuiContext* (ImGui 1.91.8)
} OunceImGuiTable;

/// Always-on HUD canvas drawing API usable by ANY module inside on_draw_hud()
/// without touching NVN, shaders, or kaiHEN plugins.
/// Color format is 0xRRGGBB (alpha passed separately where applicable).
typedef struct OunceHudTable {
    /// Claims/resizes the shared HUD canvas for this frame (clamped to max 360x340).
    /// Returns true if the module may draw onto the HUD canvas this frame.
    bool (*begin_panel)(int width, int height, int corner, uint32_t bg_rgb);
    void (*fill_rect)(int x, int y, int w, int h, uint32_t rgb, uint8_t alpha);
    void (*draw_line)(int x0, int y0, int x1, int y1, uint32_t rgb, int thickness);
    void (*draw_text)(int x, int y, const char* text, uint32_t rgb, bool small_font);
    void (*draw_text_right)(int right_x, int y, const char* text, uint32_t rgb, bool small_font);
    int  (*measure_text)(const char* text, bool small_font);
    void (*draw_graph)(int x, int y, int w, int h, const float* samples, int count,
                       float min_val, float max_val, uint32_t bg_rgb, uint32_t line_rgb);
} OunceHudTable;

/// System, input, telemetry, frametime history & in-game logging helpers.
typedef struct OunceOverlaySysTable {
    void     (*get_frame_info)(OunceFrameInfo* out);
    void     (*get_telemetry)(OunceTelemetry* out);
    int      (*copy_frametime_history)(float* out_ms, int max_count);
    uint64_t (*get_buttons)(void);
    uint64_t (*get_buttons_pressed)(void);
    void     (*log)(const char* tag, const char* fmt, ...);
    uint32_t (*get_log_count)(void);
    bool     (*get_log_line)(uint32_t index, char* out_buf, size_t out_size);
    void     (*clear_logs)(void);
    uint32_t (*get_module_count)(void);
    bool     (*get_module_info)(uint32_t index, uintptr_t* out_base, uint32_t* out_nsyms, bool* out_has_hash);
} OunceOverlaySysTable;

/// Live Switch 2 code-patching & symbol-resolution helpers (powered by exlaunch-ounce).
typedef struct OunceOverlayHookTable {
    uintptr_t (*resolve_symbol)(const char* name);
    uint32_t  (*write_code)(uintptr_t address, const void* data, size_t size);
} OunceOverlayHookTable;

/// Per-mod key/value config persistence.
/// Always works standalone via the host's in-memory store, and transparently
/// persists to SDMC when the optional resident helper plugin is running.
typedef struct OunceOverlayCfgTable {
    bool (*get_int)(const char* mod_id, const char* key, int32_t default_val, int32_t* out_val);
    bool (*set_int)(const char* mod_id, const char* key, int32_t val);
    bool (*get_bool)(const char* mod_id, const char* key, bool default_val, bool* out_val);
    bool (*set_bool)(const char* mod_id, const char* key, bool val);
    bool (*get_float)(const char* mod_id, const char* key, float default_val, float* out_val);
    bool (*set_float)(const char* mod_id, const char* key, float val);
} OunceOverlayCfgTable;

/// Clock domains for api->ctrl.set_clock_mhz() (ABI v3+).
typedef enum OunceClockDomain {
    OUNCE_CLK_CPU = 0,
    OUNCE_CLK_GPU = 1,
    OUNCE_CLK_EMC = 2,
} OunceClockDomain;

/// Power actions for api->ctrl.power_action() (ABI v3+).
typedef enum OuncePowerAction {
    OUNCE_POWER_SLEEP    = 0,
    OUNCE_POWER_REBOOT   = 1,
    OUNCE_POWER_SHUTDOWN = 2,
} OuncePowerAction;

/// Plugin lifecycle actions for api->ctrl.plugin_action() (ABI v3+).
typedef enum OuncePluginAction {
    OUNCE_PLUGIN_START   = 1,
    OUNCE_PLUGIN_STOP    = 2,
    OUNCE_PLUGIN_RESTART = 3,
} OuncePluginAction;

/// Read-only SDMC directory entry returned by api->ctrl.sd_list_dir() (ABI v3+).
typedef struct OunceSdDirEntry {
    char     name[64];
    uint64_t size;
    uint8_t  is_dir;
    uint8_t  reserved[7];
} OunceSdDirEntry;

/// Privileged Switch 2 system controls, SDMC read-only browser, and display/FPS
/// controls appended in ABI v3 (preserves all ABI v2 field offsets).
typedef struct OunceOverlayCtrlTable {
    bool     (*set_clock_mhz)(uint32_t domain, uint32_t mhz, uint32_t* out_actual_mhz);
    bool     (*get_brightness)(float* out_val);
    bool     (*set_brightness)(float val);
    bool     (*power_action)(uint32_t action);
    bool     (*plugin_action)(const char* name, uint32_t action);
    bool     (*get_layeredfs_modules)(uint32_t* out_mask);
    bool     (*set_layeredfs_modules)(uint32_t mask);
    int32_t  (*sd_list_dir)(const char* path, uint32_t offset,
                            OunceSdDirEntry* out_entries, uint32_t max_entries,
                            uint32_t* out_total);
    int32_t  (*sd_read_text)(const char* path, uint64_t offset,
                             char* out_buf, size_t buf_size,
                             uint64_t* out_file_size);
    void     (*set_fps_cap)(uint32_t fps);
    uint32_t (*get_fps_cap)(void);
    void     (*set_present_interval)(int32_t interval);
    int32_t  (*get_present_interval)(void);
    bool     (*get_window_crop)(int32_t* out_x, int32_t* out_y,
                                int32_t* out_w, int32_t* out_h,
                                int32_t* out_tex_w, int32_t* out_tex_h);
} OunceOverlayCtrlTable;

/// Top-level OunceOverlay / libinject API table.
struct OunceOverlayApi {
    uint32_t abi_version;
    uint32_t struct_size;

    int      (*register_entry)(const OunceOverlayEntryDesc* desc);
    void     (*unregister_entry)(int handle);
    uint32_t (*get_entry_count)(void);

    bool     (*is_overlay_open)(void);
    void     (*set_overlay_open)(bool open);

    OunceImGuiTable       ui;
    OunceHudTable         hud;
    OunceOverlaySysTable  sys;
    OunceOverlayHookTable hook;
    OunceOverlayCfgTable  cfg;
    OunceOverlayCtrlTable ctrl; ///< Appended in ABI v3
};

/// Exported by the host subsdk so sibling subsdk mods can attach at runtime.
/// Safe to call even before the host's exl_main() completes.
/// Returns NULL if abi_version is unsupported.
const OunceOverlayApi* ounceOverlayGetApi(uint32_t abi_version);

/// Alias exported under the libinject name.
const OunceOverlayApi* libinjectGetApi(uint32_t abi_version);

/// Entry point implemented by dynamically loaded mod NROs / sibling modules.
typedef void (*OunceOverlayModMainFn)(const OunceOverlayApi* api);

#ifdef __cplusplus
}
#endif
