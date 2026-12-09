#!/usr/bin/env python3
"""Native ARM64 Wayland + PowerVR GPU Chromium wrapper for unpacked Electron web games.

Launched from SteamLinuxRuntime_4-arm64/_v2-entry-point under Steam's reaper so Steam
tracks running state cleanly while avoiding FEX + Wine + SwiftShader CPU bottlenecks.
"""
import http.server
import os
import signal
import socketserver
import subprocess
import sys
import threading


class ThreadingHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass


def main():
    if len(sys.argv) < 3:
        sys.stderr.write("usage: steam-arm-electron-native.py <build_dir> <profile_dir>\n")
        return 2

    build_dir = sys.argv[1]
    profile_dir = sys.argv[2]
    os.makedirs(profile_dir, exist_ok=True)
    os.chdir(build_dir)

    httpd = ThreadingHTTPServer(("127.0.0.1", 0), QuietHandler)
    port = httpd.server_address[1]
    srv_thread = threading.Thread(target=httpd.serve_forever, daemon=True)
    srv_thread.start()

    env = os.environ.copy()
    env.pop("LIBGL_ALWAYS_SOFTWARE", None)
    env.pop("LD_PRELOAD", None)
    env["MESA_LOADER_DRIVER_OVERRIDE"] = "zink"
    env["GALLIUM_DRIVER"] = "zink"
    env["PVR_ICD_SYNC_SUBMIT"] = "0"
    env.setdefault("WAYLAND_DISPLAY", "wayland-0")
    uid = os.getuid()
    env.setdefault("XDG_RUNTIME_DIR", f"/run/user/{uid}")
    env.setdefault("PULSE_SERVER", f"unix:/run/user/{uid}/pulse/native")
    env.setdefault("MESA_SHADER_CACHE_DIR", "/home/mustang/.cache/mesa_shader_cache_db")
    env.setdefault("MESA_SHADER_CACHE_MAX_SIZE", "1G")

    cmd = [
        "/usr/bin/chromium",
        f"--user-data-dir={profile_dir}",
        f"--app=http://127.0.0.1:{port}/index.html",
        "--start-fullscreen",
        "--no-sandbox",
        "--test-type",
        "--ozone-platform=wayland",
        "--enable-features=UseOzonePlatform",
        "--disable-vulkan",
        "--use-gl=angle",
        "--use-angle=gles-egl",
        "--ignore-gpu-blocklist",
        "--enable-gpu-rasterization",
        "--password-store=basic",
        "--autoplay-policy=no-user-gesture-required",
    ]

    proc = subprocess.Popen(cmd, env=env)

    def _forward_term(signum, _frame):
        try:
            proc.terminate()
        except OSError:
            pass

    signal.signal(signal.SIGTERM, _forward_term)
    signal.signal(signal.SIGINT, _forward_term)

    try:
        rc = proc.wait()
    finally:
        httpd.shutdown()
        httpd.server_close()
    return rc


if __name__ == "__main__":
    sys.exit(main())
