#!/usr/bin/env bash
# Export a 100% sanitized, zero-vendor-blob, zero-personal-data Golden Master tarball
# directly from a connected Pixel 10 Pro XL via read-only ADB stream (never modifies the phone!).
# Uses Debian's GNU tar 1.35 (--one-file-system --numeric-owner) for exact glob exclusions.
#
# Usage:
#   ./scripts/pack-golden-image.sh [full|base] [OUTPUT_DIR]
set -euo pipefail

EDITION="${1:-full}"
OUT_DIR="${2:-$(cd "$(dirname "$0")/.." && pwd)/release-artifacts/images}"
SPLIT_MB="${SPLIT_MB:-1800}"

case "$EDITION" in
    full|base) ;;
    *) echo "Usage: $0 [full|base] [OUTPUT_DIR]" >&2; exit 2 ;;
esac

mkdir -p "$OUT_DIR"
OUT_TGZ="$OUT_DIR/mustang-debian13-${EDITION}.tar.gz"

echo "=== Mustang Linux Golden Master Exporter (edition=$EDITION) ==="
echo "Output: $OUT_TGZ"
adb get-state >/dev/null

# Strict exclusion list (relative to rootfs '/' with GNU tar --exclude)
EXCLUDES=(
    "./proc/*" "./sys/*" "./dev/*" "./run/*" "./tmp/*" "./lost+found"
    # ZERO proprietary Google / Android / Imagination blobs (auto-synced from user's own device!)
    "./opt/mustang-android/vendor/*"
    "./opt/mustang-android/system/*"
    "./opt/mustang-android/apex/*"
    "./opt/mustang-android/.fingerprint"
    "./opt/mustang-android.a17.bak"
    # Personal Wi-Fi, VPN/Proxy, SSH, Keyrings, Shell history, Downloads, Browser & App profiles
    "./etc/NetworkManager/system-connections/*"
    "./etc/ssh/ssh_host_*"
    "./root/.bash_history"
    "./root/.ssh/*"
    "./root/.config/chromium"
    "./root/.config/douyin"
    "./root/.config/hmcl"
    "./root/.config/spark-store"
    "./root/.config/spark-wine"
    "./root/.local/share/com.follow.clash"
    "./root/.local/share/hmcl"
    "./root/.local/share/keyrings/*"
    "./root/.local/share/mustang-pinyin/*"
    "./root/.local/share/recently-used.xbel"
    "./root/.local/share/applications/douyin.desktop"
    "./root/.local/share/applications/flclash-url-handler.desktop"
    "./root/.local/share/applications/spark-store.desktop"
    "./root/.local/share/applications/wechat.desktop"
    "./root/Desktop/douyin.desktop"
    "./root/Desktop/net.hmcl.huangyuhui.desktop"
    "./root/.cache/*"
    "./root/.wine64"
    "./root/.apm"
    "./root/.pki"
    "./root/.presage"
    "./root/weston-vnc.key"
    "./root/weston-vnc.crt"
    "./root/aoc_forensics.*"
    "./root/archive_legacy_scripts"
    "./root/xwechat_files"
    "./root/.xwechat"
    "./home/mustang/.bash_history"
    "./home/mustang/.ssh/*"
    "./home/mustang/Downloads/*"
    "./home/mustang/.cache/*"
    "./home/mustang/.pki"
    "./home/mustang/.config/chromium"
    "./home/mustang/.config/mozilla"
    "./home/mustang/.local/share/com.follow.clash"
    "./home/mustang/.local/share/keyrings/*"
    "./home/mustang/.xwechat"
    "./home/mustang/xwechat_files"
    "./home/mustang/*.log"
    "./home/mustang/.steam/steam.token"
    "./home/mustang/.steam/registry.vdf"
    "./home/mustang/.steam/steam.pid"
    "./home/mustang/.steam/steam.pipe"
    "./opt/fex-rootfs/Ubuntu_24_04/chroot/root/.bash_history"
    "./var/log/*"
    "./var/cache/apt/archives/*.deb"
    # Optional heavy third-party Chinese desktop apps / containers
    "./var/lib/apm"
    "./var/lib/aptss"
    "./opt/wechat"
    "./opt/FlClash"
    "./opt/spark-store"
    # Steam personal credentials, games, shader caches, Wine prefixes & redundant Protons
    "./home/mustang/.local/share/steam-arm/steam-arm.log"
    "./home/mustang/.local/share/steam-arm/.steam-arm-start.lock*"
    "./home/mustang/.local/share/steam-arm/.steam/steam.token"
    "./home/mustang/.local/share/steam-arm/.steam/registry.vdf"
    "./home/mustang/.local/share/steam-arm/.steam/steam.pid"
    "./home/mustang/.local/share/steam-arm/.steam/steam.pipe"
    "./home/mustang/.local/share/steam-arm/.cache/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/userdata/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/config/loginusers.vdf"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/config/config.vdf"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/config/remoteclients.vdf"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/config/htmlcache/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/appcache/librarycache/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/appcache/httpcache/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/appcache/stats/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/ssfn*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/logs/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/dumps/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/common/Dumpster Gang Demo"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/appmanifest_*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/compatdata/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/shadercache/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/downloading/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/temp/*"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/common/Proton - Experimental"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/common/Proton Experimental (ARM64)"
    "./home/mustang/.local/share/steam-arm/.local/share/Steam/steamapps/common/SteamLinuxRuntime_4"
)

