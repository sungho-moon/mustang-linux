# XDA Developers Release Post (Ready to Paste)

> **Suggested Forum**: Google Pixel 10 Pro XL → Development / Guides, News, & Discussion  
> **Suggested Title**: `[DEV][TOOL][mustang] Native Debian 13 (Phosh 120Hz) + Hardware PowerVR Vulkan 1.4 ICD (BC1-BC7 SW Decode) + Steam ARM64/DXVK/FEX Gaming — Zero Flashing!`

---

### Post Body (Copy & Paste into XDA Editor)

```text
[SIZE=6][B]Mustang Linux — Native Debian 13 (Trixie) + Hardware PowerVR Vulkan 1.4 + Steam/DXVK/FEX Gaming on Google Pixel 10 Pro XL[/B][/SIZE]

[B]Zero flashing. Zero partition edits. Zero permanent impact on stock Android.[/B]

This project brings a hardware-accelerated [B]Debian 13 (Trixie) ARM64[/B] desktop ([B]Phoc/Phosh @ 120Hz[/B]) and [B]Steam ARM64 + Proton + DXVK + FEX-Emu[/B] PC gaming stack to the [B]Google Pixel 10 Pro XL (mustang, Tensor G5, PowerVR D-Series DXT-48-1536 MC1)[/B] using a non-destructive Route 3 chroot and a custom open-source Vulkan 1.4 ICD wrapper.

[B][SIZE=4]Key Features[/SIZE][/B]
[LIST]
[*][B]100% Non-Destructive:[/B] Runs out of an ext4 image ([ICODE]/data/local/mustang-debian/debian-arm64.ext4[/ICODE]). Rebooting or running [ICODE]return-android.sh[/ICODE] restores stock Android CPU/GPU governors, [ICODE]lmkd[/ICODE], and services completely untouched.
[*][B]Hardware PowerVR Vulkan 1.4 ICD ([ICODE]libvulkan_mustang_pvr.so[/ICODE]):[/B]
  [LIST]
  [*]Bridges Android's Bionic [ICODE]vulkan.powervr.so[/ICODE] into Debian glibc via [ICODE]libhybris[/ICODE].
  [*][B]Custom Wayland + Async X11 WSI:[/B] Zero-copy DMA-BUF + [ICODE]sync_file[/ICODE] on Wayland, plus a dedicated async X11 XShm present worker thread ([ICODE]vkcube --wsi xcb 1280x720[/ICODE]: [B]59 FPS → 267.8 FPS[/B]).
  [*][B]Built-in BC1–BC7 Software Decompression ([ICODE]bcdec.h[/ICODE]):[/B] PowerVR mobile GPUs lack hardware BCn texture compression. Our ICD intercepts and decodes BC1–BC7 lock-free on the fly, unlocking [B]DXVK (D3D8–D3D11)[/B] and [B]vkd3d-proton (D3D12)[/B] natively on PowerVR!
  [*]Fixes PowerVR's 4KB buffer alignment mismatch for DXVK global buffers and caps idle staging slabs at 64 MB.
  [/LIST]
[*][B]Steam ARM64 + Proton + DXVK + FEX-Emu Out of the Box:[/B]
  [LIST]
  [*]Automatic [ICODE]SteamLinuxRuntime_4-arm64[/ICODE] chroot bypass ([ICODE]CLONE_NEWUSER[/ICODE] workaround).
  [*]Pre-tuned [ICODE]DXVK_CONFIG[/ICODE] avoiding PowerVR's secondary command buffer leak ([ICODE]dxvk.tilerMode = False[/ICODE], [ICODE]maxMemoryBudget = 3072[/ICODE]) and FEX-Emu performance flags.
  [*]Adds 10 extra [ICODE]xrandr[/ICODE] gaming resolutions (including 16:9 handheld modes and native ~2.44:1 full-screen ultrawide modes like [ICODE]1200x492[/ICODE] and [ICODE]1600x656[/ICODE]) with no forced resolution lock.
  [*]Verified running [B]Unreal Engine 5.8[/B] ([I]Dumpster Gang Demo[/I]) in full 3D on PowerVR hardware GPU (~1.3 GB RAM, zero GPU lockups).
  [/LIST]
[*][B]Full Mobile Desktop Integration:[/B] 120Hz Phoc/Phosh, full-width edge gesture daemon, AOC audio/mic FIFO bridges, haptics, brightness/volume controls, Wi-Fi/cellular routing, and automatic Android background RAM reclamation on entry (frees 8+ GB RAM).
[/LIST]

[B][SIZE=4]Screenshots[/SIZE][/B]
[I](Attach your Phosh 120Hz desktop, Steam Desktop, and Dumpster Gang Demo 3D gameplay screenshots here!)[/I]

[B][SIZE=4]Requirements[/SIZE][/B]
[LIST]
[*]Google Pixel 10 Pro XL ([ICODE]mustang[/ICODE]) with root (KernelSU / ReSukiSU / Magisk)
[*]Debian 13 ARM64 ext4 rootfs at [ICODE]/data/local/mustang-debian/debian-arm64.ext4[/ICODE]
[*]Your own device's [ICODE]/vendor[/ICODE] bind-mounted (no proprietary Google/ImgTec blobs are distributed!)
[/LIST]

[B][SIZE=4]Source Code & Downloads[/SIZE][/B]
[LIST]
[*][B]GitHub Repository (MIT License):[/B] [URL]https://github.com/<YOUR_USERNAME>/mustang-linux[/URL]
[*][B]Prebuilt Release Tarball + SHA256SUMS:[/B] [URL]https://github.com/<YOUR_USERNAME>/mustang-linux/releases[/URL]
[/LIST]

[B][SIZE=4]Known Limitations[/SIZE][/B]
[LIST]
[*][ICODE]dxvk.tilerMode = True[/ICODE] triggers an internal device-memory leak in Imagination's proprietary [ICODE]vulkan.powervr.so[/ICODE] (`25.3@6908880`) on Dynamic Rendering secondary command buffers (~3.7k–6.1k reuses), so [ICODE]tilerMode = False[/ICODE] is kept by default for stability.
[*]BC1–BC7 textures are currently decoded to uncompressed formats; real-time BCn → hardware ETC2/ASTC transcoding is planned for future GPU bandwidth gains.
[*]Always exit Debian via [ICODE]return-android.sh[/ICODE] (never run [ICODE]reboot[/ICODE] directly inside chroot) so ext4 unmounts cleanly.
[/LIST]

[B][SIZE=4]Credits[/SIZE][/B]
[LIST]
[*]Sergii "iOrange" Kudlai for [ICODE]bcdec.h[/ICODE]
[*]The [ICODE]libhybris[/ICODE], [ICODE]FEX-Emu[/ICODE], [ICODE]DXVK[/ICODE], [ICODE]Mesa Zink[/ICODE], [ICODE]Phoc/Phosh[/ICODE], and [ICODE]Steam ARM[/ICODE] communities
[/LIST]
```
