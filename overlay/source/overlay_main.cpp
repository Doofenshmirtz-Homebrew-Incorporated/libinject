// SPDX-License-Identifier: MIT
// libinject Overlay Manager NRO (Switch 2 drako3d + Dear ImGui).
//
// General overlay manager — completely independent of MangoHud:
//   - Panel 0 (Left): Installed overlay modules in sdmc:/kaihen/modules/
//                     (*.nso = ENABLED, *.nso.disabled = DISABLED, A to toggle)
//   - Panel 1 (Right-Top): LayeredFS auto-inject (kaihen.ini [modules]) &
//                          optional helper plugin toggles
//   - Panel 2 (Right-Bottom): Per-game manual subsdk9 hook manager
#include "../../common/mangohud_ipc.h"
#include "drako_imgui.hpp"
#include "game_picker.hpp"
#include "imgui.h"

#include <kaihen.h>
#include <kaihen/plugin.h>
#include "kaihen_plugin_settings_compat.h"
#include <switch.h>
#if defined(__SWITCH2__)
#include <switch2/services/nmouse.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

extern "C" {
extern const uint8_t g_embedded_vsh_dksh[];
extern const uint8_t g_embedded_vsh_dksh_end[];
extern const uint8_t g_embedded_fsh_dksh[];
extern const uint8_t g_embedded_fsh_dksh_end[];
extern const uint8_t g_embedded_subsdk9[];
extern const uint8_t g_embedded_subsdk9_end[];
}

namespace {

constexpr uint32_t kWidth  = 1280;
constexpr uint32_t kHeight = 720;

constexpr const char* kModulesDir     = "sdmc:/kaihen/modules";
constexpr const char* kKaihenIniPath  = "sdmc:/kaihen/config/kaihen.ini";
constexpr const char* kSubsdkPrimary  = "sdmc:/kaihen/libinject/subsdk9";

bool connectPlugin(Service* out_plugin) {
    Service ro{};
    if (R_FAILED(kaihenGetRoSession(&ro)))
        return false;

    Service hen{};
    Result rc = kaihenOpenHomebrewSession(&ro, &hen);
    serviceClose(&ro);
    if (R_FAILED(rc))
        return false;

    HenPluginName name{};
    std::memcpy(name.name, "libinject-plugin", 16);
    rc = henOpenPlugin(&hen, &name, out_plugin);
    if (R_FAILED(rc)) {
        name = {};
        std::memcpy(name.name, "mangohud", 8);
        rc = henOpenPlugin(&hen, &name, out_plugin);
    }
    serviceClose(&hen);
    return R_SUCCEEDED(rc);
}

bool writeBytesToFile(const char* path, const uint8_t* data, size_t size) {
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const size_t n = std::fwrite(data, 1, size, f);
    std::fclose(f);
    return n == size;
}

bool syncRuntimeSubsdk9() {
    mkdir("sdmc:/kaihen", 0777);
    mkdir("sdmc:/kaihen/libinject", 0777);
    const size_t sz = static_cast<size_t>(g_embedded_subsdk9_end - g_embedded_subsdk9);
    return writeBytesToFile(kSubsdkPrimary, g_embedded_subsdk9, sz);
}

// --- Standalone kaihen.ini [modules] reader/writer (works even with zero plugins) ---

bool parseBoolToken(const char* s) {
    while (*s == ' ' || *s == '\t') ++s;
    return std::strncmp(s, "1", 1) == 0 || std::strncmp(s, "true", 4) == 0;
}

uint32_t readKaihenIniModulesLocal() {
    uint32_t mask = 0;
    std::FILE* f = std::fopen(kKaihenIniPath, "r");
    if (!f) return 0;
    char line[256];
    bool in_modules = false;
    while (std::fgets(line, sizeof(line), f)) {
        char* s = line;
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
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
                const bool val = parseBoolToken(eq + 1);
                if (std::strcmp(s, "attach") == 0) {
                    if (val) mask |= MANGOHUD_LFS_MOD_ATTACH;
                    else     mask &= ~MANGOHUD_LFS_MOD_ATTACH;
                } else if (std::strcmp(s, "libinject") == 0) {
                    if (val) mask |= MANGOHUD_LFS_MOD_LIBINJECT;
                    else     mask &= ~MANGOHUD_LFS_MOD_LIBINJECT;
                } else if (std::strcmp(s, "dropin") == 0) {
                    if (val) mask |= MANGOHUD_LFS_MOD_DROPIN;
                    else     mask &= ~MANGOHUD_LFS_MOD_DROPIN;
                }
            }
        }
    }
    std::fclose(f);
    return mask;
}

