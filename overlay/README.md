# Resident Helper Plugin (`overlay/`)

This directory builds two artifacts:

| Build output | Install path on SD card | Size | What it does |
| --- | --- | --- | --- |
| `overlay/build/mangohud.nso` | `sdmc:/kaihen/plugins/mangohud.nso` | ~119 KiB | Resident kaiHEN plugin: hardware telemetry (clocks, temps, fan, battery), `/kaihen/config/<mod_id>.ini` persistence, `/kaihen/logs/mangohud-plugin.log`, and `kaihen.ini` `[modules]` editing. |
| `overlay/build/libinject-manager.nro` | `sdmc:/switch/libinject-manager.nro` | ~1.4 MiB | hbmenu app to toggle `/kaihen/modules/*.nso` overlays, LayeredFS auto-inject, and per-game hooks. |

## Important: Two Different `mangohud.nso` Files

Do **not** mix up the two `mangohud.nso` binaries produced by the build — they are completely different:

| File | Where it goes | Role |
| --- | --- | --- |
| `overlay/build/mangohud.nso` (~119 KiB) | `sdmc:/kaihen/plugins/mangohud.nso` | Background kaiHEN **plugin** (telemetry + SD config/logging backend for all `libinject` overlays). |
| `modules/build/mangohud.nso` (~6 KiB) | `sdmc:/kaihen/modules/mangohud.nso` | In-game **drop-in overlay** (draws the MangoHud HUD & tab inside games via `libinject`). |

To run MangoHud with full hardware telemetry and saved settings, install **both**:
1. `overlay/build/mangohud.nso` → `sdmc:/kaihen/plugins/mangohud.nso`
2. `modules/build/mangohud.nso` → `sdmc:/kaihen/modules/mangohud.nso`
3. `hook/deploy/subsdk9` → `sdmc:/kaihen/libinject/subsdk9`

## Config & Log Paths

- Plugin config: `sdmc:/kaihen/config/mangohud-plugin.cfg`
- Overlay/module configs: `sdmc:/kaihen/config/<mod_id>.ini` (e.g. `overlay.ini`, `mangohud.ini`)
- Plugin log: `sdmc:/kaihen/logs/mangohud-plugin.log`
- Manager log: `sdmc:/kaihen/logs/libinject-manager.log`
