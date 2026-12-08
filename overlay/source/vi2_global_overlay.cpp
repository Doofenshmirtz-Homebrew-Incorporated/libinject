// SPDX-License-Identifier: MIT
#include "vi2_global_overlay.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__SWITCH2__)
#include <switch2/services/vi2.h>
#endif

namespace mangohud {

namespace {

#if defined(__SWITCH2__)

// Note: framebuffer memory MUST be allocated from MemType_Heap (aligned_alloc /
// memalign from svcSetHeapSize), NEVER static .bss (MemType_CodeMutable), because
// Horizon's svcMapDeviceAddressSpaceByForce rejects .bss and vi2.autogen's cmd 303
// (0xc8fd0) silently frees the handle and still returns 0 on NVMAP_IOC_ALLOC failure!

void logf(Vi2GlobalOverlay::LogFn fn, void* user, const char* fmt, ...) {
    if (!fn) return;
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fn(user, buf);
}

u64 packName8(const char* s) {
    u64 v = 0;
    if (!s) return 0;
    const size_t n = std::strlen(s);
    std::memcpy(&v, s, n < 8 ? n : 8);
    return v;
}

Result openTipcService(const char* name, TipcService* out) {
    Handle h = INVALID_HANDLE;
    const Result rc = smGetServiceOriginal(&h, smEncodeName(name));
    if (R_SUCCEEDED(rc))
        tipcCreate(out, h);
    return rc;
}

// --- vi2:v / IGrvisorSession commands (verified against vi2.autogen 0x106d80) ---

Result grvOpenSelector(TipcService* root, u32 selector, TipcService* out_grv) {
    return tipcDispatchIn(root, 1, selector,
        .out_num_objects = 1,
        .out_objects = out_grv,
    );
}

Result grvCreateUserQuick(TipcService* grv, u64 client_id, u64 flags,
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

Result grvDestroyUserQuick(TipcService* grv, u32 slot) {
    return tipcDispatchIn(grv, 102, slot);
}

constexpr u64 kGrvProcKey  = 0x4D48554400000001ULL;
constexpr u64 kUqsKind     = 1ULL;
constexpr u64 kUqsClientId = 0x4D485544ULL;

Result grvBindProcessKeyed(TipcService* grv, u64 key, Handle process_handle) {
    const struct __attribute__((packed)) {
        u64 key;
        u8  mode;
        u8  pad[3];
    } in = { key, 0, {0, 0, 0} };
    static_assert(sizeof(in) == 12, "cmd 321 payload must be 12 bytes");
    return tipcDispatchIn(grv, 321, in,
        .in_num_handles = 1,
        .in_handles = { process_handle },
    );
}

Result grvUnbindProcessKeyed(TipcService* grv, u64 key) {
    return tipcDispatchIn(grv, 322, key);
}

Result grvNvmapAllocKeyed(TipcService* grv, u64 key, u64 cpu_addr, u64 size, u32* out_handle) {
    const struct {
        u64 key;
        u64 addr;
        u64 size;
    } in = { key, cpu_addr, size };
    return tipcDispatchInOut(grv, 323, in, *out_handle);
}

Result grvNvmapFreeKeyed(TipcService* grv, u64 key, u32 nvmap_handle) {
    const struct __attribute__((packed)) {
        u64 key;
        u32 handle;
    } in = { key, nvmap_handle };
    static_assert(sizeof(in) == 12, "cmd 324 payload must be 12 bytes");
    return tipcDispatchIn(grv, 324, in);
}

// Exact 172-byte (0x2b words) IGrvisorSession cmd 241 payload (verified at vi2.autogen 0x107aec & 0x10ce20).
// Calls 0x20ff40 (NVMAP_IOC_FROM_ID 0xc0100117) on nvmap_id to import the handle into
// nvdisp's /dev/nvmap-vm%d before registering the images with NvDisplay AddFb2.
struct __attribute__((packed)) GrvRegisterImages241In {
    u32 slot;
    u32 base_image_id;
    u8  image_desc[128];
    u8  flags;
    u8  pad[3];
    u32 count;
    u64 base_addr;
    u64 end_addr;
    u32 nvmap_id;
    u64 extra;
};
static_assert(sizeof(GrvRegisterImages241In) == 172, "GrvRegisterImages241In must be 172 bytes");

// Builds a Mode-A Pitch-Linear A8B8G8R8 (little-endian RGBA8888) ImageDesc128.
// Verified against vi2.autogen 0x110e00, 0x1110f0, 0x111450, 0x1694c0, 0x186090.
void fillPitchLinearRgba8888Desc(u8 desc[128], u32 width, u32 height,
                                 u32 pitch_bytes, u32 image_stride, u8 color_fam = 1) {
    std::memset(desc, 0, 128);
    const u64 hdr = 0x02ULL |
                    (static_cast<u64>(color_fam << 2) << 8) |
                    (static_cast<u64>(width - 1) << 32) |
                    (static_cast<u64>(height - 1) << 48);
    std::memcpy(desc + 0x00, &hdr, 8);

    const u32 base_offset = 0;
    std::memcpy(desc + 0x08, &base_offset, 4);
    std::memcpy(desc + 0x0C, &image_stride, 4);

    // Plane 0 (+0x18): Kind=1 (PitchLinear), Components=6, SampleFormat=3, Swizzle=0xE4 (RGBA)
    const u64 plane0_q0 = 0xE4030601ULL;
    const u64 plane0_q1 = static_cast<u64>(pitch_bytes);
    std::memcpy(desc + 0x18, &plane0_q0, 8);
    std::memcpy(desc + 0x20, &plane0_q1, 8);
}

// Builds a Mode-A Block-Linear A8B8G8R8 (little-endian RGBA8888) ImageDesc128.
// Verified against vi2.autogen 0x1111d0..0x111248 & 0x1839f0..0x183cd8.
void fillBlockLinearRgba8888Desc(u8 desc[128], u32 width, u32 height,
                                 u32 pitch_in_blocks, u8 block_height_log2,
                                 u32 image_stride, u8 color_fam = 1) {
    std::memset(desc, 0, 128);
    const u64 hdr = 0x02ULL |
                    (static_cast<u64>(color_fam << 2) << 8) |
                    (static_cast<u64>(width - 1) << 32) |
                    (static_cast<u64>(height - 1) << 48);
    std::memcpy(desc + 0x00, &hdr, 8);

    const u32 base_offset = 0;
    std::memcpy(desc + 0x08, &base_offset, 4);
    std::memcpy(desc + 0x0C, &image_stride, 4);

    // Plane 0 (+0x18): Kind=8 (PlatformBlock), Components=6, SampleFormat=3, Swizzle=0xE4 (RGBA)
    // qword 1: bits[31:0] = pitch_in_blocks, bits[39:32] = block_height_in_gobs_log2
    const u64 plane0_q0 = 0xE4030608ULL;
    const u64 plane0_q1 = static_cast<u64>(pitch_in_blocks) |
                          (static_cast<u64>(block_height_log2) << 32);
    std::memcpy(desc + 0x18, &plane0_q0, 8);
    std::memcpy(desc + 0x20, &plane0_q1, 8);
}

Result grvRegisterImages241(TipcService* grv, const GrvRegisterImages241In& in) {
    return tipcDispatchIn(grv, 241, in);
}

// --- vi2:m2 / TISystemSession<2> commands (verified against vi2.autogen 0x11b960) ---

Result m2OpenSelector(TipcService* root, u32 selector, TipcService* out_m2) {
    return tipcDispatchIn(root, 1, selector,
        .out_num_objects = 1,
        .out_objects = out_m2,
    );
}

Result m2RouteScreen(TipcService* m2, u64 screen_name, u64 display_name, u64 endpoint_name) {
    const struct {
        u64 screen_name;
        u64 display_name;
        u64 endpoint_name;
    } in = { screen_name, display_name, endpoint_name };
    static_assert(sizeof(in) == 24, "vi2:m2 cmd 521 payload must be 24 bytes");
    return tipcDispatchIn(m2, 521, in);
}

Result m2SetEnabled(TipcService* m2, bool enable) {
    const struct {
        u8 mode; // 1 = disable, 2 = enable
        u8 pad[3];
    } in = { static_cast<u8>(enable ? 2 : 1), {0, 0, 0} };
    static_assert(sizeof(in) == 4, "vi2:m2 cmd 526 payload must be 4 bytes");
    return tipcDispatchIn(m2, 526, in);
}

// --- IUserQuickSession commands (verified against libounce vi2.o) ---

Result uqsGetEventSlotCount(TipcService* uqs, u32* out_max) {
    return tipcDispatchOut(uqs, 3, *out_max);
}

Result uqsGetNotificationLimit(TipcService* uqs, u32* out_limit) {
    return tipcDispatchOut(uqs, 1, *out_limit);
}

Result uqsConfigureNotifications(TipcService* uqs, u32 limit, Handle* out_event) {
    return tipcDispatchIn(uqs, 11, limit,
        .out_handle_attrs = { SfOutHandleAttr_HipcCopy },
        .out_handles = out_event,
    );
}

Result uqsOpenDisplay(TipcService* uqs, u64 display_name, u32 notif_idx) {
    const struct __attribute__((packed)) {
        u64 name;
        u32 notif_idx;
    } in = { display_name, notif_idx };
    static_assert(sizeof(in) == 12, "uqs cmd 101 payload must be 12 bytes");
    return tipcDispatchIn(uqs, 101, in);
}

Result uqsCloseDisplay(TipcService* uqs, u64 display_name) {
    return tipcDispatchIn(uqs, 102, display_name);
}

Result uqsCreateLayer(TipcService* uqs, u64 layer_token, u32 destroy_notif, u32 avail_notif) {
    const struct {
        u64 token;
        u32 destroy_notif;
        u32 avail_notif;
    } in = { layer_token, destroy_notif, avail_notif };
    return tipcDispatchIn(uqs, 201, in);
}

Result uqsCloseLayer(TipcService* uqs, u64 layer_token) {
    return tipcDispatchIn(uqs, 202, layer_token);
}

Result uqsAttachLayer(TipcService* uqs, u64 layer_token, u64 display_name) {
    const struct {
        u64 token;
        u64 display_name;
    } in = { layer_token, display_name };
    return tipcDispatchIn(uqs, 251, in);
}

Result uqsDetachLayer(TipcService* uqs, u64 layer_token) {
    return tipcDispatchIn(uqs, 252, layer_token);
}

Result uqsSelectLayer(TipcService* uqs, u64 display_name, u64 endpoint_name, u64 layer_token) {
    const struct {
        u64 display_name;
        u64 endpoint_name;
        u64 layer_token;
    } in = { display_name, endpoint_name, layer_token };
    return tipcDispatchIn(uqs, 111, in);
}

Result uqsClearLayerSelection(TipcService* uqs, u64 display_name, u64 endpoint_name) {
    const struct {
        u64 display_name;
        u64 endpoint_name;
    } in = { display_name, endpoint_name };
    return tipcDispatchIn(uqs, 112, in);
}

struct UqsPresentIn {
    u64               layer_token;
    u8                slot;
    u8                pad[3];
    u32               image_id;
    Vi2PresentOptions options;
    Vi2Dependency     producer;
};
static_assert(sizeof(UqsPresentIn) == 96, "UqsPresentIn must be 96 bytes");

struct UqsPresentOut {
    u64           avail_slots;
    Vi2Dependency release;
};
static_assert(sizeof(UqsPresentOut) == 24, "UqsPresentOut must be 24 bytes");

Result uqsPresentLayer(TipcService* uqs, u64 layer_token, u8 slot, u32 image_id,
                       u32 width, u32 height, u64* out_slots) {
    UqsPresentIn in{};
    in.layer_token = layer_token;
    in.slot        = slot;
    in.image_id    = image_id;
    vi2MakeBasicPresentOptions(&in.options, width, height, armGetSystemTick());

    UqsPresentOut out{};
    const Result rc = tipcDispatchInOut(uqs, 229, in, out);
    if (R_SUCCEEDED(rc) && out_slots)
        *out_slots = out.avail_slots;
    return rc;
}

#endif // __SWITCH2__

} // namespace

Result Vi2GlobalOverlay::initialize(LogFn log_fn, void* log_user) {
    m_log_fn   = log_fn;
    m_log_user = log_user;

#if !defined(__SWITCH2__)
    return MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer);
#else
    if (m_ready)
        return 0;