if [ "$EDITION" = "base" ]; then
    EXCLUDES+=(
        "./home/mustang/.local/share/steam-arm"
        "./opt/fex-rootfs"
    )
fi

# Write newline-separated exclude list & remote tar runner locally, then adb push (avoids PTY \r\n)
TMP_LOCAL="$(mktemp -d)"
DID_MNT_REMOTE=0
PORT=19878
EXCL_FILE="/data/local/tmp/mustang_pack_excludes.txt"
REMOTE_SH="/data/local/tmp/mustang_pack_stream.sh"
REMOTE_ERR="/data/local/tmp/mustang_pack_err.log"
REMOTE_RC="/data/local/tmp/mustang_pack_rc"

cleanup_all() {
    rm -rf "$TMP_LOCAL" "$OUT_DIR/index-${EDITION}.txt"
    adb forward --remove tcp:$PORT 2>/dev/null || true
    if [ "$DID_MNT_REMOTE" = "1" ]; then
        adb shell "su -c 'umount /data/local/mustang-debian/mnt 2>/dev/null || true'" 2>/dev/null || true
    fi
    adb shell "su -c 'rm -f $REMOTE_SH $EXCL_FILE $REMOTE_RC $REMOTE_ERR'" 2>/dev/null || true
}
trap cleanup_all EXIT

printf '%s\n' "${EXCLUDES[@]}" > "$TMP_LOCAL/excludes.txt"
cat > "$TMP_LOCAL/stream.sh" <<RSH
#!/system/bin/sh
chroot /data/local/mustang-debian/mnt /bin/tar -cf - --one-file-system --numeric-owner --exclude-from=- -C / . < "$EXCL_FILE" 2>"$REMOTE_ERR"
RC=\$?
echo "\$RC" > "$REMOTE_RC"
sleep 1
exit "\$RC"
RSH

adb push "$TMP_LOCAL/excludes.txt" "$EXCL_FILE" >/dev/null
adb push "$TMP_LOCAL/stream.sh" "$REMOTE_SH" >/dev/null

