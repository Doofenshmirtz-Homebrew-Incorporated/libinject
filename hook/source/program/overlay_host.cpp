// SPDX-License-Identifier: MIT
#include "overlay_host.hpp"
#include "imgui_font_karla.hpp"
#include "libinject_font.hpp"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace ounce_overlay {

namespace {

// 3.5 MiB static free-list arena for Dear ImGui (subsdk9 has no libc heap).
constexpr size_t kArenaBytes = 3584 * 1024;
alignas(16) uint8_t g_arena[kArenaBytes];

// 16-aligned so that the header's size (32) keeps every returned block
// aligned to alignof(max_align_t), as malloc's are.
struct alignas(16) BlockHeader {
    size_t       size;
    BlockHeader* next;
    bool         used;
};
static_assert(sizeof(BlockHeader) % 16 == 0, "arena blocks must stay 16-aligned");

BlockHeader* g_arena_head = nullptr;

void arenaReset() {
    g_arena_head = reinterpret_cast<BlockHeader*>(g_arena);
    g_arena_head->size = kArenaBytes - sizeof(BlockHeader);
    g_arena_head->next = nullptr;
    g_arena_head->used = false;
}

void* arenaAlloc(size_t sz, void*) {
    if (!g_arena_head) arenaReset();
    sz = (sz + 15u) & ~static_cast<size_t>(15u);
    if (sz == 0) sz = 16;

    for (BlockHeader* b = g_arena_head; b; b = b->next) {
        if (!b->used && b->size >= sz) {
            if (b->size >= sz + sizeof(BlockHeader) + 32) {
                auto* split = reinterpret_cast<BlockHeader*>(
                    reinterpret_cast<uint8_t*>(b) + sizeof(BlockHeader) + sz);
                split->size = b->size - sz - sizeof(BlockHeader);
                split->next = b->next;
                split->used = false;
                b->size = sz;
                b->next = split;
            }
            b->used = true;
            return reinterpret_cast<uint8_t*>(b) + sizeof(BlockHeader);
        }
    }
    return nullptr;
}

void arenaFree(void* ptr, void*) {
    if (!ptr || !g_arena_head) return;
    auto* b = reinterpret_cast<BlockHeader*>(
        static_cast<uint8_t*>(ptr) - sizeof(BlockHeader));
    b->used = false;
    for (BlockHeader* cur = g_arena_head; cur && cur->next;) {
        if (!cur->used && !cur->next->used) {
            cur->size += sizeof(BlockHeader) + cur->next->size;
            cur->next = cur->next->next;
        } else {
            cur = cur->next;
        }
    }
}

struct EntrySlot {
    bool                  active = false;
    bool                  init_called = false;
    bool                  hud_enabled = true;
    uint32_t              reg_seq = 0;
    char                  id[40] = {};
    char                  title[48] = {};
    char                  version[24] = {};
    char                  author[40] = {};
    OunceOverlayEntryDesc desc{};
};

HostCallbacks  g_cbs{};
EntrySlot      g_entries[OUNCE_OVERLAY_MAX_ENTRIES]{};
uint32_t       g_reg_seq = 0;
int            g_selected_slot = -1;

bool           g_inited = false;
bool           g_overlay_open = false;
bool           g_combo_latched = false;
uint64_t       g_buttons = 0;
uint64_t       g_prev_buttons = 0;
uint64_t       g_buttons_pressed = 0;
float          g_last_dt = 1.0f / 60.0f;

// Configurable launch combo, resize & scale state (persisted via overlay.*).
constexpr uint64_t kDefaultToggleCombo = OUNCE_BTN_PLUS | OUNCE_BTN_MINUS;
constexpr uint64_t kValidComboMask     = 0xFFFFULL;
uint64_t       g_toggle_combo          = kDefaultToggleCombo;
int            g_hub_w                 = kHubW;
int            g_hub_h                 = kHubH;
int            g_ui_scale_pct          = 100;
int            g_applied_scale_pct     = 0;
int            g_mouse_sens_pct        = kMouseSensDefault;
FlipYMode      g_flip_y_mode           = FlipYMode::Auto;
ImFont*        g_font_regular          = nullptr;
ImFont*        g_font_large            = nullptr;
bool           g_focus_body            = false;
bool           g_want_pane_focus       = true;
bool           g_imgui_wants_b         = false;
int            g_last_sidebar_focus    = -1;
uint64_t       g_swallow_nav_mask      = 0;
bool           g_pending_left_exit     = false;
ImGuiID        g_left_pre_nav_id       = 0;
int            g_rebind_state          = 0; // 0=idle, 1=wait_release, 2=capturing
uint64_t       g_rebind_peak           = 0;
float          g_rebind_timer          = 0.0f;

// Switch 2 Joy-Con 2 (nmouse) / USB mouse cursor, drag-move & drag-resize state.
HostMouseInput g_mouse_in{};
bool           g_mouse_visible         = false;
float          g_mouse_x               = 310.0f;
float          g_mouse_y               = 220.0f;
uint32_t       g_prev_mouse_buttons    = 0;
bool           g_hub_pos_custom        = false;
int            g_hub_pos_x             = 0;
int            g_hub_pos_y             = 0;
float          g_drag_accum_x          = 0.0f;
float          g_drag_accum_y          = 0.0f;
bool           g_dragging_hub          = false;
bool           g_resizing_hub          = false;

OunceFrameInfo g_frame_info{};
OunceTelemetry g_telemetry{};

unsigned char* g_font_alpha = nullptr;
int            g_font_w = 0;
int            g_font_h = 0;

// Shared 120-sample frametime history ring buffer (milliseconds).
constexpr int kHistSize = 120;
float g_ft_hist[kHistSize] = {};
int   g_ft_head = 0;
int   g_ft_count = 0;

// Built-in in-game Console / Log circular ring buffer (works with zero kaiHEN plugin!).
constexpr uint32_t kLogCapacity = 128;
constexpr size_t   kLogLineMax  = 160;
char     g_log_ring[kLogCapacity][kLogLineMax]{};
uint32_t g_log_head  = 0;
uint32_t g_log_count = 0;

void copyBounded(char* dst, size_t dst_sz, const char* src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    const size_t n = strnlen(src, dst_sz - 1);
    if (n > 0) std::memcpy(dst, src, n);
    dst[n] = '\0';
}

void pushLogLine(const char* line) {
    if (!line) return;
    copyBounded(g_log_ring[g_log_head], kLogLineMax, line);
    g_log_head = (g_log_head + 1u) % kLogCapacity;
    if (g_log_count < kLogCapacity)
        ++g_log_count;
}

// Standalone in-memory KV config store (automatically backed by SDMC plugin when connected).
constexpr size_t kCfgCapacity = 128;
struct CfgSlot {
    bool    used = false;
    char    mod_id[24] = {};
    char    key[24] = {};
    int32_t val = 0;
};
CfgSlot g_cfg_slots[kCfgCapacity]{};

CfgSlot* findCfgSlot(const char* mod_id, const char* key) {
    for (auto& s : g_cfg_slots) {
        if (s.used && std::strcmp(s.mod_id, mod_id) == 0 && std::strcmp(s.key, key) == 0)
            return &s;
    }
    return nullptr;
}

void storeCfgSlot(const char* mod_id, const char* key, int32_t val) {
    if (CfgSlot* existing = findCfgSlot(mod_id, key)) {
        existing->val = val;
        return;
    }
    for (auto& s : g_cfg_slots) {
        if (!s.used) {
            s.used = true;
            copyBounded(s.mod_id, sizeof(s.mod_id), mod_id);
            copyBounded(s.key, sizeof(s.key), key);
            s.val = val;
            return;
        }
    }
}

// Active HUD canvas state during hostRenderHud().
uint8_t* g_hud_rgb    = nullptr;
bool     g_hud_active = false;
int      g_hud_w      = 0;
int      g_hud_h      = 0;
int      g_hud_corner = OUNCE_HUD_TOP_LEFT;

inline void unpackRgb(uint32_t rgb, uint8_t* r, uint8_t* g, uint8_t* b) {
    *r = static_cast<uint8_t>((rgb >> 16) & 0xFFu);
    *g = static_cast<uint8_t>((rgb >> 8)  & 0xFFu);
    *b = static_cast<uint8_t>((rgb >> 0)  & 0xFFu);
}

inline void blendHudPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    if (!g_hud_active || !g_hud_rgb || x < 0 || y < 0 || x >= g_hud_w || y >= g_hud_h || alpha == 0)
        return;
    uint8_t* p = g_hud_rgb + (y * g_hud_w + x) * 3;
    if (alpha == 255) {
        p[0] = r;
        p[1] = g;
        p[2] = b;
        return;
    }
    const uint32_t a  = alpha;
    const uint32_t ia = 255u - a;
    p[0] = static_cast<uint8_t>((p[0] * ia + r * a + 127u) / 255u);
    p[1] = static_cast<uint8_t>((p[1] * ia + g * a + 127u) / 255u);
    p[2] = static_cast<uint8_t>((p[2] * ia + b * a + 127u) / 255u);
}

bool hudBeginPanel(int width, int height, int corner, uint32_t bg_rgb) {
    if (!g_hud_rgb || g_hud_active || width <= 0 || height <= 0)
        return false;
    g_hud_w = std::clamp(width, 16, kHudMaxW);
    g_hud_h = std::clamp(height, 16, kHudMaxH);
    g_hud_corner = (corner >= 0 && corner <= 3) ? corner : OUNCE_HUD_TOP_LEFT;
    g_hud_active = true;

    uint8_t r, g, b;
    unpackRgb(bg_rgb, &r, &g, &b);
    const int n = g_hud_w * g_hud_h;
    for (int i = 0; i < n; ++i) {
        g_hud_rgb[i * 3 + 0] = r;
        g_hud_rgb[i * 3 + 1] = g;
        g_hud_rgb[i * 3 + 2] = b;
    }
    return true;
}

void hudFillRect(int x, int y, int w, int h, uint32_t rgb, uint8_t alpha) {
    if (!g_hud_active || w <= 0 || h <= 0) return;
    uint8_t r, g, b;
    unpackRgb(rgb, &r, &g, &b);
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(g_hud_w, x + w);
    const int y1 = std::min(g_hud_h, y + h);
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px)
            blendHudPixel(px, py, r, g, b, alpha);
}

