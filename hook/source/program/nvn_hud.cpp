// SPDX-License-Identifier: MIT
// In-game NVN1 DMA compositor for libinject (OunceOverlay).
// Module-agnostic: blits both the active module HUD canvas (api->hud) and the
// compact 2-pane CET-style Base Hub (620x440, Dear ImGui 1.91.8 + Karla TTF)
// via pure DMA (nvnCommandBufferCopyBufferToTexture) without touching game state.
#include "nvn_hud.hpp"
#include "overlay_host.hpp"
#include "../lib/kaihen/libinject_client.h"
#include "../lib/kaihen/ovlloader_client.h"

#include <cstdio>
#include <cstring>
#include <type_traits>

namespace mangohud {

namespace {

constexpr int kMargin = 32;

// Pool layout (total = 23680 KiB = 23.12 MiB, 4 KiB-aligned):
//   [0..2)  HUD staging slots:  2 *   480 KiB =   960 KiB (360*340*4   =    489,600 B)
//   [2..4)  Hub/Ovl slots:      2 * 11344 KiB = 22688 KiB (1344*2160*4 = 11,612,160 B, full 4K height)
//   [4..6)  Command memory:     2 *    16 KiB =    32 KiB
// Note: For 8-Bpp HDR formats (RGBA16F / RGBX16F), HUD and Hub are blitted in
// two horizontal strips (each half height) so they fit cleanly in the exact
// same staging slots with zero extra memory!
constexpr size_t kHudSlotBytes = 480 * 1024;
constexpr size_t kHubSlotBytes = 11344 * 1024;
constexpr size_t kCmdBytes     = 16 * 1024;
constexpr size_t kPoolBytes    = 2 * kHudSlotBytes + 2 * kHubSlotBytes + 2 * kCmdBytes;
constexpr size_t kCtrlBytes    = 8 * 1024;
static_assert(kHudSlotBytes >= static_cast<size_t>(ounce_overlay::kHudMaxW) *
                               static_cast<size_t>(ounce_overlay::kHudMaxH) * 4u,
              "HUD staging slot too small");
static_assert(kHubSlotBytes >= static_cast<size_t>(ounce_overlay::kHubMaxPixels) * 4u,
              "Hub staging slot too small for kHubMaxW x kHubMaxH");
static_assert((kPoolBytes % 4096u) == 0u, "NVN memory pool must be 4 KiB-aligned");

// NVN1 C ABI types and constants.
using NVNboolean       = uint8_t;
using NVNbufferAddress = uint64_t;
using NVNcommandHandle = uint64_t;

constexpr int kNvnPoolFlagsCpuUncachedGpuCached = 0x02 | 0x20;
constexpr int kNvnCopyFlagsNone                 = 0;
constexpr int kNvnBarrierOrderFragments         = 0x04;
constexpr int kNvnWindowOriginLowerLeft         = 0;
constexpr int kNvnWindowOriginUpperLeft         = 1;

// Official NVN1 color format enum values (32-bit SDR + 64-bit HDR).
constexpr int kNvnFormatRGBA8     = 0x25;
constexpr int kNvnFormatRGBA8sRGB = 0x26;
constexpr int kNvnFormatRGBA16F   = 0x29;
constexpr int kNvnFormatRGBX8     = 0x37;
constexpr int kNvnFormatRGBX8sRGB = 0x38;
constexpr int kNvnFormatRGBX16F   = 0x39;
constexpr int kNvnFormatRGB10A2   = 0x3D;
constexpr int kNvnFormatBGRX8     = 0x46;
constexpr int kNvnFormatBGRA8     = 0x47;
constexpr int kNvnFormatBGRX8sRGB = 0x48;
constexpr int kNvnFormatBGRA8sRGB = 0x49;

enum class PixelPacking {
    RGBA8,
    BGRA8,
    RGB10A2,
    RGBA16F,
};

struct NVNcopyRegion {
    int xoffset;
    int yoffset;
    int zoffset;
    int width;
    int height;
    int depth;
};

struct NVNrectangle {
    int x;
    int y;
    int width;
    int height;
};

struct NvnProcs {
    void (*memoryPoolBuilderSetDevice)(void*, const void*) = nullptr;
    void (*memoryPoolBuilderSetDefaults)(void*) = nullptr;
    void (*memoryPoolBuilderSetStorage)(void*, void*, size_t) = nullptr;
    void (*memoryPoolBuilderSetFlags)(void*, int) = nullptr;
    NVNboolean (*memoryPoolInitialize)(void*, const void*) = nullptr;
    void (*memoryPoolFinalize)(void*) = nullptr;
    NVNbufferAddress (*memoryPoolGetBufferAddress)(const void*) = nullptr;

    NVNboolean (*commandBufferInitialize)(void*, const void*) = nullptr;
    void (*commandBufferFinalize)(void*) = nullptr;
    void (*commandBufferAddCommandMemory)(void*, const void*, ptrdiff_t, size_t) = nullptr;
    void (*commandBufferAddControlMemory)(void*, void*, size_t) = nullptr;
    void (*commandBufferBeginRecording)(void*) = nullptr;
    NVNcommandHandle (*commandBufferEndRecording)(void*) = nullptr;
    void (*commandBufferBarrier)(void*, int) = nullptr;
    void (*commandBufferCopyBufferToTexture)(void*, NVNbufferAddress, const void*,
                                             const void*, const NVNcopyRegion*, int) = nullptr;

    void (*queueSubmitCommands)(void*, int, const NVNcommandHandle*) = nullptr;

