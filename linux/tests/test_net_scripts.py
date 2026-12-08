# SPDX-License-Identifier: MIT
"""NET-WIFI's scripts (docs/linux/DECISIONS.md CU-NET-WIFI): D30net, wpa_cli's action script
usr/share/thimsy/net/wpa-action and udhcpc's script usr/share/thimsy/net/udhcpc.script, run against
test_rcs.py's fake root and fake tools:

  * D30net starts wpa_supplicant and "wpa_cli -a wpa-action", and plain udhcpc when wpa_cli fails;
    stop ends all three;
  * airplane mode at boot: Wi-Fi stays off (and the switch and the memory are written the Radios
    seam's way) only when Nano did not apply it, and only before rcD's deferred-done;
  * wpa-action: a static network (address, route, resolv.conf, no udhcpc), an automatic one (udhcpc
    with the script, the interface's own MTU back), the proxy key written only when it changes,
    APPLY doing nothing for what is applied already, a hand-edited value left out;
  * udhcpc.script: the lease's address, route and DNS, a network's manual DNS kept, the lease's MTU
    only when the network names none.

And the wpa_cli fragment.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_net_scripts.py
"""
from __future__ import annotations

import os
import sys
import time
import unittest
from pathlib import Path
from typing import Dict, List, Optional

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))

from test_rcs import INITD, World, WorldCase, needs_sh, write_lf  # noqa: E402

D30 = INITD + "/deferred/D30net"
ACTION = "usr/share/thimsy/net/wpa-action"
DHCP_SCRIPT = "usr/share/thimsy/net/udhcpc.script"
PERSIST = "storage/.config/thimsy/persist.props"
NET_CONF = "storage/.config/thimsy/net"
HOME_HEX = "486f6d65"  # "Home"


def fake_tool(w: World, name: str) -> None:
    """A tool in THIMSY_TOOLDIR that logs its call as test_rcs.World.calls reads it, and fails while
    THIMSY_FAKE_FAIL names it."""
    text = ("#!/bin/sh\n"
            "{ printf '%s\\t' " + name + "; for a in \"$@\"; do printf '\\t%s' \"$a\"; done; printf '\\n'; }"
            " >> \"$THIMSY_FAKE_LOG\"\n"
            "case \" ${THIMSY_FAKE_FAIL:-} \" in\n*\" " + name + " \"*) exit 1 ;;\nesac\nexit 0\n")
    p = w.bin / name
    write_lf(p, text)
    os.chmod(str(p), 0o755)


