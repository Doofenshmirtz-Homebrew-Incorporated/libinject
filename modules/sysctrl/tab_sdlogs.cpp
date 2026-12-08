// SPDX-License-Identifier: MIT
#include "sysctrl_state.hpp"

namespace sysctrl {

namespace {

void reloadDir(const LibInjectApi* api, uint32_t new_offset) {
    g.dir_offset = new_offset;
    g.dir_total  = 0;
    g.dir_count  = 0;
    g.dir_loaded = true;
    if (!api->ctrl.sd_list_dir)
        return;
    g.dir_count = api->ctrl.sd_list_dir(
        g.cur_dir, g.dir_offset, g.dir_entries, kDirPageSize, &g.dir_total);
}

void navigateTo(const LibInjectApi* api, const char* path) {
    scCopy(g.cur_dir, sizeof(g.cur_dir), path);
    g.view_active = false;
    reloadDir(api, 0u);
}

void loadFileSlice(const LibInjectApi* api, uint64_t offset) {
    g.view_offset = offset;
    g.view_len    = 0;
    g.view_buf[0] = '\0';
    if (!api->ctrl.sd_read_text)
        return;
    uint64_t fsz = 0;
    const int32_t got = api->ctrl.sd_read_text(
        g.view_path, offset, g.view_buf, sizeof(g.view_buf), &fsz);
    g.view_file_size = fsz;
    if (got > 0) {
        g.view_len = got;
        if (static_cast<size_t>(got) < sizeof(g.view_buf))
            g.view_buf[got] = '\0';
        else
            g.view_buf[sizeof(g.view_buf) - 1] = '\0';
    }
}

void openFileTail(const LibInjectApi* api, const char* path) {
    scCopy(g.view_path, sizeof(g.view_path), path);
    g.view_active = true;
    loadFileSlice(api, 0u);
    if (g.view_file_size > kViewBufSize - 1u) {
        loadFileSlice(api, g.view_file_size - (kViewBufSize - 1u));
    }
}

void drawTextLines(const LibInjectApi* api, const char* buf) {
    char line[96];
    const char* p = buf;
    int shown = 0;
    while (*p && shown < 18) {
        size_t len = 0;
        while (p[len] && p[len] != '\n' && p[len] != '\r' && len + 1 < sizeof(line)) {
            char c = p[len];
            line[len] = (c >= 0x20 && c <= 0x7E) ? c : '.';
            ++len;
        }
        line[len] = '\0';
        api->ui.text("%s", line);
        ++shown;
        p += len;
        while (*p == '\r') ++p;
        if (*p == '\n') ++p;
    }
}

} // namespace

void drawSdLogsTab(const LibInjectApi* api) {
    if (!g.cur_dir[0])
        scCopy(g.cur_dir, sizeof(g.cur_dir), "/kaihen/logs");
    if (!g.dir_loaded)
        reloadDir(api, 0u);

    // Quick-jump bar (SDMC read-only only)
    if (api->ui.small_button("/kaihen/logs")) navigateTo(api, "/kaihen/logs");
    api->ui.same_line(0.0f, 4.0f);
    if (api->ui.small_button("/kaihen/config")) navigateTo(api, "/kaihen/config");
    api->ui.same_line(0.0f, 4.0f);
    if (api->ui.small_button("/kaihen")) navigateTo(api, "/kaihen");
    api->ui.same_line(0.0f, 4.0f);
    if (api->ui.small_button("/switch")) navigateTo(api, "/switch");

    api->ui.separator();

    if (g.view_active) {
        api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "SD Read-Only: %s", g.view_path);
        if (api->ui.small_button("Back")) {
            g.view_active = false;
            return;
        }
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("Prev")) {
            const uint64_t step = kViewBufSize - 128u;
            loadFileSlice(api, g.view_offset > step ? (g.view_offset - step) : 0u);
        }
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("Next")) {
            const uint64_t next = g.view_offset + (kViewBufSize - 128u);
            if (next < g.view_file_size) loadFileSlice(api, next);
        }
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("Tail")) {
            const uint64_t tail = (g.view_file_size > kViewBufSize - 1u)
                                      ? (g.view_file_size - (kViewBufSize - 1u))
                                      : 0u;
            loadFileSlice(api, tail);
        }
        api->ui.same_line(0.0f, 8.0f);
        api->ui.text_disabled("%llu / %llu B",
                              (unsigned long long)g.view_offset,
                              (unsigned long long)g.view_file_size);
        api->ui.separator();
        if (g.view_len > 0)
            drawTextLines(api, g.view_buf);
        else
            api->ui.text_disabled("(empty or unreadable)");
        return;
    }

    // Directory listing view
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "sdmc:%s (%u items)",
                         g.cur_dir, (unsigned)g.dir_total);

    if (api->ui.small_button("Up")) {
        size_t len = scLen(g.cur_dir);
        while (len > 1 && g.cur_dir[len - 1] != '/') --len;
        if (len > 1) g.cur_dir[len - 1] = '\0';
        else scCopy(g.cur_dir, sizeof(g.cur_dir), "/");
        reloadDir(api, 0u);
    }
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button("Refresh")) {
        reloadDir(api, g.dir_offset);
    }
    if (g.dir_offset > 0u) {
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("< Prev")) {
            reloadDir(api, g.dir_offset >= kDirPageSize ? (g.dir_offset - kDirPageSize) : 0u);
        }
    }
    if (g.dir_offset + kDirPageSize < g.dir_total) {
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("Next >")) {
            reloadDir(api, g.dir_offset + kDirPageSize);
        }
    }

    api->ui.separator();
    if (g.dir_count < 0) {
        api->ui.text_disabled("SDMC unavailable (libinject-plugin offline?)");
        return;
    }
    if (g.dir_count == 0) {
        api->ui.text_disabled("(empty directory)");
        return;
    }

    for (int32_t i = 0; i < g.dir_count; ++i) {
        const OunceSdDirEntry& e = g.dir_entries[i];
        char btn[88];
        if (e.is_dir) {
            snprintf(btn, sizeof(btn), "[DIR] %s##d%d", e.name, (int)i);
        } else {
            snprintf(btn, sizeof(btn), "%s (%llu B)##f%d",
                     e.name, (unsigned long long)e.size, (int)i);
        }
        if (api->ui.small_button(btn)) {
            char next_path[96];
            scJoinPath(next_path, sizeof(next_path), g.cur_dir, e.name);
            if (e.is_dir)
                navigateTo(api, next_path);
            else
                openFileTail(api, next_path);
            break;
        }
    }
}

} // namespace sysctrl
