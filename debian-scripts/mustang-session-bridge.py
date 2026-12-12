#!/usr/bin/env python3
"""
mustang-session-bridge.py — Lightweight org.gnome.SessionManager D-Bus bridge for Phosh in chroot.

Wires Phosh Control Center's Restart (panel.restart) and Power Off (panel.poweroff) buttons to
Phosh's native EndSessionDialog confirmation popup, then triggers safe host-side Debian teardown
and clean Android reboot / hardware poweroff via /run/mustang-gui/return-android.fifo.
"""

import os
import signal
import sys
import time

import gi
gi.require_version("Gio", "2.0")
gi.require_version("GLib", "2.0")
from gi.repository import Gio, GLib

BUS_NAME = "org.gnome.SessionManager"
OBJ_PATH = "/org/gnome/SessionManager"
PRESENCE_PATH = "/org/gnome/SessionManager/Presence"
CLIENT_PATH = "/org/gnome/SessionManager/Client0"

END_DIALOG_DEST = "org.gnome.Shell"
END_DIALOG_PATH = "/org/gnome/SessionManager/EndSessionDialog"
END_DIALOG_IFACE = "org.gnome.SessionManager.EndSessionDialog"

RETURN_FIFO = "/run/mustang-gui/return-android.fifo"

SESSION_XML = """
<node>
  <interface name="org.gnome.SessionManager">
    <method name="RegisterClient">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="s" name="client_startup_id" direction="in"/>
      <arg type="o" name="client_id" direction="out"/>
    </method>
    <method name="UnregisterClient">
      <arg type="o" name="client_id" direction="in"/>
    </method>
    <method name="Inhibit">
      <arg type="s" name="app_id" direction="in"/>
      <arg type="u" name="toplevel_xid" direction="in"/>
      <arg type="s" name="reason" direction="in"/>
      <arg type="u" name="flags" direction="in"/>
      <arg type="u" name="inhibit_cookie" direction="out"/>
    </method>
    <method name="Uninhibit">
      <arg type="u" name="inhibit_cookie" direction="in"/>
    </method>
    <method name="IsInhibited">
      <arg type="u" name="flags" direction="in"/>
      <arg type="b" name="is_inhibited" direction="out"/>
    </method>
    <method name="IsSessionRunning">
      <arg type="b" name="running" direction="out"/>
    </method>
    <method name="CanShutdown">
      <arg type="b" name="is_available" direction="out"/>
    </method>
    <method name="Shutdown"/>
    <method name="Reboot"/>
    <method name="Logout">
      <arg type="u" name="mode" direction="in"/>
    </method>
    <property name="SessionName" type="s" access="read"/>
    <property name="SessionIsActive" type="b" access="read"/>
    <property name="InhibitedActions" type="u" access="read"/>
    <signal name="SessionRunning"/>
    <signal name="SessionOver"/>
  </interface>
</node>
"""

PRESENCE_XML = """
<node>
  <interface name="org.gnome.SessionManager.Presence">
    <method name="SetStatus">
      <arg type="u" name="status" direction="in"/>
    </method>
    <method name="SetStatusText">
      <arg type="s" name="status_text" direction="in"/>
    </method>
    <property name="status" type="u" access="readwrite"/>
    <property name="status-text" type="s" access="readwrite"/>
    <signal name="StatusChanged">
      <arg type="u" name="status"/>
    </signal>
    <signal name="StatusTextChanged">
      <arg type="s" name="status_text"/>
    </signal>
  </interface>
</node>
"""

CLIENT_XML = """
<node>
  <interface name="org.gnome.SessionManager.ClientPrivate">
    <method name="EndSessionResponse">
      <arg type="b" name="is_ok" direction="in"/>
      <arg type="s" name="reason" direction="in"/>
    </method>
    <signal name="QueryEndSession">
      <arg type="u" name="flags"/>
    </signal>
    <signal name="EndSession">
      <arg type="u" name="flags"/>
    </signal>
    <signal name="CancelEndSession"/>
    <signal name="Stop"/>
  </interface>
</node>
"""


def log(msg):
    sys.stderr.write(f"[session-bridge] {time.strftime('%H:%M:%S')} {msg}\n")
    sys.stderr.flush()


