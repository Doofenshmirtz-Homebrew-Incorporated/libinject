// SPDX-License-Identifier: MIT
#include "vi_overlay.hpp"
#include "ovl_host.hpp"
#include "../../hook/source/program/mangohud_font.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mangohud {

namespace {

// Exact 1:1 flightlessmango/MangoHud default color palette (0xRRGGBB).
constexpr uint32_t kColBg      = 0x020202u;
constexpr uint32_t kColGraphBg = 0x181818u;
constexpr uint32_t kColGpu     = 0x2E9762u;
constexpr uint32_t kColCpu     = 0x2E97CBu;
constexpr uint32_t kColRam     = 0xC26693u;
constexpr uint32_t kColApi     = 0xEB5B5Bu;
constexpr uint32_t kColBat     = 0xFF9078u;
constexpr uint32_t kColText    = 0xFFFFFFu;
constexpr uint32_t kColMuted   = 0xC3C3C3u;
constexpr uint32_t kColGraphLn = 0x00FF00u;

inline void unpackRgb(uint32_t rgb, uint8_t* r, uint8_t* g, uint8_t* b) {
    *r = static_cast<uint8_t>((rgb >> 16) & 0xFFu);
    *g = static_cast<uint8_t>((rgb >>  8) & 0xFFu);
    *b = static_cast<uint8_t>( rgb        & 0xFFu);
}

inline uint32_t packRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

void blendPixel(uint32_t* fb, uint32_t stride_px, int max_w, int max_h,
                int x, int y, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (x < 0 || y < 0 || x >= max_w || y >= max_h || sa == 0)
        return;
    uint32_t& dst = fb[static_cast<size_t>(y) * stride_px + static_cast<size_t>(x)];
    if (sa == 255) {
        dst = packRgba(sr, sg, sb, 255);
        return;
    }
    const uint32_t d  = dst;
    const uint32_t dr =  d        & 0xFFu;
    const uint32_t dg = (d >>  8) & 0xFFu;
    const uint32_t db = (d >> 16) & 0xFFu;
    const uint32_t da = (d >> 24) & 0xFFu;
    const uint32_t inv = 255u - sa;
    const uint8_t or_ = static_cast<uint8_t>((sr * sa + dr * inv) / 255u);
    const uint8_t og_ = static_cast<uint8_t>((sg * sa + dg * inv) / 255u);
    const uint8_t ob_ = static_cast<uint8_t>((sb * sa + db * inv) / 255u);
    const uint8_t oa_ = static_cast<uint8_t>(sa + (da * inv) / 255u);
    dst = packRgba(or_, og_, ob_, oa_);
}

void fillRect(uint32_t* fb, uint32_t stride_px, int max_w, int max_h,
              int x, int y, int w, int h, uint32_t rgb, uint8_t a) {
    uint8_t r, g, b;
    unpackRgb(rgb, &r, &g, &b);
    const uint32_t solid = packRgba(r, g, b, a);
    for (int py = y; py < y + h; ++py) {
        if (py < 0 || py >= max_h) continue;
        for (int px = x; px < x + w; ++px) {
            if (px < 0 || px >= max_w) continue;
            fb[static_cast<size_t>(py) * stride_px + static_cast<size_t>(px)] = solid;
        }
    }
}

void drawLine(uint32_t* fb, uint32_t stride_px, int max_w, int max_h,
              int x0, int y0, int x1, int y1, uint32_t rgb, int thickness) {
    uint8_t r, g, b;
    unpackRgb(rgb, &r, &g, &b);
    const int dx = std::abs(x1 - x0);
    const int dy = std::abs(y1 - y0);
    const int sx = (x0 < x1) ? 1 : -1;
    const int sy = (y0 < y1) ? 1 : -1;
    int err = dx - dy;
    while (true) {
        for (int oy = 0; oy < thickness; ++oy)
            for (int ox = 0; ox < thickness; ++ox)
                blendPixel(fb, stride_px, max_w, max_h, x0 + ox, y0 + oy, r, g, b, 255);
        if (x0 == x1 && y0 == y1)
            break;
        const int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

int measureText(const char* s, bool small_font) {
    if (!s) return 0;
    const AaGlyph* glyphs = small_font ? kFont18Glyphs : kFont24Glyphs;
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

void drawTextRaw(uint32_t* fb, uint32_t stride_px, int max_w, int max_h,
                 int x, int y, const char* s, uint8_t r, uint8_t g, uint8_t b, bool small_font) {
    if (!s) return;
    const AaGlyph* glyphs = small_font ? kFont18Glyphs : kFont24Glyphs;
    const uint8_t* atlas  = small_font ? kFont18Alpha  : kFont24Alpha;
    int pen_x = x;
    for (; *s; ++s) {
        unsigned char c = static_cast<unsigned char>(*s);
        if (c == 0xC2 && static_cast<unsigned char>(s[1]) == 0xB0) {
            c = 127;
            ++s;
        }
        if (c < 32 || c > 127) c = ' ';
        const AaGlyph& gl = glyphs[c - 32];
        if (gl.w > 0 && gl.h > 0) {
            const uint8_t* src = atlas + gl.offset;
            for (int gy = 0; gy < gl.h; ++gy) {
                for (int gx = 0; gx < gl.w; ++gx) {
                    const uint8_t a = src[gy * gl.w + gx];
                    if (a)
                        blendPixel(fb, stride_px, max_w, max_h,
                                   pen_x + gl.xoff + gx, y + gl.yoff + gy, r, g, b, a);
                }
            }
        }
        pen_x += gl.advance;
    }
}

void drawText(uint32_t* fb, uint32_t stride_px, int max_w, int max_h,
              int x, int y, const char* text, uint32_t rgb, bool small_font = false) {
    uint8_t r, g, b;
    unpackRgb(rgb, &r, &g, &b);
    drawTextRaw(fb, stride_px, max_w, max_h, x + 1, y + 1, text, 0, 0, 0, small_font);
    drawTextRaw(fb, stride_px, max_w, max_h, x, y, text, r, g, b, small_font);
}

void drawTextRight(uint32_t* fb, uint32_t stride_px, int max_w, int max_h,
                   int right_x, int y, const char* text, uint32_t rgb, bool small_font = false) {
    drawText(fb, stride_px, max_w, max_h, right_x - measureText(text, small_font), y, text, rgb, small_font);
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

    // Exact 1:1 MangoHud layout (matches modules/mangohud/mangohud_mod.cpp)
    constexpr int W         = static_cast<int>(kWidth);
    constexpr int padX      = 12;
    constexpr int col2Right = 212;
    constexpr int rowH      = 26;
    constexpr int rightX    = W - padX;

    const bool has_gpu = (tel.valid_mask & (MANGOHUD_TEL_VALID_CLOCKS | MANGOHUD_TEL_VALID_TEMPS)) != 0;
    const bool has_cpu = (tel.valid_mask & (MANGOHUD_TEL_VALID_CLOCKS | MANGOHUD_TEL_VALID_TEMPS | MANGOHUD_TEL_VALID_LOAD)) != 0;
    const bool has_ram = frame.mem_used_bytes > 0;
    const bool has_bat = (tel.valid_mask & (MANGOHUD_TEL_VALID_BATTERY | MANGOHUD_TEL_VALID_FAN)) != 0;
    const bool has_res = (frame.width > 0 && frame.height > 0);
    const bool has_fps = (has_game_frames && stats.total_frames > 0);

    int total_h = 8;
    if (has_gpu) total_h += rowH;
    if (has_cpu) total_h += rowH;
    if (has_ram) total_h += rowH;
    total_h += rowH; // API / FPS row
    if (has_fps && stats.total_frames >= 10) total_h += rowH; // 1% low
    if (has_bat) total_h += rowH;
    if (has_res) total_h += 22;
    if (has_fps && graph_ms && graph_count > 1) total_h += 76;
    total_h += 8;
    if (total_h > static_cast<int>(kHeight)) total_h = static_cast<int>(kHeight);

    fillRect(fb, stride_px, W, total_h, 0, 0, W, total_h, kColBg, 185);

    int y = 8;
    char buf[64];

    if (has_gpu) {
        drawText(fb, stride_px, W, total_h, padX, y, "GPU", kColGpu, false);
        if ((tel.valid_mask & MANGOHUD_TEL_VALID_TEMPS) && tel.soc_temp_mc != MANGOHUD_TEMP_NA) {
            std::snprintf(buf, sizeof(buf), "%d\xC2\xB0""C", tel.soc_temp_mc / 1000);
            drawTextRight(fb, stride_px, W, total_h, col2Right, y, buf, kColText, false);
        }
        if ((tel.valid_mask & MANGOHUD_TEL_VALID_CLOCKS) && tel.gpu_mhz > 0) {
            std::snprintf(buf, sizeof(buf), "%uMHz", tel.gpu_mhz);
            drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColText, false);
        }
        y += rowH;
    }

    if (has_cpu) {
        drawText(fb, stride_px, W, total_h, padX, y, "CPU", kColCpu, false);
        if ((tel.valid_mask & MANGOHUD_TEL_VALID_TEMPS) && tel.pcb_temp_mc != MANGOHUD_TEMP_NA) {
            std::snprintf(buf, sizeof(buf), "%d\xC2\xB0""C", tel.pcb_temp_mc / 1000);
            drawTextRight(fb, stride_px, W, total_h, col2Right, y, buf, kColText, false);
        } else if ((tel.valid_mask & MANGOHUD_TEL_VALID_LOAD) && tel.cpu_load_permille != MANGOHUD_U16_NA) {
            std::snprintf(buf, sizeof(buf), "%u%%", static_cast<unsigned>(tel.cpu_load_permille / 10u));
            drawTextRight(fb, stride_px, W, total_h, col2Right, y, buf, kColText, false);
        }
        if ((tel.valid_mask & MANGOHUD_TEL_VALID_CLOCKS) && tel.cpu_mhz > 0) {
            std::snprintf(buf, sizeof(buf), "%uMHz", tel.cpu_mhz);
            drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColText, false);
        }
        y += rowH;
    }

    if (has_ram) {
        drawText(fb, stride_px, W, total_h, padX, y, "RAM", kColRam, false);
        const float used_gb = static_cast<float>(frame.mem_used_bytes) / (1024.0f * 1024.0f * 1024.0f);
        std::snprintf(buf, sizeof(buf), "%.1fGB", used_gb);
        drawTextRight(fb, stride_px, W, total_h, col2Right, y, buf, kColText, false);
        if (frame.mem_total_bytes > 0) {
            const float tot_gb = static_cast<float>(frame.mem_total_bytes) / (1024.0f * 1024.0f * 1024.0f);
            std::snprintf(buf, sizeof(buf), "/%.1fGB", tot_gb);
            drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColMuted, true);
        }
        y += rowH;
    }

    drawText(fb, stride_px, W, total_h, padX, y, shortApi(frame.api), kColApi, false);
    if (has_fps) {
        std::snprintf(buf, sizeof(buf), "%.0fFPS", stats.fps_avg);
        drawTextRight(fb, stride_px, W, total_h, col2Right, y, buf, kColText, false);
        std::snprintf(buf, sizeof(buf), "%.1fms", stats.frametime_avg_ms);
        drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColText, false);
    } else if ((tel.valid_mask & MANGOHUD_TEL_VALID_CLOCKS) && tel.emc_mhz > 0) {
        std::snprintf(buf, sizeof(buf), "EMC %uMHz", tel.emc_mhz);
        drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColMuted, true);
    }
    y += rowH;

    if (has_fps && stats.total_frames >= 10) {
        drawText(fb, stride_px, W, total_h, padX, y, "1%", kColText, false);
        std::snprintf(buf, sizeof(buf), "%.0fFPS", stats.fps_1pct_low);
        drawTextRight(fb, stride_px, W, total_h, col2Right, y, buf, kColText, false);
        y += rowH;
    }

    if (has_bat) {
        drawText(fb, stride_px, W, total_h, padX, y, "BAT", kColBat, false);
        if ((tel.valid_mask & MANGOHUD_TEL_VALID_BATTERY) && tel.battery_permille != MANGOHUD_U16_NA) {
            std::snprintf(buf, sizeof(buf), "%u%%%s",
                          static_cast<unsigned>(tel.battery_permille / 10u),
                          tel.charging == 1 ? "+" : "");
            drawTextRight(fb, stride_px, W, total_h, col2Right, y, buf, kColText, false);
        }
        if ((tel.valid_mask & MANGOHUD_TEL_VALID_FAN) && tel.fan_duty_permille != MANGOHUD_U16_NA) {
            std::snprintf(buf, sizeof(buf), "FAN %u%%", static_cast<unsigned>(tel.fan_duty_permille / 10u));
            drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColText, true);
        }
        y += rowH;
    }

    if (has_res) {
        drawText(fb, stride_px, W, total_h, padX, y, "RES", kColMuted, true);
        std::snprintf(buf, sizeof(buf), "%ux%u", frame.width, frame.height);
        drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColText, true);
        y += 22;
    }

    if (has_fps && graph_ms && graph_count > 1) {
        drawText(fb, stride_px, W, total_h, padX, y, "Frametime", kColText, true);
        std::snprintf(buf, sizeof(buf), "%.1fms", stats.frametime_avg_ms);
        drawTextRight(fb, stride_px, W, total_h, rightX, y, buf, kColText, true);
        y += 20;

        const int gx = padX;
        const int gw = W - 2 * padX;
        const int gh = total_h - y - 8;
        if (gh > 4) {
            fillRect(fb, stride_px, W, total_h, gx, y, gw, gh, kColGraphBg, 255);
            int prev_x = -1, prev_y = -1;
            const size_t denom = (graph_count > 1) ? (graph_count - 1) : 1;
            for (size_t i = 0; i < graph_count; ++i) {
                float ms = graph_ms[i];
                if (ms < 0.0f) ms = 0.0f;
                if (ms > 50.0f) ms = 50.0f;
                const int px = gx + static_cast<int>((i * static_cast<size_t>(gw - 1)) / denom);
                const int py = y + gh - 2 - static_cast<int>((ms / 50.0f) * static_cast<float>(gh - 4));
                if (prev_x >= 0)
                    drawLine(fb, stride_px, W, total_h, prev_x, prev_y, px, py, kColGraphLn, 2);
                prev_x = px;
                prev_y = py;
            }
        }
    }

    if (m_use_vi2_global) {
        m_vi2_global.presentFrame();
    } else {
        framebufferEnd(&m_fb);
    }
}

} // namespace mangohud
