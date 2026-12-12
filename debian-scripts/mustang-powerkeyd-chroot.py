#!/usr/bin/env python3
"""Mustang Linux Unified Power, Touch-Boost & Adaptive Game Scheduler (v11).

Responsibilities:
- Safe OLED sleep/wake via power button (blanker + GUI/X11/game SIGSTOP freezer + low-power cap)
- Hardware volume keys (PipeWire wpctl) & Power+VolDown 3s emergency return to Android
- Passive uinput dummy pointer (WL_SEAT_CAPABILITY_POINTER)
- Unified 5-state DVFS + process scheduler (zero external gameboostd race):
    SLEEP | POWERSAVE | DESKTOP_IDLE | DESKTOP_BOOST | GAME (COOL/WARM/HOT + GPU/CPU bound)
- Multi-signal game detection with hysteresis:
    1) SteamAppId / STEAM_COMPAT_APP_ID environment (excluding Wine/Steam helper daemons)
    2) Known native Linux games & emulators + active non-Steam Wine/FEX .exe games
    3) Hardware GPU busy % (uid_time_in_state) + high GPU clock fallback for unknown 3D apps
- Thermal-aware & GPU-bottleneck-aware tuning:
    - Keeps 200c0780.dsufreq in native 'powersave' (dynamic 115M..2188M) instead of locking 2.18GHz
    - Resets vote_manager/soft_min_freq on DSU (115M) and GPU (198M)
    - Adds mid-tier memory/fabric bus floors in GAME mode (COOL/WARM) for 1% low stability
    - Preserves CPU thermal headroom for GPU when GPU-bound or warming up
    - Per-tier CPU affinity / nice / uclamp: protects phoc + Xwayland (cpu2-6), boosts game
      processes (cpu2-7), isolates background daemons & throttles steamwebhelper (cpu0-1) during games
- Live profile override via /run/mustang-gui/perf-profile (auto|game|balanced|powersave) + SIGUSR2
- Live telemetry snapshot at /run/mustang-gui/perf-state.json
"""
import ctypes
import fcntl
import glob
import json
import os
import select
import signal
import struct
import subprocess
import time

EV_SYN = 0x00
EV_KEY = 0x01
EV_REL = 0x02
REL_X = 0x00
REL_Y = 0x01
BTN_LEFT = 0x110
BTN_RIGHT = 0x111
KEY_VOLUMEDOWN = 114
KEY_VOLUMEUP = 115
KEY_POWER = 116
EVENT_FMT = "<qqHHi"
EVENT_SIZE = struct.calcsize(EVENT_FMT)
EVIOCGRAB = 0x40044590

UI_DEV_CREATE = 0x5501
UI_DEV_DESTROY = 0x5502
UI_DEV_SETUP = 0x405C5503
UI_SET_EVBIT = 0x40045564
UI_SET_KEYBIT = 0x40045565
UI_SET_RELBIT = 0x40045566

BL_PATH = "/sys/class/backlight/panel0-backlight"
GTI_PATH = "/sys/devices/virtual/goog_touch_interface/gti.0"
DSU_DEVFREQ = "/sys/class/devfreq/200c0780.dsufreq"
GPU_DEVFREQ = "/sys/class/devfreq/34f00000.gpu0"
GPU_UID_TIME = f"{GPU_DEVFREQ}/device/uid_time_in_state"
GPU_THERMAL_MAX = f"{GPU_DEVFREQ}/vote_manager/thermal_max_freq"

RETURN_FIFO = "/run/mustang-gui/return-android.fifo"
GAME_MODE_FLAG = "/run/mustang-gui/game-mode.active"
PERF_PROFILE_FILE = "/run/mustang-gui/perf-profile"
PERF_STATE_FILE = "/run/mustang-gui/perf-state.json"

DEVFREQ_DOMAINS = (
    "dpu_freq",
    "fabrt_freq",
    "fabhbw_freq",
    "memss_freq",
    "gmc_freq",
    "irm_gmc_freq",
    "fabmed_freq",
    "fabsyss_freq",
)

IDLE_DEVFREQ_TARGET = {d: "0" for d in DEVFREQ_DOMAINS}

BOOST_DEVFREQ_TARGET = {
    "dpu_freq": "343000000",
    "fabrt_freq": "267000000",
    "fabhbw_freq": "333000000",
    "memss_freq": "466000000",
    "gmc_freq": "1536000000",
    "irm_gmc_freq": "1536000000",
    "fabmed_freq": "267000000",
    "fabsyss_freq": "200000000",
}

GAME_COOL_DEVFREQ_TARGET = {
    "dpu_freq": "343000000",
    "fabrt_freq": "200000000",
    "fabhbw_freq": "333000000",
    "memss_freq": "466000000",
    "gmc_freq": "1536000000",
    "irm_gmc_freq": "1536000000",
    "fabmed_freq": "267000000",
    "fabsyss_freq": "200000000",
}

GAME_WARM_DEVFREQ_TARGET = {
    "dpu_freq": "267000000",
    "fabrt_freq": "0",
    "fabhbw_freq": "240000000",
    "memss_freq": "333000000",
    "gmc_freq": "998000000",
    "irm_gmc_freq": "998000000",
    "fabmed_freq": "0",
    "fabsyss_freq": "0",
}

GAME_HOT_DEVFREQ_TARGET = {d: "0" for d in DEVFREQ_DOMAINS}

# Pure background system daemons isolated to little cluster (cpu0-1) + uclamp_max=256
# (Audio daemons pipewire/wireplumber/mustang-aoc-* are intentionally excluded to avoid XRUNs)
BG_DAEMON_PROCS = frozenset((
    "NetworkManager",
    "wpa_supplicant",
    "upowerd",
    "polkitd",
    "systemd-udevd",
    "dbus-daemon",
    "mustang-mm-brid",
    "mustang-brightn",
    "mustang-pinyind",
    "mustang-session",
    "mustang-gameboo",
    "mustang-edge-ge",
    "ananicy-cpp",
))

# Shell/system Wayland processes excluded from foreground app uclamp boost
SHELL_WAYLAND_PROCS = frozenset((
    "phoc",
    "sway",
    "Hyprland",
    "lisgd",
    "phosh",
    "phosh-osk-stub",
    "phosh-osk-stub-",
    "squeekboard",
    "wvkbd-mobintl",
    "waybar",
    "swaybg",
    "mako",
    "wofi",
    "feedbackd",
    "mustang-oled-bl",
    "xdg-desktop-por",
    "dbus-run-sessio",
    "pactl",
    "mustang-volumed",
    "wpctl",
    "pipewire",
    "pipewire-pulse",
    "wireplumber",
    "mustang-aoc-aud",
    "mustang-aoc-mic",
    "Xwayland",
    "openbox",
    "bash",
    "sh",
))

