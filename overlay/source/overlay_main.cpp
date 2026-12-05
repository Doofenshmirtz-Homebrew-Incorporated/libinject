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
#include <cfloat>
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
constexpr const char* kSubsdkLegacy   = "sdmc:/kaihen/mangohud/subsdk9";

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

bool syncRuntimeSubsdk9(bool enabled) {
    if (!enabled) {
        std::remove(kSubsdkPrimary);
        std::remove(kSubsdkLegacy);
        return true;
    }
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

    int renderUi(float x, float y, float w, float h, bool focused,
                 bool allow_mouse_hover,
                 int* out_hovered,
                 float* out_hovered_y,
                 float* out_selected_y) const {
        int clicked = -1;
        if (out_hovered) *out_hovered = -1;
        if (out_hovered_y) *out_hovered_y = y + 48.0f;
        if (out_selected_y) *out_selected_y = y + 48.0f;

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
                    if (allow_mouse_hover && ImGui::IsItemHovered()) {
                        if (out_hovered) *out_hovered = i;
                        if (out_hovered_y) *out_hovered_y = ImGui::GetItemRectMin().y;
                    }
                    if (is_sel) {
                        if (out_selected_y) *out_selected_y = ImGui::GetItemRectMin().y;
                        ImGui::SetScrollHereY(0.5f);
                    }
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
                if (bit == MANGOHUD_LFS_MOD_LIBINJECT)
                    syncRuntimeSubsdk9(next_val != 0);
                std::snprintf(status, sizeof(status), "%s -> %s (%s)",
                              items[selected].label, next_val ? "ON" : "OFF",
                              (bit == MANGOHUD_LFS_MOD_LIBINJECT && !next_val)
                                  ? "disabled immediately" : "reboot to apply");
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

    int renderUi(float x, float y, float w, float h, bool focused,
                 bool allow_mouse_hover,
                 int* out_hovered,
                 float* out_hovered_y,
                 float* out_selected_y) const {
        int clicked = -1;
        if (out_hovered) *out_hovered = -1;
        if (out_hovered_y) *out_hovered_y = y + 48.0f;
        if (out_selected_y) *out_selected_y = y + 48.0f;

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
                if (allow_mouse_hover && ImGui::IsItemHovered()) {
                    if (out_hovered) *out_hovered = i;
                    if (out_hovered_y) *out_hovered_y = ImGui::GetItemRectMin().y;
                }
                if (is_sel) {
                    if (out_selected_y) *out_selected_y = ImGui::GetItemRectMin().y;
                    ImGui::PopStyleColor();
                }
            }
        }
        ImGui::End();
        return clicked;
    }
};

// --- Floating Non-Blocking Hover Info Popup Modal ---

struct HoverInfoModal {
    bool  active       = false;
    bool  prefer_left  = false;
    bool  state_on     = false;
    bool  needs_reboot = false;
    float anchor_y     = 120.0f;

    char title[128]        = {};
    char state_badge[24]   = {};
    char config_file[160]  = {};
    char config_entry[160] = {};
    char summary[384]      = {};
    char on_effect[224]    = {};
    char off_effect[224]   = {};
    char applies[128]      = {};
};

