#!/usr/bin/env bash
# Build Mustang Linux v2.0 flashable KernelSU/Magisk module zip & prebuilt tarball.
# Contains ZERO proprietary Android/Google/Imagination blobs.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VER="v2.0.1"
STAGE="$ROOT/prebuilt-stage"
MOD_SRC="$ROOT/ksu-module/mustang_debian_launcher"
OUT="$ROOT/release-artifacts"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$OUT"

# 1. Assemble Debian open-source overlay tree
OV="$WORK/overlay-tree"
mkdir -p \
    "$OV/usr/local/bin" \
    "$OV/usr/local/sbin" \
    "$OV/usr/local/lib" \
    "$OV/opt/mustang-android/hybris/icd" \
    "$OV/opt/mustang-android/hybris/lib/libhybris/linker" \
    "$OV/usr/share/vulkan/icd.d" \
    "$OV/usr/share/dbus-1/services" \
    "$OV/etc/chromium.d" \
    "$OV/etc/phosh" \
    "$OV/root/.config/gtk-3.0"

# Scripts
for f in \
    mustang-powerkeyd-chroot.py mustang-perf mustang-pinyind.py mustang-session-bridge.py \
    mustang-phoc-session.sh mustang-phosh-entry.sh steam-arm-phosh chromium-gpu \
    douyin-wayland spark-store-wayland mustang-brightnessd.py mustang-edge-gestured.py \
    mustang-haptics-bridge.py mustang-mm-bridge.py mustang-oled-blankd.py \
    mustang-volumed.sh mustang-wifi-autoconnect.sh mustang-cellular-route.sh \
    mustang-return-android steam-arm-electron-native.py steam-arm-osk-toggle.py; do
    if [ -f "$ROOT/debian-scripts/$f" ]; then
        cp -f "$ROOT/debian-scripts/$f" "$OV/usr/local/bin/$f"
        chmod 755 "$OV/usr/local/bin/$f"
    fi
done

cp -f "$ROOT/debian-scripts/mustang-poweroff" "$OV/usr/local/sbin/poweroff"
chmod 755 "$OV/usr/local/sbin/poweroff"

# Compiled open-source binaries & shims
cp -f "$STAGE/bin/mustang-pinyin-completer" "$OV/usr/local/bin/mustang-pinyin-completer"
cp -f "$STAGE/bin/phosh-osk-stub-tall" "$OV/usr/local/bin/phosh-osk-stub-tall"
chmod 755 "$OV/usr/local/bin/mustang-pinyin-completer" "$OV/usr/local/bin/phosh-osk-stub-tall"

cp -f "$STAGE/lib/libforce_out0.so" "$OV/usr/local/lib/libforce_out0.so"
cp -f "$STAGE/lib/libsysvipc_shim.so" "$OV/usr/local/lib/libsysvipc_shim.so"
cp -f "$STAGE/lib/libmustang_osk_tune.so" "$OV/usr/local/lib/libmustang_osk_tune.so"
chmod 755 "$OV/usr/local/lib/"*.so

cp -f "$STAGE/hybris/icd/libvulkan_mustang_pvr.so" "$OV/opt/mustang-android/hybris/icd/libvulkan_mustang_pvr.so"
cp -f "$STAGE/hybris/lib/libhybris-common.so.1" "$OV/opt/mustang-android/hybris/lib/libhybris-common.so.1"
cp -f "$STAGE/hybris/lib/libhybris/linker/q.so" "$OV/opt/mustang-android/hybris/lib/libhybris/linker/q.so"
chmod 755 "$OV/opt/mustang-android/hybris/icd/libvulkan_mustang_pvr.so"

