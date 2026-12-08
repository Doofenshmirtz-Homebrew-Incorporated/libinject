// SPDX-License-Identifier: MIT
// C bridge for the exlaunch-ounce subsdk9 module to communicate with the
// resident mangohud.nso kaiHEN plugin and auto-bridged kaiHEN plugins.
// Uses only standard C types so exlaunch's C++ headers never see libounce headers.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../../../common/libinject_ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OUNCE_MAX_BRIDGED_PLUGINS 8
#define OUNCE_MAX_BRIDGED_OPTIONS 16

typedef struct OunceBridgedOption {
    char    key[24];
    char    label[32];
    uint8_t type;   ///< 0 = Bool, 1 = Int
    uint8_t value;
    uint8_t min_val;
    uint8_t max_val;
    uint8_t step;
} OunceBridgedOption;

typedef struct OunceBridgedPlugin {
    char               name[56];
    char               reg_name[32];
    OunceBridgedOption options[OUNCE_MAX_BRIDGED_OPTIONS];
    int                option_count;
} OunceBridgedPlugin;

/// Connects to /kaihen/plugins/mangohud.nso via ldr:ro -> HEN -> OpenPlugin.
uint32_t mangohudClientConnect(void);

/// Sends one MangoHudFrameSample to the resident mangohud plugin.
uint32_t mangohudClientSubmitFrame(const MangoHudFrameSample* sample);

/// Notifies the plugin that a new game session started.
uint32_t mangohudClientResetSession(void);

/// Sends a short diagnostic line (up to 63 chars) to mangohud-plugin.log.
uint32_t mangohudClientLog(const char* text);

/// Fetches the latest MangoHudTelemetry snapshot from mangohud.nso.
uint32_t mangohudClientGetTelemetry(MangoHudTelemetry* out);

/// Reads the current combined controller button bitmask from libinject-plugin.nso.
uint32_t mangohudClientGetButtons(uint64_t* out_buttons);

/// Reads Switch 2 Joy-Con 2 (nmouse) / USB mouse state from libinject-plugin.nso.
uint32_t mangohudClientGetMouse(MangoHudMouseState* out_mouse);

/// Reads/writes a persisted integer config key in sdmc:/kaihen/config/<mod_id>.ini.
bool mangohudClientCfgGetInt(const char* mod_id, const char* key, int32_t default_val, int32_t* out_val);
bool mangohudClientCfgSetInt(const char* mod_id, const char* key, int32_t val);

/// Reads/writes [modules] flags (MANGOHUD_LFS_MOD_*) in sdmc:/kaihen/config/kaihen.ini.
bool mangohudClientGetLayeredFsModules(uint32_t* out_mask);
bool mangohudClientSetLayeredFsModules(uint32_t mask);

/// Privileged Switch 2 controls (ABI v3) routed via libinject-plugin.nso or HEN.
bool    mangohudClientSetClockMhz(uint32_t domain, uint32_t mhz, uint32_t* out_actual_mhz);
bool    mangohudClientGetBrightness(float* out_val);
bool    mangohudClientSetBrightness(float val);
bool    mangohudClientPowerAction(uint32_t action);
uint32_t mangohudClientRunPluginAction(const char* plugin_name, uint32_t action);
int32_t mangohudClientSdListDir(const char* path, uint32_t offset,
                                MangoHudSdDirEntry* out_entries, uint32_t max_entries,
                                uint32_t* out_total);
int32_t mangohudClientSdReadText(const char* path, uint64_t offset,
                                 char* out_buf, size_t buf_size,
                                 uint64_t* out_file_size);

/// Enumerates all running kaiHEN plugins exposing KaihenPluginSettings.
int  mangohudClientListKaihenPlugins(OunceBridgedPlugin* out_plugins, int max_plugins);

/// Sets a live setting on any running kaiHEN plugin by registered name.
bool mangohudClientSetKaihenPluginSetting(const char* reg_name, const char* key, uint8_t value);

/// Queries the current process's used/total memory via svcGetInfo.
void mangohudClientQueryMemory(uint64_t* out_used, uint64_t* out_total);

/// Queries the current process's program ID via svcGetInfo.
uint64_t mangohudClientQueryProgramId(void);

#ifdef __cplusplus
}
#endif
