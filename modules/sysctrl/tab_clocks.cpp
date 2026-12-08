// SPDX-License-Identifier: MIT
#include "sysctrl_state.hpp"

namespace sysctrl {

namespace {

constexpr uint32_t kCpuSteps[] = { 408u, 714u, 1020u, 1100u, 1326u, 1500u, 1700u };
constexpr uint32_t kGpuSteps[] = { 230u, 384u, 561u, 768u, 921u, 1007u };
constexpr uint32_t kEmcSteps[] = { 800u, 1600u, 2133u, 2666u, 3200u };

constexpr int32_t  kTempNa = static_cast<int32_t>(0x80000000u);
constexpr uint16_t kU16Na  = 0xFFFFu;

uint32_t stepFrequency(uint32_t cur, const uint32_t* table, size_t count, int dir) {
    if (dir > 0) {
        for (size_t i = 0; i < count; ++i) {
            if (table[i] > cur + 10u) return table[i];
        }
        return table[count - 1];
    }
    for (size_t i = count; i > 0; --i) {
        if (table[i - 1] + 10u < cur) return table[i - 1];
    }
    return table[0];
}

void applyClock(const LibInjectApi* api, uint32_t domain, uint32_t mhz, const char* label) {
    uint32_t actual = 0;
    if (api->ctrl.set_clock_mhz && api->ctrl.set_clock_mhz(domain, mhz, &actual)) {
        if (domain == OUNCE_CLK_CPU) g.last_set_cpu = actual;
        if (domain == OUNCE_CLK_GPU) g.last_set_gpu = actual;
        if (domain == OUNCE_CLK_EMC) g.last_set_emc = actual;
        if (mhz == 0u)
            snprintf(g.clk_status, sizeof(g.clk_status), "%s restored to stock (%u MHz)", label, (unsigned)actual);
        else
            snprintf(g.clk_status, sizeof(g.clk_status), "%s set to %u MHz", label, (unsigned)actual);
    } else {
        snprintf(g.clk_status, sizeof(g.clk_status), "%s clock change failed (plugin offline?)", label);
    }
}

void drawDomainRow(const LibInjectApi* api, const char* label, uint32_t domain,
                   uint32_t cur_mhz, const uint32_t* steps, size_t nsteps,
                   const char* minus_id, const char* plus_id, const char* stock_id) {
    api->ui.text("%s: %u MHz", label, (unsigned)cur_mhz);
    api->ui.same_line(170.0f, 8.0f);
    if (api->ui.small_button(minus_id)) {
        const uint32_t next = stepFrequency(cur_mhz ? cur_mhz : steps[0], steps, nsteps, -1);
        applyClock(api, domain, next, label);
    }
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button(plus_id)) {
        const uint32_t next = stepFrequency(cur_mhz ? cur_mhz : steps[0], steps, nsteps, +1);
        applyClock(api, domain, next, label);
    }
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button(stock_id)) {
        applyClock(api, domain, 0u, label);
    }
}

} // namespace

void drawClocksTab(const LibInjectApi* api) {
    OunceTelemetry tel{};
    api->sys.get_telemetry(&tel);

    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Live Hardware Telemetry");
    api->ui.separator();

    if (tel.soc_temp_mc != kTempNa)
        api->ui.text("SoC: %.1f C", static_cast<double>(tel.soc_temp_mc) / 1000.0);
    else
        api->ui.text_disabled("SoC: N/A");
    api->ui.same_line(140.0f, 8.0f);
    if (tel.pcb_temp_mc != kTempNa)
        api->ui.text("PCB: %.1f C", static_cast<double>(tel.pcb_temp_mc) / 1000.0);
    else
        api->ui.text_disabled("PCB: N/A");
    api->ui.same_line(280.0f, 8.0f);
    if (tel.fan_duty_permille != kU16Na)
        api->ui.text("Fan: %u%%", (unsigned)(tel.fan_duty_permille / 10u));
    else
        api->ui.text_disabled("Fan: N/A");

    if (tel.battery_permille != kU16Na) {
        const char* chg = (tel.charging == 1) ? "CHG" : (tel.charging == 0 ? "BAT" : "?");
        api->ui.text("Battery: %.1f%% (%s)", static_cast<double>(tel.battery_permille) / 10.0, chg);
    } else {
        api->ui.text_disabled("Battery: N/A");
    }
    api->ui.same_line(210.0f, 8.0f);
    if (tel.power_mw != kTempNa)
        api->ui.text("Power: %.2f W", static_cast<double>(tel.power_mw) / 1000.0);
    else
        api->ui.text_disabled("Power: N/A");

    api->ui.spacing();
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Clock Control (Switch 2 clkrst)");
    api->ui.separator();

    drawDomainRow(api, "CPU", OUNCE_CLK_CPU, tel.cpu_mhz,
                  kCpuSteps, sizeof(kCpuSteps) / sizeof(kCpuSteps[0]),
                  " - ##cpu", " + ##cpu", "Stock##cpu");
    drawDomainRow(api, "GPU", OUNCE_CLK_GPU, tel.gpu_mhz,
                  kGpuSteps, sizeof(kGpuSteps) / sizeof(kGpuSteps[0]),
                  " - ##gpu", " + ##gpu", "Stock##gpu");
    drawDomainRow(api, "EMC", OUNCE_CLK_EMC, tel.emc_mhz,
                  kEmcSteps, sizeof(kEmcSteps) / sizeof(kEmcSteps[0]),
                  " - ##emc", " + ##emc", "Stock##emc");

    api->ui.spacing();
    api->ui.text("Presets:");
    if (api->ui.small_button("Handheld")) {
        applyClock(api, OUNCE_CLK_CPU, 1100u, "CPU");
        applyClock(api, OUNCE_CLK_GPU, 561u,  "GPU");
        applyClock(api, OUNCE_CLK_EMC, 2133u, "EMC");
        scCopy(g.clk_status, sizeof(g.clk_status), "Applied Handheld preset (1100/561/2133)");
    }
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button("Docked Max")) {
        applyClock(api, OUNCE_CLK_CPU, 1500u, "CPU");
        applyClock(api, OUNCE_CLK_GPU, 1007u, "GPU");
        applyClock(api, OUNCE_CLK_EMC, 3200u, "EMC");
        scCopy(g.clk_status, sizeof(g.clk_status), "Applied Docked Max preset (1500/1007/3200)");
    }
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button("Reset All Stock")) {
        applyClock(api, OUNCE_CLK_CPU, 0u, "CPU");
        applyClock(api, OUNCE_CLK_GPU, 0u, "GPU");
        applyClock(api, OUNCE_CLK_EMC, 0u, "EMC");
        scCopy(g.clk_status, sizeof(g.clk_status), "Restored all clocks to stock");
    }

    if (g.clk_status[0]) {
        api->ui.spacing();
        api->ui.text_disabled("%s", g.clk_status);
    }
}

} // namespace sysctrl
