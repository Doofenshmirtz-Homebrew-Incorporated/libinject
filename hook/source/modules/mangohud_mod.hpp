// SPDX-License-Identifier: MIT
// Example libinject module: MangoHud performance HUD + settings tab.
// Implemented strictly against the public C ABI (include/libinject.h) with zero
// direct dependencies on NVN, Dear ImGui internals, or kaiHEN plugins.
#pragma once

#include "../../../include/libinject.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Registers the MangoHud example module into a libinject host.
void libinjectRegisterMangoHudModule(const LibInjectApi* api);

#ifdef __cplusplus
}
#endif