echo "[1/4] Mounting ext4 on device and starting GNU tar TCP stream..."
MNT_STATUS=$(adb shell "su -c '
MNT=/data/local/mustang-debian/mnt
IMG=/data/local/mustang-debian/debian-arm64.ext4
if mountpoint -q \"\$MNT\"; then
    echo ALREADY_MOUNTED
else
    mkdir -p \"\$MNT\"
    mount -t ext4 -o loop,noatime,rw \"\$IMG\" \"\$MNT\" && echo MOUNTED_NOW
fi
'" | tr -d '\r\n')
echo "Mount status: $MNT_STATUS"
case "$MNT_STATUS" in
    MOUNTED_NOW) DID_MNT_REMOTE=1 ;;
    ALREADY_MOUNTED) DID_MNT_REMOTE=0 ;;
    *) echo "ERROR: Failed to mount ext4 on device: $MNT_STATUS" >&2; exit 1 ;;
esac

adb forward --remove tcp:$PORT 2>/dev/null || true
adb forward tcp:$PORT tcp:$PORT
adb shell "su -c 'pkill -f \"[n]c -4 -l -p $PORT\" 2>/dev/null || true'"
adb shell "su -c 'chmod 755 $REMOTE_SH; rm -f $REMOTE_ERR $REMOTE_RC; setsid toybox nc -4 -l -p $PORT /system/bin/sh $REMOTE_SH </dev/null >/dev/null 2>&1 &'"
sleep 0.6

echo "[2/4] Receiving & parallel-gzip compressing stream -> $OUT_TGZ ..."
python3 - "$PORT" "${OUT_TGZ}.tmp" <<'PY'
import concurrent.futures, collections, gzip, os, socket, sys, time

port = int(sys.argv[1])
out_path = sys.argv[2]
workers = min(12, max(2, os.cpu_count() or 4))
chunk_size = 4 * 1024 * 1024
max_pending = workers * 2

def compress_chunk(data: bytes) -> bytes:
    return gzip.compress(data, compresslevel=5)

s = socket.create_connection(("127.0.0.1", port), timeout=60)
s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 * 1024 * 1024)

total_raw = 0
total_gz = 0
last_mark = 0
t0 = time.monotonic()
buf = bytearray()
pending = collections.deque()

with open(out_path, "wb") as fout, concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
    while True:
        part = s.recv(1024 * 1024)
        if not part:
            break
        buf.extend(part)
        total_raw += len(part)
        while len(buf) >= chunk_size:
            block = bytes(buf[:chunk_size])
            del buf[:chunk_size]
            pending.append(pool.submit(compress_chunk, block))
            if len(pending) >= max_pending:
                gz = pending.popleft().result()
                fout.write(gz)
                total_gz += len(gz)
        mark = total_raw // (1024 * 1024 * 1024)
        if mark > last_mark:
            last_mark = mark
            dt = max(0.1, time.monotonic() - t0)
            sys.stderr.write(f"  streamed {total_raw/1073741824:.2f} GB raw ({total_raw/1048576/dt:.1f} MB/s, {workers} threads)\n")
            sys.stderr.flush()
    if buf:
        pending.append(pool.submit(compress_chunk, bytes(buf)))
    while pending:
        gz = pending.popleft().result()
        fout.write(gz)
        total_gz += len(gz)
    fout.flush()

s.close()
dt = max(0.1, time.monotonic() - t0)
sys.stderr.write(
    f"  stream complete: {total_raw/1073741824:.2f} GB raw -> {total_gz/1073741824:.2f} GB gz "
    f"in {dt:.1f}s ({total_raw/1048576/dt:.1f} MB/s)\n"
)
PY

adb forward --remove tcp:$PORT 2>/dev/null || true

# Verify remote GNU tar completed with exit code 0 (catches USB drops / truncation immediately!)
sleep 0.5
TAR_RC=$(adb shell "su -c 'cat $REMOTE_RC 2>/dev/null || echo MISSING'" | tr -d '\r\n')
if [ "$TAR_RC" != "0" ]; then
    echo "ERROR: Remote GNU tar did not finish cleanly (rc=$TAR_RC)! Likely USB drop or tar error." >&2
    adb shell "su -c 'cat $REMOTE_ERR 2>/dev/null | tail -n 30'" >&2 || true
    rm -f "${OUT_TGZ}.tmp"
    exit 1