    int (*textureGetWidth)(const void*) = nullptr;
    int (*textureGetHeight)(const void*) = nullptr;
    int (*textureGetFormat)(const void*) = nullptr;
    int (*deviceGetWindowOriginMode)(const void*) = nullptr;
    void (*windowGetCrop)(const void*, NVNrectangle*) = nullptr;
    void (*windowSetPresentInterval)(void*, int) = nullptr;
};

int32_t g_present_interval_override = -1;
int32_t g_game_present_interval     = 1;
int32_t g_applied_present_interval  = -1;
void*   g_last_present_window       = nullptr;

int32_t g_last_crop_x = 0, g_last_crop_y = 0, g_last_crop_w = 0, g_last_crop_h = 0;
int32_t g_last_tex_w  = 0, g_last_tex_h  = 0;

NvnProcs    g_nvn{};
const void* g_last_device = nullptr;
const void* g_gpu_device  = nullptr;
bool        g_procs_ready = false;
bool        g_gpu_inited  = false;
bool        g_gpu_failed  = false;

alignas(4096) uint8_t g_pool_backing[kPoolBytes];
alignas(16)   uint8_t g_pool_obj[512];
alignas(16)   uint8_t g_pool_builder[256];
alignas(16)   uint8_t g_cmdbuf_obj[512];
alignas(16)   uint8_t g_ctrl_mem[kCtrlBytes];
NVNbufferAddress      g_pool_gpu_addr = 0;
uint64_t              g_present_idx = 0;

uint8_t g_hud_rgb[ounce_overlay::kHudMaxW * ounce_overlay::kHudMaxH * 3];
uint8_t g_hub_rgb[ounce_overlay::kHubMaxPixels * 3];

// nx-ovlloader (Tesla / .ovl) bridge state — zero cost when plugin is absent.
uint16_t        g_ovl_rgba4444[OVLLOADER_FB_MAX_PIXELS];
OvlDisplayState g_ovl_state{};
uint32_t        g_ovl_last_seq     = 0;
uint32_t        g_ovl_poll_counter = 0;
bool            g_ovl_connected    = false;
bool            g_ovl_combo_prev   = false;
bool            g_ovl_have_pixels  = false;
int             g_ovl_fb_w         = 0;
int             g_ovl_fb_h         = 0;
uint32_t        g_ovl_slot_seq[2]  = {0, 0};

// kaihen-overlay toast panel (opaque RGBA4444, 720p pixels); g_toast_w == 0: none.
static_assert(OVLLOADER_TOAST_MAX_W <= OVLLOADER_FB_MAX_W, "row buffer in unpackScale");
static_assert(OVLLOADER_TOAST_MAX_PIXELS <= static_cast<size_t>(ounce_overlay::kHubMaxPixels),
              "toast panel must fit g_hub_rgb");
uint16_t        g_toast_rgba4444[OVLLOADER_TOAST_MAX_PIXELS];
uint32_t        g_toast_seq        = 0;
int             g_toast_w          = 0;
int             g_toast_h          = 0;
int             g_ovl_slot_w[2]    = {0, 0};
int             g_ovl_slot_h[2]    = {0, 0};

void unpackRgba4444ToRgb888(const uint16_t* src, uint8_t* dst_rgb, int w, int h) {
    // Blend semi-transparent Tesla overlay pixels over dark backdrop (#080A0E).
    constexpr uint32_t kBgR = 8, kBgG = 10, kBgB = 14;
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < total; ++i) {
        const uint16_t px = src[i];
        const uint32_t r = ((px >> 0)  & 0xFu) * 17u;
        const uint32_t g = ((px >> 4)  & 0xFu) * 17u;
        const uint32_t b = ((px >> 8)  & 0xFu) * 17u;
        const uint32_t a = ((px >> 12) & 0xFu) * 17u;
        const uint32_t inv = 255u - a;
        dst_rgb[i * 3 + 0] = static_cast<uint8_t>((r * a + kBgR * inv) / 255u);
        dst_rgb[i * 3 + 1] = static_cast<uint8_t>((g * a + kBgG * inv) / 255u);
        dst_rgb[i * 3 + 2] = static_cast<uint8_t>((b * a + kBgB * inv) / 255u);
    }
}

// Track up to 8 builders/windows/queues and up to 8 swapchain textures each.
constexpr int kMaxTracked = 8;
constexpr int kMaxTex     = 8;

struct TrackedWindow {
    const void* key = nullptr;
    const void* device = nullptr;
    void*       textures[kMaxTex] = {};
    int         num_textures = 0;
};

struct TrackedQueue {
    const void* key = nullptr;
    const void* device = nullptr;
};

TrackedWindow g_win_builders[kMaxTracked]{};
TrackedWindow g_windows[kMaxTracked]{};
TrackedQueue  g_queue_builders[kMaxTracked]{};
TrackedQueue  g_queues[kMaxTracked]{};

inline uint16_t floatToHalf(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof(x));
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = static_cast<int32_t>((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = x & 0x7FFFFFu;
    if (exp <= 0)
        return static_cast<uint16_t>(sign);
    if (exp >= 31)
        return static_cast<uint16_t>(sign | 0x7C00u);
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (mant >> 13));
}

inline uint16_t srgbByteToLinearHalf(uint8_t v) {
    const float s = static_cast<float>(v) * (1.0f / 255.0f);
    // Fast gamma 2.0 approximation for readable SDR-in-HDR UI (~80-120 nits).
    return floatToHalf(s * s);
}

inline uint32_t packPixel32(uint8_t r, uint8_t g, uint8_t b, uint8_t a, PixelPacking pack) {
    switch (pack) {
    case PixelPacking::RGB10A2: {
        const uint32_t r10 = (static_cast<uint32_t>(r) << 2) | (static_cast<uint32_t>(r) >> 6);
        const uint32_t g10 = (static_cast<uint32_t>(g) << 2) | (static_cast<uint32_t>(g) >> 6);
        const uint32_t b10 = (static_cast<uint32_t>(b) << 2) | (static_cast<uint32_t>(b) >> 6);
        const uint32_t a2  = static_cast<uint32_t>(a) >> 6;
        return r10 | (g10 << 10) | (b10 << 20) | (a2 << 30);
    }
    case PixelPacking::BGRA8:
        return static_cast<uint32_t>(b) | (static_cast<uint32_t>(g) << 8) |
               (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(a) << 24);
    case PixelPacking::RGBA8:
    default:
        return static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) |
               (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(a) << 24);
    }
}

void packRgbToStaging32(const uint8_t* src, uint32_t* dst,
                        int w, int h, PixelPacking pack, bool flip_y) {
    for (int y = 0; y < h; ++y) {
        const int sy = flip_y ? (h - 1 - y) : y;
        const uint8_t* row = src + static_cast<size_t>(sy) * static_cast<size_t>(w) * 3u;
        uint32_t* out = dst + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = 0; x < w; ++x) {
            out[x] = packPixel32(row[0], row[1], row[2], 240, pack);
            row += 3;
        }
    }
}