FREEZE_EXTRA_PROCS = frozenset((
    "phoc",
    "sway",
    "Hyprland",
    "Xwayland",
    "lisgd",
    "phosh",
    "phosh-osk-stub",
    "phosh-osk-stub-",
    "squeekboard",
    "wvkbd-mobintl",
    "waybar",
    "chromium",
    "wechat",
    "WeChatAppEx",
    "nautilus",
    "gnome-control-c",
    "FlClash",
))

NEVER_FREEZE_PROCS = frozenset((
    "mustang-oled-bl",
    "mustang-powerke",
    "mustang-haptics",
    "mustang-brightn",
    "mustang-mm-brid",
    "mustang-pinyind",
    "mustang-session",
    "mustang-gameboo",
    "mustang-edge-ge",
    "mustang-aoc-aud",
    "mustang-aoc-mic",
    "pipewire",
    "pipewire-pulse",
    "wireplumber",
    "mustang-volumed",
    "pactl",
    "wpctl",
    "dbus-daemon",
    "dbus-run-sessio",
    "NetworkManager",
    "wpa_supplicant",
    "upowerd",
    "polkitd",
    "systemd-udevd",
    "ananicy-cpp",
    "adb",
    "adbd",
    "sshd",
))

# Wine / Proton / Steam runtime helper executables that must NEVER trigger game mode by themselves
NON_GAME_HELPERS = frozenset((
    "wineserver",
    "services.exe",
    "winedevice.exe",
    "plugplay.exe",
    "svchost.exe",
    "rpcss.exe",
    "explorer.exe",
    "tabtip.exe",
    "conhost.exe",
    "start.exe",
    "rundll32.exe",
    "msiexec.exe",
    "regedit.exe",
    "wineboot.exe",
    "winecfg.exe",
    "winemenubuilder.exe",
    "winebrowser.exe",
    "iexplore.exe",
    "notepad.exe",
    "cmd.exe",
    "steam.exe",
    "steamwebhelper.exe",
    "steamerrorreporter.exe",
    "crashhandler.exe",
    "crashreportclient.exe",
    "vcredist_x64.exe",
    "vcredist_x86.exe",
    "vc_redist.x64.exe",
    "vc_redist.x86.exe",
    "dxsetup.exe",
    "steam",
    "steamwebhelper",
    "steamerrorreporter",
    "gldriverquery",
    "vulkandriverquery",
    "fossilize_replay",
    "reaper",
    "proton",
    "pressure-vessel-wrap",
    "pressure-vessel-adverb",
    "pv-adverb",
    "srt-bwrap",
    "bwrap",
    "steam-runtime-launcher-service",
    "steam-runtime-supervisor",
    "xwayland",
    "openbox",
    "phoc",
    "phosh",
    "sh",
    "bash",
    "dash",
    "python",
    "python3",
    "env",
    "sleep",
    "cat",
    "grep",
    "awk",
    "sed",
    "zenity",
    "yad",
))

# Known native Linux games, emulators & 3D benchmarks (lowercased comm/exe basename prefixes)
KNOWN_NATIVE_GAMES = frozenset((
    "ppsspp",
    "ppssppsdl",
    "ppssppqt",
    "retroarch",
    "dolphin-emu",
    "dolphin-emu-nogui",
    "duckstation-qt",
    "duckstation-nogui",
    "pcsx2-qt",
    "rpcs3",
    "yuzu",
    "suyu",
    "eden",
    "citron",
    "ryujinx",
    "cemu",
    "azahar",
    "lime3ds",
    "melonds",
    "mgba-qt",
    "flycast",
    "xemu",
    "scummvm",
    "gzdoom",
    "eduke32",
    "openmw",
    "minetest",
    "luanti",
    "supertuxkart",
    "xonotic-sdl",
    "xonotic-glx",
    "pyrogenesis",
    "vkquake",
    "quakespasm",
    "vkcube",
    "vkcubepp",
    "glmark2",
    "glmark2-wayland",
    "glmark2-es2-wayland",
))

# Non-game GPU-heavy apps excluded from unknown-3D GPU fallback detection
GPU_FALLBACK_EXCLUDE = frozenset((
    "phoc",
    "phosh",
    "sway",
    "hyprland",
    "xwayland",
    "chromium",
    "chrome",
    "firefox",
    "firefox-esr",
    "mpv",
    "vlc",
    "ffmpeg",
    "wechat",
    "wechatappex",
    "steamwebhelper",
    "steam",
    "nautilus",
    "gnome-control-c",
    "flclash",
))

BOOST_HOLD_SEC = 1.5
COMBO_HOLD_SEC = 3.0
GAME_SCAN_INTERVAL = 2.0
ENTER_EXPLICIT_STREAK = 2
ENTER_GPU_STREAK = 3
EXIT_MISS_STREAK = 3

SYS_SCHED_SETATTR = 274  # aarch64
UCLAMP_FLAGS = 0x08 | 0x10 | 0x20 | 0x40  # KEEP_POLICY|KEEP_PARAMS|UTIL_CLAMP_MIN|UTIL_CLAMP_MAX

libc = ctypes.CDLL("libc.so.6", use_errno=True)

saved_brightness = 2800
try:
    _sbl = int(open("/var/lib/mustang-brightness.state").read().strip())
    if 250 <= _sbl <= 16383:
        saved_brightness = _sbl
except Exception:
    pass

screen_on = True
running = True
perf_state = None  # "SLEEP" | "POWERSAVE" | "DESKTOP_IDLE" | "DESKTOP_BOOST" | "GAME"
perf_substate = None  # e.g. "COOL:cpu", "COOL:gpu", "WARM", "HOT"
perf_profile = "auto"  # "auto" | "game" | "balanced" | "powersave"
thermal_tier = "COOL"  # "COOL" | "WARM" | "HOT"
boost_until = 0.0
boost_req_flag = False
profile_reload_flag = False

frozen_pids = []
boosted_pids = set()
tuned_bg_pids = set()
tuned_game_pids = set()
throttled_helper_pids = set()
phoc_tuned_pid = 0
xwayland_tuned_pid = 0
xwayland_game_mode = False
last_cpu_ticks = {}

# Game detector state
game_active = False
game_enter_streak = 0
game_miss_streak = 0
active_game_pids = set()
active_game_names = []
active_game_reason = ""

# GPU & thermal telemetry state
prev_gpu_active_ms = None
prev_gpu_sample_ts = 0.0
last_gpu_busy_pct = 0.0
last_gpu_cur_mhz = 0
last_gpu_throt = False
last_batt_c = 0.0
last_soc_c = 0.0

devfreq_cache = {}
cpu_policies = {}  # policy_num -> dict(max_path, mx, sleep_cap, warm_cap, hot_cap, pmu_path, rt_path, rt_nom)
thermal_paths = {}  # "battery" / "soc_therm" -> sysfs temp path


def on_sig(s, f):
    global running
    running = False


def on_usr1(s, f):
    global boost_req_flag
    boost_req_flag = True


def on_usr2(s, f):
    global profile_reload_flag
    profile_reload_flag = True


def write_sysfs(path, val):
    try:
        with open(path, "w") as f:
            f.write(str(val))
    except OSError:
        pass


