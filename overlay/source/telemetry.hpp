// SPDX-License-Identifier: MIT
// Switch 2 hardware telemetry poller (clkrst, ts, fan, psm, svcGetInfo).
#pragma once

#include "../../common/libinject_ipc.h"

namespace mangohud {

class TelemetrySampler {
public:
    void initialize();
    void shutdown();

    /// Polls all accessible Switch 2 hardware sensors into @p out.
    /// Unavailable services are skipped gracefully without failing.
    void sample(MangoHudTelemetry& out);

private:
    bool m_has_clkrst = false;
    bool m_has_ts = false;
    bool m_has_tc = false;
    bool m_has_fan = false;
    bool m_has_psm = false;
    bool m_has_nv = false;
    bool m_has_cpu_sess = false;
    bool m_has_gpu_sess = false;
    bool m_has_emc_sess = false;
    bool m_has_fan_ctrl = false;
    uint32_t m_gpu_fd = 0;

    uint64_t m_prev_idle_ticks = 0;
    uint64_t m_prev_wall_ticks = 0;
};

} // namespace mangohud