void hudDrawLine(int x0, int y0, int x1, int y1, uint32_t rgb, int thickness) {
    if (!g_hud_active) return;
    if (thickness < 1) thickness = 1;
    uint8_t r, g, b;
    unpackRgb(rgb, &r, &g, &b);
    const int dx = x1 >= x0 ? (x1 - x0) : (x0 - x1);
    const int dy = y1 >= y0 ? (y1 - y0) : (y0 - y1);
    const int sx = x0 < x1 ? 1 : -1;
    const int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    while (true) {
        for (int oy = 0; oy < thickness; ++oy)
            for (int ox = 0; ox < thickness; ++ox)
                blendHudPixel(x0 + ox, y0 + oy, r, g, b, 255);
        if (x0 == x1 && y0 == y1)
            break;
        const int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

int hudMeasureText(const char* s, bool small_font) {
    if (!s) return 0;
    const mangohud::AaGlyph* glyphs = small_font ? mangohud::kFont18Glyphs : mangohud::kFont24Glyphs;
    int w = 0;
    for (; *s; ++s) {
        unsigned char c = static_cast<unsigned char>(*s);
        if (c == 0xC2 && static_cast<unsigned char>(s[1]) == 0xB0) {
            c = 127;
            ++s;
        }
        if (c < 32 || c > 127) c = ' ';
        w += glyphs[c - 32].advance;
    }
    return w;
}

void hudDrawTextRaw(int x, int y, const char* s, uint8_t r, uint8_t g, uint8_t b, bool small_font) {
    if (!g_hud_active || !s) return;
    const mangohud::AaGlyph* glyphs = small_font ? mangohud::kFont18Glyphs : mangohud::kFont24Glyphs;
    const uint8_t* alpha_atlas = small_font ? mangohud::kFont18Alpha : mangohud::kFont24Alpha;
    int pen_x = x;
    for (; *s; ++s) {
        unsigned char c = static_cast<unsigned char>(*s);
        if (c == 0xC2 && static_cast<unsigned char>(s[1]) == 0xB0) {
            c = 127;
            ++s;
        }
        if (c < 32 || c > 127) c = ' ';
        const mangohud::AaGlyph& gl = glyphs[c - 32];
        if (gl.w > 0 && gl.h > 0) {
            const uint8_t* src = alpha_atlas + gl.offset;
            for (int gy = 0; gy < gl.h; ++gy) {
                for (int gx = 0; gx < gl.w; ++gx) {
                    const uint8_t a = src[gy * gl.w + gx];
                    if (a)
                        blendHudPixel(pen_x + gl.xoff + gx, y + gl.yoff + gy, r, g, b, a);
                }
            }
        }
        pen_x += gl.advance;
    }
}

void hudDrawText(int x, int y, const char* text, uint32_t rgb, bool small_font) {
    if (!g_hud_active || !text) return;
    uint8_t r, g, b;
    unpackRgb(rgb, &r, &g, &b);
    hudDrawTextRaw(x + 1, y + 1, text, 0, 0, 0, small_font);
    hudDrawTextRaw(x, y, text, r, g, b, small_font);
}

void hudDrawTextRight(int right_x, int y, const char* text, uint32_t rgb, bool small_font) {
    hudDrawText(right_x - hudMeasureText(text, small_font), y, text, rgb, small_font);
}

void hudDrawGraph(int x, int y, int w, int h, const float* samples, int count,
                  float min_val, float max_val, uint32_t bg_rgb, uint32_t line_rgb) {
    if (!g_hud_active || w <= 2 || h <= 4) return;
    hudFillRect(x, y, w, h, bg_rgb, 255);
    if (!samples || count <= 1 || max_val <= min_val) return;

    const float span = max_val - min_val;
    int prev_x = -1, prev_y = -1;
    const int denom = (count > 1) ? (count - 1) : 1;
    for (int i = 0; i < count; ++i) {
        float v = samples[i];
        if (v < min_val) v = min_val;
        if (v > max_val) v = max_val;
        const int px = x + (i * (w - 1)) / denom;
        const int py = y + h - 2 - static_cast<int>(((v - min_val) / span) * static_cast<float>(h - 4));
        if (prev_x >= 0)
            hudDrawLine(prev_x, prev_y, px, py, line_rgb, 2);
        prev_x = px;
        prev_y = py;
    }
}

// Forward declaration for API table.
extern OunceOverlayApi g_api;

// Collects indices of visible sidebar/tab entries sorted by (sort_order, reg_seq).
int collectMenuSlots(int* out_slots, int max_slots) {
    int count = 0;
    for (int i = 0; i < static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES) && count < max_slots; ++i) {
        if (!g_entries[i].active) continue;
        const uint32_t f = g_entries[i].desc.flags;
        if ((f & OUNCE_ENTRY_HAS_MENU) && !(f & OUNCE_ENTRY_HIDDEN_IN_LIST))
            out_slots[count++] = i;
    }
    for (int i = 1; i < count; ++i) {
        const int key = out_slots[i];
        int j = i - 1;
        while (j >= 0) {
            const auto& a = g_entries[out_slots[j]];
            const auto& b = g_entries[key];
            const bool swap = (a.desc.sort_order > b.desc.sort_order) ||
                              (a.desc.sort_order == b.desc.sort_order && a.reg_seq > b.reg_seq);
            if (!swap) break;
            out_slots[j + 1] = out_slots[j];
            --j;
        }
        out_slots[j + 1] = key;
    }
    return count;
}

void ensureValidSelection() {
    int slots[OUNCE_OVERLAY_MAX_ENTRIES];
    const int n = collectMenuSlots(slots, static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES));
    if (n == 0) {
        g_selected_slot = -1;
        return;
    }
    for (int i = 0; i < n; ++i) {
        if (slots[i] == g_selected_slot)
            return;
    }
    g_selected_slot = slots[0];
}

// --- API Core ---

int apiRegisterEntry(const OunceOverlayEntryDesc* desc) {
    if (!desc || desc->struct_size < sizeof(OunceOverlayEntryDesc) ||
        !desc->id || !desc->id[0] || !desc->title || !desc->title[0])
        return -1;

    // Reject duplicate IDs.
    for (int i = 0; i < static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES); ++i) {
        if (g_entries[i].active && std::strcmp(g_entries[i].id, desc->id) == 0)
            return -2;
    }

    int free_idx = -1;
    for (int i = 0; i < static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES); ++i) {
        if (!g_entries[i].active) {
            free_idx = i;
            break;
        }
    }
    if (free_idx < 0)
        return -3;

    EntrySlot& slot = g_entries[free_idx];
    slot = EntrySlot{};
    slot.active      = true;
    slot.init_called = false;
    slot.reg_seq     = ++g_reg_seq;
    std::strncpy(slot.id, desc->id, sizeof(slot.id) - 1);
    std::strncpy(slot.title, desc->title, sizeof(slot.title) - 1);
    if (desc->version) std::strncpy(slot.version, desc->version, sizeof(slot.version) - 1);
    if (desc->author)  std::strncpy(slot.author, desc->author, sizeof(slot.author) - 1);
    slot.desc         = *desc;
    slot.desc.id      = slot.id;
    slot.desc.title   = slot.title;
    slot.desc.version = slot.version[0] ? slot.version : nullptr;
    slot.desc.author  = slot.author[0] ? slot.author : nullptr;

    ensureValidSelection();

    // If hostInit() has already run, fire on_init immediately; otherwise hostInit()
    // will fire it once HostCallbacks (config/logging/symbol lookup) are wired up.
    if (g_inited && slot.desc.on_init) {
        slot.init_called = true;
        slot.desc.on_init(&g_api, slot.desc.user_data);
    }
    return free_idx;
}

void apiUnregisterEntry(int handle) {
    if (handle < 0 || handle >= static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES))
        return;
    EntrySlot& slot = g_entries[handle];
    if (!slot.active)
        return;
    if (slot.desc.on_shutdown)
        slot.desc.on_shutdown(&g_api, slot.desc.user_data);
    slot = EntrySlot{};
    ensureValidSelection();
}

uint32_t apiGetEntryCount() {
    uint32_t n = 0;
    for (const auto& s : g_entries)
        if (s.active) ++n;
    return n;
}

bool apiIsOverlayOpen() { return g_overlay_open; }

void apiSetOverlayOpen(bool open) {
    if (g_overlay_open == open)
        return;
    g_overlay_open = open;
    for (auto& s : g_entries) {
        if (!s.active) continue;
        if (open && s.desc.on_overlay_open)
            s.desc.on_overlay_open(&g_api, s.desc.user_data);
        else if (!open && s.desc.on_overlay_close)
            s.desc.on_overlay_close(&g_api, s.desc.user_data);
    }
}

// --- API ImGui Table ---

void uiText(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    ImGui::TextUnformatted(buf);
}

void uiTextColored(float r, float g, float b, float a, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    ImGui::TextColored(ImVec4(r, g, b, a), "%s", buf);
}

void uiTextDisabled(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    ImGui::TextDisabled("%s", buf);
}