def read_int(path, default=0):
    try:
        return int(open(path).read().strip())
    except (OSError, ValueError):
        return default


def read_str(path, default=""):
    try:
        return open(path).read().strip()
    except OSError:
        return default


def list_tids(pid):
    tids = []
    try:
        for t in os.listdir(f"/proc/{pid}/task"):
            if t.isdigit():
                tids.append(int(t))
    except OSError:
        pass
    return tids or [int(pid)]


def set_uclamp(tid, umin, umax=1024):
    try:
        attr = struct.pack("<IIQiIQQQII", 56, 0, UCLAMP_FLAGS, 0, 0, 0, 0, 0, int(umin), int(umax))
        libc.syscall(SYS_SCHED_SETATTR, int(tid), attr, 0)
    except Exception:
        pass


def set_uclamp_proc(pid, umin, umax=1024):
    for tid in list_tids(pid):
        set_uclamp(tid, umin, umax)


def set_affinity_proc(pid, cpus):
    for tid in list_tids(pid):
        try:
            os.sched_setaffinity(tid, cpus)
        except OSError:
            pass


def set_nice_proc(pid, prio):
    for tid in list_tids(pid):
        try:
            os.setpriority(os.PRIO_PROCESS, tid, prio)
        except OSError:
            pass


def read_proc_ticks(pid):
    try:
        parts = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
        return int(parts[11]) + int(parts[12])
    except (OSError, ValueError, IndexError):
        return 0


def read_perf_profile():
    val = read_str(PERF_PROFILE_FILE, "auto").lower()
    if val in ("auto", "game", "balanced", "powersave"):
        return val
    return "auto"


def write_perf_state_snapshot():
    snap = {
        "ts": int(time.time()),
        "profile": perf_profile,
        "state": perf_state,
        "substate": perf_substate,
        "thermal_tier": thermal_tier,
        "screen_on": screen_on,
        "game_active": game_active,
        "game_reason": active_game_reason,
        "game_pids": sorted(active_game_pids),
        "game_names": active_game_names[:6],
        "gpu_busy_pct": round(last_gpu_busy_pct, 1),
        "gpu_cur_mhz": last_gpu_cur_mhz,
        "gpu_throttled": last_gpu_throt,
        "battery_c": round(last_batt_c, 1),
        "soc_c": round(last_soc_c, 1),
    }
    try:
        tmp = PERF_STATE_FILE + ".tmp"
        with open(tmp, "w") as f:
            json.dump(snap, f, indent=2)
            f.write("\n")
        os.replace(tmp, PERF_STATE_FILE)
    except OSError:
        pass


def pick_closest_freq(avail, target_khz):
    return str(min(avail, key=lambda f: abs(f - target_khz)))