bool writeKaihenIniModulesLocal(uint32_t mask) {
    mkdir("sdmc:/kaihen", 0777);
    mkdir("sdmc:/kaihen/config", 0777);

    static char inbuf[8192];
    static char outbuf[8448];
    size_t in_len = 0;
    if (std::FILE* f = std::fopen(kKaihenIniPath, "rb")) {
        in_len = std::fread(inbuf, 1, sizeof(inbuf) - 1, f);
        std::fclose(f);
    }
    inbuf[in_len] = '\0';

    size_t out_len = 0;
    auto appendStr = [&](const char* str) {
        const size_t n = std::strlen(str);
        if (out_len + n < sizeof(outbuf) - 1) {
            std::memcpy(outbuf + out_len, str, n);
            out_len += n;
        }
    };
    auto appendMissing = [&](bool w_att, bool w_lib, bool w_drop) {
        char tmp[64];
        if (!w_att) {
            std::snprintf(tmp, sizeof(tmp), "attach = %u\n", (mask & MANGOHUD_LFS_MOD_ATTACH) ? 1u : 0u);
            appendStr(tmp);
        }
        if (!w_lib) {
            std::snprintf(tmp, sizeof(tmp), "libinject = %u\n", (mask & MANGOHUD_LFS_MOD_LIBINJECT) ? 1u : 0u);
            appendStr(tmp);
        }
        if (!w_drop) {
            std::snprintf(tmp, sizeof(tmp), "dropin = %u\n", (mask & MANGOHUD_LFS_MOD_DROPIN) ? 1u : 0u);
            appendStr(tmp);
        }
    };

    bool saw_modules = false, in_modules = false;
    bool w_att = false, w_lib = false, w_drop = false;

    char* p = inbuf;
    while (*p) {
        char* nl = std::strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t llen = std::strlen(p);
        while (llen > 0 && p[llen - 1] == '\r') p[--llen] = '\0';

        char* s = p;
        while (*s == ' ' || *s == '\t') ++s;

        if (*s == '[') {
            if (in_modules) {
                appendMissing(w_att, w_lib, w_drop);
                w_att = w_lib = w_drop = true;
                in_modules = false;
            }
            const char* rb = std::strchr(s, ']');
            if (rb && static_cast<size_t>(rb - (s + 1)) == 7 &&
                std::memcmp(s + 1, "modules", 7) == 0) {
                saw_modules = true;
                in_modules = true;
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
                    if (!w_att) {
                        std::snprintf(tmp, sizeof(tmp), "attach = %u\n", (mask & MANGOHUD_LFS_MOD_ATTACH) ? 1u : 0u);
                        appendStr(tmp);
                        w_att = true;
                    }
                    replaced = true;
                } else if (klen == 9 && std::memcmp(s, "libinject", 9) == 0) {
                    if (!w_lib) {
                        std::snprintf(tmp, sizeof(tmp), "libinject = %u\n", (mask & MANGOHUD_LFS_MOD_LIBINJECT) ? 1u : 0u);
                        appendStr(tmp);
                        w_lib = true;
                    }
                    replaced = true;
                } else if (klen == 6 && std::memcmp(s, "dropin", 6) == 0) {
                    if (!w_drop) {
                        std::snprintf(tmp, sizeof(tmp), "dropin = %u\n", (mask & MANGOHUD_LFS_MOD_DROPIN) ? 1u : 0u);
                        appendStr(tmp);
                        w_drop = true;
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
        appendMissing(w_att, w_lib, w_drop);
    } else if (!saw_modules) {
        if (out_len > 0 && outbuf[out_len - 1] != '\n')
            appendStr("\n");
        appendStr("[modules]\n");
        appendMissing(false, false, false);
    }

    std::FILE* wf = std::fopen(kKaihenIniPath, "wb");
    if (!wf) return false;
    const size_t n = std::fwrite(outbuf, 1, out_len, wf);
    std::fclose(wf);
    return n == out_len;
}

// --- Panel 0: Installed Overlays Manager (sdmc:/kaihen/modules/) ---

struct OverlayModuleItem {
    char     display_name[96] = {};
    char     filename[128]    = {};
    uint64_t size_bytes       = 0;
    bool     enabled          = false;
};

struct OverlayModulesPanel {
    static constexpr int kMaxItems = 64;
    OverlayModuleItem items[kMaxItems]{};
    int  count = 0;
    int  enabled_count = 0;
    int  selected = 0;
    char status[160] = "Press A to enable/disable an overlay module.";

    static bool endsWithCaseInsensitive(const char* str, const char* suffix) {
        const size_t sl = std::strlen(str);
        const size_t xl = std::strlen(suffix);
        if (sl < xl) return false;
        for (size_t i = 0; i < xl; ++i) {
            char a = str[sl - xl + i];
            char b = suffix[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) return false;
        }
        return true;
    }

    void refresh() {
        mkdir("sdmc:/kaihen", 0777);
        mkdir(kModulesDir, 0777);

        count = 0;
        enabled_count = 0;
        DIR* dir = opendir(kModulesDir);
        if (!dir) {
            std::snprintf(status, sizeof(status), "Could not open %s", kModulesDir);
            return;
        }
        while (struct dirent* ent = readdir(dir)) {
            const char* name = ent->d_name;
            if (!name || name[0] == '.') continue;
            const bool is_enabled  = endsWithCaseInsensitive(name, ".nso");
            const bool is_disabled = endsWithCaseInsensitive(name, ".nso.disabled");
            if (!is_enabled && !is_disabled) continue;
            if (count >= kMaxItems) break;

            OverlayModuleItem& it = items[count++];
            it = {};
            std::snprintf(it.filename, sizeof(it.filename), "%s", name);
            it.enabled = is_enabled;

            const size_t strip_len = is_enabled ? 4u : 13u;
            const size_t base_len = std::strlen(name) > strip_len ? (std::strlen(name) - strip_len) : 0u;
            const size_t copy_len = base_len < sizeof(it.display_name) - 1 ? base_len : sizeof(it.display_name) - 1;
            std::memcpy(it.display_name, name, copy_len);
            it.display_name[copy_len] = '\0';

            char full[300];
            std::snprintf(full, sizeof(full), "%s/%s", kModulesDir, name);
            struct stat st{};
            if (stat(full, &st) == 0 && st.st_size > 0)
                it.size_bytes = static_cast<uint64_t>(st.st_size);
            if (it.enabled)
                ++enabled_count;
        }
        closedir(dir);

        // Sort enabled first, then alphabetical.
        std::sort(items, items + count, [](const OverlayModuleItem& a, const OverlayModuleItem& b) {
            if (a.enabled != b.enabled) return a.enabled > b.enabled;
            return std::strcmp(a.display_name, b.display_name) < 0;
        });

        if (selected >= count) selected = count > 0 ? count - 1 : 0;
        std::snprintf(status, sizeof(status),
                      "Found %d overlay(s) in %s (%d enabled).",
                      count, kModulesDir, enabled_count);
    }

    void moveSelection(int delta) {
        if (count <= 0) return;
        selected = (selected + count + delta) % count;
    }

    void toggleSelected() {
        if (count <= 0 || selected < 0 || selected >= count) return;
        OverlayModuleItem& it = items[selected];
        char old_path[300], new_path[300];
        std::snprintf(old_path, sizeof(old_path), "%s/%s", kModulesDir, it.filename);
        if (it.enabled) {
            std::snprintf(new_path, sizeof(new_path), "%s/%s.nso.disabled", kModulesDir, it.display_name);
        } else {
            std::snprintf(new_path, sizeof(new_path), "%s/%s.nso", kModulesDir, it.display_name);
        }
        if (std::rename(old_path, new_path) == 0) {
            const bool next_en = !it.enabled;
            char saved_name[96];
            std::snprintf(saved_name, sizeof(saved_name), "%s", it.display_name);
            refresh();
            for (int i = 0; i < count; ++i) {
                if (std::strcmp(items[i].display_name, saved_name) == 0) {
                    selected = i;
                    break;
                }
            }
            std::snprintf(status, sizeof(status), "%s -> %s (takes effect on next game launch)",
                          saved_name, next_en ? "ENABLED" : "DISABLED");
        } else {
            std::snprintf(status, sizeof(status), "Failed to rename %s", it.filename);
        }
    }

    int renderUi(float x, float y, float w, float h, bool focused) const {
        int clicked = -1;
        ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(focused ? 0.92f : 0.72f);

        const char* title = focused
            ? "Installed Overlays [ACTIVE] (sdmc:/kaihen/modules/)###Overlays"
            : "Installed Overlays (sdmc:/kaihen/modules/)###Overlays";
        if (ImGui::Begin(title, nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.55f, 1.0f),
                               "%d Enabled   /   %d Total", enabled_count, count);
            ImGui::TextWrapped("%s", status);
            ImGui::Separator();

            if (count == 0) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.30f, 1.0f),
                                   "No overlay .nso modules found yet.");
                ImGui::TextWrapped("Drop any libinject overlay .nso (such as mangohud-overlay.nso) "
                                   "into sdmc:/kaihen/modules/ and press Y to refresh.");
                ImGui::Spacing();
                ImGui::TextDisabled("libinject works on its own even with 0 overlays: press "
                                    "+&- in-game for Console, Inspector, and kaiHEN Plugins.");
            } else if (ImGui::BeginChild("##OverlayList", ImVec2(0, 0), false)) {
                for (int i = 0; i < count; ++i) {
                    const OverlayModuleItem& it = items[i];
                    const bool is_sel = focused && (i == selected);
                    if (is_sel)
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.35f, 0.95f, 0.95f, 1.0f));
                    else if (it.enabled)
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.35f, 0.92f, 0.50f, 1.0f));
                    else
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.63f, 0.68f, 1.0f));

                    char line[160];
                    const float kib = static_cast<float>(it.size_bytes) / 1024.0f;
                    std::snprintf(line, sizeof(line), "%s [%-8s]  %-24s  (%.1f KiB)##ov_%d",
                                  is_sel ? ">" : " ",
                                  it.enabled ? "ENABLED" : "DISABLED",
                                  it.display_name,
                                  kib, i);
                    if (ImGui::Selectable(line, is_sel))
                        clicked = i;
                    if (is_sel) ImGui::SetScrollHereY(0.5f);
                    ImGui::PopStyleColor();
                }
                ImGui::EndChild();
            }
        }
        ImGui::End();
        return clicked;
    }
};

