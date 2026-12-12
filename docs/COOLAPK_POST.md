# 酷安发布帖模板（可直接复制配图发布）

> **建议话题**：`#Pixel10ProXL#` `#Linux#` `#Debian#` `#玩机教程#` `#Steam#`  
> **建议标题**：【开源发布】Pixel 10 Pro XL 一键跑原生 Debian 13（120Hz 桌面 + PowerVR Vulkan 1.4 硬件加速 + Steam/DXVK PC 游戏）——零刷机、免重编内核、支持 Android 18！

---

### 正文内容

折腾了很久的 **Mustang Linux v2.0** 终于打磨到可以日常使用的状态，今天正式开源并放出「开箱即用一键部署包」！

一句话总结：**不用刷内核、不用改分区、不影响主安卓系统，在 Google Pixel 10 Pro XL（Tensor G5 / PowerVR DXT-48-1536）上通过一个 525 KB 的 Root 模块 + 预制镜像，3 分钟一键进入原生 120Hz Debian 13 桌面并直接开玩 Steam PC 游戏！**

---

#### 一、核心亮点（全是实测落地，非概念机）
1. **100% 无损零刷机 + 支持 Android 17 / Android 18 官方 GKI 内核**
   - 纯 Route 3 内存接力架构，所有 Linux 文件都在独立稀疏 `ext4` 镜像里，重启回安卓瞬间恢复出厂状态。
   - **免重编内核通吃 Android 18（内核 6.12.92）**：自研 `libforce_out0.so` 解决 `vs-drm` 6.12.92 黑屏，自研 `libsysvipc_shim.so` 纯用户态模拟 SysV IPC 解决官方 GKI 没开 `CONFIG_SYSVIPC` 导致 Steam 崩溃的问题。
   - **OTA 升级免维护**：每次启动自动检测系统指纹，从你**自己手机的 `/vendor`** 提取 PowerVR 驱动（零闭源分发，升级安卓月度更新也不会黑屏）。
2. **自研 PowerVR Vulkan 1.4 硬件加速封装层（`libvulkan_mustang_pvr.so`）**
   - 完整驱动 PowerVR DDK `26.1@7036548`（**Vulkan 1.4.344**），Phosh 桌面丝滑 120Hz。
   - **缓存型异步 XShm 呈像**：`vkcube --wsi xcb` 实测 **720p `501.9 FPS` / 900p `461.2 FPS`**（较初版暴涨 +87%）。
   - **内置 BC1–BC7 软件纹理实时解压**：解决移动端 PowerVR 缺少 PC 硬件 BC 压缩纹理的问题，原生跑通 **DXVK（DX8–DX11）** 与 **vkd3d-proton（DX12）**，实测已能稳定进 UE 5.8 3D 游戏！
3. **统一自适应温控与游戏调度引擎（v11）**
   - 自动识别 Steam 游戏、模拟器及高负载 3D 应用（带防抖），支持终端 `mustang-perf [auto|game|balanced|powersave]` 毫秒切档。
   - 待机彻底释放 DSU（`115 MHz`）与 GPU（`198 MHz`）频点，息屏自动冻结桌面与游戏省电；游戏时按电池/SoC 温度和 GPU 瓶颈动态分配热预算，后台压制 `steamwebhelper` 到小核，把性能与散热全部让给游戏。
4. **真正能日常用的移动桌面细节**
   - 底部手势条防误触、控制中心重启/关机按钮可用、退出回安卓仅需 **`0.19 秒`**（彻底修复假黑砖）；
   - 高速原生 C 拼音输入法（延迟 `5–24 ms`，过滤生僻字、多字长句不省略 `...`），键盘按键放大 **+36%** 并抬高下巴防误触，Chromium 浏览器全量启用 Wayland `text-input-v3`；
   - 扬声器/麦克风、震动马达、亮度、音量键、Wi-Fi/蜂窝网络均已打通。

---

#### 二、已验证与兼容版本说明
- **已实测通过**：Pixel 10 Pro XL（`mustang`）上的 **Android 18 Beta 1（`DP21.261120.006`，官方 GKI 内核 `6.12.92`）** 与 **Android 17（`6.12.x`）**；
- **理论适配**：Pixel 10 Pro XL 上其他 **`6.12.x` 内核**系统（例如 Android 17 QPR2 / QPR3 Beta、`6.12.81` 等），本机驱动与兼容层均在部署时自动适配（欢迎在 WebUI 点「设备与内核兼容性检测」后贴出结果反馈！）；
- **不支持**：`6.6` 内核（上一代机型内核）及非 Pixel 10 Pro XL 机型（部署脚本会自动拦截保护）。

---

#### 三、手机端 3 步开箱即用（全程不用电脑）
> **要求**：已 Root（KernelSU / ReSukiSU / APatch / Magisk）的 Google Pixel 10 Pro XL（`mustang`），剩余存储 ≥ 12 GB。

1. 下载 `Mustang-Linux-Launcher-v2.0.1.zip`（约 525 KB）和完整镜像包 `mustang-debian13-full.tar.gz`，把镜像包放进手机 `Download` 文件夹；
2. 在 KernelSU / ReSukiSU / Magisk 刷入 `Mustang-Linux-Launcher-v2.0.1.zip` 并重启一次；
3. 打开该模块的 **WebUI** → 先点 **「设备与内核兼容性检测」** → 选容量（日常 32G / 游戏 48G）→ 点 **「一键部署」**（约 1–3 分钟）→ 完成后点 **「一键进入 Debian 13」** 即可！

*(以后发新版本修复，覆盖刷入几百 KB 的模块包就会自动热更新，不用重下镜像！)*

---

#### 四、返回安卓 & 救场方式
- 正常返回：下拉控制中心点 **重启 / 关机**，或点桌面「返回 Android」图标；
- 紧急返回：任何时候同时长按 **电源键 + 音量下键 3 秒** 即可安全卸载镜像并重启回安卓。

---

#### 五、开源地址与单文件直链下载（免分卷、免登录）
- **GitHub Releases（最新 `v2.0.1` 一键模块与说明）**：https://github.com/sungho-moon/mustang-linux/releases/tag/v2.0.1
- **Full 完整镜像国内高速直链（4.27 GiB，`hf-mirror`）**：
  https://hf-mirror.com/datasets/baisatya/mustang-linux-images/resolve/main/v2.0/mustang-debian13-full.tar.gz
- **Full 完整镜像全球直链（Hugging Face）**：
  https://huggingface.co/datasets/baisatya/mustang-linux-images/resolve/main/v2.0/mustang-debian13-full.tar.gz
- **镜像 SHA-256 校验**：`4bf9710f36608d5981dfc4bffbf418651b340ef245c1856a94d4de8a136693ac`
- **GitHub 源码仓库（MIT 开源）**：https://github.com/sungho-moon/mustang-linux

*(配图建议：1. Phosh 120Hz 中文桌面 + 放大后的拼音键盘输入长句截图；2. KernelSU WebUI 一键部署界面截图；3. `vulkaninfo` PowerVR 1.4.344 + `vkcube` 501 FPS 截图；4. Steam 桌面 + 3D 游戏实机运行截图)*
