// SPDX-License-Identifier: MIT
#include "mangohud_client.h"

#include <kaihen.h>
#include "../../../../common/kaihen_plugin_settings_compat.h"
#include <string.h>

static void copyStr(char* dst, size_t dst_sz, const char* src) {
    if (!dst || dst_sz == 0)
        return;
    size_t n = src ? strnlen(src, dst_sz - 1) : 0;
    if (n > 0)
        memcpy(dst, src, n);
    dst[n] = '\0';
}

extern Result nnSmInitialize(void) __asm__("_ZN2nn2sm10InitializeEv");
extern void nnSmFinalize(void) __asm__("_ZN2nn2sm8FinalizeEv");
extern Result nnSmGetServiceHandle(Handle* out, const char* name, size_t length)
    __asm__("_ZN2nn2sm16GetServiceHandleEPNS_3svc6HandleEPKcm");

static Service s_Ro;
static Service s_Plugin;
static bool s_ConnectAttempted = false;

static Result ensureRoSession(void) {
    if (serviceIsActive(&s_Ro))
        return 0;

    Result rc = nnSmInitialize();
    if (R_FAILED(rc))
        return rc;

    static const char RoName[] = "ldr:ro";
    Handle ro_handle = INVALID_HANDLE;
    rc = nnSmGetServiceHandle(&ro_handle, RoName, sizeof(RoName) - 1);
    nnSmFinalize();
    if (R_FAILED(rc))
        return rc;

    serviceCreate(&s_Ro, ro_handle);
    rc = kaihenAttachProcess(&s_Ro);
    if (R_FAILED(rc))
        serviceClose(&s_Ro);
    return rc;
}

Result mangohudClientOpenNamedPlugin(const char* plugin_name, Service* out_service) {
    if (!plugin_name || !plugin_name[0] || !out_service)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Result rc = ensureRoSession();
    if (R_FAILED(rc))
        return rc;
    Service hen;
    rc = kaihenOpenHomebrewSession(&s_Ro, &hen);
    if (R_SUCCEEDED(rc)) {
        HenPluginName name;
        memset(&name, 0, sizeof(name));
        strncpy(name.name, plugin_name, sizeof(name.name) - 1);
        rc = henOpenPlugin(&hen, &name, out_service);
        serviceClose(&hen);
    }
    return rc;
}

Result mangohudClientRunPluginAction(const char* plugin_name, uint32_t action) {
    if (!plugin_name || !plugin_name[0])
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Result rc = ensureRoSession();
    if (R_FAILED(rc))
        return rc;
    Service hen;
    rc = kaihenOpenHomebrewSession(&s_Ro, &hen);
    if (R_SUCCEEDED(rc)) {
        HenPluginName name;
        memset(&name, 0, sizeof(name));
        strncpy(name.name, plugin_name, sizeof(name.name) - 1);
        rc = henRunPluginAction(&hen, &name, (HenPluginAction)action);
        serviceClose(&hen);
    }
    return rc;
}

static Result openPluginSession(void) {
    if (serviceIsActive(&s_Plugin))
        return 0;

    Result rc = ensureRoSession();
    if (R_FAILED(rc))
        return rc;

    Service hen;
    rc = kaihenOpenHomebrewSession(&s_Ro, &hen);
    if (R_SUCCEEDED(rc)) {
        HenPluginName name;
        memset(&name, 0, sizeof(name));
        memcpy(name.name, "libinject-plugin", 16);
        rc = henOpenPlugin(&hen, &name, &s_Plugin);
        if (R_FAILED(rc)) {
            memset(&name, 0, sizeof(name));
            memcpy(name.name, "mangohud", 8);
            rc = henOpenPlugin(&hen, &name, &s_Plugin);
        }
        serviceClose(&hen);
    }
    return rc;
}

uint32_t mangohudClientConnect(void) {
    if (serviceIsActive(&s_Plugin))
        return 0;
    s_ConnectAttempted = true;
    return openPluginSession();
}