// --- Panel 1: LayeredFS Auto-Inject & Optional Helper Plugin Settings ---

struct RuntimeSettingsPanel {
    static constexpr int kMaxSettings = 8;
    KaihenPluginSetting items[kMaxSettings]{};
    int      count = 0;
    int      lfs_count = 3;
    int      selected = 0;
    bool     plugin_live = false;
    uint32_t lfs_mask = 0;
    char     status[128] = "Edits sdmc:/kaihen/config/kaihen.ini";

    void load(Service* plugin, bool has_plugin) {
        count = 0;
        plugin_live = false;

        // Always expose LayeredFS [modules] toggles first (works with or without plugin!).
        if (has_plugin && R_SUCCEEDED(serviceDispatchOut(plugin, MangoHudCmd_LayeredFsGetModules, lfs_mask))) {
            plugin_live = true;
        } else {
            lfs_mask = readKaihenIniModulesLocal();
        }

        items[count++] = { "_lfs_libinject", "LFS Auto-Inject libinject", KaihenPluginSetting_Bool,
                           static_cast<u8>((lfs_mask & MANGOHUD_LFS_MOD_LIBINJECT) ? 1 : 0), 0, 1, 1, {0, 0, 0} };
        items[count++] = { "_lfs_dropin",    "LFS /kaihen/modules/*.nso", KaihenPluginSetting_Bool,
                           static_cast<u8>((lfs_mask & MANGOHUD_LFS_MOD_DROPIN) ? 1 : 0), 0, 1, 1, {0, 0, 0} };
        items[count++] = { "_lfs_attach",    "LFS kaiHEN attach (NS2)",   KaihenPluginSetting_Bool,
                           static_cast<u8>((lfs_mask & MANGOHUD_LFS_MOD_ATTACH) ? 1 : 0), 0, 1, 1, {0, 0, 0} };
        lfs_count = count;

        // Optional resident helper plugin toggles (telemetry / SD config persistence).
        if (has_plugin) {
            KaihenPluginSettingsInfo info{};
            if (R_SUCCEEDED(kaihenPluginSettingsGetInfo(plugin, &info)) &&
                info.magic == KAIHEN_PLUGIN_SETTINGS_MAGIC && info.count > 0) {
                plugin_live = true;
                for (u32 i = 0; i < info.count && count < kMaxSettings; ++i) {
                    KaihenPluginSetting s{};
                    if (R_SUCCEEDED(kaihenPluginSettingsGetSetting(plugin, i, &s)))
                        items[count++] = s;
                }
            }
        }

        std::snprintf(status, sizeof(status),
                      plugin_live ? "Helper plugin connected (live + kaihen.ini)"
                                  : "Standalone mode (edits kaihen.ini directly)");
        if (selected >= count) selected = count > 0 ? count - 1 : 0;
    }

