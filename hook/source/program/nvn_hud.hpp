// SPDX-License-Identifier: MIT
// In-game NVN1 DMA compositor for libinject (OunceOverlay).
// Completely module-agnostic: composites whatever HUD canvas and Dear ImGui
// Base Hub the overlay host produces onto the game's swapchain texture via
// pure DMA (nvnCommandBufferCopyBufferToTexture) without touching game state.
#pragma once

#include "../../common/libinject_ipc.h"
#include <cstdint>

namespace mangohud {

using NvnGenericFn = void (*)();
using NvnGetProcFn = NvnGenericFn (*)(const void* device, const char* name);

/// Resolves NVN1 entry points needed for in-game overlay compositing.
/// Safe to call with device == nullptr or multiple times across devices.
void nvnHudInitProcs(const void* device, NvnGetProcFn get_proc);

/// Records a newly initialized NVNdevice*.
void nvnHudTrackDeviceInit(void* device);

/// Tracks the NVNdevice* bound to a window builder.
void nvnHudTrackWindowBuilderDevice(void* builder, const void* device);

/// Tracks swapchain textures passed to nvnWindowBuilderSetTextures.
void nvnHudTrackWindowBuilderTextures(void* builder, int num_textures, void* const* textures);

/// Associates a tracked NVNwindow with the textures and device from its builder.
void nvnHudTrackWindowInit(void* window, const void* builder);

/// Tracks the NVNdevice* bound to a queue builder.
void nvnHudTrackQueueBuilderDevice(void* builder, const void* device);

/// Associates a tracked NVNqueue with the device from its builder.
void nvnHudTrackQueueInit(void* queue, const void* builder);

/// Returns true while the in-game Dear ImGui Base Hub or Ultrahand overlay is open.
bool nvnHudMenuIsOpen();

/// Immediately marks the native Ultrahand overlay visible/hidden so input swallowing
/// stays continuous across the ImGui -> Ultrahand handoff without a 1-frame leak.
void nvnHudNotifyOverlayVisible(bool visible);

/// Present-interval override (-1 = game default, 0 = uncapped, 1 = 60 Hz, 2 = 30 Hz).
void    nvnHudSetPresentIntervalOverride(int32_t interval);
int32_t nvnHudGetPresentIntervalOverride();

/// Called by the nvnWindowSetPresentInterval hook to record the game's requested
/// interval and return the effective interval to pass to NVN.
int32_t nvnHudFilterPresentInterval(void* window, int32_t game_interval);

/// Returns the most recent swapchain crop rectangle and backing texture size.
bool nvnHudGetLastCrop(int32_t* out_x, int32_t* out_y,
                       int32_t* out_w, int32_t* out_h,
                       int32_t* out_tex_w, int32_t* out_tex_h);

/// Steps the libinject host frame and blits any active HUD panel + Base Hub
/// onto window's texture_index before Present.
/// Also outputs the swapchain texture's width and height if non-null.
void nvnHudRender(void* queue, void* window, int texture_index,
                  uint32_t dt_us, const MangoHudTelemetry& tel,
                  uint64_t mem_used_bytes, uint64_t mem_total_bytes,
                  uint64_t buttons,
                  const MangoHudMouseState* mouse,
                  uint16_t* out_width, uint16_t* out_height);

} // namespace mangohud
