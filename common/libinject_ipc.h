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
    MangoHudCmd_GetMouse            = 10,
    MangoHudCmd_SetClockMhz         = 11,
    MangoHudCmd_GetBrightness       = 12,
    MangoHudCmd_SetBrightness       = 13,
    MangoHudCmd_PowerAction         = 14,
    MangoHudCmd_PluginAction        = 15,
    MangoHudCmd_SdListDir           = 16,
    MangoHudCmd_SdReadText          = 17,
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

/// Switch 2 Joy-Con 2 (nmouse) / USB mouse pointer snapshot from libinject-plugin.nso.
typedef struct MangoHudMouseState {
    int32_t  x;        ///< Pointer X in [0, range_w)
    int32_t  y;        ///< Pointer Y in [0, range_h)
    int32_t  delta_x;  ///< Accumulated X movement since previous GetMouse
    int32_t  delta_y;  ///< Accumulated Y movement since previous GetMouse
    int32_t  wheel_y;  ///< Accumulated vertical scroll since previous GetMouse
    uint32_t buttons;  ///< HidMouseButton bitmask (bit0=Left, bit1=Right, bit2=Middle)
    uint16_t range_w;  ///< Pointer range width (e.g. 1920)
    uint16_t range_h;  ///< Pointer range height (e.g. 1080)
    uint8_t  active;   ///< 1 if an nmouse or USB mouse device is connected/active
    uint8_t  reserved[3];
} MangoHudMouseState;

typedef enum MangoHudClockDomain {
    MangoHudClockDomain_Cpu = 0,
    MangoHudClockDomain_Gpu = 1,
    MangoHudClockDomain_Emc = 2,
} MangoHudClockDomain;

/// Clock override request (mhz == 0 restores initial stock rate).
typedef struct MangoHudClockReq {
    uint32_t domain; ///< MangoHudClockDomain
    uint32_t mhz;    ///< Target frequency in MHz (0 = stock)
} MangoHudClockReq;

typedef enum MangoHudPowerAction {
    MangoHudPowerAction_Sleep    = 0,
    MangoHudPowerAction_Reboot   = 1,
    MangoHudPowerAction_Shutdown = 2,
} MangoHudPowerAction;

typedef enum MangoHudPluginAction {
    MangoHudPluginAction_Start   = 1,
    MangoHudPluginAction_Stop    = 2,
    MangoHudPluginAction_Restart = 3,
} MangoHudPluginAction;

typedef struct MangoHudPluginActionReq {
    char     name[48];
    uint32_t action; ///< MangoHudPluginAction
} MangoHudPluginActionReq;

/// SDMC read-only directory listing request (NEVER touches NAND).
typedef struct MangoHudSdListReq {
    char     path[96];
    uint32_t offset;
} MangoHudSdListReq;

typedef struct MangoHudSdDirEntry {
    char     name[64];
    uint64_t size;
    uint8_t  is_dir;
    uint8_t  reserved[7];
} MangoHudSdDirEntry;

typedef struct MangoHudSdListReply {
    uint32_t count;
    uint32_t total;
} MangoHudSdListReply;

/// SDMC read-only text slice request (NEVER touches NAND).
typedef struct MangoHudSdReadReq {
    char     path[96];
    uint64_t offset;
} MangoHudSdReadReq;

typedef struct MangoHudSdReadReply {
    uint32_t bytes_read;
    uint32_t eof;
    uint64_t file_size;
} MangoHudSdReadReply;

#ifdef __cplusplus
static_assert(sizeof(MangoHudFrameSample) == 44 + 4, "MangoHudFrameSample layout");
static_assert(sizeof(MangoHudTelemetry) == 40, "MangoHudTelemetry layout");
static_assert(sizeof(MangoHudMouseState) == 32, "MangoHudMouseState layout");
static_assert(sizeof(MangoHudClockReq) == 8, "MangoHudClockReq layout");
static_assert(sizeof(MangoHudPluginActionReq) == 52, "MangoHudPluginActionReq layout");
static_assert(sizeof(MangoHudSdListReq) == 100, "MangoHudSdListReq layout");
static_assert(sizeof(MangoHudSdDirEntry) == 80, "MangoHudSdDirEntry layout");
static_assert(sizeof(MangoHudSdListReply) == 8, "MangoHudSdListReply layout");
static_assert(sizeof(MangoHudSdReadReq) == 104, "MangoHudSdReadReq layout");
static_assert(sizeof(MangoHudSdReadReply) == 16, "MangoHudSdReadReply layout");
#else
_Static_assert(sizeof(MangoHudFrameSample) == 48, "MangoHudFrameSample layout");
_Static_assert(sizeof(MangoHudTelemetry) == 40, "MangoHudTelemetry layout");
_Static_assert(sizeof(MangoHudMouseState) == 32, "MangoHudMouseState layout");
_Static_assert(sizeof(MangoHudClockReq) == 8, "MangoHudClockReq layout");
_Static_assert(sizeof(MangoHudPluginActionReq) == 52, "MangoHudPluginActionReq layout");
_Static_assert(sizeof(MangoHudSdListReq) == 100, "MangoHudSdListReq layout");
_Static_assert(sizeof(MangoHudSdDirEntry) == 80, "MangoHudSdDirEntry layout");
_Static_assert(sizeof(MangoHudSdListReply) == 8, "MangoHudSdListReply layout");
_Static_assert(sizeof(MangoHudSdReadReq) == 104, "MangoHudSdReadReq layout");
_Static_assert(sizeof(MangoHudSdReadReply) == 16, "MangoHudSdReadReply layout");
#endif

#ifdef __cplusplus
}
#endif
