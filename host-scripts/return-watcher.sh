#!/system/bin/sh
# Host-side (Android namespace) zero-CPU FIFO watcher that executes return-android.sh
# when triggered from inside Debian chroot (desktop icon or Power+VolDown 3s combo).
set +e
FIFO=/data/local/mustang-debian/mnt/run/mustang-gui/return-android.fifo
mkdir -p /data/local/mustang-debian/mnt/run/mustang-gui
rm -f "$FIFO"
mkfifo "$FIFO"
chmod 666 "$FIFO"

while true; do
    if read -r cmd < "$FIFO"; then
        case "$cmd" in
            return*|reboot*)
                /data/local/mustang-debian/return-android.sh reboot > /data/local/mustang-debian/return.log 2>&1
                exit 0
                ;;
            poweroff*|shutdown*)
                /data/local/mustang-debian/return-android.sh poweroff > /data/local/mustang-debian/return.log 2>&1
                exit 0
                ;;
        esac
    else
        sleep 0.2
    fi
done