void fillSettingHoverInfo(const KaihenPluginSetting& item, HoverInfoModal& out) {
    out = {};
    out.active = true;
    out.prefer_left = true;
    out.state_on = item.value != 0;
    std::snprintf(out.title, sizeof(out.title), "%s", item.label);
    std::snprintf(out.state_badge, sizeof(out.state_badge), "%s", out.state_on ? "ON" : "OFF");

    if (std::strcmp(item.key, "_lfs_libinject") == 0) {
        out.needs_reboot = true;
        std::snprintf(out.config_file, sizeof(out.config_file), "%s", kKaihenIniPath);
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "[modules]  libinject = %u  (default: 0)", out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Tells okaiHEN LayeredFS to automatically inject "
                      "sdmc:/kaihen/libinject/subsdk9 into every 64-bit game without "
                      "needing per-game copies. Toggling creates kaihen.ini automatically "
                      "if it does not exist yet.");
        std::snprintf(out.on_effect, sizeof(out.on_effect),
                      "Every 64-bit game loads the libinject overlay host (+ & - opens the Hub).");
        std::snprintf(out.off_effect, sizeof(out.off_effect),
                      "Only titles enabled in Per-Game Hooks (or [game.<id>]) load libinject.");
        std::snprintf(out.applies, sizeof(out.applies),
                      "Reboot required to take effect (read by HEN at boot).");
    } else if (std::strcmp(item.key, "_lfs_dropin") == 0) {
        out.needs_reboot = true;
        std::snprintf(out.config_file, sizeof(out.config_file), "%s", kKaihenIniPath);
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "[modules]  dropin = %u  (default: 0)", out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Tells okaiHEN LayeredFS to scan sdmc:/kaihen/modules/ and "
                      "auto-inject every enabled *.nso overlay (such as mangohud-overlay.nso) "
                      "into free subsdk slots of 64-bit games.");
        std::snprintf(out.on_effect, sizeof(out.on_effect),
                      "All ENABLED modules in Installed Overlays auto-load into games.");
        std::snprintf(out.off_effect, sizeof(out.off_effect),
                      "Drop-in *.nso overlays in /kaihen/modules/ are not loaded by LayeredFS.");
        std::snprintf(out.applies, sizeof(out.applies),
                      "Reboot required to take effect (read by HEN at boot).");
    } else if (std::strcmp(item.key, "_lfs_attach") == 0) {
        out.needs_reboot = true;
        std::snprintf(out.config_file, sizeof(out.config_file), "%s", kKaihenIniPath);
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "[modules]  attach = %u  (default: 0)", out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Tells okaiHEN LayeredFS to inject kaiHEN's attach module "
                      "(/kaihen/bin/attach/subsdk) into Switch 2 (0400...) titles so "
                      "external memory/cheat plugins can reach the running game.");
        std::snprintf(out.on_effect, sizeof(out.on_effect),
                      "Switch 2 games load kaiHEN's attach module automatically.");
        std::snprintf(out.off_effect, sizeof(out.off_effect),
                      "Leaves Switch 2 game code unmodified unless enabled per [game.<id>].");
        std::snprintf(out.applies, sizeof(out.applies),
                      "Reboot required to take effect (read by HEN at boot).");
    } else if (std::strcmp(item.key, "enabled") == 0) {
        std::snprintf(out.config_file, sizeof(out.config_file), "sdmc:/kaihen/config/libinject-plugin.cfg");
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "enabled=%u  (default: 1)", out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Master toggle for the resident libinject-plugin.nso background service "
                      "(hardware telemetry polling, frametime receiver, and VI overlay).");
        std::snprintf(out.on_effect, sizeof(out.on_effect),
                      "Helper plugin actively serves live telemetry and state to overlays.");
        std::snprintf(out.off_effect, sizeof(out.off_effect),
                      "Pauses plugin background polling and telemetry delivery.");
        std::snprintf(out.applies, sizeof(out.applies),
                      "Applies live immediately and saves to SD.");
    } else if (std::strcmp(item.key, "telemetry") == 0) {
        std::snprintf(out.config_file, sizeof(out.config_file), "sdmc:/kaihen/config/libinject-plugin.cfg");
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "telemetry=%u  (default: 1)", out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Controls periodic Switch 2 hardware sensor polling inside "
                      "libinject-plugin.nso (CPU/GPU/EMC clocks, SoC/PCB temps, fan duty, "
                      "battery percent, and power draw).");
        std::snprintf(out.on_effect, sizeof(out.on_effect),
                      "Overlays like MangoHud display live hardware clocks, temps, fan, and battery.");
        std::snprintf(out.off_effect, sizeof(out.off_effect),
                      "Disables hardware sensor polling (only FPS/frametime stats remain).");
        std::snprintf(out.applies, sizeof(out.applies),
                      "Applies live immediately and saves to SD.");
    } else if (std::strcmp(item.key, "logging") == 0) {
        std::snprintf(out.config_file, sizeof(out.config_file), "sdmc:/kaihen/config/libinject-plugin.cfg");
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "logging=%u  (default: 1)", out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Controls whether libinject-plugin.nso appends diagnostic and IPC "
                      "event messages to sdmc:/kaihen/logs/libinject-plugin.log.");
        std::snprintf(out.on_effect, sizeof(out.on_effect),
                      "Writes plugin startup and diagnostic log lines to /kaihen/logs/.");
        std::snprintf(out.off_effect, sizeof(out.off_effect),
                      "Silences plugin log file writes to the SD card.");
        std::snprintf(out.applies, sizeof(out.applies),
                      "Applies live immediately and saves to SD.");
    } else if (std::strcmp(item.key, "vi_overlay") == 0) {
        std::snprintf(out.config_file, sizeof(out.config_file), "sdmc:/kaihen/config/libinject-plugin.cfg");
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "vi_overlay=%u  (default: 0)", out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Experimental standalone VI display layer rendered by the resident "
                      "plugin outside the game's NVN swapchain. Keep OFF for normal use.");
        std::snprintf(out.on_effect, sizeof(out.on_effect),
                      "Attempts to open an experimental system VI overlay layer.");
        std::snprintf(out.off_effect, sizeof(out.off_effect),
                      "Uses the standard in-game NVN libinject overlay host (recommended).");
        std::snprintf(out.applies, sizeof(out.applies),
                      "Applies live immediately and saves to SD.");
    } else {
        std::snprintf(out.config_file, sizeof(out.config_file), "sdmc:/kaihen/config/libinject-plugin.cfg");
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "%s=%u", item.key, out.state_on ? 1u : 0u);
        std::snprintf(out.summary, sizeof(out.summary),
                      "Runtime boolean setting exposed by the connected helper plugin.");
        std::snprintf(out.on_effect, sizeof(out.on_effect), "Sets %s to 1 (enabled).", item.key);
        std::snprintf(out.off_effect, sizeof(out.off_effect), "Sets %s to 0 (disabled).", item.key);
        std::snprintf(out.applies, sizeof(out.applies), "Applies live immediately.");
    }
}

