# Mustang Linux v2.0 — Native Debian 13 + Hardware PowerVR Vulkan 1.4 + Steam/DXVK/FEX on Google Pixel 10 Pro XL

[English](README.md) | [简体中文](README.zh-CN.md) | [XDA Post](docs/XDA_POST.md) | [酷安发布帖](docs/COOLAPK_POST.md) | [Architecture](docs/ARCHITECTURE.md)

Run a full hardware-accelerated **Debian 13 (Trixie) ARM64** desktop (**Phoc/Phosh @ 120Hz**) and **Steam ARM64 + Proton + DXVK + FEX-Emu** PC gaming environment natively on the **Google Pixel 10 Pro XL (`mustang`, Tensor G5, PowerVR D-Series DXT-48-1536 MC1)** — **zero kernel flashing, zero partition edits, zero permanent impact on Android, verified on Android 17 & Android 18 "Daifuku" Beta 1 (Stock GKI Kernel 6.12.92)**.

---

## Screenshots (Real Hardware — Pixel 10 Pro XL)

| Debian 13 (Trixie) System Info | Phosh 120Hz App Drawer | Phosh Control Center (Wi-Fi / Cellular / Power) |
| :---: | :---: | :---: |
| <img src="docs/screenshots/01-debian13-system-info.jpg" width="260" alt="Debian 13 System Info" /> | <img src="docs/screenshots/02-phosh-desktop-apps.jpg" width="260" alt="Phosh 120Hz App Drawer" /> | <img src="docs/screenshots/03-phosh-control-center.jpg" width="260" alt="Phosh Control Center" /> |

<p align="center">
  <img src="docs/screenshots/04-steam-arm64-landscape.jpg" width="760" alt="Steam ARM64 + FEX + Proton on Pixel 10 Pro XL" /><br/>
  <em>Landscape Steam ARM64 + Steam Linux Runtime 4.0 + FEX-Emu + Proton running natively on Pixel 10 Pro XL</em>
</p>

---

## Highlights (What's New in v2.0)

- **3-Step Out-of-the-Box Deployment (`Mustang-Linux-Launcher-v2.0.1.zip`, ~525 KB)**
  - Flash the KernelSU / ReSukiSU / APatch / Magisk module, drop the rootfs archive into `/sdcard/Download/`, and tap **1-Click Deploy** inside the module's **WebUI** (choose 32 / 48 / 64 GB sparse `ext4`).
  - **Automatic OTA Adaptation (`sync-android-vendor.sh`)**: Extracts PowerVR & Bionic libraries directly from *your own phone's* `/vendor`, `/system`, and `/apex` whenever `ro.build.fingerprint` changes — **100% legal (zero proprietary blobs distributed)** and immune to Android OTA driver mismatches.
  - **Hot-Update Overlay (`apply-overlay.sh`)**: Future bugfixes and ICD upgrades ship inside the ~525 KB module zip and update your Debian image atomically on next entry — no multi-GB re-downloads.
- **Full Android 18 Stock GKI (`6.12.92`) Compatibility — No Custom Kernel Required**
  - **`libforce_out0.so`**: Backs DRM `PRIME_HANDLE_TO_FD` exports with `/dev/dma_heap/system-uncached`, fixing Android 18 `vs-drm` 6.12.92 `-ENOSYS` black screens.
  - **`libsysvipc_shim.so`**: Pure-userspace System V IPC (`sem*`/`shm*`) shim with automatic `SYS_semget` probing — runs Steam ARM64 (`libtier0_s.so`) and Xwayland `XShm` cleanly even when stock Android GKI omits `CONFIG_SYSVIPC`.
- **Upgraded PowerVR Vulkan 1.4 ICD (`libvulkan_mustang_pvr.so`)**
  - Verified on PowerVR DDK `26.1@7036548` (**Vulkan 1.4.344**, Conformance `1.4.5.0`).
  - **Cached `/dev/dma_heap/system` Async XShm WSI**: `vkcube --wsi xcb` jumped from **267.8 FPS → 501.9 FPS @ 1280×720 (+87%)** and **461.2 FPS @ 1600×900**.
  - **Built-in BC1–BC7 Software Decompression (`bcn_emu.c` + `bcdec.h`)**: Unlocks **DXVK (D3D8–D3D11)** and **vkd3d-proton (D3D12)** natively on PowerVR mobile GPUs.
- **Unified Adaptive Power, Thermal & Game Scheduler (`powerkeyd` v11 + `mustang-perf`)**
  - Single 5-state engine (`SLEEP` / `POWERSAVE` / `DESKTOP_IDLE` / `DESKTOP_BOOST` / `GAME`) with multi-signal Steam/emulator/hardware-GPU-busy detection and hysteresis.
  - Thermal-aware (`COOL` / `WARM` / `HOT` + `gpu0/vote_manager/thermal_max_freq`) and GPU-vs-CPU bottleneck aware: keeps `200c0780.dsufreq` in native `powersave` (`115 MHz` idle → `1516–2188 MHz` burst), resets `vote_manager/soft_min_freq` (`198 MHz` GPU idle), throttles background `steamwebhelper` to little cores (`cpu0-1`), protects `phoc` + `Xwayland` on mid cores (`cpu2-6`), and freezes active games on OLED sleep.
  - Instant manual profile switching via `mustang-perf [status|auto|game|balanced|powersave]`.
