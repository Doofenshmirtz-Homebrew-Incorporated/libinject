# Resident Helper Plugin & Manager (`overlay/`)

This directory builds two artifacts:

| Build output | Install path on SD card | Size | What it does |
| --- | --- | --- | --- |
| `overlay/build/libinject-plugin.nso` | `sdmc:/kaihen/plugins/libinject-plugin.nso` | ~119 KiB | Resident kaiHEN **plugin**: hardware telemetry (clocks, temps, fan, battery), `/kaihen/config/<mod_id>.ini` persistence, `/kaihen/logs/libinject-plugin.log`, and `kaihen.ini` `[modules]` editing. |
| `overlay/build/libinject-manager.nro` | `sdmc:/switch/libinject-manager.nro` | ~1.4 MiB | hbmenu app to toggle `/kaihen/modules/*.nso` overlays, LayeredFS auto-inject, and per-game hooks. |

## Plugin vs Drop-In Overlay

| File | Where it goes | Role |
| --- | --- | --- |
| `overlay/build/libinject-plugin.nso` (~119 KiB) | `sdmc:/kaihen/plugins/libinject-plugin.nso` | Background kaiHEN **plugin** (telemetry + SD config/logging backend shared by all `libinject` overlays). |
| `modules/build/mangohud-overlay.nso` (~6 KiB) | `sdmc:/kaihen/modules/mangohud-overlay.nso` | In-game **drop-in overlay** (draws the MangoHud HUD & tab inside games via `libinject`). |

To run MangoHud with full hardware telemetry and saved settings, install all three:
1. `hook/deploy/subsdk9` → `sdmc:/kaihen/libinject/subsdk9`
2. `overlay/build/libinject-plugin.nso` → `sdmc:/kaihen/plugins/libinject-plugin.nso`
3. `modules/build/mangohud-overlay.nso` → `sdmc:/kaihen/modules/mangohud-overlay.nso`

*(For backwards compatibility, `subsdk9` and `libinject-manager.nro` also fall back to connecting to an older `plugins/mangohud.nso` if `libinject-plugin.nso` is not present.)*

## Config & Log Paths

- Plugin config: `sdmc:/kaihen/config/libinject-plugin.cfg`
- Overlay/module configs: `sdmc:/kaihen/config/<mod_id>.ini` (e.g. `overlay.ini`, `mangohud.ini`)
- Plugin log: `sdmc:/kaihen/logs/libinject-plugin.log`
- Manager log: `sdmc:/kaihen/logs/libinject-manager.log`
