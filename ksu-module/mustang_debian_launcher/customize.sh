#!/system/bin/sh
# KernelSU / ReSukiSU / APatch / Magisk module installer for Mustang Linux v2.0
ui_print "=========================================="
ui_print "  Mustang Linux v2.0 — Pixel 10 Pro XL"
ui_print "  Debian 13 + Phosh 120Hz + Vulkan 1.4"
ui_print "=========================================="

DEV="$(getprop ro.product.device 2>/dev/null || echo unknown)"
ui_print "- Device: $DEV (Android SDK $(getprop ro.build.version.sdk 2>/dev/null), Kernel $(uname -r))"
if [ "$DEV" != "mustang" ]; then
    ui_print "! WARNING: This module targets Google Pixel 10 Pro XL (mustang)."
fi

BASE=/data/local/mustang-debian
mkdir -p "$BASE"

ui_print "- Installing host scripts to $BASE ..."
for f in enter-debian.sh return-android.sh return-watcher.sh sync-android-vendor.sh apply-overlay.sh deploy-image.sh; do
    if [ -f "$MODPATH/scripts/$f" ]; then
        cp -f "$MODPATH/scripts/$f" "$BASE/$f"
        chmod 755 "$BASE/$f"
    fi
done

if [ -f "$MODPATH/overlay/overlay.tar.gz" ]; then
    ui_print "- Installing v2.0 open-source overlay bundle (hot-updates Debian on next boot)..."
    cp -f "$MODPATH/overlay/overlay.tar.gz" "$BASE/overlay.tar.gz"
    cp -f "$MODPATH/overlay/overlay-version" "$BASE/overlay-version"
    chmod 644 "$BASE/overlay.tar.gz" "$BASE/overlay-version"
fi

chmod 755 "$MODPATH/action.sh"

if [ -f "$BASE/debian-arm64.ext4" ]; then
    ui_print "- Existing debian-arm64.ext4 detected! Overlay & GPU driver sync will apply automatically on next entry."
else
    ui_print "- Next step: place mustang-debian13-full.tar.gz into /sdcard/Download/"
    ui_print "  then open this module's WebUI (or tap Action) for 1-click deployment!"
fi
ui_print "- Done! Zero system partitions modified."
