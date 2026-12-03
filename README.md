# libinject

CyberEngineTweaks-style general in-game overlay, tabbed Dear ImGui UI, config,
logging console, and always-on HUD API for Switch 2 and Switch 1 games
(powered by `exlaunch-ounce`, `drako3d`, `libkaihen`, and `libounce`).

**MangoHud** is included as the flagship example module built strictly on top of
the public C ABI (`include/libinject.h`).

## Why `libinject`?

Modules add tabs, live configuration, in-game console logging, and always-on HUD
overlays directly inside the game process — **without needing to be written as
resident `kaiHEN` plugins**:

- **Tabbed Dear ImGui Base Hub** (`+` & `-` together to open/close, `ZL`/`ZR` to
  switch tabs, `D-Pad` + `A` to navigate/toggle, `B` to close).
- **Standalone Controller Input**: captured directly from `nn::hid::GetNpadState(s)`
  inside the game (and input is blocked from the game while the hub is open), so
  everything works even with zero resident `kaiHEN` plugins running.
- **Built-in Console Tab** (`api->sys.log(tag, fmt, ...)`): 128-line circular
  in-game log buffer viewable live in the **Console** tab (and forwarded to SDMC
  when the optional resident plugin is running).
- **Standalone + Persisted Config** (`api->cfg.get_*/set_*`): supports `int`,
  `bool`, and `float` keys out of the box via the host's in-memory store, and
  automatically persists to `sdmc:/kaihen/overlay/config/<mod_id>.ini` when the
  optional resident helper plugin is present.
- **Always-On HUD Canvas** (`api->hud`): any module with `OUNCE_ENTRY_HAS_HUD`
  can draw anti-aliased text, boxes, lines, and graphs onto the swapchain in any
  screen corner via pure NVN DMA without touching game pipeline state.
- **Sibling `subsdk` & NRO Attachment**: `subsdk9` exports `libinjectGetApi(2)`
  and `ounceOverlayGetApi(2)`. Registration is lazy-safe, so sibling `subsdk`
  modules can register in constructors regardless of `rtld` init order.

## Compatibility (Switch 1 & Switch 2 Games)

- **Unity / `nvnLoadCProcs(NULL, ...)` games** (e.g. *Pokémon Mystery Dungeon*,
  *Pokémon Brilliant Diamond*): `hookedNvnDeviceGetProcAddress` intercepts
  `"nvnDeviceGetProcAddress"` itself so `nvnLoadCProcs` cannot overwrite the
  game's global proc loader with the unhooked original.
- **Direct `nvnBootstrapLoader` games & HDR** (e.g. *Pokémon Legends: Z-A*):
  `HookNvnBootstrapLoader` shares the full proc interceptor (catching direct
  `nvnBootstrapLoader("nvnDeviceInitialize")` calls), tracks per-window /
  per-queue `NVNdevice*` ownership across multi-device games, and supports
  `RGBA8`/`BGRA8`/`RGBX8`/`RGB10A2` plus 64-bit HDR `RGBA16F`/`RGBX16F`.
- **Switch 2 Edition Multi-Program Titles**: `game_picker` installs/removes
  `subsdk9` in both `0100<id>` and `0400<id>` LayeredFS folders so both Switch 1
  (`program0`) and Switch 2 Edition (`program1`) launches load `libinject`.

## Repository Layout

- **`include/libinject.h` / `include/ounce_overlay.h`**: Public versioned C ABI (`LIBINJECT_ABI_VERSION == 2`).
- **`hook/`** (`hook/deploy/subsdk9`): `exlaunch-ounce` in-game host runtime:
  - `source/program/main.cpp`: NVN/Vulkan/HID hooks & ELF (`DT_HASH`/`DT_GNU_HASH`) symbol resolver.
  - `source/program/nvn_hud.cpp`: Module-agnostic NVN1 DMA compositor (SDR + HDR FP16).
  - `source/program/overlay_host.cpp`: Module registry, Dear ImGui 1.91.8 Base Hub, HUD canvas, Console ring buffer, and KV config store.
  - `source/program/builtin_mods.cpp`: System tabs (**Console**, **Inspector**, **kaiHEN Plugins**, **Overlay**).
  - `source/modules/mangohud_mod.cpp`: **MangoHud example module** built strictly on `include/libinject.h`.
- **`examples/sample_mod/sample_mod.c`**: Minimal C module demonstrating a tab, config, Console logging, and HUD badge.
- **`core/`** (`core/build/libmangohud_core.a`): Portable MangoHud config/stats core + host ASan/UBSan test suites (`core_test`, `test_overlay_api`).
- **`overlay/`**:
  - `build/mangohud.nso`: Optional resident `kaiHEN` plugin (`/kaihen/plugins/mangohud.nso`) for privileged hardware sensors (`clkrst`, `ts`, `fan`, `psm`) and SDMC config/log persistence.
  - `build/mangohud-overlay.nro`: `drako3d` (`GA10F`) Game Hook Manager & plugin config NRO.

## Build & Test

```sh
make -j$(nproc)
make test
```

## Writing a Module (No kaiHEN Plugin Required)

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
