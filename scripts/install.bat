@echo off
setlocal enabledelayedexpansion
echo === Mustang Linux v2.0 Windows Installer ===
set SIZE_GB=%1
if "%SIZE_GB%"=="" set SIZE_GB=32
set ARCHIVE=%2

adb get-state >nul 2>&1 || (echo ERROR: Connect Pixel 10 Pro XL via USB ADB first. & exit /b 1)

if exist "%~dp0..\release-artifacts\Mustang-Linux-Launcher-v2.0.zip" (
    echo [1/3] Pushing KernelSU/Magisk launcher module...
    adb push "%~dp0..\release-artifacts\Mustang-Linux-Launcher-v2.0.zip" /sdcard/Download/Mustang-Linux-Launcher-v2.0.zip
    adb shell "su -c 'if command -v ksud >/dev/null 2>&1; then ksud module install /sdcard/Download/Mustang-Linux-Launcher-v2.0.zip; else echo Flash /sdcard/Download/Mustang-Linux-Launcher-v2.0.zip in Root Manager; fi'"
)

if not "%ARCHIVE%"=="" (
    if exist "%ARCHIVE%" (
        for %%F in ("%ARCHIVE%") do set BASENAME=%%~nxF
        echo [2/3] Pushing !BASENAME! to /sdcard/Download/...
        adb push "%ARCHIVE%" "/sdcard/Download/!BASENAME!"
        echo [3/3] Deploying %SIZE_GB% GB sparse ext4 + syncing local PowerVR drivers...
        adb shell "su -c '/data/local/mustang-debian/deploy-image.sh %SIZE_GB% /sdcard/Download/!BASENAME!'"
        adb shell "su -c 'cat /data/local/mustang-debian/deploy.log'"
    )
) else (
    echo Usage: install.bat 32 C:\path\to\mustang-debian13-full.tar.gz
)
echo === Done! Reboot once if module was freshly installed, then tap Enter Debian 13 in WebUI. ===
