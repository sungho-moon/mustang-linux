# Mustang Linux v2.0 — Google Pixel 10 Pro XL 原生 Debian 13 + PowerVR Vulkan 1.4 + Steam 开箱即用桌面

[English](README.md) | [简体中文](README.zh-CN.md) | [XDA 发布帖](docs/XDA_POST.md) | [酷安发布帖](docs/COOLAPK_POST.md) | [底层架构](docs/ARCHITECTURE.md)

在 **Google Pixel 10 Pro XL（代号 `mustang`，Tensor G5，PowerVR D-Series DXT-48-1536 MC1）** 上无损运行完整的 **Debian 13 (Trixie) ARM64** 120Hz 桌面（**Phoc/Phosh**）与 **Steam ARM64 + Proton + DXVK + FEX-Emu** PC 游戏环境——**零刷机、零重编内核、零分区修改、对主安卓零永久影响，已实测完美适配 Android 17 与 Android 18 "Daifuku" Beta 1（官方 GKI 内核 6.12.92）**。

---

## 实机展示（Google Pixel 10 Pro XL）

| Debian 13 (Trixie) 系统信息 | Phosh 120Hz 桌面应用抽屉 | Phosh 控制中心（蜂窝/Wi-Fi/亮度/音量/电源） |
| :---: | :---: | :---: |
| <img src="docs/screenshots/01-debian13-system-info.jpg" width="260" alt="Debian 13 系统信息" /> | <img src="docs/screenshots/02-phosh-desktop-apps.jpg" width="260" alt="Phosh 120Hz 桌面" /> | <img src="docs/screenshots/03-phosh-control-center.jpg" width="260" alt="Phosh 控制中心" /> |

<p align="center">
  <img src="docs/screenshots/04-steam-arm64-landscape.jpg" width="760" alt="Steam ARM64 + FEX + Proton 实机运行" /><br/>
  <em>横屏原生运行 Steam ARM64 + Steam Linux Runtime 4.0 + FEX-Emu + Proton</em>
</p>

---

## v2.0 核心特性

- **真正开箱即用：3 步手机端一键部署（`Mustang-Linux-Launcher-v2.0.1.zip`，约 525 KB）**
  - 刷入 KernelSU / ReSukiSU / APatch / Magisk 模块，将镜像包放入 `/sdcard/Download/`，在模块 **WebUI** 中选好容量（`32 / 48 / 64 GB` 稀疏镜像）点 **「一键部署」** 即可完成初始化并秒进桌面。
  - **OTA 自动适配本机 GPU 驱动（`sync-android-vendor.sh`）**：按 `ro.build.fingerprint` 自动从用户**自己手机的 `/vendor`、`/system`、`/apex`** 提取 PowerVR 驱动与 Bionic 运行库——**100% 合规零闭源分发**，系统月度更新或大版本 OTA 升级后不再黑屏。
  - **525 KB 增量热更新（`apply-overlay.sh`）**：后续所有自研驱动与脚本更新随模块包下发，下次进入 Debian 自动原子更新，无需重复下载数 GB 镜像。
- **零重编内核通吃 Android 18 官方 GKI（6.12.92）**
  - **`libforce_out0.so`**：使用 `/dev/dma_heap/system-uncached` 接管 DRM PRIME 导出，彻底修复 Android 18 `vs-drm` 6.12.92 缺少 `get_sg_table` 导致的 `-ENOSYS` 黑屏。
  - **`libsysvipc_shim.so`**：纯用户态 System V IPC（`sem*` / `shm*`）兼容层，自动探测内核是否支持 `CONFIG_SYSVIPC`，无需刷第三方内核即可原生运行 Steam ARM64 与 Xwayland `XShm`。
- **定制 PowerVR Vulkan 1.4 ICD（`libvulkan_mustang_pvr.so`）**
  - 实测支持 PowerVR DDK `26.1@7036548`（**Vulkan 1.4.344**，Conformance `1.4.5.0`）。
  - **缓存型 DMA-BUF 异步 XShm WSI**：`vkcube --wsi xcb` 实测从 v1.0 的 `267.8 FPS` 暴涨至 **1280×720 `501.9 FPS`（+87%）**、**1600×900 `461.2 FPS`**。
  - **内置 BC1–BC7 软件纹理实时解压（`bcn_emu.c` + `bcdec.h`）**：补齐 PowerVR 硬件缺失的 PC 压缩纹理格式，原生解锁 **DXVK（D3D8–D3D11）** 与 **vkd3d-proton（D3D12）**。
- **统一自适应调频、温控与游戏调度引擎（`powerkeyd` v11 + `mustang-perf`）**
  - 合并为单一 5 状态机（`SLEEP` / `POWERSAVE` / `DESKTOP_IDLE` / `DESKTOP_BOOST` / `GAME`），支持 Steam `SteamAppId` + 模拟器 + 硬件 GPU 活跃占比多信号防抖判定。
  - 温控三级平滑过渡（`COOL`/`WARM`/`HOT` + 监测 `gpu0/vote_manager/thermal_max_freq`）与 GPU/CPU 瓶颈感知：保持 DSU 原生 `powersave` 动态升降（待机 `115 MHz` → 大核爆发 `1516–2188 MHz`），复位 `vote_manager/soft_min_freq`（GPU 待机 `198 MHz`），游戏时压制后台 `steamwebhelper` 到小核、保护 `phoc`/`Xwayland` 在中核，息屏连同游戏一并冻结。
  - 支持终端命令 `mustang-perf [status|auto|game|balanced|powersave]` 毫秒级切档。