void fillOverlayHoverInfo(const OverlayModuleItem& item, HoverInfoModal& out) {
    out = {};
    out.active = true;
    out.prefer_left = false;
    out.state_on = item.enabled;
    std::snprintf(out.title, sizeof(out.title), "Overlay: %s", item.display_name);
    std::snprintf(out.state_badge, sizeof(out.state_badge), "%s", item.enabled ? "ENABLED" : "DISABLED");
    std::snprintf(out.config_file, sizeof(out.config_file), "%s/%s", kModulesDir, item.filename);
    std::snprintf(out.config_entry, sizeof(out.config_entry),
                  "File extension toggle:  *.nso <-> *.nso.disabled  (%.1f KiB)",
                  static_cast<float>(item.size_bytes) / 1024.0f);
    std::snprintf(out.summary, sizeof(out.summary),
                  "Drop-in libinject overlay NSO stored in sdmc:/kaihen/modules/. "
                  "Requires 'LFS /kaihen/modules/*.nso' (dropin = 1 in kaihen.ini) "
                  "so okaiHEN LayeredFS loads enabled modules into 64-bit games.");
    std::snprintf(out.on_effect, sizeof(out.on_effect),
                  "Named %s.nso — auto-injected into launched 64-bit games.", item.display_name);
    std::snprintf(out.off_effect, sizeof(out.off_effect),
                  "Renamed to %s.nso.disabled — skipped by LayeredFS.", item.display_name);
    std::snprintf(out.applies, sizeof(out.applies),
                  "Takes effect on next game launch (no reboot needed).");
}

