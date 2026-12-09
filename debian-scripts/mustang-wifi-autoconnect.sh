#!/bin/sh
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export LANG=zh_CN.UTF-8
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/dbus/system_bus_socket

CHANGED=0
for f in /etc/NetworkManager/system-connections/*.nmconnection; do
    [ -f "$f" ] || continue
    if grep -q '^permissions=user:' "$f" 2>/dev/null; then
        sed -i '/^permissions=user:/d' "$f"
        CHANGED=1
    fi
done
[ "$CHANGED" = "1" ] && /usr/bin/nmcli connection reload >/dev/null 2>&1 || true

/usr/bin/nmcli radio wifi on >/dev/null 2>&1 || true
/usr/bin/nmcli device set wlan0 managed yes >/dev/null 2>&1 || true
/usr/bin/nmcli device set wlan0 autoconnect yes >/dev/null 2>&1 || true

sleep 1.5
/usr/bin/nmcli device wifi rescan ifname wlan0 >/dev/null 2>&1 || true
i=0
while [ "$i" -lt 8 ]; do
    ST=$(/usr/bin/nmcli -t -f DEVICE,STATE device status 2>/dev/null | awk -F: '$1=="wlan0"{print $2}')
    case "$ST" in
        connected|connecting*) exit 0 ;;
        disconnected)
            /usr/bin/nmcli device connect wlan0 >/dev/null 2>&1 && exit 0
            ;;
    esac
    sleep 1
    i=$((i + 1))
done