void uiSeparator() { ImGui::Separator(); }
void uiSpacing() { ImGui::Spacing(); }
void uiSameLine(float ox, float sw) { ImGui::SameLine(ox, sw); }
bool uiCheckbox(const char* label, bool* v) { return ImGui::Checkbox(label, v); }
bool uiButton(const char* label, float w, float h) { return ImGui::Button(label, ImVec2(w, h)); }
bool uiSmallButton(const char* label) { return ImGui::SmallButton(label); }
bool uiSliderInt(const char* label, int* v, int mn, int mx) { return ImGui::SliderInt(label, v, mn, mx); }
bool uiSliderFloat(const char* label, float* v, float mn, float mx, const char* fmt) {
    return ImGui::SliderFloat(label, v, mn, mx, fmt ? fmt : "%.2f");
}
bool uiCombo(const char* label, int* cur, const char* const* items, int count) {
    return ImGui::Combo(label, cur, items, count);
}
bool uiCollapsingHeader(const char* label, bool def_open) {
    return ImGui::CollapsingHeader(label, def_open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
}
bool uiBeginTabBar(const char* id) { return ImGui::BeginTabBar(id); }
void uiEndTabBar() { ImGui::EndTabBar(); }
bool uiBeginTabItem(const char* label) { return ImGui::BeginTabItem(label); }
void uiEndTabItem() { ImGui::EndTabItem(); }
void uiPlotLines(const char* label, const float* vals, int count, float smin, float smax, float w, float h) {
    ImGui::PlotLines(label, vals, count, 0, nullptr, smin, smax, ImVec2(w, h));
}
void uiProgressBar(float frac, float w, float h, const char* ov) {
    ImGui::ProgressBar(frac, ImVec2(w, h), ov);
}
bool uiBeginWindow(const char* title, bool* p_open) {
    return ImGui::Begin(title, p_open, ImGuiWindowFlags_NoCollapse);
}
void uiEndWindow() { ImGui::End(); }
void* uiRawImGuiContext() { return ImGui::GetCurrentContext(); }

// --- API Sys / Hook / Cfg Tables ---

void sysGetFrameInfo(OunceFrameInfo* out) {
    if (out) *out = g_frame_info;
}
void sysGetTelemetry(OunceTelemetry* out) {
    if (out) *out = g_telemetry;
}
int sysCopyFrametimeHistory(float* out_ms, int max_count) {
    if (!out_ms || max_count <= 0 || g_ft_count <= 0)
        return 0;
    const int n = g_ft_count < max_count ? g_ft_count : max_count;
    const int start = (g_ft_head - n + kHistSize) % kHistSize;
    for (int i = 0; i < n; ++i)
        out_ms[i] = g_ft_hist[(start + i) % kHistSize];
    return n;
}
uint64_t sysGetButtons() { return g_buttons; }
uint64_t sysGetButtonsPressed() { return g_buttons_pressed; }

void sysLog(const char* tag, const char* fmt, ...) {
    char body[128];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(body, sizeof(body), fmt ? fmt : "", ap);
    va_end(ap);
    char line[kLogLineMax];
    if (tag && tag[0])
        std::snprintf(line, sizeof(line), "[%s] %s", tag, body);
    else
        std::snprintf(line, sizeof(line), "%s", body);
    pushLogLine(line);
    if (g_cbs.log_line)
        g_cbs.log_line(line);
}

uint32_t sysGetLogCount() { return g_log_count; }

bool sysGetLogLine(uint32_t index, char* out_buf, size_t out_size) {
    if (!out_buf || out_size == 0 || index >= g_log_count)
        return false;
    const uint32_t oldest = (g_log_head + kLogCapacity - g_log_count) % kLogCapacity;
    const uint32_t slot = (oldest + index) % kLogCapacity;
    copyBounded(out_buf, out_size, g_log_ring[slot]);
    return true;
}

void sysClearLogs() {
    g_log_head = 0;
    g_log_count = 0;
}

uint32_t sysGetModuleCount() {
    return g_cbs.get_module_count ? g_cbs.get_module_count() : 0u;
}
bool sysGetModuleInfo(uint32_t idx, uintptr_t* out_base, uint32_t* out_nsyms, bool* out_has_hash) {
    return g_cbs.get_module_info ? g_cbs.get_module_info(idx, out_base, out_nsyms, out_has_hash) : false;
}

uintptr_t hookResolveSymbol(const char* name) {
    return (g_cbs.resolve_symbol && name) ? g_cbs.resolve_symbol(name) : 0;
}
uint32_t hookWriteCode(uintptr_t addr, const void* data, size_t size) {
    return (g_cbs.write_code && data && size) ? g_cbs.write_code(addr, data, size) : 1u;
}

bool cfgGetInt(const char* mod_id, const char* key, int32_t def, int32_t* out) {
    if (out) *out = def;
    if (!mod_id || !key) return false;
    if (CfgSlot* s = findCfgSlot(mod_id, key)) {
        if (out) *out = s->val;
        return true;
    }
    int32_t persisted = def;
    if (g_cbs.cfg_get_int && g_cbs.cfg_get_int(mod_id, key, def, &persisted)) {
        storeCfgSlot(mod_id, key, persisted);
        if (out) *out = persisted;
        return true;
    }
    return false;
}

bool cfgSetInt(const char* mod_id, const char* key, int32_t val) {
    if (!mod_id || !key) return false;
    storeCfgSlot(mod_id, key, val);
    if (g_cbs.cfg_set_int)
        g_cbs.cfg_set_int(mod_id, key, val);
    return true;
}

bool cfgGetBool(const char* mod_id, const char* key, bool def, bool* out) {
    if (out) *out = def;
    int32_t v = def ? 1 : 0;
    if (!cfgGetInt(mod_id, key, v, &v))
        return false;
    if (out) *out = (v != 0);
    return true;
}

bool cfgSetBool(const char* mod_id, const char* key, bool val) {
    return cfgSetInt(mod_id, key, val ? 1 : 0);
}

bool cfgGetFloat(const char* mod_id, const char* key, float def, float* out) {
    if (out) *out = def;
    int32_t def_bits = 0;
    std::memcpy(&def_bits, &def, sizeof(def_bits));
    int32_t bits = def_bits;
    if (!cfgGetInt(mod_id, key, def_bits, &bits))
        return false;
    float v = def;
    std::memcpy(&v, &bits, sizeof(v));
    if (out) *out = v;
    return true;
}

bool cfgSetFloat(const char* mod_id, const char* key, float val) {
    int32_t bits = 0;
    std::memcpy(&bits, &val, sizeof(bits));
    return cfgSetInt(mod_id, key, bits);
}

// ============================================================================
// ABI v3 Privileged System, SDMC Read-Only Browser & Display/FPS Controls
// ============================================================================
uint32_t g_fallback_fps_cap          = 0;
int32_t  g_fallback_present_interval = -1;

bool ctrlSetClockMhz(uint32_t domain, uint32_t mhz, uint32_t* out_actual_mhz) {
    if (out_actual_mhz) *out_actual_mhz = 0;
    return g_cbs.set_clock_mhz ? g_cbs.set_clock_mhz(domain, mhz, out_actual_mhz) : false;
}
bool ctrlGetBrightness(float* out_val) {
    if (!out_val) return false;
    return g_cbs.get_brightness ? g_cbs.get_brightness(out_val) : false;
}
bool ctrlSetBrightness(float val) {
    return g_cbs.set_brightness ? g_cbs.set_brightness(val) : false;
}
bool ctrlPowerAction(uint32_t action) {
    return g_cbs.power_action ? g_cbs.power_action(action) : false;
}
bool ctrlPluginAction(const char* name, uint32_t action) {
    if (!name || !name[0]) return false;
    return g_cbs.plugin_action ? g_cbs.plugin_action(name, action) : false;
}
bool ctrlGetLayeredFsModules(uint32_t* out_mask) {
    if (!out_mask) return false;
    return g_cbs.get_layeredfs_modules ? g_cbs.get_layeredfs_modules(out_mask) : false;
}
bool ctrlSetLayeredFsModules(uint32_t mask) {
    return g_cbs.set_layeredfs_modules ? g_cbs.set_layeredfs_modules(mask) : false;
}
int32_t ctrlSdListDir(const char* path, uint32_t offset,
                      OunceSdDirEntry* out_entries, uint32_t max_entries,
                      uint32_t* out_total) {
    if (out_total) *out_total = 0;
    if (!path || !out_entries || max_entries == 0) return -1;
    return g_cbs.sd_list_dir
        ? g_cbs.sd_list_dir(path, offset, out_entries, max_entries, out_total)
        : -1;
}
int32_t ctrlSdReadText(const char* path, uint64_t offset,
                       char* out_buf, size_t buf_size,
                       uint64_t* out_file_size) {
    if (out_file_size) *out_file_size = 0;
    if (!path || !out_buf || buf_size < 2) return -1;
    return g_cbs.sd_read_text
        ? g_cbs.sd_read_text(path, offset, out_buf, buf_size, out_file_size)
        : -1;
}
void ctrlSetFpsCap(uint32_t fps) {
    g_fallback_fps_cap = fps;
    if (g_cbs.set_fps_cap)
        g_cbs.set_fps_cap(fps);
}
uint32_t ctrlGetFpsCap() {
    return g_cbs.get_fps_cap ? g_cbs.get_fps_cap() : g_fallback_fps_cap;
}
void ctrlSetPresentInterval(int32_t interval) {
    if (interval < -1) interval = -1;
    if (interval > 4)  interval = 4;
    g_fallback_present_interval = interval;
    if (g_cbs.set_present_interval)
        g_cbs.set_present_interval(interval);
}
int32_t ctrlGetPresentInterval() {
    return g_cbs.get_present_interval ? g_cbs.get_present_interval() : g_fallback_present_interval;
}
bool ctrlGetWindowCrop(int32_t* out_x, int32_t* out_y,
                       int32_t* out_w, int32_t* out_h,
                       int32_t* out_tex_w, int32_t* out_tex_h) {
    if (g_cbs.get_window_crop)
        return g_cbs.get_window_crop(out_x, out_y, out_w, out_h, out_tex_w, out_tex_h);
    if (out_x) *out_x = 0;
    if (out_y) *out_y = 0;
    if (out_w) *out_w = static_cast<int32_t>(g_frame_info.swapchain_width);
    if (out_h) *out_h = static_cast<int32_t>(g_frame_info.swapchain_height);
    if (out_tex_w) *out_tex_w = static_cast<int32_t>(g_frame_info.swapchain_width);
    if (out_tex_h) *out_tex_h = static_cast<int32_t>(g_frame_info.swapchain_height);
    return g_frame_info.swapchain_width > 0 && g_frame_info.swapchain_height > 0;
}

OunceOverlayApi g_api = {
    OUNCE_OVERLAY_ABI_VERSION,
    sizeof(OunceOverlayApi),
    apiRegisterEntry,
    apiUnregisterEntry,
    apiGetEntryCount,
    apiIsOverlayOpen,
    apiSetOverlayOpen,
    {
        uiText,
        uiTextColored,
        uiTextDisabled,
        uiSeparator,
        uiSpacing,
        uiSameLine,
        uiCheckbox,
        uiButton,
        uiSmallButton,
        uiSliderInt,
        uiSliderFloat,
        uiCombo,
        uiCollapsingHeader,
        uiBeginTabBar,
        uiEndTabBar,
        uiBeginTabItem,
        uiEndTabItem,
        uiPlotLines,
        uiProgressBar,
        uiBeginWindow,
        uiEndWindow,
        uiRawImGuiContext,
    },
    {
        hudBeginPanel,
        hudFillRect,
        hudDrawLine,
        hudDrawText,
        hudDrawTextRight,
        hudMeasureText,
        hudDrawGraph,
    },
    {
        sysGetFrameInfo,
        sysGetTelemetry,
        sysCopyFrametimeHistory,
        sysGetButtons,
        sysGetButtonsPressed,
        sysLog,
        sysGetLogCount,
        sysGetLogLine,
        sysClearLogs,
        sysGetModuleCount,
        sysGetModuleInfo,
    },
    {
        hookResolveSymbol,
        hookWriteCode,
    },
    {
        cfgGetInt,
        cfgSetInt,
        cfgGetBool,
        cfgSetBool,
        cfgGetFloat,
        cfgSetFloat,
    },
    {
        ctrlSetClockMhz,
        ctrlGetBrightness,
        ctrlSetBrightness,
        ctrlPowerAction,
        ctrlPluginAction,
        ctrlGetLayeredFsModules,
        ctrlSetLayeredFsModules,
        ctrlSdListDir,
        ctrlSdReadText,
        ctrlSetFpsCap,
        ctrlGetFpsCap,
        ctrlSetPresentInterval,
        ctrlGetPresentInterval,
        ctrlGetWindowCrop,
    },
};

// --- Fast CPU Software Rasterizer for Dear ImGui ImDrawData ---

inline float edgeFn(float ax, float ay, float bx, float by, float cx, float cy) {
    return (cx - ax) * (by - ay) - (cy - ay) * (bx - ax);
}

inline uint8_t blendByte(uint8_t dst, uint8_t src, uint32_t a) {
    const uint32_t t = static_cast<uint32_t>(dst) * (255u - a) + static_cast<uint32_t>(src) * a + 128u;
    return static_cast<uint8_t>((t + (t >> 8)) >> 8);
}

inline uint32_t mul255(uint32_t a, uint32_t b) {
    const uint32_t t = a * b + 128u;
    return (t + (t >> 8)) >> 8;
}

void rasterizeDrawData(const ImDrawData* dd, uint8_t* rgb, int w, int h) {
    // Fast clear to dark backdrop (#0E1014).
    const int total_px = w * h;
    uint8_t* cp = rgb;
    for (int i = 0; i < total_px; ++i, cp += 3) {
        cp[0] = 14;
        cp[1] = 16;
        cp[2] = 20;
    }
    if (!dd) return;

    const bool has_tex = (g_font_alpha && g_font_w > 0 && g_font_h > 0);
    const float fw = static_cast<float>(g_font_w);
    const float fh = static_cast<float>(g_font_h);

    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cmd_list = dd->CmdLists[n];
        const ImDrawVert* vtx_buf  = cmd_list->VtxBuffer.Data;
        const ImDrawIdx*  idx_buf  = cmd_list->IdxBuffer.Data;

        for (int ci = 0; ci < cmd_list->CmdBuffer.Size; ++ci) {
            const ImDrawCmd& pcmd = cmd_list->CmdBuffer[ci];
            if (pcmd.UserCallback) continue;

            const int clip_x0 = std::max(0, static_cast<int>(pcmd.ClipRect.x));
            const int clip_y0 = std::max(0, static_cast<int>(pcmd.ClipRect.y));
            const int clip_x1 = std::min(w, static_cast<int>(std::ceil(pcmd.ClipRect.z)));
            const int clip_y1 = std::min(h, static_cast<int>(std::ceil(pcmd.ClipRect.w)));
            if (clip_x0 >= clip_x1 || clip_y0 >= clip_y1) continue;

            for (unsigned int ei = 0; ei + 2 < pcmd.ElemCount; ei += 3) {
                const unsigned int i0 = idx_buf[pcmd.IdxOffset + ei + 0] + pcmd.VtxOffset;
                const unsigned int i1 = idx_buf[pcmd.IdxOffset + ei + 1] + pcmd.VtxOffset;
                const unsigned int i2 = idx_buf[pcmd.IdxOffset + ei + 2] + pcmd.VtxOffset;

                // Fast path for ImGui axis-aligned 2-triangle quads (rects + text glyphs):
                // PrimRect / PrimRectUV emit (i0, i1, i2, i0, i2, i3) with v0=TL, v1=TR, v2=BR, v3=BL.
                if (ei + 5 < pcmd.ElemCount) {
                    const unsigned int i3 = idx_buf[pcmd.IdxOffset + ei + 3] + pcmd.VtxOffset;
                    const unsigned int i4 = idx_buf[pcmd.IdxOffset + ei + 4] + pcmd.VtxOffset;
                    const unsigned int i5 = idx_buf[pcmd.IdxOffset + ei + 5] + pcmd.VtxOffset;
                    if (i0 == i3 && i2 == i4) {
                        const ImDrawVert& qa = vtx_buf[i0];
                        const ImDrawVert& qb = vtx_buf[i1];
                        const ImDrawVert& qc = vtx_buf[i2];
                        const ImDrawVert& qd = vtx_buf[i5];
                        if (qa.pos.y == qb.pos.y && qb.pos.x == qc.pos.x &&
                            qc.pos.y == qd.pos.y && qd.pos.x == qa.pos.x &&
                            qa.pos.x < qb.pos.x && qa.pos.y < qc.pos.y &&
                            qa.col == qb.col && qa.col == qc.col && qa.col == qd.col) {
                            const uint32_t c0 = qa.col;
                            const uint8_t r0 = static_cast<uint8_t>((c0 >> 0) & 0xFF);
                            const uint8_t g0 = static_cast<uint8_t>((c0 >> 8) & 0xFF);
                            const uint8_t b0 = static_cast<uint8_t>((c0 >> 16) & 0xFF);
                            const uint32_t a0 = (c0 >> 24) & 0xFFu;
                            if (a0 == 0u) {
                                ei += 3;
                                continue;
                            }
                            const int rx0 = std::max(clip_x0, static_cast<int>(std::ceil(qa.pos.x - 0.5f)));
                            const int ry0 = std::max(clip_y0, static_cast<int>(std::ceil(qa.pos.y - 0.5f)));
                            const int rx1 = std::min(clip_x1, static_cast<int>(std::ceil(qb.pos.x - 0.5f)));
                            const int ry1 = std::min(clip_y1, static_cast<int>(std::ceil(qc.pos.y - 0.5f)));
                            if (rx0 >= rx1 || ry0 >= ry1) {
                                ei += 3;
                                continue;
                            }

                            const bool quad_same_uv =
                                (qa.uv.x == qb.uv.x && qa.uv.x == qc.uv.x && qa.uv.x == qd.uv.x &&
                                 qa.uv.y == qb.uv.y && qa.uv.y == qc.uv.y && qa.uv.y == qd.uv.y);
                            if (quad_same_uv) {
                                uint32_t alpha = a0;
                                if (has_tex) {
                                    const int tx = std::clamp(static_cast<int>(qa.uv.x * fw), 0, g_font_w - 1);
                                    const int ty = std::clamp(static_cast<int>(qa.uv.y * fh), 0, g_font_h - 1);
                                    alpha = mul255(alpha, g_font_alpha[ty * g_font_w + tx]);
                                }
                                if (alpha == 255u) {
                                    for (int y = ry0; y < ry1; ++y) {
                                        uint8_t* dst = rgb + (y * w + rx0) * 3;
                                        for (int x = rx0; x < rx1; ++x, dst += 3) {
                                            dst[0] = r0;
                                            dst[1] = g0;
                                            dst[2] = b0;
                                        }
                                    }
                                } else if (alpha > 0u) {
                                    for (int y = ry0; y < ry1; ++y) {
                                        uint8_t* dst = rgb + (y * w + rx0) * 3;
                                        for (int x = rx0; x < rx1; ++x, dst += 3) {
                                            dst[0] = blendByte(dst[0], r0, alpha);
                                            dst[1] = blendByte(dst[1], g0, alpha);
                                            dst[2] = blendByte(dst[2], b0, alpha);
                                        }
                                    }
                                }
                                ei += 3;
                                continue;
                            }

                            if (has_tex &&
                                qa.uv.y == qb.uv.y && qb.uv.x == qc.uv.x &&
                                qc.uv.y == qd.uv.y && qd.uv.x == qa.uv.x) {
                                const float inv_qw = 1.0f / (qb.pos.x - qa.pos.x);
                                const float inv_qh = 1.0f / (qc.pos.y - qa.pos.y);
                                const float du_dx  = (qb.uv.x - qa.uv.x) * fw * inv_qw;
                                const float dv_dy  = (qc.uv.y - qa.uv.y) * fh * inv_qh;
                                const float u0_f   = qa.uv.x * fw + ((static_cast<float>(rx0) + 0.5f) - qa.pos.x) * du_dx;
                                const float v0_f   = qa.uv.y * fh + ((static_cast<float>(ry0) + 0.5f) - qa.pos.y) * dv_dy;
                                const int32_t du_fp = static_cast<int32_t>(du_dx * 65536.0f);
                                const int32_t dv_fp = static_cast<int32_t>(dv_dy * 65536.0f);
                                const int32_t u_start_fp = static_cast<int32_t>(u0_f * 65536.0f);
                                int32_t v_fp = static_cast<int32_t>(v0_f * 65536.0f);
                                const int max_tx = g_font_w - 1;
                                const int max_ty = g_font_h - 1;
                                for (int y = ry0; y < ry1; ++y, v_fp += dv_fp) {
                                    int ty = v_fp >> 16;
                                    if (ty < 0) ty = 0; else if (ty > max_ty) ty = max_ty;
                                    const uint8_t* tex_row = g_font_alpha + ty * g_font_w;
                                    uint8_t* dst = rgb + (y * w + rx0) * 3;
                                    int32_t u_fp = u_start_fp;
                                    for (int x = rx0; x < rx1; ++x, dst += 3, u_fp += du_fp) {
                                        int tx = u_fp >> 16;
                                        if (tx < 0) tx = 0; else if (tx > max_tx) tx = max_tx;
                                        const uint8_t ta = tex_row[tx];
                                        if (ta == 0u) continue;
                                        const uint32_t alpha = (a0 == 255u) ? static_cast<uint32_t>(ta) : mul255(a0, ta);
                                        if (alpha == 255u) {
                                            dst[0] = r0;
                                            dst[1] = g0;
                                            dst[2] = b0;
                                        } else if (alpha > 0u) {
                                            dst[0] = blendByte(dst[0], r0, alpha);
                                            dst[1] = blendByte(dst[1], g0, alpha);
                                            dst[2] = blendByte(dst[2], b0, alpha);
                                        }
                                    }
                                }
                                ei += 3;
                                continue;
                            }
                        }
                    }
                }

                const ImDrawVert& v0 = vtx_buf[i0];
                const ImDrawVert& v1 = vtx_buf[i1];
                const ImDrawVert& v2 = vtx_buf[i2];

                float area = edgeFn(v0.pos.x, v0.pos.y, v1.pos.x, v1.pos.y, v2.pos.x, v2.pos.y);
                if (area == 0.0f) continue;

                const ImDrawVert* p0 = &v0;
                const ImDrawVert* p1 = &v1;
                const ImDrawVert* p2 = &v2;
                if (area < 0.0f) {
                    p1 = &v2;
                    p2 = &v1;
                    area = -area;
                }
                const float inv_area = 1.0f / area;

                const int min_x = std::max(clip_x0, static_cast<int>(std::floor(std::min({p0->pos.x, p1->pos.x, p2->pos.x}))));
                const int min_y = std::max(clip_y0, static_cast<int>(std::floor(std::min({p0->pos.y, p1->pos.y, p2->pos.y}))));
                const int max_x = std::min(clip_x1 - 1, static_cast<int>(std::ceil(std::max({p0->pos.x, p1->pos.x, p2->pos.x}))));
                const int max_y = std::min(clip_y1 - 1, static_cast<int>(std::ceil(std::max({p0->pos.y, p1->pos.y, p2->pos.y}))));
                if (min_x > max_x || min_y > max_y) continue;

                const uint32_t c0 = p0->col;
                const uint8_t r0 = static_cast<uint8_t>((c0 >> 0) & 0xFF);
                const uint8_t g0 = static_cast<uint8_t>((c0 >> 8) & 0xFF);
                const uint8_t b0 = static_cast<uint8_t>((c0 >> 16) & 0xFF);
                const uint8_t a0 = static_cast<uint8_t>((c0 >> 24) & 0xFF);
                if (a0 == 0 && ((p1->col >> 24) & 0xFF) == 0 && ((p2->col >> 24) & 0xFF) == 0)
                    continue;

                const bool same_uv = (p0->uv.x == p1->uv.x && p0->uv.x == p2->uv.x &&
                                      p0->uv.y == p1->uv.y && p0->uv.y == p2->uv.y);
                uint32_t const_tex_a = 255u;
                if (same_uv && has_tex) {
                    int tx = std::clamp(static_cast<int>(p0->uv.x * fw), 0, g_font_w - 1);
                    int ty = std::clamp(static_cast<int>(p0->uv.y * fh), 0, g_font_h - 1);
                    const_tex_a = g_font_alpha[ty * g_font_w + tx];
                    if (const_tex_a == 0) continue;
                }

                const float dx01 = p1->pos.x - p0->pos.x;
                const float dy01 = p1->pos.y - p0->pos.y;
                const float dx12 = p2->pos.x - p1->pos.x;
                const float dy12 = p2->pos.y - p1->pos.y;
                const float dx20 = p0->pos.x - p2->pos.x;
                const float dy20 = p0->pos.y - p2->pos.y;

                const float start_px = static_cast<float>(min_x) + 0.5f;
                const float start_py = static_cast<float>(min_y) + 0.5f;
                float w0_row = edgeFn(p1->pos.x, p1->pos.y, p2->pos.x, p2->pos.y, start_px, start_py);
                float w1_row = edgeFn(p2->pos.x, p2->pos.y, p0->pos.x, p0->pos.y, start_px, start_py);
                float w2_row = edgeFn(p0->pos.x, p0->pos.y, p1->pos.x, p1->pos.y, start_px, start_py);

                if (same_uv) {
                    const uint32_t alpha = mul255(a0, const_tex_a);
                    if (alpha == 0) continue;
                    for (int y = min_y; y <= max_y; ++y) {
                        float w0 = w0_row;
                        float w1 = w1_row;
                        float w2 = w2_row;
                        uint8_t* dst = rgb + (y * w + min_x) * 3;
                        for (int x = min_x; x <= max_x; ++x, dst += 3) {
                            if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                                if (alpha == 255u) {
                                    dst[0] = r0;
                                    dst[1] = g0;
                                    dst[2] = b0;
                                } else {
                                    dst[0] = blendByte(dst[0], r0, alpha);
                                    dst[1] = blendByte(dst[1], g0, alpha);
                                    dst[2] = blendByte(dst[2], b0, alpha);
                                }
                            }
                            w0 += dy12;
                            w1 += dy20;
                            w2 += dy01;
                        }
                        w0_row -= dx12;
                        w1_row -= dx20;
                        w2_row -= dx01;
                    }
                } else {
                    for (int y = min_y; y <= max_y; ++y) {
                        float w0 = w0_row;
                        float w1 = w1_row;
                        float w2 = w2_row;
                        uint8_t* dst = rgb + (y * w + min_x) * 3;
                        for (int x = min_x; x <= max_x; ++x, dst += 3) {
                            if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                                uint32_t alpha = a0;
                                if (has_tex) {
                                    const float l0 = w0 * inv_area;
                                    const float l1 = w1 * inv_area;
                                    const float l2 = w2 * inv_area;
                                    const float u = l0 * p0->uv.x + l1 * p1->uv.x + l2 * p2->uv.x;
                                    const float v = l0 * p0->uv.y + l1 * p1->uv.y + l2 * p2->uv.y;
                                    const int tx = std::clamp(static_cast<int>(u * fw), 0, g_font_w - 1);
                                    const int ty = std::clamp(static_cast<int>(v * fh), 0, g_font_h - 1);
                                    alpha = mul255(alpha, g_font_alpha[ty * g_font_w + tx]);
                                }
                                if (alpha == 255u) {
                                    dst[0] = r0;
                                    dst[1] = g0;
                                    dst[2] = b0;
                                } else if (alpha > 0u) {
                                    dst[0] = blendByte(dst[0], r0, alpha);
                                    dst[1] = blendByte(dst[1], g0, alpha);
                                    dst[2] = blendByte(dst[2], b0, alpha);
                                }
                            }
                            w0 += dy12;
                            w1 += dy20;
                            w2 += dy01;
                        }
                        w0_row -= dx12;
                        w1_row -= dx20;
                        w2_row -= dx01;
                    }
                }
            }
        }
    }
}

