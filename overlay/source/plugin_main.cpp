// SPDX-License-Identifier: MIT
// Resident kaiHEN helper plugin (/kaihen/plugins/libinject-plugin.nso).
// Receives MangoHudFrameSample messages from the exlaunch-ounce subsdk9 hook,
// polls Switch 2 hardware telemetry, and exposes live settings in ounce-hbmenu
// persisted to sdmc:/kaihen/config/libinject-plugin.cfg.
#include "../../common/mangohud_ipc.h"
#include "../../common/ovlloader_ipc.h"
#include "../../core/include/mangohud_stats.hpp"
#include "ovl_host.hpp"
#include "sys_control.hpp"
#include "telemetry.hpp"
#include "vi_overlay.hpp"

#include <kaihen/plugin.h>
#include "kaihen_plugin_settings_compat.h"
#include <switch.h>
#if defined(__SWITCH2__)
#include <switch2/services/nmouse.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
u32 __nx_applet_type = AppletType_None;
size_t __nx_heap_size = 0xC00000;
extern char* fake_heap_start;
extern char* fake_heap_end;

void __libnx_initheap(void) {
    void* addr = nullptr;
    size_t size = __nx_heap_size;
    Result rc = svcSetHeapSize(&addr, size);
    if (R_FAILED(rc) && size > 0x800000) {
        size = 0x800000;
        rc = svcSetHeapSize(&addr, size);
    }
    if (R_FAILED(rc) && size > 0x400000) {
        size = 0x400000;
        rc = svcSetHeapSize(&addr, size);
    }
    if (R_FAILED(rc) && size > 0x200000) {
        size = 0x200000;
        rc = svcSetHeapSize(&addr, size);
    }
    if (R_FAILED(rc))
        diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
    fake_heap_start = static_cast<char*>(addr);
    fake_heap_end   = static_cast<char*>(addr) + size;
}

void __appInit(void) {}
void __appExit(void) {}
}

namespace {

constexpr const char* kConfigPath        = "/kaihen/config/libinject-plugin.cfg";
constexpr const char* kLegacyConfigPath1 = "/kaihen/config/mangohud-plugin.cfg";
constexpr const char* kLegacyConfigPath2 = "/kaihen/mangohud-plugin.cfg";

enum SettingIndex {
    Set_Enabled   = 0,
    Set_Telemetry = 1,
    Set_Logging   = 2,
    Set_ViOverlay = 3,
    Set_Count     = 4,
};

struct PluginContext {
    Mutex lock;
    FsFileSystem sd{};
    bool sd_ok = false;
    bool hid_ok = false;
    bool nmouse_ok = false;
    uint64_t last_nmouse_seq = 0;
    uint64_t last_usb_mouse_seq = 0;

    mangohud::FrametimeTracker tracker;
    mangohud::SysControl       sys_ctrl;
    MangoHudFrameSample latest_frame{};
    MangoHudTelemetry   latest_telemetry{};
    uint64_t            frame_seq = 0;
    uint64_t            last_hook_tick = 0;

    KaihenPluginSetting settings[Set_Count] = {
        { "enabled",    "Enable MangoHud",           KaihenPluginSetting_Bool, 1, 0, 1, 1, {0, 0, 0} },
        { "telemetry",  "Hardware Telemetry",        KaihenPluginSetting_Bool, 1, 0, 1, 1, {0, 0, 0} },
        { "logging",    "Write Plugin Log",          KaihenPluginSetting_Bool, 1, 0, 1, 1, {0, 0, 0} },
        { "vi_overlay", "VI Overlay (Experimental)", KaihenPluginSetting_Bool, 0, 0, 1, 1, {0, 0, 0} },
    };
    KaihenPluginSettingsTable settings_table{};
};

// Static scratch buffers protected by ctx->lock (PluginService worker thread
// has a 16 KiB stack — never allocate multi-KiB buffers or FS_MAX_PATH arrays
// on stack inside IPC handlers).
char g_cfg_inbuf[1024];
char g_cfg_outbuf[1280];
char g_ini_inbuf[8192];
char g_ini_outbuf[8448];
char g_fs_path[FS_MAX_PATH];
#if defined(__SWITCH2__)
alignas(0x1000) uint8_t g_nmouse_tmem[HID_NMOUSE_TRANSFER_MEMORY_SIZE];
HidNmouseStateWithDelta g_nmouse_samples[16];
#endif
HidMouseState g_usb_mouse_samples[16];

char g_fs_tmp_path[FS_MAX_PATH];

// fsp-srv's "path not found" (module 2, description 1).
constexpr Result kFsResultPathNotFound = 0x202;

const char* setFsPath(const char* src) {
    std::memset(g_fs_path, 0, sizeof(g_fs_path));
    if (src)
        std::strncpy(g_fs_path, src, sizeof(g_fs_path) - 1);
    return g_fs_path;
}

// Replaces the file at g_fs_path with @p data. The new content is written in
// full to "<path>.tmp" first and only then swapped in, so a failed or
// interrupted write never leaves the original truncated or empty.
bool replaceFile(PluginContext* ctx, const void* data, size_t len) {
    std::memset(g_fs_tmp_path, 0, sizeof(g_fs_tmp_path));
    const int n = std::snprintf(g_fs_tmp_path, sizeof(g_fs_tmp_path), "%s.tmp", g_fs_path);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(g_fs_tmp_path))
        return false;
    fsFsDeleteFile(&ctx->sd, g_fs_tmp_path);
    if (R_FAILED(fsFsCreateFile(&ctx->sd, g_fs_tmp_path, static_cast<s64>(len), 0)))
        return false;
    FsFile f{};
    if (R_FAILED(fsFsOpenFile(&ctx->sd, g_fs_tmp_path, FsOpenMode_Write, &f))) {
        fsFsDeleteFile(&ctx->sd, g_fs_tmp_path);
        return false;
    }
    const Result wrc = fsFileWrite(&f, 0, data, len, FsWriteOption_Flush);
    fsFileClose(&f);
    if (R_FAILED(wrc)) {
        fsFsDeleteFile(&ctx->sd, g_fs_tmp_path);
        return false;
    }
    // RenameFile does not replace an existing file.
    fsFsDeleteFile(&ctx->sd, g_fs_path);
    return R_SUCCEEDED(fsFsRenameFile(&ctx->sd, g_fs_tmp_path, g_fs_path));
}

