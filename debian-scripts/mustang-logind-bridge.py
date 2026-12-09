#!/usr/bin/env python3
import glob, os, stat, gi
gi.require_version("Gio", "2.0"); gi.require_version("GLib", "2.0")
from gi.repository import Gio, GLib

M_XML = '<node><interface name="org.freedesktop.login1.Manager"><method name="GetSession"><arg type="s" name="id" direction="in"/><arg type="o" name="p" direction="out"/></method><method name="GetSessionByPID"><arg type="u" name="pid" direction="in"/><arg type="o" name="p" direction="out"/></method><method name="GetSeat"><arg type="s" name="id" direction="in"/><arg type="o" name="p" direction="out"/></method><method name="ListSessions"><arg type="a(susso)" name="s" direction="out"/></method><signal name="PrepareForSleep"><arg type="b" name="start"/></signal></interface></node>'
S_XML = '<node><interface name="org.freedesktop.login1.Session"><method name="TakeControl"><arg type="b" name="force" direction="in"/></method><method name="ReleaseControl"/><method name="TakeDevice"><arg type="u" name="maj" direction="in"/><arg type="u" name="min" direction="in"/><arg type="h" name="fd" direction="out"/><arg type="b" name="paused" direction="out"/></method><method name="ReleaseDevice"><arg type="u" name="maj" direction="in"/><arg type="u" name="min" direction="in"/></method><method name="Activate"/><property name="Id" type="s" access="read"/><property name="Active" type="b" access="read"/><property name="State" type="s" access="read"/><property name="Type" type="s" access="read"/><property name="Class" type="s" access="read"/><property name="VTNr" type="u" access="read"/><property name="Seat" type="(so)" access="read"/><property name="Name" type="s" access="read"/><signal name="PauseDevice"><arg type="u" name="maj"/><arg type="u" name="min"/><arg type="s" name="t"/></signal><signal name="ResumeDevice"><arg type="u" name="maj"/><arg type="u" name="min"/><arg type="h" name="fd"/></signal></interface></node>'
T_XML = '<node><interface name="org.freedesktop.login1.Seat"><method name="SwitchTo"><arg type="u" name="vt" direction="in"/></method><property name="Id" type="s" access="read"/><property name="CanGraphical" type="b" access="read"/><property name="CanTTY" type="b" access="read"/><property name="ActiveSession" type="(so)" access="read"/></interface></node>'
SP, TP = "/org/freedesktop/login1/session/c1", "/org/freedesktop/login1/seat/seat0"
def find_dev(maj, mn):
    p = f"/dev/char/{maj}:{mn}"
    if os.path.exists(p): return p
    for pat in ("/dev/dri/*", "/dev/input/*", "/dev/*"):
        for c in glob.glob(pat):
            try:
                st = os.stat(c)
                if stat.S_ISCHR(st.st_mode) and os.major(st.st_rdev) == maj and os.minor(st.st_rdev) == mn: return c
            except OSError: pass
    return None

def m_call(c, s, p, i, m, par, inv):
    if m in ("GetSession", "GetSessionByPID"): inv.return_value(GLib.Variant("(o)", (SP,)))
    elif m == "GetSeat": inv.return_value(GLib.Variant("(o)", (TP,)))
    elif m == "ListSessions": inv.return_value(GLib.Variant("(a(susso))", ([("c1", 0, "root", "seat0", SP)],)))
    else: inv.return_dbus_error("org.freedesktop.DBus.Error.UnknownMethod", m)

def s_call(c, s, p, i, m, par, inv):
    if m in ("TakeControl", "ReleaseControl", "ReleaseDevice", "Activate"): inv.return_value(None)
    elif m == "TakeDevice":
        maj, mn = par.unpack(); dev = find_dev(maj, mn)
        if not dev: inv.return_dbus_error("org.freedesktop.DBus.Error.FileNotFound", f"{maj}:{mn}"); return
        try: fd = os.open(dev, os.O_RDWR | os.O_CLOEXEC | os.O_NONBLOCK)
        except OSError: fd = os.open(dev, os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK)
        fl = Gio.UnixFDList.new(); idx = fl.append(fd); os.close(fd)
        print(f"logind-bridge: TakeDevice {maj}:{mn} -> {dev}", flush=True)
        inv.return_value_with_unix_fd_list(GLib.Variant("(hb)", (idx, False)), fl)
    else: inv.return_dbus_error("org.freedesktop.DBus.Error.UnknownMethod", m)

def s_prop(c, s, p, i, k):
    return {"Id": GLib.Variant("s","c1"), "Active": GLib.Variant("b",True), "State": GLib.Variant("s","active"),
            "Type": GLib.Variant("s","wayland"), "Class": GLib.Variant("s","user"), "VTNr": GLib.Variant("u",1),
            "Seat": GLib.Variant("(so)",("seat0",TP)), "Name": GLib.Variant("s","root")}.get(k)

def t_call(c, s, p, i, m, par, inv):
    inv.return_value(None) if m == "SwitchTo" else inv.return_dbus_error("org.freedesktop.DBus.Error.UnknownMethod", m)

def t_prop(c, s, p, i, k):
    return {"Id": GLib.Variant("s","seat0"), "CanGraphical": GLib.Variant("b",True),
            "CanTTY": GLib.Variant("b",False), "ActiveSession": GLib.Variant("(so)",("c1",SP))}.get(k)

bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
bus.register_object("/org/freedesktop/login1", Gio.DBusNodeInfo.new_for_xml(M_XML).interfaces[0], m_call, None, None)
bus.register_object(SP, Gio.DBusNodeInfo.new_for_xml(S_XML).interfaces[0], s_call, s_prop, None)
bus.register_object(TP, Gio.DBusNodeInfo.new_for_xml(T_XML).interfaces[0], t_call, t_prop, None)
Gio.bus_own_name_on_connection(bus, "org.freedesktop.login1", Gio.BusNameOwnerFlags.NONE,
    lambda c, n: print(f"logind-bridge: acquired {n}", flush=True), None)
GLib.MainLoop().run()
