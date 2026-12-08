// SPDX-License-Identifier: MIT
#include "gametweaks_state.hpp"

namespace gametweaks {

namespace {

struct MemoryInfo {
    uint64_t addr;
    uint64_t size;
    uint32_t type;
    uint32_t attr;
    uint32_t perm;
    uint32_t device_refcount;
    uint32_t ipc_refcount;
    uint32_t padding;
};

bool isReadableRange(uint64_t addr, size_t len) {
    MemoryInfo mi{};
    register uint64_t x0 asm("x0") = reinterpret_cast<uint64_t>(&mi);
    register uint64_t x1 asm("x1");
    register uint64_t x2 asm("x2") = addr;
    __asm__ volatile("svc 0x6" : "+r"(x0), "=r"(x1), "+r"(x2) : : "memory");
    (void)x1;
    if (static_cast<uint32_t>(x0) != 0) return false;
    if ((mi.type & 0xFFu) == 0 || (mi.perm & 1u) == 0) return false;
    return addr >= mi.addr && (addr + len) <= (mi.addr + mi.size);
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

const char* skipWs(const char* p) {
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

bool parseHexU64(const char** pp, uint64_t* out) {
    const char* p = skipWs(*pp);
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    uint64_t v = 0;
    int digits = 0;
    while (hexVal(*p) >= 0) {
        v = (v << 4) | static_cast<uint64_t>(hexVal(*p));
        ++p;
        ++digits;
    }
    if (digits == 0) return false;
    *pp = p;
    *out = v;
    return true;
}

// Parses INI patch files of the form:
//   [Patch Name]
//   0x123450 = 1F2003D5
//   1:0x4000 = 00008052
void parsePatchText(const char* text) {
    g.patch_count = 0;
    PatchEntry* cur = nullptr;

    const char* p = text;
    while (*p) {
        const char* line_start = p;
        while (*p && *p != '\n' && *p != '\r') ++p;
        const char* line_end = p;
        while (*p == '\r' || *p == '\n') ++p;

        const char* s = skipWs(line_start);
        if (s >= line_end || *s == '#' || *s == ';')
            continue;

        if (*s == '[') {
            if (g.patch_count >= kMaxPatches) {
                cur = nullptr;
                continue;
            }
            ++s;
            PatchEntry& e = g.patches[g.patch_count];
            e.write_count = 0;
            e.enabled     = false;
            size_t ni = 0;
            while (s < line_end && *s != ']' && ni + 1 < sizeof(e.name)) {
                e.name[ni++] = *s++;
            }
            e.name[ni] = '\0';
            if (ni > 0) {
                cur = &g.patches[g.patch_count++];
            }
            continue;
        }

        if (!cur || cur->write_count >= kMaxPatchWrites)
            continue;

        uint32_t mod_idx = 0;
        uint64_t off = 0;
        const char* q = s;
        // Optional "<mod_idx>:" prefix before hex offset.
        if (q[0] >= '0' && q[0] <= '9' && q + 1 < line_end && q[1] == ':') {
            mod_idx = static_cast<uint32_t>(q[0] - '0');
            q += 2;
        }
        if (!parseHexU64(&q, &off))
            continue;
        q = skipWs(q);
        if (q >= line_end || *q != '=')
            continue;
        ++q;
        q = skipWs(q);

        PatchWrite& w = cur->writes[cur->write_count];
        w.mod_idx  = mod_idx;
        w.offset   = off;
        w.len      = 0;
        w.has_orig = false;

        while (q + 1 < line_end && w.len < 8) {
            if (*q == ' ' || *q == '\t') { ++q; continue; }
            const int hi = hexVal(q[0]);
            const int lo = hexVal(q[1]);
            if (hi < 0 || lo < 0) break;
            w.patch_bytes[w.len++] = static_cast<uint8_t>((hi << 4) | lo);
            q += 2;
        }
        if (w.len > 0) {
            ++cur->write_count;
        }
    }
}

void loadPatchesForTitle(const LibInjectApi* api, uint64_t tid) {
    g.patches_loaded  = true;
    g.patch_count     = 0;
    g.patch_source[0] = '\0';
    g.patch_status[0] = '\0';
    if (!api->ctrl.sd_read_text || tid == 0)
        return;

    // 1. Primary path: sdmc:/kaihen/cheats/<16-hex-tid>.ini
    char path[96];
    snprintf(path, sizeof(path), "/kaihen/cheats/%016llx.ini",
             static_cast<unsigned long long>(tid));
    uint64_t fsz = 0;
    int32_t got = api->ctrl.sd_read_text(path, 0, g.cheat_buf, sizeof(g.cheat_buf), &fsz);
    if (got > 0) {
        snprintf(g.patch_source, sizeof(g.patch_source), "%s", path);
        parsePatchText(g.cheat_buf);
        snprintf(g.patch_status, sizeof(g.patch_status), "Loaded %d patches", g.patch_count);
        return;
    }

    // 2. Fallback read-only check: sdmc:/atmosphere/contents/<tid>/cheats/ (first .txt/.ini)
    if (api->ctrl.sd_list_dir) {
        snprintf(path, sizeof(path), "/atmosphere/contents/%016llx/cheats",
                 static_cast<unsigned long long>(tid));
        OunceSdDirEntry entries[4]{};
        uint32_t total = 0;
        const int32_t n = api->ctrl.sd_list_dir(path, 0, entries, 4, &total);
        for (int32_t i = 0; i < n; ++i) {
            if (entries[i].is_dir) continue;
            char fpath[160];
            snprintf(fpath, sizeof(fpath), "%s/%.63s", path, entries[i].name);
            got = api->ctrl.sd_read_text(fpath, 0, g.cheat_buf, sizeof(g.cheat_buf), &fsz);
            if (got > 0) {
                snprintf(g.patch_source, sizeof(g.patch_source), "%.95s", fpath);
                parsePatchText(g.cheat_buf);
                snprintf(g.patch_status, sizeof(g.patch_status), "Loaded %d patches", g.patch_count);
                return;
            }
        }
    }

    snprintf(g.patch_status, sizeof(g.patch_status),
             "No cheat file at /kaihen/cheats/%016llx.ini",
             static_cast<unsigned long long>(tid));
}

bool togglePatch(const LibInjectApi* api, PatchEntry& patch, bool enable) {
    if (!api->hook.write_code || !api->sys.get_module_info)
        return false;

    for (int i = 0; i < patch.write_count; ++i) {
        PatchWrite& w = patch.writes[i];
        uintptr_t base = 0;
        if (!api->sys.get_module_info(w.mod_idx, &base, nullptr, nullptr) || base == 0)
            return false;
        const uintptr_t addr = base + static_cast<uintptr_t>(w.offset);
        if (!isReadableRange(addr, w.len))
            return false;

        if (enable) {
            if (!w.has_orig) {
                const uint8_t* src = reinterpret_cast<const uint8_t*>(addr);
                for (uint8_t b = 0; b < w.len; ++b)
                    w.orig_bytes[b] = src[b];
                w.has_orig = true;
            }
            if (api->hook.write_code(addr, w.patch_bytes, w.len) != 0)
                return false;
        } else {
            if (!w.has_orig)
                return false;
            if (api->hook.write_code(addr, w.orig_bytes, w.len) != 0)
                return false;
        }
    }
    patch.enabled = enable;
    return true;
}

} // namespace

void drawPatchesTab(const LibInjectApi* api, const OunceFrameInfo& fi) {
    if (!g.patches_loaded && fi.program_id != 0)
        loadPatchesForTitle(api, fi.program_id);

    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Per-Game Code Patches (SDMC Read-Only)");
    if (api->ui.small_button("Reload Cheats")) {
        loadPatchesForTitle(api, fi.program_id);
    }
    if (g.patch_source[0]) {
        api->ui.same_line(0.0f, 8.0f);
        api->ui.text_disabled("%s", g.patch_source);
    }
    api->ui.separator();

    if (g.patch_count == 0) {
        api->ui.text_disabled("%s", g.patch_status[0] ? g.patch_status : "No patches loaded.");
        api->ui.spacing();
        api->ui.text_disabled("Format: [Patch Name]");
        api->ui.text_disabled("        0xOFFSET = HEXBYTES  (e.g. 1F2003D5)");
        return;
    }

    for (int i = 0; i < g.patch_count; ++i) {
        PatchEntry& p = g.patches[i];
        bool v = p.enabled;
        char lbl[64];
        snprintf(lbl, sizeof(lbl), "%s (%d)##p%d", p.name, p.write_count, i);
        if (api->ui.checkbox(lbl, &v)) {
            if (togglePatch(api, p, v)) {
                snprintf(g.patch_status, sizeof(g.patch_status),
                         "%s: %s", p.name, v ? "ENABLED" : "RESTORED");
            } else {
                snprintf(g.patch_status, sizeof(g.patch_status),
                         "%s: write_code failed", p.name);
            }
        }
    }

    if (g.patch_status[0]) {
        api->ui.spacing();
        api->ui.text_disabled("%s", g.patch_status);
    }
}

} // namespace gametweaks