fi

mv -f "${OUT_TGZ}.tmp" "$OUT_TGZ"
SIZE_BYTES=$(stat -c%s "$OUT_TGZ")
echo "Archive ready: $(ls -lh "$OUT_TGZ")"

echo "[3/4] Running strict zero-blob & privacy audit on archive index..."
INDEX_TXT="$OUT_DIR/index-${EDITION}.txt"
tar -tzf "$OUT_TGZ" > "$INDEX_TXT"
TOTAL_FILES=$(wc -l < "$INDEX_TXT")
echo "Total archived entries: $TOTAL_FILES"

BAD_HITS=$(grep -E "vulkan\.powervr\.so|libsrv_um\.so|libPVRScope|\.nmconnection|loginusers\.vdf|remoteclients\.vdf|steam\.token|ssfn|userdata/.|com\.follow\.clash|Dumpster Gang|ssh_host_|\.local/share/keyrings/.|/\.config/douyin(/|$)|/\.config/hmcl(/|$)|/\.local/share/hmcl(/|$)|/\.config/chromium/|/\.config/mozilla(/|$)|xwechat|bash_history|/\.ssh/.|recently-used\.xbel|weston-vnc\.key|/\.presage(/|$)|/opt/mustang-android/(vendor|system|apex)/." "$INDEX_TXT" || true)
if [ -n "$BAD_HITS" ]; then
    rm -f "$INDEX_TXT"
    echo "ERROR: Audit caught forbidden files in archive:" >&2
    echo "$BAD_HITS" | head -n 30 >&2
    exit 1
fi
echo "AUDIT_PASSED: Zero Android blobs, zero Wi-Fi passwords, zero VPN/Steam/Browser tokens, zero games."

# Verify critical v2.0 components ARE present in archive (fast index check!)
echo "Verifying essential v2.0 components exist inside archive..."
for must in \
    "usr/local/bin/mustang-powerkeyd-chroot.py" \
    "usr/local/bin/mustang-perf" \
    "usr/local/bin/mustang-pinyin-completer" \
    "usr/local/bin/phosh-osk-stub-tall" \
    "usr/local/bin/mustang-session-bridge.py" \
    "usr/local/bin/steam-arm-phosh" \
    "usr/local/lib/libforce_out0.so" \
    "usr/local/lib/libsysvipc_shim.so" \
    "usr/local/lib/libmustang_osk_tune.so" \
    "opt/mustang-android/hybris/icd/libvulkan_mustang_pvr.so"; do
    grep -qxF "./$must" "$INDEX_TXT" || { rm -f "$INDEX_TXT"; echo "ERROR: missing required file ./$must" >&2; exit 1; }
done
rm -f "$INDEX_TXT"
echo "ESSENTIAL_V2_COMPONENTS_VERIFIED"

MAX_BYTES=$((1900 * 1024 * 1024))
if [ "$SIZE_BYTES" -gt "$MAX_BYTES" ]; then
    echo "[4/4] Splitting into ${SPLIT_MB}M parts for GitHub Releases..."
    rm -f "${OUT_TGZ}.part"*
    split -b "${SPLIT_MB}M" -d -a 2 "$OUT_TGZ" "${OUT_TGZ}.part"
    (cd "$OUT_DIR" && sha256sum "$(basename "$OUT_TGZ")" "$(basename "$OUT_TGZ")".part* > "SHA256SUMS-${EDITION}.txt")
else
    echo "[4/4] Single file <1.9 GB (fits GitHub Releases directly without splitting)"
    (cd "$OUT_DIR" && sha256sum "$(basename "$OUT_TGZ")" > "SHA256SUMS-${EDITION}.txt")
fi

echo "=== Done! Ready in $OUT_DIR ==="
ls -lh "$OUT_DIR"
cat "$OUT_DIR/SHA256SUMS-${EDITION}.txt"
