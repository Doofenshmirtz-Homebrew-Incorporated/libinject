// SPDX-License-Identifier: MIT
#include "telemetry.hpp"

#include <switch.h>
#include <cstring>

namespace mangohud {

namespace {

ClkrstSession  g_cpu_clk{};
ClkrstSession  g_gpu_clk{};
ClkrstSession  g_emc_clk{};
FanController  g_fan_ctrl{};
TsSession      g_ts_pcb{};
TsSession      g_ts_soc{};
bool           g_has_ts_pcb = false;
bool           g_has_ts_soc = false;
Service        g_nvdrv_srv{};
TransferMemory g_nvdrv_tmem{};
bool           g_nvdrv_tmem_ok = false;

Result nvdrvLegacyOpen(const char* path, s32* out_fd) {
    struct { s32 fd; s32 err; } out = { -1, -1 };
    const Result rc = serviceDispatchOut(&g_nvdrv_srv, 0, out,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
        .buffers      = { { path, std::strlen(path) } },
    );
    if (R_FAILED(rc)) return rc;
    if (out.err != 0 || out.fd < 0)
        return MAKERESULT(Module_Libnx, LibnxError_IoError);
    *out_fd = out.fd;
    return 0;
}

Result nvdrvLegacyIoctlOut(s32 fd, u32 request, void* out_buf, size_t out_sz) {
    const struct { s32 fd; u32 request; } in = { fd, request };
    s32 nv_err = -1;
    const Result rc = serviceDispatchInOut(&g_nvdrv_srv, 1, in, nv_err,
        .buffer_attrs = {
            SfBufferAttr_In  | SfBufferAttr_HipcAutoSelect,
            SfBufferAttr_Out | SfBufferAttr_HipcAutoSelect,
        },
        .buffers = {
            { out_buf, out_sz },
            { out_buf, out_sz },
        },
    );
    if (R_FAILED(rc)) return rc;
    return (nv_err == 0) ? 0 : MAKERESULT(Module_Libnx, LibnxError_IoError);
}

void nvdrvLegacyClose(s32 fd) {
    s32 nv_err = 0;
    serviceDispatchInOut(&g_nvdrv_srv, 2, fd, nv_err);
}

} // namespace

void TelemetrySampler::initialize() {
    if (R_SUCCEEDED(clkrstInitialize())) {
        m_has_clkrst = true;
        m_has_cpu_sess = R_SUCCEEDED(clkrstOpenSession(&g_cpu_clk, PcvModuleId_CpuBus, 3));
        m_has_gpu_sess = R_SUCCEEDED(clkrstOpenSession(&g_gpu_clk, PcvModuleId_GPU, 3));
        m_has_emc_sess = R_SUCCEEDED(clkrstOpenSession(&g_emc_clk, PcvModuleId_EMC, 3));
    }
    if (R_SUCCEEDED(tsInitialize())) {
        m_has_ts = true;
        // Switch 2 ptm.prod only exposes ts root cmd 4 (OpenSession) -> child cmd 4 (f32).
        // Per libnx ts.h: LocationInternal (0x41000001) = PCB, LocationExternal (0x41000002) = SoC.
        g_has_ts_pcb = R_SUCCEEDED(tsOpenSession(&g_ts_pcb, TsDeviceCode_LocationInternal));
        g_has_ts_soc = R_SUCCEEDED(tsOpenSession(&g_ts_soc, TsDeviceCode_LocationExternal));
    }
    if (R_SUCCEEDED(tcInitialize()))
        m_has_tc = true;
    if (R_SUCCEEDED(fanInitialize())) {
        m_has_fan = true;
        m_has_fan_ctrl = R_SUCCEEDED(fanOpenController(&g_fan_ctrl, 0x3D000001));
    }
    if (R_SUCCEEDED(psmInitialize()))
        m_has_psm = true;

    // Open legacy nvdrv:t / nvdrv:s directly (bypassing libounce's nvInitialize()
    // which opens game-only GSV1) to query /dev/nvhost-ctrl-gpu GPU load.
    Result nv_rc = smGetService(&g_nvdrv_srv, "nvdrv:t");
    if (R_FAILED(nv_rc))
        nv_rc = smGetService(&g_nvdrv_srv, "nvdrv:s");
    if (R_SUCCEEDED(nv_rc)) {
        if (R_SUCCEEDED(tmemCreate(&g_nvdrv_tmem, 0x1000, Perm_None))) {
            g_nvdrv_tmem_ok = true;
            const u32 tmem_sz = 0x1000;
            s32 nv_err = -1;
            nv_rc = serviceDispatchInOut(&g_nvdrv_srv, 3, tmem_sz, nv_err,
                .in_num_handles = 2,
                .in_handles = { CUR_PROCESS_HANDLE, g_nvdrv_tmem.handle },
            );
            if (R_SUCCEEDED(nv_rc) && nv_err == 0) {
                s32 fd = -1;
                if (R_SUCCEEDED(nvdrvLegacyOpen("/dev/nvhost-ctrl-gpu", &fd))) {
                    m_gpu_fd = static_cast<uint32_t>(fd);
                    m_has_nv = true;
                }
            }
        }
        if (!m_has_nv) {
            serviceClose(&g_nvdrv_srv);
            if (g_nvdrv_tmem_ok) {
                tmemClose(&g_nvdrv_tmem);
                g_nvdrv_tmem_ok = false;
            }
        }
    }

    m_prev_wall_ticks = armGetSystemTick();
    u64 idle = 0;
    if (R_SUCCEEDED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, -1)))
        m_prev_idle_ticks = idle;
}