    void toggleSelected(Service* plugin, bool has_plugin) {
        if (selected < 0 || selected >= count) return;
        const u8 next_val = items[selected].value ? 0 : 1;
        if (selected < lfs_count) {
            uint32_t bit = 0;
            if (std::strcmp(items[selected].key, "_lfs_libinject") == 0) bit = MANGOHUD_LFS_MOD_LIBINJECT;
            else if (std::strcmp(items[selected].key, "_lfs_dropin") == 0) bit = MANGOHUD_LFS_MOD_DROPIN;
            else if (std::strcmp(items[selected].key, "_lfs_attach") == 0) bit = MANGOHUD_LFS_MOD_ATTACH;
            const uint32_t next_mask = next_val ? (lfs_mask | bit) : (lfs_mask & ~bit);

            bool ok = false;
            if (has_plugin && plugin_live)
                ok = R_SUCCEEDED(serviceDispatchIn(plugin, MangoHudCmd_LayeredFsSetModules, next_mask));
            if (!ok)
                ok = writeKaihenIniModulesLocal(next_mask);

            if (ok) {
                lfs_mask = next_mask;
                items[selected].value = next_val;
                std::snprintf(status, sizeof(status), "%s -> %s (reboot to apply)",
                              items[selected].label, next_val ? "ON" : "OFF");
            } else {
                std::snprintf(status, sizeof(status), "Failed to save %s", kKaihenIniPath);
            }
            return;
        }

        if (has_plugin && plugin_live) {
            KaihenPluginSettingRequest req{};
            std::strncpy(req.key, items[selected].key, sizeof(req.key) - 1);
            req.value = next_val;
            const Result rc = kaihenPluginSettingsSetSetting(plugin, &req);
            if (R_SUCCEEDED(rc)) {
                items[selected].value = next_val;
                std::snprintf(status, sizeof(status), "%s -> %s (saved)",
                              items[selected].label, next_val ? "ON" : "OFF");
            } else {
                std::snprintf(status, sizeof(status), "Set %s failed (0x%x)", items[selected].key, rc);
            }
        }
    }