class SessionBridge:
    def __init__(self):
        self.conn = None
        self.inhibit_cookie = 0
        self.inhibited = {}
        self.status = 0
        self.status_text = ""
        self.triggered = False

    def trigger_host_action(self, action):
        if self.triggered:
            return
        self.triggered = True
        log(f"Triggering host action: {action}")
        try:
            fd = os.open(RETURN_FIFO, os.O_WRONLY | os.O_NONBLOCK)
            os.write(fd, (action + "\n").encode("ascii"))
            os.close(fd)
        except OSError as e:
            log(f"FIFO nonblock write failed ({e}), retrying blocking")
            try:
                with open(RETURN_FIFO, "w", encoding="ascii") as f:
                    f.write(action + "\n")
                    f.flush()
            except OSError as e2:
                log(f"FIFO write failed: {e2}")
                self.triggered = False

    def open_end_session_dialog(self, dialog_type, fallback_action):
        # dialog_type: 0=logout, 1=shutdown, 2=reboot
        log(f"Opening Phosh EndSessionDialog type={dialog_type} (fallback={fallback_action})")
        try:
            self.conn.call(
                END_DIALOG_DEST,
                END_DIALOG_PATH,
                END_DIALOG_IFACE,
                "Open",
                GLib.Variant("(uuuao)", (dialog_type, 0, 15, [])),
                None,
                Gio.DBusCallFlags.NONE,
                3000,
                None,
                self._on_open_dialog_done,
                fallback_action,
            )
        except Exception as e:
            log(f"Open EndSessionDialog threw {e}, running fallback {fallback_action}")
            self.trigger_host_action(fallback_action)

    def _on_open_dialog_done(self, conn, res, fallback_action):
        try:
            conn.call_finish(res)
            log("EndSessionDialog opened cleanly")
        except Exception as e:
            log(f"EndSessionDialog Open failed ({e}), running fallback {fallback_action}")
            self.trigger_host_action(fallback_action)

    def on_dialog_signal(self, conn, sender, obj_path, iface, sig_name, params):
        log(f"EndSessionDialog signal: {sig_name}")
        if sig_name in ("ConfirmedReboot", "ConfirmedLogout"):
            self.trigger_host_action("return")
        elif sig_name == "ConfirmedShutdown":
            self.trigger_host_action("poweroff")

    def on_session_method(self, conn, sender, obj_path, iface, method, params, invocation):
        if method == "RegisterClient":
            app_id, _ = params.unpack()
            log(f"RegisterClient({app_id}) -> {CLIENT_PATH}")
            invocation.return_value(GLib.Variant("(o)", (CLIENT_PATH,)))
        elif method == "UnregisterClient":
            invocation.return_value(None)
        elif method == "Inhibit":
            self.inhibit_cookie += 1
            _, _, _, flags = params.unpack()
            self.inhibited[self.inhibit_cookie] = flags
            invocation.return_value(GLib.Variant("(u)", (self.inhibit_cookie,)))
        elif method == "Uninhibit":
            (cookie,) = params.unpack()
            self.inhibited.pop(cookie, None)
            invocation.return_value(None)
        elif method == "IsInhibited":
            (flags,) = params.unpack()
            mask = 0
            for f in self.inhibited.values():
                mask |= f
            invocation.return_value(GLib.Variant("(b)", ((mask & flags) != 0,)))
        elif method == "IsSessionRunning":
            invocation.return_value(GLib.Variant("(b)", (True,)))
        elif method == "CanShutdown":
            invocation.return_value(GLib.Variant("(b)", (True,)))
        elif method == "Reboot":
            invocation.return_value(None)
            self.open_end_session_dialog(2, "return")
        elif method == "Shutdown":
            invocation.return_value(None)
            self.open_end_session_dialog(1, "poweroff")
        elif method == "Logout":
            invocation.return_value(None)
            self.open_end_session_dialog(2, "return")
        else:
            invocation.return_dbus_error(
                "org.freedesktop.DBus.Error.UnknownMethod",
                f"Unknown method {method}",
            )

    def on_session_get_prop(self, conn, sender, obj_path, iface, prop_name):
        if prop_name == "SessionName":
            return GLib.Variant("s", "phosh")
        if prop_name == "SessionIsActive":
            return GLib.Variant("b", True)
        if prop_name == "InhibitedActions":
            mask = 0
            for f in self.inhibited.values():
                mask |= f
            return GLib.Variant("u", mask)
        return None

    def on_presence_method(self, conn, sender, obj_path, iface, method, params, invocation):
        if method == "SetStatus":
            (self.status,) = params.unpack()
            invocation.return_value(None)
        elif method == "SetStatusText":
            (self.status_text,) = params.unpack()
            invocation.return_value(None)
        else:
            invocation.return_value(None)

    def on_presence_get_prop(self, conn, sender, obj_path, iface, prop_name):
        if prop_name == "status":
            return GLib.Variant("u", self.status)
        if prop_name == "status-text":
            return GLib.Variant("s", self.status_text)
        return None

    def on_presence_set_prop(self, conn, sender, obj_path, iface, prop_name, value):
        if prop_name == "status":
            self.status = value.get_uint32()
            return True
        if prop_name == "status-text":
            self.status_text = value.get_string()
            return True
        return False

    def on_client_method(self, conn, sender, obj_path, iface, method, params, invocation):
        invocation.return_value(None)

    def on_bus_acquired(self, conn, name):
        self.conn = conn
        sess_info = Gio.DBusNodeInfo.new_for_xml(SESSION_XML)
        pres_info = Gio.DBusNodeInfo.new_for_xml(PRESENCE_XML)
        cli_info = Gio.DBusNodeInfo.new_for_xml(CLIENT_XML)

        conn.register_object(
            OBJ_PATH,
            sess_info.interfaces[0],
            self.on_session_method,
            self.on_session_get_prop,
            None,
        )
        conn.register_object(
            PRESENCE_PATH,
            pres_info.interfaces[0],
            self.on_presence_method,
            self.on_presence_get_prop,
            self.on_presence_set_prop,
        )
        conn.register_object(
            CLIENT_PATH,
            cli_info.interfaces[0],
            self.on_client_method,
            None,
            None,
        )
        conn.signal_subscribe(
            None,
            END_DIALOG_IFACE,
            None,
            END_DIALOG_PATH,
            None,
            Gio.DBusSignalFlags.NONE,
            self.on_dialog_signal,
        )
        log(f"Registered {BUS_NAME} on session bus")

    def on_name_acquired(self, conn, name):
        log(f"Acquired bus name {name}")

    def on_name_lost(self, conn, name):
        log(f"Lost bus name {name}, exiting")
        loop.quit()


if __name__ == "__main__":
    bridge = SessionBridge()
    loop = GLib.MainLoop()
    signal.signal(signal.SIGTERM, lambda *_: loop.quit())
    signal.signal(signal.SIGINT, lambda *_: loop.quit())
    Gio.bus_own_name(
        Gio.BusType.SESSION,
        BUS_NAME,
        Gio.BusNameOwnerFlags.ALLOW_REPLACEMENT | Gio.BusNameOwnerFlags.REPLACE,
        bridge.on_bus_acquired,
        bridge.on_name_acquired,
        bridge.on_name_lost,
    )
    loop.run()
