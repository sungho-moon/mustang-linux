#!/usr/bin/env python3
"""
mustang-mm-bridge.py — Lightweight ModemManager1 D-Bus bridge for Pixel 10 Pro XL (MosaicOS Relay).

Exposes Android's live Exynos 5400 cellular modem (rmnet1/rmnet2) to NetworkManager, Phosh
(top bar signal indicator + Quick Settings Mobile Data tile), and GNOME Settings (Mobile Network panel)
using a safe dummy netdev (wwan0) as the NM data port so Android's rmnet* interfaces are never torn down.
"""

import json
import os
import signal
import subprocess
import sys
import time

import gi
gi.require_version("Gio", "2.0")
gi.require_version("GLib", "2.0")
from gi.repository import Gio, GLib

BUS_NAME = "org.freedesktop.ModemManager1"
ROOT_PATH = "/org/freedesktop/ModemManager1"
MODEM_PATH = "/org/freedesktop/ModemManager1/Modem/0"
SIM_PATH = "/org/freedesktop/ModemManager1/SIM/0"
BEARER_PATH = "/org/freedesktop/ModemManager1/Bearer/0"

RADIO_INFO_PATH = "/run/mustang-gui/radio-info.json"
ROUTE_SCRIPT = "/usr/local/bin/mustang-cellular-route.sh"
DUMMY_IFACE = "wwan0"

# ModemManager enums
MM_MODEM_CAPABILITY_GSM_UMTS = 1 << 2
MM_MODEM_CAPABILITY_LTE = 1 << 3
MM_MODEM_CAPABILITY_5GNR = 1 << 5

MM_MODEM_LOCK_NONE = 1

MM_MODEM_STATE_DISABLED = 3
MM_MODEM_STATE_ENABLED = 6
MM_MODEM_STATE_REGISTERED = 8
MM_MODEM_STATE_DISCONNECTING = 9
MM_MODEM_STATE_CONNECTING = 10
MM_MODEM_STATE_CONNECTED = 11

MM_MODEM_STATE_CHANGE_REASON_USER_REQUESTED = 1

MM_MODEM_POWER_STATE_LOW = 2
MM_MODEM_POWER_STATE_ON = 3

MM_MODEM_PORT_TYPE_NET = 2

MM_MODEM_ACCESS_TECHNOLOGY_UMTS = 1 << 5
MM_MODEM_ACCESS_TECHNOLOGY_HSPA_PLUS = 1 << 8
MM_MODEM_ACCESS_TECHNOLOGY_LTE = 1 << 14
MM_MODEM_ACCESS_TECHNOLOGY_5GNR = 1 << 15

MM_MODEM_MODE_2G = 1 << 1
MM_MODEM_MODE_3G = 1 << 2
MM_MODEM_MODE_4G = 1 << 3
MM_MODEM_MODE_5G = 1 << 4

MM_BEARER_IP_FAMILY_IPV4 = 1 << 0
MM_BEARER_IP_FAMILY_IPV6 = 1 << 1
MM_BEARER_IP_FAMILY_IPV4V6 = 1 << 2

MM_BEARER_IP_METHOD_UNKNOWN = 0
MM_BEARER_IP_METHOD_STATIC = 2

MM_MODEM_3GPP_REGISTRATION_STATE_HOME = 1
MM_MODEM_3GPP_REGISTRATION_STATE_ROAMING = 5

MM_SIM_TYPE_PHYSICAL = 1

OBJECT_MANAGER_XML = """
<node>
  <interface name="org.freedesktop.DBus.ObjectManager">
    <method name="GetManagedObjects">
      <arg type="a{oa{sa{sv}}}" name="objects" direction="out"/>
    </method>
    <signal name="InterfacesAdded">
      <arg type="o" name="object"/>
      <arg type="a{sa{sv}}" name="interfaces"/>
    </signal>
    <signal name="InterfacesRemoved">
      <arg type="o" name="object"/>
      <arg type="as" name="interfaces"/>
    </signal>
  </interface>
</node>
"""

MM_ROOT_XML = """
<node>
  <interface name="org.freedesktop.ModemManager1">
    <method name="ScanDevices"/>
    <method name="SetLogging">
      <arg type="s" name="level" direction="in"/>
    </method>
    <method name="ReportKernelEvent">
      <arg type="a{sv}" name="properties" direction="in"/>
    </method>
    <method name="InhibitDevice">
      <arg type="s" name="uid" direction="in"/>
      <arg type="b" name="inhibit" direction="in"/>
    </method>
    <property type="s" name="Version" access="read"/>
  </interface>
</node>
"""