    logf(m_log_fn, m_log_user, "[vi2-ovl] init start (%ux%u, pitch=%u, total=0x%x)\n",
         kWidth, kHeight, kPitchBytes, kTotalBufBytes);

    Result rc = openTipcService("vi2:v", &m_vi2v_root);
    logf(m_log_fn, m_log_user, "[vi2-ovl] sm('vi2:v') rc=0x%08x\n", rc);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_vi2v_open = true;

    rc = grvOpenSelector(&m_vi2v_root, 7, &m_grv);
    logf(m_log_fn, m_log_user, "[vi2-ovl] vi2:v cmd1(sel=7) rc=0x%08x\n", rc);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_grv_open = true;

    // Unbind any stale keyed process from a previous plugin reload, then bind
    // our live CUR_PROCESS_HANDLE via cmd 321 (keyed embedded /dev/nvmap).
    (void)grvUnbindProcessKeyed(&m_grv, kGrvProcKey);
    rc = grvBindProcessKeyed(&m_grv, kGrvProcKey, CUR_PROCESS_HANDLE);
    logf(m_log_fn, m_log_user, "[vi2-ovl] grv cmd321(bind keyed proc) rc=0x%08x\n", rc);
    if (R_FAILED(rc)) { shutdown(); return rc; }

    // In vi2.autogen 0x108890..0x108898: [x19+32] = 1 (kind), [x19+40] = q0 (client_id).
    rc = grvCreateUserQuick(&m_grv, kUqsClientId, 0, &m_uqs, &m_uqs_slot);
    logf(m_log_fn, m_log_user, "[vi2-ovl] grv cmd101(UserQuick id=0x%llx) rc=0x%08x slot=%u\n",
         static_cast<unsigned long long>(kUqsClientId), rc, m_uqs_slot);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_uqs_open = true;