class NetCase(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/log", "run/thimsy/boot", "sys/class/net/wlan0", "storage/.config/thimsy"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        self.w.write("sys/class/net/wlan0/mtu", "1500\n")
        self.w.write("etc/resolv.conf", "")
        for t in ("wpa_supplicant", "wpa_cli", "udhcpc", "ip", "hostname"):
            fake_tool(self.w, t)
        for rel in (ACTION, DHCP_SCRIPT):
            os.chmod(str(self.w.root / rel), 0o755)

    def props(self, **kv: str) -> None:
        self.w.write(PERSIST, "".join("%s=%s\n" % (k, v) for k, v in kv.items()))

    def args_of(self, tool: str) -> List[List[str]]:
        return [c["args"] for c in self.w.calls() if c["tool"] == tool]

    def wait_for(self, tool: str, n: int = 1) -> List[List[str]]:
        """A tool the scripts start in the background logs a moment later."""
        end = time.time() + 10
        while time.time() < end and len(self.args_of(tool)) < n:
            time.sleep(0.05)
        return self.args_of(tool)

    def action(self, *args: str, env: Optional[Dict[str, str]] = None):
        return self.w.run(ACTION, *args, env=env)

    def conf(self, hexid: str, **kv: str) -> None:
        keys = ("ip", "address", "prefix", "gateway", "dns1", "dns2", "proxy", "mtu")
        self.w.write(NET_CONF + "/" + hexid + ".conf",
                     "# a comment\n" + "".join("%s=%s\n" % (k, kv.get(k, "")) for k in keys))


# --- D30net -----------------------------------------------------------------------------------------

@needs_sh
class TestD30Net(NetCase):
    def test_wifi_off_starts_nothing(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "0"})
        self.w.run(D30, "start")
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        self.assertEqual(self.args_of("wpa_cli"), [])

    def test_wifi_on_starts_wpa_cli_with_the_action_script(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)
        cli = self.args_of("wpa_cli")
        self.assertEqual(len(cli), 1)
        a = cli[0]
        self.assertIn("-B", a)
        self.assertEqual(a[a.index("-i") + 1], "wlan0")
        self.assertEqual(a[a.index("-a") + 1], "/" + ACTION)
        self.assertEqual(a[a.index("-P") + 1], "/run/wpa_cli.pid")
        # wpa-action starts udhcpc at the connection, not D30net.
        time.sleep(0.3)
        self.assertEqual(self.args_of("udhcpc"), [])
        # the interface's own MTU, for wpa-action to go back to
        self.assertEqual(self.w.read("run/thimsy/net/mtu.wlan0").strip(), "1500")

    def test_without_wpa_cli_plain_dhcp(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.w.run(D30, "start", env={"THIMSY_FAKE_FAIL": "wpa_cli"})
        d = self.wait_for("udhcpc")
        self.assertEqual(len(d), 1)
        self.assertEqual(d[0][d[0].index("-s") + 1], "/" + DHCP_SCRIPT)
        self.assertIn("wpa_cli failed", self.w.boot_log())

    def test_stop_ends_wpa_cli_udhcpc_and_wpa_supplicant(self) -> None:
        self.w.write("run/thimsy/net/active", "ip=dhcp\n")
        for f in ("wpa_cli", "udhcpc", "wpa_supplicant"):
            self.w.write("run/%s.pid" % f, "999999\n")
        self.w.run(D30, "stop")
        for f in ("wpa_cli", "udhcpc", "wpa_supplicant"):
            self.assertFalse((self.w.root / ("run/%s.pid" % f)).exists(), f)
        self.assertFalse((self.w.root / "run/thimsy/net/active").exists())


@needs_sh
class TestD30NetAirplane(NetCase):
    """CU-NET-WIFI-7: airplane mode at boot."""

    def sets(self) -> List[List[str]]:
        return [a[1:] for a in self.args_of("thimsy-prop") if a and a[0] == "set"]

    def test_airplane_not_applied_by_nano_leaves_wifi_off(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1", "persist.thimsy.airplane": "1"})
        self.w.run(D30, "start")
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        # applied the Radios seam's way, the switch first
        self.assertEqual(self.sets(), [["persist.thimsy.wifi.enabled", "0"],
                                       ["persist.thimsy.airplane.wifi", "1"]])
        self.assertIn("airplane mode: Wi-Fi left off", self.w.boot_log())

    def test_wifi_turned_on_in_airplane_mode_is_followed(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1", "persist.thimsy.airplane": "1",
                      "persist.thimsy.airplane.wifi": "0"})
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)
        self.assertEqual(self.sets(), [])

    def test_after_boot_the_switch_is_followed(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1", "persist.thimsy.airplane": "1"})
        self.w.write("run/thimsy/boot/deferred-done", "9.5\n")
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)
        self.assertEqual(self.sets(), [])

    def test_airplane_off_starts_wifi(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1", "persist.thimsy.airplane": "0"})
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)


# --- wpa-action -------------------------------------------------------------------------------------

