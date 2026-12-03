# MangoHud overlay (`modules/mangohud/`)

Builds `modules/build/mangohud-overlay.nso`, the MangoHud FPS/frametime HUD and
menu tab. It uses the module SDK in `modules/sdk/` and the API in
`include/libinject.h`.

Copy it to `sdmc:/kaihen/modules/`. For CPU/GPU/RAM clocks, temperatures, fan,
battery and saved settings, also install `libinject-plugin.nso` in
`sdmc:/kaihen/plugins/`. Without the plugin you still get FPS and frametime
graphs. See [Installing](../../README.md#installing).
