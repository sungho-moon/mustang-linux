#!/system/bin/sh
set +e
BASE=/data/local/mustang-debian
MNT=$BASE/mnt
IMG=$BASE/debian-arm64.ext4
LOG=$BASE/enter.log
exec > "$LOG" 2>&1

echo "=== [0/8] enter-debian.sh start $(date) ==="
echo mustang_debian > /sys/power/wake_lock 2>/dev/null || true
echo -1000 > /proc/$$/oom_score_adj 2>/dev/null || true

echo "[1/8] Mounting Debian ext4 and API filesystems..."
if [ ! -f "$IMG" ]; then
    echo "ERROR: $IMG not found! Open KernelSU WebUI to deploy the Debian 13 image first."
    exit 1
fi
mkdir -p "$MNT"
mountpoint -q "$MNT" || mount -t ext4 -o loop,noatime,rw "$IMG" "$MNT"
# Auto-sync this phone's own /vendor PowerVR libs after any Android OTA (<5ms when unchanged)
[ -x "$BASE/sync-android-vendor.sh" ] && "$BASE/sync-android-vendor.sh" "$MNT"
# Auto-apply latest open-source module overlay on module upgrade (<5ms when unchanged)
[ -x "$BASE/apply-overlay.sh" ] && "$BASE/apply-overlay.sh" "$MNT"
for d in dev dev/pts proc sys; do
    mountpoint -q "$MNT/$d" || mount --bind "/$d" "$MNT/$d"
done
mountpoint -q "$MNT/run" || mount -t tmpfs -o mode=755,nosuid,nodev tmpfs "$MNT/run"
mountpoint -q "$MNT/tmp" || mount -t tmpfs -o mode=1777,nosuid,nodev tmpfs "$MNT/tmp"
mkdir -p "$MNT/dev/shm" "$MNT/run/dbus" "$MNT/run/mustang-gui" "$MNT/run/wpa_supplicant" "$MNT/run/NetworkManager"
mountpoint -q "$MNT/dev/shm" || mount -t tmpfs -o mode=1777,nosuid,nodev tmpfs "$MNT/dev/shm"
mountpoint -q "$MNT/proc/sys/fs/binfmt_misc" || mount -t binfmt_misc binfmt_misc "$MNT/proc/sys/fs/binfmt_misc" 2>/dev/null || true
chmod 700 "$MNT/run/mustang-gui"
chmod 755 "$MNT/run/dbus"
rm -f "$MNT/run/mustang-gui"/wayland-* "$MNT/run/dbus/pid"

# Export live Android cellular metadata for mustang-mm-bridge.py (ModemManager1 bridge)
OP_NAME=$(getprop gsm.operator.alpha 2>/dev/null | cut -d, -f1)
OP_CODE=$(getprop gsm.operator.numeric 2>/dev/null | cut -d, -f1)
ROAM=$(getprop gsm.operator.isroaming 2>/dev/null | cut -d, -f1)
SIM_OP=$(getprop gsm.sim.operator.alpha 2>/dev/null | cut -d, -f1)
SIM_CODE=$(getprop gsm.sim.operator.numeric 2>/dev/null | cut -d, -f1)
IMSI=$(getprop vendor.ril.gsm.sim.imsi_0 2>/dev/null)
NET_TYPE=$(getprop gsm.network.type 2>/dev/null | cut -d, -f1)
NR_STATE=$(getprop vendor.ril.5g_frequency_range_state 2>/dev/null)
SERIAL=$(getprop ro.serialno 2>/dev/null)
ROAM_JSON=false
[ "$ROAM" = "true" ] && ROAM_JSON=true
NR_JSON=false
[ -n "$NR_STATE" ] && [ "$NR_STATE" != "0" ] && NR_JSON=true
case "$NET_TYPE" in *NR*|*5G*) NR_JSON=true ;; esac
cat > "$MNT/run/mustang-gui/radio-info.json" <<JSONEOF
{
  "operator_name": "${OP_NAME:-中国联通}",
  "operator_code": "${OP_CODE:-46001}",
  "is_roaming": $ROAM_JSON,
  "sim_operator_name": "${SIM_OP:-China Unicom}",
  "sim_operator_code": "${SIM_CODE:-46009}",
  "imsi": "${IMSI:-460090000000000}",
  "network_type": "${NET_TYPE:-LTE}",
  "nr_5g": $NR_JSON,
  "serial": "${SERIAL:-mustang-exynos5400}",
  "apn": "3gnet"
}
JSONEOF