MODEM_XML = """
<node>
  <interface name="org.freedesktop.ModemManager1.Modem">
    <method name="Enable">
      <arg type="b" name="enable" direction="in"/>
    </method>
    <method name="ListBearers">
      <arg type="ao" name="bearers" direction="out"/>
    </method>
    <method name="CreateBearer">
      <arg type="a{sv}" name="properties" direction="in"/>
      <arg type="o" name="path" direction="out"/>
    </method>
    <method name="DeleteBearer">
      <arg type="o" name="bearer" direction="in"/>
    </method>
    <method name="Reset"/>
    <method name="FactoryReset">
      <arg type="s" name="code" direction="in"/>
    </method>
    <method name="SetPowerState">
      <arg type="u" name="state" direction="in"/>
    </method>
    <method name="SetCurrentCapabilities">
      <arg type="u" name="capabilities" direction="in"/>
    </method>
    <method name="SetCurrentModes">
      <arg type="(uu)" name="modes" direction="in"/>
    </method>
    <method name="SetCurrentBands">
      <arg type="au" name="bands" direction="in"/>
    </method>
    <method name="SetPrimarySimSlot">
      <arg type="u" name="sim_slot" direction="in"/>
    </method>
    <method name="GetCellInfo">
      <arg type="aa{sv}" name="cell_info" direction="out"/>
    </method>
    <method name="Command">
      <arg type="s" name="cmd" direction="in"/>
      <arg type="u" name="timeout" direction="in"/>
      <arg type="s" name="response" direction="out"/>
    </method>
    <signal name="StateChanged">
      <arg type="i" name="old"/>
      <arg type="i" name="new"/>
      <arg type="u" name="reason"/>
    </signal>
    <property type="o" name="Sim" access="read"/>
    <property type="ao" name="SimSlots" access="read"/>
    <property type="u" name="PrimarySimSlot" access="read"/>
    <property type="ao" name="Bearers" access="read"/>
    <property type="au" name="SupportedCapabilities" access="read"/>
    <property type="u" name="CurrentCapabilities" access="read"/>
    <property type="u" name="MaxBearers" access="read"/>
    <property type="u" name="MaxActiveBearers" access="read"/>
    <property type="u" name="MaxActiveMultiplexedBearers" access="read"/>
    <property type="s" name="Manufacturer" access="read"/>
    <property type="s" name="Model" access="read"/>
    <property type="s" name="Revision" access="read"/>
    <property type="s" name="CarrierConfiguration" access="read"/>
    <property type="s" name="CarrierConfigurationRevision" access="read"/>
    <property type="s" name="HardwareRevision" access="read"/>
    <property type="s" name="DeviceIdentifier" access="read"/>
    <property type="s" name="Device" access="read"/>
    <property type="s" name="Physdev" access="read"/>
    <property type="as" name="Drivers" access="read"/>
    <property type="s" name="Plugin" access="read"/>
    <property type="s" name="PrimaryPort" access="read"/>
    <property type="a(su)" name="Ports" access="read"/>
    <property type="s" name="EquipmentIdentifier" access="read"/>
    <property type="u" name="UnlockRequired" access="read"/>
    <property type="a{uu}" name="UnlockRetries" access="read"/>
    <property type="i" name="State" access="read"/>
    <property type="u" name="StateFailedReason" access="read"/>
    <property type="u" name="AccessTechnologies" access="read"/>
    <property type="(ub)" name="SignalQuality" access="read"/>
    <property type="as" name="OwnNumbers" access="read"/>
    <property type="u" name="PowerState" access="read"/>
    <property type="a(uu)" name="SupportedModes" access="read"/>
    <property type="(uu)" name="CurrentModes" access="read"/>
    <property type="au" name="SupportedBands" access="read"/>
    <property type="au" name="CurrentBands" access="read"/>
    <property type="u" name="SupportedIpFamilies" access="read"/>
  </interface>
</node>
"""

MODEM_3GPP_XML = """
<node>
  <interface name="org.freedesktop.ModemManager1.Modem.Modem3gpp">
    <method name="Register">
      <arg type="s" name="operator_id" direction="in"/>
    </method>
    <method name="Scan">
      <arg type="aa{sv}" name="results" direction="out"/>
    </method>
    <method name="SetEpsUeModeOperation">
      <arg type="u" name="mode" direction="in"/>
    </method>
    <method name="SetInitialEpsBearerSettings">
      <arg type="a{sv}" name="settings" direction="in"/>
    </method>
    <method name="SetNr5gRegistrationSettings">
      <arg type="a{sv}" name="properties" direction="in"/>
    </method>
    <method name="DisableFacilityLock">
      <arg type="(us)" name="properties" direction="in"/>
    </method>
    <method name="SetCarrierLock">
      <arg type="ay" name="data" direction="in"/>
    </method>
    <method name="SetPacketServiceState">
      <arg type="u" name="state" direction="in"/>
    </method>
    <property type="s" name="Imei" access="read"/>
    <property type="u" name="RegistrationState" access="read"/>
    <property type="a{sv}" name="NetworkRejection" access="read"/>
    <property type="s" name="OperatorCode" access="read"/>
    <property type="s" name="OperatorName" access="read"/>
    <property type="u" name="EnabledFacilityLocks" access="read"/>
    <property type="u" name="SubscriptionState" access="read"/>
    <property type="u" name="EpsUeModeOperation" access="read"/>
    <property type="a(ubay)" name="Pco" access="read"/>
    <property type="o" name="InitialEpsBearer" access="read"/>
    <property type="a{sv}" name="InitialEpsBearerSettings" access="read"/>
    <property type="u" name="PacketServiceState" access="read"/>
    <property type="a{sv}" name="Nr5gRegistrationSettings" access="read"/>
  </interface>
</node>
"""