@needs_sh
class TestWpaAction(NetCase):
    def setUp(self) -> None:
        super().setUp()
        self.w.write("run/thimsy/net/mtu.wlan0", "1500\n")

    def ip_calls(self) -> List[List[str]]:
        return self.args_of("ip")

    def test_static_network(self) -> None:
        self.props(**{"persist.thimsy.net.proxy": ""})
        self.conf(HOME_HEX, ip="static", address="192.168.1.50", prefix="24", gateway="192.168.1.1",
                  dns1="1.1.1.1", dns2="9.9.9.9", proxy="proxy.lan:3128", mtu="1400")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        ip = self.ip_calls()
        self.assertIn(["link", "set", "dev", "wlan0", "mtu", "1400"], ip)
        self.assertIn(["-4", "addr", "flush", "dev", "wlan0"], ip)
        self.assertIn(["addr", "add", "192.168.1.50/24", "broadcast", "+", "dev", "wlan0"], ip)
        self.assertIn(["route", "replace", "default", "via", "192.168.1.1", "dev", "wlan0"], ip)
        self.assertEqual([l for l in self.w.read("etc/resolv.conf").splitlines() if not l.startswith("#")],
                         ["nameserver 1.1.1.1", "nameserver 9.9.9.9"])
        time.sleep(0.3)
        self.assertEqual(self.args_of("udhcpc"), [])
        self.assertIn(["set", "persist.thimsy.net.proxy", "proxy.lan:3128"], self.args_of("thimsy-prop"))
        active = self.w.read("run/thimsy/net/active")
        self.assertIn("ip=static\n", active)
        self.assertIn("id=%s\n" % HOME_HEX, active)

    def test_automatic_network_restarts_udhcpc(self) -> None:
        self.props(**{"persist.thimsy.net.proxy": ""})
        self.w.write("run/udhcpc.pid", "999999\n")
        self.action("wlan0", "CONNECTED")   # no id_str: automatic
        d = self.wait_for("udhcpc")
        self.assertEqual(len(d), 1)
        self.assertEqual(d[0][d[0].index("-i") + 1], "wlan0")
        self.assertEqual(d[0][d[0].index("-s") + 1], "/" + DHCP_SCRIPT)
        self.assertIn("mtu", d[0])   # -O mtu: the lease's MTU is asked for
        self.assertIn(["link", "set", "dev", "wlan0", "mtu", "1500"], self.ip_calls())   # its own MTU back
        self.assertNotIn(["addr", "add"], [a[:2] for a in self.ip_calls()])
        # the proxy key is already "": not written again
        self.assertEqual([a for a in self.args_of("thimsy-prop") if a and a[0] == "set"], [])

    def test_manual_dns_with_dhcp_reaches_udhcpc_script(self) -> None:
        self.conf(HOME_HEX, ip="dhcp", dns1="8.8.8.8")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        self.wait_for("udhcpc")
        active = self.w.read("run/thimsy/net/active")
        self.assertIn("ip=dhcp\n", active)
        self.assertIn("dns1=8.8.8.8\n", active)

    def test_apply_does_nothing_when_already_applied(self) -> None:
        self.conf(HOME_HEX, ip="static", address="10.0.0.9", prefix="8")
        self.action("wlan0", "APPLY", HOME_HEX)
        first = len(self.ip_calls())
        self.assertGreater(first, 0)
        self.action("wlan0", "APPLY", HOME_HEX)
        self.assertEqual(len(self.ip_calls()), first)
        self.assertIn("already applied", self.w.boot_log())
        # A change is applied.
        self.conf(HOME_HEX, ip="static", address="10.0.0.10", prefix="8")
        self.action("wlan0", "APPLY", HOME_HEX)
        self.assertIn(["addr", "add", "10.0.0.10/8", "broadcast", "+", "dev", "wlan0"], self.ip_calls())
        # CONNECTED always applies (a new association needs its address again).
        n = len(self.ip_calls())
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        self.assertGreater(len(self.ip_calls()), n)

    def test_hand_edited_values_are_left_out(self) -> None:
        self.conf(HOME_HEX, ip="static", address="10.0.0.9; reboot", mtu="70000", proxy="a b")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        # no usable address: automatic
        self.wait_for("udhcpc")
        active = self.w.read("run/thimsy/net/active")
        self.assertIn("ip=dhcp\n", active)
        self.assertIn("mtu=\n", active)
        self.assertIn("proxy=\n", active)
        self.assertIn("static without an address", self.w.boot_log())

    def test_bad_id_is_automatic(self) -> None:
        self.conf(HOME_HEX, ip="static", address="10.0.0.9")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": "../" + HOME_HEX})
        self.wait_for("udhcpc")
        self.assertIn("ip=dhcp\n", self.w.read("run/thimsy/net/active"))

    def test_disconnected_changes_nothing(self) -> None:
        self.action("wlan0", "DISCONNECTED")
        self.assertEqual(self.ip_calls(), [])
        self.assertEqual(self.args_of("udhcpc"), [])

    def test_usage(self) -> None:
        r = self.w.run(ACTION, "", "CONNECTED", check=False)
        self.assertEqual(r.returncode, 2)