__attribute__((noinline))
void logPlugin(PluginContext* ctx, const char* msg) {
    if (!ctx || !ctx->sd_ok || !ctx->settings[Set_Logging].value) return;
    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen"));
    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen/logs"));
    setFsPath("/kaihen/logs/libinject-plugin.log");
    FsFile f{};
    if (R_FAILED(fsFsOpenFile(&ctx->sd, g_fs_path, FsOpenMode_Write | FsOpenMode_Append, &f))) {
        fsFsCreateFile(&ctx->sd, g_fs_path, 0, 0);
        if (R_FAILED(fsFsOpenFile(&ctx->sd, g_fs_path, FsOpenMode_Write | FsOpenMode_Append, &f)))
            return;
    }
    s64 sz = 0;
    fsFileGetSize(&f, &sz);
    const size_t len = std::strlen(msg);
    fsFileWrite(&f, sz, msg, len, FsWriteOption_Flush);
    fsFileClose(&f);
}

__attribute__((noinline))
void saveConfig(PluginContext* ctx) {
    if (!ctx || !ctx->sd_ok) return;
    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen"));
    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen/config"));

    char buf[256];
    const int n = std::snprintf(
        buf, sizeof(buf),
        "enabled=%u\ntelemetry=%u\nlogging=%u\nvi_overlay=%u\n",
        static_cast<unsigned>(ctx->settings[Set_Enabled].value),
        static_cast<unsigned>(ctx->settings[Set_Telemetry].value),
        static_cast<unsigned>(ctx->settings[Set_Logging].value),
        static_cast<unsigned>(ctx->settings[Set_ViOverlay].value));
    if (n <= 0) return;

    setFsPath(kConfigPath);
    replaceFile(ctx, buf, static_cast<size_t>(n));
}