void applyCompactCetTheme(float scale = 1.0f) {
    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding    = 0.0f;
    st.ChildRounding     = 0.0f;
    st.FrameRounding     = 0.0f;
    st.GrabRounding      = 0.0f;
    st.WindowPadding     = ImVec2(10.0f * scale, 10.0f * scale);
    st.FramePadding      = ImVec2(8.0f * scale, 5.0f * scale);
    st.ItemSpacing       = ImVec2(8.0f * scale, 7.0f * scale);
    st.ScrollbarSize     = 14.0f * scale;
    st.GrabMinSize       = 12.0f * scale;
    st.WindowBorderSize  = 1.0f;
    st.ChildBorderSize   = 1.0f;

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]         = ImVec4(0.06f, 0.07f, 0.09f, 1.00f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.08f, 0.09f, 0.12f, 1.00f);
    c[ImGuiCol_Border]           = ImVec4(0.22f, 0.26f, 0.34f, 1.00f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.09f, 0.12f, 0.18f, 1.00f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.11f, 0.20f, 0.34f, 1.00f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.13f, 0.16f, 0.22f, 1.00f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.19f, 0.26f, 0.38f, 1.00f);
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.24f, 0.35f, 0.52f, 1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(0.22f, 0.80f, 0.48f, 1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.16f, 0.23f, 0.35f, 1.00f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.22f, 0.34f, 0.52f, 1.00f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.28f, 0.44f, 0.66f, 1.00f);
    c[ImGuiCol_Header]           = ImVec4(0.18f, 0.30f, 0.48f, 0.90f);
    c[ImGuiCol_HeaderHovered]    = ImVec4(0.23f, 0.38f, 0.60f, 1.00f);
    c[ImGuiCol_HeaderActive]     = ImVec4(0.28f, 0.46f, 0.72f, 1.00f);
    c[ImGuiCol_NavCursor]        = ImVec4(0.22f, 0.80f, 0.48f, 1.00f);
}