Service* mangohudClientBorrowPluginService(void) {
    if (!serviceIsActive(&s_Plugin))
        return NULL;
    return &s_Plugin;
}

void mangohudClientDisconnectPlugin(void) {
    if (serviceIsActive(&s_Plugin))
        serviceClose(&s_Plugin);
    s_ConnectAttempted = false;
}

uint32_t mangohudClientSubmitFrame(const MangoHudFrameSample* sample) {
    if (!sample)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Plugin)) {
        if (s_ConnectAttempted)
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        Result rc = mangohudClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    return serviceDispatchIn(&s_Plugin, MangoHudCmd_SubmitFrame, *sample);
}

uint32_t mangohudClientResetSession(void) {
    if (!serviceIsActive(&s_Plugin)) {
        Result rc = mangohudClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    return serviceDispatch(&s_Plugin, MangoHudCmd_ResetSession);
}

uint32_t mangohudClientLog(const char* text) {
    if (!text)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Plugin)) {
        Result rc = mangohudClientConnect();
        if (R_FAILED(rc))
            return rc;
    }
    char buf[64];
    memset(buf, 0, sizeof(buf));
    strncpy(buf, text, sizeof(buf) - 1);
    return serviceDispatchIn(&s_Plugin, MangoHudCmd_LogText, buf);
}

uint32_t mangohudClientGetTelemetry(MangoHudTelemetry* out) {
    if (!out)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (!serviceIsActive(&s_Plugin))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return serviceDispatchOut(&s_Plugin, MangoHudCmd_GetTelemetry, *out);
}

uint32_t mangohudClientGetButtons(uint64_t* out_buttons) {
    if (!out_buttons)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    *out_buttons = 0;
    if (!serviceIsActive(&s_Plugin))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return serviceDispatchOut(&s_Plugin, MangoHudCmd_GetButtons, *out_buttons);
}

uint32_t mangohudClientGetMouse(MangoHudMouseState* out_mouse) {
    if (!out_mouse)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    memset(out_mouse, 0, sizeof(*out_mouse));
    if (!serviceIsActive(&s_Plugin))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return serviceDispatchOut(&s_Plugin, MangoHudCmd_GetMouse, *out_mouse);
}

bool mangohudClientCfgGetInt(const char* mod_id, const char* key, int32_t default_val, int32_t* out_val) {
    if (out_val)
        *out_val = default_val;
    if (!mod_id || !key || !serviceIsActive(&s_Plugin))
        return false;
    MangoHudCfgReq req;
    memset(&req, 0, sizeof(req));
    strncpy(req.mod_id, mod_id, sizeof(req.mod_id) - 1);
    strncpy(req.key, key, sizeof(req.key) - 1);
    req.value = default_val;
    int32_t val = default_val;
    Result rc = serviceDispatchInOut(&s_Plugin, MangoHudCmd_CfgGetInt, req, val);
    if (R_FAILED(rc))
        return false;
    if (out_val)
        *out_val = val;
    return true;
}

bool mangohudClientCfgSetInt(const char* mod_id, const char* key, int32_t val) {
    if (!mod_id || !key || !serviceIsActive(&s_Plugin))
        return false;
    MangoHudCfgReq req;
    memset(&req, 0, sizeof(req));
    strncpy(req.mod_id, mod_id, sizeof(req.mod_id) - 1);
    strncpy(req.key, key, sizeof(req.key) - 1);
    req.value = val;
    return R_SUCCEEDED(serviceDispatchIn(&s_Plugin, MangoHudCmd_CfgSetInt, req));
}

bool mangohudClientGetLayeredFsModules(uint32_t* out_mask) {
    if (!out_mask)
        return false;
    *out_mask = 0;
    if (!serviceIsActive(&s_Plugin))
        return false;
    uint32_t mask = 0;
    if (R_FAILED(serviceDispatchOut(&s_Plugin, MangoHudCmd_LayeredFsGetModules, mask)))
        return false;
    *out_mask = mask;
    return true;
}

