#!/bin/sh
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/mustang-gui}"
STATE="/var/lib/mustang-volume.state"
LOCK="${XDG_RUNTIME_DIR}/mustang-volumed.lock"
TARGET_SINK="mustang-aoc-speaker"

# Single-instance guard so concurrent restarts never race on STATE
exec 9>"$LOCK"
flock -n 9 || exit 0

trap 'kill 0 2>/dev/null || true; exit 0' INT TERM

# Wait until PipeWire + WirePlumber + pipewire-pulse have bound the real speaker sink
i=0; READY=0; SINK=""
while [ "$i" -lt 65 ]; do
    SINK=$(/usr/bin/pactl get-default-sink 2>/dev/null || true)
    OUT=$(/usr/bin/wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null || true)
    if [ "$SINK" = "$TARGET_SINK" ] && echo "$OUT" | grep -q "^Volume:"; then
        READY=1; break
    fi
    # Fallback after 10s if another valid sink (e.g. USB-C DAC) is default
    if [ "$i" -ge 33 ] && [ -n "$SINK" ] && [ "$SINK" != "auto_null" ] && echo "$OUT" | grep -q "^Volume:"; then
        READY=1; break
    fi
    sleep 0.3; i=$((i + 1))
done
[ "$READY" = "1" ] || exit 0

VOL="0.40"; MUTE="0"
if [ -r "$STATE" ]; then
    read -r S_VOL S_MUTE < "$STATE"
    case "$S_VOL" in 0.*|1.0|1.00|1) VOL="$S_VOL" ;; esac
    case "$S_MUTE" in 0|1) MUTE="$S_MUTE" ;; esac
fi

apply_saved() {
    /usr/bin/wpctl set-volume @DEFAULT_AUDIO_SINK@ "$VOL" >/dev/null 2>&1 || true
    /usr/bin/wpctl set-mute @DEFAULT_AUDIO_SINK@ "$MUTE" >/dev/null 2>&1 || true
}

# libpipewire-module-pipe-tunnel starts in "suspended" with unnegotiated DSP
# Format/PortConfig, ignoring Props volume changes (reporting 1.00 / 100%)
# until the first stream activates it. Prime with 50ms of muted silence once
# so audioconvert initializes and honors the saved volume immediately on boot.
/usr/bin/wpctl set-mute @DEFAULT_AUDIO_SINK@ 1 >/dev/null 2>&1 || true
/usr/bin/wpctl set-volume @DEFAULT_AUDIO_SINK@ "$VOL" >/dev/null 2>&1 || true
dd if=/dev/zero bs=9600 count=1 2>/dev/null | \
    /usr/bin/paplay --raw --device="$SINK" --format=s16le --rate=48000 --channels=2 >/dev/null 2>&1 || true

# Re-apply across the WirePlumber / Phosh initial settle window so nothing
# clobbers the restored volume or mute state.
apply_saved
sleep 0.8
apply_saved
sleep 1.2
apply_saved
OBS=$(/usr/bin/wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null || true)
echo "mustang-volumed: restored vol=${VOL} mute=${MUTE} sink=${SINK} actual=[${OBS}]"

save_state() {
    CUR_SINK=$(/usr/bin/pactl get-default-sink 2>/dev/null || true)
    [ "$CUR_SINK" = "auto_null" ] && return
    OUT=$(/usr/bin/wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null) || return
    V=$(echo "$OUT" | awk '{print $2}')
    case "$V" in 0.*|1.0|1.00|1) ;; *) return ;; esac
    if echo "$OUT" | grep -q "MUTED"; then M=1; else M=0; fi
    printf '%s %s\n' "$V" "$M" > "${STATE}.tmp" && mv -f "${STATE}.tmp" "$STATE"
}

while true; do
    /usr/bin/pactl subscribe 2>/dev/null | while IFS= read -r line; do
        case "$line" in *"Event 'change' on sink "*) save_state ;; esac
    done
    sleep 2
done
