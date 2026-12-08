// SPDX-License-Identifier: MIT
#include "gametweaks_state.hpp"

namespace gametweaks {

namespace {

const char* apiName(uint8_t api_id) {
    switch (api_id) {
    case 1:  return "NVN1";
    case 2:  return "NVN2";
    case 3:  return "Vulkan";
    case 4:  return "OpenGL";
    default: return "Unknown";
    }
}

const char* formatName(uint32_t fmt) {
    switch (fmt) {
    case 0x25: return "RGBA8";
    case 0x26: return "RGBA8_SRGB";
    case 0x29: return "RGBA16F";
    case 0x37: return "RGBX8";
    case 0x38: return "RGBX8_SRGB";
    case 0x39: return "RGBX16F";
    case 0x3D: return "RGB10A2";
    case 0x46: return "BGRX8";
    case 0x47: return "BGRA8";
    case 0x48: return "BGRX8_SRGB";
    case 0x49: return "BGRA8_SRGB";
    default:   return "Other";
    }
}

} // namespace

void drawDisplayTab(const LibInjectApi* api, const OunceFrameInfo& fi) {
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Swapchain & Viewport");
    api->ui.separator();

    api->ui.text("Graphics API: %s", apiName(fi.graphics_api));
    api->ui.text("Active Viewport: %u x %u",
                 (unsigned)fi.swapchain_width, (unsigned)fi.swapchain_height);
    api->ui.text("Pixel Format: %s (0x%x)", formatName(fi.swapchain_format),
                 (unsigned)fi.swapchain_format);

    int32_t cx = 0, cy = 0, cw = 0, ch = 0, tw = 0, th = 0;
    if (api->ctrl.get_window_crop && api->ctrl.get_window_crop(&cx, &cy, &cw, &ch, &tw, &th)) {
        api->ui.text("Backing Texture: %d x %d", (int)tw, (int)th);
        api->ui.text("NVN Window Crop: (%d, %d) %d x %d", (int)cx, (int)cy, (int)cw, (int)ch);
        if (tw > 0 && th > 0 && (cw != tw || ch != th)) {
            const float sx = (static_cast<float>(cw) * 100.0f) / static_cast<float>(tw);
            const float sy = (static_cast<float>(ch) * 100.0f) / static_cast<float>(th);
            api->ui.text_colored(0.95f, 0.82f, 0.35f, 1.0f,
                                 "Dynamic Scale: %.1f%% x %.1f%%", sx, sy);
        }
    } else {
        api->ui.text_disabled("NVN Window Crop: N/A");
    }

    api->ui.spacing();
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Process & Memory");
    api->ui.separator();

    api->ui.text("Program ID: %016llx", static_cast<unsigned long long>(fi.program_id));
    api->ui.text("Frames Presented: %llu", static_cast<unsigned long long>(fi.frame_count));

    if (fi.mem_total_bytes > 0) {
        const float used_mb  = static_cast<float>(fi.mem_used_bytes) / (1024.0f * 1024.0f);
        const float total_mb = static_cast<float>(fi.mem_total_bytes) / (1024.0f * 1024.0f);
        float frac = used_mb / total_mb;
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        char ovl[48];
        snprintf(ovl, sizeof(ovl), "%.0f / %.0f MiB", used_mb, total_mb);
        api->ui.progress_bar(frac, 0.0f, 18.0f, ovl);
    } else {
        api->ui.text_disabled("Memory usage: N/A");
    }
}

} // namespace gametweaks
