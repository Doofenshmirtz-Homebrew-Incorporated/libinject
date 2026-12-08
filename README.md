# libinject

An in-game overlay host, mod SDK, and Switch 2 **global hardware overlay** (`vi2:v` + `vi2:m2`) for kaiHEN / okaiHEN.

- **In-game runtime (`subsdk9`):** Hooks NVN / Vulkan present and HID input inside games, providing a Dear ImGui Hub, a HUD canvas, config persistence, a log console, and a C/C++ module ABI (`include/libinject.h`).
- **Resident plugin (`libinject-plugin.nso`):** Runs globally under kaiHEN, providing hardware telemetry (clocks, temps, fan, battery), `/kaihen/config/` & `/kaihen/logs/` persistence, **built-in Ultrahand-Overlay** (`third_party/ultrahand-ounce`), and a **Switch 2 VI2 global hardware overlay** (`1280x720` Pitch-Linear RGBA8888 via `vi2:v` + `vi2:m2`) with a 1:1 NotoSans MangoHud panel that works on the Home Menu and over unhooked games.
- **Standalone drop-in modules (`/kaihen/modules/*.nso`):** MangoHud (`mangohud-overlay.nso`) and `sample_mod.nso` ship as standalone ~4–6 KiB drop-in overlays with zero baked-in coupling to `subsdk9`.
- **Manager NRO (`libinject-manager.nro`):** drako3d Dear ImGui app for toggling drop-in modules, LayeredFS auto-inject, and per-game `subsdk9` installs.

---

## Prerequisites

### Build dependencies

- **devkitPro** at `/opt/devkitpro` (or set `DEVKITPRO`):
  - `devkitA64` (tested with `aarch64-none-elf-gcc` 16.1.0)
  - `libounce` (`switch2_cpu.mk`, `switch_rules`, `switch.specs`, `-lounce`, `-lounce_core`)
  - `switch-minizip` and `switch-zlib` portlibs (used by vendored `third_party/ultrahand-ounce`)
  - `elf2nso`, `elf2nro`, `nacptool`