printf "nameserver 223.5.5.5\nnameserver 8.8.8.8\n" > "$MNT/run/resolv.conf"
if [ ! -s "$MNT/etc/resolv.conf" ] || grep -q 127.0.0.53 "$MNT/etc/resolv.conf" 2>/dev/null; then
    mountpoint -q "$MNT/etc/resolv.conf" || mount --bind "$MNT/run/resolv.conf" "$MNT/etc/resolv.conf" 2>/dev/null || true
fi

echo "[2/8] Reclaiming Android user apps, freezing system_server, and stopping SurfaceFlinger/HWC/Audio/Android-WiFi..."
/system/bin/am kill-all 2>/dev/null || true
SS_PID=$(pidof system_server 2>/dev/null || true)
[ -n "$SS_PID" ] && kill -STOP $SS_PID 2>/dev/null || true
for svc in surfaceflinger vendor.hwcomposer-3 audioserver vendor.audio-hal vendor.audio-hal-aidl wpa_supplicant_mainline lmkd; do
    stop "$svc" 2>/dev/null || true
done
# Reclaim all remaining Android user-app processes (uid >= 10000) in a single awk pass (~0.2s)
_APP_PIDS=$(awk '/^Uid:/ { if ($2+0 >= 10000) { split(FILENAME, a, "/"); print a[3] } nextfile }' /proc/[0-9]*/status 2>/dev/null)
[ -n "$_APP_PIDS" ] && kill -9 $_APP_PIDS 2>/dev/null || true
sleep 1.5
for _pfreeze in system_server pixel-control encored; do
    _fpid=$(pidof "$_pfreeze" 2>/dev/null || true)
    [ -n "$_fpid" ] && kill -STOP $_fpid 2>/dev/null || true
done
setprop sys.port_security_mode ports_enabled 2>/dev/null || true
echo 0 > /sys/devices/platform/goog_usb_role_sw/disable_usb_data 2>/dev/null || true

echo "[3/8] Setting backlight, touch force_active, and balanced devfreq/cpufreq..."
echo 0 > /sys/class/backlight/panel0-backlight/bl_power 2>/dev/null || true
echo 1 > /sys/devices/virtual/goog_touch_interface/gti.0/force_active 2>/dev/null || true
echo 1 > /sys/devices/virtual/goog_touch_interface/gti.0/irq_enabled 2>/dev/null || true
for d in dpu_freq fabrt_freq fabhbw_freq memss_freq gmc_freq irm_gmc_freq fabmed_freq fabsyss_freq; do
    [ -d "/sys/class/devfreq/$d" ] && echo 0 > "/sys/class/devfreq/$d/min_freq" 2>/dev/null || true
done
if [ -d /sys/class/devfreq/200c0780.dsufreq ]; then
    echo powersave > /sys/class/devfreq/200c0780.dsufreq/governor 2>/dev/null || true
    echo 0 > /sys/class/devfreq/200c0780.dsufreq/polling_interval 2>/dev/null || true
    echo 115000000 > /sys/class/devfreq/200c0780.dsufreq/vote_manager/soft_min_freq 2>/dev/null || true
    echo 115000000 > /sys/class/devfreq/200c0780.dsufreq/min_freq 2>/dev/null || true
fi
if [ -d /sys/class/devfreq/34f00000.gpu0 ]; then
    echo 198000000 > /sys/class/devfreq/34f00000.gpu0/vote_manager/soft_min_freq 2>/dev/null || true
    echo 198000000 > /sys/class/devfreq/34f00000.gpu0/min_freq 2>/dev/null || true
    echo 20 > /sys/class/devfreq/34f00000.gpu0/device/apm_latency_ms 2>/dev/null || true