void TelemetrySampler::shutdown() {
    if (m_has_cpu_sess) clkrstCloseSession(&g_cpu_clk);
    if (m_has_gpu_sess) clkrstCloseSession(&g_gpu_clk);
    if (m_has_emc_sess) clkrstCloseSession(&g_emc_clk);
    if (m_has_clkrst)   clkrstExit();
    if (g_has_ts_pcb) { tsSessionClose(&g_ts_pcb); g_has_ts_pcb = false; }
    if (g_has_ts_soc) { tsSessionClose(&g_ts_soc); g_has_ts_soc = false; }
    if (m_has_ts)       tsExit();
    if (m_has_tc)       tcExit();
    if (m_has_fan_ctrl) fanControllerClose(&g_fan_ctrl);
    if (m_has_fan)      fanExit();
    if (m_has_psm)      psmExit();
    if (m_has_nv) {
        nvdrvLegacyClose(static_cast<s32>(m_gpu_fd));
        serviceClose(&g_nvdrv_srv);
        if (g_nvdrv_tmem_ok) {
            tmemClose(&g_nvdrv_tmem);
            g_nvdrv_tmem_ok = false;
        }
    }

    m_has_clkrst = m_has_ts = m_has_tc = m_has_fan = m_has_psm = m_has_nv = false;
    m_has_cpu_sess = m_has_gpu_sess = m_has_emc_sess = m_has_fan_ctrl = false;
    m_gpu_fd = 0;
}

