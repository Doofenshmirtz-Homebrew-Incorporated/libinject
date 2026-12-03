// SPDX-License-Identifier: MIT
#include "game_picker.hpp"

#include "imgui.h"
#include <switch.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstring>

extern "C" {
    extern const uint8_t g_embedded_subsdk9[];
    extern const uint8_t g_embedded_subsdk9_end[];
}

namespace mangohud {

namespace {

constexpr const char* kSourceSubsdkPath = "sdmc:/kaihen/libinject/subsdk9";

bool writeEmbeddedSubsdk(const char* dst_path) {
    const size_t sz = static_cast<size_t>(g_embedded_subsdk9_end - g_embedded_subsdk9);
    std::FILE* dst = std::fopen(dst_path, "wb");
    if (!dst)
        return false;
    const size_t n = std::fwrite(g_embedded_subsdk9, 1, sz, dst);
    std::fclose(dst);
    return n == sz;
}

bool fileExists(const char* path) {
    struct stat st{};
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

void ensureDir(const char* path) {
    mkdir(path, 0777);
}

// For Switch 1 titles (0100...) that also have a Switch 2 Edition upgrade pack
// (e.g. Pokemon Legends: Z-A 0100F43008C44000 -> program1 0400F43008C44001),
// kaiHEN LayeredFS resolves the mod folder using the running program ID with
// its low 12 bits cleared (0400f43008c44000). Return that paired 0400 ID so
// toggling a 0100 title installs/removes subsdk9 for both S1 and S2 Edition.
uint64_t pairedSwitch2FolderId(uint64_t base_id) {
    if ((base_id >> 56) == 0x01ULL)
        return 0x0400000000000000ULL | (base_id & 0x00FFFFFFFFFFFFFFULL);
    return 0;
}

void makeTargetPaths(uint64_t program_id, char* dir_contents, size_t c_sz,
                     char* dir_title, size_t t_sz,
                     char* dir_exefs, size_t e_sz,
                     char* file_subsdk, size_t f_sz) {
    std::snprintf(dir_contents, c_sz, "sdmc:/kaihen/contents");
    std::snprintf(dir_title,    t_sz, "sdmc:/kaihen/contents/%016llx",
                  static_cast<unsigned long long>(program_id));
    std::snprintf(dir_exefs,    e_sz, "sdmc:/kaihen/contents/%016llx/exefs",
                  static_cast<unsigned long long>(program_id));
    std::snprintf(file_subsdk,  f_sz, "sdmc:/kaihen/contents/%016llx/exefs/subsdk9",
                  static_cast<unsigned long long>(program_id));
}

bool installSubsdkForId(uint64_t folder_id) {
    char d_contents[64], d_title[96], d_exefs[112], dst[128];
    makeTargetPaths(folder_id,
                    d_contents, sizeof(d_contents),
                    d_title,    sizeof(d_title),
                    d_exefs,    sizeof(d_exefs),
                    dst,        sizeof(dst));
    ensureDir("sdmc:/kaihen");
    ensureDir(d_contents);
    ensureDir(d_title);
    ensureDir(d_exefs);
    return writeEmbeddedSubsdk(dst);
}

bool removeSubsdkForId(uint64_t folder_id) {
    char d1[64], d2[96], d3[112], dst[128];
    makeTargetPaths(folder_id, d1, sizeof(d1), d2, sizeof(d2), d3, sizeof(d3), dst, sizeof(dst));
    if (!fileExists(dst))
        return true;
    return std::remove(dst) == 0;
}

bool copyFile(const char* src_path, const char* dst_path) {
    std::FILE* src = std::fopen(src_path, "rb");
    if (!src)
        return false;
    std::FILE* dst = std::fopen(dst_path, "wb");
    if (!dst) {
        std::fclose(src);
        return false;
    }
    uint8_t buf[16384];
    bool ok = true;
    while (true) {
        const size_t n = std::fread(buf, 1, sizeof(buf), src);
        if (n > 0) {
            if (std::fwrite(buf, 1, n, dst) != n) {
                ok = false;
                break;
            }
        }
        if (n < sizeof(buf)) {
            if (std::ferror(src))
                ok = false;
            break;
        }
    }
    std::fclose(dst);
    std::fclose(src);
    return ok;
}

} // namespace

void GamePicker::refresh() {
    m_count = 0;
    if (R_FAILED(nsInitialize())) {
        std::snprintf(m_status, sizeof(m_status), "nsInitialize failed (cannot list games).");
        return;
    }

    NsApplicationRecord records[kMaxGames];
    s32 record_count = 0;
    const Result rc = nsListApplicationRecord(records, static_cast<s32>(kMaxGames), 0, &record_count);
    if (R_SUCCEEDED(rc) && record_count > 0) {
        static NsApplicationControlData ctrl{};
        for (s32 i = 0; i < record_count && m_count < kMaxGames; ++i) {
            const uint64_t app_id = records[i].application_id;
            if (app_id == 0)
                continue;
            const uint64_t base_id = app_id & ~0xFFFULL;

            GameEntry& e = m_entries[m_count];
            e.program_id = base_id;
            std::snprintf(e.name, sizeof(e.name), "%016llx",
                          static_cast<unsigned long long>(base_id));

            u64 actual_size = 0;
            u32 unk = 0;
            bool got_ctrl =
                R_SUCCEEDED(nsGetApplicationControlData(
                    NsApplicationControlSource_Storage, app_id, &ctrl, sizeof(ctrl), &actual_size)) ||
                R_SUCCEEDED(nsGetApplicationControlData(
                    NsApplicationControlSource_CacheOnly, app_id, &ctrl, sizeof(ctrl), &actual_size)) ||
                R_SUCCEEDED(nsGetApplicationControlData2(
                    NsApplicationControlSource_Storage, app_id, &ctrl, sizeof(ctrl), 0xFF, 0, &actual_size, &unk));
            if (got_ctrl) {
                NacpLanguageEntry* lang = nullptr;
                if (R_SUCCEEDED(nsGetApplicationDesiredLanguage(&ctrl.nacp, &lang)) &&
                    lang && lang->name[0] != '\0') {
                    std::snprintf(e.name, sizeof(e.name), "%.95s", lang->name);
                } else {
                    const auto* langs = reinterpret_cast<const NacpLanguageEntry*>(&ctrl.nacp);
                    for (int l = 0; l < 16; ++l) {
                        if (langs[l].name[0] != '\0') {
                            std::snprintf(e.name, sizeof(e.name), "%.95s", langs[l].name);
                            break;
                        }
                    }
                }
            }

            char d1[64], d2[96], d3[112], dst[128];
            makeTargetPaths(base_id, d1, sizeof(d1), d2, sizeof(d2), d3, sizeof(d3), dst, sizeof(dst));
            bool enabled = fileExists(dst);
            const uint64_t s2_id = pairedSwitch2FolderId(base_id);
            if (!enabled && s2_id != 0) {
                makeTargetPaths(s2_id, d1, sizeof(d1), d2, sizeof(d2), d3, sizeof(d3), dst, sizeof(dst));
                enabled = fileExists(dst);
            }
            e.enabled = enabled;
            ++m_count;
        }
    }

    nsExit();
    if (m_selected >= m_count)
        m_selected = m_count > 0 ? m_count - 1 : 0;

    std::snprintf(m_status, sizeof(m_status),
                  "Found %zu titles. A: Toggle subsdk9 | Y: Refresh | L+R+Up: Preset | +: Exit",
                  m_count);
}

void GamePicker::moveSelection(int delta) {
    if (m_count == 0)
        return;
    int next = static_cast<int>(m_selected) + delta;
    if (next < 0) next = static_cast<int>(m_count) - 1;
    if (next >= static_cast<int>(m_count)) next = 0;
    m_selected = static_cast<size_t>(next);
}

bool GamePicker::toggle(size_t index) {
    if (index >= m_count)
        return false;

    GameEntry& e = m_entries[index];
    const uint64_t s2_id = pairedSwitch2FolderId(e.program_id);

    if (e.enabled) {
        const bool ok1 = removeSubsdkForId(e.program_id);
        const bool ok2 = (s2_id == 0) || removeSubsdkForId(s2_id);
        if (ok1 && ok2) {
            e.enabled = false;
            std::snprintf(m_status, sizeof(m_status),
                          "Removed libinject subsdk9 from %s (%016llx).",
                          e.name, static_cast<unsigned long long>(e.program_id));
            return true;
        }
        std::snprintf(m_status, sizeof(m_status), "Failed to remove subsdk9 for %016llx.",
                      static_cast<unsigned long long>(e.program_id));
        return false;
    }

    // Always write the embedded subsdk9 bundled inside mangohud-overlay.nro so
    // an older copy left at sdmc:/kaihen/libinject/subsdk9 can never shadow it.
    (void)kSourceSubsdkPath;
    (void)copyFile;
    const bool ok1 = installSubsdkForId(e.program_id);
    const bool ok2 = (s2_id == 0) || installSubsdkForId(s2_id);
    if (ok1 && ok2) {
        e.enabled = true;
        if (s2_id != 0) {
            std::snprintf(m_status, sizeof(m_status),
                          "Installed subsdk9 -> %016llx & %016llx (S1+S2 Edition)",
                          static_cast<unsigned long long>(e.program_id),
                          static_cast<unsigned long long>(s2_id));
        } else {
            std::snprintf(m_status, sizeof(m_status),
                          "Installed subsdk9 -> %016llx/exefs/subsdk9",
                          static_cast<unsigned long long>(e.program_id));
        }
        return true;
    }

    std::snprintf(m_status, sizeof(m_status), "Install failed for %016llx",
                  static_cast<unsigned long long>(e.program_id));
    return false;
}

int GamePicker::renderUi(float x, float y, float w, float h, bool focused,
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

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings;

    const char* title = focused
        ? "Per-Game Hooks [ACTIVE] (manual subsdk9)###GameHooks"
        : "Per-Game Hooks (manual subsdk9)###GameHooks";

    if (ImGui::Begin(title, nullptr, flags)) {
        ImGui::TextWrapped("%s", m_status);
        ImGui::Separator();

        if (m_count == 0) {
            ImGui::TextDisabled("No installed titles found.");
        } else {
            if (ImGui::BeginChild("##GameList", ImVec2(0, 0), false)) {
                for (size_t i = 0; i < m_count; ++i) {
                    const GameEntry& e = m_entries[i];
                    const bool is_sel = focused && (i == m_selected);
                    if (is_sel)
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.18f, 0.90f, 0.48f, 1.0f));

                    char line[160];
                    std::snprintf(line, sizeof(line), "%s [%s]  %s  (%016llx)##game_%zu",
                                  is_sel ? ">" : " ",
                                  e.enabled ? "ON " : "OFF",
                                  e.name,
                                  static_cast<unsigned long long>(e.program_id),
                                  i);
                    if (ImGui::Selectable(line, is_sel))
                        clicked = static_cast<int>(i);
                    if (allow_mouse_hover && ImGui::IsItemHovered()) {
                        if (out_hovered) *out_hovered = static_cast<int>(i);
                        if (out_hovered_y) *out_hovered_y = ImGui::GetItemRectMin().y;
                    }
                    if (is_sel) {
                        if (out_selected_y) *out_selected_y = ImGui::GetItemRectMin().y;
                        ImGui::SetScrollHereY(0.5f);
                        ImGui::PopStyleColor();
                    }
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();
    return clicked;
}

} // namespace mangohud
