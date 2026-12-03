# Fallback Architecture: In-Game Swapchain Rendering Inside `exlaunch-ounce` (`subsdk9`)

If `kaiHEN`'s resident plugin policy (`mig` SAC) blocks `vi:m` / `vi:s` overlay layers on Switch 2 — or if you want per-frame synchronized drawing inside a specific game without any external `vi` layer — use this fallback architecture inside `hook/` (`exlaunch-ounce` `subsdk9`).

## How It Works
`hook/source/program/main.cpp` already intercepts the game's `Present` call dynamically via ELF64 `DT_HASH` symbol resolution:
- **Switch 1 games on Switch 2 (NVN1):** `nvnBootstrapLoader` -> `nvnDeviceGetProcAddress` -> `nvnQueuePresentTexture(NVNqueue*, NVNwindow*, int textureIndex)`
- **Switch 2 native games (NVN2):** `nvn2BootstrapLoader` -> `nvn2DeviceGetProcAddress` -> `nvn2QueuePresentTexture(...)`
- **Vulkan games:** `vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR*)`

Instead of only timestamping `Present` and sending `MangoHudFrameSample` to `mangohud.nso`, `subsdk9` renders the MangoHud HUD directly onto the game's swapchain texture right before calling `Orig(...)`:

1. **NVN1 (Switch 1 games, e.g. Fire Emblem):**
   - Also intercept `nvnDeviceInitialize`, `nvnQueueInitialize`, `nvnWindowBuilderSetTextures`, and `nvnWindowSetCrop` in `hookedNvnDeviceGetProcAddress` to capture the game's `NVNdevice*`, `NVNqueue*`, and swapchain `NVNtexture*[]`.
   - Allocate a dedicated `NVNmemoryPool` (~2 MiB) for ImGui's font texture, vertex/index buffers, command buffer, and precompiled NVN shader program (standard `imgui-nvn` pattern from Switch 1 `exlaunch` mods).
   - Inside `hookedNvnQueuePresentTexture`:
     1. Run `mangohud::renderHud()` (from `libmangohud_core.a`), optionally pulling hardware telemetry (`MangoHudCmd_GetTelemetry`) from `mangohud.nso` once every 30 frames.
     2. Record an `NVNcommandBuffer` targeting `swapchain_textures[textureIndex]` (load existing color, alpha-blend ImGui draw lists on top).
     3. Submit to `queue` and call `g_orig_nvn_present(queue, window, textureIndex)`.

2. **NVN2 (Native Switch 2 games):**
   - Same hook flow via `nvn2DeviceGetProcAddress` / `nvn2QueuePresentTexture`, using GA10F shader binaries compiled with `uam2` (`overlay/shaders/imgui_vsh.glsl` / `imgui_fsh.glsl`) wrapped in NVN2's shader header, or CPU-blitting a tiny 320×128 RGBA overlay directly into a staged `nvn2CommandBufferCopyBufferToTexture` region at the top-left of the swapchain texture (avoids needing NVN2's full shader/descriptor ABI!).

3. **Vulkan games (`vkQueuePresentKHR`):**
   - Intercept `vkCreateSwapchainKHR` / `vkGetSwapchainImagesKHR` and reuse upstream MangoHud's Vulkan ImGui renderer directly.

## Trade-offs vs. System-Wide `vi` Overlay (`mangohud.nso`)
- **Pros:** Does not require `vi:m`/`vi:s` privileges; exact 1:1 frame pacing with the game; captured in Switch screenshots/video recordings.
- **Cons:** Requires per-API rendering code (NVN1, NVN2, Vulkan) and uses ~2 MiB from the game's own heap/GPU pool.
