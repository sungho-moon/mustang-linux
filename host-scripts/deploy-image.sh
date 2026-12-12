#!/system/bin/sh
# One-click on-device deployer for Mustang Linux Debian 13 ext4 image.
# Usage: deploy-image.sh [--check] | [SIZE_GB] [ARCHIVE_PATH]
#   --check      : Run device/kernel/sysfs compatibility check only (no writes to image)
#   SIZE_GB      : Target sparse ext4 size in GB (default: 32; supports 24..128)
#   ARCHIVE_PATH : Optional path; auto-detects /sdcard/Download/mustang-debian13-*
set +e

BASE=/data/local/mustang-debian
MNT="$BASE/mnt"
IMG="$BASE/debian-arm64.ext4"
LOG="$BASE/deploy.log"
LOCK="$BASE/deploy.lock"
REPORT="$BASE/compat-report.txt"

mkdir -p "$BASE"

run_compat_check() {
    DEV="$(getprop ro.product.device 2>/dev/null || echo unknown)"
    MODEL="$(getprop ro.product.model 2>/dev/null || echo unknown)"
    REL="$(getprop ro.build.version.release 2>/dev/null || echo unknown)"
    SDK="$(getprop ro.build.version.sdk 2>/dev/null || echo unknown)"
    BUILD_ID="$(getprop ro.build.id 2>/dev/null || echo unknown)"
    FP="$(getprop ro.build.fingerprint 2>/dev/null || echo unknown)"
    KVER="$(uname -r 2>/dev/null || echo unknown)"

    COMPAT_RC=0
    echo "=== Mustang Linux v2.0.1 Compatibility Report ==="
    echo "Device      : $DEV ($MODEL)"
    echo "Android     : $REL (SDK $SDK, Build $BUILD_ID)"
    echo "Fingerprint : $FP"
    echo "Kernel      : $KVER"

    if [ "$DEV" != "mustang" ]; then
        echo "Device Check: FAIL — Mustang Linux requires Google Pixel 10 Pro XL (mustang / Tensor G5 / PowerVR DXT-48-1536)."
        if [ "${ALLOW_UNSUPPORTED_DEVICE:-0}" != "1" ]; then
            echo "ERROR: Aborting on unsupported device '$DEV' (set ALLOW_UNSUPPORTED_DEVICE=1 only for developer testing)."
            COMPAT_RC=12
        else
            echo "WARNING: ALLOW_UNSUPPORTED_DEVICE=1 set; bypassing device block!"
        fi
    else
        echo "Device Check: PASS (mustang)"
    fi

    case "$KVER" in
        6.12.92*)
            if [ "$SDK" = "37" ] || echo "$BUILD_ID" | grep -q "^DP21"; then
                echo "Kernel Check: VERIFIED — Android 18 Beta 1 (DP21) Stock GKI 6.12.92"
            else
                echo "Kernel Check: THEORETICALLY COMPATIBLE — 6.12.92 GKI branch"
            fi
            ;;
        6.12.*)
            echo "Kernel Check: THEORETICALLY COMPATIBLE — 6.12.x GKI branch (auto-adapted via sync-android-vendor.sh & shims; please share this report on XDA/GitHub!)"
            ;;
        6.6.*)
            echo "Kernel Check: WARNING — 6.6.x kernel detected (older generation kernel; NOT supported on Pixel 10 Pro XL)."
            ;;
        *)
            echo "Kernel Check: WARNING — Untested non-6.12 kernel ($KVER). Proceed at your own risk!"
            ;;
    esac

    check_node() {
        _label="$1"; _path="$2"; _req="$3"
        if [ -e "$_path" ]; then
            echo "  [OK]   $_label ($_path)"
        elif [ "$_req" = "fatal" ]; then
            echo "  [FAIL] $_label ($_path MISSING — required)"
            COMPAT_RC=13
        else
            echo "  [WARN] $_label ($_path missing — non-fatal, may limit feature)"
        fi
    }

    echo "Hardware & Kernel Node Probes:"
    check_node "PowerVR Vulkan Driver" "/vendor/lib64/hw/vulkan.powervr.so" "fatal"
    check_node "DMA-Heap (cached)"     "/dev/dma_heap/system" "fatal"
    check_node "DMA-Heap (uncached)"   "/dev/dma_heap/system-uncached" "warn"
    check_node "DRM Display Card"      "/dev/dri/card0" "warn"
    check_node "DSU Devfreq"           "/sys/class/devfreq/200c0780.dsufreq" "warn"
    check_node "GPU Devfreq"           "/sys/class/devfreq/34f00000.gpu0" "warn"
    check_node "GPU Thermal Vote"      "/sys/class/devfreq/34f00000.gpu0/vote_manager/thermal_max_freq" "warn"
    echo "================================================="
    return "$COMPAT_RC"
}

