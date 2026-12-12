#!/system/bin/sh
# Automatically extract PowerVR GPU + Bionic runtime libraries from THIS device's own
# /vendor, /system, and /apex partitions into Debian's /opt/mustang-android/.
#
# - 100% legal: zero proprietary Google/Imagination blobs are distributed.
# - Auto-adapts across Android 16 / 17 / 18 Beta / future monthly OTAs by tracking
#   ro.build.fingerprint (skips in <5ms when already up to date).
set +e

MNT="${1:-/data/local/mustang-debian/mnt}"
FORCE=0
[ "$2" = "--force" ] && FORCE=1
[ "$1" = "--force" ] && { FORCE=1; MNT="/data/local/mustang-debian/mnt"; }

DST="$MNT/opt/mustang-android"
FP_FILE="$DST/.fingerprint"
CUR_FP="$(getprop ro.build.fingerprint 2>/dev/null || echo unknown)"

if [ "$FORCE" != "1" ] && [ -r "$FP_FILE" ] && [ "$(cat "$FP_FILE" 2>/dev/null)" = "$CUR_FP" ] && [ -f "$DST/vendor/lib64/hw/vulkan.powervr.so" ]; then
    exit 0
fi

echo "[mustang-vendor-sync] Syncing local Android GPU/Bionic libs for: $CUR_FP"

mkdir -p "$DST/apex/com.android.runtime/lib64/bionic" \
         "$DST/apex/com.android.runtime/bin" \
         "$DST/system/lib64" \
         "$DST/vendor/lib64/hw" \
         "$DST/vendor/lib64/egl" \
         "$DST/vendor/etc"

copy_if_exists() {
    [ -e "$1" ] && cp -fL "$1" "$2" 2>/dev/null || true
}

# 1. Android Runtime Bionic & linker64
for f in libc.so libdl.so libm.so libdl_android.so; do
    copy_if_exists "/apex/com.android.runtime/lib64/bionic/$f" "$DST/apex/com.android.runtime/lib64/bionic/$f"
done
copy_if_exists "/apex/com.android.runtime/bin/linker64" "$DST/apex/com.android.runtime/bin/linker64"
chmod 755 "$DST/apex/com.android.runtime/bin/linker64" 2>/dev/null || true

# 2. System graphics/NDK shim libraries
for f in libsync.so libnativeloader_lazy.so libnativewindow.so libgraphicsenv.so \
         libvulkan.so libnativebridge_lazy.so libapexsupport.so libbinder_ndk.so \
         liblog.so libSurfaceFlingerProp.so libvndksupport.so ld-android.so; do
    copy_if_exists "/system/lib64/$f" "$DST/system/lib64/$f"
done

# 3. Vendor PowerVR ICD, EGL, GLES, config, and dependencies (glob-safe for future OTA version bumps)
copy_if_exists "/vendor/etc/powervr.ini" "$DST/vendor/etc/powervr.ini"
for f in /vendor/lib64/hw/vulkan.powervr*.so; do
    [ -e "$f" ] && cp -fL "$f" "$DST/vendor/lib64/hw/" 2>/dev/null || true
done
for f in /vendor/lib64/egl/lib*powervr*.so; do
    [ -e "$f" ] && cp -fL "$f" "$DST/vendor/lib64/egl/" 2>/dev/null || true
done

for pat in \
    "libsrv_um.so" "libusc.so" "libufwriter.so" "libIMG*.so" "libPVR*.so" \
    "libcustomer_gralloc*.so" "aconfig_gpu*.so" "libaconfig_storage*.so" \
    "android.hardware.graphics.allocator*.so" "android.hardware.graphics.mapper*.so" \
    "android.hardware.graphics.common*.so" "android.hardware.common*.so" \
    "libgralloctypes.so" "libhardware.so" "libdmabufheap.so" "libion.so" "libdrm.so" \
    "libui.so" "libhidlbase.so" "libbinder.so" "libbase.so" "libcutils.so" "libutils.so" \
    "libc++.so" "libz.so" "liblzma.so" "libziparchive.so" "libunwindstack.so" "libutilscallstack.so"; do
    for f in /vendor/lib64/$pat; do
        [ -e "$f" ] && cp -fL "$f" "$DST/vendor/lib64/" 2>/dev/null || true
    done
done

# Fallback: copy any missing shared libs from /system/lib64 if moved in newer Android
for f in libbase.so libc++.so libcutils.so libutils.so libz.so liblzma.so libhidlbase.so libbinder.so libui.so libdmabufheap.so libhardware.so; do
    [ ! -e "$DST/vendor/lib64/$f" ] && [ -e "/system/lib64/$f" ] && cp -fL "/system/lib64/$f" "$DST/vendor/lib64/$f" 2>/dev/null || true
done

if [ -f "$DST/vendor/lib64/hw/vulkan.powervr.so" ]; then
    printf '%s\n' "$CUR_FP" > "$FP_FILE"
    chmod -R a+rX "$DST/apex" "$DST/system" "$DST/vendor" 2>/dev/null || true
    echo "[mustang-vendor-sync] OK (vulkan.powervr.so synced)"
    exit 0
else
    echo "[mustang-vendor-sync] WARNING: /vendor/lib64/hw/vulkan.powervr.so not found on this device!" >&2
    exit 1
fi