    m_fb_mem = static_cast<u8*>(std::aligned_alloc(0x1000, kTotalBufBytes));
    if (!m_fb_mem) {
        logf(m_log_fn, m_log_user, "[vi2-ovl] aligned_alloc(0x%x) failed\n", kTotalBufBytes);
        shutdown();
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    std::memset(m_fb_mem, 0, kTotalBufBytes);
    armDCacheFlush(m_fb_mem, kTotalBufBytes);

    rc = grvNvmapAllocKeyed(&m_grv, kGrvProcKey, reinterpret_cast<u64>(m_fb_mem), kTotalBufBytes, &m_nvmap_handle);
    logf(m_log_fn, m_log_user, "[vi2-ovl] grv cmd323(heap=0x%llx) rc=0x%08x h=0x%x\n",
         static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(m_fb_mem)), rc, m_nvmap_handle);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_nvmap_ok = true;

    // Try Pitch-Linear first (zero-overhead direct pixel writes), then Block-Linear.
    struct RegAttempt {
        const char* label;
        bool block_linear;
        u32  w, h, stride;
        u8   bh_log2;
        u8   fam;
    };
    static const RegAttempt kAttempts[] = {
        { "PL 1280x720 fam=1", false, kWidth, kHeight, kSingleBufBytes, 0, 1 },
    };
    bool reg_ok = false;
    for (size_t i = 0; i < sizeof(kAttempts) / sizeof(kAttempts[0]); ++i) {
        const auto& a = kAttempts[i];
        GrvRegisterImages241In reg{};
        reg.slot          = m_uqs_slot;
        reg.base_image_id = 1;
        if (a.block_linear) {
            fillBlockLinearRgba8888Desc(reg.image_desc, a.w, a.h, (a.w * 4) / 64, a.bh_log2, a.stride, a.fam);
        } else {
            fillPitchLinearRgba8888Desc(reg.image_desc, a.w, a.h, a.w * 4, a.stride, a.fam);
        }
        reg.flags     = 0;
        reg.count     = kNumBufs;
        reg.base_addr = (static_cast<u64>(m_nvmap_handle) << 32);
        reg.end_addr  = (static_cast<u64>(m_nvmap_handle) << 32) | (kTotalBufBytes - 1);
        reg.nvmap_id  = m_nvmap_handle;
        reg.extra     = 0;

        rc = grvRegisterImages241(&m_grv, reg);
        logf(m_log_fn, m_log_user, "[vi2-ovl] grv cmd241(%s, id=0x%x) rc=0x%08x\n",
             a.label, m_nvmap_handle, rc);
        if (R_SUCCEEDED(rc)) {
            reg_ok = true;
            break;
        }
    }
    if (!reg_ok) { shutdown(); return rc; }

