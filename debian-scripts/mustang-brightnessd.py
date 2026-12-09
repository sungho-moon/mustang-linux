#!/usr/bin/env python3
"""Minimal org.gnome.SettingsDaemon.Power D-Bus service for Phosh brightness slider,
with persistent state in /var/lib/mustang-brightness.state."""
import os
import signal
import sys

import gi
gi.require_version("Gio", "2.0")
gi.require_version("GLib", "2.0")
from gi.repository import Gio, GLib

BL_FILE = "/sys/class/backlight/panel0-backlight/brightness"
MAX_FILE = "/sys/class/backlight/panel0-backlight/max_brightness"
STATE_FILE = "/var/lib/mustang-brightness.state"
MIN_RAW = 250
DEFAULT_RAW = 2800

INTROSPECTION_XML = """
<node>
  <interface name="org.gnome.SettingsDaemon.Power.Screen">
    <method name="StepUp">
      <arg type="i" name="new_percentage" direction="out"/>
      <arg type="i" name="output_id" direction="out"/>
    </method>
    <method name="StepDown">
      <arg type="i" name="new_percentage" direction="out"/>
      <arg type="i" name="output_id" direction="out"/>
    </method>
    <method name="Cycle">
      <arg type="i" name="new_percentage" direction="out"/>
      <arg type="i" name="output_id" direction="out"/>
    </method>
    <property name="Brightness" type="i" access="readwrite"/>
  </interface>
</node>
"""


def get_max_raw():
    try:
        return int(open(MAX_FILE).read().strip())
    except Exception:
        return 16383


def load_saved_raw():
    mx = get_max_raw()
    try:
        val = int(open(STATE_FILE).read().strip())
        if MIN_RAW <= val <= mx:
            return val
    except Exception:
        pass
    return None


def save_raw(raw):
    try:
        tmp = STATE_FILE + ".tmp"
        with open(tmp, "w") as f:
            f.write(f"{int(raw)}\n")
        os.replace(tmp, STATE_FILE)
    except OSError:
        pass


def write_raw(raw):
    mx = get_max_raw()
    raw = max(MIN_RAW, min(mx, int(raw)))
    try:
        with open(BL_FILE, "w") as f:
            f.write(str(raw))
    except OSError:
        pass
    return raw


def get_pct():
    mx = get_max_raw()
    try:
        cur = int(open(BL_FILE).read().strip())
    except Exception:
        cur = load_saved_raw() or DEFAULT_RAW
    if cur <= MIN_RAW:
        return 1
    return max(1, min(100, int(round((cur - MIN_RAW) * 100.0 / (mx - MIN_RAW)))))


def set_pct(pct):
    pct = max(1, min(100, int(pct)))
    mx = get_max_raw()
    raw = int(round(MIN_RAW + (mx - MIN_RAW) * (pct / 100.0)))
    raw = write_raw(raw)
    save_raw(raw)
    return pct


class BrightnessService:
    def __init__(self, conn):
        self.conn = conn
        info = Gio.DBusNodeInfo.new_for_xml(INTROSPECTION_XML)
        self.iface = info.interfaces[0]
        conn.register_object(
            "/org/gnome/SettingsDaemon/Power",
            self.iface,
            self.on_method,
            self.on_get_prop,
            self.on_set_prop,
        )

    def emit_changed(self, pct):
        self.conn.emit_signal(
            None,
            "/org/gnome/SettingsDaemon/Power",
            "org.freedesktop.DBus.Properties",
            "PropertiesChanged",
            GLib.Variant("(sa{sv}as)", (
                "org.gnome.SettingsDaemon.Power.Screen",
                {"Brightness": GLib.Variant("i", pct)},
                [],
            )),
        )

    def on_method(self, conn, sender, path, iface, method, params, inv):
        cur = get_pct()
        if method == "StepUp":
            nxt = set_pct(cur + 10)
        elif method == "StepDown":
            nxt = set_pct(cur - 10)
        else:
            nxt = set_pct((cur + 25) % 100 or 100)
        self.emit_changed(nxt)
        inv.return_value(GLib.Variant("(ii)", (nxt, 0)))

    def on_get_prop(self, conn, sender, path, iface, prop):
        if prop == "Brightness":
            return GLib.Variant("i", get_pct())
        return None

    def on_set_prop(self, conn, sender, path, iface, prop, val):
        if prop == "Brightness":
            nxt = set_pct(val.get_int32())
            self.emit_changed(nxt)
            return True
        return False


def main():
    loop = GLib.MainLoop()
    signal.signal(signal.SIGTERM, lambda *a: loop.quit())
    signal.signal(signal.SIGINT, lambda *a: loop.quit())

    def on_bus_acquired(conn, name):
        svc = BrightnessService(conn)
        saved = load_saved_raw()
        if saved is not None:
            write_raw(saved)
        else:
            cur = None
            try:
                cur = int(open(BL_FILE).read().strip())
            except Exception:
                pass
            if cur is not None and MIN_RAW <= cur <= get_max_raw():
                save_raw(cur)
            else:
                write_raw(DEFAULT_RAW)
                save_raw(DEFAULT_RAW)
        pct = get_pct()
        svc.emit_changed(pct)
        print(f"mustang-brightnessd: registered {name} (cur={pct}%, saved={saved})", flush=True)

        def resync_once():
            svc.emit_changed(get_pct())
            return False

        GLib.timeout_add_seconds(3, resync_once)

    Gio.bus_own_name(
        Gio.BusType.SESSION,
        "org.gnome.SettingsDaemon.Power",
        Gio.BusNameOwnerFlags.REPLACE,
        on_bus_acquired,
        None,
        None,
    )
    loop.run()


if __name__ == "__main__":
    main()
