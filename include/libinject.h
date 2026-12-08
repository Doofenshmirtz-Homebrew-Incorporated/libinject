// SPDX-License-Identifier: MIT
// libinject — CyberEngineTweaks-style General Switch 2 In-Game Overlay & Mod API.
//
// Drop-in public header for modules adding ImGui tabs, persistent config,
// in-game console logging, and always-on HUD overlays without writing a
// kaiHEN plugin.
#pragma once

#include "ounce_overlay.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LIBINJECT_ABI_VERSION OUNCE_OVERLAY_ABI_VERSION
#define LIBINJECT_MAX_MODULES OUNCE_OVERLAY_MAX_ENTRIES

typedef OunceEntryFlags       LibInjectModuleFlags;
typedef OunceHudCorner        LibInjectHudCorner;
typedef OunceButtonMask       LibInjectButtonMask;
typedef OunceFrameInfo        LibInjectFrameInfo;
typedef OunceTelemetry        LibInjectTelemetry;
typedef OunceOverlayEntryDesc LibInjectModuleDesc;
typedef OunceImGuiTable       LibInjectImGuiTable;
typedef OunceHudTable         LibInjectHudTable;
typedef OunceOverlaySysTable  LibInjectSysTable;
typedef OunceOverlayHookTable LibInjectHookTable;
typedef OunceOverlayCfgTable  LibInjectCfgTable;
typedef OunceClockDomain      LibInjectClockDomain;
typedef OuncePowerAction      LibInjectPowerAction;
typedef OuncePluginAction     LibInjectPluginAction;
typedef OunceSdDirEntry       LibInjectSdDirEntry;
typedef OunceOverlayCtrlTable LibInjectCtrlTable;
typedef OunceOverlayApi       LibInjectApi;
typedef OunceOverlayModMainFn LibInjectModMainFn;

/// Helper macro for sibling subsdk or compiled-in modules to auto-register a
/// tab/module on load via __attribute__((constructor)).
#define LIBINJECT_REGISTER_MODULE(fn_name)                                     \
    static void fn_name(const LibInjectApi* api);                              \
    __attribute__((constructor)) static void _libinject_ctor_##fn_name(void) { \
        const LibInjectApi* api = libinjectGetApi(LIBINJECT_ABI_VERSION);      \
        if (api)                                                               \
            fn_name(api);                                                      \
    }                                                                          \
    static void fn_name(const LibInjectApi* api)

#ifdef __cplusplus
}
#endif
