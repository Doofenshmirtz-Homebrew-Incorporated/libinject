// SPDX-License-Identifier: MIT
#include "ovlloader_client.h"

#include <kaihen.h>
#include <string.h>

// OvlLoader & global overlay are now built directly into kaiHEN as the
// resident "kaihen-overlay" system service. Connect to it directly so
// subsdk9 never clashes with VI2 and reuses kaiHEN's unified overlay API.
#define KAIHEN_OVERLAY_SERVICE_NAME      "kaihen-overlay"
#define KAIHEN_OVERLAY_CMD_PUSH_TOAST    2u
#define KAIHEN_OVERLAY_CMD_REGISTER_APP  10u
#define KAIHEN_OVERLAY_CMD_UNREG_APP     11u
#define KAIHEN_OVERLAY_CMD_UPDATE_APP    12u
#define KAIHEN_OVERLAY_CMD_HOOK_ACT      34u

typedef struct {
    u32  style;
    u32  duration_ms;
    u32  accent_rgba;
    u32  reserved;
    char title[48];
    char body[96];
    char source_app[32];
} KaihenOverlayToastWire;

typedef struct {
    char id[32];
    char display_name[48];
    char badge_text[64];
    char ovl_path[128];
    u32  accent_rgba;
    u32  flags;
} KaihenOverlayAppDescWire;

typedef struct {
    u32  app_handle;
    u32  accent_rgba;
    u8   visible;
    u8   reserved[3];
    char badge_text[64];
} KaihenOverlayAppStatusWire;

extern Result libinjectOpenNamedPlugin(const char* plugin_name, Service* out_service);
extern Result libinjectRunPluginAction(const char* name, uint32_t action);

static Service  s_Ovl = {};
static bool     s_OvlAttempted = false;
static uint32_t s_RegHandles[16] = {};
static size_t   s_RegCount = 0;

static void copyStrBounded(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    memset(dst, 0, cap);
    if (!src) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
}

uint32_t ovlloaderClientConnect(void) {
    if (serviceIsActive(&s_Ovl))
        return 0;
    s_OvlAttempted = true;
    return libinjectOpenNamedPlugin(KAIHEN_OVERLAY_SERVICE_NAME, &s_Ovl);
}

void ovlloaderClientDisconnect(void) {
    if (serviceIsActive(&s_Ovl)) {
        for (size_t i = 0; i < s_RegCount; ++i) {
            if (s_RegHandles[i] != 0)
                (void)serviceDispatchIn(&s_Ovl, KAIHEN_OVERLAY_CMD_UNREG_APP, s_RegHandles[i]);
        }
        s_RegCount = 0;
        const u8 inactive = 0;
        (void)serviceDispatchIn(&s_Ovl, KAIHEN_OVERLAY_CMD_HOOK_ACT, inactive);
        serviceClose(&s_Ovl);
    }
    s_OvlAttempted = false;
}

uint32_t ovlloaderClientRestartPlugin(void) {
    ovlloaderClientDisconnect();
    return libinjectRunPluginAction(KAIHEN_OVERLAY_SERVICE_NAME, HenPluginAction_Restart);
}

bool ovlloaderClientIsConnected(void) {
    return serviceIsActive(&s_Ovl);
}

uint32_t ovlloaderClientGetState(const OvlInputState* in, OvlDisplayState* out) {
    if (!in || !out)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Ovl)) {
        if (s_OvlAttempted)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    const u8 active = 1;
    (void)serviceDispatchIn(&s_Ovl, KAIHEN_OVERLAY_CMD_HOOK_ACT, active);
    return serviceDispatchInOut(&s_Ovl, OvlLoaderCmd_GetState, *in, *out);
}

uint32_t ovlloaderClientGetFramebuffer(uint32_t last_seq, void* dst, size_t dst_size,
                                       OvlFrameReply* out_reply) {
    if (!dst || dst_size == 0 || !out_reply)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Ovl))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return serviceDispatchInOut(&s_Ovl, OvlLoaderCmd_GetFramebuffer, last_seq, *out_reply,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { dst, dst_size } },
    );
}

uint32_t ovlloaderClientGetToastFrame(uint32_t last_seq, void* dst, size_t dst_size,
                                      OvlFrameReply* out_reply) {
    if (!dst || dst_size == 0 || !out_reply)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Ovl))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return serviceDispatchInOut(&s_Ovl, OvlLoaderCmd_GetToastFrame, last_seq, *out_reply,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { dst, dst_size } },
    );
}

