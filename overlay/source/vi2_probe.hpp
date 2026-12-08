// SPDX-License-Identifier: MIT
// Non-destructive Switch 2 VI2 global-overlay probe (vi2:v / vi2:m2 / nvdrv).
// Runs from an AppletType_None kaiHEN plugin using the inherited SM session
// without touching appletInitialize() or NAND.
#pragma once

#include <switch.h>

namespace mangohud {

using Vi2ProbeLogFn = void (*)(void* user, const char* line);

/// Probes Switch 2 VI2 global-overlay prerequisites (vi2:v selector 7 ->
/// IGrvisorSession -> cmd 101 IUserQuickSession, nvdrv -> cmd 301/303/304,
/// vi2:m2 unused selectors, and gsv:* SM availability), closing every handle
/// cleanly before returning.
void runVi2GlobalOverlayProbe(Vi2ProbeLogFn log_fn, void* log_user);

} // namespace mangohud
