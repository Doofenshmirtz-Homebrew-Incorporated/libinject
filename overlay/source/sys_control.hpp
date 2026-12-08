// SPDX-License-Identifier: MIT
// Privileged Switch 2 system controls for libinject-plugin.nso:
//   - clkrst clock override (CPU/GPU/EMC, verified against ns2research)
//   - lbl backlight brightness get/set (verified against vi2.autogen IPC-COMMANDS.md)
//   - spsm power actions: Sleep (cmd 10), Reboot/Shutdown (cmd 3) (verified against omm.md)
//   - SDMC read-only directory listing and bounded text reader (NEVER touches NAND)
#pragma once

#include "../../common/libinject_ipc.h"
#include <switch.h>
#include <cstddef>
#include <cstdint>

namespace mangohud {

class SysControl {
public:
    SysControl() = default;
    ~SysControl() { shutdown(); }

    void shutdown();

    /// Sets CPU/GPU/EMC clock in MHz (clamped to safe Switch 2 bounds; 0 = restore stock).
    Result setClockMhz(uint32_t domain, uint32_t mhz, uint32_t* out_actual_mhz);

    /// Reads current display brightness setting [0.0f..1.0f] via lbl cmd 3.
    Result getBrightness(float* out_val);

    /// Sets and applies display brightness [0.0f..1.0f] via lbl cmd 2 + cmd 4.
    Result setBrightness(float val);

    /// Executes Sleep (spsm cmd 10), Reboot (spsm cmd 3 true), or Shutdown (spsm cmd 3 false).
    Result powerAction(uint32_t action);

    /// Read-only SDMC directory listing (NEVER touches NAND).
    static Result sdListDir(FsFileSystem* sd, const char* path, uint32_t offset,
                            MangoHudSdDirEntry* out_entries, size_t max_entries,
                            MangoHudSdListReply* out_reply);

    /// Read-only SDMC bounded text slice read (NEVER touches NAND).
    static Result sdReadText(FsFileSystem* sd, const char* path, uint64_t offset,
                             char* out_buf, size_t buf_size,
                             MangoHudSdReadReply* out_reply);

private:
    bool ensureClockSession(uint32_t domain);
    bool ensureLbl();
    bool ensureSpsm();

    bool          m_clkrst_ok = false;
    ClkrstSession m_clk_sess[3]{};
    bool          m_clk_sess_ok[3]{};
    uint32_t      m_stock_hz[3]{};

    bool m_lbl_ok  = false;
    bool m_spsm_ok = false;
};

} // namespace mangohud