uint32_t ovlloaderClientLaunchOverlay(const char* path) {
    if (!path || !path[0])
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Ovl)) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    char req[120];
    memset(req, 0, sizeof(req));
    strncpy(req, path, sizeof(req) - 1);
    u32 out_rc = 0;
    Result rc = serviceDispatchInOut(&s_Ovl, OvlLoaderCmd_LaunchOverlay, req, out_rc);
    return R_FAILED(rc) ? rc : out_rc;
}

uint32_t ovlloaderClientSetVisible(uint32_t mode, uint32_t* out_active) {
    if (!serviceIsActive(&s_Ovl)) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    u32 active = 0;
    Result rc = serviceDispatchInOut(&s_Ovl, OvlLoaderCmd_SetVisible, mode, active);
    if (out_active && R_SUCCEEDED(rc))
        *out_active = active;
    return rc;
}

uint32_t ovlloaderClientRegisterApp(const char* id, const char* display_name,
                                    const char* badge_text, uint32_t flags,
                                    uint32_t* out_handle) {
    if (!id || !id[0])
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Ovl)) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    KaihenOverlayAppDescWire desc;
    memset(&desc, 0, sizeof(desc));
    copyStrBounded(desc.id, sizeof(desc.id), id);
    copyStrBounded(desc.display_name, sizeof(desc.display_name),
                   (display_name && display_name[0]) ? display_name : id);
    copyStrBounded(desc.badge_text, sizeof(desc.badge_text), badge_text);
    desc.flags = flags;

    u32 handle = 0;
    Result rc = serviceDispatchOut(&s_Ovl, KAIHEN_OVERLAY_CMD_REGISTER_APP, handle,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers      = { { &desc, sizeof(desc) } },
    );
    if (R_SUCCEEDED(rc) && handle != 0) {
        bool tracked = false;
        for (size_t i = 0; i < s_RegCount; ++i) {
            if (s_RegHandles[i] == handle) { tracked = true; break; }
        }
        if (!tracked && s_RegCount < (sizeof(s_RegHandles) / sizeof(s_RegHandles[0])))
            s_RegHandles[s_RegCount++] = handle;
        if (out_handle)
            *out_handle = handle;
    }
    return rc;
}

uint32_t ovlloaderClientUnregisterApp(uint32_t app_handle) {
    if (!serviceIsActive(&s_Ovl) || app_handle == 0)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    for (size_t i = 0; i < s_RegCount; ++i) {
        if (s_RegHandles[i] == app_handle) {
            s_RegHandles[i] = s_RegHandles[--s_RegCount];
            break;
        }
    }
    return serviceDispatchIn(&s_Ovl, KAIHEN_OVERLAY_CMD_UNREG_APP, app_handle);
}

uint32_t ovlloaderClientUpdateAppStatus(uint32_t app_handle, const char* badge_text,
                                        bool visible) {
    if (!serviceIsActive(&s_Ovl) || app_handle == 0)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    KaihenOverlayAppStatusWire upd;
    memset(&upd, 0, sizeof(upd));
    upd.app_handle = app_handle;
    upd.visible    = visible ? 1u : 0u;
    copyStrBounded(upd.badge_text, sizeof(upd.badge_text), badge_text);
    return serviceDispatch(&s_Ovl, KAIHEN_OVERLAY_CMD_UPDATE_APP,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers      = { { &upd, sizeof(upd) } },
    );
}

uint32_t ovlloaderClientNotify(const char* title, const char* body,
                               uint32_t style, uint32_t duration_ms) {
    if (!serviceIsActive(&s_Ovl)) {
        Result rc = ovlloaderClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    KaihenOverlayToastWire toast;
    memset(&toast, 0, sizeof(toast));
    toast.style       = style;
    toast.duration_ms = duration_ms;
    copyStrBounded(toast.title, sizeof(toast.title), title);
    copyStrBounded(toast.body, sizeof(toast.body), body);
    copyStrBounded(toast.source_app, sizeof(toast.source_app), "libinject");
    u32 id = 0;
    return serviceDispatchOut(&s_Ovl, KAIHEN_OVERLAY_CMD_PUSH_TOAST, id,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers      = { { &toast, sizeof(toast) } },
    );
}
