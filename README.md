# Mustang Linux — Native Debian 13 (Trixie) + PowerVR Vulkan 1.4 + Steam Gaming on Google Pixel 10 Pro XL

[English](README.md) | [简体中文](README.zh-CN.md) | [XDA Release Post](docs/XDA_POST.md) | [Technical Architecture](docs/ARCHITECTURE.md)

Run a full hardware-accelerated **Debian 13 (Trixie) ARM64** desktop (**Phoc/Phosh @ 120Hz**) and **Steam ARM64 + Proton + DXVK + FEX-Emu** PC gaming stack on the **Google Pixel 10 Pro XL (`mustang`, Tensor G5, PowerVR D-Series DXT-48-1536 MC1)** — with **zero flashing, zero partition edits, and zero permanent impact on stock Android**.

---

## Highlights

- **100% Non-Destructive (Route 3 Chroot)**: Runs from an ext4 image (`/data/local/mustang-debian/debian-arm64.ext4`) on rooted stock Android. Returning to Android reboots cleanly back to stock governors, `lmkd`, and services — zero permanent changes to Android CPU/GPU or system partitions.
- **Hardware PowerVR Vulkan 1.4 ICD (`libvulkan_mustang_pvr.so`)**:
  - Bridges Android's Bionic `vulkan.powervr.so` into Debian glibc via `libhybris`.
  - **Custom Wayland + Async X11 XShm WSI (`wayland_wsi.c`)**: Zero-copy DMA-BUF + `sync_file` async presentation on Wayland, and a dedicated per-swapchain async X11 XShm present worker thread (`vkcube --wsi xcb 1280x720`: **59 FPS → 267.8 FPS**).
  - **Built-in BC1–BC7 Software Decompression Layer (`bcn_emu.c` + `bcdec.h`)**: Unlocks **DXVK (D3D8–D3D11)** and **vkd3d-proton (D3D12)** on PowerVR hardware that lacks native BCn texture compression, with 4KB buffer/memory alignment fixes, lock-free decode, `VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT`, and 64 MB idle staging-slab trimming.
- **Steam ARM64 + Proton + DXVK + FEX-Emu (`steam-arm-phosh`)**:
  - Automatic chroot bypass for `SteamLinuxRuntime_4-arm64` (`CLONE_NEWUSER` EPERM).
  - Pre-tuned `DXVK_CONFIG` (`dxvk.tilerMode = False`, `enableDescriptorBuffer = False`, `enableGraphicsPipelineLibrary = False`, `maxMemoryBudget = 3072`) avoiding PowerVR's proprietary driver secondary command buffer leak.
  - Pre-tuned FEX-Emu flags (`FEX_HALFBARRIERTSOENABLED=1`, `FEX_X87REDUCEDPRECISION=1`, `FEX_MULTIBLOCK=1`).
  - 10 extra `xrandr` gaming modes (`1366x768`, `1152x648`, `960x540`, `854x480`, `800x450`, plus native ~2.44:1 ultrawide `1800x738`, `1600x656`, `1440x590`, `1200x492`, `960x394`) with no forced resolution lock.
- **Mobile Desktop Polish**:
  - Full-width edge gesture daemon (`mustang-edge-gestured.py`) for bottom bar Overview and top Control Center with panel-state awareness.
  - Hardware brightness, volume, haptics, AOC audio/mic FIFO bridges, Wi-Fi/cellular routing, and safe Android background RAM reclamation on entry.

## Verified Hardware & Software

| Component | Status | Notes |
| :--- | :--- | :--- |
| Display (`vs-drm`, `1344x2992 @ 120Hz`) | Working | Phoc Vulkan renderer + Phosh |
| GPU (`PowerVR DXT-48-1536 MC1`) | Working | Vulkan 1.4.317 + Mesa Zink OpenGL 4.6 |
| BC1–BC7 Textures (`DXVK` / `vkd3d`) | Working | Software decode in `libvulkan_mustang_pvr.so` |
| Steam ARM64 + Proton + FEX-Emu | Working | Tested with Unreal Engine 5.8 (`Dumpster Gang Demo`) |
| Touch, Edge Gestures, OSK, Gamepad | Working | `mustang-edge-gestured.py` + Onboard + virtual gamepad |
| Audio / Mic / Haptics / Brightness | Working | AOC FIFO daemons + sysfs bridges |
| Stock Android Isolation | Verified | Zero permanent CPU/GPU/partition changes |