void syncUiScaleIfNeeded() {
    if (!g_inited || g_applied_scale_pct == g_ui_scale_pct)
        return;
    g_applied_scale_pct = g_ui_scale_pct;
    const float scale = static_cast<float>(g_ui_scale_pct) * 0.01f;
    applyCompactCetTheme(scale);
    ImGuiIO& io = ImGui::GetIO();
    if (g_font_large && g_ui_scale_pct >= 135) {
        io.FontDefault     = g_font_large;
        io.FontGlobalScale = scale * (20.0f / 32.0f);
    } else {
        io.FontDefault     = g_font_regular;
        io.FontGlobalScale = scale;
    }
}

} // namespace

bool hostInit(const HostCallbacks& cbs) {
    if (g_inited) return true;
    g_cbs = cbs;
    arenaReset();
    g_overlay_open = false;
    g_combo_latched = false;
    g_buttons = g_prev_buttons = g_buttons_pressed = 0;

    ImGui::SetAllocatorFunctions(arenaAlloc, arenaFree, nullptr);
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(kHubW), static_cast<float>(kHubH));
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.FontGlobalScale = 1.0f;

    applyCompactCetTheme(1.0f);

    // Load native crisp Karla-Regular TTF at 20px (normal) and 32px (large/4K)
    // so resizing/scaling the ImGui overlay stays sharp without blurry upscaling.
    ImFontConfig fcfg{};
    fcfg.FontDataOwnedByAtlas = false;
    fcfg.OversampleH = 2;
    fcfg.OversampleV = 2;
    g_font_regular = io.Fonts->AddFontFromMemoryTTF(const_cast<uint8_t*>(kKarlaRegularTtf),
                                                    static_cast<int>(sizeof(kKarlaRegularTtf)),
                                                    20.0f, &fcfg);
    g_font_large   = io.Fonts->AddFontFromMemoryTTF(const_cast<uint8_t*>(kKarlaRegularTtf),
                                                    static_cast<int>(sizeof(kKarlaRegularTtf)),
                                                    32.0f, &fcfg);
    if (!g_font_regular) {
        g_font_regular = io.Fonts->AddFontDefault();
        g_font_large   = g_font_regular;
    }
    io.FontDefault = g_font_regular;
    io.Fonts->GetTexDataAsAlpha8(&g_font_alpha, &g_font_w, &g_font_h);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));

    g_inited = true;

    // Load persisted overlay UX preferences (hotkey combo, size, UI scale & mouse sensitivity).
    {
        int32_t saved_combo = static_cast<int32_t>(kDefaultToggleCombo);
        cfgGetInt("overlay", "key_combo", saved_combo, &saved_combo);
        const uint64_t m = static_cast<uint64_t>(static_cast<uint32_t>(saved_combo)) & kValidComboMask;
        g_toggle_combo = (m != 0) ? m : kDefaultToggleCombo;

        int32_t sw = kHubW, sh = kHubH;
        cfgGetInt("overlay", "hub_w", kHubW, &sw);
        cfgGetInt("overlay", "hub_h", kHubH, &sh);
        g_hub_w = std::clamp(static_cast<int>(sw), kHubMinW, kHubMaxW);
        g_hub_h = std::clamp(static_cast<int>(sh), kHubMinH, kHubMaxH);

        int32_t sc = 100;
        cfgGetInt("overlay", "ui_scale", 100, &sc);
        g_ui_scale_pct = std::clamp(static_cast<int>(sc), kUiScaleMin, kUiScaleMax);
        g_applied_scale_pct = 0;
        syncUiScaleIfNeeded();

        int32_t ms = kMouseSensDefault;
        cfgGetInt("overlay", "mouse_sens", kMouseSensDefault, &ms);
        g_mouse_sens_pct = std::clamp(static_cast<int>(ms), kMouseSensMin, kMouseSensMax);

        int32_t fy = 0;
        cfgGetInt("overlay", "flip_y", 0, &fy);
        g_flip_y_mode = (fy == 1) ? FlipYMode::Normal :
                        (fy == 2) ? FlipYMode::Flipped : FlipYMode::Auto;
    }
    g_focus_body = false;
    g_want_pane_focus = true;
    g_imgui_wants_b = false;
    g_last_sidebar_focus = -1;
    g_rebind_state = 0;
    g_rebind_peak = 0;
    g_rebind_timer = 0.0f;
    g_mouse_in = HostMouseInput{};
    g_mouse_visible = false;
    g_mouse_x = static_cast<float>(g_hub_w) * 0.5f;
    g_mouse_y = static_cast<float>(g_hub_h) * 0.5f;
    g_prev_mouse_buttons = 0;
    g_hub_pos_custom = false;
    g_hub_pos_x = 0;
    g_hub_pos_y = 0;
    g_drag_accum_x = 0.0f;
    g_drag_accum_y = 0.0f;
    g_dragging_hub = false;
    g_resizing_hub = false;

    // Fire deferred on_init() for any sibling subsdk modules registered prior to hostInit().
    ensureValidSelection();
    for (auto& s : g_entries) {
        if (s.active && !s.init_called && s.desc.on_init) {
            s.init_called = true;
            s.desc.on_init(&g_api, s.desc.user_data);
        }
    }
    return true;
}

void hostShutdown() {
    for (int i = 0; i < static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES); ++i)
        apiUnregisterEntry(i);
    for (auto& s : g_entries) s = EntrySlot{};
    for (auto& c : g_cfg_slots) c = CfgSlot{};
    g_reg_seq = 0;
    g_selected_slot = -1;
    g_log_head = 0;
    g_log_count = 0;
    g_ft_head = 0;
    g_ft_count = 0;
    if (g_inited && ImGui::GetCurrentContext())
        ImGui::DestroyContext();
    g_font_alpha = nullptr;
    g_font_w = g_font_h = 0;
    g_font_regular = nullptr;
    g_font_large = nullptr;
    g_inited = false;
    g_overlay_open = false;
    g_toggle_combo = kDefaultToggleCombo;
    g_hub_w = kHubW;
    g_hub_h = kHubH;
    g_ui_scale_pct = 100;
    g_applied_scale_pct = 0;
    g_mouse_sens_pct = kMouseSensDefault;
    g_flip_y_mode = FlipYMode::Auto;
    g_focus_body = false;
    g_want_pane_focus = true;
    g_imgui_wants_b = false;
    g_last_sidebar_focus = -1;
    g_rebind_state = 0;
    g_rebind_peak = 0;
    g_rebind_timer = 0.0f;
    g_mouse_in = HostMouseInput{};
    g_mouse_visible = false;
    g_mouse_x = 310.0f;
    g_mouse_y = 220.0f;
    g_prev_mouse_buttons = 0;
    g_hub_pos_custom = false;
    g_hub_pos_x = 0;
    g_hub_pos_y = 0;
    g_drag_accum_x = 0.0f;
    g_drag_accum_y = 0.0f;
    g_dragging_hub = false;
    g_resizing_hub = false;
}

