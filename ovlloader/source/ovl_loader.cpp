// SPDX-License-Identifier: MIT
#include "ovl_loader.hpp"

#include <kaihen/plugin_payload.h>
#include <switch/nro.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>

extern "C" int32_t ovlCallEntrypoint(u64 entries_ptr, u64 handle, u64 entrypoint);

namespace ovlloader {

namespace {

constexpr size_t kOvlThreadStackSize = 0x20000; // 128 KiB stack for .ovl main thread
constexpr int    kOvlThreadPriority  = 0x2c;
constexpr size_t kOvlHeapSize        = 0x600000; // 6 MiB dedicated heap (matches stock nx-ovlloader)

void ovlLog(const char* msg, Result rc = 0) {
    FsFileSystem sdmc{};
    if (R_FAILED(fsOpenSdCardFileSystem(&sdmc)))
        return;
    fsFsCreateDirectory(&sdmc, "/kaihen/logs");
    fsFsCreateFile(&sdmc, "/kaihen/logs/nx-ovlloader.log", 0, 0);
    FsFile f{};
    if (R_SUCCEEDED(fsFsOpenFile(&sdmc, "/kaihen/logs/nx-ovlloader.log",
                                 FsOpenMode_Write | FsOpenMode_Append, &f))) {
        s64 sz = 0;
        fsFileGetSize(&f, &sz);
        char line[160];
        const int n = std::snprintf(line, sizeof(line), "%s (rc=0x%08x)\n", msg, rc);
        if (n > 0)
            fsFileWrite(&f, sz, line, static_cast<size_t>(n), FsWriteOption_Flush);
        fsFileClose(&f);
    }
    fsFsClose(&sdmc);
}

const char kNoticeText[] =
    "nx-ovlloader-ns2 0.1.0\0"
    "kaiHEN + libinject overlay host for Switch 2.";

inline size_t pageAlign(size_t n) {
    return (n + 0xFFFu) & ~static_cast<size_t>(0xFFFu);
}

void copyStr(char* dst, size_t dst_sz, const char* src) {
    if (!dst || dst_sz == 0) return;
    const size_t n = src ? std::strlen(src) : 0;
    const size_t c = n < dst_sz - 1 ? n : dst_sz - 1;
    if (c > 0) std::memcpy(dst, src, c);
    dst[c] = '\0';
}

/// Normalizes "sdmc:/foo" -> "/foo" for fopen() under libounce fsdev or keeps as-is.
const char* normalizeSdPath(const char* path, char* buf, size_t buf_sz) {
    if (!path) return "";
    if (std::strncmp(path, "sdmc:/", 6) == 0)
        return path;
    if (path[0] == '/') {
        std::snprintf(buf, buf_sz, "sdmc:%s", path);
        return buf;
    }
    return path;
}

} // namespace

Result OvlLoader::start(VirtualFramebuffer* fb, Handle sm_override_handle, Handle fs_override_handle) {
    m_fb = fb;
    m_sm_override = sm_override_handle;
    m_fs_override = fs_override_handle;
    m_stop.store(false, std::memory_order_release);
    mutexInit(&m_req_lock);

    copyStr(m_next_path, sizeof(m_next_path), kDefaultOvlPath);
    copyStr(m_next_argv, sizeof(m_next_argv), kDefaultOvlPath);

    m_ovl_heap = memalign(0x1000, kOvlHeapSize);
    if (!m_ovl_heap)
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    m_ovl_heap_size = kOvlHeapSize;

    Result rc = threadCreate(&m_thread, threadEntry, this, nullptr,
                             kOvlThreadStackSize, kOvlThreadPriority, -2);
    if (R_FAILED(rc)) {
        free(m_ovl_heap);
        m_ovl_heap = nullptr;
        return rc;
    }
    rc = threadStart(&m_thread);
    if (R_FAILED(rc)) {
        threadClose(&m_thread);
        free(m_ovl_heap);
        m_ovl_heap = nullptr;
        return rc;
    }
    m_thread_started = true;
    return 0;
}

void OvlLoader::stop() {
    m_stop.store(true, std::memory_order_release);
    if (m_thread_started) {
        threadWaitForExit(&m_thread);
        threadClose(&m_thread);
        m_thread_started = false;
    }
    if (m_ovl_heap) {
        free(m_ovl_heap);
        m_ovl_heap = nullptr;
        m_ovl_heap_size = 0;
    }
}

Result OvlLoader::requestLaunch(const char* path) {
    if (!path || !path[0])
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    mutexLock(&m_req_lock);
    copyStr(m_pending_launch, sizeof(m_pending_launch), path);
    m_has_pending_launch = true;
    mutexUnlock(&m_req_lock);
    return 0;
}

void OvlLoader::threadEntry(void* arg) {
    static_cast<OvlLoader*>(arg)->runLoop();
}

Result OvlLoader::loadAndRunOne(const char* path, const char* argv_str, int32_t* out_ret) {
    if (out_ret) *out_ret = 0;

    Result rc = kaihenPayloadRoInitialize();
    if (R_FAILED(rc)) {
        ovlLog("ldrRoInitialize failed", rc);
        return rc;
    }

    char norm_buf[512];
    const char* open_path = normalizeSdPath(path, norm_buf, sizeof(norm_buf));

    // Read NRO file from SD card via fsFsOpenFile (avoids needing fsdev cwd).
    FsFileSystem sdmc{};
    rc = fsOpenSdCardFileSystem(&sdmc);
    if (R_FAILED(rc))
        return rc;

    const char* fs_rel = (std::strncmp(open_path, "sdmc:", 5) == 0) ? (open_path + 5) : open_path;
    FsFile fd{};
    rc = fsFsOpenFile(&sdmc, fs_rel, FsOpenMode_Read, &fd);
    if (R_FAILED(rc)) {
        fsFsClose(&sdmc);
        return rc;
    }

    NroStart start_hdr{};
    NroHeader hdr{};
    u64 bytes_read = 0;
    rc = fsFileRead(&fd, 0, &start_hdr, sizeof(start_hdr), FsReadOption_None, &bytes_read);
    if (R_SUCCEEDED(rc) && bytes_read == sizeof(start_hdr)) {
        rc = fsFileRead(&fd, sizeof(start_hdr), &hdr, sizeof(hdr), FsReadOption_None, &bytes_read);
    }
    if (R_FAILED(rc) || bytes_read != sizeof(hdr) || hdr.magic != NROHEADER_MAGIC || hdr.size < sizeof(start_hdr) + sizeof(hdr)) {
        fsFileClose(&fd);
        fsFsClose(&sdmc);
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }

    const size_t nro_alloc = pageAlign(hdr.size);
    const size_t bss_alloc = pageAlign(hdr.bss_size ? hdr.bss_size : 0x1000);
    void* nro_buf = memalign(0x1000, nro_alloc);
    void* bss_buf = memalign(0x1000, bss_alloc);
    if (!nro_buf || !bss_buf) {
        free(nro_buf);
        free(bss_buf);
        fsFileClose(&fd);
        fsFsClose(&sdmc);
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }

    std::memset(nro_buf, 0, nro_alloc);
    std::memset(bss_buf, 0, bss_alloc);
    rc = fsFileRead(&fd, 0, nro_buf, hdr.size, FsReadOption_None, &bytes_read);
    fsFileClose(&fd);
    fsFsClose(&sdmc);
    if (R_FAILED(rc) || bytes_read != hdr.size) {
        free(nro_buf);
        free(bss_buf);
        return MAKERESULT(Module_Libnx, LibnxError_IoError);
    }

    u64 base = 0;
    rc = ldrRoLoadNro(&base,
                      static_cast<u64>(reinterpret_cast<uintptr_t>(nro_buf)), nro_alloc,
                      static_cast<u64>(reinterpret_cast<uintptr_t>(bss_buf)), bss_alloc);
    if (R_FAILED(rc)) {
        ovlLog("ldrRoLoadNro failed", rc);
        free(nro_buf);
        free(bss_buf);
        return rc;
    }
    ovlLog("ldrRoLoadNro OK", 0);

    // Prepare clean per-run argv & next-load slots.
    char argv_buf[2048] = {};
    copyStr(argv_buf, sizeof(argv_buf), argv_str && argv_str[0] ? argv_str : open_path);
    m_next_path[0] = '\0';
    m_next_argv[0] = '\0';

    // Save TLS user area [0x100..0x200) across NRO execution just like nx-ovlloader.
    u8 saved_tls[0x100];
    std::memcpy(saved_tls, static_cast<const u8*>(armGetTls()) + 0x100, sizeof(saved_tls));

    // Build hbloader ConfigEntry table with sm: and fsp-srv overrides.
    ConfigEntry entries[16] = {};
    int idx = 0;

    entries[idx++] = { EntryType_MainThreadHandle, 0, { static_cast<u64>(m_thread.handle), 0 } };
    entries[idx++] = { EntryType_ProcessHandle,    0, { static_cast<u64>(CUR_PROCESS_HANDLE), 0 } };
    entries[idx++] = { EntryType_AppletType,       0, { AppletType_LibraryApplet, 0 } };
    entries[idx++] = { EntryType_OverrideHeap,     EntryFlag_IsMandatory,
                       { static_cast<u64>(reinterpret_cast<uintptr_t>(m_ovl_heap)), m_ovl_heap_size } };
    if (m_sm_override != INVALID_HANDLE) {
        const SmServiceName sm_name = smEncodeName("sm:");
        u64 sm_u64 = 0;
        std::memcpy(&sm_u64, sm_name.name, sizeof(sm_u64));
        entries[idx++] = { EntryType_OverrideService, 0,
                           { sm_u64, static_cast<u64>(m_sm_override) } };
    }
    if (m_fs_override != INVALID_HANDLE) {
        const SmServiceName fs_name = smEncodeName("fsp-srv");
        u64 fs_u64 = 0;
        std::memcpy(&fs_u64, fs_name.name, sizeof(fs_u64));
        entries[idx++] = { EntryType_OverrideService, 0,
                           { fs_u64, static_cast<u64>(m_fs_override) } };
    }
    entries[idx++] = { EntryType_Argv,             0, { 0, static_cast<u64>(reinterpret_cast<uintptr_t>(argv_buf)) } };
    entries[idx++] = { EntryType_NextLoadPath,     0,
                       { static_cast<u64>(reinterpret_cast<uintptr_t>(m_next_path)),
                         static_cast<u64>(reinterpret_cast<uintptr_t>(m_next_argv)) } };
    entries[idx++] = { EntryType_LastLoadResult,   0, { static_cast<u64>(m_last_ret), 0 } };
    entries[idx++] = { EntryType_SyscallAvailableHint, 0, { 0xffffffffffffffffULL, 0x9fc1fff0007ffffULL } };
    entries[idx++] = { EntryType_RandomSeed,       0, { randomGet64(), randomGet64() } };
    entries[idx++] = { EntryType_UserIdStorage,    0, { static_cast<u64>(reinterpret_cast<uintptr_t>(&m_user_id_storage)), 0 } };
    entries[idx++] = { EntryType_HosVersion,       0, { static_cast<u64>(hosversionGet()), 0 } };
    entries[idx++] = { EntryType_EndOfList,        0, { static_cast<u64>(reinterpret_cast<uintptr_t>(kNoticeText)), sizeof(kNoticeText) } };

    if (m_fb)
        m_fb->setCurrentOverlay(open_path, true);

    const int32_t ret = ovlCallEntrypoint(
        static_cast<u64>(reinterpret_cast<uintptr_t>(entries)),
        static_cast<u64>(-1LL),
        base);

    std::memcpy(static_cast<u8*>(armGetTls()) + 0x100, saved_tls, sizeof(saved_tls));

    if (m_fb)
        m_fb->setCurrentOverlay("", false);

    m_last_ret = static_cast<Result>(ret);
    if (out_ret) *out_ret = ret;

    const Result unload_rc = ldrRoUnloadNro(base);
    if (R_SUCCEEDED(unload_rc)) {
        free(nro_buf);
        free(bss_buf);
    }
    return 0;
}

void OvlLoader::runLoop() {
    while (!m_stop.load(std::memory_order_acquire)) {
        char path[512] = {};
        char argv[2048] = {};

        mutexLock(&m_req_lock);
        if (m_has_pending_launch) {
            copyStr(path, sizeof(path), m_pending_launch);
            copyStr(argv, sizeof(argv), m_pending_launch);
            m_has_pending_launch = false;
        }
        mutexUnlock(&m_req_lock);

        if (path[0] == '\0') {
            if (m_next_path[0] != '\0') {
                copyStr(path, sizeof(path), m_next_path);
                copyStr(argv, sizeof(argv), m_next_argv[0] ? m_next_argv : m_next_path);
            } else {
                copyStr(path, sizeof(path), kDefaultOvlPath);
                copyStr(argv, sizeof(argv), kDefaultOvlPath);
            }
        }

        int32_t ret = 0;
        const Result rc = loadAndRunOne(path, argv, &ret);
        if (R_FAILED(rc)) {
            // .ovl missing or ldr:ro not ready yet — sleep 1 s and retry rather
            // than fatal-throwing the whole plugin process.
            svcSleepThread(1000000000ULL);
        } else {
            // Brief yield before chainloading the next .ovl.
            svcSleepThread(50000000ULL);
        }
    }
}

} // namespace ovlloader