void TelemetrySampler::sample(MangoHudTelemetry& out) {
    std::memset(&out, 0, sizeof(out));
    out.soc_temp_mc       = MANGOHUD_TEMP_NA;
    out.pcb_temp_mc       = MANGOHUD_TEMP_NA;
    out.skin_temp_mc      = MANGOHUD_TEMP_NA;
    out.fan_duty_permille = MANGOHUD_U16_NA;
    out.battery_permille  = MANGOHUD_U16_NA;
    out.power_mw          = MANGOHUD_TEMP_NA;
    out.cpu_load_permille = MANGOHUD_U16_NA;
    out.gpu_load_permille = MANGOHUD_U16_NA;
    out.charging          = 2;

    if (m_has_clkrst) {
        u32 hz = 0;
        if (m_has_cpu_sess && R_SUCCEEDED(clkrstGetClockRate(&g_cpu_clk, &hz))) {
            out.cpu_mhz = hz / 1000000u;
            out.valid_mask |= MANGOHUD_TEL_VALID_CLOCKS;
        }
        if (m_has_gpu_sess && R_SUCCEEDED(clkrstGetClockRate(&g_gpu_clk, &hz))) {
            out.gpu_mhz = hz / 1000000u;
            out.valid_mask |= MANGOHUD_TEL_VALID_CLOCKS;
        }
        if (m_has_emc_sess && R_SUCCEEDED(clkrstGetClockRate(&g_emc_clk, &hz))) {
            out.emc_mhz = hz / 1000000u;
            out.valid_mask |= MANGOHUD_TEL_VALID_CLOCKS;
        }
    }

    if (m_has_ts) {
        float temp_f = 0.0f;
        if (g_has_ts_soc && R_SUCCEEDED(tsSessionGetTemperature(&g_ts_soc, &temp_f))) {
            out.soc_temp_mc = static_cast<int32_t>(temp_f * 1000.0f);
            out.valid_mask |= MANGOHUD_TEL_VALID_TEMPS;
        }
        if (g_has_ts_pcb && R_SUCCEEDED(tsSessionGetTemperature(&g_ts_pcb, &temp_f))) {
            out.pcb_temp_mc = static_cast<int32_t>(temp_f * 1000.0f);
            out.valid_mask |= MANGOHUD_TEL_VALID_TEMPS;
        }
        // Legacy fallback if sessions didn't open on older firmware
        if (!g_has_ts_soc && !g_has_ts_pcb) {
            s32 temp_c = 0;
            if (R_SUCCEEDED(tsGetTemperature(TsLocation_External, &temp_c))) {
                out.soc_temp_mc = temp_c * 1000;
                out.valid_mask |= MANGOHUD_TEL_VALID_TEMPS;
            }
            if (R_SUCCEEDED(tsGetTemperature(TsLocation_Internal, &temp_c))) {
                out.pcb_temp_mc = temp_c * 1000;
                out.valid_mask |= MANGOHUD_TEL_VALID_TEMPS;
            }
        }
    }

    if (m_has_tc) {
        s32 skin_mc = 0;
        if (R_SUCCEEDED(tcGetSkinTemperatureMilliC(&skin_mc))) {
            out.skin_temp_mc = skin_mc;
            out.valid_mask |= MANGOHUD_TEL_VALID_TEMPS;
        }
    }

    if (m_has_nv) {
        // NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD (0x8004471A, verified in Switch 2
        // nvservices /dev/nvhost-ctrl-gpu dispatcher 0x5d3d0): returns 0..1000 permille.
        constexpr u32 kNvgpuIoctlGetGpuLoad = 0x8004471Au;
        u32 gpu_load = 0;
        if (R_SUCCEEDED(nvdrvLegacyIoctlOut(static_cast<s32>(m_gpu_fd),
                                            kNvgpuIoctlGetGpuLoad,
                                            &gpu_load, sizeof(gpu_load)))) {
            if (gpu_load > 1000u) gpu_load = 1000u;
            out.gpu_load_permille = static_cast<uint16_t>(gpu_load);
            out.valid_mask |= MANGOHUD_TEL_VALID_LOAD;
        }
    }

    if (m_has_fan_ctrl) {
        float rot = 0.0f;
        if (R_SUCCEEDED(fanControllerGetRotationSpeedLevel(&g_fan_ctrl, &rot))) {
            if (rot < 0.0f) rot = 0.0f;
            if (rot > 1.0f) rot = 1.0f;
            out.fan_duty_permille = static_cast<uint16_t>(rot * 1000.0f);
            out.valid_mask |= MANGOHUD_TEL_VALID_FAN;
        }
    }

    if (m_has_psm) {
        u32 charge = 0;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) {
            out.battery_permille = static_cast<uint16_t>(charge * 10u);
            out.valid_mask |= MANGOHUD_TEL_VALID_BATTERY;
        }
        PsmChargerType charger = PsmChargerType_Unconnected;
        if (R_SUCCEEDED(psmGetChargerType(&charger))) {
            out.charging = (charger != PsmChargerType_Unconnected) ? 1 : 0;
            out.valid_mask |= MANGOHUD_TEL_VALID_BATTERY;
        }
        // Switch 2 ptm.prod PSM root cmd 17 -> 84-byte power-state snapshot
        // (+0x38 PowerSupplyVoltage mV, +0x3c PowerSupplyCurrent mA).
        uint8_t psm_snap[84] = {};
        if (R_SUCCEEDED(serviceDispatchOut(psmGetServiceSession(), 17, psm_snap))) {
            uint32_t v_mv = 0, i_ma = 0;
            std::memcpy(&v_mv, psm_snap + 0x38, 4);
            std::memcpy(&i_ma, psm_snap + 0x3c, 4);
            if (v_mv > 0 && i_ma > 0) {
                out.power_mw = static_cast<int32_t>((static_cast<uint64_t>(v_mv) * i_ma) / 1000ULL);
                out.valid_mask |= MANGOHUD_TEL_VALID_BATTERY;
            }
        }
    }

    // Approximate CPU load from idle tick delta when allowed by kernel.
    u64 idle = 0;
    const uint64_t now_wall = armGetSystemTick();
    if (R_SUCCEEDED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, -1))) {
        const uint64_t d_wall = now_wall - m_prev_wall_ticks;
        const uint64_t d_idle = idle - m_prev_idle_ticks;
        m_prev_wall_ticks = now_wall;
        m_prev_idle_ticks = idle;
        if (d_wall > 0) {
            const uint64_t busy = d_wall > d_idle ? (d_wall - d_idle) : 0;
            uint64_t pm = (busy * 1000ULL) / d_wall;
            if (pm > 1000ULL) pm = 1000ULL;
            out.cpu_load_permille = static_cast<uint16_t>(pm);
            out.valid_mask |= MANGOHUD_TEL_VALID_LOAD;
        }
    }
}

} // namespace mangohud