bool mangohudClientSetLayeredFsModules(uint32_t mask) {
    if (!serviceIsActive(&s_Plugin))
        return false;
    return R_SUCCEEDED(serviceDispatchIn(&s_Plugin, MangoHudCmd_LayeredFsSetModules, mask));
}

bool mangohudClientSetClockMhz(uint32_t domain, uint32_t mhz, uint32_t* out_actual_mhz) {
    if (out_actual_mhz) *out_actual_mhz = 0;
    if (!serviceIsActive(&s_Plugin))
        return false;
    MangoHudClockReq req = { domain, mhz };
    uint32_t actual = 0;
    if (R_FAILED(serviceDispatchInOut(&s_Plugin, MangoHudCmd_SetClockMhz, req, actual)))
        return false;
    if (out_actual_mhz) *out_actual_mhz = actual;
    return true;
}

bool mangohudClientGetBrightness(float* out_val) {
    if (!out_val)
        return false;
    if (!serviceIsActive(&s_Plugin))
        return false;
    float val = 0.5f;
    if (R_FAILED(serviceDispatchOut(&s_Plugin, MangoHudCmd_GetBrightness, val)))
        return false;
    *out_val = val;
    return true;
}

bool mangohudClientSetBrightness(float val) {
    if (!serviceIsActive(&s_Plugin))
        return false;
    return R_SUCCEEDED(serviceDispatchIn(&s_Plugin, MangoHudCmd_SetBrightness, val));
}

bool mangohudClientPowerAction(uint32_t action) {
    if (!serviceIsActive(&s_Plugin))
        return false;
    return R_SUCCEEDED(serviceDispatchIn(&s_Plugin, MangoHudCmd_PowerAction, action));
}

int32_t mangohudClientSdListDir(const char* path, uint32_t offset,
                                MangoHudSdDirEntry* out_entries, uint32_t max_entries,
                                uint32_t* out_total) {
    if (out_total) *out_total = 0;
    if (!path || !out_entries || max_entries == 0 || !serviceIsActive(&s_Plugin))
        return -1;
    MangoHudSdListReq req;
    memset(&req, 0, sizeof(req));
    copyStr(req.path, sizeof(req.path), path);
    req.offset = offset;
    MangoHudSdListReply reply;
    memset(&reply, 0, sizeof(reply));
    Result rc = serviceDispatchInOut(&s_Plugin, MangoHudCmd_SdListDir, req, reply,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { out_entries, (size_t)max_entries * sizeof(MangoHudSdDirEntry) } },
    );
    if (R_FAILED(rc))
        return -1;
    if (out_total) *out_total = reply.total;
    return (int32_t)reply.count;
}

int32_t mangohudClientSdReadText(const char* path, uint64_t offset,
                                 char* out_buf, size_t buf_size,
                                 uint64_t* out_file_size) {
    if (out_file_size) *out_file_size = 0;
    if (!path || !out_buf || buf_size < 2 || !serviceIsActive(&s_Plugin))
        return -1;
    MangoHudSdReadReq req;
    memset(&req, 0, sizeof(req));
    copyStr(req.path, sizeof(req.path), path);
    req.offset = offset;
    MangoHudSdReadReply reply;
    memset(&reply, 0, sizeof(reply));
    Result rc = serviceDispatchInOut(&s_Plugin, MangoHudCmd_SdReadText, req, reply,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { out_buf, buf_size } },
    );
    if (R_FAILED(rc))
        return -1;
    if (reply.bytes_read < buf_size)
        out_buf[reply.bytes_read] = '\0';
    else
        out_buf[buf_size - 1] = '\0';
    if (out_file_size) *out_file_size = reply.file_size;
    return (int32_t)reply.bytes_read;
}