if [ "${1:-}" = "--check" ]; then
    run_compat_check | tee "$REPORT"
    # Retrieve exit code cleanly in POSIX /system/bin/sh (no pipefail)
    run_compat_check >/dev/null 2>&1
    exit $?
fi

SIZE_GB="${1:-32}"
CUSTOM_SRC="${2:-}"

if [ -f "$LOCK" ]; then
    OLD_PID=$(cat "$LOCK" 2>/dev/null)
    if [ -n "$OLD_PID" ] && kill -0 "$OLD_PID" 2>/dev/null; then
        echo "Deploy already running (pid=$OLD_PID)"
        exit 1
    fi
fi
echo "$$" > "$LOCK"
trap 'rm -f "$LOCK"' EXIT

exec > "$LOG" 2>&1
echo "=== Mustang Linux Deploy Start $(date) ==="

echo "[1/6] Running pre-deployment compatibility check..."
run_compat_check > "$REPORT" 2>&1
CHECK_RC=$?
cat "$REPORT"
if [ "$CHECK_RC" -ne 0 ]; then
    echo "ERROR: Compatibility check failed (rc=$CHECK_RC). Existing image untouched."
    exit "$CHECK_RC"
fi

case "$SIZE_GB" in
    ''|*[!0-9]*) SIZE_GB=32 ;;
esac
[ "$SIZE_GB" -lt 20 ] && SIZE_GB=20
[ "$SIZE_GB" -gt 128 ] && SIZE_GB=128

# Auto-discover archive in /sdcard/Download if not explicitly provided
SRC=""
MODE=""
if [ -n "$CUSTOM_SRC" ] && [ -e "$CUSTOM_SRC" ]; then
    SRC="$CUSTOM_SRC"
else
    for cand in \
        /sdcard/Download/mustang-debian13-full.tar.gz.part00 \
        /sdcard/Download/mustang-debian13-full.tar.gz \
        /sdcard/Download/mustang-debian13-base.tar.gz.part00 \
        /sdcard/Download/mustang-debian13-base.tar.gz \
        /sdcard/Download/mustang-debian13-*.tar.gz.part00 \
        /sdcard/Download/mustang-debian13-*.tar.gz \
        /sdcard/Download/mustang-debian13-*.ext4.gz \
        /sdcard/Download/debian-arm64.ext4; do
        if [ -f "$cand" ]; then
            SRC="$cand"
            break
        fi
    done
fi

if [ -z "$SRC" ]; then
    echo "ERROR: No Mustang Linux image found in /sdcard/Download/"
    echo "Please download mustang-debian13-full.tar.gz (or .part00+.part01) into /sdcard/Download/ first."
    exit 2
fi

case "$SRC" in
    *.tar.gz.part00) MODE="tar_gz_split" ;;
    *.tar.gz|*.tgz)  MODE="tar_gz" ;;
    *.ext4.gz)       MODE="ext4_gz" ;;
    *.ext4)          MODE="raw_ext4" ;;
    *)
        echo "ERROR: Unsupported archive format: $SRC"
        exit 3
        ;;
esac
echo "[2/6] Found package: $SRC (mode=$MODE, target=${SIZE_GB}G sparse ext4)"

# Refuse to overwrite while Debian is actively mounted
if mountpoint -q "$MNT" 2>/dev/null; then
    echo "ERROR: $MNT is currently mounted! Reboot to Android before deploying."
    exit 4
fi

# Check free storage on /data (need at least 12 GB free)
AVAIL_KB=$(df -k /data | awk 'NR==2 {print $4}')
AVAIL_GB=$((AVAIL_KB / 1024 / 1024))
echo "[3/6] /data available space: ${AVAIL_GB} GB"
if [ "$AVAIL_GB" -lt 10 ]; then
    echo "ERROR: Need at least 10 GB free on /data (only ${AVAIL_GB} GB available)."
    exit 5
fi