def init_dvfs_cache():
    for d in DEVFREQ_DOMAINS:
        base = f"/sys/class/devfreq/{d}"
        if not os.path.isdir(base):
            continue
        try:
            avail = open(f"{base}/available_frequencies").read().split()
            if not avail:
                continue

            def _pick(table, fallback="0"):
                t = table.get(d, fallback)
                if t == "0" or t in avail:
                    return t
                try:
                    ti = int(t)
                    return str(min((int(x) for x in avail), key=lambda f: abs(f - ti)))
                except ValueError:
                    return fallback

            devfreq_cache[d] = {
                "path": f"{base}/min_freq",
                "sleep": "0",
                "idle": _pick(IDLE_DEVFREQ_TARGET, "0"),
                "boost": _pick(BOOST_DEVFREQ_TARGET, avail[len(avail) // 2]),
                "game_cool": _pick(GAME_COOL_DEVFREQ_TARGET, "0"),
                "game_warm": _pick(GAME_WARM_DEVFREQ_TARGET, "0"),
                "game_hot": _pick(GAME_HOT_DEVFREQ_TARGET, "0"),
            }
        except OSError:
            pass

    for pol in sorted(glob.glob("/sys/devices/system/cpu/cpufreq/policy*")):
        try:
            pnum = int(pol.rsplit("policy", 1)[1])
            avail = [int(x) for x in open(f"{pol}/scaling_available_frequencies").read().split()]
            mx = open(f"{pol}/cpuinfo_max_freq").read().strip()
            sleep_target = 700000 if pnum == 0 else 533000
            if pnum == 0:
                warm_cap = mx
                hot_cap = pick_closest_freq(avail, 1766000)
            elif pnum in (2, 5):
                warm_cap = mx
                hot_cap = pick_closest_freq(avail, 2284000)
            else:
                warm_cap = pick_closest_freq(avail, 2937000)
                hot_cap = pick_closest_freq(avail, 2457000)
            rt_nom = read_str(f"{pol}/sched_pixel/response_time_ms_nom", "")
            cpu_policies[pnum] = {
                "max_path": f"{pol}/scaling_max_freq",
                "mx": mx,
                "sleep_cap": pick_closest_freq(avail, sleep_target),
                "warm_cap": warm_cap,
                "hot_cap": hot_cap,
                "pmu_path": f"{pol}/sched_pixel/pmu_limit_enable",
                "rt_path": f"{pol}/sched_pixel/response_time_ms",
                "rt_nom": rt_nom,
            }
        except (OSError, ValueError):
            pass

    for z in sorted(glob.glob("/sys/class/thermal/thermal_zone*")):
        t = read_str(f"{z}/type")
        if t in ("battery", "soc_therm") and t not in thermal_paths:
            thermal_paths[t] = f"{z}/temp"


def sample_gpu_and_thermals():
    global prev_gpu_active_ms, prev_gpu_sample_ts
    global last_gpu_busy_pct, last_gpu_cur_mhz, last_gpu_throt
    global last_batt_c, last_soc_c, thermal_tier

    now = time.monotonic()
    # 1) Hardware GPU active ms from uid_time_in_state (UIDs 0 and 1000)
    total_ms = None
    try:
        acc = 0
        with open(GPU_UID_TIME, "r") as f:
            for line in f:
                if line.startswith("0:") or line.startswith("1000:"):
                    parts = line.split(":", 1)[1].split()
                    for p in parts:
                        acc += int(p)
        total_ms = acc
    except (OSError, ValueError):
        total_ms = None

    if total_ms is not None:
        if prev_gpu_active_ms is not None and prev_gpu_sample_ts > 0.0:
            dt_ms = max(100.0, (now - prev_gpu_sample_ts) * 1000.0)
            d_ms = max(0, total_ms - prev_gpu_active_ms)
            last_gpu_busy_pct = min(100.0, (d_ms / dt_ms) * 100.0)
        prev_gpu_active_ms = total_ms
        prev_gpu_sample_ts = now

    last_gpu_cur_mhz = read_int(f"{GPU_DEVFREQ}/cur_freq", 0) // 1_000_000
    th_max = read_int(GPU_THERMAL_MAX, 9_999_999_000)
    last_gpu_throt = (0 < th_max < 1_094_000_000)

    if "battery" in thermal_paths:
        last_batt_c = read_int(thermal_paths["battery"], 0) / 1000.0
    if "soc_therm" in thermal_paths:
        last_soc_c = read_int(thermal_paths["soc_therm"], 0) / 1000.0

    # Thermal tier with hysteresis
    prev_tier = thermal_tier
    if prev_tier == "HOT":
        if last_batt_c <= 40.0 and last_soc_c <= 59.0:
            thermal_tier = "WARM"
    elif prev_tier == "WARM":
        if last_batt_c >= 42.0 or last_soc_c >= 64.0 or (last_gpu_throt and last_batt_c >= 40.0):
            thermal_tier = "HOT"
        elif last_batt_c <= 36.0 and last_soc_c <= 49.0 and not last_gpu_throt:
            thermal_tier = "COOL"
    else:  # COOL
        if last_batt_c >= 42.0 or last_soc_c >= 64.0:
            thermal_tier = "HOT"
        elif last_batt_c >= 38.0 or last_soc_c >= 54.0 or last_gpu_throt:
            thermal_tier = "WARM"


WRAPPERS = frozenset((
    "fexinterpreter",
    "fex",
    "wine",
    "wine64",
    "wine-preloader",
    "wine64-preloader",
    "env",
    "nice",
    "ionice",
    "taskset",
    "gamemoderun",
    "mangohud",
    "setsid",
))


def extract_exe_basename(cmdline_args):
    """Return lowercased target executable name (prefers .exe, unwraps FEX/Wine/env wrappers)."""
    for arg in cmdline_args:
        low = arg.lower()
        if low.endswith(".exe"):
            base = low.replace("\\", "/").rsplit("/", 1)[-1]
            if base:
                return base
    for arg in cmdline_args:
        if not arg or arg.startswith("-") or "=" in arg:
            continue
        base = arg.lower().replace("\\", "/").rsplit("/", 1)[-1]
        if base and base not in WRAPPERS:
            return base
    if cmdline_args:
        return cmdline_args[0].lower().replace("\\", "/").rsplit("/", 1)[-1]
    return ""


def scan_processes_and_games():
    """Single-pass /proc scan:
    - Maintains phoc / Xwayland / BG_DAEMON_PROCS tuning
    - Detects explicit Steam/emulator/Wine/FEX games + heavy unknown 3D clients
    - Tracks steamwebhelper PIDs for throttling during GAME mode
    Returns (explicit_pids, explicit_names, gpu_fb_pids, gpu_fb_names, helper_pids, xwl_pid).
    """
    global phoc_tuned_pid, xwayland_tuned_pid
    live_pids = set()
    explicit_pids = set()
    explicit_names = []
    gpu_fb_pids = set()
    gpu_fb_names = []
    helper_pids = set()
    xwl_pid = 0

    for d in glob.glob("/proc/[0-9]*"):
        try:
            pid = int(d.rsplit("/", 1)[1])
            live_pids.add(pid)
            comm = open(f"{d}/comm").read().strip()
        except (OSError, ValueError):
            continue

        comm_low = comm.lower()

        # 1) Core compositor & background daemon tiers
        if comm in ("phoc", "sway", "Hyprland"):
            if pid != phoc_tuned_pid:
                set_affinity_proc(pid, {2, 3, 4, 5, 6})
                set_nice_proc(pid, -12)
                set_uclamp_proc(pid, 512, 1024)
                phoc_tuned_pid = pid
                print(f"powerkeyd: tuned compositor {comm} pid={pid} (cpu2-6, nice=-12, uclamp=512)", flush=True)
            continue

        if comm == "Xwayland":
            xwl_pid = pid
            continue

        if comm in BG_DAEMON_PROCS:
            if pid not in tuned_bg_pids:
                set_affinity_proc(pid, {0, 1})
                set_uclamp_proc(pid, 0, 256)
                tuned_bg_pids.add(pid)
            continue

        if comm_low == "steamwebhelper":
            helper_pids.add(pid)
            continue

        if comm in SHELL_WAYLAND_PROCS or comm_low in NON_GAME_HELPERS:
            continue

        # 2) Read cmdline first so kernel threads & zombies (empty cmdline) are skipped without touching stat/environ
        try:
            cmdline_raw = open(f"{d}/cmdline", "rb").read(2048)
        except OSError:
            continue
        if not cmdline_raw:
            continue

        args = [a.decode("utf-8", "ignore") for a in cmdline_raw.split(b"\x00") if a]
        if not args:
            continue
        target_base = extract_exe_basename(args)
        if target_base in ("steamwebhelper", "steamwebhelper.exe"):
            helper_pids.add(pid)
            continue
        if target_base in NON_GAME_HELPERS:
            continue

        # 3) Compute recent CPU delta only for real non-helper user processes
        ticks = read_proc_ticks(pid)
        prev = last_cpu_ticks.get(pid)
        delta = (ticks - prev) if prev is not None else 0
        last_cpu_ticks[pid] = ticks

        # 4) Fast match: known native game / emulator by comm or target_base
        if comm_low in KNOWN_NATIVE_GAMES or target_base in KNOWN_NATIVE_GAMES:
            explicit_pids.add(pid)
            explicit_names.append(target_base or comm)
            continue

        is_wine_or_fex = (
            "wine-preloader" in comm_low
            or "wine64-preloader" in comm_low
            or "fexinterpreter" in comm_low
            or comm_low in ("fex", "wine", "wine64")
            or comm_low.endswith(".exe")
            or target_base.endswith(".exe")
        )

        # 5) Check SteamAppId / STEAM_COMPAT_APP_ID in environ for Wine/FEX or active user processes
        has_steam_appid = False
        if is_wine_or_fex or delta >= 2:
            try:
                env = open(f"{d}/environ", "rb").read(16384)
                for key in (b"SteamAppId=", b"STEAM_COMPAT_APP_ID="):
                    idx = env.find(key)
                    if idx != -1 and (idx == 0 or env[idx - 1] == 0):
                        val_end = env.find(b"\x00", idx)
                        val = env[idx + len(key): val_end if val_end != -1 else len(env)]
                        if val and val != b"0" and val.isdigit():
                            has_steam_appid = True
                            break
            except OSError:
                pass

        if has_steam_appid:
            explicit_pids.add(pid)
            explicit_names.append(target_base or comm)
            continue

        if is_wine_or_fex and target_base.endswith(".exe"):
            # Require actual activity so idle Wine utilities don't trigger game mode
            if delta >= 3 or last_gpu_busy_pct >= 20.0:
                explicit_pids.add(pid)
                explicit_names.append(target_base)
            continue

        # 6) Unknown heavy 3D client candidate (for GPU fallback)
        if (
            last_gpu_busy_pct >= 55.0
            and last_gpu_cur_mhz >= 512
            and delta >= 10
            and comm_low not in GPU_FALLBACK_EXCLUDE
            and target_base not in GPU_FALLBACK_EXCLUDE
        ):
            gpu_fb_pids.add(pid)
            gpu_fb_names.append(target_base or comm)

    # Prune dead PIDs
    tuned_bg_pids.intersection_update(live_pids)
    tuned_game_pids.intersection_update(live_pids)
    throttled_helper_pids.intersection_update(live_pids)
    boosted_pids.intersection_update(live_pids)
    for dead in [p for p in last_cpu_ticks if p not in live_pids]:
        del last_cpu_ticks[dead]
    if phoc_tuned_pid and phoc_tuned_pid not in live_pids:
        phoc_tuned_pid = 0
    if xwayland_tuned_pid and xwayland_tuned_pid not in live_pids:
        xwayland_tuned_pid = 0

    return explicit_pids, explicit_names, gpu_fb_pids, gpu_fb_names, helper_pids, xwl_pid


def tune_game_processes(in_game, g_pids, helper_pids, xwl_pid, gpu_bound):
    """Apply or release process-level scheduling tiers for game, Xwayland, phoc, and steamwebhelper."""
    global xwayland_tuned_pid, xwayland_game_mode

    if in_game:
        # 1) Protect Xwayland on mid cores (cpu2-6) for smooth XShm present + input
        if xwl_pid and (xwl_pid != xwayland_tuned_pid or not xwayland_game_mode):
            set_affinity_proc(xwl_pid, {2, 3, 4, 5, 6})
            set_nice_proc(xwl_pid, -10)
            set_uclamp_proc(xwl_pid, 384, 1024)
            xwayland_tuned_pid = xwl_pid
            xwayland_game_mode = True

        # 2) Slightly ease phoc uclamp in game mode so it stays 120Hz-smooth without over-bidding
        if phoc_tuned_pid:
            set_uclamp_proc(phoc_tuned_pid, 384, 1024)

        # 3) Throttle steamwebhelper to little cluster so Chromium never steals mid/big cores or watts
        for hpid in helper_pids:
            if hpid not in throttled_helper_pids:
                set_affinity_proc(hpid, {0, 1})
                set_nice_proc(hpid, 10)
                set_uclamp_proc(hpid, 0, 192)
                throttled_helper_pids.add(hpid)

        # 4) Boost game processes on cpu2-7 with thermal/bottleneck-aware uclamp
        if thermal_tier == "HOT":
            g_umin, g_umax = 128, 896
        elif thermal_tier == "WARM":
            g_umin, g_umax = 256, 1024
        elif gpu_bound:
            g_umin, g_umax = 256, 1024
        else:
            g_umin, g_umax = 448, 1024

        # Release any process that dropped out of g_pids
        for old_pid in list(tuned_game_pids - g_pids):
            set_uclamp_proc(old_pid, 0, 1024)
            tuned_game_pids.discard(old_pid)

        for gpid in g_pids:
            set_affinity_proc(gpid, {2, 3, 4, 5, 6, 7})
            if gpid not in tuned_game_pids:
                set_nice_proc(gpid, -5)
                tuned_game_pids.add(gpid)
            set_uclamp_proc(gpid, g_umin, g_umax)
    else:
        # Release game boosts
        for gpid in list(tuned_game_pids):
            set_uclamp_proc(gpid, 0, 1024)
        tuned_game_pids.clear()

        # Restore steamwebhelper for snappy Steam Store browsing
        for hpid in list(throttled_helper_pids):
            set_affinity_proc(hpid, {0, 1, 2, 3, 4, 5, 6, 7})
            set_nice_proc(hpid, 0)
            set_uclamp_proc(hpid, 0, 1024)
        throttled_helper_pids.clear()

        # Relax Xwayland uclamp back to 0 when not gaming
        if xwayland_game_mode:
            if xwl_pid or xwayland_tuned_pid:
                set_uclamp_proc(xwl_pid or xwayland_tuned_pid, 0, 1024)
            xwayland_game_mode = False

        # Restore phoc desktop uclamp
        if phoc_tuned_pid:
            set_uclamp_proc(phoc_tuned_pid, 512, 1024)


def discover_wayland_gui_apps():
    """Find user-facing Wayland GUI app processes for desktop touch-boost."""
    apps = []
    for d in glob.glob("/proc/[0-9]*"):
        try:
            pid = int(d.rsplit("/", 1)[1])
            comm = open(f"{d}/comm").read().strip()
            if comm in SHELL_WAYLAND_PROCS or comm in BG_DAEMON_PROCS:
                continue
            env = open(f"{d}/environ", "rb").read(8192)
            if b"WAYLAND_DISPLAY=" in env:
                ticks = read_proc_ticks(pid)
                prev = last_cpu_ticks.get(pid)
                delta = (ticks - prev) if prev is not None else 0
                last_cpu_ticks[pid] = ticks
                apps.append((delta, ticks, pid, comm))
        except (OSError, ValueError):
            pass
    return apps


def set_gui_uclamp(boost, umin=768):
    """Boost active foreground Wayland GUI apps during desktop touch-boost; release on IDLE."""
    global boosted_pids
    if boost:
        apps = discover_wayland_gui_apps()
        apps.sort(reverse=True)
        active = [a for a in apps if a[0] > 0][:4]
        if not active:
            active = apps[:3]
        active_pids = {pid for _, _, pid, _ in active}
        for old_pid in list(boosted_pids - active_pids):
            set_uclamp_proc(old_pid, 0, 1024)
        for _, _, pid, _ in active:
            set_uclamp_proc(pid, umin, 1024)
            try:
                if pid not in boosted_pids:
                    os.setpriority(os.PRIO_PROCESS, pid, -8)
                cur_aff = os.sched_getaffinity(pid)
                if cur_aff & {0, 1}:
                    set_affinity_proc(pid, {2, 3, 4, 5, 6, 7})
            except OSError:
                pass
        boosted_pids = active_pids
    else:
        for pid in list(boosted_pids):
            set_uclamp_proc(pid, 0, 1024)
        boosted_pids.clear()


def apply_cpu_defaults(mode="desktop", gpu_bound=False):
    """Configure CPU policy max_freq, pmu_limit_enable, and response_time_ms."""
    for pnum, info in cpu_policies.items():
        if mode == "sleep":
            write_sysfs(info["max_path"], info["sleep_cap"])
            write_sysfs(info["pmu_path"], "1")
            if info["rt_nom"]:
                write_sysfs(info["rt_path"], info["rt_nom"])
        elif mode == "game_cool":
            write_sysfs(info["max_path"], info["mx"])
            if pnum == 0:
                write_sysfs(info["pmu_path"], "1")
                if info["rt_nom"]:
                    write_sysfs(info["rt_path"], info["rt_nom"])
            elif gpu_bound:
                # GPU already saturated: keep pmu_limit_enable=1 so CPU doesn't burn GPU's thermal budget
                write_sysfs(info["pmu_path"], "1")
                write_sysfs(info["rt_path"], "40" if pnum == 7 else "24")
            else:
                # CPU/FEX-bound or loading: fast ramp on mid/big clusters
                write_sysfs(info["pmu_path"], "0")
                write_sysfs(info["rt_path"], "12")
        elif mode == "game_warm":
            write_sysfs(info["max_path"], info["warm_cap"])
            write_sysfs(info["pmu_path"], "1")
            if pnum == 0:
                if info["rt_nom"]:
                    write_sysfs(info["rt_path"], info["rt_nom"])
            else:
                write_sysfs(info["rt_path"], "40" if pnum == 7 else "24")
        elif mode == "game_hot":
            write_sysfs(info["max_path"], info["hot_cap"])
            write_sysfs(info["pmu_path"], "1")
            if info["rt_nom"]:
                write_sysfs(info["rt_path"], info["rt_nom"])
        else:  # desktop / powersave
            write_sysfs(info["max_path"], info["mx"])
            write_sysfs(info["pmu_path"], "1")
            if info["rt_nom"]:
                write_sysfs(info["rt_path"], info["rt_nom"])


def set_game_flag(on):
    if on:
        try:
            open(GAME_MODE_FLAG, "w").close()
        except OSError:
            pass
    else:
        try:
            os.unlink(GAME_MODE_FLAG)
        except OSError:
            pass


def apply_perf_state(state, substate=None, force=False):
    """Apply SLEEP / POWERSAVE / DESKTOP_IDLE / DESKTOP_BOOST / GAME cleanly."""
    global perf_state, perf_substate
    if not force and perf_state == state and perf_substate == substate:
        return
    t0 = time.monotonic()

    if state == "GAME":
        set_game_flag(True)
        set_gui_uclamp(False)
        gpu_bound = (substate == "COOL:gpu")
        if thermal_tier == "HOT":
            dsu_min, gpu_min, apm_ms, bus_key, cpu_mode = "537000000", "300000000", "30", "game_hot", "game_hot"
        elif thermal_tier == "WARM":
            dsu_min, gpu_min, apm_ms, bus_key, cpu_mode = "844000000", "396000000", "50", "game_warm", "game_warm"
        else:
            dsu_min, gpu_min, apm_ms, bus_key, cpu_mode = "1132000000", "512000000", "80", "game_cool", "game_cool"

        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/governor", "powersave")
            write_sysfs(f"{DSU_DEVFREQ}/vote_manager/soft_min_freq", "115000000")
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", dsu_min)
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/vote_manager/soft_min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", gpu_min)
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", apm_ms)
        for info in devfreq_cache.values():
            write_sysfs(info["path"], info[bus_key])
        apply_cpu_defaults(cpu_mode, gpu_bound=gpu_bound)

    elif state == "DESKTOP_BOOST":
        set_game_flag(False)
        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/governor", "powersave")
            write_sysfs(f"{DSU_DEVFREQ}/vote_manager/soft_min_freq", "115000000")
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", "691000000")
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/vote_manager/soft_min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", "396000000")
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", "35")
        for info in devfreq_cache.values():
            write_sysfs(info["path"], info["boost"])
        if perf_state not in ("DESKTOP_IDLE", "DESKTOP_BOOST"):
            apply_cpu_defaults("desktop")
        set_gui_uclamp(True, umin=768)

    elif state == "DESKTOP_IDLE":
        set_game_flag(False)
        set_gui_uclamp(False)
        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/governor", "powersave")
            write_sysfs(f"{DSU_DEVFREQ}/vote_manager/soft_min_freq", "115000000")
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", "115000000")
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/vote_manager/soft_min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", "20")
        for info in devfreq_cache.values():
            write_sysfs(info["path"], info["idle"])
        if perf_state not in ("DESKTOP_IDLE", "DESKTOP_BOOST"):
            apply_cpu_defaults("desktop")

    elif state == "POWERSAVE":
        set_game_flag(False)
        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/governor", "powersave")
            write_sysfs(f"{DSU_DEVFREQ}/vote_manager/soft_min_freq", "115000000")
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", "115000000")
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/vote_manager/soft_min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", "10")
        for info in devfreq_cache.values():
            write_sysfs(info["path"], info["idle"])
        apply_cpu_defaults("game_hot")  # Mild efficiency caps without stalling UI
        set_gui_uclamp(substate == "touch", umin=384)

    elif state == "SLEEP":
        set_game_flag(False)
        set_gui_uclamp(False)
        for info in devfreq_cache.values():
            write_sysfs(info["path"], info["sleep"])
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/vote_manager/soft_min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", "1")
        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/governor", "powersave")
            write_sysfs(f"{DSU_DEVFREQ}/vote_manager/soft_min_freq", "115000000")
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", "115000000")
        apply_cpu_defaults("sleep")

    dt_ms = (time.monotonic() - t0) * 1000.0
    prev = f"{perf_state}({perf_substate})" if perf_substate else str(perf_state)
    nxt = f"{state}({substate})" if substate else state
    perf_state = state
    perf_substate = substate
    print(
        f"powerkeyd: DVFS {prev} -> {nxt} ({dt_ms:.1f}ms, gpu={last_gpu_busy_pct:.0f}%@{last_gpu_cur_mhz}MHz, "
        f"batt={last_batt_c:.1f}C, soc={last_soc_c:.1f}C, games={active_game_names[:3]})",
        flush=True,
    )
    write_perf_state_snapshot()


def evaluate_scheduler(force_apply=False):
    """Run every 2s (or on profile reload): sample telemetry, detect games, apply optimal state."""
    global perf_profile, game_active, game_enter_streak, game_miss_streak
    global active_game_pids, active_game_names, active_game_reason

    perf_profile = read_perf_profile()
    if not screen_on:
        return

    sample_gpu_and_thermals()
    explicit_pids, explicit_names, gpu_fb_pids, gpu_fb_names, helper_pids, xwl_pid = scan_processes_and_games()

    # Determine game_active according to profile + hysteresis
    if perf_profile == "game":
        game_active = True
        game_enter_streak = ENTER_EXPLICIT_STREAK
        game_miss_streak = 0
        active_game_pids = explicit_pids | gpu_fb_pids
        active_game_names = explicit_names or gpu_fb_names or ["manual-game"]
        active_game_reason = "manual"
    elif perf_profile in ("balanced", "powersave"):
        game_active = False
        game_enter_streak = 0
        game_miss_streak = 0
        active_game_pids = set()
        active_game_names = []
        active_game_reason = f"manual-{perf_profile}"
    else:  # auto
        if explicit_pids:
            game_enter_streak += 1
            game_miss_streak = 0
            if game_active or game_enter_streak >= ENTER_EXPLICIT_STREAK:
                game_active = True
                active_game_pids = explicit_pids
                active_game_names = explicit_names
                active_game_reason = "process"
        elif gpu_fb_pids:
            game_enter_streak += 1
            game_miss_streak = 0
            if game_active or game_enter_streak >= ENTER_GPU_STREAK:
                game_active = True
                active_game_pids = gpu_fb_pids
                active_game_names = gpu_fb_names
                active_game_reason = "gpu-load"
        else:
            game_enter_streak = 0
            if game_active:
                game_miss_streak += 1
                if game_miss_streak >= EXIT_MISS_STREAK:
                    game_active = False
                    game_miss_streak = 0
                    active_game_pids = set()
                    active_game_names = []
                    active_game_reason = ""
            else:
                active_game_pids = set()
                active_game_names = []
                active_game_reason = ""

    gpu_bound = (last_gpu_busy_pct >= 78.0)

    if game_active:
        sub = f"{thermal_tier}:{'gpu' if gpu_bound else 'cpu'}" if thermal_tier == "COOL" else thermal_tier
        tune_game_processes(True, active_game_pids, helper_pids, xwl_pid, gpu_bound)
        apply_perf_state("GAME", substate=sub, force=force_apply)
    else:
        tune_game_processes(False, set(), helper_pids, xwl_pid, False)
        now = time.monotonic()
        if perf_profile == "powersave":
            sub = "touch" if now < boost_until else "idle"
            apply_perf_state("POWERSAVE", substate=sub, force=force_apply)
        elif now < boost_until:
            apply_perf_state("DESKTOP_BOOST", force=force_apply)
        else:
            apply_perf_state("DESKTOP_IDLE", force=force_apply)

    write_perf_state_snapshot()


def trigger_touch_boost():
    global boost_until
    if not screen_on:
        return
    boost_until = time.monotonic() + BOOST_HOLD_SEC
    if game_active:
        return
    if perf_profile == "powersave":
        if perf_state != "POWERSAVE" or perf_substate != "touch":
            apply_perf_state("POWERSAVE", substate="touch")
    elif perf_state != "DESKTOP_BOOST":
        apply_perf_state("DESKTOP_BOOST")


def find_input_by_name(target, fallback):
    for p in sorted(glob.glob("/sys/class/input/event*/device/name")):
        try:
            if open(p).read().strip() == target:
                return "/dev/input/" + p.split("/")[4]
        except OSError:
            pass
    return fallback


def ensure_uinput_devnode(name):
    for _ in range(25):
        for np in sorted(glob.glob("/sys/class/input/event*/device/name")):
            try:
                if open(np).read().strip() == name:
                    ev = np.split("/")[4]
                    devp = f"/dev/input/{ev}"
                    if not os.path.exists(devp):
                        maj, mn = map(int, open(f"/sys/class/input/{ev}/dev").read().strip().split(":"))
                        os.mknod(devp, 0o666 | 0o020000, os.makedev(maj, mn))
                    return devp
            except OSError:
                pass
        time.sleep(0.05)
    return None


def setup_uinput_dummy_pointer():
    """Expose passive pointer so wl_seat advertises WL_SEAT_CAPABILITY_POINTER (fixes WeChat)."""
    pfd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
    fcntl.ioctl(pfd, UI_SET_EVBIT, EV_KEY)
    fcntl.ioctl(pfd, UI_SET_EVBIT, EV_REL)
    fcntl.ioctl(pfd, UI_SET_EVBIT, EV_SYN)
    fcntl.ioctl(pfd, UI_SET_KEYBIT, BTN_LEFT)
    fcntl.ioctl(pfd, UI_SET_KEYBIT, BTN_RIGHT)
    fcntl.ioctl(pfd, UI_SET_RELBIT, REL_X)
    fcntl.ioctl(pfd, UI_SET_RELBIT, REL_Y)
    setup = struct.pack("<HHHH80sI", 0x03, 0x18D1, 0x0002, 0x0100, b"mustang-dummy-pointer", 0)
    fcntl.ioctl(pfd, UI_DEV_SETUP, setup)
    fcntl.ioctl(pfd, UI_DEV_CREATE)
    devp = ensure_uinput_devnode("mustang-dummy-pointer")
    print(f"powerkeyd-chroot: dummy pointer ready ({devp})", flush=True)
    return pfd


def get_phosh_env():
    env = {
        "PATH": "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
        "HOME": "/root",
        "XDG_RUNTIME_DIR": "/run/mustang-gui",
        "WAYLAND_DISPLAY": "wayland-0",
    }
    try:
        out = subprocess.check_output(["pgrep", "-x", "phosh"], text=True).strip().splitlines()
        if out:
            pid = out[0]
            for kv in open(f"/proc/{pid}/environ", "rb").read().split(b"\x00"):
                if b"=" in kv:
                    k, v = kv.split(b"=", 1)
                    ks = k.decode("utf-8", "ignore")
                    if ks in ("DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR", "WAYLAND_DISPLAY", "HOME"):
                        env[ks] = v.decode("utf-8", "ignore")
    except Exception:
        pass
    return env


def freeze_gui_apps(freeze):
    """Freeze/resume Wayland GUI apps, X11/game processes, Xwayland, and phoc safely."""
    global frozen_pids
    if freeze:
        frozen_pids = []
        my_pid = os.getpid()
        xwl_pids = []
        phoc_pids = []
        for d in glob.glob("/proc/[0-9]*"):
            try:
                pid = int(d.rsplit("/", 1)[1])
                if pid == my_pid:
                    continue
                comm = open(f"{d}/comm").read().strip()
                if comm in NEVER_FREEZE_PROCS:
                    continue
                should_freeze = (comm in FREEZE_EXTRA_PROCS) or (pid in active_game_pids) or (pid in tuned_game_pids)
                if not should_freeze:
                    env = open(f"{d}/environ", "rb").read(8192)
                    if (b"WAYLAND_DISPLAY=" in env or b"DISPLAY=:" in env) and comm not in ("bash", "sh", "dash", "python3"):
                        should_freeze = True
                if should_freeze:
                    if comm in ("phoc", "sway", "Hyprland"):
                        phoc_pids.append(pid)
                    elif comm == "Xwayland":
                        xwl_pids.append(pid)
                    else:
                        os.kill(pid, signal.SIGSTOP)
                        frozen_pids.append(pid)
            except (OSError, ValueError):
                pass
        # Freeze Xwayland before phoc, and phoc last so blanker frame is already committed
        for pid in xwl_pids + phoc_pids:
            try:
                os.kill(pid, signal.SIGSTOP)
                frozen_pids.append(pid)
            except OSError:
                pass
        if frozen_pids:
            print(f"powerkeyd: froze {len(frozen_pids)} GUI+game+compositor procs", flush=True)
    else:
        resumed = 0
        # Resume in reverse order so phoc -> Xwayland -> apps/games wake cleanly
        for pid in reversed(frozen_pids):
            try:
                os.kill(pid, signal.SIGCONT)
                resumed += 1
            except OSError:
                pass
        frozen_pids = []
        if resumed:
            print(f"powerkeyd: resumed {resumed} GUI+game+compositor procs", flush=True)


def trigger_return_android():
    print("powerkeyd: FORCE RETURN ANDROID (Power+VolDown 3s)", flush=True)
    freeze_gui_apps(False)
    try:
        fd = os.open(RETURN_FIFO, os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, b"return\n")
        os.close(fd)
        return True
    except OSError as e:
        print(f"powerkeyd: return fifo err={e}", flush=True)
        return False


def set_blanker(on):
    try:
        fd = os.open("/run/mustang-gui/oled-blankd.fifo", os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, b"1\n" if on else b"0\n")
        os.close(fd)
        return True
    except Exception as e:
        print(f"powerkeyd: blanker err={e}", flush=True)
        return False


def toggle_screen():
    global saved_brightness, screen_on, boost_until
    if screen_on:
        cur = read_int(f"{BL_PATH}/brightness", saved_brightness)
        if cur >= 200:
            saved_brightness = cur
        write_sysfs(f"{GTI_PATH}/irq_enabled", 0)
        write_sysfs(f"{GTI_PATH}/force_active", 0)
        set_blanker(True)
        time.sleep(0.15)
        write_sysfs(f"{BL_PATH}/brightness", 0)
        screen_on = False
        boost_until = 0.0
        freeze_gui_apps(True)
        apply_perf_state("SLEEP")
        print(f"powerkeyd: SLEEP ON v11 (saved_bl={saved_brightness})", flush=True)
    else:
        screen_on = True
        boost_until = time.monotonic() + BOOST_HOLD_SEC
        freeze_gui_apps(False)
        if game_active:
            evaluate_scheduler(force_apply=True)
        else:
            apply_perf_state("DESKTOP_BOOST" if perf_profile != "powersave" else "POWERSAVE",
                             substate=("touch" if perf_profile == "powersave" else None))
        set_blanker(False)
        write_sysfs(f"{BL_PATH}/brightness", saved_brightness)
        write_sysfs(f"{GTI_PATH}/force_active", 1)
        write_sysfs(f"{GTI_PATH}/irq_enabled", 1)
        print(f"powerkeyd: WAKE ON v11 (restored_bl={saved_brightness})", flush=True)


def adjust_volume(delta):
    env = get_phosh_env()
    subprocess.run(
        ["wpctl", "set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", delta],
        env=env, timeout=2, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )


def main():
    global boost_until, boost_req_flag, profile_reload_flag
    signal.signal(signal.SIGTERM, on_sig)
    signal.signal(signal.SIGINT, on_sig)
    signal.signal(signal.SIGUSR1, on_usr1)
    signal.signal(signal.SIGUSR2, on_usr2)

    init_dvfs_cache()
    key_dev = find_input_by_name("gpio_keys", "/dev/input/event0")
    touch_dev = find_input_by_name("synaptics_tcm_touch", "/dev/input/event1")

    key_fd = os.open(key_dev, os.O_RDONLY)
    fcntl.ioctl(key_fd, EVIOCGRAB, 1)

    touch_fd = None
    try:
        touch_fd = os.open(touch_dev, os.O_RDONLY | os.O_NONBLOCK)
    except OSError as e:
        print(f"powerkeyd: touch open warn ({touch_dev}): {e}", flush=True)

    pfd = setup_uinput_dummy_pointer()
    boost_until = time.monotonic() + BOOST_HOLD_SEC
    evaluate_scheduler(force_apply=True)
    print(
        f"powerkeyd-chroot: ready (keys={key_dev}, touch={touch_dev}, "
        f"DVFS v11 unified adaptive game+thermal+uclamp scheduler + Power+VolDown 3s)",
        flush=True,
    )

    last_pwr_toggle = 0.0
    pwr_down = False
    vol_dn_down = False
    combo_start = None
    combo_used = False

    watch_fds = [key_fd] + ([touch_fd] if touch_fd is not None else [])
    try:
        last_sched_scan = time.monotonic()
        while running:
            now = time.monotonic()
            if profile_reload_flag:
                profile_reload_flag = False
                last_sched_scan = now
                evaluate_scheduler(force_apply=True)
            elif screen_on and (now - last_sched_scan >= GAME_SCAN_INTERVAL):
                last_sched_scan = now
                evaluate_scheduler()

            if boost_req_flag:
                boost_req_flag = False
                trigger_touch_boost()

            if pwr_down and vol_dn_down and combo_start is not None and not combo_used:
                if now - combo_start >= COMBO_HOLD_SEC:
                    combo_used = True
                    trigger_return_android()

            timeout = 0.5
            if pwr_down and vol_dn_down and combo_start is not None and not combo_used:
                timeout = min(timeout, max(0.05, COMBO_HOLD_SEC - (now - combo_start)))
            if screen_on and not game_active and perf_state in ("DESKTOP_BOOST", "POWERSAVE"):
                if perf_state == "DESKTOP_BOOST" or perf_substate == "touch":
                    rem = boost_until - now
                    if rem <= 0.0:
                        if perf_profile == "powersave":
                            apply_perf_state("POWERSAVE", substate="idle")
                        else:
                            apply_perf_state("DESKTOP_IDLE")
                    else:
                        timeout = min(timeout, max(0.05, rem))

            try:
                r, _, _ = select.select(watch_fds, [], [], timeout)
            except InterruptedError:
                continue

            if touch_fd is not None and touch_fd in r:
                got_touch = False
                while True:
                    try:
                        chunk = os.read(touch_fd, EVENT_SIZE * 64)
                        if not chunk:
                            break
                        got_touch = True
                    except BlockingIOError:
                        break
                    except OSError:
                        break
                if got_touch and screen_on:
                    trigger_touch_boost()

            if key_fd in r:
                data = os.read(key_fd, EVENT_SIZE * 16)
                for off in range(0, len(data) - EVENT_SIZE + 1, EVENT_SIZE):
                    _, _, ev_type, ev_code, ev_val = struct.unpack(EVENT_FMT, data[off:off + EVENT_SIZE])
                    if ev_type != EV_KEY:
                        continue
                    tnow = time.monotonic()
                    if ev_code == KEY_POWER:
                        if ev_val == 1:
                            pwr_down = True
                            combo_used = False
                            if vol_dn_down:
                                combo_start = tnow
                                combo_used = False
                        elif ev_val == 0:
                            was_combo = combo_used
                            pwr_down = False
                            combo_start = None
                            if not was_combo and (tnow - last_pwr_toggle >= 0.35):
                                last_pwr_toggle = tnow
                                toggle_screen()
                    elif ev_code == KEY_VOLUMEDOWN:
                        if ev_val == 1:
                            vol_dn_down = True
                            if pwr_down:
                                combo_start = tnow
                                combo_used = False
                            else:
                                adjust_volume("5%-")
                        elif ev_val == 2:
                            if not pwr_down:
                                adjust_volume("5%-")
                        elif ev_val == 0:
                            vol_dn_down = False
                            combo_start = None
                    elif ev_code == KEY_VOLUMEUP and ev_val in (1, 2):
                        if not pwr_down:
                            adjust_volume("5%+")
    finally:
        freeze_gui_apps(False)
        set_gui_uclamp(False)
        tune_game_processes(False, set(), set(), 0, False)
        set_game_flag(False)
        try:
            fcntl.ioctl(key_fd, EVIOCGRAB, 0)
        except OSError:
            pass
        if touch_fd is not None:
            os.close(touch_fd)
        os.close(pfd)


if __name__ == "__main__":
    main()
