#!/bin/sh
# Auto-respawning Phoc + Phosh session supervisor inside Debian chroot.
# Prevents sudden Phoc crashes (experimental Vulkan renderer) from leaving
# the screen permanently black; stopped cleanly via /run/mustang-gui/phoc-stop.
set +e

export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/root
export LANG=zh_CN.UTF-8
export XDG_RUNTIME_DIR=/run/mustang-gui
export LIBSEAT_BACKEND=noop
export GDK_BACKEND=wayland
export QT_QPA_PLATFORM=wayland
export XDG_CURRENT_DESKTOP=Phosh:GNOME
export XDG_SESSION_TYPE=wayland
export LD_PRELOAD=/usr/local/lib/libforce_out0.so
export WLR_RENDERER=vulkan
export WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128
export WLR_NO_HARDWARE_CURSORS=1
export WLR_BACKENDS=drm,libinput

STOP_FLAG="/run/mustang-gui/phoc-stop"
rm -f "$STOP_FLAG"
trap 'touch "$STOP_FLAG"; pkill -x phoc 2>/dev/null || true; exit 0' INT TERM

while [ ! -e "$STOP_FLAG" ]; do
    rm -f /run/mustang-gui/wayland-0 /run/mustang-gui/wayland-0.lock \
          /run/mustang-gui/oled-blankd.fifo /run/mustang-gui/mustang-volumed.lock 2>/dev/null || true

    /usr/bin/taskset -c 2-7 /usr/bin/dbus-run-session -- /usr/bin/phoc -v -S -C /etc/phosh/phoc.ini \
        -E "bash -lc '[ -f /etc/mustang-zink.env ] && . /etc/mustang-zink.env; exec /usr/local/bin/mustang-phosh-entry.sh'"

    [ -e "$STOP_FLAG" ] && break
    echo "mustang-phoc-session: phoc exited unexpectedly at $(date), respawning in 1s..." >&2

    for p in phosh phosh-osk-stub phosh-osk-stub- feedbackd pipewire-pulse wireplumber pipewire gnome-keyring-daemon xdg-desktop-portal xdg-desktop-portal-gtk Xwayland openbox onboard; do
        pkill -x "$p" 2>/dev/null || true
    done
    for pid in $(ps -ef | awk '/mustang-(volumed|oled-blankd|brightnessd|edge-gestured|session-bridge)|pactl subscribe|steam-arm-phosh|steam-arm-osk-toggle/ && !/awk|mustang-phoc-session/ {print $2}'); do
        kill -9 "$pid" 2>/dev/null || true
    done
    for _s in /run/user/1000/wayland-0 /run/user/1000/pipewire-0 /run/user/1000/pipewire-0-manager /run/user/1000/pulse/native; do
        mountpoint -q "$_s" 2>/dev/null && umount -l "$_s" 2>/dev/null || true
    done
    sleep 1

    # Restore saved non-zero backlight on recovery
    SAVED_BL=2800
    if [ -r /var/lib/mustang-brightness.state ]; then
        _bl=$(tr -dc '0-9' < /var/lib/mustang-brightness.state 2>/dev/null)
        [ -n "$_bl" ] && [ "$_bl" -ge 250 ] && [ "$_bl" -le 16383 ] && SAVED_BL="$_bl"
    fi
    echo 0 > /sys/class/backlight/panel0-backlight/bl_power 2>/dev/null || true
    echo "$SAVED_BL" > /sys/class/backlight/panel0-backlight/brightness 2>/dev/null || true
done
