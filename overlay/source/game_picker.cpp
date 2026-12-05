// SPDX-License-Identifier: MIT
#include "game_picker.hpp"

#include "imgui.h"
#include <switch.h>
#include <dirent.h>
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

// The game loads dst_path as code, so a partial file must never sit there:
// write "<dst>.tmp" in full, then swap it in.
bool writeEmbeddedSubsdk(const char* dst_path) {
    const size_t sz = static_cast<size_t>(g_embedded_subsdk9_end - g_embedded_subsdk9);
    char tmp_path[160];
    const int len = std::snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", dst_path);
    if (len <= 0 || static_cast<size_t>(len) >= sizeof(tmp_path))
        return false;
    std::FILE* dst = std::fopen(tmp_path, "wb");
    if (!dst)
        return false;
    const bool written = std::fwrite(g_embedded_subsdk9, 1, sz, dst) == sz;
    if (std::fclose(dst) != 0 || !written) {
        std::remove(tmp_path);
        return false;
    }
    std::remove(dst_path); // rename does not replace an existing file on the SD card
    if (std::rename(tmp_path, dst_path) != 0) {
        std::remove(tmp_path);
        return false;
    }
    return true;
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

void makeTargetPaths(uint64_t program_id, bool is_backup,
                     char* dir_root, size_t r_sz,
                     char* dir_title, size_t t_sz,
                     char* dir_exefs, size_t e_sz,
                     char* file_subsdk, size_t f_sz) {
    const char* root = is_backup ? "sdmc:/kaihen/mods" : "sdmc:/kaihen/contents";
    std::snprintf(dir_root,    r_sz, "%s", root);
    std::snprintf(dir_title,   t_sz, "%s/%016llx",
                  root, static_cast<unsigned long long>(program_id));
    std::snprintf(dir_exefs,   e_sz, "%s/%016llx/exefs",
                  root, static_cast<unsigned long long>(program_id));
    std::snprintf(file_subsdk, f_sz, "%s/%016llx/exefs/subsdk9",
                  root, static_cast<unsigned long long>(program_id));
}

bool installSubsdkForId(uint64_t folder_id, bool is_backup = false) {
    char d_root[64], d_title[96], d_exefs[112], dst[128];
    makeTargetPaths(folder_id, is_backup,
                    d_root,  sizeof(d_root),
                    d_title, sizeof(d_title),
                    d_exefs, sizeof(d_exefs),
                    dst,     sizeof(dst));
    ensureDir("sdmc:/kaihen");
    ensureDir(d_root);
    ensureDir(d_title);
    ensureDir(d_exefs);
    return writeEmbeddedSubsdk(dst);
}

bool removeSubsdkForId(uint64_t folder_id, bool is_backup = false) {
    char d1[64], d2[96], d3[112], dst[128];
    makeTargetPaths(folder_id, is_backup, d1, sizeof(d1), d2, sizeof(d2), d3, sizeof(d3), dst, sizeof(dst));
    if (!fileExists(dst))
        return true;
    return std::remove(dst) == 0;
}

uint64_t readProgramIdFromNpdm(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return 0;
    uint8_t hdr[0x80];
    if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        std::fclose(f);
        return 0;
    }
    uint32_t magic = 0, aci_off = 0;
    std::memcpy(&magic, hdr, 4);
    std::memcpy(&aci_off, hdr + 0x70, 4);
    if (magic != 0x4154454Du || aci_off < 0x80 || aci_off > 0x10000) {
        std::fclose(f);
        return 0;
    }
    if (std::fseek(f, static_cast<long>(aci_off), SEEK_SET) != 0) {
        std::fclose(f);
        return 0;
    }
    uint8_t aci[0x20];
    if (std::fread(aci, 1, sizeof(aci), f) != sizeof(aci)) {
        std::fclose(f);
        return 0;
    }
    std::fclose(f);
    uint32_t aci_magic = 0;
    uint64_t tid = 0;
    std::memcpy(&aci_magic, aci, 4);
    std::memcpy(&tid, aci + 0x10, 8);
    return (aci_magic == 0x30494341u) ? tid : 0;
}

