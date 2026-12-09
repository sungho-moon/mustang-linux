#!/usr/bin/env python3
"""Safe OLED sleep/wake (with GUI freezer) + 3-state Touch-Boost (devfreq + gentle GPU floor + full-thread Wayland uclamp + bg daemon isolation) + Power+VolDown 3s return + dummy pointer + PipeWire volume keys."""
import ctypes
import fcntl
import glob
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
RETURN_FIFO = "/run/mustang-gui/return-android.fifo"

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

IDLE_DEVFREQ_TARGET = {
    "dpu_freq": "666000000",
    "fabrt_freq": "533000000",
    "fabhbw_freq": "333000000",
    "memss_freq": "333000000",
    "gmc_freq": "844000000",
    "irm_gmc_freq": "844000000",
    "fabmed_freq": "178000000",
    "fabsyss_freq": "200000000",
}

# Pure background system daemons isolated to little cluster (cpu0-1) + uclamp_max=256
# (Audio daemons pipewire/wireplumber/mustang-aoc-* are intentionally excluded to avoid XRUNs)
BG_DAEMON_PROCS = (
    "NetworkManager",
    "wpa_supplicant",
    "upowerd",
    "polkitd",
    "systemd-udevd",
    "dbus-daemon",
    "mustang-mm-brid",
    "mustang-brightn",
    "mustang-pinyind",
    "ananicy-cpp",
)

# Shell/system Wayland processes excluded from foreground app uclamp=900
SHELL_WAYLAND_PROCS = (
    "phoc",
    "sway",
    "Hyprland",
    "lisgd",
    "phosh",
    "phosh-osk-stub",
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
    "bash",
    "sh",
)

FREEZE_EXTRA_PROCS = (
    "phoc",
    "sway",
    "Hyprland",
    "lisgd",
    "phosh",
    "phosh-osk-stub",
    "squeekboard",
    "wvkbd-mobintl",
    "waybar",
    "chromium",
    "wechat",
    "WeChatAppEx",
    "nautilus",
    "gnome-control-c",
    "FlClash",
)

NEVER_FREEZE_PROCS = (
    "mustang-oled-bl",
    "mustang-powerke",
    "mustang-haptics",
    "mustang-brightn",
    "mustang-mm-brid",
    "mustang-pinyind",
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
)

BOOST_HOLD_SEC = 1.5
COMBO_HOLD_SEC = 3.0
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
perf_state = None  # "BOOST" | "IDLE" | "SLEEP"
boost_until = 0.0
boost_req_flag = False
frozen_pids = []
boosted_pids = set()
tuned_bg_pids = set()
phoc_tuned_pid = 0
last_cpu_ticks = {}

devfreq_cache = {}
cpu_cache = []


def on_sig(s, f):
    global running
    running = False


def on_usr1(s, f):
    global boost_req_flag
    boost_req_flag = True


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


def tune_system_tiers():
    """Pin compositor phoc (all threads) to cpu2-6 (nice=-12, uclamp=512) and isolate bg daemons to cpu0-1 (uclamp_max=256)."""
    global phoc_tuned_pid
    live_pids = set()
    for d in glob.glob("/proc/[0-9]*"):
        try:
            pid = int(d.rsplit("/", 1)[1])
            live_pids.add(pid)
            comm = open(f"{d}/comm").read().strip()
            if comm in ("phoc", "sway", "Hyprland"):
                if pid != phoc_tuned_pid:
                    set_affinity_proc(pid, {2, 3, 4, 5, 6})
                    os.setpriority(os.PRIO_PROCESS, pid, -12)
                    set_uclamp_proc(pid, 512, 1024)
                    phoc_tuned_pid = pid
                    print(f"powerkeyd: tuned compositor {comm} pid={pid} (all tids -> cpu2-6, nice=-12, uclamp=512)", flush=True)
            elif comm in BG_DAEMON_PROCS and pid not in tuned_bg_pids:
                set_affinity_proc(pid, {0, 1})
                set_uclamp_proc(pid, 0, 256)
                tuned_bg_pids.add(pid)
        except (OSError, ValueError):
            pass
    # Prune dead PIDs to avoid unbounded growth and PID-reuse skips
    tuned_bg_pids.intersection_update(live_pids)
    if phoc_tuned_pid and phoc_tuned_pid not in live_pids:
        phoc_tuned_pid = 0


