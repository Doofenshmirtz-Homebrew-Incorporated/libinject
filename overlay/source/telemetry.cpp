// SPDX-License-Identifier: MIT
#include "telemetry.hpp"

#include <switch.h>
#include <cstring>

namespace mangohud {

namespace {

ClkrstSession g_cpu_clk{};
ClkrstSession g_gpu_clk{};
ClkrstSession g_emc_clk{};
FanController g_fan_ctrl{};

} // namespace

void TelemetrySampler::initialize() {
    if (R_SUCCEEDED(clkrstInitialize())) {
        m_has_clkrst = true;
        m_has_cpu_sess = R_SUCCEEDED(clkrstOpenSession(&g_cpu_clk, PcvModuleId_CpuBus, 3));
        m_has_gpu_sess = R_SUCCEEDED(clkrstOpenSession(&g_gpu_clk, PcvModuleId_GPU, 3));
        m_has_emc_sess = R_SUCCEEDED(clkrstOpenSession(&g_emc_clk, PcvModuleId_EMC, 3));
    }
    if (R_SUCCEEDED(tsInitialize()))
        m_has_ts = true;
    if (R_SUCCEEDED(tcInitialize()))
        m_has_tc = true;
    if (R_SUCCEEDED(fanInitialize())) {
        m_has_fan = true;
        m_has_fan_ctrl = R_SUCCEEDED(fanOpenController(&g_fan_ctrl, 0x3D000001));
    }
    if (R_SUCCEEDED(psmInitialize()))
        m_has_psm = true;
    // Do NOT call nvInitialize() here: on Switch 2 libounce, nvInitialize()
    // opens gsv (GSV1), which is a game-only service not available to plugins.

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
    if (m_has_ts)       tsExit();
    if (m_has_tc)       tcExit();
    if (m_has_fan_ctrl) fanControllerClose(&g_fan_ctrl);
    if (m_has_fan)      fanExit();
    if (m_has_psm)      psmExit();
    if (m_has_nv) {
        nvClose(m_gpu_fd);
        nvExit();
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
        s32 temp_c = 0;
        if (R_SUCCEEDED(tsGetTemperature(TsLocation_Internal, &temp_c))) {
            out.soc_temp_mc = temp_c * 1000;
            out.valid_mask |= MANGOHUD_TEL_VALID_TEMPS;
        }
        if (R_SUCCEEDED(tsGetTemperature(TsLocation_External, &temp_c))) {
            out.pcb_temp_mc = temp_c * 1000;
            out.valid_mask |= MANGOHUD_TEL_VALID_TEMPS;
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
        // NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD (Status-Monitor-Deux): returns 0..1000 permille.
        constexpr u32 kNvgpuIoctlGetGpuLoad = 0x8004471Au;
        u32 gpu_load = 0;
        if (R_SUCCEEDED(nvIoctl(m_gpu_fd, kNvgpuIoctlGetGpuLoad, &gpu_load))) {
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
