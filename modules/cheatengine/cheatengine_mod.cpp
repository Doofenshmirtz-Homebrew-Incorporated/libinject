// SPDX-License-Identifier: MIT
// libinject module: a cheat-engine-style in-game memory viewer/editor.
//
// Drop-in /kaihen/modules/cheatengine.nso, loaded by libinject's subsdk9.
// It adds a "Cheat Engine" tab to the Base Hub with:
//   - a module list (bases, from api->sys.get_module_info)
//   - an address bar with an on-screen hex keypad (the ABI ui table has no
//     text input) and module-relative "goto"
//   - a 16x16 hex + ASCII memory dump, reads guarded by svcQueryMemory so an
//     unmapped page is shown as "??" instead of faulting the game
//   - a region-info line (perm/type/size) for the current address
//   - a byte editor: direct store when the region is writable, otherwise a
//     hint to use a code patch (api->hook.write_code)
//
// Freestanding (-nostdlib): the only dynamic import is weak libinjectGetApi;
// svcQueryMemory is an inline stub so the module never pulls in libnx.
#include "../../include/libinject.h"

#include <stdint.h>
#include <stddef.h>

extern "C" int snprintf(char* out, size_t cap, const char* fmt, ...);

namespace {

// --- Inline SVC: QueryMemory (svc 0x06). Kernel ABI: x0=MemoryInfo* out,
// x2=addr; out w0=result, x1=PageInfo (ignored). Matches libnx svcQueryMemory. ---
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

constexpr uint32_t kMemTypeMask = 0xFFu; // low 8 bits of MemoryInfo.type = state
constexpr uint32_t kPermRead    = 1u;    // Permission bit 0
constexpr uint32_t kPermWrite   = 2u;    // Permission bit 1

uint32_t queryMemory(MemoryInfo* mi, uint64_t addr) {
    register uint64_t x0 asm("x0") = reinterpret_cast<uint64_t>(mi);
    register uint64_t x1 asm("x1");
    register uint64_t x2 asm("x2") = addr;
    __asm__ volatile("svc 0x6" : "+r"(x0), "=r"(x1), "+r"(x2) : : "memory");
    (void)x1;
    return static_cast<uint32_t>(x0);
}

// Colors (0xRRGGBB split into floats for ui.text_colored).
struct Col { float r, g, b; };
constexpr Col kAddr  = {0.55f, 0.80f, 1.00f};
constexpr Col kAscii = {0.76f, 0.76f, 0.76f};
constexpr Col kWarn  = {1.00f, 0.55f, 0.33f};
constexpr Col kOk    = {0.18f, 0.72f, 0.45f};

constexpr int kRows = 16;
constexpr int kCols = 16;

struct State {
    uint64_t addr     = 0;        // top-left address of the dump
    uint64_t edit     = 0;        // pending address in the hex keypad
    int      mod_sel  = 0;        // selected module in the combo
    int      wr_val   = 0;        // byte value to write (0..255)
    bool     follow_mod = true;   // keep addr module-relative label
};

State g;

// A readable snapshot of the mapping that contains `addr`.
struct Region {
    bool     valid = false;
    bool     readable = false;
    bool     writable = false;
    uint64_t base = 0, size = 0;
    uint32_t type = 0, perm = 0;
};

Region regionOf(uint64_t addr) {
    Region r;
    MemoryInfo mi;
    if (queryMemory(&mi, addr) != 0)
        return r;
    r.valid    = true;
    r.base     = mi.addr;
    r.size     = mi.size;
    r.type     = mi.type & kMemTypeMask;
    r.perm     = mi.perm;
    r.readable = (r.type != 0) && (mi.perm & kPermRead);
    r.writable = (r.type != 0) && (mi.perm & kPermWrite);
    return r;
}

bool inRange(const Region& r, uint64_t a, uint64_t len) {
    return r.valid && r.readable && a >= r.base && (a + len) <= (r.base + r.size);
}

char hexNib(uint32_t v) { return (v < 10) ? char('0' + v) : char('a' + v - 10); }

// Module combo: labels are "#i base" strings held in a static buffer.
constexpr int kMaxMods = 24;
char g_mod_labels[kMaxMods][40];
const char* g_mod_ptrs[kMaxMods];
uintptr_t g_mod_bases[kMaxMods];
int g_mod_count = 0;

void refreshModules(const LibInjectApi* api) {
    const uint32_t n = api->sys.get_module_count ? api->sys.get_module_count() : 0;
    g_mod_count = 0;
    for (uint32_t i = 0; i < n && g_mod_count < kMaxMods; i++) {
        uintptr_t base = 0;
        uint32_t nsyms = 0;
        bool has_hash = false;
        if (!api->sys.get_module_info(i, &base, &nsyms, &has_hash))
            continue;
        snprintf(g_mod_labels[g_mod_count], sizeof(g_mod_labels[0]),
                 "#%u  %lx (%u sym)", (unsigned)i, (unsigned long)base, (unsigned)nsyms);
        g_mod_ptrs[g_mod_count]  = g_mod_labels[g_mod_count];
        g_mod_bases[g_mod_count] = base;
        g_mod_count++;
    }
    if (g.mod_sel >= g_mod_count) g.mod_sel = 0;
}

void drawKeypad(const LibInjectApi* api) {
    const OunceImGuiTable& ui = api->ui;
    char line[32];
    snprintf(line, sizeof(line), "edit: %016lx", (unsigned long)g.edit);
    ui.text_colored(kAddr.r, kAddr.g, kAddr.b, 1.0f, "%s", line);

    for (uint32_t n = 0; n < 16; n++) {
        char lbl[2] = {hexNib(n), 0};
        if (ui.small_button(lbl))
            g.edit = (g.edit << 4) | n;
        if ((n & 7u) != 7u) ui.same_line(0.0f, 4.0f);
    }
    if (ui.small_button("<-")) g.edit >>= 4;
    ui.same_line(0.0f, 6.0f);
    if (ui.small_button("clr")) g.edit = 0;
    ui.same_line(0.0f, 6.0f);
    if (ui.small_button("here")) g.edit = g.addr;
    ui.same_line(0.0f, 6.0f);
    if (ui.button("GO", 0.0f, 0.0f)) g.addr = g.edit;
}

void drawDump(const LibInjectApi* api) {
    const OunceImGuiTable& ui = api->ui;
    const Region reg = regionOf(g.addr);

    char info[96];
    if (!reg.valid) {
        snprintf(info, sizeof(info), "address not mapped");
        ui.text_colored(kWarn.r, kWarn.g, kWarn.b, 1.0f, "%s", info);
    } else {
        snprintf(info, sizeof(info), "region %lx + %lx  type=0x%x perm=%c%c%c",
                 (unsigned long)reg.base, (unsigned long)reg.size, (unsigned)reg.type,
                 (reg.perm & kPermRead) ? 'r' : '-',
                 (reg.perm & kPermWrite) ? 'w' : '-',
                 (reg.perm & 4u) ? 'x' : '-');
        ui.text_colored(kAscii.r, kAscii.g, kAscii.b, 1.0f, "%s", info);
    }
    ui.separator();

    for (int row = 0; row < kRows; row++) {
        const uint64_t rowAddr = g.addr + uint64_t(row * kCols);
        char buf[16 * 3 + 20];
        int p = snprintf(buf, sizeof(buf), "%012lx ", (unsigned long)rowAddr);
        const Region rr = regionOf(rowAddr);
        const bool ok = inRange(rr, rowAddr, kCols);
        char ascii[kCols + 1];
        for (int c = 0; c < kCols; c++) {
            if (ok) {
                const uint8_t v = *reinterpret_cast<volatile uint8_t*>(uintptr_t(rowAddr + c));
                buf[p++] = ' ';
                buf[p++] = hexNib(v >> 4);
                buf[p++] = hexNib(v & 0xF);
                ascii[c] = (v >= 0x20 && v < 0x7f) ? char(v) : '.';
            } else {
                buf[p++] = ' '; buf[p++] = '?'; buf[p++] = '?';
                ascii[c] = '.';
            }
        }
        buf[p] = 0;
        ascii[kCols] = 0;
        ui.text("%s", buf);
        ui.same_line(0.0f, 10.0f);
        ui.text_colored(kAscii.r, kAscii.g, kAscii.b, 1.0f, "%s", ascii);
    }
}

void drawNav(const LibInjectApi* api) {
    const OunceImGuiTable& ui = api->ui;
    if (g_mod_count > 0) {
        if (ui.combo("module", &g.mod_sel, g_mod_ptrs, g_mod_count)) {
            g.addr = g_mod_bases[g.mod_sel];
            g.edit = g.addr;
        }
        ui.same_line(0.0f, 8.0f);
        if (ui.small_button("base")) { g.addr = g_mod_bases[g.mod_sel]; g.edit = g.addr; }
    }
    if (ui.small_button("-page")) g.addr -= kRows * kCols;
    ui.same_line(0.0f, 4.0f);
    if (ui.small_button("-row"))  g.addr -= kCols;
    ui.same_line(0.0f, 4.0f);
    if (ui.small_button("+row"))  g.addr += kCols;
    ui.same_line(0.0f, 4.0f);
    if (ui.small_button("+page")) g.addr += kRows * kCols;
    ui.same_line(0.0f, 10.0f);
    if (ui.small_button("-0x1000")) g.addr -= 0x1000;
    ui.same_line(0.0f, 4.0f);
    if (ui.small_button("+0x1000")) g.addr += 0x1000;
}

void drawEditor(const LibInjectApi* api) {
    const OunceImGuiTable& ui = api->ui;
    const Region reg = regionOf(g.addr);
    ui.slider_int("byte @ addr", &g.wr_val, 0, 255);
    if (ui.button("write byte", 0.0f, 0.0f)) {
        if (reg.writable) {
            *reinterpret_cast<volatile uint8_t*>(uintptr_t(g.addr)) = uint8_t(g.wr_val);
            api->sys.log("cheat", "wrote %02x -> %lx", (unsigned)g.wr_val, (unsigned long)g.addr);
        } else {
            api->sys.log("cheat", "addr %lx not writable (code? use a patch)", (unsigned long)g.addr);
        }
    }
    ui.same_line(0.0f, 8.0f);
    if (reg.writable) ui.text_colored(kOk.r, kOk.g, kOk.b, 1.0f, "writable");
    else              ui.text_colored(kWarn.r, kWarn.g, kWarn.b, 1.0f, "read-only");
}

void onInit(const OunceOverlayApi* api, void*) {
    refreshModules(api);
    if (g_mod_count > 0) { g.addr = g_mod_bases[0]; g.edit = g.addr; }
    api->sys.log("cheat", "Cheat Engine ready (%d modules)", g_mod_count);
}

void onDrawEntry(const OunceOverlayApi* api, void*) {
    const OunceImGuiTable& ui = api->ui;
    if (ui.small_button("refresh modules")) refreshModules(api);
    ui.separator();
    if (ui.collapsing_header("Navigate", true)) drawNav(api);
    if (ui.collapsing_header("Address (hex keypad)", true)) drawKeypad(api);
    ui.separator();
    drawDump(api);
    ui.separator();
    if (ui.collapsing_header("Edit", false)) drawEditor(api);
}

} // namespace

extern "C" void libinjectModMain(const LibInjectApi* api) {
    if (!api) return;
    OunceOverlayEntryDesc d = {};
    d.struct_size   = sizeof(d);
    d.id            = "cheatengine";
    d.title         = "Cheat Engine";
    d.version       = "0.1";
    d.author        = "nup";
    d.sort_order    = 10;
    d.on_init       = onInit;
    d.on_draw_entry = onDrawEntry;
    api->register_entry(&d);
}
