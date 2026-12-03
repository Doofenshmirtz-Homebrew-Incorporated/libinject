// SPDX-License-Identifier: MIT
// Built-in libinject system tabs (built strictly on the public libinject.h C ABI):
//   1. MangoHud          (example module: hook/source/modules/mangohud_mod.cpp)
//   2. Console           (in-game live log viewer for all modules, no kaiHEN plugin needed)
//   3. kaiHEN Plugins    (auto-bridged live settings for running kaiHEN plugins, optional)
//   4. Module Inspector  (live PID, swapchain, RAM bar, loaded MOD0 modules)
//   5. Overlay Settings  (ABI info, module count, hotkeys, close button)
#pragma once

#include "../../../include/libinject.h"

namespace ounce_overlay {

/// Registers the built-in system tabs and the MangoHud example module.
/// Set include_kaihen_plugins = false in Linux host unit tests.
void registerBuiltinEntries(const OunceOverlayApi* api, bool include_kaihen_plugins = true);

} // namespace ounce_overlay