    void moveSelection(int delta) {
        if (count <= 0) return;
        selected = (selected + count + delta) % count;
    }

    int renderUi(float x, float y, float w, float h, bool focused) const {
        int clicked = -1;
        ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(focused ? 0.92f : 0.72f);

        const char* title = focused
            ? "LayeredFS & Runtime Settings [ACTIVE]###RuntimeSettings"
            : "LayeredFS & Runtime Settings###RuntimeSettings";
        if (ImGui::Begin(title, nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextColored(plugin_live ? ImVec4(0.35f, 0.95f, 0.45f, 1.0f)
                                           : ImVec4(0.95f, 0.80f, 0.30f, 1.0f),
                               "%s", status);
            ImGui::Separator();

            for (int i = 0; i < count; ++i) {
                if (i == lfs_count)
                    ImGui::Separator();
                const bool is_sel = focused && (i == selected);
                if (is_sel)
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.35f, 0.95f, 0.95f, 1.0f));
                char row[96];
                std::snprintf(row, sizeof(row), "%s %-28s [%s]##set_%d",
                              is_sel ? ">" : " ",
                              items[i].label,
                              items[i].value ? "ON " : "OFF", i);
                if (ImGui::Selectable(row, is_sel))
                    clicked = i;
                if (is_sel)
                    ImGui::PopStyleColor();
            }
        }
        ImGui::End();
        return clicked;
    }
};