bool readNameFromNacp(const char* path, char* out, size_t out_sz) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    NacpLanguageEntry lang{};
    bool found = false;
    for (int i = 0; i < 16; ++i) {
        if (std::fread(&lang, 1, sizeof(lang), f) != sizeof(lang))
            break;
        if (lang.name[0] != '\0') {
            // name is a fixed field read from the file and need not end in
            // NUL; a long name is cut to fit out.
            if (out_sz == 0) break;
            size_t n = strnlen(lang.name, sizeof(lang.name));
            if (n > out_sz - 1) n = out_sz - 1;
            std::memcpy(out, lang.name, n);
            out[n] = '\0';
            found = true;
            break;
        }
    }
    std::fclose(f);
    return found;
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
            makeTargetPaths(base_id, false, d1, sizeof(d1), d2, sizeof(d2), d3, sizeof(d3), dst, sizeof(dst));
            bool enabled = fileExists(dst);
            const uint64_t s2_id = pairedSwitch2FolderId(base_id);
            if (!enabled && s2_id != 0) {
                makeTargetPaths(s2_id, false, d1, sizeof(d1), d2, sizeof(d2), d3, sizeof(d3), dst, sizeof(dst));
                enabled = fileExists(dst);
            }
            e.enabled = enabled;
            e.is_backup = false;
            ++m_count;
        }
    }

    nsExit();

    // Also scan sdmc:/backups/<game>/game{,/program1}/exefs/main.npdm for nup-loader backups.
    auto addBackupProg = [&](const char* folder, const char* prog_dir, const char* tag) {
        if (m_count >= kMaxGames) return;
        char npdm[384];
        std::snprintf(npdm, sizeof(npdm), "%s/exefs/main.npdm", prog_dir);
        const uint64_t tid = readProgramIdFromNpdm(npdm);
        if (tid == 0) return;
        for (size_t k = 0; k < m_count; ++k) {
            if (m_entries[k].is_backup && m_entries[k].program_id == tid)
                return;
        }
        char base_name[72];
        char nacp[384];
        std::snprintf(nacp, sizeof(nacp), "%s/control.nacp", prog_dir);
        if (!readNameFromNacp(nacp, base_name, sizeof(base_name)))
            std::snprintf(base_name, sizeof(base_name), "%.71s", folder);
        GameEntry& e = m_entries[m_count];
        e.program_id = tid;
        e.is_backup = true;
        std::snprintf(e.name, sizeof(e.name), "%.75s [%s]", base_name, tag);
        char d1[64], d2[96], d3[112], dst[128];
        makeTargetPaths(tid, true, d1, sizeof(d1), d2, sizeof(d2), d3, sizeof(d3), dst, sizeof(dst));
        e.enabled = fileExists(dst);
        ++m_count;
    };

    if (DIR* dir = opendir("sdmc:/backups")) {
        while (struct dirent* ent = readdir(dir)) {
            if (ent->d_name[0] == '.') continue;
            char prog0[320], prog1[340];
            std::snprintf(prog0, sizeof(prog0), "sdmc:/backups/%s/game", ent->d_name);
            std::snprintf(prog1, sizeof(prog1), "sdmc:/backups/%s/game/program1", ent->d_name);
            addBackupProg(ent->d_name, prog0, "Backup");
            addBackupProg(ent->d_name, prog1, "S2E Backup");
        }
        closedir(dir);
    }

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
    const uint64_t s2_id = e.is_backup ? 0 : pairedSwitch2FolderId(e.program_id);

    if (e.enabled) {
        const bool ok1 = removeSubsdkForId(e.program_id, e.is_backup);
        const bool ok2 = (s2_id == 0) || removeSubsdkForId(s2_id, false);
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

    // Always write the embedded subsdk9 bundled inside libinject-manager.nro so
    // an older copy left on SD can never shadow it.
    (void)kSourceSubsdkPath;
    (void)copyFile;
    const bool ok1 = installSubsdkForId(e.program_id, e.is_backup);
    const bool ok2 = (s2_id == 0) || installSubsdkForId(s2_id, false);
    if (ok1 && ok2) {
        e.enabled = true;
        if (e.is_backup) {
            std::snprintf(m_status, sizeof(m_status),
                          "Installed subsdk9 -> /kaihen/mods/%016llx/exefs/subsdk9",
                          static_cast<unsigned long long>(e.program_id));
        } else if (s2_id != 0) {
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
