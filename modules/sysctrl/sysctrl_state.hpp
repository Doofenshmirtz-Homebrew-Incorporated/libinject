// SPDX-License-Identifier: MIT
#pragma once

#include "../../include/libinject.h"
#include <stddef.h>
#include <stdint.h>

extern "C" int snprintf(char* out, size_t cap, const char* fmt, ...);

namespace sysctrl {

constexpr uint32_t kDirPageSize = 14u;
constexpr size_t   kViewBufSize = 2048u;

struct State {
    // Clocks & Thermals
    char     clk_status[80];
    uint32_t last_set_cpu;
    uint32_t last_set_gpu;
    uint32_t last_set_emc;

    // System & Services
    bool     brightness_loaded;
    float    brightness;
    bool     lfs_loaded;
    uint32_t lfs_mask;
    char     svc_status[80];
    int      power_confirm_action; // -1 = none, 0/1/2 = OuncePowerAction awaiting 2nd click

    // SD Logs & Files (SDMC read-only)
    char            cur_dir[96];
    uint32_t        dir_offset;
    uint32_t        dir_total;
    int32_t         dir_count;
    bool            dir_loaded;
    OunceSdDirEntry dir_entries[kDirPageSize];

    char     view_path[96];
    uint64_t view_offset;
    uint64_t view_file_size;
    int32_t  view_len;
    bool     view_active;
    char     view_buf[kViewBufSize];
};

extern State g;

inline size_t scLen(const char* s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

inline void scCopy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

inline void scJoinPath(char* dst, size_t cap, const char* dir, const char* name) {
    if (!dst || cap == 0) return;
    const size_t dlen = scLen(dir);
    if (dlen == 0 || (dlen == 1 && dir[0] == '/')) {
        snprintf(dst, cap, "/%s", name ? name : "");
    } else {
        snprintf(dst, cap, "%s/%s", dir, name ? name : "");
    }
}

void drawClocksTab(const LibInjectApi* api);
void drawSystemTab(const LibInjectApi* api);
void drawSdLogsTab(const LibInjectApi* api);

} // namespace sysctrl
