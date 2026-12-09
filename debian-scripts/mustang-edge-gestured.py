#!/usr/bin/env python3
"""Edge-swipe gesture enhancer for Phosh on Pixel 10 Pro XL (mustang).

Phosh 0.46's built-in home bar (evbox_home_bar) is only 15 logical px tall
(~1.95 mm at scale=2.5, 488 DPI), so finger swipes starting just 1-3 mm
above the white bar miss the layer-shell handle and fall through to apps.
Similarly, swipes starting just below the 31 px top panel miss top-panel drag.

This daemon reads /dev/input/event1 non-exclusively (no EVIOCGRAB), tracks
display rotation/size live via org.gnome.Mutter.DisplayConfig, and emits
Phosh's compositor shortcuts (Super_L for Overview, Super+M for top panel)
when a single-finger vertical swipe starts within the extended edge cushion.
"""
import os
import signal
import struct
import time

import gi

gi.require_version("Gio", "2.0")
from evdev import InputDevice, UInput, ecodes, list_devices
from gi.repository import Gio, GLib

EVENT_FMT = "<qqHHi"
EVENT_SIZE = struct.calcsize(EVENT_FMT)

TOUCH_NAME = os.environ.get("MUSTANG_TOUCH_DEV", "synaptics_tcm_touch")
EDGE_BOT_PX = 36.0
EDGE_TOP_PX = 42.0
NATIVE_BOT_PX = 16.0
NATIVE_TOP_PX = 31.5
SWIPE_TRIGGER_PX = 50.0
MAX_ANGLE_RATIO = 0.65
SWIPE_MAX_DURATION = 0.55
COOLDOWN_SEC = 0.45


def find_touch_device(default_path="/dev/input/event1"):
    for path in sorted(list_devices()):
        try:
            dev = InputDevice(path)
            if dev.name == TOUCH_NAME:
                return dev
            dev.close()
        except OSError:
            continue
    return InputDevice(default_path)


def find_phosh_dbus():
    addr = os.environ.get("DBUS_SESSION_BUS_ADDRESS", "").strip()
    if addr:
        return addr
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(f"/proc/{entry}/comm", "r") as f:
                if f.read().strip() != "phosh":
                    continue
            with open(f"/proc/{entry}/environ", "rb") as f:
                for kv in f.read().split(b"\0"):
                    if kv.startswith(b"DBUS_SESSION_BUS_ADDRESS="):
                        return kv.split(b"=", 1)[1].decode("utf-8", "ignore")
        except OSError:
            continue
    return ""