## Repository Layout

- `icd/` — Custom PowerVR Vulkan ICD wrapper (`vulkan_mustang_pvr.c`, `wayland_wsi.c`, `bcn_emu.c`, `bcdec.h`, `mustang_powervr.json`, `build.sh`).
- `host-scripts/` — Android-side scripts installed under `/data/local/mustang-debian/` (`enter-debian.sh`, `return-android.sh`, `return-watcher.sh`).
- `debian-scripts/` — Debian-side daemons, desktop launchers, and Steam wrapper installed under `/usr/local/bin/`.
- `configs/` — Reference `/etc` & user configs for Phoc, Zink, Openbox, PipeWire AOC speaker, udev, and Ananicy.
- `docs/` — Technical architecture notes and XDA Developers release post.

## Quick Start (Prebuilt Release)

> **Prerequisites**: Rooted Google Pixel 10 Pro XL (`mustang`, KernelSU / ReSukiSU / Magisk) with an existing Debian 13 ARM64 ext4 rootfs at `/data/local/mustang-debian/debian-arm64.ext4` and `/opt/mustang-android/vendor` bind-mounted from your device's own `/vendor`.

1. Download `mustang-linux-prebuilt-v1.0.tar.gz` and `SHA256SUMS.txt` from **GitHub Releases** and verify checksums:
   ```bash
   sha256sum -c SHA256SUMS.txt
   ```
2. Push and deploy to your device (from Android root shell):
   - Copy `host-scripts/*` → `/data/local/mustang-debian/` (`chmod 755`).
   - Inside Debian rootfs:
     - Copy `prebuilt/libvulkan_mustang_pvr.so` → `/opt/mustang-android/hybris/icd/` (`chmod 755`).
     - Copy `prebuilt/libhybris-common.so.1` → `/opt/mustang-android/hybris/lib/`.
     - Copy `prebuilt/q.so` → `/opt/mustang-android/hybris/lib/libhybris/linker/`.
     - Copy `icd/mustang_powervr.json` → `/usr/share/vulkan/icd.d/`.
     - Copy `debian-scripts/*` → `/usr/local/bin/` (`chmod 755`).
3. Enter Debian from Android root shell:
   ```bash
   su -c '/data/local/mustang-debian/enter-debian.sh &'
   ```
4. Launch Steam Desktop from Phosh, or via terminal:
   ```bash
   steam-arm-phosh --desktop
   ```
   - Per-game fallback to WineD3D Zink OpenGL (if a legacy game dislikes DXVK): add `PROTON_USE_WINED3D=1 %command%` in Steam Launch Options.

## Building `libvulkan_mustang_pvr.so` from Source

Provide `libhybris`, `android-headers`, and an `aarch64` Debian 13 sysroot, then run:
```bash
LIBHYBRIS_DIR=/path/to/libhybris/hybris \
ANDROID_HEADERS_DIR=/path/to/android-headers \
ARM64_SYSROOT=/path/to/arm64_sysroot \
./icd/build.sh
```
Artifacts are emitted under `icd/out/`.

## Disclaimer & Safety

- **No proprietary Android/Google/Imagination firmware or binaries are distributed here.**
- Never flash or modify device partitions with these scripts; this project is strictly a userspace chroot + Vulkan ICD wrapper.
- Never run `reboot` directly from inside the Linux chroot — always use `return-android.sh` (or hardware reboot) so `debian-arm64.ext4` unmounts cleanly.

## License

MIT License — see [LICENSE](LICENSE) and [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