void hostRecordFrametimeUs(uint32_t dt_us,
                           float* out_fps,
                           float* out_avg_ms,
                           float* out_low1_fps,
                           float* out_min_ms,
                           float* out_max_ms) {
    if (dt_us > 0) {
        g_ft_hist[g_ft_head] = static_cast<float>(dt_us) * 0.001f;
        g_ft_head = (g_ft_head + 1) % kHistSize;
        if (g_ft_count < kHistSize) ++g_ft_count;
    }

    if (g_ft_count <= 0) {
        if (out_fps)      *out_fps      = 0.0f;
        if (out_avg_ms)   *out_avg_ms   = 0.0f;
        if (out_low1_fps) *out_low1_fps = 0.0f;
        if (out_min_ms)   *out_min_ms   = 0.0f;
        if (out_max_ms)   *out_max_ms   = 0.0f;
        return;
    }

    float sum = 0.0f;
    float mn = 1e9f, mx = 0.0f;
    float sorted[kHistSize];
    for (int i = 0; i < g_ft_count; ++i) {
        const float v = g_ft_hist[i];
        sorted[i] = v;
        sum += v;
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    for (int i = 1; i < g_ft_count; ++i) {
        const float key = sorted[i];
        int j = i - 1;
        while (j >= 0 && sorted[j] > key) {
            sorted[j + 1] = sorted[j];
            --j;
        }
        sorted[j + 1] = key;
    }
    const float avg = sum / static_cast<float>(g_ft_count);
    int p99_idx = (g_ft_count * 99) / 100;
    if (p99_idx >= g_ft_count) p99_idx = g_ft_count - 1;
    const float p99_ms = sorted[p99_idx];

    if (out_avg_ms)   *out_avg_ms   = avg;
    if (out_fps)      *out_fps      = avg > 0.01f ? (1000.0f / avg) : 0.0f;
    if (out_low1_fps) *out_low1_fps = p99_ms > 0.01f ? (1000.0f / p99_ms) : 0.0f;
    if (out_min_ms)   *out_min_ms   = mn;
    if (out_max_ms)   *out_max_ms   = mx;
}

void hostBeginFrame(const OunceFrameInfo& frame_info,
                    const OunceTelemetry& telemetry,
                    uint64_t buttons,
                    float dt_sec) {
    g_frame_info = frame_info;
    g_telemetry  = telemetry;
    g_last_dt    = (dt_sec > 0.001f && dt_sec < 0.25f) ? dt_sec : (1.0f / 60.0f);

    g_buttons_pressed = buttons & ~g_prev_buttons;
    g_prev_buttons    = buttons;
    g_buttons         = buttons;

    const uint64_t masked_btns = buttons & kValidComboMask;

    // Interactive hotkey rebind state machine (holds >=2 buttons, commits on release).
    if (g_rebind_state != 0) {
        g_rebind_timer += g_last_dt;
        if (g_rebind_timer > 6.0f) {
            g_rebind_state = 0;
            g_rebind_peak = 0;
        } else if (g_rebind_state == 1) {
            if (masked_btns == 0) {
                g_rebind_state = 2;
                g_rebind_peak = 0;
                g_rebind_timer = 0.0f;
            }
        } else if (g_rebind_state == 2) {
            if (masked_btns != 0) {
                g_rebind_peak |= masked_btns;
            } else if (g_rebind_peak != 0) {
                // Count set bits in g_rebind_peak.
                int bits = 0;
                for (uint64_t t = g_rebind_peak; t; t &= (t - 1)) ++bits;
                if (bits >= 2) {
                    hostSetToggleCombo(g_rebind_peak);
                    g_combo_latched = false;
                }
                g_rebind_state = 0;
                g_rebind_peak = 0;
            }
        }
    } else {
        // Rising-edge configurable hotkey toggle.
        const uint64_t req_combo = g_toggle_combo ? g_toggle_combo : kDefaultToggleCombo;
        const bool combo = (masked_btns & req_combo) == req_combo;
        if (combo && !g_combo_latched) {
            g_combo_latched = true;
            const bool next_open = !g_overlay_open;
            if (next_open) {
                g_focus_body = false;
                g_want_pane_focus = true;
                g_pending_left_exit = false;
                g_swallow_nav_mask = g_buttons & kValidComboMask;
                g_drag_accum_x = 0.0f;
                g_drag_accum_y = 0.0f;
                g_dragging_hub = false;
                g_resizing_hub = false;
            }
            apiSetOverlayOpen(next_open);
        } else if (!combo) {
            g_combo_latched = false;
        }

        if (g_overlay_open) {
            if ((g_buttons_pressed & OUNCE_BTN_B) && !g_imgui_wants_b) {
                apiSetOverlayOpen(false);
            } else if (g_buttons_pressed & (OUNCE_BTN_ZL | OUNCE_BTN_ZR)) {
                int slots[OUNCE_OVERLAY_MAX_ENTRIES];
                const int n = collectMenuSlots(slots, static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES));
                if (n > 1) {
                    int cur_pos = 0;
                    for (int i = 0; i < n; ++i)
                        if (slots[i] == g_selected_slot) cur_pos = i;
                    const int dir = (g_buttons_pressed & OUNCE_BTN_ZR) ? +1 : -1;
                    g_selected_slot = slots[(cur_pos + n + dir) % n];
                    if (g_focus_body)
                        g_want_pane_focus = true;
                }
            }
        }
    }

    for (auto& s : g_entries) {
        if (s.active && s.desc.on_update)
            s.desc.on_update(&g_api, g_last_dt, s.desc.user_data);
    }
}

bool hostRenderHud(uint8_t* out_rgb, int* out_w, int* out_h, int* out_corner) {
    if (!out_rgb) return false;
    g_hud_rgb    = out_rgb;
    g_hud_active = false;
    g_hud_w      = 0;
    g_hud_h      = 0;
    g_hud_corner = OUNCE_HUD_TOP_LEFT;

    // Invoke HUD-capable entries in deterministic (sort_order, reg_seq) order.
    int order[OUNCE_OVERLAY_MAX_ENTRIES];
    int count = 0;
    for (int i = 0; i < static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES); ++i) {
        if (g_entries[i].active &&
            g_entries[i].hud_enabled &&
            (g_entries[i].desc.flags & OUNCE_ENTRY_HAS_HUD) &&
            g_entries[i].desc.on_draw_hud) {
            order[count++] = i;
        }
    }
    for (int i = 1; i < count; ++i) {
        const int key = order[i];
        int j = i - 1;
        while (j >= 0) {
            const auto& a = g_entries[order[j]];
            const auto& b = g_entries[key];
            const bool swap = (a.desc.sort_order > b.desc.sort_order) ||
                              (a.desc.sort_order == b.desc.sort_order && a.reg_seq > b.reg_seq);
            if (!swap) break;
            order[j + 1] = order[j];
            --j;
        }
        order[j + 1] = key;
    }

    for (int i = 0; i < count; ++i) {
        auto& s = g_entries[order[i]];
        s.desc.on_draw_hud(&g_api, s.desc.user_data);
    }

    const bool drew = g_hud_active && g_hud_w > 0 && g_hud_h > 0;
    if (drew) {
        if (out_w)      *out_w      = g_hud_w;
        if (out_h)      *out_h      = g_hud_h;
        if (out_corner) *out_corner = g_hud_corner;
    }
    g_hud_rgb    = nullptr;
    g_hud_active = false;
    return drew;
}

bool hostIsOverlayOpen() { return g_overlay_open; }
void hostSetOverlayOpen(bool open) {
    if (open) {
        g_focus_body = false;
        g_want_pane_focus = true;
        g_drag_accum_x = 0.0f;
        g_drag_accum_y = 0.0f;
        g_dragging_hub = false;
        g_resizing_hub = false;
    }
    apiSetOverlayOpen(open);
}

void hostSetMouseInput(const HostMouseInput& mouse) {
    g_mouse_in = mouse;
}

uint64_t hostGetToggleCombo() { return g_toggle_combo; }

void hostSetToggleCombo(uint64_t mask) {
    mask &= kValidComboMask;
    if (mask == 0) mask = kDefaultToggleCombo;
    g_toggle_combo = mask;
    cfgSetInt("overlay", "key_combo", static_cast<int32_t>(static_cast<uint32_t>(mask)));
}

void hostFormatCombo(uint64_t mask, char* out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    out[0] = '\0';
    struct BtnName { uint64_t bit; const char* name; };
    static constexpr BtnName kNames[] = {
        {OUNCE_BTN_L,      "L"},      {OUNCE_BTN_R,      "R"},
        {OUNCE_BTN_ZL,     "ZL"},     {OUNCE_BTN_ZR,     "ZR"},
        {OUNCE_BTN_PLUS,   "PLUS"},   {OUNCE_BTN_MINUS,  "MINUS"},
        {OUNCE_BTN_LSTICK, "LS"},     {OUNCE_BTN_RSTICK, "RS"},
        {OUNCE_BTN_UP,     "DUP"},    {OUNCE_BTN_DOWN,   "DDOWN"},
        {OUNCE_BTN_LEFT,   "DLEFT"},  {OUNCE_BTN_RIGHT,  "DRIGHT"},
        {OUNCE_BTN_A,      "A"},      {OUNCE_BTN_B,      "B"},
        {OUNCE_BTN_X,      "X"},      {OUNCE_BTN_Y,      "Y"},
    };
    size_t pos = 0;
    for (const auto& b : kNames) {
        if ((mask & b.bit) == 0) continue;
        const size_t nlen = std::strlen(b.name);
        if (pos > 0 && pos + 1 < out_cap) out[pos++] = '+';
        for (size_t i = 0; i < nlen && pos + 1 < out_cap; ++i)
            out[pos++] = b.name[i];
    }
    out[pos] = '\0';
    if (pos == 0)
        copyBounded(out, out_cap, "PLUS+MINUS");
}

void hostStartComboRebind() {
    g_rebind_state = 1;
    g_rebind_peak = 0;
    g_rebind_timer = 0.0f;
}

bool hostIsRebindingCombo() { return g_rebind_state != 0; }

void hostGetHubSize(int* out_w, int* out_h) {
    if (out_w) *out_w = g_hub_w;
    if (out_h) *out_h = g_hub_h;
}

