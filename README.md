# libinject

An in-game overlay and mod API for Switch 2 (and Switch 1) games running under
kaiHEN/okaiHEN. It gets loaded into a game as `subsdk9`, hooks NVN present and HID input,
and gives modules a Dear ImGui menu, a HUD layer drawn on top of the game, a
small config store and a log console.

MangoHud ships as a standalone drop-in example overlay (`modules/build/mangohud-overlay.nso`),
completely separate from the `subsdk9` host. `libinject` works on its own with zero
baked-in overlays — drop any overlay `.nso` into `sdmc:/kaihen/modules/` and toggle
it from **libinject Manager** (`libinject-manager.nro`).

## What you need

To build:

- devkitPro at `/opt/devkitpro` (or set `DEVKITPRO`) with:
  - devkitA64 (tested with `aarch64-none-elf-gcc` 16.1.0)
  - libounce (`switch2_cpu.mk`, `switch_rules`, `switch.specs`, `-lounce`)
  - the usual tools: `elf2nso`, `elf2nro`, `nacptool`
- [libokaihen](https://github.com/Doofenshmirtz-Homebrew-Incorporated/libokaihen.git)
  or stock upstream `kaiHEN`'s `libkaihen` (both work — `common/kaihen_plugin_settings_compat.h`
  automatically falls back to an inline implementation when `<kaihen/plugin_settings.h>` is
  absent). Clone and build it next to this repo (auto-detected at `../libokaihen` or
  `third_party/libokaihen`), or pass `KAIHEN_DIR`:
  ```sh
  git clone https://github.com/Doofenshmirtz-Homebrew-Incorporated/libokaihen.git ../libokaihen
  make -C ../libokaihen
  make -j$(nproc)
  # Or point at any libkaihen checkout (relative paths work):
  make KAIHEN_DIR=../kaihen/libkaihen
  ```
- Host `gcc`/`g++` with ASan/UBSan, only for `make test`.

Dear ImGui (1.91.8) and drako3d are vendored in `third_party/`, nothing to fetch.

On the console:

- A Switch 2 running kaiHEN 20261201 or later (LayeredFS is what loads `subsdk9`).
- hbmenu, to launch the manager NRO.

## Building

```sh
make -j$(nproc)
make test
```

Outputs:

| File | What it is |
| --- | --- |
| `hook/deploy/subsdk9` | Standalone `libinject` in-game runtime (no overlays baked in). Also embedded in the manager NRO. |
| `modules/build/mangohud-overlay.nso` | Standalone drop-in MangoHud **in-game overlay** (~6 KiB) → `sdmc:/kaihen/modules/mangohud-overlay.nso`. |
| `modules/build/sample_mod.nso` | Minimal standalone drop-in example overlay (~4 KiB) → `sdmc:/kaihen/modules/`. |
| `overlay/build/libinject-manager.nro` | **libinject Manager**: toggle installed overlays in `/kaihen/modules/`, toggle LayeredFS auto-inject, or install `subsdk9` per game. |
| `overlay/build/libinject-plugin.nso` | Resident kaiHEN **helper plugin** (~119 KiB) → `sdmc:/kaihen/plugins/libinject-plugin.nso` (hardware telemetry + `/kaihen/config/` persistence + `/kaihen/logs/`). |

`hook/deploy/main.npdm` is also produced but isn't used; LayeredFS ignores it.

## Installing

### Auto-inject via kaiHEN LayeredFS (recommended)

With `kaihen` built with multi-module LayeredFS support, you don't need to copy
`subsdk9` per game:

```ini
# sdmc:/kaihen/config/kaihen.ini
[modules]
libinject = true   # auto-injects /kaihen/libinject/subsdk9 (fallback: /kaihen/mangohud/subsdk9) into all 64-bit games
dropin = true      # auto-injects /kaihen/modules/*.nso into free subsdk0..9 slots
```

1. Copy `hook/deploy/subsdk9` to `sdmc:/kaihen/libinject/subsdk9` (or open `libinject-manager.nro`, which syncs it automatically).
2. Copy `overlay/build/libinject-plugin.nso` to `sdmc:/kaihen/plugins/libinject-plugin.nso` (provides hardware telemetry and `/kaihen/config/` persistence for all overlays).
3. Drop any overlay modules (e.g. `modules/build/mangohud-overlay.nso`, `modules/build/sample_mod.nso`) into `sdmc:/kaihen/modules/`.
4. Open `libinject-manager.nro` from hbmenu to enable/disable overlays (`.nso` ↔ `.nso.disabled`) and toggle `[modules]` in `kaihen.ini`, or override per title under `[game.<program_id>]`.

### Manual per-game install

1. Copy `libinject-manager.nro` to `sdmc:/switch/`.
2. Copy `overlay/build/libinject-plugin.nso` to `sdmc:/kaihen/plugins/` (optional — without it
   `libinject` and all drop-in overlays still work, just without live clock/temperature/fan/battery
   readings or SD config persistence).
3. Open `libinject-manager.nro` from hbmenu, switch to the **Per-Game Hook Manager** panel,
   pick a game and press A. That writes `subsdk9` to `sdmc:/kaihen/contents/<program id>/exefs/`
   (both `0100…` and `0400…` folders, so Switch 2 Editions work too). Press A again to remove it.

## Using it in game

