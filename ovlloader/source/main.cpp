// SPDX-License-Identifier: MIT
// Switch 2 kaiHEN plugin port of WerWolv/nx-ovlloader integrated with libinject.
//
// Deployed to: sdmc:/kaihen/plugins/nx-ovlloader.nso
// Published HEN plugin service name: "nx-ovlloader"
#include "ovl_fb.hpp"
#include "ovl_loader.hpp"
#include "vi_nv_virt.hpp"
#include "../../common/ovlloader_ipc.h"
#include "../../common/kaihen_plugin_settings_compat.h"

#include <kaihen/plugin.h>
#include <switch.h>

#include <cstdio>
#include <cstring>

extern "C" {
u32 __nx_applet_type = AppletType_None;
// Start with a lean 2 MiB heap (matching libinject-plugin) so HEN bootstrap
// alongside SmileBASIC never starves the system/applet pool. OvlLoader expands
// the heap to 12 MiB via svcSetHeapSize on demand when an .ovl is launched.
size_t __nx_heap_size = 0x200000;
u32 __nx_fs_num_sessions = 1;

alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

volatile u64  g_ovl_nro_base = 0;
volatile u64  g_ovl_nro_size = 0;
u8            g_ovl_saved_tls[0x100] = {};
volatile bool g_ovl_has_saved_tls = false;

static Mutex g_log_lock;
static bool  g_log_lock_inited = false;

void ovlLogLine(const char* line) {
    if (!line || !line[0]) return;
    if (g_log_lock_inited) mutexLock(&g_log_lock);
    FsFileSystem sdmc{};
    if (R_SUCCEEDED(fsOpenSdCardFileSystem(&sdmc))) {
        fsFsCreateDirectory(&sdmc, "/kaihen/logs");
        fsFsCreateFile(&sdmc, "/kaihen/logs/nx-ovlloader.log", 0, 0);
        FsFile f{};
        if (R_SUCCEEDED(fsFsOpenFile(&sdmc, "/kaihen/logs/nx-ovlloader.log",
                                     FsOpenMode_Write | FsOpenMode_Append, &f))) {
            s64 sz = 0;
            fsFileGetSize(&f, &sz);
            fsFileWrite(&f, sz, line, std::strlen(line), FsWriteOption_Flush);
            fsFileClose(&f);
            fsFsCommit(&sdmc);
        }
        fsFsClose(&sdmc);
    }
    if (g_log_lock_inited) mutexUnlock(&g_log_lock);
}

void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    if (!ctx) return;
    const u64 base = g_ovl_nro_base;
    const u64 pc   = ctx->pc.x;
    const u64 lr   = ctx->lr.x;
    const u64 far  = ctx->far.x;
    const u64 pc_off = (base && pc >= base) ? (pc - base) : 0;
    const u64 lr_off = (base && lr >= base) ? (lr - base) : 0;

    char buf[384];
    const int n = std::snprintf(
        buf, sizeof(buf),
        "CRASH desc=0x%x esr=0x%x far=0x%llx\n"
        "  pc=0x%llx (nro+0x%llx)\n"
        "  lr=0x%llx (nro+0x%llx)\n"
        "  sp=0x%llx nro_base=0x%llx\n"
        "  x0=0x%llx x1=0x%llx x2=0x%llx x3=0x%llx\n",
        ctx->error_desc, ctx->esr, static_cast<unsigned long long>(far),
        static_cast<unsigned long long>(pc), static_cast<unsigned long long>(pc_off),
        static_cast<unsigned long long>(lr), static_cast<unsigned long long>(lr_off),
        static_cast<unsigned long long>(ctx->sp.x), static_cast<unsigned long long>(base),
        static_cast<unsigned long long>(ctx->cpu_gprs[0].x),
        static_cast<unsigned long long>(ctx->cpu_gprs[1].x),
        static_cast<unsigned long long>(ctx->cpu_gprs[2].x),
        static_cast<unsigned long long>(ctx->cpu_gprs[3].x));

    // Do not wait on mutex inside crash handler (crashing thread might own it).
    g_log_lock_inited = false;
    if (n > 0)
        ovlLogLine(buf);
    svcExitProcess();
}