void fillGameHoverInfo(const mangohud::GameEntry& entry, HoverInfoModal& out) {
    out = {};
    out.active = true;
    out.prefer_left = true;
    out.state_on = entry.enabled;
    const unsigned long long pid = static_cast<unsigned long long>(entry.program_id);
    const bool has_s2_pair = ((entry.program_id >> 56) == 0x01ULL);
    const unsigned long long s2_pid =
        has_s2_pair ? (0x0400000000000000ULL | (entry.program_id & 0x00FFFFFFFFFFFFFFULL)) : 0ULL;

    std::snprintf(out.title, sizeof(out.title), "Per-Game Hook: %.72s", entry.name);
    std::snprintf(out.state_badge, sizeof(out.state_badge), "%s", entry.enabled ? "ON" : "OFF");
    std::snprintf(out.config_file, sizeof(out.config_file),
                  "sdmc:/kaihen/contents/%016llx/exefs/subsdk9", pid);
    if (has_s2_pair) {
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "Title ID: %016llx  (+ paired S2: %016llx)", pid, s2_pid);
    } else {
        std::snprintf(out.config_entry, sizeof(out.config_entry),
                      "Title ID: %016llx", pid);
    }
    std::snprintf(out.summary, sizeof(out.summary),
                  "Manually installs or removes libinject's subsdk9 inside this game's "
                  "LayeredFS exefs folder. Useful when global 'LFS Auto-Inject libinject' "
                  "is OFF and you only want to hook specific titles.");
    std::snprintf(out.on_effect, sizeof(out.on_effect),
                  "Copies embedded subsdk9 into this game's LayeredFS exefs directory.");
    std::snprintf(out.off_effect, sizeof(out.off_effect),
                  "Deletes this game's per-title subsdk9 copy (global LFS still applies if ON).");
    std::snprintf(out.applies, sizeof(out.applies),
                  "Takes effect on next launch of this game.");
}