- **[libokaihen](https://github.com/Doofenshmirtz-Homebrew-Incorporated/libokaihen.git)** or upstream kaiHEN's `libkaihen` (both are supported; `common/kaihen_plugin_settings_compat.h` provides an inline fallback when `<kaihen/plugin_settings.h>` is absent). Clone and build it next to this repo (`../libokaihen` or `third_party/libokaihen`), or pass `KAIHEN_DIR`:
  ```sh
  git clone https://github.com/Doofenshmirtz-Homebrew-Incorporated/libokaihen.git ../libokaihen
  make -C ../libokaihen
  ```
- Host `gcc`/`g++` with ASan/UBSan (optional, only for `make test`).

Dear ImGui (`1.91.8`), `drako3d`, and `ultrahand-ounce` are vendored under `third_party/` — nothing else to fetch.

### Console requirements

- Switch 2 running **kaiHEN 20261201 or later** (multi-module LayeredFS + plugin support).
- `hbmenu` to launch `libinject-manager.nro`.

---

## Building

```sh
# Build everything (core, subsdk9, standalone modules, libinject-plugin.nso, libinject-manager.nro)
make -j$(nproc)

# Or point at a custom libkaihen checkout
make -j$(nproc) KAIHEN_DIR=../kaihen/libkaihen

# Build only the resident plugin (automatically builds vendored ultrahand-ounce)
make -C overlay plugin -j$(nproc)

# Run host unit tests
make test

# Clean all build outputs (including third_party/ultrahand-ounce/build_ns2)
make clean
```

### Build outputs

| File | Description |
| --- | --- |
| `hook/deploy/subsdk9` | Standalone `libinject` in-game runtime (no overlays baked in; also embedded in `libinject-manager.nro`). |
| `overlay/build/libinject-plugin.nso` | Resident kaiHEN plugin: hardware telemetry, `/kaihen/config/` & `/kaihen/logs/`, built-in **Ultrahand-Overlay**, and **VI2 global hardware overlay** + 1:1 MangoHud. |
| `overlay/build/libinject-manager.nro` | **libinject Manager** NRO for toggling modules in `/kaihen/modules/` and managing LayeredFS / per-game installs. |
| `modules/build/mangohud-overlay.nso` | Standalone drop-in MangoHud in-game overlay (~6 KiB). |
| `modules/build/sample_mod.nso` | Minimal standalone drop-in C example overlay (~4 KiB). |

---

## Installing on Switch 2

### 1. Copy files to SD card

| Built file | Destination on SD card | Notes |
| --- | --- | --- |
| `overlay/build/libinject-plugin.nso` | `sdmc:/kaihen/plugins/libinject-plugin.nso` | Required for telemetry, config/log persistence, global Ultrahand, and VI2 global overlay. |
| `overlay/build/libinject-manager.nro` | `sdmc:/switch/libinject-manager.nro` | Launch from hbmenu to manage modules and auto-inject. |
| `hook/deploy/subsdk9` | `sdmc:/kaihen/libinject/subsdk9` | Copied automatically the first time you open `libinject-manager.nro`. |
| `modules/build/mangohud-overlay.nso` | `sdmc:/kaihen/modules/mangohud-overlay.nso` | Drop-in in-game MangoHud overlay. |

### 2. Enable LayeredFS auto-inject

Open **libinject Manager** from hbmenu and enable auto-inject, or edit `sdmc:/kaihen/config/kaihen.ini`:

```ini
[modules]
libinject = true   # load subsdk9 into every 64-bit game
dropin = true      # load drop-in overlays from /kaihen/modules/
```

The same keys under `[game.<program id>]` apply to a single game. To install `subsdk9` per-game instead of globally, use **Per-Game Hook Manager** inside `libinject-manager.nro` (copies to `sdmc:/kaihen/contents/<program id>/exefs/`).

### 3. Enable the Switch 2 Global VI2 Overlay (Home Menu + unhooked games)

In `sdmc:/kaihen/config/mangohud.ini` (or via kaiHEN Plugin Settings):

```ini
enabled=1
telemetry=1
logging=1
vi_overlay=1
```

- On the Home Menu and in unhooked games, `libinject-plugin.nso` renders Ultrahand + 1:1 MangoHud on a native `1280x720` transparent hardware overlay plane (`vi2:v` + `vi2:m2`). `vi2:m2` stays **OFF at idle** and activates only while Ultrahand is open.
- Inside a `subsdk9`-hooked game, `libinject-plugin.nso` automatically hands off to `subsdk9`'s NVN compositor so gameplay continues at full frame rate with zero stutter.

---

## Controls

### Global Ultrahand-Overlay (Home Menu & in-game)

- `L + D-Down + R3` **or** `D-Right + ZR`: open / close Ultrahand-Overlay
- D-Pad / Left Stick + `A` / `B`: navigate menus

### In-Game libinject Hub (`subsdk9`)

- `+` and `-` together (default, rebindable in the **Overlay** tab): open / close the 2-pane Hub
- `ZL` / `ZR`: switch tabs
- D-Pad + `A`: navigate, enter/exit tabs (`Right`/`Left`), toggle widgets
- Mouse (Joy-Con 2 `nmouse` / USB): move cursor, click widgets, drag title bar / bottom-right corner
- `B`: cancel active widget or close

Game input is blocked while the Hub is open. Built-in tabs: **Overlays**, **Console**, **Inspector**, **kaiHEN Plugins**, and **Overlay**.

---

## Writing a Drop-In Module

Include `include/libinject.h` (pure C ABI) or `include/libinject.hpp` (header-only C++ wrapper) and build against the freestanding module SDK in `modules/sdk/` (see `modules/Makefile` and [docs/MODULE_SDK.md](docs/MODULE_SDK.md)). Each module compiles to a ~4–6 KiB standalone NSO with a single weak dynamic import (`libinjectGetApi`) and drops straight into `sdmc:/kaihen/modules/`.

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

See `examples/sample_mod/sample_mod.c` and `modules/mangohud/mangohud_mod.cpp` for complete examples.

---

## Game Compatibility Notes

- Unity games calling `nvnLoadCProcs(NULL, ...)` and games calling `nvnBootstrapLoader` directly are handled by intercepting `nvnDeviceGetProcAddress` and tracking devices per window/queue.
- Supported swapchain formats: `RGBA8`, `BGRA8`, `RGBX8`, `RGB10A2`, and HDR `RGBA16F` / `RGBX16F`.

---

## Repository Layout

- `include/`: Public C ABI (`libinject.h`, `ounce_overlay.h`) and C++ wrapper (`libinject.hpp`)
- `common/`: Shared IPC headers (`libinject_ipc.h`, `ovlloader_ipc.h`, `kaihen_plugin_settings_compat.h`)
- `core/`: Portable MangoHud config parser, frametime stats, and host tests
- `hook/`: Standalone `subsdk9` in-game runtime (NVN/Vulkan/HID hooks, compositor, built-in tabs)
- `modules/`: Freestanding drop-in `.nso` module SDK (`sdk/`) and standalone MangoHud (`mangohud/`)
- `overlay/`: `libinject-plugin.nso` (telemetry, VI2 global overlay, embedded Ultrahand host, 1:1 MangoHud) and `libinject-manager.nro`
- `ovlloader/`: Switch 1 `.ovl` virtual framebuffer & loader runtime (compiled into `libinject-plugin.nso`)
- `third_party/`: Vendored `imgui`, `drako3d`, and `ultrahand-ounce`
- `examples/sample_mod/`: Minimal drop-in module example
- `docs/`: Technical documentation ([VI2_GLOBAL_OVERLAY.md](docs/VI2_GLOBAL_OVERLAY.md), [MODULE_SDK.md](docs/MODULE_SDK.md), [FALLBACK-INGAME-RENDERER.md](docs/FALLBACK-INGAME-RENDERER.md))