void __appInit(void) {}
void __appExit(void) {}
}

namespace {

ovlloader::VirtualFramebuffer g_fb;
ovlloader::SmVirtualizer      g_sm_virt;
ovlloader::OvlLoader          g_loader;
ovlloader::VirtServiceHandles g_virt_handles{};
Mutex                         g_init_lock;
bool                          g_init_lock_inited = false;
bool                          g_runtime_started  = false;
bool                          g_fs_inited        = false;

/// Lazily initializes setsys, fs, SmVirtualizer, and OvlLoader on the first
/// overlay launch request so nx-ovlloader does ZERO background work during
/// HEN bootstrap, SmileBASIC, or HOME Menu!
bool ensureOverlayRuntimeStarted() {
    if (g_init_lock_inited) mutexLock(&g_init_lock);
    if (!g_runtime_started) {
        if (R_SUCCEEDED(setsysInitialize())) {
            SetSysFirmwareVersion fw{};
            if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
                hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
            setsysExit();
        }
        g_fs_inited = R_SUCCEEDED(fsInitialize());
        const Handle upstream_sm = pluginRuntimeBorrowSmSession();
        const Handle fs_root     = pluginRuntimeBorrowFilesystemRoot();
        if (R_SUCCEEDED(g_sm_virt.start(&g_fb, upstream_sm, &g_virt_handles)) &&
            R_SUCCEEDED(g_loader.start(&g_fb, &g_sm_virt, g_virt_handles, fs_root, upstream_sm))) {
            g_runtime_started = true;
        }
    }
    const bool ready = g_runtime_started;
    if (g_init_lock_inited) mutexUnlock(&g_init_lock);
    return ready;
}

KaihenPluginSetting g_settings[] = {
    {
        .key   = "visible",
        .label = "Show Tesla / OVL Overlay",
        .type  = KaihenPluginSetting_Bool,
        .value = 0,
        .min   = 0,
        .max   = 1,
        .step  = 1,
    },
};

Result applySettings(void* context, const KaihenPluginSetting* setting) {
    (void)context;
    if (!setting) return 0;
    if (std::strcmp(setting->key, "visible") == 0) {
        g_fb.setVisible(setting->value != 0);
    }
    return 0;
}

KaihenPluginSettingsTable g_settings_table = {
    .name     = "nx-ovlloader",
    .settings = g_settings,
    .count    = sizeof(g_settings) / sizeof(g_settings[0]),
    .apply    = applySettings,
    .context  = nullptr,
};

Result handlePluginCommand(u32 command_id, const void* input, size_t input_size,
                           void* output, size_t* output_size,
                           PluginServiceBuffers* buffers, void* context) {
    (void)context;

    if (command_id >= KaihenPluginSettingsCommand_GetInfo &&
        command_id <= KaihenPluginSettingsCommand_SetSetting) {
        g_settings[0].value = g_fb.isVisible() ? 1 : 0;
        return kaihenPluginSettingsHandle(&g_settings_table, command_id,
                                          input, input_size, output, output_size);
    }

    switch (command_id) {
    case OvlLoaderCmd_GetState: {
        if (input && input_size >= sizeof(OvlInputState)) {
            OvlInputState in{};
            std::memcpy(&in, input, sizeof(in));
            g_fb.updateInput(in);
            if (in.toggle_requested) {
                OvlDisplayState cur{};
                g_fb.getDisplayState(&cur);
                if (!cur.ovl_loaded && ensureOverlayRuntimeStarted())
                    (void)g_loader.requestLaunch(ovlloader::OvlLoader::kDefaultOvlPath);
            }
        }
        OvlDisplayState st{};
        g_fb.getDisplayState(&st);
        std::memcpy(output, &st, sizeof(st));
        *output_size = sizeof(st);
        return 0;
    }
    case OvlLoaderCmd_GetFramebuffer: {
        u32 last_seq = 0;
        if (input && input_size >= sizeof(last_seq))
            std::memcpy(&last_seq, input, sizeof(last_seq));
        OvlFrameReply rep{};
        g_fb.copyFramebuffer(last_seq,
                             buffers ? buffers->recv_buf : nullptr,
                             buffers ? buffers->recv_buf_size : 0,
                             &rep);
        std::memcpy(output, &rep, sizeof(rep));
        *output_size = sizeof(rep);
        return 0;
    }
    case OvlLoaderCmd_LaunchOverlay: {
        if (!ensureOverlayRuntimeStarted()) {
            const u32 rc = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
            std::memcpy(output, &rc, sizeof(rc));
            *output_size = sizeof(rc);
            return 0;
        }
        char path[121] = {};
        if (input && input_size > 0) {
            const size_t n = input_size < 120 ? input_size : 120;
            std::memcpy(path, input, n);
            path[n] = '\0';
        }
        const u32 rc = static_cast<u32>(g_loader.requestLaunch(path));
        std::memcpy(output, &rc, sizeof(rc));
        *output_size = sizeof(rc);
        return 0;
    }
    case OvlLoaderCmd_SetVisible: {
        u32 mode = 2;
        if (input && input_size >= sizeof(mode))
            std::memcpy(&mode, input, sizeof(mode));
        if (mode == 0) g_fb.setVisible(false);
        else if (mode == 1) g_fb.setVisible(true);
        else g_fb.setVisible(!g_fb.isVisible());
        const u32 active = g_fb.isVisible() ? 1u : 0u;
        std::memcpy(output, &active, sizeof(active));
        *output_size = sizeof(active);
        return 0;
    }
    default:
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }
}

} // namespace

