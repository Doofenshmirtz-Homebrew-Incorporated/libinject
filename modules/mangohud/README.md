# MangoHud Drop-In Overlay (`modules/mangohud/`)

Builds the standalone in-game MangoHud overlay (`modules/build/mangohud-overlay.nso`, ~6 KiB) using the freestanding `modules/sdk/` and public `include/libinject.h` API.

## Plugin vs Drop-In Overlay

| File | Install path on SD card | Size | Role |
| --- | --- | --- | --- |
| `modules/build/mangohud-overlay.nso` | `sdmc:/kaihen/modules/mangohud-overlay.nso` | ~6 KiB | **In-game drop-in overlay** (loaded into games by LayeredFS alongside `/kaihen/libinject/subsdk9`; draws the FPS/frametime HUD and MangoHud menu tab). |
| `overlay/build/libinject-plugin.nso` | `sdmc:/kaihen/plugins/libinject-plugin.nso` | ~119 KiB | **Resident kaiHEN plugin** (provides hardware sensors — CPU/GPU/RAM clocks, temps, fan, battery — and saves `/kaihen/config/<mod_id>.ini`). |

Install **both** into their respective folders (`modules/` and `plugins/`) for full MangoHud HUD + live hardware sensors + persistent settings. Without `libinject-plugin.nso` in `plugins/`, the overlay still renders FPS and frametime graphs, just without hardware sensor readouts or saved config.
