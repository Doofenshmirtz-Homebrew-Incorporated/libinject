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

/// Global VI2 overlay bridge (no subsdk9 game hook required):
/// polls HID input into Ultrahand/.ovl and blits its 448x720 RGBA4444 framebuffer
/// into a 1280x720 pitch-linear RGBA8888 surface.
bool ovlHostIsVisible();
void ovlHostPollGlobalInput(u64 buttons, s32 lx, s32 ly, s32 rx, s32 ry, bool toggle_pressed);
bool ovlHostBlitToRgba8888(uint32_t* dst, uint32_t dst_w, uint32_t dst_h, uint32_t dst_stride_px);

/// Tears down the .ovl runtime cleanly on plugin exit (no-op if never started).
void ovlHostShutdown();

} // namespace mangohud