- `+` and `-` together (default, configurable in the **Overlay** tab — includes
  Tesla presets like `L+DDOWN+RS` and a live button recorder): open/close the menu
- **Layout**: switch between **CET 2-Pane Hub** (620×440 centered) and
  **Tesla Left-Drawer** (380×600 left-anchored drill-in menu)
- `ZL` / `ZR`: switch tabs
- D-Pad + `A`: move and toggle
- `B`: back (in Left-Drawer) or close

Game input is blocked while the menu is open. Built-in tabs are **Overlays** (lists every
loaded drop-in overlay with live HUD toggle and tab jump), **Console**, **Inspector**
(loaded modules, swapchain info), **kaiHEN Plugins** and **Overlay** (hotkeys, layout,
and LayeredFS settings). Any `.nso` enabled in `sdmc:/kaihen/modules/` adds its own tab and/or HUD layer.

## Writing a module

Include `include/libinject.h` (pure C ABI) or `include/libinject.hpp` (header-only
C++ wrapper with `libinject::Module`, `ConfigVar<T>`, and `HudCanvas`) and build against
the freestanding module SDK in `modules/sdk/` (see `modules/Makefile`). Each module compiles
to a tiny (~4–6 KiB) standalone NSO with only a single weak dynamic import (`libinjectGetApi`)
and zero symbol collisions with sibling modules. Drop it into `sdmc:/kaihen/modules/` —
no kaiHEN plugin process needed.

```c
#include "libinject.h"

static bool g_enabled = false;

static void myDrawTab(const LibInjectApi* api, void* ud) {
    (void)ud;
    if (api->ui.checkbox("Enable Feature", &g_enabled)) {
        api->cfg.set_bool("my_mod", "enabled", g_enabled);
        api->sys.log("my_mod", "Enabled = %d", g_enabled);
    }
}

LIBINJECT_REGISTER_MODULE(registerMyMod) {
    LibInjectModuleDesc d = {0};
    d.struct_size   = sizeof(d);
    d.id            = "my_mod";
    d.title         = "My Mod";
    d.version       = "1.0";
    d.flags         = OUNCE_ENTRY_HAS_MENU;
    d.on_draw_entry = myDrawTab;
    api->register_entry(&d);
}
```

What's in the API (`LIBINJECT_ABI_VERSION == 2`):

- `api->ui.*`: ImGui widgets through a C function table, so your module
  doesn't have to match the host's ImGui build.
- `api->hud.*`: text, boxes, lines and graphs drawn onto the game's swapchain.
  Set `OUNCE_ENTRY_HAS_HUD` and implement `on_draw_hud`.
- `api->cfg.get_*/set_*`: `int`/`bool`/`float` keys. Stored in memory, and
  saved to `sdmc:/kaihen/config/<mod_id>.ini` when `libinject-plugin.nso` is
  running (logs go to `sdmc:/kaihen/logs/`).
- `api->sys.log`: writes to the Console tab (last 128 lines).
- `api->hook.*`: symbol lookup and code patching.

Other `subsdk` modules can get the API from `libinjectGetApi(2)` (or
`ounceOverlayGetApi(2)`) exported by `subsdk9`. Registering from a constructor
is fine; it doesn't depend on load order.

See `examples/sample_mod/sample_mod.c` for a full example with a tab, config,
logging and a HUD badge.

## Game compatibility notes

- Unity games and others that use `nvnLoadCProcs(NULL, ...)` (Pokémon Mystery
  Dungeon, Brilliant Diamond): the hook also intercepts
  `nvnDeviceGetProcAddress` itself, otherwise the game would overwrite it with
  the unhooked one.
- Games that call `nvnBootstrapLoader` directly (Pokémon Legends: Z-A): handled
  through the same interceptor. Multi-device games are tracked per window/queue.
- Swapchain formats: `RGBA8`, `BGRA8`, `RGBX8`, `RGB10A2`, and HDR `RGBA16F` /
  `RGBX16F`.
- Switch 1 games are less tested. Some don't launch with the Vulkan present hook
  enabled.

## Layout

- `include/`: public C API (`libinject.h`, `ounce_overlay.h`) and header-only C++ wrapper (`libinject.hpp`)
- `hook/`: the standalone `subsdk9` runtime, based on [ouncebrew/exlaunch-ounce](https://github.com/ouncebrew/exlaunch-ounce)
  - `source/program/main.cpp`: NVN/Vulkan/HID hooks, ELF symbol lookup
  - `source/program/nvn_hud.cpp`: draws HUD/menu onto the swapchain
  - `source/program/overlay_host.cpp`: module registry, menu, HUD canvas, console, config
  - `source/program/builtin_mods.cpp`: built-in tabs (**Overlays**, Console, Inspector, kaiHEN Plugins, Overlay)
- `modules/`: standalone drop-in overlay `.nso` builds for `sdmc:/kaihen/modules/`
  - `sdk/`: freestanding Switch 2 MOD0 crt0, linker script, and `DT_INIT` registration glue
  - `mangohud/`: standalone MangoHud overlay (`modules/build/mangohud-overlay.nso`)
- `core/`: MangoHud config parser and frame stats, plus the host tests
- `overlay/`: `libinject-manager.nro` (general overlay & LayeredFS manager) and `libinject-plugin.nso` kaiHEN helper plugin
- `examples/sample_mod/`: minimal drop-in module (`modules/build/sample_mod.nso`)