int mangohudClientListKaihenPlugins(OunceBridgedPlugin* out_plugins, int max_plugins) {
    if (!out_plugins || max_plugins <= 0)
        return 0;
    if (R_FAILED(ensureRoSession()))
        return 0;

    Service hen;
    if (R_FAILED(kaihenOpenHomebrewSession(&s_Ro, &hen)))
        return 0;

    u32 count = 0;
    if (R_FAILED(henGetPluginCount(&hen, &count))) {
        serviceClose(&hen);
        return 0;
    }

    int written = 0;
    for (u32 i = 0; i < count && written < max_plugins; ++i) {
        HenPluginName pname;
        memset(&pname, 0, sizeof(pname));
        if (R_FAILED(henGetPluginName(&hen, i, &pname)))
            continue;
        pname.name[sizeof(pname.name) - 1] = '\0';
        if (!pname.name[0])
            continue;

        Service plugin;
        if (R_FAILED(henOpenPlugin(&hen, &pname, &plugin)))
            continue;

        KaihenPluginSettingsInfo info;
        memset(&info, 0, sizeof(info));
        Result rc = kaihenPluginSettingsGetInfo(&plugin, &info);
        if (R_SUCCEEDED(rc) && info.magic == KAIHEN_PLUGIN_SETTINGS_MAGIC &&
            info.version <= KAIHEN_PLUGIN_SETTINGS_VERSION && info.count > 0) {
            OunceBridgedPlugin* dst = &out_plugins[written];
            memset(dst, 0, sizeof(*dst));
            copyStr(dst->name, sizeof(dst->name), info.name[0] ? info.name : pname.name);
            copyStr(dst->reg_name, sizeof(dst->reg_name), pname.name);
            u32 opt_n = info.count > OUNCE_MAX_BRIDGED_OPTIONS ? OUNCE_MAX_BRIDGED_OPTIONS : info.count;
            for (u32 o = 0; o < opt_n; ++o) {
                KaihenPluginSetting s;
                memset(&s, 0, sizeof(s));
                if (R_FAILED(kaihenPluginSettingsGetSetting(&plugin, o, &s)))
                    continue;
                s.key[sizeof(s.key) - 1] = '\0';
                s.label[sizeof(s.label) - 1] = '\0';
                if (!s.key[0] || !s.label[0])
                    continue;
                OunceBridgedOption* bo = &dst->options[dst->option_count++];
                copyStr(bo->key, sizeof(bo->key), s.key);
                copyStr(bo->label, sizeof(bo->label), s.label);
                bo->type    = s.type;
                bo->value   = s.value;
                bo->min_val = s.min;
                bo->max_val = s.max;
                bo->step    = s.step ? s.step : 1;
            }
            if (dst->option_count > 0)
                ++written;
        }
        serviceClose(&plugin);
    }

    serviceClose(&hen);
    return written;
}

bool mangohudClientSetKaihenPluginSetting(const char* reg_name, const char* key, uint8_t value) {
    if (!reg_name || !reg_name[0] || !key || !key[0])
        return false;
    if (R_FAILED(ensureRoSession()))
        return false;

    Service hen;
    if (R_FAILED(kaihenOpenHomebrewSession(&s_Ro, &hen)))
        return false;

    HenPluginName pname;
    memset(&pname, 0, sizeof(pname));
    strncpy(pname.name, reg_name, sizeof(pname.name) - 1);

    Service plugin;
    Result rc = henOpenPlugin(&hen, &pname, &plugin);
    serviceClose(&hen);
    if (R_FAILED(rc))
        return false;

    KaihenPluginSettingRequest req;
    memset(&req, 0, sizeof(req));
    strncpy(req.key, key, sizeof(req.key) - 1);
    req.value = value;
    rc = kaihenPluginSettingsSetSetting(&plugin, &req);
    serviceClose(&plugin);
    return R_SUCCEEDED(rc);
}

void mangohudClientQueryMemory(uint64_t* out_used, uint64_t* out_total) {
    u64 used = 0;
    u64 total = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    if (out_used)
        *out_used = used;
    if (out_total)
        *out_total = total;
}

uint64_t mangohudClientQueryProgramId(void) {
    u64 pid = 0;
    svcGetInfo(&pid, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    return pid;
}