def read_proc_ticks(pid):
    try:
        parts = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
        return int(parts[11]) + int(parts[12])
    except (OSError, ValueError, IndexError):
        return 0


def discover_wayland_gui_apps():
    """Dynamically find all user-facing Wayland GUI app processes (works for any installed Linux app)."""
    apps = []
    live_pids = set()
    for d in glob.glob("/proc/[0-9]*"):
        try:
            pid = int(d.rsplit("/", 1)[1])
            live_pids.add(pid)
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
    for dead in [p for p in last_cpu_ticks if p not in live_pids]:
        del last_cpu_ticks[dead]
    return apps


def set_gui_uclamp(boost):
    """Boost active foreground Wayland GUI apps (all threads) via uclamp_min=900 + cpu2-7; release to 0 on IDLE."""
    global boosted_pids
    if boost:
        tune_system_tiers()
        apps = discover_wayland_gui_apps()
        # Sort by recent CPU delta first, then cumulative ticks (avoids picking highest PID blindly on first touch)
        apps.sort(reverse=True)
        active = [a for a in apps if a[0] > 0][:4]
        if not active:
            active = apps[:3]
        active_pids = {pid for _, _, pid, _ in active}
        # Release previously boosted apps that are no longer active
        for old_pid in list(boosted_pids - active_pids):
            set_uclamp_proc(old_pid, 0, 1024)
        for _, _, pid, _ in active:
            set_uclamp_proc(pid, 900, 1024)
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


