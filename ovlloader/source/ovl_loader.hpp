// SPDX-License-Identifier: MIT
// Switch 2 kaiHEN .ovl (NRO) loader loop using ldr:ro (no svcMapProcessCodeMemory).
#pragma once

#include "ovl_fb.hpp"
#include <switch.h>
#include <atomic>
#include <cstdint>

namespace ovlloader {

class OvlLoader {
public:
    static constexpr const char* kDefaultOvlPath = "sdmc:/switch/.overlays/ovlmenu.ovl";

    /// Initializes the loader. `sm_override_handle` is the client session to
    /// SmVirtualizer (passed to .ovl via EntryType_OverrideService "sm:").
    Result start(VirtualFramebuffer* fb, Handle sm_override_handle, Handle fs_override_handle);
    void stop();

    /// Requests loading/switching to a specific .ovl path on the next cycle
    /// (or immediately if idle).
    Result requestLaunch(const char* path);

private:
    static void threadEntry(void* arg);
    void runLoop();
    Result loadAndRunOne(const char* path, const char* argv_str, int32_t* out_ret);

    VirtualFramebuffer* m_fb = nullptr;
    Handle m_sm_override = INVALID_HANDLE;
    Handle m_fs_override = INVALID_HANDLE;

    Thread m_thread{};
    bool   m_thread_started = false;
    std::atomic<bool> m_stop{false};

    Mutex m_req_lock{};
    char  m_next_path[512] = {};
    char  m_next_argv[2048] = {};
    char  m_pending_launch[512] = {};
    bool  m_has_pending_launch = false;

    void*  m_ovl_heap = nullptr;
    size_t m_ovl_heap_size = 0;
    u128   m_user_id_storage = 0;
    Result m_last_ret = 0;
};

} // namespace ovlloader
