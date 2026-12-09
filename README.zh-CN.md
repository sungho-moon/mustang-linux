# Mustang Linux — Google Pixel 10 Pro XL 原生 Debian 13 + PowerVR Vulkan 1.4 + Steam 游戏桌面

[English](README.md) | [简体中文](README.zh-CN.md) | [XDA 发布帖模板](docs/XDA_POST.md) | [底层技术架构](docs/ARCHITECTURE.md)

在 **Google Pixel 10 Pro XL（代号 `mustang`，Tensor G5，PowerVR D-Series DXT-48-1536 MC1）** 上无损运行完整的 **Debian 13 (Trixie) ARM64** 桌面（**Phoc/Phosh 120Hz**）与 **Steam ARM64 + Proton + DXVK + FEX-Emu** PC 游戏环境——**零刷机、零分区修改、对主安卓系统 CPU/GPU 与系统分区零永久影响**。

---

## 核心特性

- **100% 无损 Route 3 Chroot 架构**：
  - 全部运行在 `/data/local/mustang-debian/debian-arm64.ext4` 镜像中；重启或执行 `return-android.sh` 回到主安卓后，CPU/GPU 调度器、`lmkd` 和系统服务完全恢复出厂状态。
  - 进入 Debian 时自动清理 Android 后台用户态 App（`uid >= 10000`），保留全部硬件 HAL，可立刻腾出 **8 GB+ 可用物理内存**，避免内存/ZRAM 打满引发卡死。
- **定制 PowerVR Vulkan 1.4 ICD 封装层（`libvulkan_mustang_pvr.so`）**：
  - 通过 `libhybris` 将 Android Bionic 侧 `vulkan.powervr.so` 桥接到 Debian glibc。
  - **双栈 WSI 呈像（`wayland_wsi.c`）**：Wayland 走零拷贝 DMA-BUF + `sync_file` 异步同步；X11 采用独立后台异步 `XShm` 呈像线程（`vkcube --wsi xcb 1280x720` 实测从 **59 FPS 提升至 267.8 FPS**）。
  - **内置 BC1–BC7 软件解压层（`bcn_emu.c` + `bcdec.h`）**：解决 PowerVR 移动端 GPU 缺少硬件 BC 压缩纹理支持的问题，解锁 **DXVK（D3D8–D3D11）** 与 **vkd3d-proton（D3D12）**；包含 4KB Buffer 内存对齐修复、无锁解码、`VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT` 及 64 MB 空闲中转显存自动回收。
- **Steam ARM64 + Proton + DXVK + FEX-Emu 开箱即用（`steam-arm-phosh`）**：
  - 自动绕过 chroot 下 `SteamLinuxRuntime_4-arm64` 的 `CLONE_NEWUSER` 限制。
  - 内置针对 PowerVR 闭源驱动调优的 `DXVK_CONFIG`（关闭触发辅助命令缓冲显存泄漏的 `tilerMode`，关闭 `DescriptorBuffer`/`GPL`，设置 3 GB 显存预算 `maxMemoryBudget = 3072`）。
  - 内置 FEX-Emu 性能参数（`FEX_HALFBARRIERTSOENABLED=1`、`FEX_X87REDUCEDPRECISION=1`、`FEX_MULTIBLOCK=1`）。
  - 注册 10 档额外 `xrandr` 游戏分辨率（含 `1366x768`、`1152x648`、`960x540`、`854x480`、`800x450` 及 Pixel 10 Pro XL 原生 ~2.44:1 无黑边超宽屏 `1800x738`、`1600x656`、`1440x590`、`1200x492`、`960x394`），不强锁分辨率。
- **移动端桌面体验完善**：
  - 全屏宽底部小白条/顶部控制中心手势守护（`mustang-edge-gestured.py`，带面板状态防误触）。
  - 硬件亮度、音量、震动马达、AOC 音频/麦克风 FIFO 桥接、Wi-Fi/蜂窝路由与悬浮虚拟键盘。

## 目录结构

- `icd/`：定制 PowerVR Vulkan ICD 源码与编译脚本（`vulkan_mustang_pvr.c`、`wayland_wsi.c`、`bcn_emu.c`、`bcdec.h`、`mustang_powervr.json`、`build.sh`）。
- `host-scripts/`：Android 侧启动与安全退出脚本（部署到 `/data/local/mustang-debian/`）。
- `debian-scripts/`：Debian 侧桌面守护进程与 Steam 启动器（部署到 `/usr/local/bin/`）。
- `configs/`：Phoc、Zink、Openbox、PipeWire AOC、udev、Ananicy 参考配置。
- `docs/`：技术架构文档与 XDA Developers 发布帖模板。

## 快速部署（使用 Release 预编译包）

> **前置条件**：已 Root（KernelSU / ReSukiSU / Magisk）的 Google Pixel 10 Pro XL（`mustang`），并在 `/data/local/mustang-debian/debian-arm64.ext4` 准备好 Debian 13 ARM64 镜像且已从本机 `/vendor` 挂载驱动目录。

1. 从 **GitHub Releases** 下载 `mustang-linux-prebuilt-v1.0.tar.gz` 与 `SHA256SUMS.txt` 并校验：
   ```bash
   sha256sum -c SHA256SUMS.txt
   ```
2. 按目录部署到设备：
   - `host-scripts/*` → `/data/local/mustang-debian/`（`chmod 755`）
   - `prebuilt/libvulkan_mustang_pvr.so` → Debian 内 `/opt/mustang-android/hybris/icd/`（`chmod 755`）
   - `prebuilt/libhybris-common.so.1` → Debian 内 `/opt/mustang-android/hybris/lib/`
   - `prebuilt/q.so` → Debian 内 `/opt/mustang-android/hybris/lib/libhybris/linker/`
   - `icd/mustang_powervr.json` → Debian 内 `/usr/share/vulkan/icd.d/`
   - `debian-scripts/*` → Debian 内 `/usr/local/bin/`（`chmod 755`）
3. 在 Android root shell 中启动 Debian：
   ```bash
   su -c '/data/local/mustang-debian/enter-debian.sh &'
   ```
4. 在 Phosh 中启动 Steam Desktop；如需对个别老游戏回退 WineD3D Zink OpenGL，在 Steam 游戏启动选项中填写：
   ```text
   PROTON_USE_WINED3D=1 %command%
   ```

## 安全与免责声明

- **本仓库与预编译包不包含任何 Google / Android / Imagination 闭源固件或 vendor 二进制文件**。
- 切勿在 Linux chroot 内直接执行 `reboot`，请始终通过 `return-android.sh` 安全卸载 ext4 镜像后再重启回安卓。

## 开源协议

本项目采用 **MIT License**，详见 [LICENSE](LICENSE) 与 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。