    // Initialize IUserQuickSession notifications (mirrors libounce vi2Initialize).
    u32 max_event_slot = 0;
    u32 notif_limit = 0;
    rc = uqsGetEventSlotCount(&m_uqs, &max_event_slot);
    logf(m_log_fn, m_log_user, "[vi2-ovl] uqs cmd3(evSlots) rc=0x%08x max=%u\n", rc, max_event_slot);
    if (R_FAILED(rc)) { shutdown(); return rc; }

    rc = uqsGetNotificationLimit(&m_uqs, &notif_limit);
    logf(m_log_fn, m_log_user, "[vi2-ovl] uqs cmd1(notifLim) rc=0x%08x lim=%u\n", rc, notif_limit);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    if (notif_limit > 0x3ff) notif_limit = 0x3ff;

    rc = uqsConfigureNotifications(&m_uqs, notif_limit, &m_notif_event);
    logf(m_log_fn, m_log_user, "[vi2-ovl] uqs cmd11(cfgNotif) rc=0x%08x ev=0x%x\n", rc, m_notif_event);
    if (R_FAILED(rc)) { shutdown(); return rc; }

    // Route screen2 -> ("test", "default") via vi2:m2 selector 0x8001 (priority -31)
    // while keeping screen0 -> ("default", "default") and screen1 -> ("overlay", "default")
    // intact so the Home Menu, games, and Quick Settings stay visible underneath.
    rc = openTipcService("vi2:m2", &m_vi2m2_root);
    logf(m_log_fn, m_log_user, "[vi2-ovl] sm('vi2:m2') rc=0x%08x\n", rc);
    if (R_SUCCEEDED(rc)) {
        m_vi2m2_root_open = true;
        rc = m2OpenSelector(&m_vi2m2_root, 0x8001, &m_vi2m2);
        logf(m_log_fn, m_log_user, "[vi2-ovl] vi2:m2 cmd1(sel=0x8001) rc=0x%08x\n", rc);
        if (R_SUCCEEDED(rc)) {
            m_vi2m2_open = true;
            // Query BOTH active application PID and Switch 2 qlaunch (Home Menu) PID via pm:dmnt.
            // Note: when a game is suspended in the background while on the Home Menu,
            // pmdmntGetApplicationProcessId still returns the suspended game's PID, which
            // would freeze screen0 if routed while the Home Menu is in front!
            u64 app_pid = 0;
            u64 qlaunch_pid = 0;
            Result pm_rc = pmdmntInitialize();
            Result app_rc = pm_rc;
            Result ql_rc  = pm_rc;
            if (R_SUCCEEDED(pm_rc)) {
                app_rc = pmdmntGetApplicationProcessId(&app_pid);
                ql_rc  = pmdmntGetProcessId(&qlaunch_pid, 0x0400000000001000ULL);
                pmdmntExit();
            }
            logf(m_log_fn, m_log_user,
                 "[vi2-ovl] pm:dmnt app_pid=0x%llx(rc=0x%x) qlaunch_pid=0x%llx(rc=0x%x)\n",
                 static_cast<unsigned long long>(app_pid), app_rc,
                 static_cast<unsigned long long>(qlaunch_pid), ql_rc);

            // Prefer qlaunch_pid when available on bring-up (Home Menu), else app_pid.
            const u64 fg_pid = (qlaunch_pid != 0) ? qlaunch_pid : app_pid;

            // cmd 521 takes (screen_name, kind, client_id) matching grv cmd 101's (1, q0).
            // Pre-configure routing but keep vi2:m2 DISABLED at idle so screen0 stays 100% live;
            // setRouteEnabled(true) turns disp@1 on only while Ultrahand/overlay is open.
            Result r0 = 0;
            if (fg_pid != 0)
                r0 = m2RouteScreen(&m_vi2m2, packName8("screen0"), kUqsKind, fg_pid);
            const Result r1 = m2RouteScreen(&m_vi2m2, packName8("screen1"), kUqsKind, kUqsClientId);
            const Result r2 = m2RouteScreen(&m_vi2m2, packName8("screen2"), kUqsKind, kUqsClientId);
            logf(m_log_fn, m_log_user,
                 "[vi2-ovl] m2 pre-routed s0(0x%llx)=0x%x s1(0x%llx)=0x%x s2=0x%x (idle OFF)\n",
                 static_cast<unsigned long long>(fg_pid), r0,
                 static_cast<unsigned long long>(kUqsClientId), r1, r2);
        }
    }