void unpackScaleRgba4444ToStaging32(const uint16_t* src, int src_w, int src_h,
                                    uint32_t* dst, int dst_w, int dst_h,
                                    PixelPacking pack, bool flip_y) {
    constexpr uint32_t kBgR = 8, kBgG = 10, kBgB = 14;
    uint32_t row_packed[OVLLOADER_FB_MAX_W];
    int last_sy = -1;

    for (int y = 0; y < dst_h; ++y) {
        const int dy = flip_y ? (dst_h - 1 - y) : y;
        const int sy = (dy * src_h) / dst_h;
        if (sy != last_sy) {
            last_sy = sy;
            const uint16_t* srow = src + static_cast<size_t>(sy) * static_cast<size_t>(src_w);
            for (int sx = 0; sx < src_w; ++sx) {
                const uint16_t px = srow[sx];
                const uint32_t r = ((px >> 0)  & 0xFu) * 17u;
                const uint32_t g = ((px >> 4)  & 0xFu) * 17u;
                const uint32_t b = ((px >> 8)  & 0xFu) * 17u;
                const uint32_t a = ((px >> 12) & 0xFu) * 17u;
                const uint32_t inv = 255u - a;
                const uint32_t tr = r * a + kBgR * inv + 128u;
                const uint32_t tg = g * a + kBgG * inv + 128u;
                const uint32_t tb = b * a + kBgB * inv + 128u;
                const uint8_t or8 = static_cast<uint8_t>((tr + (tr >> 8)) >> 8);
                const uint8_t og8 = static_cast<uint8_t>((tg + (tg >> 8)) >> 8);
                const uint8_t ob8 = static_cast<uint8_t>((tb + (tb >> 8)) >> 8);
                row_packed[sx] = packPixel32(or8, og8, ob8, 240, pack);
            }
        }
        uint32_t* out = dst + static_cast<size_t>(y) * static_cast<size_t>(dst_w);
        if (dst_w == src_w) {
            std::memcpy(out, row_packed, static_cast<size_t>(dst_w) * sizeof(uint32_t));
        } else {
            uint32_t acc = 0;
            const uint32_t step = (static_cast<uint32_t>(src_w) << 16) / static_cast<uint32_t>(dst_w);
            for (int x = 0; x < dst_w; ++x, acc += step) {
                const uint32_t sx = acc >> 16;
                out[x] = row_packed[sx < static_cast<uint32_t>(src_w) ? sx : static_cast<uint32_t>(src_w - 1)];
            }
        }
    }
}

void packRgbToStaging64Rows(const uint8_t* src, uint16_t* dst,
                            int w, int h, int ty_start, int rows, bool flip_y) {
    const uint16_t a_half = floatToHalf(1.0f);
    for (int r = 0; r < rows; ++r) {
        const int ty = ty_start + r;
        const int sy = flip_y ? (h - 1 - ty) : ty;
        const uint8_t* row = src + static_cast<size_t>(sy) * static_cast<size_t>(w) * 3u;
        uint16_t* out = dst + static_cast<size_t>(r) * static_cast<size_t>(w) * 4u;
        for (int x = 0; x < w; ++x) {
            out[0] = srgbByteToLinearHalf(row[0]);
            out[1] = srgbByteToLinearHalf(row[1]);
            out[2] = srgbByteToLinearHalf(row[2]);
            out[3] = a_half;
            row += 3;
            out += 4;
        }
    }
}

bool initGpuResources(const void* active_device) {
    if (!g_procs_ready || !active_device)
        return false;

    if (g_gpu_inited && g_gpu_device == active_device)
        return true;

    if (g_gpu_inited && g_gpu_device != active_device) {
        // Active swapchain moved to a new NVNdevice (e.g., after movie player teardown).
        if (g_nvn.commandBufferFinalize)
            g_nvn.commandBufferFinalize(g_cmdbuf_obj);
        if (g_nvn.memoryPoolFinalize)
            g_nvn.memoryPoolFinalize(g_pool_obj);
        g_gpu_inited = false;
        g_gpu_failed = false;
        g_gpu_device = nullptr;
    }

    if (g_gpu_failed)
        return false;

    std::memset(g_pool_obj, 0, sizeof(g_pool_obj));
    std::memset(g_pool_builder, 0, sizeof(g_pool_builder));
    std::memset(g_cmdbuf_obj, 0, sizeof(g_cmdbuf_obj));

    g_nvn.memoryPoolBuilderSetDefaults(g_pool_builder);
    g_nvn.memoryPoolBuilderSetDevice(g_pool_builder, active_device);
    g_nvn.memoryPoolBuilderSetStorage(g_pool_builder, g_pool_backing, kPoolBytes);
    g_nvn.memoryPoolBuilderSetFlags(g_pool_builder, kNvnPoolFlagsCpuUncachedGpuCached);

    if (!g_nvn.memoryPoolInitialize(g_pool_obj, g_pool_builder)) {
        g_gpu_failed = true;
        mangohudClientLog("nvn_hud: memoryPoolInitialize failed");
        return false;
    }

    g_pool_gpu_addr = g_nvn.memoryPoolGetBufferAddress(g_pool_obj);
    if (g_pool_gpu_addr == 0) {
        g_gpu_failed = true;
        mangohudClientLog("nvn_hud: pool gpu addr is 0");
        return false;
    }

    if (!g_nvn.commandBufferInitialize(g_cmdbuf_obj, active_device)) {
        g_gpu_failed = true;
        mangohudClientLog("nvn_hud: commandBufferInitialize failed");
        return false;
    }

    g_gpu_device = active_device;
    g_gpu_inited = true;
    mangohudClientLog("nvn_hud: libinject compositor initialized OK");
    return true;
}

TrackedWindow* findWindowSlot(const void* window) {
    if (!window) return nullptr;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_windows[i].key == window)
            return &g_windows[i];
    }
    return nullptr;
}

const void* findQueueDevice(const void* queue) {
    if (!queue) return nullptr;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_queues[i].key == queue && g_queues[i].device)
            return g_queues[i].device;
    }
    return nullptr;
}