void hostSetHubSize(int w, int h) {
    g_hub_w = std::clamp(w, kHubMinW, kHubMaxW);
    g_hub_h = std::clamp(h, kHubMinH, kHubMaxH);
    cfgSetInt("overlay", "hub_w", g_hub_w);
    cfgSetInt("overlay", "hub_h", g_hub_h);
}

int hostGetUiScalePercent() { return g_ui_scale_pct; }

void hostSetUiScalePercent(int pct) {
    g_ui_scale_pct = std::clamp(pct, kUiScaleMin, kUiScaleMax);
    cfgSetInt("overlay", "ui_scale", g_ui_scale_pct);
}

int hostGetMouseSensPercent() { return g_mouse_sens_pct; }

void hostSetMouseSensPercent(int pct) {
    g_mouse_sens_pct = std::clamp(pct, kMouseSensMin, kMouseSensMax);
    cfgSetInt("overlay", "mouse_sens", g_mouse_sens_pct);
}

void hostApplySizePreset(int preset_idx) {
    struct SizePreset { int hw; int hh; int scale; };
    static constexpr SizePreset kPresets[4] = {
        {  620, 440, 100 }, // Small (Compact)
        {  820, 580, 125 }, // Medium
        { 1020, 720, 150 }, // Large
        { 1240, 880, 175 }, // XL (Docked / 4K)
    };
    const int idx = std::clamp(preset_idx, 0, 3);
    const auto& p = kPresets[idx];
    g_hub_w = p.hw;
    g_hub_h = p.hh;
    g_ui_scale_pct = p.scale;
    cfgSetInt("overlay", "hub_w", g_hub_w);
    cfgSetInt("overlay", "hub_h", g_hub_h);
    cfgSetInt("overlay", "ui_scale", g_ui_scale_pct);
}

FlipYMode hostGetFlipYMode() { return g_flip_y_mode; }

void hostSetFlipYMode(FlipYMode mode) {
    g_flip_y_mode = mode;
    cfgSetInt("overlay", "flip_y", static_cast<int32_t>(mode));
}

int hostListEntries(HostEntrySummary* out, int max_out) {
    if (!out || max_out <= 0) return 0;
    int order[OUNCE_OVERLAY_MAX_ENTRIES];
    int count = 0;
    for (int i = 0; i < static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES); ++i) {
        if (g_entries[i].active)
            order[count++] = i;
    }
    for (int i = 1; i < count; ++i) {
        const int key = order[i];
        int j = i - 1;
        while (j >= 0) {
            const auto& a = g_entries[order[j]];
            const auto& b = g_entries[key];
            const bool swap = (a.desc.sort_order > b.desc.sort_order) ||
                              (a.desc.sort_order == b.desc.sort_order && a.reg_seq > b.reg_seq);
            if (!swap) break;
            order[j + 1] = order[j];
            --j;
        }
        order[j + 1] = key;
    }
    int n = count < max_out ? count : max_out;
    for (int i = 0; i < n; ++i) {
        const EntrySlot& s = g_entries[order[i]];
        HostEntrySummary& dst = out[i];
        dst = {};
        copyBounded(dst.id, sizeof(dst.id), s.id);
        copyBounded(dst.title, sizeof(dst.title), s.title);
        copyBounded(dst.version, sizeof(dst.version), s.version);
        copyBounded(dst.author, sizeof(dst.author), s.author);
        dst.flags       = s.desc.flags;
        dst.hud_enabled = s.hud_enabled;
        dst.slot        = order[i];
    }
    return n;
}

bool hostSetEntryHudEnabled(int32_t slot, bool enabled) {
    if (slot < 0 || slot >= static_cast<int32_t>(OUNCE_OVERLAY_MAX_ENTRIES))
        return false;
    if (!g_entries[slot].active)
        return false;
    g_entries[slot].hud_enabled = enabled;
    return true;
}

bool hostSelectEntrySlot(int32_t slot) {
    if (slot < 0 || slot >= static_cast<int32_t>(OUNCE_OVERLAY_MAX_ENTRIES))
        return false;
    if (!g_entries[slot].active)
        return false;
    g_selected_slot = slot;
    g_focus_body = true;
    g_want_pane_focus = true;
    return true;
}