- **Polished Daily-Use Mobile Desktop**
  - Working Phosh Control Center **Restart / Power Off** buttons (`mustang-session-bridge.py`) + **226× faster clean teardown (`44s → 0.19s`)** fixing the black-screen reboot stall.
  - Native C Chinese Pinyin completer (`4.8–24 ms`), enlarged & raised mobile OSK (`phosh-osk-stub-tall` + `libmustang_osk_tune.so`: +36% taller keys, 110px raised bottom chin, zero `...` phrase truncation), and Wayland `text-input-v3` across Chromium / Electron / QtWebEngine.

---

## Verified & Compatible Versions

| Device | Android Version | Kernel Branch | Status | Notes |
| :--- | :--- | :--- | :--- | :--- |
| **Pixel 10 Pro XL (`mustang`)** | **Android 18 "Daifuku" Beta 1 (`DP21.261120.006`)** | **Stock GKI `6.12.92`** | **Verified** | Full daily-use & Steam/DXVK verified (`PowerVR 26.1@7036548`, Vulkan `1.4.344`) |
| **Pixel 10 Pro XL (`mustang`)** | **Android 17** | **Stock GKI `6.12.x`** | **Verified** | Verified prior to Android 18 upgrade |
| **Pixel 10 Pro XL (`mustang`)** | Other Android 16 / 17 (QPR2/QPR3 Beta) / 18 builds | **Other `6.12.x` GKI** (e.g. `6.12.81`) | **Theoretically Compatible** | Auto-adapted via `sync-android-vendor.sh`, `libforce_out0.so`, and `libsysvipc_shim.so` (untested — feedback welcome!) |
| Any device | Any | `6.6.x` or non-`6.12` | **Not Supported** | `6.6` belongs to older-generation hardware; non-`mustang` devices are blocked by `deploy-image.sh` |

> **Testing another `6.12.x` build?** Tap **Compatibility Check** inside the KernelSU WebUI (or run `/data/local/mustang-debian/deploy-image.sh --check`) and share the generated report (`ro.build.fingerprint`, `uname -r`, and node probe results) in GitHub Issues or the XDA thread!

---

## Quick Start (3 Steps on Device)

> **Requirements**: Rooted Google Pixel 10 Pro XL (`mustang`, KernelSU / ReSukiSU / APatch / Magisk) with at least 12 GB free on `/data`.

1. **Download**:
   - `Mustang-Linux-Launcher-v2.0.1.zip` (~525 KB) — from [GitHub Releases](../../releases)
   - Full Golden Master rootfs (`mustang-debian13-full.tar.gz`, **4.27 GiB single file, no splitting**):
     - **Global Direct (Hugging Face)**: https://huggingface.co/datasets/baisatya/mustang-linux-images/resolve/main/v2.0/mustang-debian13-full.tar.gz
     - **China Mirror (`hf-mirror`)**: https://hf-mirror.com/datasets/baisatya/mustang-linux-images/resolve/main/v2.0/mustang-debian13-full.tar.gz
     - **SHA-256**: `4bf9710f36608d5981dfc4bffbf418651b340ef245c1856a94d4de8a136693ac`
   - Place `mustang-debian13-full.tar.gz` into `/sdcard/Download/`.
2. **Flash Module**:
   - Install `Mustang-Linux-Launcher-v2.0.1.zip` in KernelSU / ReSukiSU / Magisk Manager and reboot once.
3. **1-Click Deploy & Launch**:
   - Open the module's **WebUI** → select virtual disk size (`32 / 48 / 64 GB` sparse ext4) → tap **Deploy**.
   - Once complete (~1–3 min), tap **Enter Debian 13**!

### PC 1-Command Alternative (USB ADB)
```bash
# Linux / macOS
./scripts/install.sh 48 /path/to/mustang-debian13-full.tar.gz

# Windows
scripts\install.bat 48 C:\path\to\mustang-debian13-full.tar.gz
```

---

## Repository Layout

- `icd/`: Custom PowerVR Vulkan 1.4 ICD wrapper (`vulkan_mustang_pvr.c`, `wayland_wsi.c`, `bcn_emu.c`, `bcdec.h`, `mustang_powervr.json`, `build.sh`).
- `shims/`: Native C shims & tools (`force_out0.c`, `sysvipc_shim.c`, `mustang_osk_tune.c`, `mustang-pinyin-completer.c`).
- `host-scripts/`: Android-side scripts (`enter-debian.sh`, `return-android.sh`, `return-watcher.sh`, `sync-android-vendor.sh`, `apply-overlay.sh`, `deploy-image.sh`).
- `debian-scripts/`: Debian daemons & launchers (`mustang-powerkeyd-chroot.py` v11, `mustang-perf`, `mustang-session-bridge.py`, `mustang-pinyind.py` v3, `steam-arm-phosh` v18, `chromium-gpu`, etc.).
- `ksu-module/`: Complete KernelSU/Magisk module source (`module.prop`, `customize.sh`, `action.sh`, `webroot/index.html`).
- `scripts/`: Release packaging (`build-release-bundle.sh`), sanitized Golden Master exporter (`pack-golden-image.sh`), and PC installers (`install.sh`, `install.bat`).
- `configs/` & `docs/`: Desktop configs, architecture doc, XDA & CoolApk release templates.

---

## Safety, Compliance & License

- **Zero Proprietary Blobs**: Neither this repository nor any release artifact includes Google, Android, or Imagination proprietary firmware or `/vendor` binaries. All vendor libraries are synced locally from your own device.
- **Returning to Android**: Use Control Center **Restart / Power Off**, the desktop **Return to Android** icon, or hold **Power + Volume Down for 3 seconds**. Never invoke raw kernel `reboot -f` while `debian-arm64.ext4` is mounted.
- Licensed under the **MIT License** — see [LICENSE](LICENSE) and [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