void* findWindowTexture(void* window, int texture_index, const void** out_device) {
    if (out_device) *out_device = nullptr;
    if (!window || texture_index < 0 || texture_index >= kMaxTex)
        return nullptr;
    if (TrackedWindow* w = findWindowSlot(window)) {
        if (out_device) *out_device = w->device;
        if (texture_index < w->num_textures)
            return w->textures[texture_index];
    }
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_win_builders[i].key && texture_index < g_win_builders[i].num_textures) {
            if (out_device && !*out_device) *out_device = g_win_builders[i].device;
            return g_win_builders[i].textures[texture_index];
        }
    }
    return nullptr;
}

void blitPanelFp16Strips(void* queue, void* dst_tex, size_t staging_off, size_t cmd_off,
                         const uint8_t* rgb, int w, int h, int dst_x, int dst_y, bool flip_y) {
    const int half_h = h / 2;
    const int strip_heights[2] = { half_h, h - half_h };
    const int strip_yoffs[2]   = { 0, half_h };

    for (int s = 0; s < 2; ++s) {
        if (strip_heights[s] <= 0) continue;
        packRgbToStaging64Rows(rgb,
                               reinterpret_cast<uint16_t*>(g_pool_backing + staging_off),
                               w, h, strip_yoffs[s], strip_heights[s], flip_y);
        __asm__ volatile("dsb sy" ::: "memory");

        g_nvn.commandBufferAddCommandMemory(g_cmdbuf_obj, g_pool_obj, static_cast<ptrdiff_t>(cmd_off), kCmdBytes);
        g_nvn.commandBufferAddControlMemory(g_cmdbuf_obj, g_ctrl_mem, kCtrlBytes);
        g_nvn.commandBufferBeginRecording(g_cmdbuf_obj);
        if (g_nvn.commandBufferBarrier)
            g_nvn.commandBufferBarrier(g_cmdbuf_obj, kNvnBarrierOrderFragments);
        const NVNcopyRegion region = { dst_x, dst_y + strip_yoffs[s], 0, w, strip_heights[s], 1 };
        g_nvn.commandBufferCopyBufferToTexture(
            g_cmdbuf_obj, g_pool_gpu_addr + staging_off, dst_tex, nullptr, &region, kNvnCopyFlagsNone);
        const NVNcommandHandle handle = g_nvn.commandBufferEndRecording(g_cmdbuf_obj);
        g_nvn.queueSubmitCommands(queue, 1, &handle);
    }
}

} // namespace

bool nvnHudMenuIsOpen() {
    return ounce_overlay::hostIsOverlayOpen() || (g_ovl_connected && g_ovl_state.active != 0);
}

void nvnHudNotifyOverlayVisible(bool visible) {
    if (visible) {
        g_ovl_connected    = true;
        g_ovl_state.active = 1;
    } else {
        g_ovl_state.active = 0;
    }
}

void nvnHudTrackDeviceInit(void* device) {
    if (device)
        g_last_device = device;
}

void nvnHudInitProcs(const void* device, NvnGetProcFn get_proc) {
    if (device)
        g_last_device = device;
    if (g_procs_ready || !get_proc)
        return;

    auto load = [&](auto& dst, const char* name) {
        if (!dst) {
            using FnType = std::remove_reference_t<decltype(dst)>;
            dst = reinterpret_cast<FnType>(get_proc(device, name));
        }
    };

    load(g_nvn.memoryPoolBuilderSetDevice,       "nvnMemoryPoolBuilderSetDevice");
    load(g_nvn.memoryPoolBuilderSetDefaults,     "nvnMemoryPoolBuilderSetDefaults");
    load(g_nvn.memoryPoolBuilderSetStorage,      "nvnMemoryPoolBuilderSetStorage");
    load(g_nvn.memoryPoolBuilderSetFlags,        "nvnMemoryPoolBuilderSetFlags");
    load(g_nvn.memoryPoolInitialize,             "nvnMemoryPoolInitialize");
    load(g_nvn.memoryPoolFinalize,               "nvnMemoryPoolFinalize");
    load(g_nvn.memoryPoolGetBufferAddress,       "nvnMemoryPoolGetBufferAddress");

    load(g_nvn.commandBufferInitialize,          "nvnCommandBufferInitialize");
    load(g_nvn.commandBufferFinalize,            "nvnCommandBufferFinalize");
    load(g_nvn.commandBufferAddCommandMemory,    "nvnCommandBufferAddCommandMemory");
    load(g_nvn.commandBufferAddControlMemory,    "nvnCommandBufferAddControlMemory");
    load(g_nvn.commandBufferBeginRecording,      "nvnCommandBufferBeginRecording");
    load(g_nvn.commandBufferEndRecording,        "nvnCommandBufferEndRecording");
    load(g_nvn.commandBufferBarrier,             "nvnCommandBufferBarrier");
    load(g_nvn.commandBufferCopyBufferToTexture, "nvnCommandBufferCopyBufferToTexture");

    load(g_nvn.queueSubmitCommands,              "nvnQueueSubmitCommands");
    load(g_nvn.textureGetWidth,                  "nvnTextureGetWidth");
    load(g_nvn.textureGetHeight,                 "nvnTextureGetHeight");
    load(g_nvn.textureGetFormat,                 "nvnTextureGetFormat");
    load(g_nvn.deviceGetWindowOriginMode,        "nvnDeviceGetWindowOriginMode");
    load(g_nvn.windowGetCrop,                    "nvnWindowGetCrop");
    load(g_nvn.windowSetPresentInterval,         "nvnWindowSetPresentInterval");

    g_procs_ready =
        g_nvn.memoryPoolBuilderSetDevice &&
        g_nvn.memoryPoolBuilderSetDefaults &&
        g_nvn.memoryPoolBuilderSetStorage &&
        g_nvn.memoryPoolBuilderSetFlags &&
        g_nvn.memoryPoolInitialize &&
        g_nvn.memoryPoolGetBufferAddress &&
        g_nvn.commandBufferInitialize &&
        g_nvn.commandBufferAddCommandMemory &&
        g_nvn.commandBufferAddControlMemory &&
        g_nvn.commandBufferBeginRecording &&
        g_nvn.commandBufferEndRecording &&
        g_nvn.commandBufferCopyBufferToTexture &&
        g_nvn.queueSubmitCommands;
}

