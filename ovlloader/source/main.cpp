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

#include <cstring>

extern "C" {
u32 __nx_applet_type = AppletType_None;
// 12 MiB plugin heap: 6 MiB for .ovl OverrideHeap (matching stock nx-ovlloader's
// 0x600000 so Ultrahand-Overlay v2.6.5 fits cleanly) + NRO/BSS buffers + runtime.
size_t __nx_heap_size = 0xC00000;
u32 __nx_fs_num_sessions = 2;

void __appInit(void) {}
void __appExit(void) {}
}

namespace {

ovlloader::VirtualFramebuffer g_fb;
ovlloader::SmVirtualizer      g_sm_virt;
ovlloader::OvlLoader          g_loader;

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

    // Initialize firmware version for libnx / .ovl hosversionGet().
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw{};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }

    (void)fsInitialize();
    g_fb.init();

    Handle sm_client = INVALID_HANDLE;
    const Handle upstream_sm = pluginRuntimeBorrowSmSession();
    const Handle fs_root     = pluginRuntimeBorrowFilesystemRoot();
    (void)g_sm_virt.start(&g_fb, upstream_sm, &sm_client);

    PluginService service{};
    rc = pluginServiceStartEx(&service, control_session, handlePluginCommand, nullptr);

    // Signal ready to kaiHEN bootstrap before starting the .ovl loader thread,
    // so boot never blocks waiting on SD card I/O or an .ovl's init.
    if (ready_event != INVALID_HANDLE)
        svcSignalEvent(ready_event);

    if (R_SUCCEEDED(rc)) {
        (void)g_loader.start(&g_fb, sm_client, fs_root);

        // Keep plugin alive indefinitely until HEN shuts down.
        for (;;)
            svcSleepThread(1000000000ULL);
    }

    g_loader.stop();
    if (service.started)
        pluginServiceStop(&service);
    g_sm_virt.stop();
    if (sm_client != INVALID_HANDLE)
        svcCloseHandle(sm_client);
    fsExit();
    pluginRuntimeExit();
    return static_cast<int>(rc);
}
