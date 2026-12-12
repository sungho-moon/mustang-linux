#!/system/bin/sh
BASE=/data/local/mustang-debian
IMG="$BASE/debian-arm64.ext4"

if [ -f "$IMG" ]; then
    echo "正在启动 Debian 13 + Phosh 120Hz..."
    setsid /system/bin/sh -c 'sleep 0.6; /data/local/mustang-debian/enter-debian.sh' </dev/null >/dev/null 2>&1 &
    echo "已触发后台切换（3-5秒内进入桌面，长按电源+音量下3秒可强制回安卓）"
    exit 0
fi

# Image not deployed yet: check if user already placed archive in /sdcard/Download/
FOUND=""
for cand in \
    /sdcard/Download/mustang-debian13-*.tar.gz.part00 \
    /sdcard/Download/mustang-debian13-*.tar.gz \
    /sdcard/Download/mustang-debian13-*.ext4.gz \
    /sdcard/Download/debian-arm64.ext4; do
    if [ -f "$cand" ]; then
        FOUND="$cand"
        break
    fi
done

if [ -n "$FOUND" ]; then
    echo "检测到镜像包: $FOUND"
    echo "正在后台自动部署（默认 32G 稀疏镜像，约 1-3 分钟，可在 WebUI 查看实时进度）..."
    setsid /data/local/mustang-debian/deploy-image.sh 32 "$FOUND" </dev/null >/dev/null 2>&1 &
    echo "部署完成后再次点击 Action 或在 WebUI 点击「一键进入 Debian 13」即可！"
else
    echo "尚未部署 Debian 13 镜像！"
    echo "请先将 mustang-debian13-full.tar.gz 下载到 /sdcard/Download/，"
    echo "然后打开本模块 WebUI 点击「一键部署」，或再次点击 Action。"
fi