MODEM_SIMPLE_XML = """
<node>
  <interface name="org.freedesktop.ModemManager1.Modem.Simple">
    <method name="Connect">
      <arg type="a{sv}" name="properties" direction="in"/>
      <arg type="o" name="bearer" direction="out"/>
    </method>
    <method name="Disconnect">
      <arg type="o" name="bearer" direction="in"/>
    </method>
    <method name="GetStatus">
      <arg type="a{sv}" name="properties" direction="out"/>
    </method>
  </interface>
</node>
"""

MODEM_SIGNAL_XML = """
<node>
  <interface name="org.freedesktop.ModemManager1.Modem.Signal">
    <method name="Setup">
      <arg type="u" name="rate" direction="in"/>
    </method>
    <method name="SetupThresholds">
      <arg type="a{sv}" name="settings" direction="in"/>
    </method>
    <property type="u" name="Rate" access="read"/>
    <property type="u" name="RssiThreshold" access="read"/>
    <property type="b" name="ErrorRateThreshold" access="read"/>
    <property type="a{sv}" name="Cdma" access="read"/>
    <property type="a{sv}" name="Evdo" access="read"/>
    <property type="a{sv}" name="Gsm" access="read"/>
    <property type="a{sv}" name="Umts" access="read"/>
    <property type="a{sv}" name="Lte" access="read"/>
    <property type="a{sv}" name="Nr5g" access="read"/>
  </interface>
</node>
"""

SIM_XML = """
<node>
  <interface name="org.freedesktop.ModemManager1.Sim">
    <method name="SendPin">
      <arg type="s" name="pin" direction="in"/>
    </method>
    <method name="SendPuk">
      <arg type="s" name="puk" direction="in"/>
      <arg type="s" name="pin" direction="in"/>
    </method>
    <method name="EnablePin">
      <arg type="s" name="pin" direction="in"/>
      <arg type="b" name="enabled" direction="in"/>
    </method>
    <method name="ChangePin">
      <arg type="s" name="old_pin" direction="in"/>
      <arg type="s" name="new_pin" direction="in"/>
    </method>
    <method name="SetPreferredNetworks">
      <arg type="a(su)" name="preferred_networks" direction="in"/>
    </method>
    <property type="b" name="Active" access="read"/>
    <property type="s" name="SimIdentifier" access="read"/>
    <property type="s" name="Imsi" access="read"/>
    <property type="s" name="Eid" access="read"/>
    <property type="s" name="OperatorIdentifier" access="read"/>
    <property type="s" name="OperatorName" access="read"/>
    <property type="as" name="EmergencyNumbers" access="read"/>
    <property type="a(su)" name="PreferredNetworks" access="read"/>
    <property type="ay" name="Gid1" access="read"/>
    <property type="ay" name="Gid2" access="read"/>
    <property type="u" name="SimType" access="read"/>
    <property type="u" name="EsimStatus" access="read"/>
    <property type="u" name="Removability" access="read"/>
  </interface>
</node>
"""

BEARER_XML = """
<node>
  <interface name="org.freedesktop.ModemManager1.Bearer">
    <method name="Connect"/>
    <method name="Disconnect"/>
    <property type="s" name="Interface" access="read"/>
    <property type="b" name="Connected" access="read"/>
    <property type="(ss)" name="ConnectionError" access="read"/>
    <property type="b" name="Suspended" access="read"/>
    <property type="b" name="Multiplexed" access="read"/>
    <property type="a{sv}" name="Ip4Config" access="read"/>
    <property type="a{sv}" name="Ip6Config" access="read"/>
    <property type="a{sv}" name="Stats" access="read"/>
    <property type="b" name="ReloadStatsSupported" access="read"/>
    <property type="u" name="IpTimeout" access="read"/>
    <property type="u" name="BearerType" access="read"/>
    <property type="i" name="ProfileId" access="read"/>
    <property type="a{sv}" name="Properties" access="read"/>
  </interface>
</node>
"""


def run_cmd(args):
    try:
        r = subprocess.run(args, capture_output=True, text=True, timeout=5)
        return r.returncode, r.stdout.strip(), r.stderr.strip()
    except Exception as e:
        return 1, "", str(e)


def ensure_dummy_iface():
    rc, _, _ = run_cmd(["ip", "link", "show", DUMMY_IFACE])
    if rc != 0:
        run_cmd(["ip", "link", "add", DUMMY_IFACE, "type", "dummy"])
    run_cmd(["ip", "link", "set", DUMMY_IFACE, "up"])


