# Technical Architecture

## 1. Non-Destructive Route 3 Chroot Design

Instead of flashing custom boot/vendor images, `enter-debian.sh` mounts `/data/local/mustang-debian/debian-arm64.ext4`, pauses Android's `system_server`, stops `surfaceflinger` / `vendor.hwcomposer-3` / `audioserver` / `lmkd`, reclaims Android user-app processes (`uid >= 10000`) to free 8+ GB of RAM while preserving Android hardware HALs (`gralloc`, `servicemanager`, `adbd`, `aoc`), and launches `phoc` (wlroots Vulkan renderer on `vs-drm` 120Hz) + `phosh`.

Because all `/sys` devfreq/cpufreq tweaks are purely volatile runtime writes, returning via `return-android.sh` (clean unmount + reboot) leaves stock Android 100% untouched.

## 2. Custom PowerVR Vulkan 1.4 ICD (`libvulkan_mustang_pvr.so`)

PowerVR D-Series DXT-48-1536 MC1 (`vulkan.powervr.so` `25.3@6908880`) runs on Android Bionic and lacks:
1. Native Linux Wayland/X11 WSI extensions (`VK_KHR_wayland_surface`, `VK_KHR_xcb_surface`, `VK_KHR_xlib_surface`, `VK_KHR_swapchain`).
2. Hardware `textureCompressionBC` (BC1–BC7), causing DXVK to skip the GPU and D3D12/UE5 games to fail `vkCreateImage`.

Our ICD wrapper solves both in three C modules:
- **`vulkan_mustang_pvr.c`**: Loads Android's `vulkan.powervr.so` via `libhybris`, preserves ARM64 `tpidr_el0` TLS around `android_dlopen`, exposes WSI extensions, pads non-imported `vkAllocateMemory` sizes to 4KB, and aligns image memory requirements to 4KB.
- **`wayland_wsi.c`**:
  - **Wayland**: Allocates linear DMA-BUF swapchain images, exports `sync_file` fences via `VK_KHR_external_fence_fd`, and imports them with `DMA_BUF_IOCTL_IMPORT_SYNC_FILE` for zero-copy async presentation.
  - **X11 (Xwayland)**: Runs a dedicated per-swapchain async `x11_present_worker` thread (`VkFence` + `XShmPutImage`), allowing `vkQueuePresentKHR` to return immediately (`< 0.1 ms`) for full 3-stage CPU/GPU/XShm pipelining (`vkcube --wsi xcb 1280x720`: `59 FPS -> 267.8 FPS`).
- **`bcn_emu.c` + `bcdec.h`**:
  - Advertises `textureCompressionBC = VK_TRUE` and `viewportSubPixelBits >= 4` (stripping `textureCompressionBC` before forwarding `vkCreateDevice`).
  - Maps all 14 Vulkan BC formats (`BC1`–`BC7`) to native uncompressed formats (`RGBA8_UNORM/SRGB`, `R8/R8G8`, `RGBA16F`).
  - Intercepts `vkCmdCopyBufferToImage*`, decodes BC blocks lock-free right before `vkQueueSubmit*` / `vkCmdExecuteCommands` into host-visible 32 MB staging slabs (with idle slab trimming capped at 64 MB), hooks `vkBeginCommandBuffer` to prevent `O(N^2)` re-decoding, clamps 4KB-padded big buffer `VkMemoryRequirements.size` so DXVK's `createGlobalBuffer` succeeds, and passes `VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT` on pool resets.

## 3. PowerVR Driver Quirks Discovered & Mitigated

- **DXVK `tilerMode = True` Secondary Command Buffer Leak**: On PowerVR `25.3@6908880`, DXVK 3.1.1 auto-enables `dxvk.tilerMode = True` for ImgTec (`0x1010`), recording render passes into `VK_COMMAND_BUFFER_LEVEL_SECONDARY` with Dynamic Rendering (`stype=1000044004`). After ~3,729 reuses (or ~6,159 with `RELEASE_RESOURCES_BIT`), `vkEndCommandBuffer` returns `VK_ERROR_OUT_OF_DEVICE_MEMORY (-2)`, killing DXVK's CS thread and causing a 120s RenderThread hang. Setting `dxvk.tilerMode = False` (plus `enableDescriptorBuffer = False`, `enableGraphicsPipelineLibrary = False`) eliminates this crash completely.
- **DXVK Global Buffer 4KB Mismatch**: PowerVR rounds `vkGetBufferMemoryRequirements` up to 4096 bytes while DXVK aligns dedicated chunks to 256 bytes (e.g. `72846336` vs `72847360`), causing `Failed to create global buffer`. Padding `vkAllocateMemory` to 4KB and clamping `>= 16 MB` buffer `mr.size` to the requested size fixes this cleanly.
- **Steam Chroot `CLONE_NEWUSER` EPERM**: `steam-arm-phosh` patches `SteamLinuxRuntime_4-arm64/_v2-entry-point` (`mustang-chroot-slr4-bypass-v14`) to bypass pressure-vessel inside chroot, apply DXVK/FEX defaults, register 10 extra `xrandr` modes, and guard against stale bind-mount inodes after compositor respawns.