__attribute__((noinline))
void loadConfig(PluginContext* ctx) {
    if (!ctx || !ctx->sd_ok) return;

    FsFile f{};
    bool migrated = false;
    if (R_FAILED(fsFsOpenFile(&ctx->sd, setFsPath(kConfigPath), FsOpenMode_Read, &f))) {
        if (R_FAILED(fsFsOpenFile(&ctx->sd, setFsPath(kLegacyConfigPath1), FsOpenMode_Read, &f)) &&
            R_FAILED(fsFsOpenFile(&ctx->sd, setFsPath(kLegacyConfigPath2), FsOpenMode_Read, &f))) {
            saveConfig(ctx);
            return;
        }
        migrated = true;
    }
    char buf[512] = {};
    u64 got = 0;
    const Result rc = fsFileRead(&f, 0, buf, sizeof(buf) - 1, FsReadOption_None, &got);
    fsFileClose(&f);
    if (R_FAILED(rc) || got == 0)
        return;
    buf[got] = '\0';

    char* p = buf;
    while (*p) {
        char* nl = std::strchr(p, '\n');
        if (nl) *nl = '\0';
        char* eq = std::strchr(p, '=');
        if (eq) {
            *eq = '\0';
            const char* key = p;
            const u8 val = static_cast<u8>(std::strtoul(eq + 1, nullptr, 10) ? 1 : 0);
            for (int i = 0; i < Set_Count; ++i) {
                if (std::strcmp(key, ctx->settings[i].key) == 0)
                    ctx->settings[i].value = val;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (migrated)
        saveConfig(ctx);
}

void sanitizeId(const char* src, char* dst, size_t dst_sz) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < dst_sz; ++i) {
        const char c = src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-')
            dst[j++] = c;
    }
    dst[j] = '\0';
}

__attribute__((noinline))
void formatModCfgPath(const char* safe_mod, bool legacy) {
    std::memset(g_fs_path, 0, sizeof(g_fs_path));
    if (legacy) {
        std::snprintf(g_fs_path, sizeof(g_fs_path), "/kaihen/overlay/config/%s.ini", safe_mod);
    } else if (std::strcmp(safe_mod, "kaihen") == 0) {
        std::snprintf(g_fs_path, sizeof(g_fs_path), "/kaihen/config/mod_kaihen.ini");
    } else {
        std::snprintf(g_fs_path, sizeof(g_fs_path), "/kaihen/config/%s.ini", safe_mod);
    }
}

__attribute__((noinline))
bool modCfgGetInt(PluginContext* ctx, const char* mod_id, const char* key,
                  int32_t default_val, int32_t* out_val) {
    if (out_val) *out_val = default_val;
    if (!ctx || !ctx->sd_ok || !mod_id || !key) return false;
    char safe_mod[24];
    sanitizeId(mod_id, safe_mod, sizeof(safe_mod));
    if (!safe_mod[0]) return false;

    formatModCfgPath(safe_mod, false);
    FsFile f{};
    if (R_FAILED(fsFsOpenFile(&ctx->sd, g_fs_path, FsOpenMode_Read, &f))) {
        formatModCfgPath(safe_mod, true);
        if (R_FAILED(fsFsOpenFile(&ctx->sd, g_fs_path, FsOpenMode_Read, &f)))
            return false;
    }

    std::memset(g_cfg_inbuf, 0, sizeof(g_cfg_inbuf));
    u64 got = 0;
    const Result rc = fsFileRead(&f, 0, g_cfg_inbuf, sizeof(g_cfg_inbuf) - 1, FsReadOption_None, &got);
    fsFileClose(&f);
    if (R_FAILED(rc) || got == 0)
        return false;
    g_cfg_inbuf[got] = '\0';

    char* p = g_cfg_inbuf;
    while (*p) {
        char* nl = std::strchr(p, '\n');
        if (nl) *nl = '\0';
        char* eq = std::strchr(p, '=');
        if (eq) {
            *eq = '\0';
            if (std::strcmp(p, key) == 0) {
                if (out_val) *out_val = static_cast<int32_t>(std::strtol(eq + 1, nullptr, 10));
                return true;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return false;
}

__attribute__((noinline))
bool modCfgSetInt(PluginContext* ctx, const char* mod_id, const char* key, int32_t val) {
    if (!ctx || !ctx->sd_ok || !mod_id || !key) return false;
    char safe_mod[24];
    char safe_key[24];
    sanitizeId(mod_id, safe_mod, sizeof(safe_mod));
    sanitizeId(key, safe_key, sizeof(safe_key));
    if (!safe_mod[0] || !safe_key[0]) return false;

    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen"));
    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen/config"));

    formatModCfgPath(safe_mod, false);

    // Read existing lines (up to 1 KiB), update matching key or append.
    std::memset(g_cfg_inbuf, 0, sizeof(g_cfg_inbuf));
    FsFile rf{};
    if (R_FAILED(fsFsOpenFile(&ctx->sd, g_fs_path, FsOpenMode_Read, &rf))) {
        formatModCfgPath(safe_mod, true);
        if (R_SUCCEEDED(fsFsOpenFile(&ctx->sd, g_fs_path, FsOpenMode_Read, &rf))) {
            u64 got = 0;
            if (R_SUCCEEDED(fsFileRead(&rf, 0, g_cfg_inbuf, sizeof(g_cfg_inbuf) - 1, FsReadOption_None, &got)))
                g_cfg_inbuf[got] = '\0';
            fsFileClose(&rf);
        }
        formatModCfgPath(safe_mod, false);
    } else {
        u64 got = 0;
        if (R_SUCCEEDED(fsFileRead(&rf, 0, g_cfg_inbuf, sizeof(g_cfg_inbuf) - 1, FsReadOption_None, &got)))
            g_cfg_inbuf[got] = '\0';
        fsFileClose(&rf);
    }

    std::memset(g_cfg_outbuf, 0, sizeof(g_cfg_outbuf));
    size_t out_len = 0;
    bool replaced = false;
    char* p = g_cfg_inbuf;
    while (*p) {
        char* nl = std::strchr(p, '\n');
        if (nl) *nl = '\0';
        char* eq = std::strchr(p, '=');
        if (eq) {
            *eq = '\0';
            int w = 0;
            if (std::strcmp(p, safe_key) == 0) {
                w = std::snprintf(g_cfg_outbuf + out_len, sizeof(g_cfg_outbuf) - out_len,
                                  "%s=%d\n", safe_key, static_cast<int>(val));
                replaced = true;
            } else {
                w = std::snprintf(g_cfg_outbuf + out_len, sizeof(g_cfg_outbuf) - out_len,
                                  "%s=%s\n", p, eq + 1);
            }
            if (w > 0 && out_len + static_cast<size_t>(w) < sizeof(g_cfg_outbuf))
                out_len += static_cast<size_t>(w);
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (!replaced) {
        const int w = std::snprintf(g_cfg_outbuf + out_len, sizeof(g_cfg_outbuf) - out_len,
                                    "%s=%d\n", safe_key, static_cast<int>(val));
        if (w > 0 && out_len + static_cast<size_t>(w) < sizeof(g_cfg_outbuf))
            out_len += static_cast<size_t>(w);
    }

    return replaceFile(ctx, g_cfg_outbuf, out_len);
}

constexpr char kKaihenIniPath[] = "/kaihen/config/kaihen.ini";

bool parseIniBoolToken(const char* s) {
    while (*s == ' ' || *s == '\t') ++s;
    return std::strncmp(s, "1", 1) == 0 || std::strncmp(s, "true", 4) == 0;
}

__attribute__((noinline))
bool kaihenIniGetModules(PluginContext* ctx, uint32_t* out_mask) {
    *out_mask = 0;
    if (!ctx->sd_ok)
        return false;
    FsFile f{};
    if (R_FAILED(fsFsOpenFile(&ctx->sd, setFsPath(kKaihenIniPath), FsOpenMode_Read, &f)))
        return true; // missing file => defaults (all 0)
    u64 got = 0;
    const Result rrc = fsFileRead(&f, 0, g_ini_inbuf, sizeof(g_ini_inbuf) - 1, FsReadOption_None, &got);
    fsFileClose(&f);
    if (R_FAILED(rrc))
        return false;
    g_ini_inbuf[got] = '\0';

    bool in_modules = false;
    char* p = g_ini_inbuf;
    while (*p) {
        char* nl = std::strchr(p, '\n');
        if (nl) *nl = '\0';
        char* s = p;
        while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
        if (*s == '[') {
            char* rb = std::strchr(s, ']');
            if (rb) {
                *rb = '\0';
                in_modules = (std::strcmp(s + 1, "modules") == 0);
            }
        } else if (in_modules && *s != '\0' && *s != ';' && *s != '#') {
            char* eq = std::strchr(s, '=');
            if (eq) {
                char* ke = eq;
                while (ke > s && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
                *ke = '\0';
                const bool val = parseIniBoolToken(eq + 1);
                if (std::strcmp(s, "attach") == 0) {
                    if (val) *out_mask |= MANGOHUD_LFS_MOD_ATTACH;
                    else     *out_mask &= ~MANGOHUD_LFS_MOD_ATTACH;
                } else if (std::strcmp(s, "libinject") == 0) {
                    if (val) *out_mask |= MANGOHUD_LFS_MOD_LIBINJECT;
                    else     *out_mask &= ~MANGOHUD_LFS_MOD_LIBINJECT;
                } else if (std::strcmp(s, "dropin") == 0) {
                    if (val) *out_mask |= MANGOHUD_LFS_MOD_DROPIN;
                    else     *out_mask &= ~MANGOHUD_LFS_MOD_DROPIN;
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return true;
}

__attribute__((noinline))
bool kaihenIniSetModules(PluginContext* ctx, uint32_t mask) {
    if (!ctx->sd_ok)
        return false;
    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen"));
    fsFsCreateDirectory(&ctx->sd, setFsPath("/kaihen/config"));

    // kaihen.ini is HEN's configuration; only [modules] belongs to this
    // plugin. Rewrite it only from a complete read: a file that cannot be
    // read, or does not fit the buffer, is left alone.
    size_t in_len = 0;
    {
        FsFile f{};
        const Result orc = fsFsOpenFile(&ctx->sd, setFsPath(kKaihenIniPath), FsOpenMode_Read, &f);
        if (R_SUCCEEDED(orc)) {
            s64 size = 0;
            u64 got = 0;
            const bool whole =
                R_SUCCEEDED(fsFileGetSize(&f, &size)) && size >= 0 &&
                static_cast<u64>(size) < sizeof(g_ini_inbuf) &&
                R_SUCCEEDED(fsFileRead(&f, 0, g_ini_inbuf, static_cast<u64>(size),
                                       FsReadOption_None, &got)) &&
                got == static_cast<u64>(size);
            fsFileClose(&f);
            if (!whole)
                return false;
            in_len = static_cast<size_t>(got);
        } else if (orc != kFsResultPathNotFound) {
            return false;
        }
    }
    g_ini_inbuf[in_len] = '\0';

    size_t out_len = 0;
    bool overflow = false;
    auto appendStr = [&](const char* str) {
        size_t n = std::strlen(str);
        if (out_len + n < sizeof(g_ini_outbuf) - 1) {
            std::memcpy(g_ini_outbuf + out_len, str, n);
            out_len += n;
        } else {
            overflow = true;
        }
    };
    auto appendModulesKeys = [&](bool wrote_attach, bool wrote_libinject, bool wrote_dropin) {
        char tmp[64];
        if (!wrote_attach) {
            std::snprintf(tmp, sizeof(tmp), "attach = %u\n", (mask & MANGOHUD_LFS_MOD_ATTACH) ? 1u : 0u);
            appendStr(tmp);
        }
        if (!wrote_libinject) {
            std::snprintf(tmp, sizeof(tmp), "libinject = %u\n", (mask & MANGOHUD_LFS_MOD_LIBINJECT) ? 1u : 0u);
            appendStr(tmp);
        }
        if (!wrote_dropin) {
            std::snprintf(tmp, sizeof(tmp), "dropin = %u\n", (mask & MANGOHUD_LFS_MOD_DROPIN) ? 1u : 0u);
            appendStr(tmp);
        }
    };

    bool saw_modules = false;
    bool in_modules  = false;
    bool wrote_attach = false, wrote_libinject = false, wrote_dropin = false;

    char* p = g_ini_inbuf;
    while (*p) {
        char* nl = std::strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t llen = std::strlen(p);
        while (llen > 0 && p[llen - 1] == '\r') p[--llen] = '\0';

        char* s = p;
        while (*s == ' ' || *s == '\t') ++s;

        if (*s == '[') {
            if (in_modules) {
                appendModulesKeys(wrote_attach, wrote_libinject, wrote_dropin);
                wrote_attach = wrote_libinject = wrote_dropin = true;
                in_modules = false;
            }
            const char* rb = std::strchr(s, ']');
            if (rb && static_cast<size_t>(rb - (s + 1)) == 7 &&
                std::memcmp(s + 1, "modules", 7) == 0) {
                saw_modules = true;
                in_modules  = true;
            }
            appendStr(p);
            appendStr("\n");
        } else if (in_modules && *s != '\0' && *s != ';' && *s != '#') {
            const char* eq = std::strchr(s, '=');
            bool replaced = false;
            if (eq) {
                const char* ke = eq;
                while (ke > s && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
                const size_t klen = static_cast<size_t>(ke - s);
                char tmp[64];
                if (klen == 6 && std::memcmp(s, "attach", 6) == 0) {
                    if (!wrote_attach) {
                        std::snprintf(tmp, sizeof(tmp), "attach = %u\n", (mask & MANGOHUD_LFS_MOD_ATTACH) ? 1u : 0u);
                        appendStr(tmp);
                        wrote_attach = true;
                    }
                    replaced = true;
                } else if (klen == 9 && std::memcmp(s, "libinject", 9) == 0) {
                    if (!wrote_libinject) {
                        std::snprintf(tmp, sizeof(tmp), "libinject = %u\n", (mask & MANGOHUD_LFS_MOD_LIBINJECT) ? 1u : 0u);
                        appendStr(tmp);
                        wrote_libinject = true;
                    }
                    replaced = true;
                } else if (klen == 6 && std::memcmp(s, "dropin", 6) == 0) {
                    if (!wrote_dropin) {
                        std::snprintf(tmp, sizeof(tmp), "dropin = %u\n", (mask & MANGOHUD_LFS_MOD_DROPIN) ? 1u : 0u);
                        appendStr(tmp);
                        wrote_dropin = true;
                    }
                    replaced = true;
                }
            }
            if (!replaced) {
                appendStr(p);
                appendStr("\n");
            }
        } else {
            appendStr(p);
            appendStr("\n");
        }

        if (!nl) break;
        p = nl + 1;
    }

    if (in_modules) {
        appendModulesKeys(wrote_attach, wrote_libinject, wrote_dropin);
    } else if (!saw_modules) {
        if (out_len > 0 && g_ini_outbuf[out_len - 1] != '\n')
            appendStr("\n");
        appendStr("[modules]\n");
        appendModulesKeys(false, false, false);
    }

    if (overflow)
        return false; // a line would be lost; keep the file as it is
    setFsPath(kKaihenIniPath);
    return replaceFile(ctx, g_ini_outbuf, out_len);
}

bool initPluginHid(bool* out_nmouse_ok) {
    if (out_nmouse_ok) *out_nmouse_ok = false;
    if (R_FAILED(hidInitialize()))
        return false;
    constexpr u32 kNativeNpadRevision = 5;
    const u32 styles = HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadSystemExt;
    const HidNpadIdType ids[] = {
        HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3,
        HidNpadIdType_No4, HidNpadIdType_No5, HidNpadIdType_No6,
        HidNpadIdType_No7, HidNpadIdType_No8, HidNpadIdType_Handheld,
    };
    if (R_FAILED(hidActivateNpadWithRevision(kNativeNpadRevision)) ||
        R_FAILED(hidSetSupportedNpadStyleSet(styles)) ||
        R_FAILED(hidSetSupportedNpadIdType(ids, sizeof(ids) / sizeof(ids[0])))) {
        hidExit();
        return false;
    }
    // Do not call hidInitializeMouse() or hidInitializeNmouse() from a
    // background mig-policy plugin (AppletType_None, ARUID 0): registering
    // nmouse transfer memory collides with system applets (swkbd).
    return true;
}

__attribute__((noinline))
void pollPluginMouse(PluginContext* ctx, MangoHudMouseState* out) {
    std::memset(out, 0, sizeof(*out));
    out->range_w = 1920;
    out->range_h = 1080;
    (void)ctx;
    (void)g_usb_mouse_samples;
#if defined(__SWITCH2__)
    (void)g_nmouse_tmem;
    (void)g_nmouse_samples;
#endif
}

uint64_t pollPluginButtons(bool hid_ok) {
    if (!hid_ok) return 0;
    constexpr HidNpadIdType ids[] = {
        HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3,
        HidNpadIdType_No4, HidNpadIdType_No5, HidNpadIdType_No6,
        HidNpadIdType_No7, HidNpadIdType_No8, HidNpadIdType_Handheld,
    };
    uint64_t combined = 0;
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        HidNpadSystemExtState st{};
        if (hidGetNpadStatesSystemExt(ids[i], &st, 1) == 1 &&
            (st.attributes & HidNpadAttribute_IsConnected)) {
            combined |= st.buttons;
        }
    }
    return combined;
}

void pollPluginPad(bool hid_ok, u64* out_buttons, s32* out_lx, s32* out_ly,
                   s32* out_rx, s32* out_ry) {
    u64 buttons = 0;
    s32 lx = 0, ly = 0, rx = 0, ry = 0;
    if (hid_ok) {
        constexpr HidNpadIdType ids[] = {
            HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3,
            HidNpadIdType_No4, HidNpadIdType_No5, HidNpadIdType_No6,
            HidNpadIdType_No7, HidNpadIdType_No8, HidNpadIdType_Handheld,
        };
        for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
            HidNpadSystemExtState st{};
            if (hidGetNpadStatesSystemExt(ids[i], &st, 1) == 1 &&
                (st.attributes & HidNpadAttribute_IsConnected)) {
                buttons |= st.buttons;
                if (st.analog_stick_l.x != 0 || st.analog_stick_l.y != 0) {
                    lx = st.analog_stick_l.x;
                    ly = st.analog_stick_l.y;
                }
                if (st.analog_stick_r.x != 0 || st.analog_stick_r.y != 0) {
                    rx = st.analog_stick_r.x;
                    ry = st.analog_stick_r.y;
                }
            }
        }
    }
    if (out_buttons) *out_buttons = buttons;
    if (out_lx) *out_lx = lx;
    if (out_ly) *out_ly = ly;
    if (out_rx) *out_rx = rx;
    if (out_ry) *out_ry = ry;
}

Result onSettingApply(void* raw_ctx, const KaihenPluginSetting* setting) {
    auto* ctx = static_cast<PluginContext*>(raw_ctx);
    if (!ctx || !setting) return 0;
    mutexLock(&ctx->lock);
    saveConfig(ctx);
    char line[128];
    std::snprintf(line, sizeof(line), "setting %s=%u\n",
                  setting->key, static_cast<unsigned>(setting->value));
    logPlugin(ctx, line);
    mutexUnlock(&ctx->lock);
    return 0;
}

Result handleCommand(u32 command_id, const void* input, size_t input_size,
                     void* output, size_t* output_size,
                     PluginServiceBuffers* buffers, void* raw_ctx) {
    auto* ctx = static_cast<PluginContext*>(raw_ctx);
    *output_size = 0;

    if (command_id == KaihenPluginSettingsCommand_GetInfo ||
        command_id == KaihenPluginSettingsCommand_GetSetting ||
        command_id == KaihenPluginSettingsCommand_SetSetting) {
        return kaihenPluginSettingsHandle(&ctx->settings_table, command_id,
                                          input, input_size, output, output_size);
    }

    if (command_id >= OvlLoaderCmd_GetState && command_id <= OvlLoaderCmd_SetVisible) {
        if (command_id == OvlLoaderCmd_GetState || command_id == OvlLoaderCmd_GetFramebuffer) {
            mutexLock(&ctx->lock);
            ctx->last_hook_tick = armGetSystemTick();
            mutexUnlock(&ctx->lock);
        }
        return mangohud::ovlHostHandleCommand(command_id, input, input_size,
                                              output, output_size, buffers);
    }

    switch (command_id) {
    case MangoHudCmd_SubmitFrame:
        if (!input || input_size < sizeof(MangoHudFrameSample))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        mutexLock(&ctx->lock);
        if (ctx->settings[Set_Enabled].value) {
            MangoHudFrameSample incoming{};
            std::memcpy(&incoming, input, sizeof(MangoHudFrameSample));
            if (incoming.frametime_us == 0) {
                char line[128];
                std::snprintf(line, sizeof(line),
                              "[hook ping] pid=%016llx hooks=0x%x mods=%u\n",
                              static_cast<unsigned long long>(incoming.program_id),
                              static_cast<unsigned>(incoming.width),
                              static_cast<unsigned>(incoming.height));
                logPlugin(ctx, line);
            } else {
                ctx->latest_frame = incoming;
                ctx->tracker.pushFrametimeUs(ctx->latest_frame.frametime_us);
                ++ctx->frame_seq;
                ctx->last_hook_tick = armGetSystemTick();
                if (ctx->frame_seq == 1) {
                    char line[128];
                    std::snprintf(line, sizeof(line),
                                  "[first frame] pid=%016llx api=%u ft=%uus\n",
                                  static_cast<unsigned long long>(incoming.program_id),
                                  static_cast<unsigned>(incoming.api),
                                  static_cast<unsigned>(incoming.frametime_us));
                    logPlugin(ctx, line);
                }
            }
        }
        mutexUnlock(&ctx->lock);
        return 0;

    case MangoHudCmd_GetTelemetry:
        mutexLock(&ctx->lock);
        std::memcpy(output, &ctx->latest_telemetry, sizeof(MangoHudTelemetry));
        mutexUnlock(&ctx->lock);
        *output_size = sizeof(MangoHudTelemetry);
        return 0;

    case MangoHudCmd_ResetSession:
        mutexLock(&ctx->lock);
        std::memset(&ctx->latest_frame, 0, sizeof(ctx->latest_frame));
        ctx->tracker.reset();
        ctx->frame_seq = 0;
        ctx->last_hook_tick = 0;
        mutexUnlock(&ctx->lock);
        return 0;

    case MangoHudCmd_LogText:
        if (!input || input_size == 0)
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        mutexLock(&ctx->lock);
        {
            char msg[80] = {};
            size_t n = input_size < 63 ? input_size : 63;
            std::memcpy(msg, input, n);
            msg[n] = '\0';
            char line[96];
            std::snprintf(line, sizeof(line), "[hook] %s\n", msg);
            logPlugin(ctx, line);
        }
        mutexUnlock(&ctx->lock);
        return 0;

    case MangoHudCmd_GetButtons: {
        const uint64_t btns = pollPluginButtons(ctx->hid_ok);
        std::memcpy(output, &btns, sizeof(btns));
        *output_size = sizeof(btns);
        return 0;
    }

    case MangoHudCmd_CfgGetInt: {
        if (!input || input_size < sizeof(MangoHudCfgReq))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        MangoHudCfgReq req{};
        std::memcpy(&req, input, sizeof(req));
        req.mod_id[sizeof(req.mod_id) - 1] = '\0';
        req.key[sizeof(req.key) - 1] = '\0';
        int32_t out_val = req.value;
        mutexLock(&ctx->lock);
        modCfgGetInt(ctx, req.mod_id, req.key, req.value, &out_val);
        mutexUnlock(&ctx->lock);
        std::memcpy(output, &out_val, sizeof(out_val));
        *output_size = sizeof(out_val);
        return 0;
    }

    case MangoHudCmd_CfgSetInt: {
        if (!input || input_size < sizeof(MangoHudCfgReq))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        MangoHudCfgReq req{};
        std::memcpy(&req, input, sizeof(req));
        req.mod_id[sizeof(req.mod_id) - 1] = '\0';
        req.key[sizeof(req.key) - 1] = '\0';
        mutexLock(&ctx->lock);
        const bool ok = modCfgSetInt(ctx, req.mod_id, req.key, req.value);
        mutexUnlock(&ctx->lock);
        return ok ? 0 : MAKERESULT(Module_Libnx, LibnxError_IoError);
    }

    case MangoHudCmd_LayeredFsGetModules: {
        uint32_t mask = 0;
        mutexLock(&ctx->lock);
        const bool ok = kaihenIniGetModules(ctx, &mask);
        mutexUnlock(&ctx->lock);
        if (!ok)
            return MAKERESULT(Module_Libnx, LibnxError_IoError);
        std::memcpy(output, &mask, sizeof(mask));
        *output_size = sizeof(mask);
        return 0;
    }

    case MangoHudCmd_LayeredFsSetModules: {
        if (!input || input_size < sizeof(uint32_t))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        uint32_t mask = 0;
        std::memcpy(&mask, input, sizeof(mask));
        mutexLock(&ctx->lock);
        const bool ok = kaihenIniSetModules(ctx, mask);
        mutexUnlock(&ctx->lock);
        return ok ? 0 : MAKERESULT(Module_Libnx, LibnxError_IoError);
    }

    case MangoHudCmd_GetMouse: {
        MangoHudMouseState m{};
        mutexLock(&ctx->lock);
        pollPluginMouse(ctx, &m);
        mutexUnlock(&ctx->lock);
        std::memcpy(output, &m, sizeof(m));
        *output_size = sizeof(m);
        return 0;
    }

    case MangoHudCmd_SetClockMhz: {
        if (!input || input_size < sizeof(MangoHudClockReq))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        MangoHudClockReq req{};
        std::memcpy(&req, input, sizeof(req));
        uint32_t actual_mhz = 0;
        mutexLock(&ctx->lock);
        const Result rc = ctx->sys_ctrl.setClockMhz(req.domain, req.mhz, &actual_mhz);
        mutexUnlock(&ctx->lock);
        if (R_FAILED(rc))
            return rc;
        std::memcpy(output, &actual_mhz, sizeof(actual_mhz));
        *output_size = sizeof(actual_mhz);
        return 0;
    }

    case MangoHudCmd_GetBrightness: {
        float val = 0.5f;
        mutexLock(&ctx->lock);
        const Result rc = ctx->sys_ctrl.getBrightness(&val);
        mutexUnlock(&ctx->lock);
        if (R_FAILED(rc))
            return rc;
        std::memcpy(output, &val, sizeof(val));
        *output_size = sizeof(val);
        return 0;
    }

    case MangoHudCmd_SetBrightness: {
        if (!input || input_size < sizeof(float))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        float val = 0.5f;
        std::memcpy(&val, input, sizeof(val));
        mutexLock(&ctx->lock);
        const Result rc = ctx->sys_ctrl.setBrightness(val);
        mutexUnlock(&ctx->lock);
        return rc;
    }

    case MangoHudCmd_PowerAction: {
        if (!input || input_size < sizeof(uint32_t))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        uint32_t action = 0;
        std::memcpy(&action, input, sizeof(action));
        mutexLock(&ctx->lock);
        const Result rc = ctx->sys_ctrl.powerAction(action);
        mutexUnlock(&ctx->lock);
        return rc;
    }

    case MangoHudCmd_SdListDir: {
        if (!input || input_size < sizeof(MangoHudSdListReq) ||
            !buffers || !buffers->recv_buf ||
            buffers->recv_buf_size < sizeof(MangoHudSdDirEntry))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        MangoHudSdListReq req{};
        std::memcpy(&req, input, sizeof(req));
        req.path[sizeof(req.path) - 1] = '\0';
        const size_t max_entries = buffers->recv_buf_size / sizeof(MangoHudSdDirEntry);
        MangoHudSdListReply reply{};
        mutexLock(&ctx->lock);
        Result rc = ctx->sd_ok
            ? mangohud::SysControl::sdListDir(
                  &ctx->sd, req.path, req.offset,
                  static_cast<MangoHudSdDirEntry*>(buffers->recv_buf),
                  max_entries, &reply)
            : MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        mutexUnlock(&ctx->lock);
        if (R_FAILED(rc))
            return rc;
        std::memcpy(output, &reply, sizeof(reply));
        *output_size = sizeof(reply);
        return 0;
    }

    case MangoHudCmd_SdReadText: {
        if (!input || input_size < sizeof(MangoHudSdReadReq) ||
            !buffers || !buffers->recv_buf || buffers->recv_buf_size < 2)
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        MangoHudSdReadReq req{};
        std::memcpy(&req, input, sizeof(req));
        req.path[sizeof(req.path) - 1] = '\0';
        MangoHudSdReadReply reply{};
        mutexLock(&ctx->lock);
        Result rc = ctx->sd_ok
            ? mangohud::SysControl::sdReadText(
                  &ctx->sd, req.path, req.offset,
                  static_cast<char*>(buffers->recv_buf),
                  buffers->recv_buf_size, &reply)
            : MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        mutexUnlock(&ctx->lock);
        if (R_FAILED(rc))
            return rc;
        std::memcpy(output, &reply, sizeof(reply));
        *output_size = sizeof(reply);
        return 0;
    }

    default:
        return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    }
}

} // namespace

int main(void) {
    Handle ready = INVALID_HANDLE;
    Handle control = INVALID_HANDLE;
    Result rc = pluginRuntimeInitializeWithService(&ready, &control);
    if (R_FAILED(rc))
        return rc;

    PluginContext ctx{};
    mutexInit(&ctx.lock);
    ctx.settings_table.name     = "MangoHud";
    ctx.settings_table.settings = ctx.settings;
    ctx.settings_table.count    = Set_Count;
    ctx.settings_table.apply    = onSettingApply;
    ctx.settings_table.context  = &ctx;

    PluginService server{};
    rc = pluginServiceStartEx(&server, control, handleCommand, &ctx);
    if (R_FAILED(rc)) {
        pluginRuntimeExit();
        return rc;
    }

    Handle exit_event = INVALID_HANDLE;
    (void)pluginServiceAcceptExit(&server, &exit_event);

    // Signal bootstrap immediately — never touch extra SM services before ready!
    svcSignalEvent(ready);

    // Let bootstrap finish HEN + other plugins cleanly before opening FS/sensors.
    svcSleepThread(3000000000LL);

    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw{};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }

    if (R_SUCCEEDED(fsInitialize()) && R_SUCCEEDED(fsOpenSdCardFileSystem(&ctx.sd)))
        ctx.sd_ok = true;

    ctx.hid_ok = initPluginHid(&ctx.nmouse_ok);
    loadConfig(&ctx);
    mangohud::ovlHostSetLogger(
        [](void* user, const char* line) {
            auto* c = static_cast<PluginContext*>(user);
            if (c && line)
                logPlugin(c, line);
        },
        &ctx);

    {
        char line[160];
        std::snprintf(line, sizeof(line),
                      "=== libinject-plugin.nso started: enabled=%u telemetry=%u logging=%u vi=%u nmouse=%u ===\n",
                      static_cast<unsigned>(ctx.settings[Set_Enabled].value),
                      static_cast<unsigned>(ctx.settings[Set_Telemetry].value),
                      static_cast<unsigned>(ctx.settings[Set_Logging].value),
                      static_cast<unsigned>(ctx.settings[Set_ViOverlay].value),
                      ctx.nmouse_ok ? 1u : 0u);
        logPlugin(&ctx, line);
    }

    mangohud::TelemetrySampler sampler;
    bool sampler_inited = false;
    mangohud::ViOverlay overlay;
    overlay.setLogger(
        [](void* user, const char* line) {
            auto* c = static_cast<PluginContext*>(user);
            if (c && line)
                logPlugin(c, line);
        },
        &ctx);
    bool vi_attempted = false;

    uint32_t tick = 0;
    uint64_t last_logged_seq = 0;
    bool prev_ovl_combo = false;

    // 10 Hz idle / 30 Hz when global VI2 Ultrahand overlay is visible.
    while (true) {
        const bool enabled   = ctx.settings[Set_Enabled].value != 0;
        const bool want_tel  = enabled && (ctx.settings[Set_Telemetry].value != 0);
        const bool want_vi   = enabled && (ctx.settings[Set_ViOverlay].value != 0);

        if (want_tel && !sampler_inited) {
            sampler.initialize();
            sampler_inited = true;
            logPlugin(&ctx, "mangohud.nso: sampler_ok\n");
        } else if (!want_tel && sampler_inited) {
            sampler.shutdown();
            sampler_inited = false;
        }

        if (want_vi && !vi_attempted) {
            vi_attempted = true;
            int vi_tier = -1;
            const Result vi_rc = overlay.initialize(&vi_tier);
            char line[128];
            std::snprintf(line, sizeof(line),
                          "mangohud.nso: vi_rc=0x%x tier=%d ready=%d\n",
                          vi_rc, vi_tier, overlay.isReady() ? 1 : 0);
            logPlugin(&ctx, line);
        } else if (!want_vi) {
            if (overlay.isReady())
                overlay.shutdown();
            vi_attempted = false;
        }

        bool global_ovl_active = false;
        uint64_t hook_tick = 0;
        mutexLock(&ctx.lock);
        hook_tick = ctx.last_hook_tick;
        mutexUnlock(&ctx.lock);
        const bool hook_active =
            (hook_tick != 0) &&
            (armTicksToNs(armGetSystemTick() - hook_tick) < 500000000ULL);

        if (overlay.isReady() && overlay.isUsingVi2Global() && !hook_active) {
            if (ctx.hid_ok) {
                u64 btns = 0;
                s32 lx = 0, ly = 0, rx = 0, ry = 0;
                pollPluginPad(ctx.hid_ok, &btns, &lx, &ly, &rx, &ry);
                constexpr u64 kComboTesla = HidNpadButton_L | HidNpadButton_Down | HidNpadButton_StickR;
                constexpr u64 kComboQuick = HidNpadButton_Right | HidNpadButton_ZR;
                const bool combo_now = ((btns & kComboTesla) == kComboTesla) ||
                                       ((btns & kComboQuick) == kComboQuick);
                const bool toggle_edge = combo_now && !prev_ovl_combo;
                prev_ovl_combo = combo_now;
                if (toggle_edge)
                    logPlugin(&ctx, "[vi2-ovl] global Ultrahand combo pressed!\n");
                mangohud::ovlHostPollGlobalInput(btns, lx, ly, rx, ry, toggle_edge);
            }
            global_ovl_active = mangohud::ovlHostIsVisible();
            overlay.setGlobalRouteEnabled(global_ovl_active);
        } else {
            // When subsdk9 is actively rendering in the foreground game, keep
            // vi2:m2(0x8001) OFF so it never hijacks screen0 (disp@0) and stalls
            // the game's NVN swapchain; subsdk9 composites Ultrahand directly.
            if (overlay.isReady() && overlay.isUsingVi2Global())
                overlay.setGlobalRouteEnabled(false);
            prev_ovl_combo = false;
        }

        if (sampler_inited && (tick % 5u) == 0u) {
            MangoHudTelemetry snap{};
            sampler.sample(snap);
            mutexLock(&ctx.lock);
            ctx.latest_telemetry = snap;
            mutexUnlock(&ctx.lock);
        }

        const bool should_draw = overlay.isReady() &&
                                 (!overlay.isUsingVi2Global() || global_ovl_active);
        if (enabled && (should_draw || (ctx.sd_ok && (tick % 50u) == 0u))) {
            mangohud::FrameStats stats{};
            float graph[mangohud::FrametimeTracker::kGraphSize];
            size_t graph_n = 0;
            MangoHudFrameSample frame{};
            MangoHudTelemetry tel{};
            uint64_t seq = 0;

            mutexLock(&ctx.lock);
            stats   = ctx.tracker.computeStats();
            graph_n = ctx.tracker.copyGraphMs(graph, mangohud::FrametimeTracker::kGraphSize);
            frame   = ctx.latest_frame;
            tel     = ctx.latest_telemetry;
            seq     = ctx.frame_seq;
            mutexUnlock(&ctx.lock);

            if (should_draw)
                overlay.draw(stats, graph, graph_n, frame, tel, seq > 0);

            if (ctx.sd_ok && seq != last_logged_seq && (tick % 50u) == 0u) {
                last_logged_seq = seq;
                char line[128];
                std::snprintf(line, sizeof(line),
                              "frames=%llu fps=%.1f ft=%.1fms api=%u pid=%016llx\n",
                              static_cast<unsigned long long>(seq), stats.fps_avg, stats.frametime_avg_ms,
                              static_cast<unsigned>(frame.api), static_cast<unsigned long long>(frame.program_id));
                logPlugin(&ctx, line);
            }
        }

        ++tick;
        const s64 sleep_ns = global_ovl_active ? 33000000LL : 100000000LL;
        if (exit_event != INVALID_HANDLE) {
            if (svcWaitSynchronizationSingle(exit_event, sleep_ns) != KERNELRESULT(TimedOut))
                break;
        } else {
            svcSleepThread(sleep_ns);
        }
    }

    if (overlay.isReady()) overlay.shutdown();
    pluginServiceStop(&server);
    mangohud::ovlHostShutdown();
    ctx.sys_ctrl.shutdown();
    if (sampler_inited) sampler.shutdown();
    if (ctx.sd_ok) {
        fsFsClose(&ctx.sd);
        fsExit();
    }
    pluginRuntimeExit();
    return 0;
}
