// SPDX-License-Identifier: MIT
// Embedded Tesla/Ultrahand (.ovl) host inside libinject-plugin.nso.
// Stays 100% idle (zero heap, zero threads, zero extra services) until
// libinject (subsdk9) actually requests an .ovl launch.
#pragma once

#include <kaihen/plugin.h>
#include <switch.h>
#include <cstddef>

namespace mangohud {

using OvlLogFn = void (*)(void* user, const char* line);

/// Registers an optional line logger (e.g. plugin_main's logPlugin).
void ovlHostSetLogger(OvlLogFn fn, void* user);

/// Handles OvlLoaderCmd_{GetState, GetFramebuffer, LaunchOverlay, SetVisible}.
Result ovlHostHandleCommand(u32 command_id, const void* input, size_t input_size,
                            void* output, size_t* output_size,
                            PluginServiceBuffers* buffers);

/// Tears down the .ovl runtime cleanly on plugin exit (no-op if never started).
void ovlHostShutdown();

} // namespace mangohud