def read_rmnet_stats():
    rx_bytes = 0
    tx_bytes = 0
    try:
        for name in os.listdir("/sys/class/net"):
            if not name.startswith("rmnet"):
                continue
            base = f"/sys/class/net/{name}/statistics"
            try:
                rx_bytes += int(open(f"{base}/rx_bytes").read().strip())
                tx_bytes += int(open(f"{base}/tx_bytes").read().strip())
            except Exception:
                pass
    except Exception:
        pass
    return rx_bytes, tx_bytes


def load_radio_info():
    info = {
        "operator_name": "中国联通",
        "operator_code": "46001",
        "is_roaming": False,
        "sim_operator_name": "China Unicom",
        "sim_operator_code": "46009",
        "imsi": "460090000000000",
        "network_type": "LTE",
        "nr_5g": False,
        "serial": "mustang-exynos5400",
        "apn": "3gnet",
    }
    try:
        if os.path.exists(RADIO_INFO_PATH):
            data = json.load(open(RADIO_INFO_PATH, "r", encoding="utf-8"))
            for k, v in data.items():
                if v is not None and v != "":
                    info[k] = v
    except Exception as e:
        print(f"[mm-bridge] warn reading {RADIO_INFO_PATH}: {e}", flush=True)
    return info


class MustangMMBridge:
    def __init__(self):
        self.conn = None
        self.info = load_radio_info()
        self.state = MM_MODEM_STATE_REGISTERED
        self.power_state = MM_MODEM_POWER_STATE_ON
        self.bearer_connected = False
        self.connected_since = 0.0
        self.signal_rate = 0
        self.current_modes = (
            MM_MODEM_MODE_2G | MM_MODEM_MODE_3G | MM_MODEM_MODE_4G | MM_MODEM_MODE_5G,
            MM_MODEM_MODE_5G if self.info.get("nr_5g") else MM_MODEM_MODE_4G,
        )
        self.bearer_props = {
            "apn": GLib.Variant("s", self.info.get("apn", "3gnet")),
            "ip-type": GLib.Variant("u", MM_BEARER_IP_FAMILY_IPV4),
        }
        self.initial_eps_settings = {
            "apn": GLib.Variant("s", self.info.get("apn", "3gnet")),
        }

    def access_tech(self):
        nt = str(self.info.get("network_type", "LTE")).upper()
        if self.info.get("nr_5g") or "NR" in nt or "5G" in nt:
            return MM_MODEM_ACCESS_TECHNOLOGY_5GNR
        if "LTE" in nt or "4G" in nt:
            return MM_MODEM_ACCESS_TECHNOLOGY_LTE
        if "HSPA" in nt:
            return MM_MODEM_ACCESS_TECHNOLOGY_HSPA_PLUS
        if "UMTS" in nt or "3G" in nt:
            return MM_MODEM_ACCESS_TECHNOLOGY_UMTS
        return MM_MODEM_ACCESS_TECHNOLOGY_LTE

    def registration_state(self):
        return (
            MM_MODEM_3GPP_REGISTRATION_STATE_ROAMING
            if self.info.get("is_roaming")
            else MM_MODEM_3GPP_REGISTRATION_STATE_HOME
        )

    def _emit_props_changed(self, path, iface, changed_dict):
        if not self.conn:
            return
        try:
            self.conn.emit_signal(
                None,
                path,
                "org.freedesktop.DBus.Properties",
                "PropertiesChanged",
                GLib.Variant("(sa{sv}as)", (iface, changed_dict, [])),
            )
        except Exception as e:
            print(f"[mm-bridge] PropertiesChanged err on {path} {iface}: {e}", flush=True)

    def _set_state(self, new_state, reason=MM_MODEM_STATE_CHANGE_REASON_USER_REQUESTED):
        old_state = self.state
        if old_state == new_state:
            return
        self.state = new_state
        print(f"[mm-bridge] state {old_state} -> {new_state}", flush=True)
        self._emit_props_changed(
            MODEM_PATH,
            "org.freedesktop.ModemManager1.Modem",
            {
                "State": GLib.Variant("i", self.state),
                "PowerState": GLib.Variant("u", self.power_state),
                "Bearers": GLib.Variant("ao", [BEARER_PATH]),
            },
        )
        if self.conn:
            try:
                self.conn.emit_signal(
                    None,
                    MODEM_PATH,
                    "org.freedesktop.ModemManager1.Modem",
                    "StateChanged",
                    GLib.Variant("(iiu)", (old_state, new_state, reason)),
                )
            except Exception as e:
                print(f"[mm-bridge] StateChanged err: {e}", flush=True)

    def _do_connect(self, props=None):
        ensure_dummy_iface()
        if props:
            for k, v in props.items():
                if isinstance(v, GLib.Variant):
                    self.bearer_props[k] = v
        rc, out, err = run_cmd([ROUTE_SCRIPT, "enable"])
        print(f"[mm-bridge] route enable rc={rc} out={out!r} err={err!r}", flush=True)
        # Ensure dummy wwan0 never holds a default route in main table
        run_cmd(["ip", "route", "del", "default", "dev", DUMMY_IFACE])
        self.power_state = MM_MODEM_POWER_STATE_ON
        self.bearer_connected = True
        self.connected_since = time.monotonic()
        self._emit_props_changed(
            BEARER_PATH,
            "org.freedesktop.ModemManager1.Bearer",
            {
                "Connected": GLib.Variant("b", True),
                "Ip4Config": self.get_bearer_prop("Ip4Config"),
                "Ip6Config": self.get_bearer_prop("Ip6Config"),
            },
        )
        self._set_state(MM_MODEM_STATE_CONNECTED)

    def _do_disconnect(self, target_state=MM_MODEM_STATE_REGISTERED):
        rc, out, err = run_cmd([ROUTE_SCRIPT, "disable"])
        print(f"[mm-bridge] route disable rc={rc} out={out!r} err={err!r}", flush=True)
        self.bearer_connected = False
        self.connected_since = 0.0
        self._emit_props_changed(
            BEARER_PATH,
            "org.freedesktop.ModemManager1.Bearer",
            {
                "Connected": GLib.Variant("b", False),
                "Ip4Config": self.get_bearer_prop("Ip4Config"),
                "Ip6Config": self.get_bearer_prop("Ip6Config"),
            },
        )
        self._set_state(target_state)

    # ---------- Property dictionaries ----------
    def all_modem_props(self):
        caps = MM_MODEM_CAPABILITY_GSM_UMTS | MM_MODEM_CAPABILITY_LTE | MM_MODEM_CAPABILITY_5GNR
        all_modes = MM_MODEM_MODE_2G | MM_MODEM_MODE_3G | MM_MODEM_MODE_4G | MM_MODEM_MODE_5G
        lte_modes = MM_MODEM_MODE_2G | MM_MODEM_MODE_3G | MM_MODEM_MODE_4G
        g3_modes = MM_MODEM_MODE_2G | MM_MODEM_MODE_3G
        return {
            "Sim": GLib.Variant("o", SIM_PATH),
            "SimSlots": GLib.Variant("ao", [SIM_PATH]),
            "PrimarySimSlot": GLib.Variant("u", 1),
            "Bearers": GLib.Variant("ao", [BEARER_PATH]),
            "SupportedCapabilities": GLib.Variant("au", [caps]),
            "CurrentCapabilities": GLib.Variant("u", caps),
            "MaxBearers": GLib.Variant("u", 1),
            "MaxActiveBearers": GLib.Variant("u", 1),
            "MaxActiveMultiplexedBearers": GLib.Variant("u", 0),
            "Manufacturer": GLib.Variant("s", "Google / Samsung"),
            "Model": GLib.Variant("s", "Pixel 10 Pro XL 5G (Exynos 5400)"),
            "Revision": GLib.Variant("s", "MosaicOS-Relay"),
            "CarrierConfiguration": GLib.Variant("s", self.info.get("operator_name", "China Unicom")),
            "CarrierConfigurationRevision": GLib.Variant("s", "1.0"),
            "HardwareRevision": GLib.Variant("s", "mustang"),
            "DeviceIdentifier": GLib.Variant("s", "mustang-exynos5400-sim0"),
            "Device": GLib.Variant("s", f"/sys/devices/virtual/net/{DUMMY_IFACE}"),
            "Physdev": GLib.Variant("s", f"/sys/devices/virtual/net/{DUMMY_IFACE}"),
            "Drivers": GLib.Variant("as", ["mustang-ril"]),
            "Plugin": GLib.Variant("s", "generic"),
            "PrimaryPort": GLib.Variant("s", DUMMY_IFACE),
            "Ports": GLib.Variant("a(su)", [(DUMMY_IFACE, MM_MODEM_PORT_TYPE_NET)]),
            "EquipmentIdentifier": GLib.Variant("s", str(self.info.get("serial", "mustang-exynos5400"))),
            "UnlockRequired": GLib.Variant("u", MM_MODEM_LOCK_NONE),
            "UnlockRetries": GLib.Variant("a{uu}", {}),
            "State": GLib.Variant("i", self.state),
            "StateFailedReason": GLib.Variant("u", 0),
            "AccessTechnologies": GLib.Variant("u", self.access_tech()),
            "SignalQuality": GLib.Variant("(ub)", (85, True)),
            "OwnNumbers": GLib.Variant("as", []),
            "PowerState": GLib.Variant("u", self.power_state),
            "SupportedModes": GLib.Variant(
                "a(uu)",
                [
                    (all_modes, MM_MODEM_MODE_5G),
                    (lte_modes, MM_MODEM_MODE_4G),
                    (g3_modes, MM_MODEM_MODE_3G),
                ],
            ),
            "CurrentModes": GLib.Variant("(uu)", self.current_modes),
            "SupportedBands": GLib.Variant("au", [0]),
            "CurrentBands": GLib.Variant("au", [0]),
            "SupportedIpFamilies": GLib.Variant(
                "u", MM_BEARER_IP_FAMILY_IPV4 | MM_BEARER_IP_FAMILY_IPV6 | MM_BEARER_IP_FAMILY_IPV4V6
            ),
        }

    def all_modem_3gpp_props(self):
        return {
            "Imei": GLib.Variant("s", str(self.info.get("serial", "mustang-exynos5400"))),
            "RegistrationState": GLib.Variant("u", self.registration_state()),
            "NetworkRejection": GLib.Variant("a{sv}", {}),
            "OperatorCode": GLib.Variant("s", str(self.info.get("operator_code", "46001"))),
            "OperatorName": GLib.Variant("s", str(self.info.get("operator_name", "中国联通"))),
            "EnabledFacilityLocks": GLib.Variant("u", 0),
            "SubscriptionState": GLib.Variant("u", 0),
            "EpsUeModeOperation": GLib.Variant("u", 0),
            "Pco": GLib.Variant("a(ubay)", []),
            "InitialEpsBearer": GLib.Variant("o", "/"),
            "InitialEpsBearerSettings": GLib.Variant("a{sv}", self.initial_eps_settings),
            "PacketServiceState": GLib.Variant("u", 2),
            "Nr5gRegistrationSettings": GLib.Variant("a{sv}", {}),
        }

    def all_modem_signal_props(self):
        return {
            "Rate": GLib.Variant("u", self.signal_rate),
            "RssiThreshold": GLib.Variant("u", 0),
            "ErrorRateThreshold": GLib.Variant("b", False),
            "Cdma": GLib.Variant("a{sv}", {}),
            "Evdo": GLib.Variant("a{sv}", {}),
            "Gsm": GLib.Variant("a{sv}", {}),
            "Umts": GLib.Variant("a{sv}", {}),
            "Lte": GLib.Variant("a{sv}", {"rsrp": GLib.Variant("d", -85.0), "rsrq": GLib.Variant("d", -8.0)}),
            "Nr5g": GLib.Variant("a{sv}", {}),
        }

    def all_sim_props(self):
        imsi = str(self.info.get("imsi", "460090000000000"))
        return {
            "Active": GLib.Variant("b", True),
            "SimIdentifier": GLib.Variant("s", f"8986{imsi[:15]}"),
            "Imsi": GLib.Variant("s", imsi),
            "Eid": GLib.Variant("s", ""),
            "OperatorIdentifier": GLib.Variant("s", str(self.info.get("sim_operator_code", "46009"))),
            "OperatorName": GLib.Variant("s", str(self.info.get("sim_operator_name", "China Unicom"))),
            "EmergencyNumbers": GLib.Variant("as", ["110", "119", "120", "112"]),
            "PreferredNetworks": GLib.Variant("a(su)", []),
            "Gid1": GLib.Variant("ay", b""),
            "Gid2": GLib.Variant("ay", b""),
            "SimType": GLib.Variant("u", MM_SIM_TYPE_PHYSICAL),
            "EsimStatus": GLib.Variant("u", 0),
            "Removability": GLib.Variant("u", 1),
        }

    def get_bearer_prop(self, prop_name):
        return self.all_bearer_props()[prop_name]

    def all_bearer_props(self):
        rx_b, tx_b = read_rmnet_stats()
        dur = int(time.monotonic() - self.connected_since) if self.bearer_connected and self.connected_since else 0
        if self.bearer_connected:
            ip4 = {
                "method": GLib.Variant("u", MM_BEARER_IP_METHOD_STATIC),
                "address": GLib.Variant("s", "100.64.99.2"),
                "prefix": GLib.Variant("u", 30),
                "gateway": GLib.Variant("s", "100.64.99.1"),
                "dns1": GLib.Variant("s", "223.5.5.5"),
                "dns2": GLib.Variant("s", "119.29.29.29"),
                "mtu": GLib.Variant("u", 1420),
            }
        else:
            ip4 = {"method": GLib.Variant("u", MM_BEARER_IP_METHOD_UNKNOWN)}
        ip6 = {"method": GLib.Variant("u", MM_BEARER_IP_METHOD_UNKNOWN)}
        return {
            "Interface": GLib.Variant("s", DUMMY_IFACE),
            "Connected": GLib.Variant("b", self.bearer_connected),
            "ConnectionError": GLib.Variant("(ss)", ("", "")),
            "Suspended": GLib.Variant("b", False),
            "Multiplexed": GLib.Variant("b", False),
            "Ip4Config": GLib.Variant("a{sv}", ip4),
            "Ip6Config": GLib.Variant("a{sv}", ip6),
            "Stats": GLib.Variant(
                "a{sv}",
                {
                    "duration": GLib.Variant("u", dur),
                    "rx-bytes": GLib.Variant("t", rx_b),
                    "tx-bytes": GLib.Variant("t", tx_b),
                },
            ),
            "ReloadStatsSupported": GLib.Variant("b", True),
            "IpTimeout": GLib.Variant("u", 20),
            "BearerType": GLib.Variant("u", 1),
            "ProfileId": GLib.Variant("i", -1),
            "Properties": GLib.Variant("a{sv}", self.bearer_props),
        }

    # ---------- D-Bus Handlers ----------
    def handle_objmgr_method(self, conn, sender, path, iface, method, params, inv):
        if method == "GetManagedObjects":
            managed = {
                MODEM_PATH: {
                    "org.freedesktop.ModemManager1.Modem": self.all_modem_props(),
                    "org.freedesktop.ModemManager1.Modem.Modem3gpp": self.all_modem_3gpp_props(),
                    "org.freedesktop.ModemManager1.Modem.Simple": {},
                    "org.freedesktop.ModemManager1.Modem.Signal": self.all_modem_signal_props(),
                }
            }
            inv.return_value(GLib.Variant("(a{oa{sa{sv}}})", (managed,)))
        else:
            inv.return_dbus_error("org.freedesktop.DBus.Error.UnknownMethod", method)

    def handle_root_method(self, conn, sender, path, iface, method, params, inv):
        inv.return_value(None)

    def handle_root_get_prop(self, conn, sender, path, iface, prop):
        if prop == "Version":
            return GLib.Variant("s", "1.22.0")
        return None

    def handle_modem_method(self, conn, sender, path, iface, method, params, inv):
        print(f"[mm-bridge] Modem.{method}({params.unpack() if params else ()})", flush=True)
        if method == "Enable":
            (enable,) = params.unpack()
            if enable:
                self.power_state = MM_MODEM_POWER_STATE_ON
                if self.state == MM_MODEM_STATE_DISABLED:
                    self._set_state(MM_MODEM_STATE_REGISTERED)
            else:
                self.power_state = MM_MODEM_POWER_STATE_LOW
                self._do_disconnect(target_state=MM_MODEM_STATE_DISABLED)
            inv.return_value(None)
        elif method == "ListBearers":
            inv.return_value(GLib.Variant("(ao)", ([BEARER_PATH],)))
        elif method == "CreateBearer":
            inv.return_value(GLib.Variant("(o)", (BEARER_PATH,)))
        elif method == "DeleteBearer":
            inv.return_value(None)
        elif method == "SetPowerState":
            (ps,) = params.unpack()
            self.power_state = ps
            if ps in (1, 2):
                self._do_disconnect(target_state=MM_MODEM_STATE_DISABLED)
            else:
                if self.state == MM_MODEM_STATE_DISABLED:
                    self._set_state(MM_MODEM_STATE_REGISTERED)
            inv.return_value(None)
        elif method == "SetCurrentModes":
            (modes,) = params.unpack()
            self.current_modes = tuple(modes)
            self._emit_props_changed(
                MODEM_PATH,
                "org.freedesktop.ModemManager1.Modem",
                {"CurrentModes": GLib.Variant("(uu)", self.current_modes)},
            )
            inv.return_value(None)
        elif method == "GetCellInfo":
            inv.return_value(GLib.Variant("(aa{sv})", ([],)))
        elif method == "Command":
            inv.return_value(GLib.Variant("(s)", ("OK",)))
        else:
            inv.return_value(None)

    def handle_modem_get_prop(self, conn, sender, path, iface, prop):
        return self.all_modem_props().get(prop)

    def handle_3gpp_method(self, conn, sender, path, iface, method, params, inv):
        print(f"[mm-bridge] Modem3gpp.{method}", flush=True)
        if method == "Scan":
            op = {
                "status": GLib.Variant("u", 2),  # CURRENT
                "operator-long": GLib.Variant("s", str(self.info.get("operator_name", "中国联通"))),
                "operator-short": GLib.Variant("s", str(self.info.get("operator_name", "中国联通"))),
                "operator-code": GLib.Variant("s", str(self.info.get("operator_code", "46001"))),
                "access-technology": GLib.Variant("u", self.access_tech()),
            }
            inv.return_value(GLib.Variant("(aa{sv})", ([op],)))
        elif method == "SetInitialEpsBearerSettings":
            inv.return_value(None)
        else:
            inv.return_value(None)

    def handle_3gpp_get_prop(self, conn, sender, path, iface, prop):
        return self.all_modem_3gpp_props().get(prop)

    def handle_simple_method(self, conn, sender, path, iface, method, params, inv):
        print(f"[mm-bridge] Simple.{method}({params.unpack() if params else ()})", flush=True)
        if method == "Connect":
            raw = params.get_child_value(0)
            props = {}
            for i in range(raw.n_children()):
                item = raw.get_child_value(i)
                k = item.get_child_value(0).get_string()
                v = item.get_child_value(1).get_variant()
                props[k] = v
            self._do_connect(props)
            inv.return_value(GLib.Variant("(o)", (BEARER_PATH,)))
        elif method == "Disconnect":
            self._do_disconnect(target_state=MM_MODEM_STATE_REGISTERED)
            inv.return_value(None)
        elif method == "GetStatus":
            status = {
                "state": GLib.Variant("u", max(0, self.state)),
                "signal-quality": GLib.Variant("(ub)", (85, True)),
                "current-bands": GLib.Variant("au", [0]),
                "access-technologies": GLib.Variant("u", self.access_tech()),
                "m3gpp-registration-state": GLib.Variant("u", self.registration_state()),
                "m3gpp-operator-code": GLib.Variant("s", str(self.info.get("operator_code", "46001"))),
                "m3gpp-operator-name": GLib.Variant("s", str(self.info.get("operator_name", "中国联通"))),
            }
            inv.return_value(GLib.Variant("(a{sv})", (status,)))
        else:
            inv.return_dbus_error("org.freedesktop.DBus.Error.UnknownMethod", method)

    def handle_signal_method(self, conn, sender, path, iface, method, params, inv):
        if method == "Setup":
            (self.signal_rate,) = params.unpack()
        inv.return_value(None)

    def handle_signal_get_prop(self, conn, sender, path, iface, prop):
        return self.all_modem_signal_props().get(prop)

    def handle_sim_method(self, conn, sender, path, iface, method, params, inv):
        inv.return_value(None)

    def handle_sim_get_prop(self, conn, sender, path, iface, prop):
        return self.all_sim_props().get(prop)

    def handle_bearer_method(self, conn, sender, path, iface, method, params, inv):
        print(f"[mm-bridge] Bearer.{method}", flush=True)
        if method == "Connect":
            self._do_connect()
        elif method == "Disconnect":
            self._do_disconnect(target_state=MM_MODEM_STATE_REGISTERED)
        inv.return_value(None)

    def handle_bearer_get_prop(self, conn, sender, path, iface, prop):
        return self.all_bearer_props().get(prop)

    def on_bus_acquired(self, conn, name):
        self.conn = conn
        ensure_dummy_iface()

        def reg(path, xml, m_cb, g_cb):
            node = Gio.DBusNodeInfo.new_for_xml(xml)
            conn.register_object(path, node.interfaces[0], m_cb, g_cb, None)

        reg(ROOT_PATH, OBJECT_MANAGER_XML, self.handle_objmgr_method, None)
        reg(ROOT_PATH, MM_ROOT_XML, self.handle_root_method, self.handle_root_get_prop)
        reg(MODEM_PATH, MODEM_XML, self.handle_modem_method, self.handle_modem_get_prop)
        reg(MODEM_PATH, MODEM_3GPP_XML, self.handle_3gpp_method, self.handle_3gpp_get_prop)
        reg(MODEM_PATH, MODEM_SIMPLE_XML, self.handle_simple_method, None)
        reg(MODEM_PATH, MODEM_SIGNAL_XML, self.handle_signal_method, self.handle_signal_get_prop)
        reg(SIM_PATH, SIM_XML, self.handle_sim_method, self.handle_sim_get_prop)
        reg(BEARER_PATH, BEARER_XML, self.handle_bearer_method, self.handle_bearer_get_prop)
        print(f"[mm-bridge] Registered ModemManager1 objects on {name}", flush=True)

    def on_name_acquired(self, conn, name):
        print(f"[mm-bridge] Acquired bus name {name} (op={self.info.get('operator_name')})", flush=True)
        # Emit InterfacesAdded for any already-running listeners (Phosh, NM, GCC)
        ifaces = {
            "org.freedesktop.ModemManager1.Modem": self.all_modem_props(),
            "org.freedesktop.ModemManager1.Modem.Modem3gpp": self.all_modem_3gpp_props(),
            "org.freedesktop.ModemManager1.Modem.Simple": {},
            "org.freedesktop.ModemManager1.Modem.Signal": self.all_modem_signal_props(),
        }
        conn.emit_signal(
            None,
            ROOT_PATH,
            "org.freedesktop.DBus.ObjectManager",
            "InterfacesAdded",
            GLib.Variant("(oa{sa{sv}})", (MODEM_PATH, ifaces)),
        )

    def on_name_lost(self, conn, name):
        print(f"[mm-bridge] Lost bus name {name}", flush=True)


def main():
    ensure_dummy_iface()
    bridge = MustangMMBridge()
    loop = GLib.MainLoop()

    def stop_handler(*_):
        loop.quit()

    signal.signal(signal.SIGTERM, stop_handler)
    signal.signal(signal.SIGINT, stop_handler)

    Gio.bus_own_name(
        Gio.BusType.SYSTEM,
        BUS_NAME,
        Gio.BusNameOwnerFlags.ALLOW_REPLACEMENT | Gio.BusNameOwnerFlags.REPLACE,
        bridge.on_bus_acquired,
        bridge.on_name_acquired,
        bridge.on_name_lost,
    )
    loop.run()


if __name__ == "__main__":
    main()