#if defined(__SWITCH2__)
alignas(0x1000) uint8_t g_mgr_nmouse_tmem[HID_NMOUSE_TRANSFER_MEMORY_SIZE];
#endif

} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    mkdir("sdmc:/kaihen", 0777);
    mkdir("sdmc:/kaihen/config", 0777);
    mkdir("sdmc:/kaihen/logs", 0777);
    syncRuntimeSubsdk9();

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    hidInitializeMouse();
    bool nmouse_ok = false;
#if defined(__SWITCH2__)
    if (R_SUCCEEDED(hidInitializeNmouse(g_mgr_nmouse_tmem, sizeof(g_mgr_nmouse_tmem),
                                        static_cast<s32>(kWidth), static_cast<s32>(kHeight),
                                        HidNmousePointerType_Default))) {
        hidSetMergedNmouseSourceTypes(HidNmouseType_JoyLeft |
                                      HidNmouseType_JoyRight |
                                      HidNmouseType_StandardMouse);
        nmouse_ok = true;
    }
#endif
    bool  mouse_visible = false;
    float mouse_x = static_cast<float>(kWidth) * 0.5f;
    float mouse_y = static_cast<float>(kHeight) * 0.5f;
    u64   last_nmouse_seq = 0;
    u64   last_usb_seq = 0;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight));
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();

    mangohud::DrakoImguiRenderer renderer;
    const bool gfx_ok = renderer.initialize(
        nwindowGetDefault(), kWidth, kHeight,
        g_embedded_vsh_dksh, static_cast<uint32_t>(g_embedded_vsh_dksh_end - g_embedded_vsh_dksh),
        g_embedded_fsh_dksh, static_cast<uint32_t>(g_embedded_fsh_dksh_end - g_embedded_fsh_dksh));

    Service plugin{};
    const bool has_plugin = connectPlugin(&plugin);

    OverlayModulesPanel  overlays_panel;
    RuntimeSettingsPanel settings_panel;
    mangohud::GamePicker picker;

    overlays_panel.refresh();
    settings_panel.load(&plugin, has_plugin);
    picker.refresh();

    // 0 = Overlays (/kaihen/modules), 1 = LayeredFS/Settings, 2 = Per-Game Hooks
    int active_panel = 0;

    uint64_t prev_ticks = armGetSystemTick();
    const uint64_t freq = armGetSystemTickFreq();

    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 kDown = padGetButtonsDown(&pad);

        if (kDown & HidNpadButton_Plus)
            break;

        if (kDown & (HidNpadButton_Right | HidNpadButton_ZR))
            active_panel = (active_panel + 1) % 3;
        if (kDown & (HidNpadButton_Left | HidNpadButton_ZL))
            active_panel = (active_panel + 2) % 3;

        if (kDown & HidNpadButton_Y) {
            syncRuntimeSubsdk9();
            overlays_panel.refresh();
            settings_panel.load(&plugin, has_plugin);
            picker.refresh();
        }

        const int delta = (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) ? +1
                        : (kDown & (HidNpadButton_Up   | HidNpadButton_StickLUp))   ? -1
                        : 0;
        const bool press_a = (kDown & HidNpadButton_A) != 0;

        if (active_panel == 0) {
            if (delta != 0) overlays_panel.moveSelection(delta);
            if (press_a)    overlays_panel.toggleSelected();
        } else if (active_panel == 1) {
            if (delta != 0) settings_panel.moveSelection(delta);
            if (press_a)    settings_panel.toggleSelected(&plugin, has_plugin);
        } else {
            if (delta != 0) picker.moveSelection(delta);
            if (press_a)    picker.toggle(picker.selected());
        }

        const uint64_t now = armGetSystemTick();
        const uint32_t dt_us = static_cast<uint32_t>(((now - prev_ticks) * 1000000ULL) / (freq ? freq : 19200000ULL));
        prev_ticks = now;

        // Poll Switch 2 Joy-Con 2 mouse (nmouse) or USB mouse.
        uint32_t mouse_btns = 0;
        float mouse_wheel = 0.0f;
        bool mouse_active = false;