void renderHoverInfoModal(const HoverInfoModal& info, float left_edge_x, float right_edge_x) {
    if (!info.active)
        return;

    static float s_last_card_h = 270.0f;
    constexpr float kCardW = 480.0f;
    const float pos_x = info.prefer_left
        ? std::clamp(right_edge_x - kCardW - 16.0f, 16.0f, static_cast<float>(kWidth) - kCardW - 16.0f)
        : std::clamp(left_edge_x + 16.0f, 16.0f, static_cast<float>(kWidth) - kCardW - 16.0f);
    const float max_y = std::max(74.0f, static_cast<float>(kHeight) - 16.0f - s_last_card_h);
    const float pos_y = std::clamp(info.anchor_y - 28.0f, 74.0f, max_y);

    ImGui::SetNextWindowPos(ImVec2(pos_x, pos_y), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(kCardW, 0.0f), ImVec2(kCardW, 560.0f));

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.07f, 0.09f, 0.13f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.28f, 0.85f, 0.66f, 0.96f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 12.0f));

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_Tooltip |
        ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings;

    if (ImGui::Begin("##ConfigHoverInfoModal", nullptr, flags)) {
        const float wrap_x = kCardW - 32.0f;

        // Modal Header + current ON/OFF badge
        ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.92f, 1.0f), "%s", info.title);
        const ImVec2 badge_sz = ImGui::CalcTextSize(info.state_badge);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 12.0f, kCardW - 24.0f - badge_sz.x - 14.0f));
        ImGui::TextColored(info.state_on ? ImVec4(0.35f, 0.95f, 0.50f, 1.0f)
                                         : ImVec4(0.65f, 0.68f, 0.74f, 1.0f),
                           "[%s]", info.state_badge);

        ImGui::Separator();
        ImGui::PushTextWrapPos(wrap_x);

        // Config file & entry key
        ImGui::TextColored(ImVec4(0.62f, 0.68f, 0.78f, 1.0f), "File:");
        ImGui::SameLine(62.0f);
        ImGui::TextColored(ImVec4(0.98f, 0.84f, 0.42f, 1.0f), "%s", info.config_file);

        ImGui::TextColored(ImVec4(0.62f, 0.68f, 0.78f, 1.0f), "Entry:");
        ImGui::SameLine(62.0f);
        ImGui::TextColored(ImVec4(0.55f, 0.92f, 1.00f, 1.0f), "%s", info.config_entry);

        ImGui::Spacing();
        ImGui::TextUnformatted(info.summary);

        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.52f, 1.0f), "ON:");
        ImGui::SameLine(52.0f);
        ImGui::TextUnformatted(info.on_effect);

        ImGui::TextColored(ImVec4(0.68f, 0.72f, 0.78f, 1.0f), "OFF:");
        ImGui::SameLine(52.0f);
        ImGui::TextUnformatted(info.off_effect);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(info.needs_reboot ? ImVec4(1.00f, 0.76f, 0.34f, 1.0f)
                                             : ImVec4(0.45f, 0.92f, 0.62f, 1.0f),
                           "%s", info.applies);
        ImGui::PopTextWrapPos();

        s_last_card_h = ImGui::GetWindowSize().y;
    }
    ImGui::End();

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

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
    syncRuntimeSubsdk9((settings_panel.lfs_mask & MANGOHUD_LFS_MOD_LIBINJECT) != 0);
    picker.refresh();

    // 0 = Overlays (/kaihen/modules), 1 = LayeredFS/Settings, 2 = Per-Game Hooks
    int active_panel = 0;
    // Gamepad info popup: auto-shown on Panel 1 (config entries), X toggles in any panel.
    bool pad_info_settings = true;
    bool pad_info_other    = false;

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

        if (kDown & HidNpadButton_X) {
            if (active_panel == 1)
                pad_info_settings = !pad_info_settings;
            else
                pad_info_other = !pad_info_other;
        }

        if (kDown & HidNpadButton_Y) {
            overlays_panel.refresh();
            settings_panel.load(&plugin, has_plugin);
            syncRuntimeSubsdk9((settings_panel.lfs_mask & MANGOHUD_LFS_MOD_LIBINJECT) != 0);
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

        // Poll Switch 2 Joy-Con 2 mouse (nmouse) or USB mouse with reduced sensitivity.
        constexpr float kManagerMouseSens = 0.40f;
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
                int32_t dx = 0, dy = 0, wy = 0;
                if (last_nmouse_seq != 0) {
                    for (size_t i = 0; i < mn; ++i) {
                        if (mstates[i].sampling_number <= last_nmouse_seq) break;
                        dx += mstates[i].delta_x;
                        dy += mstates[i].delta_y;
                        wy += mstates[i].wheel_delta_y;
                    }
                }
                if (mstates[0].sampling_number > last_nmouse_seq)
                    last_nmouse_seq = mstates[0].sampling_number;
                const bool moved = (dx != 0 || dy != 0);
                if (moved) {
                    mouse_x = std::clamp(mouse_x + static_cast<float>(dx) * kManagerMouseSens,
                                         0.0f, static_cast<float>(kWidth - 1));
                    mouse_y = std::clamp(mouse_y + static_cast<float>(dy) * kManagerMouseSens,
                                         0.0f, static_cast<float>(kHeight - 1));
                }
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
                int32_t dx = 0, dy = 0, wy = 0;
                if (last_usb_seq != 0) {
                    for (size_t i = 0; i < un; ++i) {
                        if (um[i].sampling_number <= last_usb_seq) break;
                        dx += um[i].delta_x;
                        dy += um[i].delta_y;
                        wy += um[i].wheel_delta_y;
                    }
                }
                if (um[0].sampling_number > last_usb_seq)
                    last_usb_seq = um[0].sampling_number;
                const bool moved = (dx != 0 || dy != 0);
                if (moved) {
                    mouse_x = std::clamp(mouse_x + static_cast<float>(dx) * kManagerMouseSens,
                                         0.0f, static_cast<float>(kWidth - 1));
                    mouse_y = std::clamp(mouse_y + static_cast<float>(dy) * kManagerMouseSens,
                                         0.0f, static_cast<float>(kHeight - 1));
                }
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
                    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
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
                ImGui::SameLine(260.0f);
                ImGui::Text("Overlays: %d/%d ON   |   LFS Auto-Inject: %s",
                            overlays_panel.enabled_count, overlays_panel.count,
                            (settings_panel.lfs_mask & MANGOHUD_LFS_MOD_LIBINJECT) ? "ON" : "OFF");
                ImGui::SameLine(650.0f);
                ImGui::TextDisabled("ZL/ZR: Panel   A/Click: Toggle   X: Info   Y: Refresh   +: Exit");
                ImGui::End();

                const float top_y = 74.0f;
                const float col_h = kHeight - top_y - 16.0f;
                const float left_w = 616.0f;
                const float right_x = 16.0f + left_w + 16.0f;
                const float right_w = kWidth - right_x - 16.0f;

                int   hovered_ov   = -1;
                float hovered_ov_y = top_y;
                float sel_ov_y     = top_y;
                const int clicked_ov = overlays_panel.renderUi(
                    16.0f, top_y, left_w, col_h, active_panel == 0,
                    mouse_visible, &hovered_ov, &hovered_ov_y, &sel_ov_y);
                if (clicked_ov >= 0) {
                    active_panel = 0;
                    overlays_panel.selected = clicked_ov;
                    overlays_panel.toggleSelected();
                }

                int   hovered_set   = -1;
                float hovered_set_y = top_y;
                float sel_set_y     = top_y;
                const int clicked_set = settings_panel.renderUi(
                    right_x, top_y, right_w, 270.0f, active_panel == 1,
                    mouse_visible, &hovered_set, &hovered_set_y, &sel_set_y);
                if (clicked_set >= 0) {
                    active_panel = 1;
                    settings_panel.selected = clicked_set;
                    settings_panel.toggleSelected(&plugin, has_plugin);
                }

                int   hovered_game   = -1;
                float hovered_game_y = top_y + 282.0f;
                float sel_game_y     = top_y + 282.0f;
                const int clicked_game = picker.renderUi(
                    right_x, top_y + 282.0f, right_w, col_h - 282.0f, active_panel == 2,
                    mouse_visible, &hovered_game, &hovered_game_y, &sel_game_y);
                if (clicked_game >= 0) {
                    active_panel = 2;
                    picker.toggle(static_cast<size_t>(clicked_game));
                }

                // Populate hover / focus info modal (mouse hover takes priority).
                HoverInfoModal hover_info{};
                if (hovered_set >= 0 && hovered_set < settings_panel.count) {
                    fillSettingHoverInfo(settings_panel.items[hovered_set], hover_info);
                    hover_info.anchor_y = hovered_set_y;
                } else if (hovered_ov >= 0 && hovered_ov < overlays_panel.count) {
                    fillOverlayHoverInfo(overlays_panel.items[hovered_ov], hover_info);
                    hover_info.anchor_y = hovered_ov_y;
                } else if (hovered_game >= 0 && static_cast<size_t>(hovered_game) < picker.count()) {
                    fillGameHoverInfo(picker.entry(static_cast<size_t>(hovered_game)), hover_info);
                    hover_info.anchor_y = hovered_game_y;
                } else if (!mouse_visible) {
                    if (active_panel == 1 && pad_info_settings &&
                        settings_panel.selected >= 0 && settings_panel.selected < settings_panel.count) {
                        fillSettingHoverInfo(settings_panel.items[settings_panel.selected], hover_info);
                        hover_info.anchor_y = sel_set_y;
                    } else if (active_panel == 0 && pad_info_other &&
                               overlays_panel.selected >= 0 && overlays_panel.selected < overlays_panel.count) {
                        fillOverlayHoverInfo(overlays_panel.items[overlays_panel.selected], hover_info);
                        hover_info.anchor_y = sel_ov_y;
                    } else if (active_panel == 2 && pad_info_other &&
                               picker.selected() < picker.count()) {
                        fillGameHoverInfo(picker.entry(picker.selected()), hover_info);
                        hover_info.anchor_y = sel_game_y;
                    }
                }
                renderHoverInfoModal(hover_info, 16.0f + left_w, right_x);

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
