// SPDX-License-Identifier: MIT
#include "ovlloader_client.h"

#include <kaihen.h>
#include <string.h>

// Embedded ovlloader now runs inside libinject-plugin.nso, so reuse its
// existing PluginService session (zero 4th plugin process!).
extern uint32_t mangohudClientConnect(void);
extern Service* mangohudClientBorrowPluginService(void);
extern void     mangohudClientDisconnectPlugin(void);
extern Result   mangohudClientRunPluginAction(const char* name, uint32_t action);

static bool s_OvlAttempted = false;

uint32_t ovlloaderClientConnect(void) {
    if (mangohudClientBorrowPluginService() != NULL)
        return 0;
    s_OvlAttempted = true;
    return mangohudClientConnect();
}

void ovlloaderClientDisconnect(void) {
    mangohudClientDisconnectPlugin();
    s_OvlAttempted = false;
}

uint32_t ovlloaderClientRestartPlugin(void) {
    ovlloaderClientDisconnect();
    return mangohudClientRunPluginAction("libinject-plugin", HenPluginAction_Restart);
}

bool ovlloaderClientIsConnected(void) {
    return mangohudClientBorrowPluginService() != NULL;
}

uint32_t ovlloaderClientGetState(const OvlInputState* in, OvlDisplayState* out) {
    if (!in || !out)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Service* srv = mangohudClientBorrowPluginService();
    if (!srv) {
        if (s_OvlAttempted)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
        srv = mangohudClientBorrowPluginService();
        if (!srv)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    }
    return serviceDispatchInOut(srv, OvlLoaderCmd_GetState, *in, *out);
}

uint32_t ovlloaderClientGetFramebuffer(uint32_t last_seq, void* dst, size_t dst_size,
                                       OvlFrameReply* out_reply) {
    if (!dst || dst_size == 0 || !out_reply)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Service* srv = mangohudClientBorrowPluginService();
    if (!srv)
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return serviceDispatchInOut(srv, OvlLoaderCmd_GetFramebuffer, last_seq, *out_reply,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { dst, dst_size } },
    );
}

uint32_t ovlloaderClientLaunchOverlay(const char* path) {
    if (!path || !path[0])
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Service* srv = mangohudClientBorrowPluginService();
    if (!srv) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
        srv = mangohudClientBorrowPluginService();
        if (!srv)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    }
    char req[120];
    memset(req, 0, sizeof(req));
    strncpy(req, path, sizeof(req) - 1);
    u32 out_rc = 0;
    Result rc = serviceDispatchInOut(srv, OvlLoaderCmd_LaunchOverlay, req, out_rc);
    return R_FAILED(rc) ? rc : out_rc;
}

uint32_t ovlloaderClientSetVisible(uint32_t mode, uint32_t* out_active) {
    Service* srv = mangohudClientBorrowPluginService();
    if (!srv) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
        srv = mangohudClientBorrowPluginService();
        if (!srv)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    }
    u32 active = 0;
    Result rc = serviceDispatchInOut(srv, OvlLoaderCmd_SetVisible, mode, active);
    if (out_active && R_SUCCEEDED(rc))
        *out_active = active;
    return rc;
}