class EdgeGestureDaemon:
    def __init__(self):
        self.touch = find_touch_device()
        caps = self.touch.capabilities(absinfo=True)
        abs_map = {code: info for code, info in caps.get(ecodes.EV_ABS, [])}
        mt_x = abs_map.get(ecodes.ABS_MT_POSITION_X) or abs_map.get(ecodes.ABS_X)
        mt_y = abs_map.get(ecodes.ABS_MT_POSITION_Y) or abs_map.get(ecodes.ABS_Y)
        self.min_x = mt_x.min if mt_x else 0
        self.max_x = mt_x.max if mt_x else 13439
        self.min_y = mt_y.min if mt_y else 0
        self.max_y = mt_y.max if mt_y else 29919
        self.span_x = max(1, self.max_x - self.min_x)
        self.span_y = max(1, self.max_y - self.min_y)

        # Keep touch fd non-blocking; never EVIOCGRAB.
        os.set_blocking(self.touch.fd, False)

        kbd_keys = (
            [ecodes.KEY_ESC, ecodes.KEY_LEFTMETA]
            + list(range(ecodes.KEY_Q, ecodes.KEY_P + 1))
            + list(range(ecodes.KEY_A, ecodes.KEY_L + 1))
            + list(range(ecodes.KEY_Z, ecodes.KEY_M + 1))
        )
        self.kbd = UInput(
            {ecodes.EV_KEY: kbd_keys},
            name="mustang-edge-gestured",
        )

        # Logical display geometry (updated live via DisplayConfig).
        self.log_w = 537.6
        self.log_h = 1196.8
        self.transform = 0

        self.ov_active = False
        self.ov_changed_ts = 0.0
        self.top_panel_open = False
        self.last_trigger_ts = 0.0
        self._dc_ready = False
        self._shell_ready = False
        self._dc_warned = False

        self.cur_slot = 0
        self.slots = {}  # slot -> [tid, raw_x, raw_y]
        self.gesture = None

        self._init_dbus()
        GLib.io_add_watch(self.touch.fd, GLib.IO_IN, self._on_touch_readable)
        print(
            f"edge-gestured ready: dev={self.touch.path} ({self.touch.name}) "
            f"raw=({self.min_x}..{self.max_x},{self.min_y}..{self.max_y}) "
            f"log=({self.log_w:.1f}x{self.log_h:.1f} t={self.transform})",
            flush=True,
        )

    def _init_dbus(self):
        addr = find_phosh_dbus()
        if addr:
            os.environ["DBUS_SESSION_BUS_ADDRESS"] = addr
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self.dc_proxy = None
        self.shell_props = None
        self.bus.signal_subscribe(
            "org.freedesktop.DBus",
            "org.freedesktop.DBus",
            "NameOwnerChanged",
            "/org/freedesktop/DBus",
            None,
            Gio.DBusSignalFlags.NONE,
            self._on_name_owner_changed,
        )
        if not self._ensure_dbus_ready():
            GLib.timeout_add(500, self._retry_dbus)

    def _on_name_owner_changed(self, _conn, _sender, _path, _iface, _sig, params):
        name, _old_owner, new_owner = params.unpack()
        if new_owner and name in ("org.gnome.Mutter.DisplayConfig", "org.gnome.Shell"):
            if name == "org.gnome.Mutter.DisplayConfig":
                self._dc_ready = False
            if name == "org.gnome.Shell":
                self._shell_ready = False
            self._ensure_dbus_ready()

    def _retry_dbus(self):
        return not self._ensure_dbus_ready()

    def _ensure_dbus_ready(self):
        if not self._dc_ready:
            try:
                self.dc_proxy = Gio.DBusProxy.new_sync(
                    self.bus,
                    Gio.DBusProxyFlags.DO_NOT_AUTO_START,
                    None,
                    "org.gnome.Mutter.DisplayConfig",
                    "/org/gnome/Mutter/DisplayConfig",
                    "org.gnome.Mutter.DisplayConfig",
                    None,
                )
                self.dc_proxy.connect("g-signal", self._on_dc_signal)
                if self._refresh_display_state(quiet=True):
                    self._dc_ready = True
                    self._dc_warned = False
            except Exception:
                pass
        if not self._shell_ready:
            try:
                self.shell_props = Gio.DBusProxy.new_sync(
                    self.bus,
                    Gio.DBusProxyFlags.DO_NOT_AUTO_START,
                    None,
                    "org.gnome.Shell",
                    "/org/gnome/Shell",
                    "org.freedesktop.DBus.Properties",
                    None,
                )
                self.bus.signal_subscribe(
                    "org.gnome.Shell",
                    "org.freedesktop.DBus.Properties",
                    "PropertiesChanged",
                    "/org/gnome/Shell",
                    None,
                    Gio.DBusSignalFlags.NONE,
                    self._on_shell_props_changed,
                )
                v = self.shell_props.call_sync(
                    "Get",
                    GLib.Variant("(ss)", ("org.gnome.Shell", "OverviewActive")),
                    Gio.DBusCallFlags.NONE,
                    -1,
                    None,
                )
                self.ov_active = bool(v.unpack()[0])
                self._shell_ready = True
            except Exception:
                pass
        return self._dc_ready and self._shell_ready

    def _on_dc_signal(self, _proxy, _sender, signal_name, _params):
        if signal_name == "MonitorsChanged":
            self._refresh_display_state()

    def _refresh_display_state(self, quiet=False):
        try:
            state = self.dc_proxy.call_sync(
                "GetCurrentState", None, Gio.DBusCallFlags.NONE, -1, None
            ).unpack()
            _, monitors, logical_monitors, _ = state
            phys_w, phys_h = 1344, 2992
            for mon in monitors:
                modes = mon[1]
                for m in modes:
                    if m[6].get("is-current", False):
                        phys_w, phys_h = int(m[1]), int(m[2])
                        break
            for lm in logical_monitors:
                _, _, scale, transform, primary, *_ = lm
                if primary or len(logical_monitors) == 1:
                    self.transform = int(transform)
                    if self.transform in (1, 3, 5, 7):
                        self.log_w = phys_h / float(scale)
                        self.log_h = phys_w / float(scale)
                    else:
                        self.log_w = phys_w / float(scale)
                        self.log_h = phys_h / float(scale)
                    print(
                        f"edge-gestured display: {self.log_w:.1f}x{self.log_h:.1f} "
                        f"scale={scale} transform={self.transform}",
                        flush=True,
                    )
                    return True
        except Exception as exc:
            if not quiet and not self._dc_warned:
                self._dc_warned = True
                print(f"edge-gestured display query warn: {exc}", flush=True)
        return False

    def _on_shell_props_changed(self, _conn, _sender, _path, _iface, _sig, params):
        iface, changed, _ = params.unpack()
        if iface == "org.gnome.Shell" and "OverviewActive" in changed:
            self.ov_active = bool(changed["OverviewActive"])
            self.ov_changed_ts = time.monotonic()
            if self.ov_active:
                self.top_panel_open = False

    def _raw_to_logical(self, rx, ry):
        nx = max(0.0, min(1.0, (rx - self.min_x) / self.span_x))
        ny = max(0.0, min(1.0, (ry - self.min_y) / self.span_y))
        t = self.transform
        if t == 0:
            ux, uy = nx, ny
        elif t == 1:
            ux, uy = 1.0 - ny, nx
        elif t == 2:
            ux, uy = 1.0 - nx, 1.0 - ny
        elif t == 3:
            ux, uy = ny, 1.0 - nx
        elif t == 4:
            ux, uy = 1.0 - nx, ny
        elif t == 5:
            ux, uy = ny, nx
        elif t == 6:
            ux, uy = nx, 1.0 - ny
        elif t == 7:
            ux, uy = 1.0 - ny, 1.0 - nx
        else:
            ux, uy = nx, ny
        return ux * self.log_w, uy * self.log_h

    def _emit_super(self):
        self.kbd.write(ecodes.EV_KEY, ecodes.KEY_LEFTMETA, 1)
        self.kbd.syn()
        time.sleep(0.02)
        self.kbd.write(ecodes.EV_KEY, ecodes.KEY_LEFTMETA, 0)
        self.kbd.syn()
        self.last_trigger_ts = time.monotonic()

    def _emit_super_m(self):
        self.kbd.write(ecodes.EV_KEY, ecodes.KEY_LEFTMETA, 1)
        self.kbd.syn()
        time.sleep(0.015)
        self.kbd.write(ecodes.EV_KEY, ecodes.KEY_M, 1)
        self.kbd.syn()
        time.sleep(0.02)
        self.kbd.write(ecodes.EV_KEY, ecodes.KEY_M, 0)
        self.kbd.syn()
        time.sleep(0.015)
        self.kbd.write(ecodes.EV_KEY, ecodes.KEY_LEFTMETA, 0)
        self.kbd.syn()
        self.last_trigger_ts = time.monotonic()

    def _start_gesture(self, sid, rx, ry, now):
        lx, ly = self._raw_to_logical(rx, ry)
        dist_bot = self.log_h - ly
        edge = None
        native = False
        if dist_bot <= EDGE_BOT_PX:
            edge = "bot"
            native = dist_bot <= NATIVE_BOT_PX
        elif ly <= EDGE_TOP_PX and not (lx > self.log_w - 95.0 and ly > NATIVE_TOP_PX):
            edge = "top"
            native = ly <= NATIVE_TOP_PX
        elif self.top_panel_open:
            edge = "any"
        self.gesture = {
            "sid": sid,
            "edge": edge,
            "native": native,
            "x0": lx,
            "y0": ly,
            "cur_x": lx,
            "cur_y": ly,
            "max_dy": 0.0,
            "t0": now,
            "ov_at_start": self.ov_active,
            "tp_at_start": self.top_panel_open,
            "aborted": edge is None,
            "triggered": False,
        }

    def _update_gesture(self, now):
        g = self.gesture
        if not g or g["aborted"] or g["triggered"]:
            return
        if len(self.slots) != 1 or g["sid"] not in self.slots:
            g["aborted"] = True
            return
        _, rx, ry = self.slots[g["sid"]]
        lx, ly = self._raw_to_logical(rx, ry)
        g["cur_x"] = lx
        g["cur_y"] = ly
        if g["edge"] == "top":
            dy = ly - g["y0"]
        else:
            dy = g["y0"] - ly
        if dy > g["max_dy"]:
            g["max_dy"] = dy

    def _finish_gesture(self, now):
        g = self.gesture
        self.gesture = None
        if not g or g["aborted"] or g["triggered"]:
            return
        dt = now - g["t0"]
        dx_end = abs(g["cur_x"] - g["x0"])
        dy_up = g["y0"] - g["cur_y"]
        dy_dn = g["cur_y"] - g["y0"]

        # Track native top-panel open/close gestures first so closing the
        # Control Center by swiping up NEVER triggers Return-to-Desktop.
        if g["tp_at_start"]:
            if dy_up >= 30.0 and dx_end <= dy_up * 0.9:
                self.top_panel_open = False
                self.last_trigger_ts = now
                return
            if (self.log_h - g["y0"] <= 40.0 or g["y0"] <= NATIVE_TOP_PX) and dx_end < 12.0 and abs(dy_up) < 12.0 and dt < 0.35:
                self.top_panel_open = False
                return
            return

        if g["edge"] == "top" and g["native"]:
            if dy_dn >= 30.0 and dx_end <= dy_dn * 0.9:
                self.top_panel_open = True
                return
            if dx_end < 12.0 and abs(dy_dn) < 12.0 and dt < 0.35:
                self.top_panel_open = not self.top_panel_open
                return
            return

        if dt > SWIPE_MAX_DURATION or now - self.last_trigger_ts < COOLDOWN_SEC:
            return

        if g["edge"] == "top" and not g["native"]:
            if dy_dn >= SWIPE_TRIGGER_PX and dx_end <= dy_dn * MAX_ANGLE_RATIO:
                self.top_panel_open = True
                self._emit_super_m()
            return

        if g["edge"] == "bot" and not g["native"]:
            if (
                dy_up >= SWIPE_TRIGGER_PX
                and dx_end <= dy_up * MAX_ANGLE_RATIO
                and self.ov_changed_ts < g["t0"]
            ):
                self._emit_super()
            return

        # Fallback only if touch started inside native 15 px bottom bar, swiped up
        # cleanly while Overview was closed, and Phosh still failed to open Overview.
        if (
            g["edge"] == "bot"
            and g["native"]
            and not g["ov_at_start"]
            and dy_up >= SWIPE_TRIGGER_PX
            and dx_end <= dy_up * MAX_ANGLE_RATIO
        ):
            t0 = g["t0"]

            def _check_fallback():
                if not self.top_panel_open and self.ov_changed_ts < t0 and not self.ov_active:
                    if time.monotonic() - self.last_trigger_ts >= COOLDOWN_SEC:
                        self._emit_super()
                return False

            GLib.timeout_add(75, _check_fallback)

    def _on_touch_readable(self, fd, _cond):
        chunks = []
        while True:
            try:
                data = os.read(fd, EVENT_SIZE * 128)
                if not data:
                    break
                chunks.append(data)
            except BlockingIOError:
                break
            except OSError:
                return False

        raw = b"".join(chunks)
        now = time.monotonic()
        saw_down = False
        saw_up = False
        for off in range(0, len(raw) - EVENT_SIZE + 1, EVENT_SIZE):
            _, _, ev_type, ev_code, ev_val = struct.unpack(
                EVENT_FMT, raw[off : off + EVENT_SIZE]
            )
            if ev_type == ecodes.EV_ABS:
                if ev_code == ecodes.ABS_MT_SLOT:
                    self.cur_slot = ev_val
                elif ev_code == ecodes.ABS_MT_TRACKING_ID:
                    if ev_val >= 0:
                        if self.cur_slot not in self.slots:
                            saw_down = True
                        self.slots[self.cur_slot] = [ev_val, self.max_x // 2, self.max_y // 2]
                    else:
                        if self.cur_slot in self.slots:
                            del self.slots[self.cur_slot]
                            saw_up = True
                elif ev_code == ecodes.ABS_MT_POSITION_X:
                    if self.cur_slot in self.slots:
                        self.slots[self.cur_slot][1] = ev_val
                elif ev_code == ecodes.ABS_MT_POSITION_Y:
                    if self.cur_slot in self.slots:
                        self.slots[self.cur_slot][2] = ev_val
            elif ev_type == ecodes.EV_SYN and ev_code == ecodes.SYN_REPORT:
                if len(self.slots) > 1 and self.gesture:
                    self.gesture["aborted"] = True
                elif saw_down and len(self.slots) == 1 and self.gesture is None:
                    sid, sdata = next(iter(self.slots.items()))
                    self._start_gesture(sid, sdata[1], sdata[2], now)
                elif len(self.slots) == 1 and self.gesture:
                    self._update_gesture(now)
                elif saw_up and not self.slots and self.gesture:
                    self._finish_gesture(now)
                saw_down = False
                saw_up = False
        return True

    def close(self):
        try:
            self.kbd.close()
        except Exception:
            pass
        try:
            self.touch.close()
        except Exception:
            pass


def main():
    daemon = EdgeGestureDaemon()
    loop = GLib.MainLoop()
    signal.signal(signal.SIGTERM, lambda *_: GLib.idle_add(loop.quit))
    signal.signal(signal.SIGINT, lambda *_: GLib.idle_add(loop.quit))
    try:
        loop.run()
    finally:
        daemon.close()


if __name__ == "__main__":
    main()
