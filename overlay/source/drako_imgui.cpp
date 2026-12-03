// SPDX-License-Identifier: MIT
#include "drako_imgui.hpp"

#include "imgui.h"
#include <cstdio>
#include <cstring>

namespace mangohud {

namespace {

constexpr uint32_t kCmdMemSize   = 64 * 1024;
constexpr uint32_t kCodeMemSize  = 128 * 1024;
constexpr uint32_t kDescMemSize  = 64 * 1024;
constexpr uint32_t kVtxMemSize   = 2 * 1024 * 1024; // 1 MiB per frame slot
constexpr uint32_t kUboMemSize   = 4096;

uint32_t alignUp(uint32_t v, uint32_t align) {
    return (v + align - 1u) & ~(align - 1u);
}

void debugLog(const char* msg) {
    std::FILE* f = std::fopen("sdmc:/kaihen/logs/libinject-manager.log", "a");
    if (f) {
        std::fputs(msg, f);
        std::fputc('\n', f);
        std::fclose(f);
    }
}

void drakoDebugCb(void* userData, const char* context, DkResult result, const char* message) {
    (void)userData;
    char line[256];
    std::snprintf(line, sizeof(line), "[drako3d] %s rc=%d: %s",
                  context ? context : "?", static_cast<int>(result), message ? message : "");
    debugLog(line);
}

} // namespace

bool DrakoImguiRenderer::loadShaderBytes(const void* data, uint32_t size, uint32_t code_offset, DkShader* out_shader) {
    if (!data || size == 0 || code_offset + size > kCodeMemSize)
        return false;
    auto* dst = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(m_code_mem)) + code_offset;
    std::memcpy(dst, data, size);

    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, m_code_mem, code_offset);
    dkShaderInitialize(out_shader, &maker);
    return dkShaderIsValid(out_shader);
}

bool DrakoImguiRenderer::uploadFontAtlas() {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int tex_w = 0, tex_h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &tex_w, &tex_h);
    if (!pixels || tex_w <= 0 || tex_h <= 0)
        return false;

    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, m_device);
    lm.type   = DkImageType_2D;
    lm.format = DkImageFormat_RGBA8_Unorm;
    lm.dimensions[0] = static_cast<uint32_t>(tex_w);
    lm.dimensions[1] = static_cast<uint32_t>(tex_h);
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &lm);

    const uint32_t img_size = alignUp(static_cast<uint32_t>(dkImageLayoutGetSize(&layout)), DK_MEMBLOCK_ALIGNMENT);
    const uint32_t staging_size = alignUp(static_cast<uint32_t>(tex_w * tex_h * 4), DK_MEMBLOCK_ALIGNMENT);

    DkMemBlockMaker fmb;
    dkMemBlockMakerDefaults(&fmb, m_device, img_size);
    fmb.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    m_font_mem = dkMemBlockCreate(&fmb);
    if (!m_font_mem) return false;
    dkImageInitialize(&m_font_image, &layout, m_font_mem, 0);

    DkMemBlockMaker smb;
    dkMemBlockMakerDefaults(&smb, m_device, staging_size);
    smb.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    DkMemBlock staging = dkMemBlockCreate(&smb);
    if (!staging) return false;
    std::memcpy(dkMemBlockGetCpuAddr(staging), pixels, static_cast<size_t>(tex_w * tex_h * 4));

    // Write image descriptor (slot 0) and sampler descriptor (slot 0).
    auto* desc_cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(m_desc_mem));
    auto* img_desc = reinterpret_cast<DkImageDescriptor*>(desc_cpu);
    auto* smp_desc = reinterpret_cast<DkSamplerDescriptor*>(desc_cpu + 0x4000);

    DkImageView font_view;
    dkImageViewDefaults(&font_view, &m_font_image);
    dkImageDescriptorInitialize(img_desc, &font_view, false, false);

    DkSampler sampler;
    dkSamplerDefaults(&sampler);
    sampler.minFilter = DkFilter_Linear;
    sampler.magFilter = DkFilter_Linear;
    sampler.wrapMode[0] = DkWrapMode_ClampToEdge;
    sampler.wrapMode[1] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize(smp_desc, &sampler);

    // Copy staging buffer into font texture on GPU.
    dkCmdBufClear(m_cmdbuf);
    const DkCopyBuf src_buf = {dkMemBlockGetGpuAddr(staging), static_cast<uint32_t>(tex_w * 4), static_cast<uint32_t>(tex_h)};
    const DkImageRect dst_rect = {0, 0, 0, static_cast<uint32_t>(tex_w), static_cast<uint32_t>(tex_h), 1};
    dkCmdBufCopyBufferToImage(m_cmdbuf, &src_buf, &font_view, &dst_rect, 0);
    dkCmdBufBarrier(m_cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
    const DkCmdList list = dkCmdBufFinishList(m_cmdbuf);
    dkQueueSubmitCommands(m_queue, list);
    dkQueueWaitIdle(m_queue);
    dkMemBlockDestroy(staging);

    io.Fonts->SetTexID(static_cast<ImTextureID>(dkMakeTextureHandle(0, 0)));
    return true;
}