    // Open "overlay" (screen1 / disp@1), falling back to "overlay0" (screen2 / disp@2).
    static const char* kCandidates[] = { "overlay", "overlay0" };
    m_endpoint_name = packName8("default");
    m_layer_token   = 0x4D48554400000001ULL; // 'MHUD' + 1

    bool opened = false;
    for (size_t i = 0; i < sizeof(kCandidates) / sizeof(kCandidates[0]); ++i) {
        const char* cname = kCandidates[i];
        const u64 dname = packName8(cname);

        rc = uqsOpenDisplay(&m_uqs, dname, 1);
        logf(m_log_fn, m_log_user, "[vi2-ovl] uqs OpenDisplay('%s') rc=0x%08x\n", cname, rc);
        if (R_FAILED(rc))
            continue;
        m_display_name = dname;
        m_display_open = true;

        rc = uqsCreateLayer(&m_uqs, m_layer_token, 2, 3);
        logf(m_log_fn, m_log_user, "[vi2-ovl] uqs CreateLayer rc=0x%08x\n", rc);
        if (R_FAILED(rc)) {
            uqsCloseDisplay(&m_uqs, m_display_name);
            m_display_open = false;
            continue;
        }
        m_layer_open = true;

        rc = uqsAttachLayer(&m_uqs, m_layer_token, m_display_name);
        logf(m_log_fn, m_log_user, "[vi2-ovl] uqs AttachLayer rc=0x%08x\n", rc);
        if (R_FAILED(rc)) {
            uqsCloseLayer(&m_uqs, m_layer_token);
            m_layer_open = false;
            uqsCloseDisplay(&m_uqs, m_display_name);
            m_display_open = false;
            continue;
        }
        m_layer_attach = true;

        rc = uqsSelectLayer(&m_uqs, m_display_name, m_endpoint_name, m_layer_token);
        logf(m_log_fn, m_log_user, "[vi2-ovl] uqs SelectLayer('%s','default') rc=0x%08x\n", cname, rc);
        if (R_FAILED(rc)) {
            uqsDetachLayer(&m_uqs, m_layer_token);
            m_layer_attach = false;
            uqsCloseLayer(&m_uqs, m_layer_token);
            m_layer_open = false;
            uqsCloseDisplay(&m_uqs, m_display_name);
            m_display_open = false;
            continue;
        }
        m_layer_select = true;
        opened = true;
        logf(m_log_fn, m_log_user, "[vi2-ovl] READY on display '%s'!\n", cname);
        break;
    }