def init_dvfs_cache():
    for d in DEVFREQ_DOMAINS:
        base = f"/sys/class/devfreq/{d}"
        if not os.path.isdir(base):
            continue
        try:
            avail = open(f"{base}/available_frequencies").read().split()
            if avail:
                idle_t = IDLE_DEVFREQ_TARGET.get(d, avail[len(avail) // 2])
                if idle_t not in avail:
                    idle_t = avail[len(avail) // 2]
                devfreq_cache[d] = (f"{base}/min_freq", avail[0], idle_t, avail[-1])
        except OSError:
            pass

    for pol in sorted(glob.glob("/sys/devices/system/cpu/cpufreq/policy*")):
        try:
            avail = [int(x) for x in open(f"{pol}/scaling_available_frequencies").read().split()]
            mx = open(f"{pol}/cpuinfo_max_freq").read().strip()
            cap = 700000 if pol.endswith("policy0") else 533000
            sleep_cap = str(min(avail, key=lambda f: abs(f - cap)))
            cpu_cache.append((f"{pol}/scaling_max_freq", mx, sleep_cap))
        except OSError:
            pass


def freeze_gui_apps(freeze):
    global frozen_pids
    if freeze:
        frozen_pids = []
        my_pid = os.getpid()
        phoc_pids = []
        for d in glob.glob("/proc/[0-9]*"):
            try:
                pid = int(d.rsplit("/", 1)[1])
                if pid == my_pid:
                    continue
                comm = open(f"{d}/comm").read().strip()
                if comm in NEVER_FREEZE_PROCS:
                    continue
                should_freeze = comm in FREEZE_EXTRA_PROCS
                if not should_freeze:
                    env = open(f"{d}/environ", "rb").read(8192)
                    if b"WAYLAND_DISPLAY=" in env and comm not in ("bash", "sh", "python3"):
                        should_freeze = True
                if should_freeze:
                    if comm in ("phoc", "sway", "Hyprland"):
                        phoc_pids.append(pid)
                    else:
                        os.kill(pid, signal.SIGSTOP)
                        frozen_pids.append(pid)
            except (OSError, ValueError):
                pass
        # Freeze phoc last so blanker frame is already committed
        for pid in phoc_pids:
            try:
                os.kill(pid, signal.SIGSTOP)
                frozen_pids.append(pid)
            except OSError:
                pass
        if frozen_pids:
            print(f"powerkeyd: froze {len(frozen_pids)} GUI+compositor procs", flush=True)
    else:
        resumed = 0
        # Resume in reverse order so phoc resumes first
        for pid in reversed(frozen_pids):
            try:
                os.kill(pid, signal.SIGCONT)
                resumed += 1
            except OSError:
                pass
        frozen_pids = []
        if resumed:
            print(f"powerkeyd: resumed {resumed} GUI+compositor procs", flush=True)


def apply_perf_state(state):
    """Apply BOOST / IDLE / SLEEP using devfreq + gentle GPU floor (keeps stock governor) + full-thread uclamp."""
    global perf_state
    if perf_state == state:
        return
    t0 = time.monotonic()

    if state == "BOOST":
        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/governor", "performance")
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", "1228000000")
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", "633000000")
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", "50")
        for _, (path, _lo, _mid, hi) in devfreq_cache.items():
            write_sysfs(path, hi)
        if perf_state in (None, "SLEEP"):
            for max_p, mx, _sc in cpu_cache:
                write_sysfs(max_p, mx)
        set_gui_uclamp(True)

    elif state == "IDLE":
        set_gui_uclamp(False)
        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", "115000000")
            write_sysfs(f"{DSU_DEVFREQ}/governor", "userspace")
            write_sysfs(f"{DSU_DEVFREQ}/userspace/set_freq", "844000000")
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", "396000000")
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", "20")
        for _, (path, _lo, mid, _hi) in devfreq_cache.items():
            write_sysfs(path, mid)
        if perf_state in (None, "SLEEP"):
            for max_p, mx, _sc in cpu_cache:
                write_sysfs(max_p, mx)

    elif state == "SLEEP":
        set_gui_uclamp(False)
        for _, (path, lo, _mid, _hi) in devfreq_cache.items():
            write_sysfs(path, lo)
        if os.path.isdir(GPU_DEVFREQ):
            write_sysfs(f"{GPU_DEVFREQ}/min_freq", "198000000")
            write_sysfs(f"{GPU_DEVFREQ}/device/apm_latency_ms", "1")
        if os.path.isdir(DSU_DEVFREQ):
            write_sysfs(f"{DSU_DEVFREQ}/min_freq", "115000000")
            write_sysfs(f"{DSU_DEVFREQ}/governor", "powersave")
        for max_p, _mx, sc in cpu_cache:
            write_sysfs(max_p, sc)

    dt_ms = (time.monotonic() - t0) * 1000.0
    prev = perf_state
    perf_state = state
    print(f"powerkeyd: DVFS {prev} -> {state} ({dt_ms:.2f}ms)", flush=True)


def trigger_touch_boost():
    global boost_until
    if not screen_on:
        return
    boost_until = time.monotonic() + BOOST_HOLD_SEC
    if perf_state != "BOOST":
        apply_perf_state("BOOST")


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
        print(f"powerkeyd: SLEEP ON v8 (saved_bl={saved_brightness})", flush=True)
    else:
        screen_on = True
        boost_until = time.monotonic() + BOOST_HOLD_SEC
        apply_perf_state("BOOST")
        freeze_gui_apps(False)
        set_blanker(False)
        write_sysfs(f"{BL_PATH}/brightness", saved_brightness)
        write_sysfs(f"{GTI_PATH}/force_active", 1)
        write_sysfs(f"{GTI_PATH}/irq_enabled", 1)
        print(f"powerkeyd: WAKE ON (restored_bl={saved_brightness})", flush=True)


def adjust_volume(delta):
    env = get_phosh_env()
    subprocess.run(
        ["wpctl", "set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", delta],
        env=env, timeout=2, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )


def main():
    global boost_until, boost_req_flag
    signal.signal(signal.SIGTERM, on_sig)
    signal.signal(signal.SIGINT, on_sig)
    signal.signal(signal.SIGUSR1, on_usr1)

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
    apply_perf_state("BOOST")
    print(f"powerkeyd-chroot: ready (keys={key_dev}, touch={touch_dev}, DVFS v9 + gentle GPU floor + full-thread Wayland uclamp + bg cpu0-1 isolation + Power+VolDown 3s)", flush=True)

    last_pwr_toggle = 0.0
    pwr_down = False
    vol_dn_down = False
    combo_start = None
    combo_used = False

    watch_fds = [key_fd] + ([touch_fd] if touch_fd is not None else [])
    try:
        last_tier_scan = 0.0
        while running:
            now = time.monotonic()
            if (phoc_tuned_pid == 0 or now - last_tier_scan >= 5.0) and now - last_tier_scan >= 1.0:
                last_tier_scan = now
                tune_system_tiers()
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
            if screen_on and perf_state == "BOOST":
                rem = boost_until - now
                if rem <= 0.0:
                    apply_perf_state("IDLE")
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
        try:
            fcntl.ioctl(key_fd, EVIOCGRAB, 0)
        except OSError:
            pass
        if touch_fd is not None:
            os.close(touch_fd)
        os.close(pfd)
        os.close(key_fd)


if __name__ == "__main__":
    main()