void nvnHudTrackWindowBuilderDevice(void* builder, const void* device) {
    if (!builder || !device)
        return;
    g_last_device = device;
    int slot = -1;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_win_builders[i].key == builder || g_win_builders[i].key == nullptr) {
            slot = i;
            break;
        }
    }
    if (slot < 0) slot = 0;
    if (g_win_builders[slot].key != builder) {
        g_win_builders[slot] = TrackedWindow{};
        g_win_builders[slot].key = builder;
    }
    g_win_builders[slot].device = device;
}

void nvnHudTrackWindowBuilderTextures(void* builder, int num_textures, void* const* textures) {
    if (!builder || !textures || num_textures <= 0)
        return;
    int slot = -1;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_win_builders[i].key == builder || g_win_builders[i].key == nullptr) {
            slot = i;
            break;
        }
    }
    if (slot < 0) slot = 0;
    if (g_win_builders[slot].key != builder) {
        g_win_builders[slot] = TrackedWindow{};
        g_win_builders[slot].key = builder;
    }
    g_win_builders[slot].num_textures = num_textures < kMaxTex ? num_textures : kMaxTex;
    for (int t = 0; t < g_win_builders[slot].num_textures; ++t)
        g_win_builders[slot].textures[t] = textures[t];
}

void nvnHudTrackWindowInit(void* window, const void* builder) {
    if (!window || !builder)
        return;
    const TrackedWindow* src = nullptr;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_win_builders[i].key == builder) {
            src = &g_win_builders[i];
            break;
        }
    }
    if (!src) return;
    int slot = -1;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_windows[i].key == window || g_windows[i].key == nullptr) {
            slot = i;
            break;
        }
    }
    if (slot < 0) slot = 0;
    g_windows[slot] = *src;
    g_windows[slot].key = window;
}

void nvnHudTrackQueueBuilderDevice(void* builder, const void* device) {
    if (!builder || !device)
        return;
    g_last_device = device;
    int slot = -1;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_queue_builders[i].key == builder || g_queue_builders[i].key == nullptr) {
            slot = i;
            break;
        }
    }
    if (slot < 0) slot = 0;
    g_queue_builders[slot].key    = builder;
    g_queue_builders[slot].device = device;
}

void nvnHudTrackQueueInit(void* queue, const void* builder) {
    if (!queue || !builder)
        return;
    const void* dev = nullptr;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_queue_builders[i].key == builder) {
            dev = g_queue_builders[i].device;
            break;
        }
    }
    if (!dev) return;
    int slot = -1;
    for (int i = 0; i < kMaxTracked; ++i) {
        if (g_queues[i].key == queue || g_queues[i].key == nullptr) {
            slot = i;
            break;
        }
    }
    if (slot < 0) slot = 0;
    g_queues[slot].key    = queue;
    g_queues[slot].device = dev;
}

