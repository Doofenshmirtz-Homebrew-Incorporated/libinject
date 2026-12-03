# libinject

An in-game overlay and mod API for Switch 2 (and Switch 1) games running under
kaiHEN/okaiHEN. It gets loaded into a game as `subsdk9`, hooks NVN present and HID input,
and gives modules a Dear ImGui menu, a HUD layer drawn on top of the game, a
small config store and a log console.

MangoHud is the main example module. It only uses the public API in
`include/libinject.h`, so it's a good reference for writing your own.

## What you need

To build:

- devkitPro at `/opt/devkitpro` (or set `DEVKITPRO`) with:
  - devkitA64 (tested with `aarch64-none-elf-gcc` 16.1.0)
  - libounce (`switch2_cpu.mk`, `switch_rules`, `switch.specs`, `-lounce`)
  - the usual tools: `elf2nso`, `elf2nro`, `nacptool`
- libkaihen, built, with its headers and `build/libkaihen_plugin.a`.
  The path defaults to my local checkout, so point it at yours:
  ```sh
  make KAIHEN_DIR=/path/to/kaihen/libkaihen KAIHEN_INCLUDE=/path/to/kaihen/libkaihen/include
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
| `hook/deploy/subsdk9` | The in-game runtime. Also embedded in the NRO below. |
| `overlay/build/mangohud-overlay.nro` | Game Hook Manager: installs/removes `subsdk9` per game. |
| `overlay/build/mangohud.nso` | Optional resident kaiHEN plugin (sensors + saving config to SD). |

`hook/deploy/main.npdm` is also produced but isn't used; LayeredFS ignores it.

## Installing

### Auto-inject via kaiHEN LayeredFS (recommended)

With `kaihen` built with multi-module LayeredFS support, you don't need to copy
`subsdk9` per game:

```ini
# sdmc:/kaihen/config/kaihen.ini
[modules]
libinject = true   # auto-injects /kaihen/mangohud/subsdk9 into all 64-bit games
dropin = true      # auto-injects /kaihen/modules/*.nso into free subsdk0..9 slots
```

You can also toggle these directly in the **Overlay** tab or in `mangohud-overlay.nro`,
and override per title under `[game.<program_id>]`.

### Manual per-game install

1. Copy `mangohud-overlay.nro` to `sdmc:/switch/`.
2. Optional: copy `mangohud.nso` to `sdmc:/kaihen/plugins/`. Without it you
   still get the menu and HUD, but no clock/temperature/fan/battery readings,
   and config changes are lost when the game closes.
3. Open the NRO from hbmenu, pick a game and press A. That writes `subsdk9` to
   `sdmc:/kaihen/contents/<program id>/exefs/` (both the `0100…` and `0400…`
   folders, so Switch 2 Editions work too). Press A again to remove it.
   If you've updated the NRO, toggle the game off and on to get the new `subsdk9`.

## Using it in game

- `+` and `-` together (default, configurable in the **Overlay** tab — includes
  Tesla presets like `L+DDOWN+RS` and a live button recorder): open/close the menu
- **Layout**: switch between **CET 2-Pane Hub** (620×440 centered) and
  **Tesla Left-Drawer** (380×600 left-anchored drill-in menu)
- `ZL` / `ZR`: switch tabs
- D-Pad + `A`: move and toggle
- `B`: back (in Left-Drawer) or close

Game input is blocked while the menu is open. Built-in tabs are MangoHud,
Console, Inspector (loaded modules, swapchain info), kaiHEN Plugins and Overlay.

## Writing a module

Include `include/libinject.h` (pure C ABI) or `include/libinject.hpp` (header-only
C++ wrapper with `libinject::Module`, `ConfigVar<T>`, and `HudCanvas`) and drop
your exlaunch NSO into `sdmc:/kaihen/modules/`. You don't need a kaiHEN plugin.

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
  saved to `sdmc:/kaihen/overlay/config/<mod_id>.ini` when `mangohud.nso` is
  running.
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
- `hook/`: the `subsdk9` runtime, based on [ouncebrew/exlaunch-ounce](https://github.com/ouncebrew/exlaunch-ounce)
  - `source/program/main.cpp`: NVN/Vulkan/HID hooks, ELF symbol lookup
  - `source/program/nvn_hud.cpp`: draws HUD/menu onto the swapchain
  - `source/program/overlay_host.cpp`: module registry, menu, HUD canvas, console, config
  - `source/program/builtin_mods.cpp`: built-in tabs
  - `source/modules/mangohud_mod.cpp`: the MangoHud module
- `core/`: MangoHud config parser and frame stats, plus the host tests
- `overlay/`: `mangohud.nso` plugin and the `mangohud-overlay.nro` manager
- `examples/sample_mod/`: minimal module
