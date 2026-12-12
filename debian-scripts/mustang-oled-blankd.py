#!/usr/bin/env python3
"""True OLED #000000 Wayland LAYER_OVERLAY blanker controlled via /run/mustang-gui/oled-blankd.fifo."""
import os
import signal

import gi
gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GtkLayerShell", "0.1")
from gi.repository import Gdk, GLib, Gtk, GtkLayerShell

FIFO_PATH = "/run/mustang-gui/oled-blankd.fifo"


def main():
    os.makedirs(os.path.dirname(FIFO_PATH), exist_ok=True)
    if os.path.exists(FIFO_PATH):
        os.unlink(FIFO_PATH)
    os.mkfifo(FIFO_PATH, 0o666)
    os.chmod(FIFO_PATH, 0o666)
    fifo_fd = os.open(FIFO_PATH, os.O_RDWR | os.O_NONBLOCK)

    css = Gtk.CssProvider()
    css.load_from_data(b"window, box { background-color: #000000; background-image: none; border: none; }")
    Gtk.StyleContext.add_provider_for_screen(
        Gdk.Screen.get_default(), css, Gtk.STYLE_PROVIDER_PRIORITY_USER
    )

    win = Gtk.Window(type=Gtk.WindowType.TOPLEVEL)
    win.set_decorated(False)
    GtkLayerShell.init_for_window(win)
    GtkLayerShell.set_layer(win, GtkLayerShell.Layer.OVERLAY)
    GtkLayerShell.set_exclusive_zone(win, -1)
    GtkLayerShell.set_namespace(win, "mustang-oled-blank")
    for edge in (
        GtkLayerShell.Edge.TOP,
        GtkLayerShell.Edge.BOTTOM,
        GtkLayerShell.Edge.LEFT,
        GtkLayerShell.Edge.RIGHT,
    ):
        GtkLayerShell.set_anchor(win, edge, True)

    box = Gtk.Box()
    box.set_hexpand(True)
    box.set_vexpand(True)
    win.add(box)

    def on_cmd(fd, cond):
        try:
            data = os.read(fd, 64).decode("utf-8", "ignore").strip()
        except OSError:
            return True
        if not data:
            return True
        cmd = data.splitlines()[-1].strip()
        if cmd == "1":
            GtkLayerShell.set_keyboard_mode(win, GtkLayerShell.KeyboardMode.EXCLUSIVE)
            win.show_all()
            print("oled-blankd: BLANK ON (#000000 OVERLAY)", flush=True)
        elif cmd == "0":
            GtkLayerShell.set_keyboard_mode(win, GtkLayerShell.KeyboardMode.NONE)
            win.hide()
            print("oled-blankd: BLANK OFF", flush=True)
        return True

    GLib.io_add_watch(fifo_fd, GLib.IO_IN, on_cmd)
    signal.signal(signal.SIGTERM, lambda *a: GLib.idle_add(Gtk.main_quit))
    print(f"oled-blankd: ready on {FIFO_PATH} (pid={os.getpid()})", flush=True)
    Gtk.main()


if __name__ == "__main__":
    main()