bool DrakoImguiRenderer::initialize(void* native_window, uint32_t width, uint32_t height,
                                    const void* vsh_dksh, uint32_t vsh_size,
                                    const void* fsh_dksh, uint32_t fsh_size) {
    m_width = width;
    m_height = height;

    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.cbDebug = drakoDebugCb;
    m_device = dkDeviceCreate(&dm);
    if (!m_device) { debugLog("dkDeviceCreate failed"); return false; }

    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, m_device);
    qm.flags = DkQueueFlags_Graphics;
    m_queue = dkQueueCreate(&qm);
    if (!m_queue) { debugLog("dkQueueCreate failed"); shutdown(); return false; }

    DkImageLayoutMaker fblm;
    dkImageLayoutMakerDefaults(&fblm, m_device);
    fblm.flags  = DkImageFlags_UsageRender | DkImageFlags_UsagePresent;
    fblm.format = DkImageFormat_RGBA8_Unorm;
    fblm.dimensions[0] = width;
    fblm.dimensions[1] = height;
    DkImageLayout fb_layout;
    dkImageLayoutInitialize(&fb_layout, &fblm);
    const uint32_t fb_size = alignUp(static_cast<uint32_t>(dkImageLayoutGetSize(&fb_layout)), DK_MEMBLOCK_ALIGNMENT);

    DkMemBlockMaker fbmm;
    dkMemBlockMakerDefaults(&fbmm, m_device, fb_size * kNumFramebuffers);
    fbmm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    m_fb_mem = dkMemBlockCreate(&fbmm);
    if (!m_fb_mem) { debugLog("fb_mem failed"); shutdown(); return false; }

    const DkImage* fb_ptrs[kNumFramebuffers];
    for (uint32_t i = 0; i < kNumFramebuffers; ++i) {
        dkImageInitialize(&m_framebuffers[i], &fb_layout, m_fb_mem, i * fb_size);
        fb_ptrs[i] = &m_framebuffers[i];
    }

    DkSwapchainMaker scm;
    dkSwapchainMakerDefaults(&scm, m_device, native_window, fb_ptrs, kNumFramebuffers);
    m_swapchain = dkSwapchainCreate(&scm);
    if (!m_swapchain) { debugLog("dkSwapchainCreate failed"); shutdown(); return false; }

    DkMemBlockMaker cmm;
    dkMemBlockMakerDefaults(&cmm, m_device, kCmdMemSize);
    cmm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    m_cmd_mem = dkMemBlockCreate(&cmm);
    if (!m_cmd_mem) { debugLog("cmd_mem failed"); shutdown(); return false; }

    DkCmdBufMaker cbm;
    dkCmdBufMakerDefaults(&cbm, m_device);
    m_cmdbuf = dkCmdBufCreate(&cbm);
    if (!m_cmdbuf) { debugLog("dkCmdBufCreate failed"); shutdown(); return false; }
    dkCmdBufAddMemory(m_cmdbuf, m_cmd_mem, 0, kCmdMemSize);

    DkMemBlockMaker codemm;
    dkMemBlockMakerDefaults(&codemm, m_device, kCodeMemSize);
    codemm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    m_code_mem = dkMemBlockCreate(&codemm);

    DkMemBlockMaker dmm;
    dkMemBlockMakerDefaults(&dmm, m_device, kDescMemSize);
    dmm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    m_desc_mem = dkMemBlockCreate(&dmm);

    DkMemBlockMaker vmm;
    dkMemBlockMakerDefaults(&vmm, m_device, kVtxMemSize);
    vmm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    m_vtx_mem = dkMemBlockCreate(&vmm);

    DkMemBlockMaker umm;
    dkMemBlockMakerDefaults(&umm, m_device, kUboMemSize);
    umm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    m_ubo_mem = dkMemBlockCreate(&umm);

    if (!m_code_mem || !m_desc_mem || !m_vtx_mem || !m_ubo_mem) {
        debugLog("memblock alloc failed");
        shutdown();
        return false;
    }

    const bool ok_vsh = loadShaderBytes(vsh_dksh, vsh_size, 0, &m_vsh);
    const bool ok_fsh = loadShaderBytes(fsh_dksh, fsh_size, 64 * 1024, &m_fsh);
    m_has_shaders = ok_vsh && ok_fsh;
    if (!m_has_shaders)
        debugLog("shader init failed");

    if (!uploadFontAtlas()) {
        debugLog("uploadFontAtlas failed");
        shutdown();
        return false;
    }
    m_initialized = true;
    return true;
}

