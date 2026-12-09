#!/usr/bin/env python3
"""Floating Wayland layer-shell OSK toggle pill for Steam Desktop (Xwayland).

Runs on Phoc's Wayland session with KeyboardMode.NONE so tapping it toggles
the native X11 Onboard keyboard inside Steam's scoped Xwayland (without ever
stealing focus from Steam, and using XTest so keys work 100% reliably in X11).
Automatically exits if the watched Xwayland PID terminates.
"""
import os
import signal
import subprocess
import sys

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GtkLayerShell", "0.1")
from gi.repository import Gio, GLib, Gtk, GtkLayerShell


CSS = b"""
window, window.background {
    background-color: transparent;
}
button.osk-pill {
    background-color: rgba(24, 30, 42, 0.88);
    color: #eef3fb;
    border: 1px solid rgba(125, 175, 255, 0.50);
    border-radius: 16px;
    padding: 5px 12px;
    font-size: 13px;
    font-weight: 600;
    min-height: 28px;
    box-shadow: 0 2px 8px rgba(0, 0, 0, 0.45);
}
button.osk-pill.active {
    background-color: rgba(45, 118, 235, 0.92);
    border-color: rgba(180, 215, 255, 0.9);
    color: #ffffff;
}
"""


class OskToggleWindow(Gtk.Window):
    def __init__(self, watch_pid: int):
        super().__init__(type=Gtk.WindowType.TOPLEVEL)
        self.watch_pid = watch_pid
        self.visible_state = False
        self.onboard_bus_addr = os.environ.get("ONBOARD_BUS", "").strip()
        self.use_onboard = bool(self.onboard_bus_addr)

        screen = self.get_screen()
        visual = screen.get_rgba_visual()
        if visual is not None:
            self.set_visual(visual)
        self.set_app_paintable(True)
        self.set_decorated(False)
        self.set_accept_focus(False)
        self.set_focus_on_map(False)

        GtkLayerShell.init_for_window(self)
        GtkLayerShell.set_namespace(self, "mustang-steam-osk")
        GtkLayerShell.set_layer(self, GtkLayerShell.Layer.OVERLAY)
        GtkLayerShell.set_keyboard_mode(self, GtkLayerShell.KeyboardMode.NONE)
        GtkLayerShell.set_anchor(self, GtkLayerShell.Edge.TOP, True)
        GtkLayerShell.set_anchor(self, GtkLayerShell.Edge.RIGHT, True)
        GtkLayerShell.set_margin(self, GtkLayerShell.Edge.TOP, 40)
        GtkLayerShell.set_margin(self, GtkLayerShell.Edge.RIGHT, 12)
        GtkLayerShell.set_exclusive_zone(self, -1)

        provider = Gtk.CssProvider()
        provider.load_from_data(CSS)
        Gtk.StyleContext.add_provider_for_screen(
            screen, provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
        )

        self.btn = Gtk.Button(label="⌨ 键盘")
        self.btn.set_can_focus(False)
        self.btn.get_style_context().add_class("osk-pill")
        self.btn.connect("clicked", self.on_clicked)
        self.add(self.btn)

        self.proxy = None
        self._connect_dbus()
        GLib.timeout_add(1200, self._check_parent)
        self.show_all()

    def _connect_dbus(self):
        try:
            if self.use_onboard:
                conn = Gio.DBusConnection.new_for_address_sync(
                    self.onboard_bus_addr,
                    Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT
                    | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
                    None,
                    None,
                )
                self.proxy = Gio.DBusProxy.new_sync(
                    conn,
                    Gio.DBusProxyFlags.NONE,
                    None,
                    "org.onboard.Onboard",
                    "/org/onboard/Onboard/Keyboard",
                    "org.onboard.Onboard.Keyboard",
                    None,
                )
            else:
                self.proxy = Gio.DBusProxy.new_for_bus_sync(
                    Gio.BusType.SESSION,
                    Gio.DBusProxyFlags.NONE,
                    None,
                    "sm.puri.OSK0",
                    "/sm/puri/OSK0",
                    "sm.puri.OSK0",
                    None,
                )
            self.proxy.connect("g-properties-changed", self._on_props_changed)
            self._sync_state()
        except Exception as e:
            self.proxy = None
            sys.stderr.write(f"steam-arm-osk-toggle: dbus init failed: {e}\n")

    def _sync_state(self):
        if self.proxy is None:
            return
        val = self.proxy.get_cached_property("Visible")
        if val is not None:
            self._update_style(bool(val.get_boolean()))

    def _update_style(self, vis: bool):
        self.visible_state = vis
        ctx = self.btn.get_style_context()
        if vis:
            ctx.add_class("active")
            self.btn.set_label("⌨ 收起")
            self._nudge_login_above_osk()
        else:
            ctx.remove_class("active")
            self.btn.set_label("⌨ 键盘")

    def _nudge_login_above_osk(self):
        if not os.environ.get("DISPLAY"):
            return
        try:
            subprocess.Popen(
                [
                    "/bin/sh",
                    "-c",
                    'WID=$(xwininfo -root -tree 2>/dev/null | awk \'/"Sign in to Steam"/ {print $1; exit}\'); '
                    '[ -n "$WID" ] && eval $(xdotool getwindowgeometry --shell "$WID" 2>/dev/null) && '
                    '[ "${Y:-0}" -gt 50 ] && xdotool windowmove "$WID" "$X" 12',
                ],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        except Exception:
            pass

    def _on_props_changed(self, _proxy, changed, _invalidated):
        v = changed.lookup_value("Visible", GLib.VariantType.new("b"))
        if v is not None:
            self._update_style(bool(v.get_boolean()))

    def on_clicked(self, _btn):
        if self.proxy is None:
            self._connect_dbus()
        if self.proxy is None:
            return
        target = not self.visible_state
        try:
            if self.use_onboard:
                method = "Show" if target else "Hide"
                self.proxy.call_sync(method, None, Gio.DBusCallFlags.NONE, 1500, None)
            else:
                self.proxy.call_sync(
                    "SetVisible",
                    GLib.Variant("(b)", (target,)),
                    Gio.DBusCallFlags.NONE,
                    1500,
                    None,
                )
            self._update_style(target)
        except Exception as e:
            sys.stderr.write(f"steam-arm-osk-toggle: toggle failed: {e}\n")
            self.proxy = None

    def _check_parent(self):
        if self.watch_pid > 0:
            try:
                os.kill(self.watch_pid, 0)
            except OSError:
                Gtk.main_quit()
                return False
        if self.proxy is None and self.use_onboard:
            self._connect_dbus()
        return True


def main():
    watch_pid = int(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1].isdigit() else 0
    signal.signal(signal.SIGTERM, lambda *_: Gtk.main_quit())
    signal.signal(signal.SIGINT, lambda *_: Gtk.main_quit())
    OskToggleWindow(watch_pid)
    Gtk.main()


if __name__ == "__main__":
    main()
