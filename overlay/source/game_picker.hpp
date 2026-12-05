// SPDX-License-Identifier: MIT
// Installed Switch / Switch 2 game picker & subsdk9 installer for MangoHud.
#pragma once

#include <cstddef>
#include <cstdint>

namespace mangohud {

struct GameEntry {
    uint64_t program_id = 0; // Base program ID (installed) or exact program ID (backup)
    char     name[96] = {};
    bool     enabled = false; // true if subsdk9 is installed for this entry
    bool     is_backup = false; // true -> sdmc:/kaihen/mods/<tid>/exefs/subsdk9 (nup-loader)
};

class GamePicker {
public:
    static constexpr size_t kMaxGames = 128;

    /// Scans installed titles via ns and checks which have MangoHud subsdk9 installed.
    void refresh();

    /// Copies or removes sdmc:/kaihen/libinject/subsdk9 for entries[index].
    /// Returns true on success and updates status_line().
    bool toggle(size_t index);

    void moveSelection(int delta);
    size_t selected() const { return m_selected; }
    size_t count() const { return m_count; }
    const GameEntry& entry(size_t i) const { return m_entries[i]; }
    const char* statusLine() const { return m_status; }

    /// Draws the Dear ImGui game picker panel inside the given rect.
    /// Returns clicked row index (>= 0) on mouse click, else -1.
    /// Optionally reports the mouse-hovered row index and screen Y coordinates
    /// of the hovered/selected rows for anchoring info popups.
    int renderUi(float x, float y, float w, float h, bool focused,
                 bool allow_mouse_hover = false,
                 int* out_hovered = nullptr,
                 float* out_hovered_y = nullptr,
                 float* out_selected_y = nullptr) const;

private:
    GameEntry m_entries[kMaxGames] = {};
    size_t    m_count = 0;
    size_t    m_selected = 0;
    char      m_status[160] = "Press A to install/remove libinject subsdk9 per game.";
};

} // namespace mangohud
