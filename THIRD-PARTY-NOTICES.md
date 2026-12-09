# Third-Party Notices

This repository contains or interacts with the following third-party open-source components:

1. **bcdec.h (`icd/bcdec.h`)**
   - Author: Sergii "iOrange" Kudlai
   - License: Dual-licensed under MIT License or Public Domain (Unlicense)
   - Purpose: Zero-dependency software decompression for BC1–BC7 block-compressed textures inside `libvulkan_mustang_pvr.so`.

2. **libhybris** (build dependency, not vendored in this repository)
   - License: Apache-2.0
   - Purpose: Bridges Android Bionic `vulkan.powervr.so` into glibc Debian 13 ARM64 userspace.

3. **Steam ARM64 / Proton / DXVK / FEX-Emu / Mesa Zink / Phoc / Phosh** (runtime components installed inside Debian 13, not vendored here)
   - Respective open-source / Valve licenses apply.

4. **Proprietary Android Vendor Blobs**
   - **Not included** in this repository or its prebuilt releases. Users extract/bind-mount `/vendor` directly from their own Pixel 10 Pro XL device.
