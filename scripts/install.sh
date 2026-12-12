#!/usr/bin/env bash
# Mustang Linux v2.0 — 1-Command PC Installer (Linux / macOS) via USB ADB
# Usage: ./install.sh [SIZE_GB] [ARCHIVE_PATH]
set -euo pipefail

SIZE_GB="${1:-32}"
ARCHIVE="${2:-}"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
MOD_ZIP="$ROOT/release-artifacts/Mustang-Linux-Launcher-v2.0.zip"

echo "=== Mustang Linux v2.0 PC Installer ==="
adb get-state >/dev/null || { echo "ERROR: Connect Pixel 10 Pro XL with USB Debugging enabled."; exit 1; }
DEV=$(adb shell getprop ro.product.device | tr -d '\r\n')
echo "Connected device: $DEV (Android SDK $(adb shell getprop ro.build.version.sdk | tr -d '\r\n'))"

if [ -f "$MOD_ZIP" ]; then
    echo "[1/3] Pushing & installing KernelSU/Magisk module..."
    adb push "$MOD_ZIP" /sdcard/Download/Mustang-Linux-Launcher-v2.0.zip
    adb shell "su -c 'if command -v ksud >/dev/null 2>&1; then ksud module install /sdcard/Download/Mustang-Linux-Launcher-v2.0.zip; else echo \"Please flash /sdcard/Download/Mustang-Linux-Launcher-v2.0.zip in your Root Manager\"; fi'"
fi

if [ -n "$ARCHIVE" ] && [ -f "$ARCHIVE" ]; then
    BASE_NAME="$(basename "$ARCHIVE")"
    echo "[2/3] Pushing image archive ($BASE_NAME) to /sdcard/Download/..."
    adb push "$ARCHIVE" "/sdcard/Download/$BASE_NAME"
    echo "[3/3] Deploying ${SIZE_GB} GB sparse ext4 image + syncing device GPU drivers..."
    adb shell "su -c '/data/local/mustang-debian/deploy-image.sh $SIZE_GB /sdcard/Download/$BASE_NAME'"
    adb shell "su -c 'cat /data/local/mustang-debian/deploy.log'"
else
    echo "[2/3] No image archive passed. Usage to push+deploy image in one command:"
    echo "      ./scripts/install.sh 32 /path/to/mustang-debian13-full.tar.gz"
fi
echo "=== Done! Open KernelSU WebUI or run: adb shell \"su -c '/data/local/mustang-debian/enter-debian.sh &'\" ==="
