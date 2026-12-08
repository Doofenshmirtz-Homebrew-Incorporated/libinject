// SPDX-License-Identifier: MIT
#include "vi2_probe.hpp"

#include <cstdio>
#include <cstring>

namespace mangohud {

namespace {

void emitLog(Vi2ProbeLogFn log_fn, void* log_user, const char* line) {
    if (log_fn && line)
        log_fn(log_user, line);
}

// Page-aligned 4 KiB scratch buffer for testing IGrvisorSession cmd 303
// (embedded /dev/nvmap -> svcMapDeviceAddressSpaceByForce on CUR_PROCESS_HANDLE).
alignas(0x1000) u8 g_probe_page[0x1000];

#if defined(__SWITCH2__)

Result openTipcService(const char* name, TipcService* out) {
    Handle h = INVALID_HANDLE;
    const Result rc = smGetServiceOriginal(&h, smEncodeName(name));
    if (R_SUCCEEDED(rc))
        tipcCreate(out, h);
    return rc;
}

// vi2:v / vi2:m2 root cmd 1: u32 selector -> moved child session.
Result tipcRootOpenSelector(TipcService* root, u32 selector, TipcService* out_child) {
    return tipcDispatchIn(root, 1, selector,
        .out_num_objects = 1,
        .out_objects = out_child,
    );
}

// Common TIPC cmd 0 echo (u64 -> u64).
Result tipcEcho64(TipcService* s, u64 value, u64* out_value) {
    return tipcDispatchInOut(s, 0, value, *out_value);
}

// IGrvisorSession cmd 101: (u64 id, u64 flags) -> (moved IUserQuickSession, u32 slot).
Result grvisorCreateUserQuick(TipcService* grv, u64 client_id, u64 flags,
                              TipcService* out_uqs, u32* out_slot) {
    const struct {
        u64 id;
        u64 flags;
    } in = { client_id, flags };
    return tipcDispatchInOut(grv, 101, in, *out_slot,
        .out_num_objects = 1,
        .out_objects = out_uqs,
    );
}

// IGrvisorSession cmd 102: (u32 slot) -> none.
Result grvisorDestroyUserQuick(TipcService* grv, u32 slot) {
    return tipcDispatchIn(grv, 102, slot);
}

// IGrvisorSession cmd 301: (1 COPY handle process_handle) -> binds vi2's
// embedded /dev/nvmap driver to the caller's process address space.
Result grvisorBindProcess(TipcService* grv, Handle process_handle) {
    return tipcDispatch(grv, 301,
        .in_num_handles = 1,
        .in_handles = { process_handle },
    );
}

// IGrvisorSession cmd 303: (u64 cpu_addr, u64 size) -> (u32 nvmap_handle).
Result grvisorNvmapAlloc(TipcService* grv, u64 cpu_addr, u64 size, u32* out_handle) {
    const struct {
        u64 addr;
        u64 size;
    } in = { cpu_addr, size };
    return tipcDispatchInOut(grv, 303, in, *out_handle);
}

// IGrvisorSession cmd 304: (u32 nvmap_handle) -> none.
Result grvisorNvmapFree(TipcService* grv, u32 nvmap_handle) {
    return tipcDispatchIn(grv, 304, nvmap_handle);
}

#endif // defined(__SWITCH2__)

} // namespace

void runVi2GlobalOverlayProbe(Vi2ProbeLogFn log_fn, void* log_user) {
#if !defined(__SWITCH2__)
    emitLog(log_fn, log_user, "[vi2-probe] skipped (not __SWITCH2__)\n");
#else
    char line[160];
    emitLog(log_fn, log_user, "[vi2-probe] === starting Switch 2 VI2 global overlay probe ===\n");

    // 1. Probe vi2:v (IGrvisorRoot -> IGrvisorSession -> IUserQuickSession + embedded nvmap).
    TipcService vi2v_root{};
    const Result vi2v_rc = openTipcService("vi2:v", &vi2v_root);
    std::snprintf(line, sizeof(line), "[vi2-probe] sm('vi2:v') rc=0x%08x\n", vi2v_rc);
    emitLog(log_fn, log_user, line);

    if (R_SUCCEEDED(vi2v_rc)) {
        // Selector 7 is tried first (gsv1/gsv3/gsv4 occupy 1/3/4).
        static constexpr u32 kGrvSelectors[] = { 7, 1, 3, 4 };
        TipcService grv{};
        u32 grv_sel = 0;
        bool grv_ok = false;

        for (size_t i = 0; i < sizeof(kGrvSelectors) / sizeof(kGrvSelectors[0]); ++i) {
            const u32 sel = kGrvSelectors[i];
            const Result orc = tipcRootOpenSelector(&vi2v_root, sel, &grv);
            std::snprintf(line, sizeof(line),
                          "[vi2-probe] vi2:v cmd1(sel=%u) rc=0x%08x h=0x%x\n",
                          sel, orc, static_cast<unsigned>(grv.session));
            emitLog(log_fn, log_user, line);
            if (R_SUCCEEDED(orc)) {
                grv_sel = sel;
                grv_ok = true;
                break;
            }
        }

        if (grv_ok) {
            // 1a. Echo check on IGrvisorSession
            u64 echo_out = 0;
            const Result erc = tipcEcho64(&grv, 0x1122334455667788ULL, &echo_out);
            std::snprintf(line, sizeof(line),
                          "[vi2-probe] grv(sel=%u) cmd0 echo rc=0x%08x out=0x%016llx\n",
                          grv_sel, erc, static_cast<unsigned long long>(echo_out));
            emitLog(log_fn, log_user, line);

            // 1b. CreateUserQuickSession (cmd 101) -> echo (cmd 0) -> Destroy (cmd 102)
            TipcService uqs{};
            u32 uqs_slot = 0xFFFFFFFFu;
            const Result qrc = grvisorCreateUserQuick(
                &grv, 0x4455484f474e414dULL /* "MANGOHUD" */, 0, &uqs, &uqs_slot);
            std::snprintf(line, sizeof(line),
                          "[vi2-probe] grv cmd101(UserQuick) rc=0x%08x slot=%u h=0x%x\n",
                          qrc, uqs_slot, static_cast<unsigned>(uqs.session));
            emitLog(log_fn, log_user, line);

            if (R_SUCCEEDED(qrc)) {
                u64 uqs_echo = 0;
                const Result uerc = tipcEcho64(&uqs, 0xCAFEBABE12345678ULL, &uqs_echo);
                std::snprintf(line, sizeof(line),
                              "[vi2-probe] uqs(slot=%u) cmd0 echo rc=0x%08x out=0x%016llx\n",
                              uqs_slot, uerc, static_cast<unsigned long long>(uqs_echo));
                emitLog(log_fn, log_user, line);

                tipcClose(&uqs);
                const Result drc = grvisorDestroyUserQuick(&grv, uqs_slot);
                std::snprintf(line, sizeof(line),
                              "[vi2-probe] grv cmd102(destroy slot=%u) rc=0x%08x\n",
                              uqs_slot, drc);
                emitLog(log_fn, log_user, line);
            }

            // 1c. Bind CUR_PROCESS_HANDLE to vi2's embedded /dev/nvmap (cmd 301) ->
            //     alloc 4 KiB page (cmd 303) -> free (cmd 304).
            const Result brc = grvisorBindProcess(&grv, CUR_PROCESS_HANDLE);
            std::snprintf(line, sizeof(line),
                          "[vi2-probe] grv cmd301(CUR_PROCESS_HANDLE) rc=0x%08x\n", brc);
            emitLog(log_fn, log_user, line);

            if (R_SUCCEEDED(brc)) {
                std::memset(g_probe_page, 0, sizeof(g_probe_page));
                u32 nvmap_h = 0;
                const u64 addr = reinterpret_cast<uintptr_t>(g_probe_page);
                const Result mrc = grvisorNvmapAlloc(&grv, addr, sizeof(g_probe_page), &nvmap_h);
                std::snprintf(line, sizeof(line),
                              "[vi2-probe] grv cmd303(nvmap alloc) rc=0x%08x nvmap_h=0x%x\n",
                              mrc, nvmap_h);
                emitLog(log_fn, log_user, line);

                if (R_SUCCEEDED(mrc) && nvmap_h != 0) {
                    const Result frc = grvisorNvmapFree(&grv, nvmap_h);
                    std::snprintf(line, sizeof(line),
                                  "[vi2-probe] grv cmd304(nvmap free 0x%x) rc=0x%08x\n",
                                  nvmap_h, frc);
                    emitLog(log_fn, log_user, line);
                }
            }

            tipcClose(&grv);
        }

        tipcClose(&vi2v_root);
    }

    // 2. Probe vi2:m2 (TISystemSession<2>) unused manager selectors (skip 4 = adraw).
    TipcService vi2m2_root{};
    const Result m2_rc = openTipcService("vi2:m2", &vi2m2_root);
    std::snprintf(line, sizeof(line), "[vi2-probe] sm('vi2:m2') rc=0x%08x\n", m2_rc);
    emitLog(log_fn, log_user, line);

    if (R_SUCCEEDED(m2_rc)) {
        static constexpr u32 kM2Selectors[] = { 0x8001u, 1u, 8u, 16u };
        for (size_t i = 0; i < sizeof(kM2Selectors) / sizeof(kM2Selectors[0]); ++i) {
            TipcService m2_sess{};
            const u32 sel = kM2Selectors[i];
            const Result orc = tipcRootOpenSelector(&vi2m2_root, sel, &m2_sess);
            std::snprintf(line, sizeof(line),
                          "[vi2-probe] vi2:m2 cmd1(sel=0x%x) rc=0x%08x\n", sel, orc);
            emitLog(log_fn, log_user, line);
            if (R_SUCCEEDED(orc))
                tipcClose(&m2_sess);
        }
        tipcClose(&vi2m2_root);
    }

    // 3. Informational SM lookup check for gsv/adraw.
    static constexpr const char* kExtraNames[] = { "gsv:s3", "gsv:m", "adraw:a" };
    for (size_t i = 0; i < sizeof(kExtraNames) / sizeof(kExtraNames[0]); ++i) {
        Handle h = INVALID_HANDLE;
        const Result rc = smGetServiceOriginal(&h, smEncodeName(kExtraNames[i]));
        std::snprintf(line, sizeof(line), "[vi2-probe] sm('%s') rc=0x%08x\n",
                      kExtraNames[i], rc);
        emitLog(log_fn, log_user, line);
        if (R_SUCCEEDED(rc) && h != INVALID_HANDLE)
            svcCloseHandle(h);
    }

    emitLog(log_fn, log_user, "[vi2-probe] === probe complete ===\n");
#endif
}

} // namespace mangohud
