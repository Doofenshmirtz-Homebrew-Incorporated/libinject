// SPDX-License-Identifier: MIT
// C bridge for libinject (subsdk9) to communicate with the Switch 2
// nx-ovlloader kaiHEN plugin (/kaihen/plugins/nx-ovlloader.nso).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../../../common/ovlloader_ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Connects to /kaihen/plugins/nx-ovlloader.nso via ldr:ro -> HEN -> OpenPlugin.
uint32_t ovlloaderClientConnect(void);

/// Closes the cached nx-ovlloader session so a subsequent connect opens fresh.
void ovlloaderClientDisconnect(void);

/// Asks HEN to restart /kaihen/plugins/nx-ovlloader.nso in-place (no hbmenu needed).
uint32_t ovlloaderClientRestartPlugin(void);

/// Returns true if currently connected to nx-ovlloader.nso.
bool ovlloaderClientIsConnected(void);

/// Exchanges HID input state and retrieves display/loader status.
uint32_t ovlloaderClientGetState(const OvlInputState* in, OvlDisplayState* out);

/// Fetches the latest dirty framebuffer into dst (HIPC MapAlias Out buffer).
uint32_t ovlloaderClientGetFramebuffer(uint32_t last_seq, void* dst, size_t dst_size,
                                       OvlFrameReply* out_reply);

/// Requests nx-ovlloader to launch or switch to a specific .ovl file path.
uint32_t ovlloaderClientLaunchOverlay(const char* path);

/// Shows (1), hides (0), or toggles (2) the nx-ovlloader overlay visibility.
uint32_t ovlloaderClientSetVisible(uint32_t mode, uint32_t* out_active);

#ifdef __cplusplus
}
#endif
