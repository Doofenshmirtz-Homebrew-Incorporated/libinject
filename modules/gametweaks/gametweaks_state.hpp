// SPDX-License-Identifier: MIT
#pragma once

#include "../../include/libinject.h"
#include <stddef.h>
#include <stdint.h>

extern "C" int snprintf(char* out, size_t cap, const char* fmt, ...);

namespace gametweaks {

constexpr int    kMaxPatches     = 16;
constexpr int    kMaxPatchWrites = 8;
constexpr size_t kCheatBufSize   = 4096u;

struct PatchWrite {
    uint32_t mod_idx;
    uint64_t offset;
    uint8_t  patch_bytes[8];
    uint8_t  orig_bytes[8];
    uint8_t  len;
    bool     has_orig;
};

struct PatchEntry {
    char       name[48];
    PatchWrite writes[kMaxPatchWrites];
    int        write_count;
    bool       enabled;
};

struct State {
    uint64_t program_id;
    char     cfg_mod_id[24]; // "gt_<16hex>" = 19 chars, fits MangoHudCfgReq::mod_id[24]
    bool     cfg_loaded;

    int      present_interval; // -1=default, 0=uncapped, 1=60Hz, 2=30Hz
    uint32_t fps_cap;          // 0=off, 30, 40, 45, 60
    float    ft_history[120];

    // Patches / Cheats
    bool       patches_loaded;
    char       patch_source[96];
    char       patch_status[80];
    int        patch_count;
    PatchEntry patches[kMaxPatches];
    char       cheat_buf[kCheatBufSize];
};

extern State g;

void ensureTitleConfigLoaded(const LibInjectApi* api, uint64_t tid);
void drawFpsTab(const LibInjectApi* api, const OunceFrameInfo& fi);
void drawDisplayTab(const LibInjectApi* api, const OunceFrameInfo& fi);
void drawPatchesTab(const LibInjectApi* api, const OunceFrameInfo& fi);

} // namespace gametweaks