- **完善日常体验**
  - **控制中心重启/关机可用 + 退出提速 226 倍**：内置 `org.gnome.SessionManager` 桥接（`mustang-session-bridge.py`），并将安全卸载退出耗时从 `44s` 压至 `0.19s`，彻底修复重启假黑砖。
  - **高速中文拼音输入法与放大抬高触控键盘**：原生 C 客户端延迟仅 **`4.8–24 ms`**、过滤生僻字噪声、修复多字词 `...` 省略截断、按键放大 **+36%** 并抬离底部圆角 `110` 物理像素，全面开启 Chromium / Electron / QtWebEngine 的 Wayland `text-input-v3`。

---

## 已验证与兼容版本说明

| 机型 | Android 系统版本 | 内核分支 | 状态 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| **Pixel 10 Pro XL (`mustang`)** | **Android 18 "Daifuku" Beta 1 (`DP21.261120.006`)** | **官方 GKI `6.12.92`** | **已实测验证** | 桌面、PowerVR Vulkan `1.4.344`、Steam/DXVK 与日常调度全流程通过 |
| **Pixel 10 Pro XL (`mustang`)** | **Android 17** | **官方 GKI `6.12.x`** | **已实测验证** | 升级 Android 18 前已完整验证 |
| **Pixel 10 Pro XL (`mustang`)** | 其他 Android 16 / 17（如 QPR2 / QPR3 Beta）/ 18 系统 | **其他 `6.12.x` 内核**（如 `6.12.81`） | **理论适配** | 通过 `sync-android-vendor.sh` 自动提取本机驱动 + `libforce_out0`/`libsysvipc_shim` 自适应，未逐一实测，欢迎反馈 |
| 其他机型 / 旧内核 | 任意 | `6.6.x` 或非 `6.12` 内核 | **不支持** | `6.6` 属于上一代硬件内核；非 `mustang` 机型会被 `deploy-image.sh` 自动拦截 |

> **如何反馈你的系统版本？** 刷入模块后可在 WebUI 点击 **「设备与内核兼容性检测」**（或执行 `/data/local/mustang-debian/deploy-image.sh --check`），直接复制生成的报告（含 `ro.build.fingerprint`、`uname -r` 与关键 sysfs/dma_heap 节点探测结果）发到 GitHub Issue 或 XDA 帖子，帮助持续完善兼容表！

---

## 3 步快速部署（全程手机端）

> **前置条件**：已 Root（KernelSU / ReSukiSU / APatch / Magisk）的 Google Pixel 10 Pro XL（`mustang`），`/data` 至少剩余 12 GB 空间。

1. **下载文件**：
   - `Mustang-Linux-Launcher-v2.0.1.zip`（约 525 KB）：从 [GitHub Releases](../../releases) 下载；
   - Full 开箱即用完整镜像 `mustang-debian13-full.tar.gz`（**4.27 GiB 单文件直下、免分卷、免登录**）：
     - **全球直链（Hugging Face）**：https://huggingface.co/datasets/baisatya/mustang-linux-images/resolve/main/v2.0/mustang-debian13-full.tar.gz
     - **国内高速直链（hf-mirror）**：https://hf-mirror.com/datasets/baisatya/mustang-linux-images/resolve/main/v2.0/mustang-debian13-full.tar.gz
     - **SHA-256**：`4bf9710f36608d5981dfc4bffbf418651b340ef245c1856a94d4de8a136693ac`
   - 将 `mustang-debian13-full.tar.gz` 放入手机 `/sdcard/Download/`。
2. **刷入模块**：
   - 在 KernelSU / ReSukiSU / Magisk 中刷入 `Mustang-Linux-Launcher-v2.0.1.zip` 并重启一次。
3. **WebUI 一键部署并进入**：
   - 打开模块的 **WebUI** → 选择虚拟磁盘容量（推荐日常 `32 GB`、Steam 游戏 `48 GB`）→ 点击 **「一键部署 / 解压镜像」**；
   - 等待 1–3 分钟部署完成，点击 **「一键进入 Debian 13」** 即可体验！

### 电脑端一条命令部署（USB ADB）
```bash
# Linux / macOS
./scripts/install.sh 48 /path/to/mustang-debian13-full.tar.gz

# Windows
scripts\install.bat 48 C:\path\to\mustang-debian13-full.tar.gz
```

---

## 目录结构

- `icd/`：PowerVR Vulkan 1.4 ICD 封装源码与编译脚本。
- `shims/`：原生 C 底层兼容层（`force_out0.c`、`sysvipc_shim.c`、`mustang_osk_tune.c`、`mustang-pinyin-completer.c`）。
- `host-scripts/`：Android 侧启动、安全卸载、本机驱动提取、热更新与一键部署脚本。
- `debian-scripts/`：Debian 侧统一调频调度引擎（`powerkeyd` v11）、`mustang-perf`、会话桥接、拼音服务、Steam v18 启动器等。
- `ksu-module/`：KernelSU / Magisk 一键安装与启动模块完整源码（含 WebUI）。
- `scripts/`：发布包构建脚本（`build-release-bundle.sh`）、只读流式脱敏母版导出脚本（`pack-golden-image.sh`）及 PC 安装脚本。

---

## 安全、合规与开源协议

- **零闭源分发**：本仓库与所有预编译包均不包含任何 Google / Android / Imagination 闭源固件或 `/vendor` 二进制文件，全部由 `sync-android-vendor.sh` 在用户设备本地提取。
- **返回安卓方式**：点击控制中心重启/关机、桌面「返回 Android」图标，或长按 **电源键 + 音量下 3 秒**（切勿强制断电或绕过安全卸载脚本直接硬重启）。
- 本项目采用 **MIT License**，详见 [LICENSE](LICENSE) 与 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。
