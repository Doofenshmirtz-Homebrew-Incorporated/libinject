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
/// Copies kaihen-overlay's toast panel (opaque RGBA4444, 720p pixels) into
/// dst when it changed since last_seq. out_reply->width == 0: no toasts.
uint32_t ovlloaderClientGetToastFrame(uint32_t last_seq, void* dst, size_t dst_size,
                                      OvlFrameReply* out_reply);

uint32_t ovlloaderClientLaunchOverlay(const char* path);

/// Shows (1), hides (0), or toggles (2) the kaihen-overlay Ultrahand visibility.
uint32_t ovlloaderClientSetVisible(uint32_t mode, uint32_t* out_active);

/// Registers an injected overlay/module with kaihen-overlay (deduped by id).
uint32_t ovlloaderClientRegisterApp(const char* id, const char* display_name,
                                    const char* badge_text, uint32_t flags,
                                    uint32_t* out_handle);

/// Unregisters a previously registered app handle from kaihen-overlay.
uint32_t ovlloaderClientUnregisterApp(uint32_t app_handle);

/// Updates live status text/visibility of a registered app in kaihen-overlay.
uint32_t ovlloaderClientUpdateAppStatus(uint32_t app_handle, const char* badge_text,
                                        bool visible);

/// Posts a PS5-style system toast notification through kaihen-overlay.
uint32_t ovlloaderClientNotify(const char* title, const char* body,
                               uint32_t style, uint32_t duration_ms);

#ifdef __cplusplus
}
#endif