fi
for p in 0 2 5 7; do
    echo 1 > /sys/devices/system/cpu/cpufreq/policy$p/sched_pixel/pmu_limit_enable 2>/dev/null || true
    _nom=$(cat /sys/devices/system/cpu/cpufreq/policy$p/sched_pixel/response_time_ms_nom 2>/dev/null || true)
    if [ -n "$_nom" ]; then
        echo "$_nom" > /sys/devices/system/cpu/cpufreq/policy$p/sched_pixel/response_time_ms 2>/dev/null || true
    fi
done
SAVED_BL=2800
if [ -r "$MNT/var/lib/mustang-brightness.state" ]; then
    _bl=$(tr -dc '0-9' < "$MNT/var/lib/mustang-brightness.state" 2>/dev/null)
    if [ -n "$_bl" ] && [ "$_bl" -ge 250 ] && [ "$_bl" -le 16383 ]; then
        SAVED_BL="$_bl"
    fi
fi
echo "$SAVED_BL" > /sys/class/backlight/panel0-backlight/brightness 2>/dev/null || true

echo "[4/8] Cleaning old Debian daemons and starting dbus + systemd-udevd..."
for proc in ananicy-cpp mustang-phoc-session.sh phosh phosh-osk-stub phosh-osk-stub- squeekboard phoc feedbackd pipewire-pulse wireplumber pipewire mustang-aoc-aud mustang-aoc-mic NetworkManager wpa_supplicant polkitd upowerd xdg-desktop-portal xdg-desktop-portal-gtk fusermount3 fuse-overlayfs Xwayland systemd-udevd; do
    pkill -9 -x "$proc" 2>/dev/null || true
done
for pat in mustang-haptics-bridge mustang-pinyind mustang-powerkeyd-chroot mustang-brightnessd mustang-oled-blankd mustang-mm-bridge mustang-volumed mustang-wifi-autoconnect mustang-gameboostd mustang-session-bridge return-watcher; do
    for p in $(pgrep -f "$pat" 2>/dev/null); do
        [ "$p" != "$$" ] && kill -9 "$p" 2>/dev/null || true
    done
