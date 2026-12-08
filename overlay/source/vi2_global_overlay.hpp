// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <switch.h>

namespace mangohud {

class Vi2GlobalOverlay {
public:
    using LogFn = void (*)(void* user, const char* line);

    static constexpr uint32_t kWidth          = 1280;
    static constexpr uint32_t kHeight         = 720;
    static constexpr uint32_t kPitchBytes     = kWidth * 4;              // 5120 B (256-byte aligned)
    static constexpr uint32_t kSingleBufBytes = kPitchBytes * kHeight;   // 3686400 B = 0x384000 (4 KiB aligned)
    static constexpr uint32_t kNumBufs        = 2;
    static constexpr uint32_t kTotalBufBytes  = kSingleBufBytes * kNumBufs; // 7372800 B = 0x708000

    Result initialize(LogFn log_fn, void* log_user);
    void   shutdown();

    bool isReady() const { return m_ready; }

    // Enables/disables the vi2:m2(0x8001) hardware overlay route on demand.
    // Kept OFF at idle so screen0 (Home Menu / games) stays 100% live; turned ON
    // while Ultrahand / global overlay is open and turned OFF immediately on close.
    void setRouteEnabled(bool enable);
    bool isRouteEnabled() const {
#if defined(__SWITCH2__)
        return m_vi2m2_enabled;
#else
        return false;
#endif
    }

    // Returns pointer to the current back-buffer (RGBA8888 pitch-linear) and stride in pixels.
    uint32_t* beginFrame(uint32_t* out_stride_px);

    // Flushes DCache for the back-buffer and presents it via IUserQuickSession::PresentLayer.
    Result presentFrame();

private:
#if defined(__SWITCH2__)
    TipcService m_vi2v_root{};
    TipcService m_grv{};
    TipcService m_uqs{};
    TipcService m_vi2m2_root{};
    TipcService m_vi2m2{};
    Handle      m_notif_event = INVALID_HANDLE;

    bool     m_vi2v_open    = false;
    bool     m_grv_open     = false;
    bool     m_uqs_open     = false;
    bool     m_vi2m2_root_open = false;
    bool     m_vi2m2_open   = false;
    bool     m_vi2m2_enabled = false;
    bool     m_nvmap_ok     = false;
    bool     m_display_open = false;
    bool     m_layer_open   = false;
    bool     m_layer_attach = false;
    bool     m_layer_select = false;

    u32      m_uqs_slot     = 0;
    u32      m_nvmap_handle = 0;
    u8*      m_fb_mem       = nullptr;
    u64      m_display_name = 0;
    u64      m_endpoint_name = 0;
    u64      m_layer_token  = 0;
    u8       m_cur_buf      = 0;
    u32      m_present_count = 0;
#endif
    LogFn    m_log_fn   = nullptr;
    void*    m_log_user = nullptr;
    bool     m_ready    = false;
};

} // namespace mangohud