# Configs
cp -f "$ROOT/icd/mustang_powervr.json" "$OV/usr/share/vulkan/icd.d/mustang_powervr.json"
cp -f "$ROOT/configs/org.gnome.SessionManager.service" "$OV/usr/share/dbus-1/services/org.gnome.SessionManager.service"
cp -f "$ROOT/configs/mustang-zink.env" "$OV/etc/mustang-zink.env"
cp -f "$ROOT/configs/mustang-no-keyring" "$OV/etc/chromium.d/mustang-no-keyring"
cp -f "$ROOT/configs/phoc.ini" "$OV/etc/phosh/phoc.ini"
cp -f "$ROOT/configs/gtk.css" "$OV/root/.config/gtk-3.0/gtk.css"

tar -czf "$WORK/overlay.tar.gz" --owner=0 --group=0 -C "$OV" .
printf '%s\n' "$VER" > "$WORK/overlay-version"

# 2. Build flashable KernelSU / ReSukiSU / APatch / Magisk module zip
MOD_WORK="$WORK/mod"
mkdir -p "$MOD_WORK/scripts" "$MOD_WORK/overlay" "$MOD_WORK/webroot"
cp -f "$MOD_SRC/module.prop" "$MOD_WORK/module.prop"
cp -f "$MOD_SRC/customize.sh" "$MOD_WORK/customize.sh"
cp -f "$MOD_SRC/action.sh" "$MOD_WORK/action.sh"
cp -f "$MOD_SRC/webroot/index.html" "$MOD_WORK/webroot/index.html"
cp -f "$ROOT/host-scripts/"*.sh "$MOD_WORK/scripts/"
cp -f "$WORK/overlay.tar.gz" "$MOD_WORK/overlay/overlay.tar.gz"
cp -f "$WORK/overlay-version" "$MOD_WORK/overlay/overlay-version"
chmod 755 "$MOD_WORK/action.sh" "$MOD_WORK/customize.sh" "$MOD_WORK/scripts/"*.sh

ZIP_OUT="$OUT/Mustang-Linux-Launcher-${VER}.zip"
rm -f "$ZIP_OUT" "$OUT/Mustang-Linux-Launcher-v2.0.zip"
(cd "$MOD_WORK" && python3 -c "
import os, zipfile
with zipfile.ZipFile('$ZIP_OUT', 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    for root, dirs, files in os.walk('.'):
        dirs.sort()
        for fn in sorted(files):
            p = os.path.join(root, fn)
            arc = p[2:] if p.startswith('./') else p
            zi = zipfile.ZipInfo(arc)
            st = os.stat(p)
            zi.external_attr = (st.st_mode & 0xFFFF) << 16
            zi.compress_type = zipfile.ZIP_DEFLATED
            with open(p, 'rb') as f:
                zf.writestr(zi, f.read())
")

# 3. Build standalone prebuilt tarball (for manual/advanced installs)
PB_WORK="$WORK/prebuilt-pkg"
mkdir -p "$PB_WORK/host-scripts" "$PB_WORK/overlay"
cp -f "$ROOT/host-scripts/"*.sh "$PB_WORK/host-scripts/"
cp -f "$WORK/overlay.tar.gz" "$PB_WORK/overlay/overlay.tar.gz"
cp -f "$WORK/overlay-version" "$PB_WORK/overlay/overlay-version"
cp -f "$ROOT/LICENSE" "$ROOT/THIRD-PARTY-NOTICES.md" "$PB_WORK/"

PB_OUT="$OUT/mustang-linux-prebuilt-${VER}.tar.gz"
rm -f "$PB_OUT" "$OUT/mustang-linux-prebuilt-v1.0.tar.gz" "$OUT/mustang-linux-prebuilt-v2.0.tar.gz"
tar -czf "$PB_OUT" --owner=0 --group=0 -C "$PB_WORK" .

# 4. Generate SHA256SUMS.txt
(cd "$OUT" && sha256sum "Mustang-Linux-Launcher-${VER}.zip" "mustang-linux-prebuilt-${VER}.tar.gz" > SHA256SUMS.txt)

echo "=== Built Release Artifacts ==="
ls -lh "$OUT"
cat "$OUT/SHA256SUMS.txt"
