#!/system/bin/sh
# Atomically apply Mustang Linux open-source overlay (ICD, shims, daemons, configs)
# into mounted Debian rootfs when the KernelSU/Magisk module overlay version advances.
set +e

BASE=/data/local/mustang-debian
MNT="${1:-$BASE/mnt}"
FORCE=0
[ "$2" = "--force" ] && FORCE=1
[ "$1" = "--force" ] && { FORCE=1; MNT="$BASE/mnt"; }

ARCHIVE="$BASE/overlay.tar.gz"
VER_SRC="$BASE/overlay-version"
VER_DST="$MNT/etc/mustang-overlay-version"

[ -f "$ARCHIVE" ] || exit 0

SRC_VER="$(cat "$VER_SRC" 2>/dev/null || echo v2.0)"
DST_VER="$(cat "$VER_DST" 2>/dev/null || echo none)"

if [ "$FORCE" != "1" ] && [ "$SRC_VER" = "$DST_VER" ]; then
    exit 0
fi

echo "[mustang-overlay] Applying overlay $DST_VER -> $SRC_VER into $MNT ..."
STAGE="$MNT/tmp/.mustang-overlay-stage"
rm -rf "$STAGE"
mkdir -p "$STAGE"

if ! tar -xzf "$ARCHIVE" -C "$STAGE" 2>/dev/null; then
    echo "[mustang-overlay] ERROR: failed to extract $ARCHIVE" >&2
    rm -rf "$STAGE"
    exit 1
fi

# Atomic install helper (prevents SIGBUS when replacing live .so or binaries on ext4)
install_tree() {
    src_root="$1"
    dst_root="$2"
    [ -d "$src_root" ] || return 0
    (cd "$src_root" && find . -type d) | while read -r d; do
        mkdir -p "$dst_root/$d"
    done
    (cd "$src_root" && find . -type f -o -type l) | while read -r f; do
        src="$src_root/$f"
        dst="$dst_root/$f"
        if [ -L "$src" ]; then
            cp -af "$src" "${dst}.new" && mv -f "${dst}.new" "$dst"
        else
            cp -f "$src" "${dst}.new" || continue
            [ -x "$src" ] && chmod 755 "${dst}.new" || chmod 644 "${dst}.new"
            mv -f "${dst}.new" "$dst"
        fi
    done
}

install_tree "$STAGE" "$MNT"
rm -rf "$STAGE"

# Ensure reboot symlink points to safe mustang-return-android
mkdir -p "$MNT/usr/local/sbin"
ln -sf /usr/local/bin/mustang-return-android "$MNT/usr/local/sbin/reboot"

printf '%s\n' "$SRC_VER" > "$VER_DST"
sync
echo "[mustang-overlay] Applied $SRC_VER successfully."
exit 0
