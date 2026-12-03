# libinject Manager and plugin (`overlay/`)

Builds two files:

- `overlay/build/libinject-manager.nro`: hbmenu app that turns overlays on/off,
  toggles auto-inject and installs `subsdk9` per game. Goes in `sdmc:/switch/`.
- `overlay/build/libinject-plugin.nso`: background kaiHEN plugin that reads
  clocks, temperatures, fan and battery, and saves overlay settings and logs to
  the SD card. Goes in `sdmc:/kaihen/plugins/`.

The plugin is not an overlay: overlays like `mangohud-overlay.nso` go in
`sdmc:/kaihen/modules/` instead. See [Installing](../README.md#installing).

If `libinject-plugin.nso` is missing, `subsdk9` and the manager fall back to an
older `plugins/mangohud.nso` if there is one.

## Config and log files

- Plugin config: `sdmc:/kaihen/config/libinject-plugin.cfg`
- Overlay settings: `sdmc:/kaihen/config/<mod_id>.ini` (e.g. `overlay.ini`, `mangohud.ini`)
- Plugin log: `sdmc:/kaihen/logs/libinject-plugin.log`
- Manager log: `sdmc:/kaihen/logs/libinject-manager.log`