void DrakoImguiRenderer::shutdown() {
    if (m_queue)     dkQueueWaitIdle(m_queue);
    if (m_swapchain) { dkSwapchainDestroy(m_swapchain); m_swapchain = nullptr; }
    if (m_cmdbuf)    { dkCmdBufDestroy(m_cmdbuf);       m_cmdbuf = nullptr; }
    if (m_queue)     { dkQueueDestroy(m_queue);         m_queue = nullptr; }
    if (m_ubo_mem)   { dkMemBlockDestroy(m_ubo_mem);    m_ubo_mem = nullptr; }
    if (m_vtx_mem)   { dkMemBlockDestroy(m_vtx_mem);    m_vtx_mem = nullptr; }
    if (m_font_mem)  { dkMemBlockDestroy(m_font_mem);   m_font_mem = nullptr; }
    if (m_desc_mem)  { dkMemBlockDestroy(m_desc_mem);   m_desc_mem = nullptr; }
    if (m_code_mem)  { dkMemBlockDestroy(m_code_mem);   m_code_mem = nullptr; }
    if (m_cmd_mem)   { dkMemBlockDestroy(m_cmd_mem);    m_cmd_mem = nullptr; }
    if (m_fb_mem)    { dkMemBlockDestroy(m_fb_mem);     m_fb_mem = nullptr; }
    if (m_device)    { dkDeviceDestroy(m_device);       m_device = nullptr; }
    m_initialized = false;
}

bool DrakoImguiRenderer::beginFrame(int* out_slot) {
    if (!m_initialized || !out_slot)
        return false;
    *out_slot = dkQueueAcquireImage(m_queue, m_swapchain);
    return *out_slot >= 0;
}