void nvnHudRender(void* queue, void* window, int texture_index,
                  uint32_t dt_us, const MangoHudTelemetry& tel,
                  uint64_t mem_used_bytes, uint64_t mem_total_bytes,
                  uint64_t buttons,
                  const MangoHudMouseState* mouse,
                  uint16_t* out_width, uint16_t* out_height) {
    float fps = 0.0f, avg_ms = 0.0f, low1_fps = 0.0f, min_ms = 0.0f, max_ms = 0.0f;
    ounce_overlay::hostRecordFrametimeUs(dt_us, &fps, &avg_ms, &low1_fps, &min_ms, &max_ms);

    const void* win_device = nullptr;
    void* dst_tex = (queue && window) ? findWindowTexture(window, texture_index, &win_device) : nullptr;
    const void* active_device = win_device ? win_device : findQueueDevice(queue);
    if (!active_device) active_device = g_last_device;

    const int tex_w = (dst_tex && g_nvn.textureGetWidth) ? g_nvn.textureGetWidth(dst_tex) : 0;
    const int tex_h = (dst_tex && g_nvn.textureGetHeight) ? g_nvn.textureGetHeight(dst_tex) : 0;
    const int fmt   = (dst_tex && g_nvn.textureGetFormat) ? g_nvn.textureGetFormat(dst_tex) : kNvnFormatRGBA8;

    // Query active NVNwindow crop rectangle so handheld mode (e.g. 1280x720 crop
    // inside a 1920x1080 swapchain texture) and dynamic resolution place the HUD,
    // ImGui Hub, and Tesla overlays inside the visible viewport instead of off-screen.
    int crop_x = 0, crop_y = 0, view_w = tex_w, view_h = tex_h;
    if (window && g_nvn.windowGetCrop && tex_w > 0 && tex_h > 0) {
        NVNrectangle crop{};
        g_nvn.windowGetCrop(window, &crop);
        if (crop.width > 0 && crop.height > 0 &&
            crop.x >= 0 && crop.y >= 0 &&
            crop.x + crop.width <= tex_w && crop.y + crop.height <= tex_h) {
            crop_x = crop.x;
            crop_y = crop.y;
            view_w = crop.width;
            view_h = crop.height;
        }
    }

    if (out_width)  *out_width  = static_cast<uint16_t>(view_w > 0 ? view_w : 0);
    if (out_height) *out_height = static_cast<uint16_t>(view_h > 0 ? view_h : 0);

    g_last_crop_x = crop_x;
    g_last_crop_y = crop_y;
    g_last_crop_w = view_w;
    g_last_crop_h = view_h;
    g_last_tex_w  = tex_w;
    g_last_tex_h  = tex_h;

    if (window && g_nvn.windowSetPresentInterval) {
        const int32_t desired = (g_present_interval_override >= 0)
                                    ? g_present_interval_override
                                    : g_game_present_interval;
        if (window != g_last_present_window || desired != g_applied_present_interval) {
            g_last_present_window      = window;
            g_applied_present_interval = desired;
            g_nvn.windowSetPresentInterval(window, desired);
        }
    }

    // Step libinject host frame + registered module callbacks.
    OunceFrameInfo fi{};
    fi.fps_avg          = fps;
    fi.frametime_avg_ms = avg_ms;
    fi.fps_1pct_low     = low1_fps;
    fi.frametime_min_ms = min_ms;
    fi.frametime_max_ms = max_ms;
    fi.swapchain_width  = static_cast<uint32_t>(view_w > 0 ? view_w : 0);
    fi.swapchain_height = static_cast<uint32_t>(view_h > 0 ? view_h : 0);
    fi.swapchain_format = static_cast<uint32_t>(fmt);
    fi.graphics_api     = 1; // NVN1
    fi.program_id       = mangohudClientQueryProgramId();
    fi.mem_used_bytes   = mem_used_bytes;
    fi.mem_total_bytes  = mem_total_bytes;
    fi.frame_count      = g_present_idx;

    OunceTelemetry ot{};
    static_assert(sizeof(OunceTelemetry) == sizeof(MangoHudTelemetry), "telemetry layout match");
    std::memcpy(&ot, &tel, sizeof(ot));

    const float dt_sec = dt_us > 0 ? (static_cast<float>(dt_us) * 1e-6f) : (1.0f / 60.0f);
    ounce_overlay::hostBeginFrame(fi, ot, buttons, dt_sec);
    if (mouse) {
        ounce_overlay::HostMouseInput hm{};
        hm.delta_x = mouse->delta_x;
        hm.delta_y = mouse->delta_y;
        hm.wheel_y = mouse->wheel_y;
        hm.buttons = mouse->buttons;
        hm.active  = (mouse->active != 0);
        ounce_overlay::hostSetMouseInput(hm);
    }

    int hud_w = 0, hud_h = 0, hud_corner = OUNCE_HUD_TOP_LEFT;
    const bool want_hud = ounce_overlay::hostRenderHud(g_hud_rgb, &hud_w, &hud_h, &hud_corner);
    const bool want_hub = ounce_overlay::hostIsOverlayOpen();

    // Poll kaihen-overlay (if active) and detect D-Right + ZR combo.
    static bool s_ovl_apps_registered = false;
    ++g_ovl_poll_counter;
    g_ovl_connected = ovlloaderClientIsConnected();
    if (!g_ovl_connected && (g_ovl_poll_counter == 1u || (g_ovl_poll_counter % 120u) == 0u)) {
        g_ovl_connected = (ovlloaderClientConnect() == 0);
        if (!g_ovl_connected)
            s_ovl_apps_registered = false;
    }
    if (g_ovl_connected && !s_ovl_apps_registered) {
        s_ovl_apps_registered = true;
        // Register libinject + all loaded in-game overlay modules into kaihen-overlay
        // (flags=0 so VI2 never doubles badges/HUDs while subsdk9 is rendering in-game).
        ounce_overlay::HostEntrySummary entries[12]{};
        const int n_entries = ounce_overlay::hostListEntries(entries, 12);
        char summary[64] = {};
        std::snprintf(summary, sizeof(summary), "Injected (%d overlays)", n_entries);
        (void)ovlloaderClientRegisterApp("libinject", "libinject", summary, 0, nullptr);
        for (int i = 0; i < n_entries; ++i) {
            char mod_id[32] = {};
            std::snprintf(mod_id, sizeof(mod_id), "libinj:%.24s", entries[i].id);
            (void)ovlloaderClientRegisterApp(mod_id, entries[i].title,
                                             entries[i].hud_enabled ? "HUD active" : "Loaded",
                                             0, nullptr);
        }
    }
    bool want_ovl = false;
    if (g_ovl_connected) {
        constexpr uint64_t kTeslaCombo = OUNCE_BTN_RIGHT | OUNCE_BTN_ZR;
        const bool combo_now = !want_hub && ((buttons & kTeslaCombo) == kTeslaCombo);
        const bool combo_edge = combo_now && !g_ovl_combo_prev;
        g_ovl_combo_prev = combo_now;

        // Poll every frame when active or combo pressed, otherwise every 6 frames.
        if (g_ovl_state.active || combo_edge || (g_ovl_poll_counter % 6u) == 0u) {
            OvlInputState in{};
            in.buttons          = buttons;
            in.swapchain_w      = static_cast<uint16_t>(view_w > 0 ? view_w : 0);
            in.swapchain_h      = static_cast<uint16_t>(view_h > 0 ? view_h : 0);
            in.toggle_requested = combo_edge ? 1u : 0u;
            if (ovlloaderClientGetState(&in, &g_ovl_state) != 0) {
                g_ovl_state.active = 0;
                ovlloaderClientDisconnect();
                g_ovl_connected = false;
                s_ovl_apps_registered = false;
            }
        }
        want_ovl = (!want_hub && g_ovl_state.active != 0);

        // Toasts: every frame while some are up, else every 6 frames. An
        // older kaihen-overlay without the command just shows none.
        if (g_ovl_connected && (g_toast_w > 0 || (g_ovl_poll_counter % 6u) == 0u)) {
            OvlFrameReply rep{};
            if (ovlloaderClientGetToastFrame(g_toast_seq, g_toast_rgba4444,
                                             sizeof(g_toast_rgba4444), &rep) != 0 ||
                rep.width == 0 || rep.width > OVLLOADER_TOAST_MAX_W ||
                rep.height == 0 || rep.height > OVLLOADER_TOAST_MAX_H) {
                g_toast_w   = 0;
                g_toast_seq = rep.frame_seq;
            } else if (rep.copied != 0) {
                g_toast_seq = rep.frame_seq;
                g_toast_w   = rep.width;
                g_toast_h   = rep.height;
            }
        }
    }
    if (!g_ovl_connected)
        g_toast_w = 0;
    const bool want_toast = !want_hub && g_toast_w > 0;

    if (!want_hub && !want_hud && !want_ovl && !want_toast)
        return;
    if (!dst_tex)
        return;

    const int origin_mode = (g_nvn.deviceGetWindowOriginMode && active_device)
                                ? g_nvn.deviceGetWindowOriginMode(active_device)
                                : kNvnWindowOriginUpperLeft;
    const ounce_overlay::FlipYMode flip_mode = ounce_overlay::hostGetFlipYMode();
    const bool flip_y = (flip_mode == ounce_overlay::FlipYMode::Flipped) ? true :
                        (flip_mode == ounce_overlay::FlipYMode::Normal)  ? false :
                        (origin_mode == kNvnWindowOriginLowerLeft);

    static bool s_diag_logged = false;
    if (!s_diag_logged) {
        s_diag_logged = true;
        char line[80];
        std::snprintf(line, sizeof(line), "nvn_hud: procs=%d tex=%dx%d fmt=0x%x origin=%d flip=%d",
                      g_procs_ready ? 1 : 0, tex_w, tex_h, fmt, origin_mode, flip_y ? 1 : 0);
        mangohudClientLog(line);
    }

    PixelPacking pack = PixelPacking::RGBA8;
    if (fmt == kNvnFormatRGB10A2) {
        pack = PixelPacking::RGB10A2;
    } else if (fmt == kNvnFormatRGBA16F || fmt == kNvnFormatRGBX16F) {
        pack = PixelPacking::RGBA16F;
    } else if (fmt == kNvnFormatBGRA8 || fmt == kNvnFormatBGRA8sRGB ||
               fmt == kNvnFormatBGRX8 || fmt == kNvnFormatBGRX8sRGB) {
        pack = PixelPacking::BGRA8;
    } else if (fmt == kNvnFormatRGBA8 || fmt == kNvnFormatRGBA8sRGB ||
               fmt == kNvnFormatRGBX8 || fmt == kNvnFormatRGBX8sRGB) {
        pack = PixelPacking::RGBA8;
    } else {
        static bool s_fmt_logged = false;
        if (!s_fmt_logged) {
            s_fmt_logged = true;
            char line[64];
            std::snprintf(line, sizeof(line), "nvn_hud: unsupported fmt=0x%x", fmt);
            mangohudClientLog(line);
        }
        return;
    }

    if (!initGpuResources(active_device))
        return;

    const uint32_t slot = static_cast<uint32_t>(g_present_idx++) & 1u;
    const size_t hud_off = static_cast<size_t>(slot) * kHudSlotBytes;
    const size_t hub_off = 2 * kHudSlotBytes + static_cast<size_t>(slot) * kHubSlotBytes;
    const size_t cmd_off = 2 * kHudSlotBytes + 2 * kHubSlotBytes + static_cast<size_t>(slot) * kCmdBytes;

    const bool draw_hud = want_hud && hud_w > 0 && hud_h > 0 &&
                          view_w >= hud_w + kMargin && view_h >= hud_h + kMargin;
    int hub_w = ounce_overlay::kHubW;
    int hub_h = ounce_overlay::kHubH;
    int hub_x = 0;
    int hub_y = 0;
    bool draw_hub = false;
    bool draw_ovl_scaled = false;
    if (want_hub) {
        draw_hub = ounce_overlay::hostRenderHub(g_hub_rgb, &hub_w, &hub_h, &hub_x, &hub_y);
        if (draw_hub && (hub_w <= 0 || hub_h <= 0 || view_w < hub_w || view_h < hub_h)) {
            draw_hub = false;
        }
        if (draw_hub) {
            g_ovl_slot_seq[slot] = 0;
        }
    } else if (want_ovl) {
        if (g_ovl_state.frame_seq != 0 && g_ovl_state.frame_seq != g_ovl_last_seq) {
            OvlFrameReply rep{};
            if (ovlloaderClientGetFramebuffer(g_ovl_last_seq, g_ovl_rgba4444,
                                              sizeof(g_ovl_rgba4444), &rep) == 0 &&
                rep.copied != 0 && rep.width > 0 && rep.height > 0 &&
                rep.width <= OVLLOADER_FB_MAX_W && rep.height <= OVLLOADER_FB_MAX_H) {
                g_ovl_last_seq    = rep.frame_seq;
                g_ovl_fb_w        = rep.width;
                g_ovl_fb_h        = rep.height;
                g_ovl_have_pixels = true;
            }
        }
        if (g_ovl_have_pixels && g_ovl_fb_w > 0 && g_ovl_fb_h > 0 &&
            view_w >= g_ovl_fb_w && view_h >= g_ovl_fb_h) {
            if (pack == PixelPacking::RGBA16F) {
                unpackRgba4444ToRgb888(g_ovl_rgba4444, g_hub_rgb, g_ovl_fb_w, g_ovl_fb_h);
                hub_w    = g_ovl_fb_w;
                hub_h    = g_ovl_fb_h;
                hub_x    = g_ovl_state.layer_x;
                hub_y    = g_ovl_state.layer_y;
                draw_hub = true;
            } else {
                // Scale Tesla/Ultrahand (448x720) proportionally to 100% of active viewport height,
                // matching Switch 1 VI layer scaling (448x720@720p, 672x1080@1080p, 896x1440@1440p, 1344x2160@4K).
                int dst_h = view_h;
                int dst_w = (g_ovl_fb_w * dst_h) / g_ovl_fb_h;
                if (dst_w > view_w) {
                    dst_w = view_w;
                    dst_h = (g_ovl_fb_h * dst_w) / g_ovl_fb_w;
                }
                while (dst_h > g_ovl_fb_h &&
                       static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 4u > kHubSlotBytes) {
                    dst_h = (dst_h * 9) / 10;
                    dst_w = (g_ovl_fb_w * dst_h) / g_ovl_fb_h;
                }
                hub_w = dst_w;
                hub_h = dst_h;
                hub_x = (static_cast<int>(g_ovl_state.layer_x) * dst_h) / g_ovl_fb_h;
                hub_y = (static_cast<int>(g_ovl_state.layer_y) * dst_h) / g_ovl_fb_h;
                draw_hub        = true;
                draw_ovl_scaled = true;
            }
        }
    }

    // Toasts share the menu's staging slot, so they show while the menu is closed.
    bool draw_toast = false;
    if (!draw_hub && want_toast) {
        int dst_w = g_toast_w;
        int dst_h = g_toast_h;
        if (pack != PixelPacking::RGBA16F && view_h > 720) {
            dst_w = (g_toast_w * view_h) / 720;
            dst_h = (g_toast_h * view_h) / 720;
        }
        if (view_w >= dst_w + 2 * kMargin && view_h >= dst_h + kMargin) {
            const bool hud_left = (hud_corner == OUNCE_HUD_TOP_LEFT ||
                                   hud_corner == OUNCE_HUD_BOTTOM_LEFT);
            hub_w = dst_w;
            hub_h = dst_h;
            hub_x = (draw_hud && hud_left) ? (view_w - dst_w - kMargin) : kMargin;
            hub_y = kMargin;
            if (pack == PixelPacking::RGBA16F)
                unpackRgba4444ToRgb888(g_toast_rgba4444, g_hub_rgb, g_toast_w, g_toast_h);
            draw_hub   = true;
            draw_toast = true;
        }
    }

    if (!draw_hud && !draw_hub)
        return;

    int hx = kMargin;
    int hy = kMargin;
    if (hud_corner == OUNCE_HUD_TOP_RIGHT || hud_corner == OUNCE_HUD_BOTTOM_RIGHT)
        hx = view_w - hud_w - kMargin;
    if (hud_corner == OUNCE_HUD_BOTTOM_LEFT || hud_corner == OUNCE_HUD_BOTTOM_RIGHT)
        hy = view_h - hud_h - kMargin;

    int mx = hub_x;
    int my = hub_y;
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx + hub_w > view_w) mx = view_w - hub_w;
    if (my + hub_h > view_h) my = view_h - hub_h;

    if (flip_y) {
        hy = view_h - hy - hud_h;
        my = view_h - my - hub_h;
    }

    // Offset into the active NVNwindow crop region and clamp to texture bounds.
    hx += crop_x;
    hy += crop_y;
    mx += crop_x;
    my += crop_y;
    if (hx < 0) hx = 0;
    if (hy < 0) hy = 0;
    if (hx + hud_w > tex_w) hx = tex_w - hud_w;
    if (hy + hud_h > tex_h) hy = tex_h - hud_h;
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx + hub_w > tex_w) mx = tex_w - hub_w;
    if (my + hub_h > tex_h) my = tex_h - hub_h;

    if (pack == PixelPacking::RGBA16F) {
        // 8-Bpp HDR path: submit in two half-height strips so existing staging slots suffice.
        if (draw_hud)
            blitPanelFp16Strips(queue, dst_tex, hud_off, cmd_off, g_hud_rgb, hud_w, hud_h, hx, hy, flip_y);
        if (draw_hub)
            blitPanelFp16Strips(queue, dst_tex, hub_off, cmd_off, g_hub_rgb,
                                hub_w, hub_h, mx, my, flip_y);
        return;
    }

    if (draw_hud) {
        packRgbToStaging32(g_hud_rgb,
                           reinterpret_cast<uint32_t*>(g_pool_backing + hud_off),
                           hud_w, hud_h, pack, flip_y);
    }
    if (draw_toast && pack != PixelPacking::RGBA16F) {
        unpackScaleRgba4444ToStaging32(
            g_toast_rgba4444, g_toast_w, g_toast_h,
            reinterpret_cast<uint32_t*>(g_pool_backing + hub_off),
            hub_w, hub_h, pack, flip_y);
        g_ovl_slot_seq[slot] = 0; // the menu's cached pixels in this slot are gone
    } else if (draw_hub) {
        if (draw_ovl_scaled) {
            if (g_ovl_slot_seq[slot] != g_ovl_last_seq ||
                g_ovl_slot_w[slot] != hub_w || g_ovl_slot_h[slot] != hub_h) {
                unpackScaleRgba4444ToStaging32(
                    g_ovl_rgba4444, g_ovl_fb_w, g_ovl_fb_h,
                    reinterpret_cast<uint32_t*>(g_pool_backing + hub_off),
                    hub_w, hub_h, pack, flip_y);
                g_ovl_slot_seq[slot] = g_ovl_last_seq;
                g_ovl_slot_w[slot]   = hub_w;
                g_ovl_slot_h[slot]   = hub_h;
            }
        } else {
            packRgbToStaging32(g_hub_rgb,
                               reinterpret_cast<uint32_t*>(g_pool_backing + hub_off),
                               hub_w, hub_h, pack, flip_y);
        }
    }

    __asm__ volatile("dsb sy" ::: "memory");

    g_nvn.commandBufferAddCommandMemory(g_cmdbuf_obj, g_pool_obj, static_cast<ptrdiff_t>(cmd_off), kCmdBytes);
    g_nvn.commandBufferAddControlMemory(g_cmdbuf_obj, g_ctrl_mem, kCtrlBytes);
    g_nvn.commandBufferBeginRecording(g_cmdbuf_obj);
    if (g_nvn.commandBufferBarrier)
        g_nvn.commandBufferBarrier(g_cmdbuf_obj, kNvnBarrierOrderFragments);

    if (draw_hud) {
        const NVNcopyRegion hud_region = { hx, hy, 0, hud_w, hud_h, 1 };
        g_nvn.commandBufferCopyBufferToTexture(
            g_cmdbuf_obj, g_pool_gpu_addr + hud_off, dst_tex, nullptr, &hud_region, kNvnCopyFlagsNone);
    }

    if (draw_hub) {
        const NVNcopyRegion hub_region = { mx, my, 0, hub_w, hub_h, 1 };
        g_nvn.commandBufferCopyBufferToTexture(
            g_cmdbuf_obj, g_pool_gpu_addr + hub_off, dst_tex, nullptr, &hub_region, kNvnCopyFlagsNone);
    }

    const NVNcommandHandle handle = g_nvn.commandBufferEndRecording(g_cmdbuf_obj);
    g_nvn.queueSubmitCommands(queue, 1, &handle);
}

