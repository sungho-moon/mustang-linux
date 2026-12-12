# XDA Developers Release Post (v2.0 — Ready to Paste)

> **Suggested Forum**: Google Pixel 10 Pro XL → Development / Guides, News, & Discussion  
> **Suggested Title**: `[DEV][TOOL][mustang][v2.0] Out-of-the-Box Native Debian 13 (Phosh 120Hz) + PowerVR Vulkan 1.4 ICD (501 FPS XShm, BC1-BC7) + Steam/DXVK/FEX — Android 17 & 18 Stock GKI Ready!`

---

### Post Body (Copy & Paste into XDA Editor)

```text
[SIZE=6][B]Mustang Linux v2.0 — Out-of-the-Box Native Debian 13 (Phosh 120Hz) + Hardware PowerVR Vulkan 1.4 + Steam/DXVK/FEX on Pixel 10 Pro XL[/B][/SIZE]

[B]Zero kernel flashing. Zero partition edits. Zero permanent impact on Android. Tested on Android 17 AND Android 18 "Daifuku" Beta 1 (Stock GKI Kernel 6.12.92).[/B]

[B][SIZE=4]Screenshots (Real Pixel 10 Pro XL Hardware)[/SIZE][/B]
[IMG]https://raw.githubusercontent.com/sungho-moon/mustang-linux/main/docs/screenshots/04-steam-arm64-landscape.jpg[/IMG]
[IMG]https://raw.githubusercontent.com/sungho-moon/mustang-linux/main/docs/screenshots/02-phosh-desktop-apps.jpg[/IMG] [IMG]https://raw.githubusercontent.com/sungho-moon/mustang-linux/main/docs/screenshots/03-phosh-control-center.jpg[/IMG] [IMG]https://raw.githubusercontent.com/sungho-moon/mustang-linux/main/docs/screenshots/01-debian13-system-info.jpg[/IMG]

[B][SIZE=4]What's New in v2.0 / v2.0.1[/SIZE][/B]
[LIST]
[*][B]3-Step Out-of-the-Box Installer Module ([ICODE]Mustang-Linux-Launcher-v2.0.1.zip[/ICODE], ~525 KB):[/B] Flash in KernelSU/ReSukiSU/APatch/Magisk, place the rootfs archive in [ICODE]/sdcard/Download/[/ICODE], open the module's [B]WebUI[/B], run the built-in [B]Compatibility Check[/B], pick disk size (32/48/64 GB sparse ext4), and tap [B]Deploy[/B].
[*][B]Automatic OTA Driver Sync ([ICODE]sync-android-vendor.sh[/ICODE]):[/B] Extracts PowerVR & Bionic libs directly from [I]your own phone[/I] whenever [ICODE]ro.build.fingerprint[/ICODE] changes — [B]100% legal (zero proprietary blobs distributed)[/B] and automatically survives monthly OTAs & major Android upgrades!
[*][B]525 KB Hot-Update Overlay:[/B] Future ICD/daemon fixes ship inside the small module zip and atomically update your Debian image on next entry.
[*][B]Full Android 18 Stock GKI (6.12.92) Support — No Custom Kernel Needed:[/B]
  [LIST]
  [*][ICODE]libforce_out0.so[/ICODE]: Backs DRM PRIME exports with [ICODE]/dev/dma_heap/system-uncached[/ICODE], fixing Android 18 [ICODE]vs-drm[/ICODE] 6.12.92 [ICODE]-ENOSYS[/ICODE] black screens.
  [*][ICODE]libsysvipc_shim.so[/ICODE]: Pure-userspace SysV IPC ([ICODE]sem*[/ICODE]/[ICODE]shm*[/ICODE]) shim with auto-probing — runs Steam ARM64 ([ICODE]libtier0_s.so[/ICODE]) & Xwayland XShm cleanly even though stock GKI omits [ICODE]CONFIG_SYSVIPC[/ICODE].
  [/LIST]
[*][B]Cached Async XShm WSI (+87% Boost):[/B] Upgraded [ICODE]libvulkan_mustang_pvr.so[/ICODE] (verified on PowerVR DDK [ICODE]26.1@7036548[/ICODE], Vulkan [ICODE]1.4.344[/ICODE], Conformance [ICODE]1.4.5.0[/ICODE]) uses cacheable [ICODE]/dev/dma_heap/system[/ICODE] + [ICODE]DMA_BUF_IOCTL_SYNC[/ICODE] — [ICODE]vkcube --wsi xcb[/ICODE] jumped from [B]267.8 FPS → 501.9 FPS @ 720p[/B] and [B]461.2 FPS @ 900p[/B], alongside lock-free BC1–BC7 software decompression unlocking DXVK & vkd3d-proton!
[*][B]Unified Adaptive Power, Thermal & Game Scheduler ([ICODE]powerkeyd[/ICODE] v11 + [ICODE]mustang-perf[/ICODE]):[/B] Single 5-state engine with multi-signal Steam/emulator/hardware-GPU-busy detection, 3-tier thermal awareness (reading [ICODE]gpu0/vote_manager/thermal_max_freq[/ICODE]), native [ICODE]powersave[/ICODE] DSU dynamic scaling (115 MHz idle → 1516–2188 MHz burst), [ICODE]vote_manager/soft_min_freq[/ICODE] reset (198 MHz GPU idle), background [ICODE]steamwebhelper[/ICODE] little-core throttling, [ICODE]phoc[/ICODE]/[ICODE]Xwayland[/ICODE] mid-core protection, and OLED sleep game freezing.
[*][B]Working Control Center Power/Restart + 226x Faster Teardown (44s → 0.19s):[/B] Built-in [ICODE]org.gnome.SessionManager[/ICODE] D-Bus bridge + single-pass teardown eliminates the black-screen reboot stall.
[*][B]Mobile Input & OSK Polish:[/B] Enlarged & raised OSK (+36% taller keys, 110px raised bottom chin, zero [ICODE]...[/ICODE] candidate truncation), ~5–24ms native C Chinese Pinyin completer, and Wayland [ICODE]text-input-v3[/ICODE] enabled across Chromium/Electron/QtWebEngine.
[/LIST]

[B][SIZE=4]Verified & Compatible Versions[/SIZE][/B]
[LIST]
[*][B]Verified:[/B] Pixel 10 Pro XL ([ICODE]mustang[/ICODE]) on [B]Android 18 "Daifuku" Beta 1 ([ICODE]DP21.261120.006[/ICODE], Stock GKI Kernel [ICODE]6.12.92[/ICODE])[/B] and [B]Android 17 (Stock GKI [ICODE]6.12.x[/ICODE])[/B].
[*][B]Theoretically Compatible:[/B] Other Pixel 10 Pro XL ([ICODE]mustang[/ICODE]) builds running the [B][ICODE]6.12.x[/ICODE] GKI kernel branch[/B] (e.g., Android 17 QPR2 / QPR3 Beta, [ICODE]6.12.81[/ICODE], etc.) — GPU/Bionic libs auto-sync from your phone's [ICODE]/vendor[/ICODE], and shims auto-probe at runtime.
[*][B]Not Supported:[/B] [ICODE]6.6.x[/ICODE] kernels (older-generation devices) and non-[ICODE]mustang[/ICODE] hardware (blocked automatically by [ICODE]deploy-image.sh[/ICODE]).
[*][I]Testing another 6.12.x build?[/I] Tap [B]Compatibility Check[/B] in the module WebUI (or run [ICODE]/data/local/mustang-debian/deploy-image.sh --check[/ICODE]) and reply with the report ([ICODE]ro.build.fingerprint[/ICODE] + [ICODE]uname -r[/ICODE] + deploy log) so I can expand this verified list!
[/LIST]

[B][SIZE=4]Quick Start (3 Steps)[/SIZE][/B]
[LIST=1]
[*]Download [ICODE]Mustang-Linux-Launcher-v2.0.1.zip[/ICODE] (~525 KB) and the single-file Full rootfs ([ICODE]mustang-debian13-full.tar.gz[/ICODE], 4.27 GiB) into [ICODE]/sdcard/Download/[/ICODE].
[*]Flash [ICODE]Mustang-Linux-Launcher-v2.0.1.zip[/ICODE] in KernelSU / ReSukiSU / APatch / Magisk and reboot once.
[*]Open the module's [B]WebUI[/B] → pick disk size (32 / 48 / 64 GB) → tap [B]Deploy[/B] → tap [B]Enter Debian 13[/B]!
[/LIST]
[I](Prefer USB ADB from PC? Run [ICODE]./scripts/install.sh 48 /path/to/archive.tar.gz[/ICODE] on Linux/macOS or [ICODE]scripts\install.bat[/ICODE] on Windows.)[/I]

[B][SIZE=4]Source Code & Downloads[/SIZE][/B]
[LIST]
[*][B]GitHub Releases (Latest Launcher Module [ICODE]v2.0.1[/ICODE] & Prebuilt Overlay):[/B] [URL]https://github.com/sungho-moon/mustang-linux/releases/tag/v2.0.1[/URL]
[*][B]Prebuilt Full Image (4.27 GiB single file, direct download — Hugging Face):[/B] [URL]https://huggingface.co/datasets/baisatya/mustang-linux-images/resolve/main/v2.0/mustang-debian13-full.tar.gz[/URL]
[*][B]Hugging Face Repository & SHA256SUMS:[/B] [URL]https://huggingface.co/datasets/baisatya/mustang-linux-images[/URL] ([ICODE]mustang-debian13-full.tar.gz[/ICODE] SHA-256: [ICODE]4bf9710f36608d5981dfc4bffbf418651b340ef245c1856a94d4de8a136693ac[/ICODE])
[*][B]GitHub Repository (MIT License):[/B] [URL]https://github.com/sungho-moon/mustang-linux[/URL]
[/LIST]

[B][SIZE=4]Safety & Compliance[/SIZE][/B]
[LIST]
[*]No proprietary Google / Android / Imagination vendor blobs are distributed; all vendor libraries are synced locally from your own phone.
[*]To return to Android cleanly, use Phosh Control Center [B]Restart / Power Off[/B], the desktop [B]Return to Android[/B] icon, or hold [B]Power + Volume Down for 3s[/B].
[/LIST]
```