done
for mp in "$MNT/run/mustang-gui/apm-run"/* "$MNT/run/mustang-gui/doc"; do
    mountpoint -q "$mp" 2>/dev/null && umount -l "$mp" 2>/dev/null || true
done
rm -f "$MNT/run/udev/data"/c13:6[789] "$MNT/run/udev/data"/c13:7[012] /dev/input/event[3456] 2>/dev/null || true
rm -rf "$MNT/dev/shm/.mustang-sysvipc" "$MNT/run/mustang-gui/game-mode.active" "$MNT/run/mustang-gui/perf-profile" "$MNT/run/mustang-gui/perf-state.json" 2>/dev/null || true
sleep 0.4

chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/bin/dbus-daemon --system --fork 2>/dev/null || true
chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/lib/systemd/systemd-udevd --daemon
sleep 0.3

echo "[5/8] Starting AOC FIFO audio, haptics bridge, pinyin server, powerkeyd (with dummy pointer), binfmt_misc, upowerd, and Wi-Fi..."
chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /bin/sh -c 'for f in /usr/lib/binfmt.d/FEX-x86.conf /usr/lib/binfmt.d/FEX-x86_64.conf; do [ -r "$f" ] || continue; l=$(grep -v "^#" "$f" | head -n 1); n=$(printf "%s" "$l" | cut -d: -f2); [ -n "$n" ] && [ ! -e "/proc/sys/fs/binfmt_misc/$n" ] && printf "%s" "$l" > /proc/sys/fs/binfmt_misc/register 2>/dev/null || true; done'
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/local/bin/mustang-aoc-audiod 760 /run/mustang-gui/aoc-pcm.fifo </dev/null > "$MNT/tmp/aoc-audiod.log" 2>&1 &
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /usr/local/bin/mustang-aoc-micd /run/mustang-gui/aoc-mic.fifo 12 </dev/null > "$MNT/tmp/aoc-micd.log" 2>&1 &
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/local/bin/mustang-haptics-bridge.py </dev/null > "$MNT/tmp/haptics-bridge.log" 2>&1 &
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/local/bin/mustang-pinyind.py </dev/null > "$MNT/tmp/pinyind.log" 2>&1 &
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/local/bin/mustang-powerkeyd-chroot.py </dev/null > "$MNT/tmp/powerkeyd.log" 2>&1 &
# Note: game detection & adaptive thermal/DVFS scheduling is unified inside mustang-powerkeyd-chroot.py (v11).
# ananicy-cpp BPF monitor is blocked by Android 18 GKI kernel; powerkeyd handles nice/uclamp/cpuset tuning.
setsid /data/local/mustang-debian/return-watcher.sh </dev/null >/dev/null 2>&1 &
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/sbin/wpa_supplicant -u -s -O /run/wpa_supplicant </dev/null > "$MNT/tmp/wpa_supplicant.log" 2>&1 &
ip link show wwan0 >/dev/null 2>&1 || ip link add wwan0 type dummy 2>/dev/null || true
ip link set wwan0 up 2>/dev/null || true
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/dbus/system_bus_socket \
    /usr/local/bin/mustang-mm-bridge.py </dev/null > "$MNT/tmp/mm-bridge.log" 2>&1 &
sleep 0.5
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/sbin/NetworkManager --no-daemon </dev/null > "$MNT/tmp/nm.log" 2>&1 &
sleep 1.2

echo "[6/8] Triggering input/drm/net/power_supply uevents, configuring Wi-Fi + cellular fallback routing, starting upowerd..."
ip rule show | grep -q "100:.*lookup main" || ip rule add pref 100 lookup main 2>/dev/null || true
ip -6 rule show | grep -q "100:.*lookup main" || ip -6 rule add pref 100 lookup main 2>/dev/null || true
chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/local/bin/mustang-cellular-route.sh enable >/dev/null 2>&1 || true
for u in /sys/class/input/input*/uevent /sys/class/input/event*/uevent /sys/class/drm/card*/uevent /sys/class/drm/render*/uevent /sys/class/net/wlan0/uevent /sys/class/power_supply/*/uevent; do
    [ -w "$u" ] && echo add > "$u" 2>/dev/null || true
done
sleep 0.6
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    "/usr/lib/polkit-1/polkitd" --no-debug </dev/null > "$MNT/tmp/polkitd.log" 2>&1 &
sleep 0.5
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /usr/libexec/upowerd </dev/null > "$MNT/tmp/upowerd.log" 2>&1 &
chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    LANG=zh_CN.UTF-8 DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/dbus/system_bus_socket \
    /usr/bin/nmcli device set wlan0 managed yes >/dev/null 2>&1 || true
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/local/bin/mustang-wifi-autoconnect.sh </dev/null > "$MNT/tmp/wifi-autoconnect.log" 2>&1 &
chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    LANG=zh_CN.UTF-8 DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/dbus/system_bus_socket \
    /bin/sh -c 'nmcli -t -f NAME,TYPE con show 2>/dev/null | grep -q ":gsm$" || nmcli connection add type gsm ifname "*" con-name "'"${OP_NAME:-中国联通}"'" apn "3gnet" connection.autoconnect yes ipv4.never-default yes ipv6.method disabled' >/dev/null 2>&1 || true

echo "[7/8] Launching phoc (PowerVR Vulkan 1.4 + 120Hz vs-drm) + phosh..."
rm -f "$MNT/run/mustang-gui/phoc-stop" 2>/dev/null || true
setsid chroot "$MNT" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    /usr/local/bin/mustang-phoc-session.sh </dev/null > "$MNT/tmp/phoc_poc2.log" 2>&1 &

sleep 3
SAVED_BL=2800
if [ -r "$MNT/var/lib/mustang-brightness.state" ]; then
    _bl=$(tr -dc '0-9' < "$MNT/var/lib/mustang-brightness.state" 2>/dev/null)
    if [ -n "$_bl" ] && [ "$_bl" -ge 250 ] && [ "$_bl" -le 16383 ]; then
        SAVED_BL="$_bl"
    fi
fi
echo "$SAVED_BL" > /sys/class/backlight/panel0-backlight/brightness 2>/dev/null || true
echo "=== [8/8] enter-debian.sh launched $(date) ==="
sync
