// SPDX-License-Identifier: MIT
#include "sys_control.hpp"

#include <cstring>

namespace mangohud {

namespace {

// Verified Switch 2 PcvModuleId values (libounce pcv.h + proven in telemetry.cpp).
constexpr PcvModuleId kDomainModules[3] = {
    PcvModuleId_CpuBus, // 0x40000001
    PcvModuleId_GPU,    // 0x40000002
    PcvModuleId_EMC,    // 0x40000039
};

// Conservative Switch 2 (T239) safe operating bounds in MHz.
constexpr uint32_t kMinMhz[3] = {  204u,   76u,  204u };
constexpr uint32_t kMaxMhz[3] = { 1700u, 1007u, 3200u };

// Static scratch buffers (caller holds ctx->lock; worker stack is only 16 KiB).
char             g_sd_path[FS_MAX_PATH];
FsDirectoryEntry g_dir_batch[16];

bool normalizeSdPath(const char* raw, char* out, size_t out_cap) {
    if (!raw || !out || out_cap < 2)
        return false;

    const char* p = raw;
    if (std::strncmp(p, "sdmc:", 5) == 0)
        p += 5;

    std::memset(out, 0, out_cap);
    size_t len = 0;
    if (p[0] != '/') {
        out[len++] = '/';
    }
    while (*p && len + 1 < out_cap) {
        out[len++] = *p++;
    }
    out[len] = '\0';

    // Reject path traversal ("..") and trailing slash (except root "/").
    if (std::strstr(out, "..") != nullptr)
        return false;
    while (len > 1 && out[len - 1] == '/') {
        out[--len] = '\0';
    }
    return true;
}

} // namespace

void SysControl::shutdown() {
    for (int i = 0; i < 3; ++i) {
        if (m_clk_sess_ok[i]) {
            clkrstCloseSession(&m_clk_sess[i]);
            m_clk_sess_ok[i] = false;
        }
        m_stock_hz[i] = 0;
    }
    if (m_clkrst_ok) {
        clkrstExit();
        m_clkrst_ok = false;
    }
    if (m_lbl_ok) {
        lblExit();
        m_lbl_ok = false;
    }
    if (m_spsm_ok) {
        spsmExit();
        m_spsm_ok = false;
    }
}

bool SysControl::ensureClockSession(uint32_t domain) {
    if (domain >= 3u)
        return false;
    if (!m_clkrst_ok) {
        if (R_FAILED(clkrstInitialize()))
            return false;
        m_clkrst_ok = true;
    }
    if (!m_clk_sess_ok[domain]) {
        // Verified against ns2research (sdcard.md, host1x-lifecycle.md, pcie.md):
        // clkrst root cmd 0 takes {u32 device_code, u32 access=3}.
        if (R_FAILED(clkrstOpenSession(&m_clk_sess[domain], kDomainModules[domain], 3)))
            return false;
        m_clk_sess_ok[domain] = true;
        u32 hz = 0;
        if (R_SUCCEEDED(clkrstGetClockRate(&m_clk_sess[domain], &hz)) && hz > 0)
            m_stock_hz[domain] = hz;
    }
    return true;
}

bool SysControl::ensureLbl() {
    if (m_lbl_ok)
        return true;
    if (R_SUCCEEDED(lblInitialize())) {
        m_lbl_ok = true;
        return true;
    }
    return false;
}

bool SysControl::ensureSpsm() {
    if (m_spsm_ok)
        return true;
    if (R_SUCCEEDED(spsmInitialize())) {
        m_spsm_ok = true;
        return true;
    }
    return false;
}

Result SysControl::setClockMhz(uint32_t domain, uint32_t mhz, uint32_t* out_actual_mhz) {
    if (out_actual_mhz) *out_actual_mhz = 0;
    if (domain >= 3u)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!ensureClockSession(domain))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);

    u32 target_hz = 0;
    if (mhz == 0u) {
        target_hz = m_stock_hz[domain];
        if (target_hz == 0u)
            return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    } else {
        uint32_t clamped = mhz;
        if (clamped < kMinMhz[domain]) clamped = kMinMhz[domain];
        if (clamped > kMaxMhz[domain]) clamped = kMaxMhz[domain];
        target_hz = clamped * 1000000u;
    }

    // Verified clkrst child cmd 7 (SetClockRate) and cmd 8 (GetClockRate).
    const Result rc = clkrstSetClockRate(&m_clk_sess[domain], target_hz);
    if (R_FAILED(rc))
        return rc;

    u32 actual_hz = target_hz;
    clkrstGetClockRate(&m_clk_sess[domain], &actual_hz);
    if (out_actual_mhz)
        *out_actual_mhz = actual_hz / 1000000u;
    return 0;
}

Result SysControl::getBrightness(float* out_val) {
    if (!out_val)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    *out_val = 0.5f;
    if (!ensureLbl())
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    // Verified vi2.autogen lbl cmd 3 (GetCurrentBrightnessSetting: 0 in / 4 out).
    return lblGetCurrentBrightnessSetting(out_val);
}