    if (!opened) {
        shutdown();
        return R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_NotFound);
    }

    m_cur_buf       = 0;
    m_present_count = 0;
    m_ready         = true;
    return 0;
#endif
}

void Vi2GlobalOverlay::shutdown() {
#if defined(__SWITCH2__)
    if (m_vi2m2_open) {
        if (m_vi2m2_enabled) {
            m2SetEnabled(&m_vi2m2, false);
            m_vi2m2_enabled = false;
        }
        tipcClose(&m_vi2m2);
        m_vi2m2_open = false;
    }
    if (m_vi2m2_root_open) {
        tipcClose(&m_vi2m2_root);
        m_vi2m2_root_open = false;
    }
    if (m_uqs_open) {
        if (m_layer_select) {
            uqsClearLayerSelection(&m_uqs, m_display_name, m_endpoint_name);
            m_layer_select = false;
        }
        if (m_layer_attach) {
            uqsDetachLayer(&m_uqs, m_layer_token);
            m_layer_attach = false;
        }
        if (m_layer_open) {
            uqsCloseLayer(&m_uqs, m_layer_token);
            m_layer_open = false;
        }
        if (m_display_open) {
            uqsCloseDisplay(&m_uqs, m_display_name);
            m_display_open = false;
        }
    }
    if (m_notif_event != INVALID_HANDLE) {
        svcCloseHandle(m_notif_event);
        m_notif_event = INVALID_HANDLE;
    }
    if (m_grv_open) {
        if (m_nvmap_ok) {
            grvNvmapFreeKeyed(&m_grv, kGrvProcKey, m_nvmap_handle);
            m_nvmap_handle = 0;
            m_nvmap_ok = false;
        }
        if (m_uqs_open) {
            grvDestroyUserQuick(&m_grv, m_uqs_slot);
        }
        grvUnbindProcessKeyed(&m_grv, kGrvProcKey);
    }
    if (m_uqs_open) {
        tipcClose(&m_uqs);
        m_uqs_open = false;
    }
    if (m_grv_open) {
        tipcClose(&m_grv);
        m_grv_open = false;
    }
    if (m_vi2v_open) {
        tipcClose(&m_vi2v_root);
        m_vi2v_open = false;
    }
    if (m_fb_mem) {
        std::free(m_fb_mem);
        m_fb_mem = nullptr;
    }
#endif
    m_ready = false;
}

