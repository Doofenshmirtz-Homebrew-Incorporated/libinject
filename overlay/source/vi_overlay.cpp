// SPDX-License-Identifier: MIT
#include "vi_overlay.hpp"
#include "ovl_host.hpp"
#include "vi2_probe.hpp"

#include <cstdio>
#include <cstring>

namespace mangohud {

namespace {

// Compact 5x7 ASCII bitmap font (ASCII 32..95, 5 columns per glyph, bit0=top).
static const uint8_t kFont5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x00,0x00,0x5F,0x00,0x00}, // '!'
    {0x00,0x07,0x00,0x07,0x00}, // '"'
    {0x14,0x7F,0x14,0x7F,0x14}, // '#'
    {0x24,0x2A,0x7F,0x2A,0x12}, // '$'
    {0x23,0x13,0x08,0x64,0x62}, // '%'
    {0x36,0x49,0x55,0x22,0x50}, // '&'
    {0x00,0x05,0x03,0x00,0x00}, // '''
    {0x00,0x1C,0x22,0x41,0x00}, // '('
    {0x00,0x41,0x22,0x1C,0x00}, // ')'
    {0x14,0x08,0x3E,0x08,0x14}, // '*'
    {0x08,0x08,0x3E,0x08,0x08}, // '+'
    {0x00,0x50,0x30,0x00,0x00}, // ','
    {0x08,0x08,0x08,0x08,0x08}, // '-'
    {0x00,0x60,0x60,0x00,0x00}, // '.'
    {0x20,0x10,0x08,0x04,0x02}, // '/'
    {0x3E,0x51,0x49,0x45,0x3E}, // '0'
    {0x00,0x42,0x7F,0x40,0x00}, // '1'
    {0x42,0x61,0x51,0x49,0x46}, // '2'
    {0x21,0x41,0x45,0x4B,0x31}, // '3'
    {0x18,0x14,0x12,0x7F,0x10}, // '4'
    {0x27,0x45,0x45,0x45,0x39}, // '5'
    {0x3C,0x4A,0x49,0x49,0x30}, // '6'
    {0x01,0x71,0x09,0x05,0x03}, // '7'
    {0x36,0x49,0x49,0x49,0x36}, // '8'
    {0x06,0x49,0x49,0x29,0x1E}, // '9'
    {0x00,0x36,0x36,0x00,0x00}, // ':'
    {0x00,0x56,0x36,0x00,0x00}, // ';'
    {0x08,0x14,0x22,0x41,0x00}, // '<'
    {0x14,0x14,0x14,0x14,0x14}, // '='
    {0x00,0x41,0x22,0x14,0x08}, // '>'
    {0x02,0x01,0x51,0x09,0x06}, // '?'
    {0x32,0x49,0x79,0x41,0x3E}, // '@'
    {0x7E,0x11,0x11,0x11,0x7E}, // 'A'
    {0x7F,0x49,0x49,0x49,0x36}, // 'B'
    {0x3E,0x41,0x41,0x41,0x22}, // 'C'
    {0x7F,0x41,0x41,0x22,0x1C}, // 'D'
    {0x7F,0x49,0x49,0x49,0x41}, // 'E'
    {0x7F,0x09,0x09,0x09,0x01}, // 'F'
    {0x3E,0x41,0x49,0x49,0x7A}, // 'G'
    {0x7F,0x08,0x08,0x08,0x7F}, // 'H'
    {0x00,0x41,0x7F,0x41,0x00}, // 'I'
    {0x20,0x40,0x41,0x3F,0x01}, // 'J'
    {0x7F,0x08,0x14,0x22,0x41}, // 'K'
    {0x7F,0x40,0x40,0x40,0x40}, // 'L'
    {0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
    {0x7F,0x04,0x08,0x10,0x7F}, // 'N'
    {0x3E,0x41,0x41,0x41,0x3E}, // 'O'
    {0x7F,0x09,0x09,0x09,0x06}, // 'P'
    {0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
    {0x7F,0x09,0x19,0x29,0x46}, // 'R'
    {0x46,0x49,0x49,0x49,0x31}, // 'S'
    {0x01,0x01,0x7F,0x01,0x01}, // 'T'
    {0x3F,0x40,0x40,0x40,0x3F}, // 'U'
    {0x1F,0x20,0x40,0x20,0x1F}, // 'V'
    {0x3F,0x40,0x38,0x40,0x3F}, // 'W'
    {0x63,0x14,0x08,0x14,0x63}, // 'X'
    {0x07,0x08,0x70,0x08,0x07}, // 'Y'
    {0x61,0x51,0x49,0x45,0x43}, // 'Z'
    {0x00,0x7F,0x41,0x41,0x00}, // '['
    {0x02,0x04,0x08,0x10,0x20}, // '\'
    {0x00,0x41,0x41,0x7F,0x00}, // ']'
    {0x04,0x02,0x01,0x02,0x04}, // '^'
    {0x40,0x40,0x40,0x40,0x40}, // '_'
};

constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

void putPixel(uint32_t* fb, uint32_t stride_px, int x, int y, uint32_t col) {
    if (x < 0 || y < 0 || x >= static_cast<int>(ViOverlay::kWidth) ||
        y >= static_cast<int>(ViOverlay::kHeight))
        return;
    fb[static_cast<size_t>(y) * stride_px + static_cast<size_t>(x)] = col;
}

void fillRect(uint32_t* fb, uint32_t stride_px, int x, int y, int w, int h, uint32_t col) {
    for (int py = y; py < y + h; ++py)
        for (int px = x; px < x + w; ++px)
            putPixel(fb, stride_px, px, py, col);
}

void drawText(uint32_t* fb, uint32_t stride_px, int x, int y, const char* s, uint32_t col, int scale = 2) {
    for (; *s; ++s) {
        char c = *s;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (c < 32 || c > 95) c = ' ';
        const uint8_t* glyph = kFont5x7[c - 32];
        for (int cx = 0; cx < 5; ++cx) {
            const uint8_t bits = glyph[cx];
            for (int cy = 0; cy < 7; ++cy) {
                if (bits & (1u << cy))
                    fillRect(fb, stride_px, x + cx * scale, y + cy * scale, scale, scale, col);
            }
        }
        x += 6 * scale;
    }
}

const char* shortApi(uint8_t api) {
    switch (static_cast<MangoHudApi>(api)) {
    case MangoHudApi_Nvn1:    return "NVN";
    case MangoHudApi_Nvn2:    return "NVN2";
    case MangoHudApi_Vulkan:  return "VK";
    case MangoHudApi_OpenGL:  return "GL";
    case MangoHudApi_Drako3d: return "DK";
    default:                  return "SW2";
    }
}

} // namespace

Result ViOverlay::initialize(int* out_service_tier) {
    if (out_service_tier) *out_service_tier = -1;
#if defined(__SWITCH2__)
    // On Switch 2, libounce's framebufferCreate() and vi2Initialize() both call
    // gsvInitialize() -> appletInitialize(), which deadlocks AM/VI if called from
    // an AppletType_None background plugin. Use direct vi2:v IGrvisorSession +
    // IUserQuickSession pitch-linear RGBA8888 overlay instead.
    if (appletGetAppletType() == AppletType_None) {
        const Result rc = m_vi2_global.initialize(m_log_fn, m_log_user);
        if (R_SUCCEEDED(rc)) {
            m_use_vi2_global = true;
            m_ready = true;
            if (out_service_tier) *out_service_tier = 2;
        }
        return rc;
    }
#endif
    // Only use Manager (vi:m) or System (vi:s) for a resident overlay layer.
    // NEVER fall back to ViServiceType_Application (vi:u): holding the single
    // application layer from a background plugin blocks games and HBMenu from
    // creating their own vi:u layer.
    static const ViServiceType kTiers[2] = {
        ViServiceType_Manager, ViServiceType_System
    };
    Result rc = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    for (int i = 0; i < 2; ++i) {
        rc = viInitialize(kTiers[i]);
        if (R_SUCCEEDED(rc)) {
            m_vi_inited = true;
            if (out_service_tier) *out_service_tier = i;
            break;
        }
    }
    if (R_FAILED(rc)) return rc;

    rc = viOpenDefaultDisplay(&m_display);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_display_open = true;

    rc = viCreateLayer(&m_display, &m_layer);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_layer_open = true;

    (void)viSetLayerScalingMode(&m_layer, ViScalingMode_FitToLayer);
    (void)viSetLayerSize(&m_layer, static_cast<s32>(kWidth), static_cast<s32>(kHeight));
    (void)viSetLayerPosition(&m_layer, 16.0f, 16.0f);
    (void)viSetLayerZ(&m_layer, 100);

    rc = nwindowCreateFromLayer(&m_win, &m_layer);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_win_open = true;

    rc = framebufferCreate(&m_fb, &m_win, kWidth, kHeight, PIXEL_FORMAT_RGBA_8888, 2);
    if (R_FAILED(rc)) { shutdown(); return rc; }
    m_fb_open = true;

    m_ready = true;
    return 0;
}

void ViOverlay::shutdown() {
    if (m_use_vi2_global) {
        m_vi2_global.shutdown();
        m_use_vi2_global = false;
    }
    if (m_fb_open)      { framebufferClose(&m_fb);    m_fb_open = false; }
    if (m_win_open)     { nwindowClose(&m_win);       m_win_open = false; }
    if (m_layer_open)   { viCloseLayer(&m_layer);     m_layer_open = false; }
    if (m_display_open) { viCloseDisplay(&m_display); m_display_open = false; }
    if (m_vi_inited)    { viExit();                   m_vi_inited = false; }
    m_ready = false;
}

void ViOverlay::draw(const FrameStats& stats, const float* graph_ms, size_t graph_count,
                     const MangoHudFrameSample& frame, const MangoHudTelemetry& tel,
                     bool has_game_frames) {
    if (!m_ready)
        return;

    uint32_t* fb = nullptr;
    uint32_t stride_px = 0;
    if (m_use_vi2_global) {
        uint32_t* full_fb = m_vi2_global.beginFrame(&stride_px);
        if (!full_fb)
            return;
        std::memset(full_fb, 0, Vi2GlobalOverlay::kSingleBufBytes);
        // Composite Ultrahand / Switch 1 .ovl (448x720) onto the left side of the 1280x720 plane.
        (void)ovlHostBlitToRgba8888(full_fb, Vi2GlobalOverlay::kWidth, Vi2GlobalOverlay::kHeight, stride_px);
        // Position the 320x136 MangoHud HUD cleanly at top-right so it never overlaps Ultrahand.
        const uint32_t hud_x = Vi2GlobalOverlay::kWidth - kWidth - 16u;
        fb = full_fb + 16u * stride_px + hud_x;
    } else {
        u32 stride_bytes = 0;
        fb = reinterpret_cast<uint32_t*>(framebufferBegin(&m_fb, &stride_bytes));
        if (!fb)
            return;
        stride_px = stride_bytes / 4u;
    }

    if (!m_visible) {
        if (m_use_vi2_global) {
            m_vi2_global.presentFrame();
        } else {
            for (uint32_t y = 0; y < kHeight; ++y)
                std::memset(fb + y * stride_px, 0, kWidth * 4u);
            framebufferEnd(&m_fb);
        }
        return;
    }

    // Translucent dark MangoHud backdrop
    const uint32_t c_bg    = rgba(14, 16, 20, 175);
    const uint32_t c_text  = rgba(245, 245, 245, 255);
    const uint32_t c_gpu   = rgba(46, 204, 113, 255);
    const uint32_t c_ram   = rgba(194, 110, 242, 255);
    const uint32_t c_bat   = rgba(255, 170, 0, 255);
    const uint32_t c_graph = rgba(0, 255, 80, 255);
    const uint32_t c_gbg   = rgba(8, 10, 12, 210);

    fillRect(fb, stride_px, 0, 0, kWidth, kHeight, c_bg);

    char line[48];
    int y = 8;

    // Row 1: API + FPS + ms
    drawText(fb, stride_px, 8, y, shortApi(frame.api), c_gpu, 2);
    if (has_game_frames && stats.total_frames > 0) {
        std::snprintf(line, sizeof(line), "%3.0f FPS %4.1fMS", stats.fps_avg, stats.frametime_avg_ms);
    } else {
        std::snprintf(line, sizeof(line), "WAITING GAME...");
    }
    drawText(fb, stride_px, 68, y, line, c_text, 2);
    y += 18;

    // Row 2: 1% & 0.1% lows
    if (has_game_frames && stats.total_frames >= 10) {
        std::snprintf(line, sizeof(line), "1%% %3.0f  0.1%% %3.0f", stats.fps_1pct_low, stats.fps_01pct_low);
        drawText(fb, stride_px, 8, y, line, c_text, 2);
    }
    y += 18;

    // Row 3: GPU / CPU telemetry (when available)
    if (tel.valid_mask & (MANGOHUD_TEL_VALID_CLOCKS | MANGOHUD_TEL_VALID_TEMPS)) {
        drawText(fb, stride_px, 8, y, "GPU", c_gpu, 2);
        std::snprintf(line, sizeof(line), "%uMHZ %dC",
                      tel.gpu_mhz, tel.soc_temp_mc != MANGOHUD_TEMP_NA ? tel.soc_temp_mc / 1000 : 0);
        drawText(fb, stride_px, 68, y, line, c_text, 2);
        y += 18;
    }

    if (frame.mem_used_bytes > 0) {
        drawText(fb, stride_px, 8, y, "RAM", c_ram, 2);
        const unsigned mb = static_cast<unsigned>(frame.mem_used_bytes / (1024ULL * 1024ULL));
        std::snprintf(line, sizeof(line), "%uMB", mb);
        drawText(fb, stride_px, 68, y, line, c_text, 2);
        y += 18;
    } else if (tel.valid_mask & MANGOHUD_TEL_VALID_BATTERY) {
        drawText(fb, stride_px, 8, y, "BAT", c_bat, 2);
        std::snprintf(line, sizeof(line), "%u%%%s", tel.battery_permille / 10u, tel.charging == 1 ? "+" : "");
        drawText(fb, stride_px, 68, y, line, c_text, 2);
        y += 18;
    }

    // Frametime graph box at bottom
    const int gx = 8, gy = kHeight - 40, gw = kWidth - 16, gh = 32;
    fillRect(fb, stride_px, gx, gy, gw, gh, c_gbg);
    if (graph_ms && graph_count > 1) {
        const size_t step = graph_count > static_cast<size_t>(gw) ? 1 : 0;
        (void)step;
        for (int x = 0; x < gw; ++x) {
            const size_t idx = (static_cast<size_t>(x) * graph_count) / static_cast<size_t>(gw);
            float ms = graph_ms[idx];
            if (ms < 0.0f) ms = 0.0f;
            if (ms > 50.0f) ms = 50.0f;
            const int py = gy + gh - 1 - static_cast<int>((ms / 50.0f) * static_cast<float>(gh - 2));
            putPixel(fb, stride_px, gx + x, py, c_graph);
            if (py + 1 < gy + gh) putPixel(fb, stride_px, gx + x, py + 1, c_graph);
        }
    }

    if (m_use_vi2_global) {
        m_vi2_global.presentFrame();
    } else {
        framebufferEnd(&m_fb);
    }
}

} // namespace mangohud