# Verify optional SHA256 file if located next to archive
SHA_FILE="$(dirname "$SRC")/SHA256SUMS.txt"
if [ -f "$SHA_FILE" ] && grep -q "$(basename "$SRC")" "$SHA_FILE" 2>/dev/null; then
    echo "[3.5/6] Verifying SHA256 checksum..."
    if ! (cd "$(dirname "$SRC")" && grep "$(basename "$SRC")" "$SHA_FILE" | sha256sum -c -); then
        echo "ERROR: SHA256 checksum mismatch! Please re-download the package."
        exit 6
    fi
fi

IMG_NEW="${IMG}.deploying"
rm -f "$IMG_NEW"

if [ "$MODE" = "raw_ext4" ]; then
    SRC_SZ=$(stat -c%s "$SRC" 2>/dev/null || wc -c < "$SRC")
    if [ "${SRC_SZ:-0}" -lt 536870912 ]; then
        echo "ERROR: Raw ext4 file too small (${SRC_SZ} bytes < 512 MB); refusing to touch existing image."
        exit 7
    fi
    echo "[4/6] Copying raw ext4 image into temporary staging file..."
    cp -f "$SRC" "$IMG_NEW" || { echo "ERROR: copy failed"; rm -f "$IMG_NEW"; exit 7; }
elif [ "$MODE" = "ext4_gz" ]; then
    echo "[4/6] Decompressing ext4.gz into temporary staging file..."
    gzip -dc "$SRC" > "$IMG_NEW" || { echo "ERROR: gunzip failed"; rm -f "$IMG_NEW"; exit 7; }
else
    echo "[4/6] Creating ${SIZE_GB}G sparse ext4 image and extracting rootfs (this takes 1-3 minutes)..."
    truncate -s "${SIZE_GB}G" "$IMG_NEW" || { echo "ERROR: truncate failed"; rm -f "$IMG_NEW"; exit 7; }
    mkfs.ext4 -F -L mustang-debian "$IMG_NEW" >/dev/null 2>&1 || { echo "ERROR: mkfs.ext4 failed"; rm -f "$IMG_NEW"; exit 7; }

    mkdir -p "$MNT"
    mount -t ext4 -o loop,noatime,rw "$IMG_NEW" "$MNT" || { echo "ERROR: loop mount failed"; rm -f "$IMG_NEW"; exit 8; }

    EXTRACT_OK=0
    if [ "$MODE" = "tar_gz_split" ]; then
        PREFIX="${SRC%.part00}"
        echo "Extracting split archive: ${PREFIX}.part*"
        cat "${PREFIX}".part* | gzip -dc | tar -xpf - -C "$MNT" && EXTRACT_OK=1
    else
        gzip -dc "$SRC" | tar -xpf - -C "$MNT" && EXTRACT_OK=1
    fi

    if [ "$EXTRACT_OK" != "1" ]; then
        echo "ERROR: Rootfs extraction failed! Existing image untouched."
        umount -l "$MNT" 2>/dev/null || true
        rm -f "$IMG_NEW"
        exit 9
    fi

    mkdir -p "$MNT/proc" "$MNT/sys" "$MNT/dev" "$MNT/dev/pts" "$MNT/dev/shm" "$MNT/run" "$MNT/tmp"
    chmod 1777 "$MNT/tmp" "$MNT/dev/shm" 2>/dev/null || true
    umount "$MNT" || umount -l "$MNT"
fi

echo "[5/6] Mounting & verifying staged image BEFORE replacing existing debian-arm64.ext4..."
mkdir -p "$MNT"
if ! mount -t ext4 -o loop,noatime,rw "$IMG_NEW" "$MNT"; then
    echo "ERROR: Staged image failed ext4 mount! Existing image untouched."
    rm -f "$IMG_NEW"
    exit 10
fi
if [ ! -x "$MNT/usr/bin/env" ] && [ ! -x "$MNT/bin/sh" ]; then
    echo "ERROR: Staged image is not a valid Linux rootfs! Existing image untouched."
    umount -l "$MNT" 2>/dev/null || true
    rm -f "$IMG_NEW"
    exit 11
fi
[ -x "$BASE/sync-android-vendor.sh" ] && "$BASE/sync-android-vendor.sh" "$MNT" --force
[ -x "$BASE/apply-overlay.sh" ] && "$BASE/apply-overlay.sh" "$MNT" --force
sync
umount "$MNT" || umount -l "$MNT"
sync

mv -f "$IMG_NEW" "$IMG"
sync

echo "[6/6] === DEPLOY COMPLETE! Tap 'Enter Debian 13' to boot! $(date) ==="
exit 0
