# MangoHud Drop-In Overlay (`modules/mangohud/`)

Builds the standalone in-game MangoHud overlay (`modules/build/mangohud.nso`, ~6 KiB) using the freestanding `modules/sdk/` and public `include/libinject.h` API.

## Important: Do Not Mix Up the Two `mangohud.nso` Files

| File | Install path on SD card | Size | Role |
| --- | --- | --- | --- |
| `modules/build/mangohud.nso` | `sdmc:/kaihen/modules/mangohud.nso` | ~6 KiB | **In-game drop-in overlay** (loaded into games by LayeredFS alongside `/kaihen/libinject/subsdk9`; draws the FPS/frametime HUD and MangoHud menu tab). |
| `overlay/build/mangohud.nso` | `sdmc:/kaihen/plugins/mangohud.nso` | ~119 KiB | **Resident kaiHEN plugin** (provides hardware sensors — CPU/GPU/RAM clocks, temps, fan, battery — and saves `/kaihen/config/<mod_id>.ini`). |

Install **both** into their respective folders (`modules/` and `plugins/`) for full MangoHud HUD + live hardware sensors + persistent settings. Without the plugin in `plugins/`, the overlay still renders FPS and frametime graphs, just without hardware sensor readouts or saved config.