# --- udhcpc.script ----------------------------------------------------------------------------------

@needs_sh
class TestUdhcpcScript(NetCase):
    LEASE = {"interface": "wlan0", "ip": "192.168.1.20", "mask": "24", "router": "192.168.1.1 192.168.1.2",
             "dns": "192.168.1.1 9.9.9.9", "domain": "lan", "mtu": "1492"}

    def script(self, event: str, **extra: str):
        env = dict(self.LEASE)
        env.update(extra)
        return self.w.run(DHCP_SCRIPT, event, env=env)

    def test_bound_sets_address_route_and_dns(self) -> None:
        self.script("bound")
        ip = self.args_of("ip")
        self.assertIn(["-4", "addr", "flush", "dev", "wlan0"], ip)
        self.assertIn(["addr", "replace", "192.168.1.20/24", "broadcast", "+", "dev", "wlan0"], ip)
        routes = [a for a in ip if a[:2] == ["route", "replace"]]
        self.assertEqual(routes, [["route", "replace", "default", "via", "192.168.1.1", "dev", "wlan0"]])
        self.assertIn(["link", "set", "dev", "wlan0", "mtu", "1492"], ip)   # no MTU of the network's own
        lines = self.w.read("etc/resolv.conf").splitlines()
        self.assertIn("search lan", lines)
        self.assertEqual([l for l in lines if l.startswith("nameserver")],
                         ["nameserver 192.168.1.1", "nameserver 9.9.9.9"])

    def test_manual_dns_and_mtu_kept(self) -> None:
        self.w.write("run/thimsy/net/active", "iface=wlan0\nip=dhcp\ndns1=8.8.8.8\ndns2=\nmtu=1400\n")
        self.script("renew")
        ip = self.args_of("ip")
        self.assertNotIn(["-4", "addr", "flush", "dev", "wlan0"], ip)   # a renewal keeps the address
        self.assertNotIn(["link", "set", "dev", "wlan0", "mtu", "1492"], ip)
        self.assertEqual([l for l in self.w.read("etc/resolv.conf").splitlines() if l.startswith("nameserver")],
                         ["nameserver 8.8.8.8"])

    def test_deconfig_flushes(self) -> None:
        self.script("deconfig")
        self.assertIn(["-4", "addr", "flush", "dev", "wlan0"], self.args_of("ip"))
        self.assertIn(["link", "set", "dev", "wlan0", "up"], self.args_of("ip"))


# --- static ------------------------------------------------------------------------------------------

class TestNetStatic(unittest.TestCase):
    def test_wpa_cli_fragment(self) -> None:
        frag = (LINUX / "configs/fragments/features/wpacli.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_WPA_SUPPLICANT_CLI=y", frag.splitlines())

    def test_udhcpc_script_closes_the_lock(self) -> None:
        # udhcpc lives on after wpa-action: it must not keep the lock's descriptor.
        text = (LINUX / "board/common/rootfs-overlay" / ACTION).read_text(encoding="utf-8")
        start = [l for l in text.splitlines() if "-s \"$DHCP_SCRIPT\"" in l]
        self.assertEqual(len(start), 1)
        self.assertIn("9>&-", start[0])


if __name__ == "__main__":
    unittest.main()
