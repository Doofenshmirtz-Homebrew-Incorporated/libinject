// SPDX-License-Identifier: MIT
#include "ovlloader_client.h"

#include <kaihen.h>
#include <string.h>

// Shared RO -> HEN plugin opener provided by mangohud_client.c so subsdk9
// reuses a single ldr:ro AttachProcess session.
extern Result mangohudClientOpenNamedPlugin(const char* name, Service* out_service);

static Service s_OvlPlugin;
static bool    s_OvlAttempted = false;

uint32_t ovlloaderClientConnect(void) {
    if (serviceIsActive(&s_OvlPlugin))
        return 0;
    s_OvlAttempted = true;
    return mangohudClientOpenNamedPlugin(OVLLOADER_PLUGIN_NAME, &s_OvlPlugin);
}

bool ovlloaderClientIsConnected(void) {
    return serviceIsActive(&s_OvlPlugin);
}

uint32_t ovlloaderClientGetState(const OvlInputState* in, OvlDisplayState* out) {
    if (!in || !out)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_OvlPlugin)) {
        if (s_OvlAttempted)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    return serviceDispatchInOut(&s_OvlPlugin, OvlLoaderCmd_GetState, *in, *out);
}

uint32_t ovlloaderClientGetFramebuffer(uint32_t last_seq, void* dst, size_t dst_size,
                                       OvlFrameReply* out_reply) {
    if (!dst || dst_size == 0 || !out_reply)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_OvlPlugin))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return serviceDispatchInOut(&s_OvlPlugin, OvlLoaderCmd_GetFramebuffer, last_seq, *out_reply,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { dst, dst_size } },
    );
}

uint32_t ovlloaderClientLaunchOverlay(const char* path) {
    if (!path || !path[0])
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_OvlPlugin)) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    char req[120];
    memset(req, 0, sizeof(req));
    strncpy(req, path, sizeof(req) - 1);
    u32 out_rc = 0;
    Result rc = serviceDispatchInOut(&s_OvlPlugin, OvlLoaderCmd_LaunchOverlay, req, out_rc);
    return R_FAILED(rc) ? rc : out_rc;
}

uint32_t ovlloaderClientSetVisible(uint32_t mode, uint32_t* out_active) {
    if (!serviceIsActive(&s_OvlPlugin)) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    u32 active = 0;
    Result rc = serviceDispatchInOut(&s_OvlPlugin, OvlLoaderCmd_SetVisible, mode, active);
    if (out_active && R_SUCCEEDED(rc))
        *out_active = active;
    return rc;
}