void DrakoImguiRenderer::renderAndPresent(int slot, ImDrawData* draw_data) {
    if (!m_initialized || slot < 0 || slot >= static_cast<int>(kNumFramebuffers))
        return;

    dkCmdBufClear(m_cmdbuf);

    DkImageView target_view;
    dkImageViewDefaults(&target_view, &m_framebuffers[slot]);
    const DkImageView* targets[] = {&target_view};
    dkCmdBufBindRenderTargets(m_cmdbuf, targets, 1, nullptr);

    const DkViewport vp = {0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
    dkCmdBufSetViewports(m_cmdbuf, 0, &vp, 1);

    const DkScissor full_scissor = {0, 0, m_width, m_height};
    dkCmdBufSetScissors(m_cmdbuf, 0, &full_scissor, 1);
    dkCmdBufClearColorFloat(m_cmdbuf, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 0.0f);

    if (m_has_shaders && draw_data && draw_data->TotalVtxCount > 0) {
        // Upload orthographic projection matrix (column-major).
        const float L = draw_data->DisplayPos.x;
        const float R = draw_data->DisplayPos.x + draw_data->DisplaySize.x;
        const float T = draw_data->DisplayPos.y;
        const float B = draw_data->DisplayPos.y + draw_data->DisplaySize.y;
        const float ortho[16] = {
            2.0f / (R - L),     0.0f,               0.0f, 0.0f,
            0.0f,               2.0f / (T - B),     0.0f, 0.0f,
            0.0f,               0.0f,              -1.0f, 0.0f,
            (R + L) / (L - R),  (T + B) / (B - T),  0.0f, 1.0f,
        };
        std::memcpy(dkMemBlockGetCpuAddr(m_ubo_mem), ortho, sizeof(ortho));

        const DkShader* shaders[] = {&m_vsh, &m_fsh};
        dkCmdBufBindShaders(m_cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);

        const DkBufExtents ubo_ext = {dkMemBlockGetGpuAddr(m_ubo_mem), 256};
        dkCmdBufBindUniformBuffers(m_cmdbuf, DkStage_Vertex, 0, &ubo_ext, 1);

        const DkGpuAddr desc_gpu = dkMemBlockGetGpuAddr(m_desc_mem);
        dkCmdBufBindImageDescriptorSet(m_cmdbuf, desc_gpu, 16);
        dkCmdBufBindSamplerDescriptorSet(m_cmdbuf, desc_gpu + 0x4000, 16);

        DkRasterizerState rast;
        dkRasterizerStateDefaults(&rast);
        rast.cullMode = DkFace_None;
        dkCmdBufBindRasterizerState(m_cmdbuf, &rast);

        DkDepthStencilState ds;
        dkDepthStencilStateDefaults(&ds);
        ds.depthTestEnable = false;
        ds.depthWriteEnable = false;
        dkCmdBufBindDepthStencilState(m_cmdbuf, &ds);

        DkColorState cs;
        dkColorStateDefaults(&cs);
        cs.blendEnableMask = 1;
        dkCmdBufBindColorState(m_cmdbuf, &cs);

        DkBlendState blend;
        dkBlendStateDefaults(&blend);
        blend.srcColorBlendFactor = DkBlendFactor_SrcAlpha;
        blend.dstColorBlendFactor = DkBlendFactor_InvSrcAlpha;
        blend.srcAlphaBlendFactor = DkBlendFactor_One;
        blend.dstAlphaBlendFactor = DkBlendFactor_InvSrcAlpha;
        dkCmdBufBindBlendStates(m_cmdbuf, 0, &blend, 1);

        const DkVtxAttribState attribs[3] = {
            {0, 0, offsetof(ImDrawVert, pos), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
            {0, 0, offsetof(ImDrawVert, uv),  DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
            {0, 0, offsetof(ImDrawVert, col), DkVtxAttribSize_4x8,  DkVtxAttribType_Unorm, 0},
        };
        dkCmdBufBindVtxAttribState(m_cmdbuf, attribs, 3);
        const DkVtxBufferState vbuf_state = {sizeof(ImDrawVert), 0};
        dkCmdBufBindVtxBufferState(m_cmdbuf, &vbuf_state, 1);

        const uint32_t slot_base = static_cast<uint32_t>(slot) * (kVtxMemSize / kNumFramebuffers);
        const uint32_t slot_limit = slot_base + (kVtxMemSize / kNumFramebuffers);
        auto* vtx_cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(m_vtx_mem));
        const DkGpuAddr vtx_gpu = dkMemBlockGetGpuAddr(m_vtx_mem);
        uint32_t cursor = slot_base;

        for (int n = 0; n < draw_data->CmdListsCount; ++n) {
            const ImDrawList* cmd_list = draw_data->CmdLists[n];
            const uint32_t vtx_bytes = static_cast<uint32_t>(cmd_list->VtxBuffer.Size * sizeof(ImDrawVert));
            const uint32_t idx_bytes = static_cast<uint32_t>(cmd_list->IdxBuffer.Size * sizeof(ImDrawIdx));
            const uint32_t vtx_off = alignUp(cursor, 16);
            const uint32_t idx_off = alignUp(vtx_off + vtx_bytes, 16);
            if (idx_off + idx_bytes > slot_limit)
                break;

            std::memcpy(vtx_cpu + vtx_off, cmd_list->VtxBuffer.Data, vtx_bytes);
            std::memcpy(vtx_cpu + idx_off, cmd_list->IdxBuffer.Data, idx_bytes);
            cursor = idx_off + idx_bytes;

            const DkBufExtents vtx_ext = {vtx_gpu + vtx_off, vtx_bytes};
            dkCmdBufBindVtxBuffers(m_cmdbuf, 0, &vtx_ext, 1);
            dkCmdBufBindIdxBuffer(m_cmdbuf,
                sizeof(ImDrawIdx) == 2 ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32,
                vtx_gpu + idx_off);

            for (int i = 0; i < cmd_list->CmdBuffer.Size; ++i) {
                const ImDrawCmd& cmd = cmd_list->CmdBuffer[i];
                if (cmd.UserCallback)
                    continue;
                const int x0 = static_cast<int>(cmd.ClipRect.x - draw_data->DisplayPos.x);
                const int y0 = static_cast<int>(cmd.ClipRect.y - draw_data->DisplayPos.y);
                const int x1 = static_cast<int>(cmd.ClipRect.z - draw_data->DisplayPos.x);
                const int y1 = static_cast<int>(cmd.ClipRect.w - draw_data->DisplayPos.y);
                if (x1 <= x0 || y1 <= y0)
                    continue;

                const DkScissor sc = {
                    static_cast<uint32_t>(x0 < 0 ? 0 : x0),
                    static_cast<uint32_t>(y0 < 0 ? 0 : y0),
                    static_cast<uint32_t>(x1 - (x0 < 0 ? 0 : x0)),
                    static_cast<uint32_t>(y1 - (y0 < 0 ? 0 : y0)),
                };
                dkCmdBufSetScissors(m_cmdbuf, 0, &sc, 1);

                const DkResHandle tex_handle = static_cast<DkResHandle>(cmd.GetTexID());
                dkCmdBufBindTextures(m_cmdbuf, DkStage_Fragment, 0, &tex_handle, 1);
                dkCmdBufDrawIndexed(m_cmdbuf, DkPrimitive_Triangles,
                                    cmd.ElemCount, 1, cmd.IdxOffset, static_cast<int32_t>(cmd.VtxOffset), 0);
            }
        }
    }

    dkCmdBufSignalFence(m_cmdbuf, &m_frame_fences[slot], false);
    const DkCmdList list = dkCmdBufFinishList(m_cmdbuf);
    dkQueueSubmitCommands(m_queue, list);
    dkQueuePresentImage(m_queue, m_swapchain, slot);
    dkQueueWaitIdle(m_queue);
}

} // namespace mangohud
