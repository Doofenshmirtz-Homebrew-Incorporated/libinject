// SPDX-License-Identifier: MIT
// Shared IPC protocol between the exlaunch-ounce subsdk9 hook (inside a retail
// Switch 2 game) and the resident MangoHud kaiHEN plugin / drako3d overlay.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MANGOHUD_SERVICE_NAME "mnghud"

typedef enum MangoHudCmd {
    MangoHudCmd_SubmitFrame         = 1,
    MangoHudCmd_GetTelemetry        = 2,
    MangoHudCmd_ResetSession        = 3,
    MangoHudCmd_LogText             = 4,
    MangoHudCmd_GetButtons          = 5,
    MangoHudCmd_CfgGetInt           = 6,
    MangoHudCmd_CfgSetInt           = 7,
    MangoHudCmd_LayeredFsGetModules = 8,
    MangoHudCmd_LayeredFsSetModules = 9,
} MangoHudCmd;

#define MANGOHUD_LFS_MOD_ATTACH    (1u << 0) ///< [modules] attach in kaihen.ini
#define MANGOHUD_LFS_MOD_LIBINJECT (1u << 1) ///< [modules] libinject in kaihen.ini
#define MANGOHUD_LFS_MOD_DROPIN    (1u << 2) ///< [modules] dropin in kaihen.ini

typedef struct MangoHudCfgReq {
    char    mod_id[24];
    char    key[24];
    int32_t value; ///< default_val on GetInt, new value on SetInt
} MangoHudCfgReq;

typedef enum MangoHudApi {
    MangoHudApi_Unknown = 0,
    MangoHudApi_Nvn1    = 1,
    MangoHudApi_Nvn2    = 2,
    MangoHudApi_Vulkan  = 3,
    MangoHudApi_OpenGL  = 4,
    MangoHudApi_Drako3d = 5,
} MangoHudApi;

/// One frame timing + game state sample sent from the hooked Present call.
typedef struct MangoHudFrameSample {
    uint64_t timestamp_ticks; ///< ARM generic timer tick (cntpct_el0)
    uint64_t program_id;      ///< Active game program ID (0 if unknown)
    uint64_t mem_used_bytes;  ///< Game process used memory (svcGetInfo)
    uint64_t mem_total_bytes; ///< Game process memory limit (svcGetInfo)
    uint32_t frametime_us;    ///< Delta from previous Present in microseconds
    uint16_t width;           ///< Swapchain width (0 if unknown)
    uint16_t height;          ///< Swapchain height (0 if unknown)
    uint8_t  api;             ///< MangoHudApi
    uint8_t  docked;          ///< 1 = docked, 0 = handheld, 2 = unknown
    uint16_t reserved;
} MangoHudFrameSample;

/// Hardware telemetry snapshot collected by the privileged kaiHEN plugin.
typedef struct MangoHudTelemetry {
    uint32_t cpu_mhz;          ///< CPU clock in MHz (0 if unavailable)
    uint32_t gpu_mhz;          ///< GPU clock in MHz (0 if unavailable)
    uint32_t emc_mhz;          ///< Memory/EMC clock in MHz (0 if unavailable)
    int32_t  soc_temp_mc;      ///< SoC temperature in milli-Celsius (INT32_MIN = N/A)
    int32_t  pcb_temp_mc;      ///< PCB temperature in milli-Celsius (INT32_MIN = N/A)
    int32_t  skin_temp_mc;     ///< Skin temperature in milli-Celsius (INT32_MIN = N/A)
    uint16_t fan_duty_permille;///< Fan duty in 0..1000 (0xFFFF = N/A)
    uint16_t battery_permille; ///< Battery charge in 0..1000 (0xFFFF = N/A)
    int32_t  power_mw;         ///< Battery power draw in mW (INT32_MIN = N/A)
    uint16_t cpu_load_permille;///< Overall CPU load 0..1000 (0xFFFF = N/A)
    uint16_t gpu_load_permille;///< GPU busy load 0..1000 (0xFFFF = N/A)
    uint8_t  charging;         ///< 1 = charging, 0 = discharging, 2 = unknown
    uint8_t  valid_mask;       ///< Bitmask of MANGOHUD_TEL_VALID_*
    uint16_t reserved;
} MangoHudTelemetry;

#define MANGOHUD_TEL_VALID_CLOCKS   (1u << 0)
#define MANGOHUD_TEL_VALID_TEMPS    (1u << 1)
#define MANGOHUD_TEL_VALID_FAN      (1u << 2)
#define MANGOHUD_TEL_VALID_BATTERY  (1u << 3)
#define MANGOHUD_TEL_VALID_LOAD     (1u << 4)

#define MANGOHUD_TEMP_NA            ((int32_t)0x80000000u)
#define MANGOHUD_U16_NA             ((uint16_t)0xFFFFu)

#ifdef __cplusplus
static_assert(sizeof(MangoHudFrameSample) == 44 + 4, "MangoHudFrameSample layout");
static_assert(sizeof(MangoHudTelemetry) == 40, "MangoHudTelemetry layout");
#else
_Static_assert(sizeof(MangoHudFrameSample) == 48, "MangoHudFrameSample layout");
_Static_assert(sizeof(MangoHudTelemetry) == 40, "MangoHudTelemetry layout");
#endif

#ifdef __cplusplus
}
#endif
