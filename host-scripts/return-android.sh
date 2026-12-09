#!/system/bin/sh
# Host-side (Android namespace) safe exit from Debian 13 + clean ext4 unmount + hardware reboot back to MosaicOS.
set +e
BASE=/data/local/mustang-debian
MNT=$BASE/mnt
rm -f "$MNT/run/mustang-gui/return-android.fifo" 2>/dev/null || true
echo "[1/3] Stopping Debian daemons & chroot processes $(date)"

# Persist current non-zero backlight before tearing down Phosh
_cur_bl=$(tr -dc '0-9' < /sys/class/backlight/panel0-backlight/brightness 2>/dev/null)
if [ -n "$_cur_bl" ] && [ "$_cur_bl" -ge 250 ] && [ "$_cur_bl" -le 16383 ]; then
    printf '%s\n' "$_cur_bl" > "$MNT/var/lib/mustang-brightness.state.tmp" 2>/dev/null && \
        mv -f "$MNT/var/lib/mustang-brightness.state.tmp" "$MNT/var/lib/mustang-brightness.state" 2>/dev/null || true
fi

touch "$MNT/run/mustang-gui/phoc-stop" 2>/dev/null || true
# Kill volumed + pactl subscribe BEFORE stopping PipeWire/WirePlumber so sink teardown
# events can never overwrite /var/lib/mustang-volume.state with 1.00.
for pat in "[m]ustang-haptics-bridge" "[m]ustang-pinyind" "[m]ustang-powerkeyd-chroot" "[m]ustang-brightnessd" "[m]ustang-oled-blankd" "[m]ustang-edge-gestured" "[m]ustang-mm-bridge" "[m]ustang-volumed" "[m]ustang-wifi-autoconnect" "[p]actl subscribe" "[s]team-arm-osk-toggle"; do
    for p in $(pgrep -f "$pat" 2>/dev/null); do
        kill -9 "$p" 2>/dev/null || true
    done
done
for pid in $(ps -ef | awk '/mustang-phoc-session/ && !/awk/ {print $2}'); do
    kill -9 "$pid" 2>/dev/null || true
done
pkill -9 -x phoc 2>/dev/null || true
for proc in ananicy-cpp phosh phosh-osk-stub squeekboard feedbackd pipewire-pulse wireplumber pipewire mustang-aoc-aud mustang-aoc-mic NetworkManager wpa_supplicant polkitd upowerd xdg-desktop-portal xdg-desktop-portal-gtk fusermount3 fuse-overlayfs Xwayland openbox onboard systemd-udevd; do
    pkill -x "$proc" 2>/dev/null || true
done

# Sweep any remaining processes (e.g. APM containers, Java, Chromium) still rooted inside $MNT
for sig in TERM KILL; do
    FOUND=0
    for r in /proc/[0-9]*/root; do
        target=$(readlink "$r" 2>/dev/null || true)
        case "$target" in
            "$MNT"|"$MNT"/*)
                pid="${r#/proc/}"
                pid="${pid%/root}"
                [ "$pid" != "$$" ] && kill "-$sig" "$pid" 2>/dev/null && FOUND=1
                ;;
        esac
    done
    [ "$FOUND" = "1" ] && sleep 0.4
done
sleep 0.3

echo "[2/3] Syncing & cleanly unmounting FUSE + debian-arm64.ext4"
sync
for mp in "$MNT/run/mustang-gui/apm-run"/* "$MNT/run/mustang-gui/doc" "$MNT/run/user/1000/wayland-0" "$MNT/run/user/1000/pipewire-0" "$MNT/run/user/1000/pipewire-0-manager" "$MNT/run/user/1000/pulse/native" "$MNT/proc/sys/fs/binfmt_misc"; do
    mountpoint -q "$mp" 2>/dev/null && umount -l "$mp" 2>/dev/null || true
done
for mp in "$MNT/etc/resolv.conf" "$MNT/dev/shm" "$MNT/dev/pts" "$MNT/dev" "$MNT/proc" "$MNT/sys" "$MNT/run" "$MNT/tmp"; do
    mountpoint -q "$mp" 2>/dev/null && umount -l "$mp" 2>/dev/null || true
done
sync
if mountpoint -q "$MNT"; then
    umount "$MNT" 2>/dev/null || {
        mount -o remount,ro "$MNT" 2>/dev/null || true
        umount -l "$MNT" 2>/dev/null || true
    }
fi
sync

echo "[3/3] Rebooting cleanly back to MosaicOS $(date)"
sync
setprop sys.powerctl reboot 2>/dev/null || true
sleep 2
/system/bin/reboot 2>/dev/null || true