Result SysControl::setBrightness(float val) {
    if (!ensureLbl())
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    if (val < 0.0f) val = 0.0f;
    if (val > 1.0f) val = 1.0f;
    // Verified vi2.autogen lbl cmd 2 (SetCurrentBrightnessSetting: 4 in / 0 out)
    // followed by cmd 4 (ApplyCurrentBrightnessSettingToBacklight: 0 in / 0 out).
    const Result rc = lblSetCurrentBrightnessSetting(val);
    if (R_FAILED(rc))
        return rc;
    (void)lblApplyCurrentBrightnessSettingToBacklight();
    return 0;
}

Result SysControl::powerAction(uint32_t action) {
    if (!ensureSpsm())
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    switch (action) {
    case MangoHudPowerAction_Sleep:
        // Verified omm spsm cmd 10 (0 in / 0 out, sets shared flags & enqueues request tag 1).
        return serviceDispatch(spsmGetServiceSession(), 10);
    case MangoHudPowerAction_Reboot:
        // Verified omm spsm cmd 3 (1 in / 0 out, selects queued power-state request tag 4).
        return spsmShutdown(true);
    case MangoHudPowerAction_Shutdown:
        // Verified omm spsm cmd 3 (1 in / 0 out, selects queued power-state request tag 3).
        return spsmShutdown(false);
    default:
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }
}

Result SysControl::sdListDir(FsFileSystem* sd, const char* path, uint32_t offset,
                             MangoHudSdDirEntry* out_entries, size_t max_entries,
                             MangoHudSdListReply* out_reply) {
    if (out_reply) std::memset(out_reply, 0, sizeof(*out_reply));
    if (!sd || !out_entries || max_entries == 0 || !out_reply)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!normalizeSdPath(path, g_sd_path, sizeof(g_sd_path)))
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);

    FsDir dir{};
    const Result orc = fsFsOpenDirectory(
        sd, g_sd_path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir);
    if (R_FAILED(orc))
        return orc;

    uint32_t total = 0;
    uint32_t written = 0;
    while (true) {
        s64 got = 0;
        const Result rrc = fsDirRead(&dir, &got, sizeof(g_dir_batch) / sizeof(g_dir_batch[0]), g_dir_batch);
        if (R_FAILED(rrc) || got <= 0)
            break;
        for (s64 i = 0; i < got; ++i) {
            if (total >= offset && written < max_entries) {
                MangoHudSdDirEntry& dst = out_entries[written++];
                std::memset(&dst, 0, sizeof(dst));
                const size_t nlen = ::strnlen(g_dir_batch[i].name, sizeof(dst.name) - 1);
                std::memcpy(dst.name, g_dir_batch[i].name, nlen);
                dst.name[nlen] = '\0';
                dst.size   = static_cast<uint64_t>(g_dir_batch[i].file_size);
                dst.is_dir = (g_dir_batch[i].type == FsDirEntryType_Dir) ? 1u : 0u;
            }
            ++total;
        }
    }
    fsDirClose(&dir);

    out_reply->count = written;
    out_reply->total = total;
    return 0;
}

Result SysControl::sdReadText(FsFileSystem* sd, const char* path, uint64_t offset,
                              char* out_buf, size_t buf_size,
                              MangoHudSdReadReply* out_reply) {
    if (out_reply) std::memset(out_reply, 0, sizeof(*out_reply));
    if (!sd || !out_buf || buf_size < 2 || !out_reply)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!normalizeSdPath(path, g_sd_path, sizeof(g_sd_path)))
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);

    FsFile f{};
    const Result orc = fsFsOpenFile(sd, g_sd_path, FsOpenMode_Read, &f);
    if (R_FAILED(orc))
        return orc;

    s64 sz = 0;
    if (R_FAILED(fsFileGetSize(&f, &sz)) || sz < 0) {
        fsFileClose(&f);
        return MAKERESULT(Module_Libnx, LibnxError_IoError);
    }
    const uint64_t file_size = static_cast<uint64_t>(sz);
    out_reply->file_size = file_size;

    if (offset >= file_size) {
        out_buf[0] = '\0';
        out_reply->bytes_read = 0;
        out_reply->eof = 1;
        fsFileClose(&f);
        return 0;
    }

    const uint64_t avail = file_size - offset;
    const size_t to_read = (avail < static_cast<uint64_t>(buf_size - 1))
                               ? static_cast<size_t>(avail)
                               : (buf_size - 1);
    // Never pass client-mapped HipcMapAlias recv_buf directly to fsp-srv fsFileRead:
    // copy through a static plugin-local staging buffer instead.
    static char g_sd_read_chunk[4096];
    size_t total_got = 0;
    while (total_got < to_read) {
        const size_t want = (to_read - total_got) < sizeof(g_sd_read_chunk)
                                ? (to_read - total_got)
                                : sizeof(g_sd_read_chunk);
        u64 chunk_got = 0;
        const Result rrc = fsFileRead(&f, static_cast<s64>(offset + total_got),
                                      g_sd_read_chunk, want, FsReadOption_None, &chunk_got);
        if (R_FAILED(rrc)) {
            fsFileClose(&f);
            return rrc;
        }
        if (chunk_got == 0)
            break;
        std::memcpy(out_buf + total_got, g_sd_read_chunk, static_cast<size_t>(chunk_got));
        total_got += static_cast<size_t>(chunk_got);
    }
    fsFileClose(&f);

    out_buf[total_got] = '\0';
    out_reply->bytes_read = static_cast<uint32_t>(total_got);
    out_reply->eof = (offset + total_got >= file_size) ? 1u : 0u;
    return 0;
}

} // namespace mangohud