#if defined(__SWITCH2__)
        if (nmouse_ok) {
            HidNmouseHandle mh{};
            HidNmouseStateWithDelta mstates[16]{};
            size_t mn = 0;
            if (R_SUCCEEDED(hidGetMergedNmouseHandle(&mh)) &&
                R_SUCCEEDED(hidGetNmouseStatesWithDelta(mh, mstates, 16, &mn)) && mn > 0) {
                mouse_active = true;
                int32_t wy = 0;
                bool moved = false;
                for (size_t i = 0; i < mn; ++i) {
                    if (mstates[i].sampling_number <= last_nmouse_seq) break;
                    if (mstates[i].delta_x != 0 || mstates[i].delta_y != 0) moved = true;
                    wy += mstates[i].wheel_delta_y;
                }
                if (mstates[0].sampling_number > last_nmouse_seq)
                    last_nmouse_seq = mstates[0].sampling_number;
                mouse_x = std::clamp(static_cast<float>(mstates[0].x), 0.0f, static_cast<float>(kWidth - 1));
                mouse_y = std::clamp(static_cast<float>(mstates[0].y), 0.0f, static_cast<float>(kHeight - 1));
                mouse_btns = mstates[0].buttons;
                mouse_wheel = static_cast<float>(wy) * 0.25f;
                if (moved || mouse_btns != 0 || wy != 0)
                    mouse_visible = true;
            }
        }
