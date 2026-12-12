#!/system/bin/sh
# Host-side (Android namespace) safe exit from Debian 13 + clean ext4 unmount + hardware reboot back to MosaicOS.
set +e
BASE=/data/local/mustang-debian
MNT=$BASE/mnt
ACTION="${1:-reboot}"
rm -f "$MNT/run/mustang-gui/return-android.fifo" 2>/dev/null || true
echo "[1/3] Stopping Debian daemons & chroot processes (action=$ACTION) $(date)"

# Persist current non-zero backlight before tearing down Phosh
_cur_bl=$(tr -dc '0-9' < /sys/class/backlight/panel0-backlight/brightness 2>/dev/null)
if [ -n "$_cur_bl" ] && [ "$_cur_bl" -ge 250 ] && [ "$_cur_bl" -le 16383 ]; then
    printf '%s\n' "$_cur_bl" > "$MNT/var/lib/mustang-brightness.state.tmp" 2>/dev/null && \
        mv -f "$MNT/var/lib/mustang-brightness.state.tmp" "$MNT/var/lib/mustang-brightness.state" 2>/dev/null || true
fi

touch "$MNT/run/mustang-gui/phoc-stop" 2>/dev/null || true
# Kill volumed + pactl subscribe BEFORE stopping PipeWire/WirePlumber so sink teardown
# events can never overwrite /var/lib/mustang-volume.state with 1.00.
pkill -9 -f 'mustang-(haptics-bridge|pinyind|powerkeyd-chroot|brightnessd|oled-blankd|edge-gestured|mm-bridge|volumed|wifi-autoconnect|gameboostd|session-bridge|phoc-session)|pactl subscribe|steam-arm-osk-toggle' 2>/dev/null || true
pkill -9 -x phoc 2>/dev/null || true
for proc in ananicy-cpp phosh phosh-osk-stub phosh-osk-stub- squeekboard feedbackd pipewire-pulse wireplumber pipewire mustang-aoc-aud mustang-aoc-mic NetworkManager wpa_supplicant polkitd upowerd xdg-desktop-portal xdg-desktop-portal-gtk fusermount3 fuse-overlayfs Xwayland openbox onboard systemd-udevd; do
    pkill -9 -x "$proc" 2>/dev/null || true
done

# Sweep any remaining processes rooted inside $MNT in a single pass (~0.2s vs 44s per-PID readlink)
for sig in TERM KILL; do
    PIDS=$(ls -ld /proc/[0-9]*/root 2>/dev/null | awk -v m="$MNT" -v me="$$" '{
        for (i=1; i<=NF; i++) {
            if ($i == "->" && i < NF) {
                tgt = $(i+1)
                if (tgt == m || substr(tgt, 1, length(m)+1) == m "/") {
                    for (j=1; j<i; j++) {
                        if (substr($j, 1, 6) == "/proc/") {
                            split($j, a, "/")
                            if (a[3] != me) print a[3]
                            break
                        }
                    }
                }
                break
            }
        }
    }')
    [ -n "$PIDS" ] || break
    kill "-$sig" $PIDS 2>/dev/null || true
    [ "$sig" = "TERM" ] && sleep 0.3
done
sleep 0.2

echo "[2/3] Syncing & cleanly unmounting FUSE + debian-arm64.ext4"
sync
for mp in "$MNT/run/mustang-gui/apm-run"/* "$MNT/run/mustang-gui/doc" "$MNT/run/user/1000/wayland-0" "$MNT/run/user/1000/pipewire-0" "$MNT/run/user/1000/pipewire-0-manager" "$MNT/run/user/1000/pulse/native" "$MNT/proc/sys/fs/binfmt_misc"; do
    mountpoint -q "$mp" 2>/dev/null && umount -l "$mp" 2>/dev/null || true
done
for mp in "$MNT/etc/resolv.conf" "$MNT/dev/shm" "$MNT/dev/pts" "$MNT/dev" "$MNT/proc" "$MNT/sys" "$MNT/run" "$MNT/tmp"; do
    mountpoint -q "$mp" 2>/dev/null && umount -l "$mp" 2>/dev/null || true
done
if mountpoint -q "$MNT"; then
    umount "$MNT" 2>/dev/null || {
        mount -o remount,ro "$MNT" 2>/dev/null || true
        umount -l "$MNT" 2>/dev/null || true
    }
fi
sync

# Resume/terminate frozen Android daemons so init shutdown does not stall for 6s on T-state tasks
for _fproc in pixel-control encored system_server; do
    _fpids=$(pidof "$_fproc" 2>/dev/null || true)
    if [ -n "$_fpids" ]; then
        kill -CONT $_fpids 2>/dev/null || true
        [ "$_fproc" != "system_server" ] && kill -9 $_fpids 2>/dev/null || true
    fi
done

if [ "$ACTION" = "poweroff" ]; then
    echo "[3/3] Powering off cleanly $(date)"
    setprop sys.powerctl shutdown,userrequested 2>/dev/null || true
    sleep 2
    /system/bin/reboot -p 2>/dev/null || true
else
    echo "[3/3] Rebooting cleanly back to Android $(date)"
    setprop sys.powerctl reboot,userrequested 2>/dev/null || true
    sleep 2
    /system/bin/reboot 2>/dev/null || true
fi