void nvnHudSetPresentIntervalOverride(int32_t interval) {
    if (interval < -1) interval = -1;
    if (interval > 4)  interval = 4;
    g_present_interval_override = interval;
}

int32_t nvnHudGetPresentIntervalOverride() {
    return g_present_interval_override;
}

int32_t nvnHudFilterPresentInterval(void* window, int32_t game_interval) {
    g_game_present_interval = game_interval;
    if (window) g_last_present_window = window;
    const int32_t eff = (g_present_interval_override >= 0) ? g_present_interval_override : game_interval;
    g_applied_present_interval = eff;
    return eff;
}

bool nvnHudGetLastCrop(int32_t* out_x, int32_t* out_y,
                       int32_t* out_w, int32_t* out_h,
                       int32_t* out_tex_w, int32_t* out_tex_h) {
    if (out_x)     *out_x     = g_last_crop_x;
    if (out_y)     *out_y     = g_last_crop_y;
    if (out_w)     *out_w     = g_last_crop_w;
    if (out_h)     *out_h     = g_last_crop_h;
    if (out_tex_w) *out_tex_w = g_last_tex_w;
    if (out_tex_h) *out_tex_h = g_last_tex_h;
    return g_last_tex_w > 0 && g_last_tex_h > 0;
}

} // namespace mangohud