int main(void) {
    Handle ready_event = INVALID_HANDLE;
    Handle control_session = INVALID_HANDLE;
    Result rc = pluginRuntimeInitializeWithService(&ready_event, &control_session);
    if (R_FAILED(rc))
        return static_cast<int>(rc);

    mutexInit(&g_log_lock);
    g_log_lock_inited = true;
    mutexInit(&g_init_lock);
    g_init_lock_inited = true;
    g_fb.init();

    PluginService service{};
    rc = pluginServiceStartEx(&service, control_session, handlePluginCommand, nullptr);

    Handle exit_event = INVALID_HANDLE;
    if (R_SUCCEEDED(rc))
        (void)pluginServiceAcceptExit(&service, &exit_event);

    // Signal bootstrap immediately and stay completely idle (no setsys, no fs,
    // no virtualizer/loader threads) until libinject requests an .ovl launch.
    if (ready_event != INVALID_HANDLE)
        svcSignalEvent(ready_event);

    if (R_SUCCEEDED(rc)) {
        if (exit_event != INVALID_HANDLE) {
            svcWaitSynchronizationSingle(exit_event, UINT64_MAX);
        } else {
            for (;;)
                svcSleepThread(1000000000ULL);
        }
    }

    // Stop IPC servers first so any active .ovl or client sees ConnectionClosed.
    if (service.started)
        pluginServiceStop(&service);
    if (g_runtime_started) {
        g_sm_virt.stop();
        OvlDisplayState cur{};
        g_fb.getDisplayState(&cur);
        if (!cur.ovl_loaded)
            g_loader.stop();
        g_runtime_started = false;
    }
    if (g_virt_handles.sm_proxy != INVALID_HANDLE) svcCloseHandle(g_virt_handles.sm_proxy);
    if (g_virt_handles.vi_mgr   != INVALID_HANDLE) svcCloseHandle(g_virt_handles.vi_mgr);
    if (g_virt_handles.nvdrv    != INVALID_HANDLE) svcCloseHandle(g_virt_handles.nvdrv);
    if (g_virt_handles.hidsys   != INVALID_HANDLE) svcCloseHandle(g_virt_handles.hidsys);
    if (g_virt_handles.pl_user  != INVALID_HANDLE) svcCloseHandle(g_virt_handles.pl_user);
    if (g_fs_inited)
        fsExit();
    pluginRuntimeExit();
    return static_cast<int>(rc);
}
