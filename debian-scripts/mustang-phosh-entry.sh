#!/bin/bash
export HOME=/root
export GTK_THEME=Adwaita:dark
chmod 0666 /dev/dri/renderD128 /dev/dri/card0 /dev/dma_heap/system /dev/dma_heap/system-uncached /dev/uinput 2>/dev/null || true
dbus-update-activation-environment MESA_LOADER_DRIVER_OVERRIDE GALLIUM_DRIVER PVR_ICD_SYNC_SUBMIT MESA_SHADER_CACHE_DIR GSK_RENDERER GDK_BACKEND QT_QPA_PLATFORM QTWEBENGINE_CHROMIUM_FLAGS ELECTRON_OZONE_PLATFORM_HINT CHROMIUM_USER_FLAGS GTK_THEME 2>/dev/null || true
gsettings set org.gnome.desktop.session idle-delay 0 2>/dev/null || true
gsettings set org.gnome.settings-daemon.plugins.power idle-dim false 2>/dev/null || true
gsettings set org.gnome.settings-daemon.plugins.power sleep-inactive-ac-type "nothing" 2>/dev/null || true
gsettings set org.gnome.settings-daemon.plugins.power sleep-inactive-battery-type "nothing" 2>/dev/null || true
gsettings set org.gnome.settings-daemon.plugins.power power-button-action "nothing" 2>/dev/null || true
gsettings set org.gnome.desktop.screensaver lock-enabled false 2>/dev/null || true
gsettings set org.gnome.desktop.interface color-scheme 'prefer-dark' 2>/dev/null || true
gsettings set org.gnome.desktop.interface gtk-theme 'Adwaita-dark' 2>/dev/null || true
gsettings set org.gnome.desktop.interface icon-theme 'Papirus-Dark' 2>/dev/null || true
gsettings set org.gnome.desktop.interface font-name 'Noto Sans CJK SC 11' 2>/dev/null || true
gsettings set org.gnome.desktop.interface document-font-name 'Noto Sans CJK SC 11' 2>/dev/null || true
gsettings set org.gnome.desktop.interface clock-show-weekday true 2>/dev/null || true
gsettings set org.gnome.desktop.interface show-battery-percentage true 2>/dev/null || true
gsettings set org.gnome.desktop.background picture-uri 'file:///usr/share/backgrounds/mustang-aurora.png' 2>/dev/null || true
gsettings set org.gnome.desktop.background picture-uri-dark 'file:///usr/share/backgrounds/mustang-aurora.png' 2>/dev/null || true
gsettings set org.gnome.desktop.background picture-options 'zoom' 2>/dev/null || true
gsettings set org.gnome.desktop.screensaver picture-uri 'file:///usr/share/backgrounds/mustang-aurora.png' 2>/dev/null || true
gsettings set sm.puri.phosh favorites "[\"chromium.desktop\", \"org.gnome.Nautilus.desktop\", \"wechat.desktop\", \"foot.desktop\", \"org.gnome.Settings.desktop\", \"return-android.desktop\"]" 2>/dev/null || true
gsettings set sm.puri.phosh.plugins quick-settings "['caffeine-quick-setting', 'night-light-quick-setting']" 2>/dev/null || true
gsettings set sm.puri.phoc scale-to-fit true 2>/dev/null || true
gsettings set sm.puri.phosh.osk completion-mode "['manual', 'hint']" 2>/dev/null || true
gsettings set sm.puri.phosh.osk ignore-hw-keyboards true 2>/dev/null || true
gsettings set sm.puri.phosh osk-unfold-delay 0.5 2>/dev/null || true
gsettings set sm.puri.phosh.osk.Completers default 'pipe' 2>/dev/null || true
gsettings set sm.puri.phosh.osk.Completers.Pipe command '/usr/local/bin/mustang-pinyin-completer' 2>/dev/null || true
gsettings set org.gnome.desktop.input-sources sources "[('xkb', 'us')]" 2>/dev/null || true
setsid /usr/local/bin/mustang-brightnessd.py </dev/null >/tmp/brightnessd.log 2>&1 &
setsid /usr/local/bin/mustang-oled-blankd.py </dev/null >/tmp/oled-blankd.log 2>&1 &
setsid /usr/local/bin/mustang-edge-gestured.py </dev/null >/tmp/edge-gestured.log 2>&1 &
setsid /usr/bin/pipewire </dev/null >/tmp/pipewire.log 2>&1 &
sleep 0.5
setsid /usr/bin/wireplumber </dev/null >/tmp/wireplumber.log 2>&1 &
setsid /usr/bin/pipewire-pulse </dev/null >/tmp/pipewire-pulse.log 2>&1 &
setsid /usr/local/bin/mustang-volumed.sh </dev/null >/tmp/volumed.log 2>&1 &
setsid /usr/libexec/feedbackd </dev/null >/tmp/feedbackd.log 2>&1 &
setsid env POS_DEBUG=force-completion MUSTANG_OSK_HEIGHT=276 MUSTANG_OSK_BOTTOM_CHIN=44 LD_PRELOAD="/usr/local/lib/libmustang_osk_tune.so${LD_PRELOAD:+:$LD_PRELOAD}" /usr/local/bin/phosh-osk-stub-tall </dev/null >/tmp/phosh-osk-stub.log 2>&1 &
setsid /usr/local/bin/mustang-session-bridge.py </dev/null >/tmp/session-bridge.log 2>&1 &
sleep 0.2
exec /usr/libexec/phosh --unlocked