void Vi2GlobalOverlay::setRouteEnabled(bool enable) {
#if defined(__SWITCH2__)
    if (!m_vi2m2_open || enable == m_vi2m2_enabled)
        return;
    const Result rc = m2SetEnabled(&m_vi2m2, enable);
    if (R_SUCCEEDED(rc))
        m_vi2m2_enabled = enable;
    logf(m_log_fn, m_log_user, "[vi2-ovl] m2 setRouteEnabled(%u) rc=0x%08x\n",
         enable ? 1u : 0u, rc);
#else
    (void)enable;
#endif
}

uint32_t* Vi2GlobalOverlay::beginFrame(uint32_t* out_stride_px) {
    if (out_stride_px) *out_stride_px = kWidth;
#if defined(__SWITCH2__)
    if (!m_ready || !m_fb_mem) return nullptr;
    return reinterpret_cast<uint32_t*>(m_fb_mem + static_cast<size_t>(m_cur_buf) * kSingleBufBytes);
#else
    return nullptr;
#endif
}

Result Vi2GlobalOverlay::presentFrame() {
#if !defined(__SWITCH2__)
    return MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer);
#else
    if (!m_ready || !m_fb_mem)
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);

    u8* buf = m_fb_mem + static_cast<size_t>(m_cur_buf) * kSingleBufBytes;
    armDCacheFlush(buf, kSingleBufBytes);

    u64 avail_slots = 0;
    const u32 image_id = 1u + static_cast<u32>(m_cur_buf);
    const Result rc = uqsPresentLayer(&m_uqs, m_layer_token, m_cur_buf, image_id,
                                      kWidth, kHeight, &avail_slots);
    if (m_present_count < 4 || R_FAILED(rc)) {
        logf(m_log_fn, m_log_user,
             "[vi2-ovl] PresentLayer(#%u slot=%u img=%u) rc=0x%08x avail=0x%llx\n",
             m_present_count, static_cast<unsigned>(m_cur_buf), image_id,
             rc, static_cast<unsigned long long>(avail_slots));
    }
    ++m_present_count;
    m_cur_buf ^= 1u;
    return rc;
#endif
}

} // namespace mangohud
