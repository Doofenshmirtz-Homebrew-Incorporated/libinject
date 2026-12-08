# libinject Standalone Module SDK (Switch 2)

Build native ~8–15 KiB Switch 2 in-game overlay modules (`.nso`) that drop into
`sdmc:/kaihen/modules/<name>.nso` — zero extra `mig` processes, zero Switch 1
`libnx` emulation shims, full 60 FPS Dear ImGui + HUD + Joy-Con 2 mouse + SD
persistence.

## Quick Start

1. Create `my_mod.cpp` (or `.c`):

```cpp
#include "libinject.h"

static bool g_enabled = false;

static void onInit(const LibInjectApi* api, void*) {
    api->cfg.get_bool("my_mod", "enabled", false, &g_enabled);
    api->sys.log("my_mod", "Loaded (ABI v%u)", (unsigned)api->abi_version);
}

static void onDrawEntry(const LibInjectApi* api, void*) {
    if (api->ui.checkbox("Enable Feature", &g_enabled)) {
        api->cfg.set_bool("my_mod", "enabled", g_enabled);
    }
}

extern "C" __attribute__((visibility("hidden")))
void libinjectModMain(const LibInjectApi* api) {
    if (!api) return;
    LibInjectModuleDesc desc{};
    desc.struct_size   = sizeof(desc);
    desc.id            = "my_mod";
    desc.title         = "My Mod";
    desc.version       = "1.0.0";
    desc.author        = "You";
    desc.flags         = OUNCE_ENTRY_HAS_MENU;
    desc.sort_order    = 50;
    desc.on_init       = onInit;
    desc.on_draw_entry = onDrawEntry;
    api->register_entry(&desc);
}
```

2. Create a 4-line `Makefile`:

```makefile
MODULE_NAME   := my_mod
SRCS          := my_mod.cpp
LIBINJECT_DIR := /path/to/mangohud-ounce
include $(LIBINJECT_DIR)/modules/sdk/libinject_module.mk
```

3. Build and deploy:

```sh
make
# Copy build/my_mod.nso to sdmc:/kaihen/modules/my_mod.nso
```

Open the Base Hub in-game with `+` + `-` (rebindable in the Overlay tab).

---

## ABI Contract (v2 / v3)

- `LIBINJECT_ABI_VERSION` is `3u`. `libinjectGetApi(abi_version)` accepts both
  `2u` and `3u` (`OUNCE_OVERLAY_ABI_MIN_VERSION = 2u`).
- All ABI v2 field offsets in `OunceOverlayApi` (`ui`, `hud`, `sys`, `hook`,
  `cfg`) are strictly preserved; ABI v3 appends `OunceOverlayCtrlTable ctrl` at
  the end.
- Always guard ABI v3 calls with `if (api->abi_version >= 3u)` if your module
  also targets older hosts.

## Freestanding Rules (`-nostdlib`)

Standalone `.nso` modules link with `-nostdlib -shared -Wl,-Bsymbolic` and
import **only** weak `libinjectGetApi` from `subsdk9`:

- **No `malloc` / `new` / `std::string` / `std::vector`:** use static structs
  and fixed-size arrays.
- **No exceptions or RTTI:** compiled with `-fno-exceptions -fno-rtti`.
- **Hidden visibility:** mark `libinjectModMain` (or `ounceOverlayModMain`)
  `__attribute__((visibility("hidden")))` so sibling `.nso` modules never
  collide in `rtld`.
- **Provided libc subset (`modules/sdk/module_entry.c`):** `memset`, `memcpy`,
  `strlen`, `vsnprintf`, `snprintf`.

---

## API Reference (`include/ounce_overlay.h`)

### Lifecycle & Registration
- `api->register_entry(&desc)` / `api->unregister_entry(handle)` / `api->get_entry_count()`
- `api->is_overlay_open()` / `api->set_overlay_open(bool)`
- Callbacks: `on_init`, `on_shutdown`, `on_overlay_open`, `on_overlay_close`,
  `on_update(api, dt_sec, ud)`, `on_draw_entry`, `on_draw_window`, `on_draw_hud`.

### Dear ImGui Widgets (`api->ui`)
- Text & layout: `text`, `text_colored`, `text_disabled`, `separator`,
  `spacing`, `same_line`.
- Controls: `checkbox`, `button`, `small_button`, `slider_int`, `slider_float`,
  `combo`, `collapsing_header`.
- Tabs & plots: `begin_tab_bar`, `end_tab_bar`, `begin_tab_item`,
  `end_tab_item`, `plot_lines`, `progress_bar`.
- Detached windows: `begin_window`, `end_window`, `raw_imgui_context`.

### Always-On HUD Canvas (`api->hud`)
- `begin_panel(w, h, corner, bg_rgb)` (max 360×340, RGB888 `0xRRGGBB`)
- `fill_rect`, `draw_line`, `draw_text`, `draw_text_right`, `measure_text`,
  `draw_graph`.

### System, Input & Logging (`api->sys`)
- `get_frame_info(&fi)`, `get_telemetry(&tel)`, `copy_frametime_history(buf, n)`
- `get_buttons()`, `get_buttons_pressed()`
- `log(tag, fmt, ...)`, `get_log_count()`, `get_log_line(...)`, `clear_logs()`
- `get_module_count()`, `get_module_info(idx, &base, &nsyms, &has_hash)`

### Code Patching (`api->hook`)
- `resolve_symbol(name)` — resolves exported symbols across loaded game NSOs.
- `write_code(addr, data, size)` — writes instructions via `exlaunch-ounce` /
  `kaiHEN` RO code-write.

### Persistent Config (`api->cfg`)
- `get_int` / `set_int`, `get_bool` / `set_bool`, `get_float` / `set_float`.
- Works in-memory standalone and persists to `sdmc:/kaihen/config/<mod_id>.ini`
  when `libinject-plugin.nso` is running (`mod_id` max 23 chars).

### Privileged Controls & Display (`api->ctrl`, ABI v3)
- **Clocks (`clkrst`):** `set_clock_mhz(domain, mhz, &actual)` (`OUNCE_CLK_CPU/GPU/EMC`; `0` = restore stock, clamped to safe Switch 2 limits).
- **Brightness (`lbl`):** `get_brightness(&val)`, `set_brightness(val)` (`0.0..1.0`).
- **Power (`spsm`):** `power_action(OUNCE_POWER_SLEEP / REBOOT / SHUTDOWN)`.
- **Plugins (HEN):** `plugin_action(name, OUNCE_PLUGIN_START / STOP / RESTART)`.
- **LayeredFS:** `get_layeredfs_modules(&mask)`, `set_layeredfs_modules(mask)`.
- **SDMC Read-Only Browser (SD card ONLY — never NAND):**
  - `sd_list_dir(path, offset, out_entries, max_entries, &total)`
  - `sd_read_text(path, offset, out_buf, buf_size, &file_size)`
- **FPS & Display:**
  - `set_fps_cap(fps)` / `get_fps_cap()` (`0` = off)
  - `set_present_interval(interval)` / `get_present_interval()` (`-1` = game default, `0` = uncapped, `1` = 60 Hz, `2` = 30 Hz)
  - `get_window_crop(&x, &y, &w, &h, &tex_w, &tex_h)`
