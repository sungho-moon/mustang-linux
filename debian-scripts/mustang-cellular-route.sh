#!/bin/sh
# Enable/disable/refresh automatic cellular (rmnet*) fallback routing below Wi-Fi (table main).
# Uses numeric routing table IDs from `ip rule show` so it works inside Debian chroot without Android rt_tables.
ACTION="${1:-enable}"
DISABLE_FLAG="/run/mustang-gui/cellular-data-disabled"

if [ "$ACTION" = "disable" ]; then
    mkdir -p /run/mustang-gui 2>/dev/null || true
    touch "$DISABLE_FLAG" 2>/dev/null || true
    while ip rule show | grep -q "^200:"; do ip rule del pref 200 2>/dev/null || break; done
    while ip -6 rule show | grep -q "^200:"; do ip -6 rule del pref 200 2>/dev/null || break; done
    echo "cellular-route: disabled"
    exit 0
fi

if [ "$ACTION" = "refresh" ] && [ -f "$DISABLE_FLAG" ]; then
    while ip rule show | grep -q "^200:"; do ip rule del pref 200 2>/dev/null || break; done
    while ip -6 rule show | grep -q "^200:"; do ip -6 rule del pref 200 2>/dev/null || break; done
    echo "cellular-route: kept disabled"
    exit 0
fi

rm -f "$DISABLE_FLAG" 2>/dev/null || true

# Never let dummy wwan0 hijack default route in main table
ip route del default dev wwan0 2>/dev/null || true
ip -6 route del default dev wwan0 2>/dev/null || true

ip rule show | grep -q "100:.*lookup main" || ip rule add pref 100 lookup main 2>/dev/null || true
ip -6 rule show | grep -q "100:.*lookup main" || ip -6 rule add pref 100 lookup main 2>/dev/null || true

while ip rule show | grep -q "^200:"; do ip rule del pref 200 2>/dev/null || break; done
while ip -6 rule show | grep -q "^200:"; do ip -6 rule del pref 200 2>/dev/null || break; done

find_table_for_dev() {
    # Extract numeric table from Android rule: "11000: from all iif lo oif rmnet1 uidrange 0-0 lookup 1015"
    ip "$1" rule show 2>/dev/null | awk -v d="$2" '{
        for (i=1; i<=NF; i++) {
            if ($i == "oif" && $(i+1) == d) {
                for (j=1; j<=NF; j++) if ($j == "lookup") { print $(j+1); exit }
            }
        }
    }'
}

V4_DEV=""
V4_TBL=""
for dev in $(ip -o -4 addr show up 2>/dev/null | awk '$2 ~ /^rmnet/ {print $2}' | sort -u); do
    tbl=$(find_table_for_dev -4 "$dev")
    if [ -n "$tbl" ] && ip route show table "$tbl" 2>/dev/null | grep -q "^default "; then
        V4_DEV="$dev"
        V4_TBL="$tbl"
        ip rule add pref 200 lookup "$tbl" 2>/dev/null || true
        break
    fi
done

V6_DEV=""
V6_TBL=""
for dev in $(ip -o -6 addr show up scope global 2>/dev/null | awk '$2 ~ /^rmnet/ {print $2}' | sort -u); do
    tbl=$(find_table_for_dev -6 "$dev")
    if [ -n "$tbl" ] && ip -6 route show table "$tbl" 2>/dev/null | grep -q "^default "; then
        MTU=$(cat "/sys/class/net/$dev/mtu" 2>/dev/null || echo 1500)
        if [ "$MTU" -ge 1400 ]; then
            V6_DEV="$dev"
            V6_TBL="$tbl"
            break
        elif [ -z "$V6_DEV" ]; then
            V6_DEV="$dev"
            V6_TBL="$tbl"
        fi
    fi
done
[ -n "$V6_TBL" ] && ip -6 rule add pref 200 lookup "$V6_TBL" 2>/dev/null || true

# Ensure resolv.conf always has valid DNS when Wi-Fi is disconnected
if [ ! -s /etc/resolv.conf ] || ! grep -q "^nameserver " /etc/resolv.conf 2>/dev/null; then
    printf "nameserver 223.5.5.5\nnameserver 119.29.29.29\nnameserver 8.8.8.8\n" > /run/resolv.conf 2>/dev/null || true
fi

echo "cellular-route: enabled (v4=${V4_DEV:-none}[tbl=${V4_TBL:-none}], v6=${V6_DEV:-none}[tbl=${V6_TBL:-none}])"
