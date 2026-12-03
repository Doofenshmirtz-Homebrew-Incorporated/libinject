// SPDX-License-Identifier: MIT
// drako3d (Switch 2 GA10F) Dear ImGui renderer backend.
#pragma once

#include <drako3d.h>
#include <cstdint>

struct ImDrawData;

namespace mangohud {

class DrakoImguiRenderer {
public:
    static constexpr uint32_t kNumFramebuffers = 2;

    bool initialize(void* native_window, uint32_t width, uint32_t height,
                    const void* vsh_dksh, uint32_t vsh_size,
                    const void* fsh_dksh, uint32_t fsh_size);
    void shutdown();

    /// Begins a frame: acquires swapchain image and prepares command buffer.
    /// Returns false if swapchain acquire failed.
    bool beginFrame(int* out_slot);

    /// Submits ImGui draw data onto the acquired swapchain image and presents.
    void renderAndPresent(int slot, ImDrawData* draw_data);

    bool hasShaders() const { return m_has_shaders; }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }

private:
    bool loadShaderBytes(const void* data, uint32_t size, uint32_t code_offset, DkShader* out_shader);
    bool uploadFontAtlas();

    uint32_t m_width = 1280;
    uint32_t m_height = 720;
    bool     m_initialized = false;
    bool     m_has_shaders = false;

    DkDevice    m_device = nullptr;
    DkQueue     m_queue = nullptr;
    DkSwapchain m_swapchain = nullptr;
    DkCmdBuf    m_cmdbuf = nullptr;

    DkMemBlock  m_fb_mem = nullptr;
    DkMemBlock  m_cmd_mem = nullptr;
    DkMemBlock  m_code_mem = nullptr;
    DkMemBlock  m_desc_mem = nullptr;
    DkMemBlock  m_font_mem = nullptr;
    DkMemBlock  m_vtx_mem = nullptr;
    DkMemBlock  m_ubo_mem = nullptr;

    DkImage     m_framebuffers[kNumFramebuffers] = {};
    DkImage     m_font_image = {};
    DkShader    m_vsh = {};
    DkShader    m_fsh = {};
    DkFence     m_frame_fences[kNumFramebuffers] = {};
};

} // namespace mangohud