bool hostRenderHub(uint8_t* out_rgb, int* out_w, int* out_h,
                   int* out_pos_x, int* out_pos_y) {
    if (!g_inited || !g_overlay_open || !out_rgb)
        return false;

    syncUiScaleIfNeeded();

    const int tex_w = static_cast<int>(g_frame_info.swapchain_width);
    const int tex_h = static_cast<int>(g_frame_info.swapchain_height);
    const float ui_scale = static_cast<float>(g_ui_scale_pct) * 0.01f;

    auto computeClampedSize = [&]() {
        int rw = g_hub_w;
        int rh = g_hub_h;
        if (tex_w >= 320 && tex_h >= 240) {
            const int max_fit_w = tex_w - 64;
            const int max_fit_h = tex_h - 64;
            if (rw > max_fit_w) rw = std::max(240, max_fit_w);
            if (rh > max_fit_h) rh = std::max(200, max_fit_h);
        }
        rw = std::clamp(rw, 240, kHubMaxW);
        rh = std::clamp(rh, 200, kHubMaxH);
        return std::pair<int, int>{rw, rh};
    };

    auto [render_w, render_h] = computeClampedSize();

    // Compute or clamp Hub screen position (supports dragging anywhere on screen!).
    const int default_x = (tex_w > render_w) ? (tex_w - render_w) / 2 : 0;
    const int default_y = (tex_h > render_h) ? (tex_h - render_h) / 2 : 0;
    if (!g_hub_pos_custom) {
        g_hub_pos_x = default_x;
        g_hub_pos_y = default_y;
    }

    // Process Switch 2 Joy-Con 2 (nmouse) / USB mouse input: move, drag-titlebar, drag-resize, click, scroll.
    const HostMouseInput m = g_mouse_in;
    g_mouse_in.delta_x = 0;
    g_mouse_in.delta_y = 0;
    g_mouse_in.wheel_y = 0;

    const bool mouse_moved   = (m.delta_x != 0 || m.delta_y != 0 || m.wheel_y != 0);
    const bool mouse_left    = (m.buttons & 1u) != 0;
    const bool mouse_right   = (m.buttons & 2u) != 0;
    const bool mouse_middle  = (m.buttons & 4u) != 0;
    const bool left_pressed  = mouse_left && ((g_prev_mouse_buttons & 1u) == 0);
    const bool left_released = !mouse_left && ((g_prev_mouse_buttons & 1u) != 0);
    g_prev_mouse_buttons = m.buttons;

    if (m.active && (mouse_moved || m.buttons != 0)) {
        if (!g_mouse_visible) {
            g_mouse_visible = true;
            g_mouse_x = std::clamp(g_mouse_x, 0.0f, static_cast<float>(render_w - 1));
            g_mouse_y = std::clamp(g_mouse_y, 0.0f, static_cast<float>(render_h - 1));
        }
    } else if (g_buttons_pressed & (OUNCE_BTN_UP | OUNCE_BTN_DOWN | OUNCE_BTN_LEFT | OUNCE_BTN_RIGHT)) {
        g_mouse_visible = false;
    }

    const float title_h = 28.0f * ui_scale;
    const float grip_sz = 24.0f * ui_scale;
    const float sens    = static_cast<float>(g_mouse_sens_pct) * 0.01f;
    const float dx      = static_cast<float>(m.delta_x) * sens;
    const float dy      = static_cast<float>(m.delta_y) * sens;

    if (g_mouse_visible && left_pressed) {
        if (g_mouse_x >= static_cast<float>(render_w) - grip_sz &&
            g_mouse_y >= static_cast<float>(render_h) - grip_sz) {
            g_resizing_hub = true;
            g_drag_accum_x = 0.0f;
            g_drag_accum_y = 0.0f;
        } else if (g_mouse_y >= 0.0f && g_mouse_y < title_h) {
            g_dragging_hub = true;
            g_hub_pos_custom = true;
            g_drag_accum_x = 0.0f;
            g_drag_accum_y = 0.0f;
        }
    }

    if (left_released) {
        if (g_resizing_hub) {
            g_resizing_hub = false;
            hostSetHubSize(g_hub_w, g_hub_h);
        }
        g_dragging_hub = false;
        g_drag_accum_x = 0.0f;
        g_drag_accum_y = 0.0f;
    }

    if (g_dragging_hub && mouse_left) {
        g_drag_accum_x += dx;
        g_drag_accum_y += dy;
        const int step_x = static_cast<int>(g_drag_accum_x);
        const int step_y = static_cast<int>(g_drag_accum_y);
        g_drag_accum_x -= static_cast<float>(step_x);
        g_drag_accum_y -= static_cast<float>(step_y);
        g_hub_pos_x += step_x;
        g_hub_pos_y += step_y;
    } else if (g_resizing_hub && mouse_left) {
        g_drag_accum_x += dx;
        g_drag_accum_y += dy;
        const int step_x = static_cast<int>(g_drag_accum_x);
        const int step_y = static_cast<int>(g_drag_accum_y);
        g_drag_accum_x -= static_cast<float>(step_x);
        g_drag_accum_y -= static_cast<float>(step_y);
        g_hub_w = std::clamp(g_hub_w + step_x, kHubMinW, kHubMaxW);
        g_hub_h = std::clamp(g_hub_h + step_y, kHubMinH, kHubMaxH);
        auto next_sz = computeClampedSize();
        render_w = next_sz.first;
        render_h = next_sz.second;
        g_mouse_x = static_cast<float>(render_w) - 8.0f;
        g_mouse_y = static_cast<float>(render_h) - 8.0f;
    } else if (g_mouse_visible) {
        g_mouse_x = std::clamp(g_mouse_x + dx, 0.0f, static_cast<float>(render_w - 1));
        g_mouse_y = std::clamp(g_mouse_y + dy, 0.0f, static_cast<float>(render_h - 1));
    }

    if (tex_w > 0 && tex_h > 0) {
        g_hub_pos_x = std::clamp(g_hub_pos_x, 0, std::max(0, tex_w - render_w));
        g_hub_pos_y = std::clamp(g_hub_pos_y, 0, std::max(0, tex_h - render_h));
    }

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(render_w), static_cast<float>(render_h));
    io.DeltaTime   = g_last_dt;

    if (g_mouse_visible && !g_dragging_hub && !g_resizing_hub) {
        io.AddMousePosEvent(g_mouse_x, g_mouse_y);
        io.AddMouseButtonEvent(0, mouse_left);
        io.AddMouseButtonEvent(1, mouse_right);
        io.AddMouseButtonEvent(2, mouse_middle);
        if (m.wheel_y != 0)
            io.AddMouseWheelEvent(0.0f, static_cast<float>(m.wheel_y) * 0.25f);
        if (left_pressed && g_mouse_y >= title_h) {
            const float sb_w = std::min(178.0f * ui_scale, static_cast<float>(render_w) * 0.36f);
            g_focus_body = (g_mouse_x > sb_w + 14.0f);
        }
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        io.AddMouseButtonEvent(0, false);
        io.AddMouseButtonEvent(1, false);
        io.AddMouseButtonEvent(2, false);
    }

    // Clear any swallowed nav bits once the user releases those buttons.
    g_swallow_nav_mask &= g_buttons;

    // Explicit 2-pane focus crossing for CET 2-Pane Hub:
    //   - Sidebar + D-Pad Right -> jump focus directly INTO the active tab body,
    //     swallowing Right until released so it never double-presses on frame 2.
    //   - Tab Body + D-Pad Left -> let ImGui resolve NavMoveRequest (applies on next
    //     NewFrame); if NavId didn't move, pop focus BACK OUT to sidebar.
    if (g_rebind_state == 0 && !g_imgui_wants_b) {
        if (!g_focus_body && (g_buttons_pressed & OUNCE_BTN_RIGHT)) {
            g_focus_body = true;
            g_want_pane_focus = true;
            g_pending_left_exit = false;
            g_swallow_nav_mask |= OUNCE_BTN_RIGHT;
        } else if (g_focus_body && (g_buttons_pressed & OUNCE_BTN_LEFT)) {
            g_pending_left_exit = true;
            g_left_pre_nav_id = 0;
            if (ImGuiContext* ig = ImGui::GetCurrentContext())
                g_left_pre_nav_id = ig->NavId;
        }
    }

    const uint64_t nav_btns = (g_rebind_state == 0) ? (g_buttons & ~g_swallow_nav_mask) : 0ULL;
    io.AddKeyEvent(ImGuiKey_GamepadDpadUp,    (nav_btns & OUNCE_BTN_UP)    != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadDown,  (nav_btns & OUNCE_BTN_DOWN)  != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadLeft,  (nav_btns & OUNCE_BTN_LEFT)  != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadRight, (nav_btns & OUNCE_BTN_RIGHT) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadFaceDown,  (nav_btns & OUNCE_BTN_A)     != 0);
    io.AddKeyEvent(ImGuiKey_GamepadFaceRight, g_imgui_wants_b && ((nav_btns & OUNCE_BTN_B) != 0));

    ImGui::NewFrame();

    // Check deferred D-Pad Left exit after NewFrame() has applied last frame's NavMoveRequest.
    if (g_pending_left_exit && !(g_buttons_pressed & OUNCE_BTN_LEFT)) {
        g_pending_left_exit = false;
        ImGuiContext* ig = ImGui::GetCurrentContext();
        if (g_focus_body && (!ig || ig->NavId == g_left_pre_nav_id || ig->NavId == 0)) {
            g_focus_body = false;
            g_want_pane_focus = true;
            g_swallow_nav_mask |= OUNCE_BTN_LEFT;
        }
    }

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(static_cast<float>(render_w), static_cast<float>(render_h)), ImGuiCond_Always);

    char combo_str[48];
    hostFormatCombo(g_toggle_combo, combo_str, sizeof(combo_str));

    char title_bar[96];
    std::snprintf(title_bar, sizeof(title_bar),
                  "libinject   |   %016llX   |   %.0f FPS###LibInjectHub",
                  static_cast<unsigned long long>(g_frame_info.program_id),
                  g_frame_info.fps_avg);

    const ImGuiWindowFlags root_flags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar;

    ImGui::Begin(title_bar, nullptr, root_flags);

    int slots[OUNCE_OVERLAY_MAX_ENTRIES];
    const int n_menu = collectMenuSlots(slots, static_cast<int>(OUNCE_OVERLAY_MAX_ENTRIES));
    ensureValidSelection();

    const float footer_h = 30.0f * ui_scale;
    const float body_h   = std::max(60.0f, ImGui::GetContentRegionAvail().y - footer_h);

    const ImVec4 active_border   = ImVec4(0.22f, 0.80f, 0.48f, 0.95f);
    const ImVec4 inactive_border = ImVec4(0.22f, 0.26f, 0.34f, 0.85f);

    // Left Pane: Compact Module / Tab List (CET-style multi-module hub)
    const float sidebar_w = std::min(178.0f * ui_scale, static_cast<float>(render_w) * 0.36f);
    const bool focus_sidebar = (g_want_pane_focus && !g_focus_body);
    if (focus_sidebar)
        g_want_pane_focus = false;
    ImGui::PushStyleColor(ImGuiCol_Border, !g_focus_body ? active_border : inactive_border);
    ImGui::BeginChild("##EntriesSidebar", ImVec2(sidebar_w, body_h), ImGuiChildFlags_Borders);
    if (focus_sidebar) {
        ImGuiWindow* sw = ImGui::GetCurrentWindow();
        ImGui::FocusWindow(sw);
        ImGui::NavInitWindow(sw, false);
    }
    ImGui::TextDisabled("MODULES (%d)", n_menu);
    ImGui::Separator();
    int focused_sidebar_slot = -1;
    bool entered_body_by_select = false;
    for (int i = 0; i < n_menu; ++i) {
        const EntrySlot& s = g_entries[slots[i]];
        const bool is_sel = (slots[i] == g_selected_slot);
        if (ImGui::Selectable(s.title, is_sel)) {
            g_selected_slot = slots[i];
            g_focus_body = true;
            g_want_pane_focus = true;
            g_pending_left_exit = false;
            g_swallow_nav_mask |= OUNCE_BTN_A;
            entered_body_by_select = true;
        }
        if (ImGui::IsItemFocused()) {
            focused_sidebar_slot = slots[i];
        }
    }
    if (focused_sidebar_slot >= 0 && g_last_sidebar_focus >= 0 &&
        focused_sidebar_slot != g_last_sidebar_focus) {
        g_selected_slot = focused_sidebar_slot;
    }
    g_last_sidebar_focus = focused_sidebar_slot;
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::SameLine();

    // Right Pane: Active Module Tab Body
    const bool focus_body = (g_want_pane_focus && g_focus_body && !entered_body_by_select);
    if (focus_body)
        g_want_pane_focus = false;
    ImGui::PushStyleColor(ImGuiCol_Border, g_focus_body ? active_border : inactive_border);
    ImGui::BeginChild("##EntryBody", ImVec2(0.0f, body_h), ImGuiChildFlags_Borders);
    if (focus_body) {
        ImGuiWindow* bw = ImGui::GetCurrentWindow();
        ImGui::FocusWindow(bw);
        ImGui::NavInitWindow(bw, true);
    }
    if (g_selected_slot >= 0 && g_entries[g_selected_slot].active) {
        const EntrySlot& active = g_entries[g_selected_slot];
        ImGui::TextColored(ImVec4(0.28f, 0.85f, 0.56f, 1.0f), "%s", active.title);
        if (active.desc.version) {
            ImGui::SameLine();
            ImGui::TextDisabled("v%s", active.desc.version);
        }
        if (active.desc.author) {
            ImGui::SameLine();
            ImGui::TextDisabled("by %s", active.desc.author);
        }
        ImGui::Separator();
        if (active.desc.on_draw_entry)
            active.desc.on_draw_entry(&g_api, active.desc.user_data);
        else
            ImGui::TextDisabled("No menu UI registered for this module.");
    } else {
        ImGui::TextDisabled("No overlay modules registered.");
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Footer hint bar
    ImGui::Separator();
    if (g_rebind_state != 0) {
        ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.25f, 1.0f),
                           "Rebinding hotkey: hold 2+ buttons, then release...");
    } else if (!g_focus_body) {
        ImGui::TextDisabled("D-Pad Right / A: Enter Tab   ZL/ZR: Tab   B / %s: Close", combo_str);
    } else {
        ImGui::TextDisabled("D-Pad Left: Sidebar   A: Edit   ZL/ZR: Tab   B: Back/Close");
    }

    ImGui::End();

    // Optional detached windows when the overlay is open.
    for (auto& s : g_entries) {
        if (s.active && (s.desc.flags & OUNCE_ENTRY_DETACHED_WINDOW) && s.desc.on_draw_window)
            s.desc.on_draw_window(&g_api, s.desc.user_data);
    }

    // Draw bottom-right resize grip + crisp Switch 2 mouse arrow cursor on foreground layer.
    {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const bool grip_hot = g_resizing_hub ||
                              (g_mouse_visible &&
                               g_mouse_x >= static_cast<float>(render_w) - grip_sz &&
                               g_mouse_y >= static_cast<float>(render_h) - grip_sz);
        const ImU32 grip_col = grip_hot ? IM_COL32(64, 224, 136, 255) : IM_COL32(120, 140, 175, 180);
        const float rw_f = static_cast<float>(render_w);
        const float rh_f = static_cast<float>(render_h);
        for (int g = 0; g < 3; ++g) {
            const float d = (5.0f + static_cast<float>(g) * 5.0f) * ui_scale;
            fg->AddLine(ImVec2(rw_f - d, rh_f - 2.0f), ImVec2(rw_f - 2.0f, rh_f - d), grip_col, 1.5f);
        }

        if (g_mouse_visible) {
            const float s = ui_scale;
            const ImVec2 p0(g_mouse_x, g_mouse_y);
            const ImVec2 p1(g_mouse_x, g_mouse_y + 18.0f * s);
            const ImVec2 p2(g_mouse_x + 5.5f * s, g_mouse_y + 13.5f * s);
            const ImVec2 p3(g_mouse_x + 13.0f * s, g_mouse_y + 13.0f * s);
            const ImVec2 o1(g_mouse_x - 1.0f, g_mouse_y - 1.0f);
            const ImVec2 o2(g_mouse_x - 1.0f, g_mouse_y + 20.0f * s);
            const ImVec2 o3(g_mouse_x + 6.0f * s, g_mouse_y + 15.0f * s);
            const ImVec2 o4(g_mouse_x + 15.0f * s, g_mouse_y + 14.0f * s);
            fg->AddTriangleFilled(o1, o2, o3, IM_COL32(10, 12, 16, 255));
            fg->AddTriangleFilled(o1, o3, o4, IM_COL32(10, 12, 16, 255));
            fg->AddTriangleFilled(p0, p1, p2, IM_COL32(250, 252, 255, 255));
            fg->AddTriangleFilled(p0, p2, p3, IM_COL32(250, 252, 255, 255));
        }
    }

    // Track whether ImGui has an active widget (slider/input) or open popup (combo)
    // so pressing B cancels the widget instead of closing the whole overlay.
    g_imgui_wants_b = ImGui::IsAnyItemActive() ||
                      ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);

    ImGui::Render();
    rasterizeDrawData(ImGui::GetDrawData(), out_rgb, render_w, render_h);
    if (out_w)     *out_w     = render_w;
    if (out_h)     *out_h     = render_h;
    if (out_pos_x) *out_pos_x = g_hub_pos_x;
    if (out_pos_y) *out_pos_y = g_hub_pos_y;
    return true;
}

const OunceOverlayApi* hostGetApi() {
    return &g_api;
}

} // namespace ounce_overlay

extern "C" __attribute__((visibility("default")))
const OunceOverlayApi* ounceOverlayGetApi(uint32_t abi_version) {
    if (abi_version < OUNCE_OVERLAY_ABI_MIN_VERSION ||
        abi_version > OUNCE_OVERLAY_ABI_VERSION)
        return nullptr;
    return ounce_overlay::hostGetApi();
}

extern "C" __attribute__((visibility("default")))
const OunceOverlayApi* libinjectGetApi(uint32_t abi_version) {
    return ounceOverlayGetApi(abi_version);
}