#endif
        if (!mouse_active) {
            HidMouseState um[16]{};
            const size_t un = hidGetMouseStates(um, 16);
            if (un > 0 && (um[0].attributes & HidMouseAttribute_IsConnected)) {
                mouse_active = true;
                int32_t wy = 0;
                bool moved = false;
                for (size_t i = 0; i < un; ++i) {
                    if (um[i].sampling_number <= last_usb_seq) break;
                    if (um[i].delta_x != 0 || um[i].delta_y != 0) moved = true;
                    wy += um[i].wheel_delta_y;
                }
                if (um[0].sampling_number > last_usb_seq)
                    last_usb_seq = um[0].sampling_number;
                mouse_x = std::clamp(static_cast<float>(um[0].x), 0.0f, static_cast<float>(kWidth - 1));
                mouse_y = std::clamp(static_cast<float>(um[0].y), 0.0f, static_cast<float>(kHeight - 1));
                mouse_btns = um[0].buttons;
                mouse_wheel = static_cast<float>(wy) * 0.25f;
                if (moved || mouse_btns != 0 || wy != 0)
                    mouse_visible = true;
            }
        }
        if (kDown & (HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_Left | HidNpadButton_Right))
            mouse_visible = false;

        if (gfx_ok) {
            int slot = -1;
            if (renderer.beginFrame(&slot)) {
                io.DeltaTime = dt_us > 0 ? static_cast<float>(dt_us) * 1e-6f : (1.0f / 60.0f);
                if (mouse_visible) {
                    io.AddMousePosEvent(mouse_x, mouse_y);
                    io.AddMouseButtonEvent(0, (mouse_btns & HidMouseButton_Left) != 0);
                    io.AddMouseButtonEvent(1, (mouse_btns & HidMouseButton_Right) != 0);
                    io.AddMouseButtonEvent(2, (mouse_btns & HidMouseButton_Middle) != 0);
                    if (mouse_wheel != 0.0f)
                        io.AddMouseWheelEvent(0.0f, mouse_wheel);
                } else {
                    io.AddMouseButtonEvent(0, false);
                    io.AddMouseButtonEvent(1, false);
                    io.AddMouseButtonEvent(2, false);
                }
                ImGui::NewFrame();

                // Top header bar
                ImGui::SetNextWindowPos(ImVec2(16.0f, 12.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(kWidth - 32.0f, 52.0f), ImGuiCond_Always);
                ImGui::Begin("##Header", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
                ImGui::TextColored(ImVec4(0.28f, 0.85f, 0.56f, 1.0f), "libinject Overlay Manager");
                ImGui::SameLine(280.0f);
                ImGui::Text("Overlays: %d/%d ON   |   LFS Auto-Inject: %s",
                            overlays_panel.enabled_count, overlays_panel.count,
                            (settings_panel.lfs_mask & MANGOHUD_LFS_MOD_LIBINJECT) ? "ON" : "OFF");
                ImGui::SameLine(720.0f);
                ImGui::TextDisabled("ZL/ZR: Panel   A/Click: Toggle   Y: Refresh   +: Exit");
                ImGui::End();

                const float top_y = 74.0f;
                const float col_h = kHeight - top_y - 16.0f;
                const float left_w = 616.0f;
                const float right_x = 16.0f + left_w + 16.0f;
                const float right_w = kWidth - right_x - 16.0f;

                const int clicked_ov = overlays_panel.renderUi(16.0f, top_y, left_w, col_h, active_panel == 0);
                if (clicked_ov >= 0) {
                    active_panel = 0;
                    overlays_panel.selected = clicked_ov;
                    overlays_panel.toggleSelected();
                }
                const int clicked_set = settings_panel.renderUi(right_x, top_y, right_w, 270.0f, active_panel == 1);
                if (clicked_set >= 0) {
                    active_panel = 1;
                    settings_panel.selected = clicked_set;
                    settings_panel.toggleSelected(&plugin, has_plugin);
                }
                const int clicked_game = picker.renderUi(right_x, top_y + 282.0f, right_w, col_h - 282.0f, active_panel == 2);
                if (clicked_game >= 0) {
                    active_panel = 2;
                    picker.toggle(static_cast<size_t>(clicked_game));
                }

                if (mouse_visible) {
                    ImDrawList* fg = ImGui::GetForegroundDrawList();
                    const ImVec2 p0(mouse_x, mouse_y);
                    const ImVec2 p1(mouse_x, mouse_y + 20.0f);
                    const ImVec2 p2(mouse_x + 6.0f, mouse_y + 15.0f);
                    const ImVec2 p3(mouse_x + 14.0f, mouse_y + 15.0f);
                    fg->AddTriangleFilled(ImVec2(mouse_x - 1.0f, mouse_y - 1.0f),
                                          ImVec2(mouse_x - 1.0f, mouse_y + 22.0f),
                                          ImVec2(mouse_x + 6.5f, mouse_y + 16.5f),
                                          IM_COL32(10, 12, 16, 255));
                    fg->AddTriangleFilled(ImVec2(mouse_x - 1.0f, mouse_y - 1.0f),
                                          ImVec2(mouse_x + 6.5f, mouse_y + 16.5f),
                                          ImVec2(mouse_x + 16.0f, mouse_y + 16.0f),
                                          IM_COL32(10, 12, 16, 255));
                    fg->AddTriangleFilled(p0, p1, p2, IM_COL32(250, 252, 255, 255));
                    fg->AddTriangleFilled(p0, p2, p3, IM_COL32(250, 252, 255, 255));
                }

                ImGui::Render();
                renderer.renderAndPresent(slot, ImGui::GetDrawData());
            }
        } else {
            svcSleepThread(16666667LL);
        }
    }

#if defined(__SWITCH2__)
    if (nmouse_ok)
        hidFinalizeNmouse();
#endif

    if (has_plugin)
        serviceClose(&plugin);

    renderer.shutdown();
    ImGui::DestroyContext();
    return 0;
}
