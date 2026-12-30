# SPDX-License-Identifier: MIT
"""NET-WIFI's scripts (docs/linux/DECISIONS.md CU-NET-WIFI): D30net, and rust/crates/thimsy-net under its
three names, wpa_cli's action usr/share/thimsy/net/wpa-action, udhcpc's usr/share/thimsy/net/udhcpc.script and
wired-action, run against test_rcs.py's fake root and fake tools:

  * D30net starts wpa_supplicant and "wpa_cli -a wpa-action", and plain udhcpc when wpa_cli fails;
    stop ends all three;
  * D30net's follow and which interface: a stick plugged in, pulled, back under its old name, beside
    built-in Wi-Fi, a second one; the switch off; a start while Wi-Fi runs;
  * airplane mode at boot: Wi-Fi and Bluetooth stay off (the switches and the memories written the
    Radios seam's way) only when Nano did not apply it, and only before rcD's deferred-done;
  * wpa-action: a static network (address, route, resolv.conf, no udhcpc), an automatic one (udhcpc
    with the script, the interface's own MTU back), the proxy key written only when it changes,
    APPLY doing nothing for what is applied already, a hand-edited value left out, an old udhcpc
    waited for (or killed) before its pidfile goes;
  * udhcpc.script: the lease's address, route and DNS, a network's manual DNS kept, the lease's MTU
    only when the network names none;
  * the wired network (CU-FIRST-BOOT-9 to 11): wired-action's link, up and down, its lease before
    Wi-Fi's (metric, name servers, no proxy) and Wi-Fi's back when the cable goes, or has no default
    route; a router outside the subnet;
  * what a stranger sends: a lease, an id and a settings file full of a shell's characters, newlines and
    paths bring no command, no file and no line of their own.

And the wpa_cli fragment.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_net_scripts.py
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import threading
import time
import unittest
from pathlib import Path
from typing import Dict, List, Optional, Set

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))

import rust_programs  # noqa: E402
from test_rcs import INITD, SH, World, WorldCase, needs_links, needs_sh, posix, write_lf  # noqa: E402

D30 = INITD + "/deferred/D30net"
ACTION = rust_programs.NET["wpa-action"]
DHCP_SCRIPT = rust_programs.NET["udhcpc.script"]
WIRED = rust_programs.NET["wired-action"]
PERSIST = "storage/.config/thimsy/persist.props"
NET_CONF = "storage/.config/thimsy/net"
WPA_CONF = "storage/.config/thimsy/wifi/wpa_supplicant.conf"
OLD_WPA_CONF = "storage/.config/thimsy/wpa_supplicant.conf"   # where the list was before wifi/
HOME_HEX = "486f6d65"  # "Home"


def log_line(name: str) -> str:
    """The shell lines that log a fake tool's call as test_rcs.World.calls reads it. In one write: a test
    that waits for a tool in the background read half a line, its last arguments missing."""
    return ("call=$(printf '%s\\t' " + name + "; for a in \"$@\"; do printf '\\t%s' \"$a\"; done)\n"
            "printf '%s\\n' \"$call\" >> \"$THIMSY_FAKE_LOG\"\n")


def fake_tool(w: World, name: str, body: Optional[str] = None) -> None:
    """A tool in THIMSY_TOOLDIR that logs its call, then runs `body`; without one it fails while
    THIMSY_FAKE_FAIL names it and succeeds otherwise."""
    if body is None:
        body = "case \" ${THIMSY_FAKE_FAIL:-} \" in\n*\" " + name + " \"*) exit 1 ;;\nesac\nexit 0\n"
    p = w.bin / name
    write_lf(p, "#!/bin/sh\n" + log_line(name) + body)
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

    # sys.thimsy.net.wifi (Cap::Wifi) is thimsy-session's Wlan module's alone: a start here, before a
    # slow driver made wlan0 or after it crashed, must not say that the device has no Wi-Fi.
    def test_the_wifi_capability_is_the_sessions(self) -> None:
        self.w.run(D30, "start")
        (self.w.root / "sys/class/net/wlan0/mtu").unlink()
        (self.w.root / "sys/class/net/wlan0").rmdir()
        self.w.run(D30, "start")
        self.assertEqual([a for a in self.args_of("thimsy-prop") if "sys.thimsy.net.wifi" in a], [])

    # OA-27: the control socket's group is nano, for Nano's user; an older file's GROUP=0 line is
    # rewritten and nothing else changes. The list is in wifi/, root's own folder (0700): nano may
    # write the config folder, where wpa_supplicant would write its temporary file by name.
    def test_new_conf_gives_the_socket_to_group_nano(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.w.run(D30, "start")
        self.assertEqual(self.w.read(WPA_CONF),
                         "ctrl_interface=DIR=/run/wpa_supplicant GROUP=nano\nupdate_config=1\n")
        self.assertEqual((self.w.root / WPA_CONF).stat().st_mode & 0o777, 0o600)
        self.assertEqual((self.w.root / WPA_CONF).parent.stat().st_mode & 0o7777, 0o700)
        self.assertFalse((self.w.root / OLD_WPA_CONF).exists())
        a = self.args_of("wpa_supplicant")[0]
        self.assertEqual(a[a.index("-c") + 1], "/" + WPA_CONF)

    # A list seeded before OA-27 names GROUP=0: that line is rewritten in wifi/, the rest kept.
    def test_old_conf_group_0_becomes_nano(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.w.write(WPA_CONF, "ctrl_interface=DIR=/run/wpa_supplicant GROUP=0\nupdate_config=1\n"
                               "network={\n\tssid=\"home\"\n}\n")
        (self.w.root / WPA_CONF).chmod(0o600)
        self.w.run(D30, "start")
        self.assertEqual(self.w.read(WPA_CONF), "ctrl_interface=DIR=/run/wpa_supplicant GROUP=nano\n"
                                                "update_config=1\nnetwork={\n\tssid=\"home\"\n}\n")
        self.assertEqual((self.w.root / WPA_CONF).stat().st_mode & 0o777, 0o600)
        self.assertFalse((self.w.root / (WPA_CONF + ".tmp")).exists())

    # The power went, or the storage was full, as the list was seeded: an empty file. wpa_supplicant
    # starts with it but opens no control socket, so Nano would never see a network again.
    def test_a_list_without_the_socket_line_gets_it_back(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        seeded = "ctrl_interface=DIR=/run/wpa_supplicant GROUP=nano\nupdate_config=1\n"
        networks = "network={\n\tssid=\"home\"\n}\n"
        for had, now in (("", seeded), ("update_config=1\n" + networks, seeded + networks)):
            with self.subTest(had=had):
                self.w.write(WPA_CONF, had)
                self.w.run(D30, "start")
                self.assertEqual(self.w.read(WPA_CONF), now)

    def test_a_list_that_cannot_be_written_starts_nothing(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        r = self.w.run(D30, "start", env={"THIMSY_FAKE_FAIL": "fsync"}, check=False)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        self.assertEqual(os.listdir((self.w.root / WPA_CONF).parent), [])
        self.assertIn("wpa_supplicant.conf could not be written", self.w.boot_log())

    # CU-REVIEW-48 (PR #107 review): the list the config folder itself held (before the review
    # fix for #58 to #60) is not moved into wifi/, however root's it looks: a hard link nano
    # planted there to persist.lock (root:nano 0660, the same folder) passes the owner test,
    # and wpa_supplicant would run as root on a configuration nano still writes. A new list is
    # seeded in wifi/; the old name and the file it names are left as they were.
    def test_a_list_at_the_old_name_is_not_adopted(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        lock = self.w.root / "storage/.config/thimsy/persist.lock"
        planted = "ctrl_interface=DIR=/tmp/nano GROUP=nano\nupdate_config=1\n"
        write_lf(lock, planted)
        os.link(str(lock), str(self.w.root / OLD_WPA_CONF))
        self.w.run(D30, "start")
        self.assertEqual(self.w.read(WPA_CONF),
                         "ctrl_interface=DIR=/run/wpa_supplicant GROUP=nano\nupdate_config=1\n")
        self.assertEqual((self.w.root / WPA_CONF).stat().st_nlink, 1)
        self.assertEqual(lock.read_text(encoding="utf-8"), planted)
        self.assertEqual(lock.stat().st_nlink, 2)
        a = self.args_of("wpa_supplicant")[0]
        self.assertEqual(a[a.index("-c") + 1], "/" + WPA_CONF)

    # A list in wifi/ is kept: one at the old name (anyone in group nano may put one there) is not
    # read again.
    def test_a_list_in_wifi_is_not_replaced_by_the_old_name(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        kept = "ctrl_interface=DIR=/run/wpa_supplicant GROUP=nano\nupdate_config=1\nnetwork={\n}\n"
        self.w.write(WPA_CONF, kept)
        self.w.write(OLD_WPA_CONF, "ctrl_interface=DIR=/tmp/other GROUP=0\n")
        self.w.run(D30, "start")
        self.assertEqual(self.w.read(WPA_CONF), kept)
        self.assertTrue((self.w.root / OLD_WPA_CONF).exists())

    # Review fix for #58 to #60: root follows no name Nano's user could have put in the config
    # folder or in /run/thimsy. A link at the old name is not taken for the list, and nothing is
    # written through it.
    @needs_links
    def test_a_link_at_the_old_name_is_not_followed(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        victim = "ctrl_interface=DIR=/run/wpa_supplicant GROUP=0\nsecret\n"
        self.w.write("storage/victim", victim)
        os.symlink(posix(self.w.root / "storage/victim"), str(self.w.root / OLD_WPA_CONF))
        self.w.run(D30, "start")
        self.assertEqual(self.w.read("storage/victim"), victim)
        self.assertTrue(os.path.islink(self.w.root / OLD_WPA_CONF))
        self.assertEqual(self.w.read(WPA_CONF),
                         "ctrl_interface=DIR=/run/wpa_supplicant GROUP=nano\nupdate_config=1\n")

    @needs_links
    def test_a_link_for_the_lists_folder_starts_nothing(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        (self.w.root / "storage/elsewhere").mkdir(parents=True)
        os.symlink(posix(self.w.root / "storage/elsewhere"),
                   str(self.w.root / "storage/.config/thimsy/wifi"))
        r = self.w.run(D30, "start", check=False)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(os.listdir(self.w.root / "storage/elsewhere"), [])
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        self.assertIn("/storage/.config/thimsy/wifi is not root's own folder", self.w.boot_log())

    @needs_links
    def test_a_link_for_the_run_folder_starts_nothing(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        (self.w.root / "storage/elsewhere").mkdir(parents=True)
        os.symlink(posix(self.w.root / "storage/elsewhere"), str(self.w.root / "run/thimsy/net"))
        r = self.w.run(D30, "start", check=False)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(os.listdir(self.w.root / "storage/elsewhere"), [])
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        self.assertIn("/run/thimsy/net is not root's own folder", self.w.boot_log())
        # stop removes nothing through the link either
        self.w.write("storage/elsewhere/active", "ip=dhcp\n")
        self.w.run(D30, "stop")
        self.assertTrue((self.w.root / "storage/elsewhere/active").exists())

    def test_without_wpa_cli_plain_dhcp(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.w.run(D30, "start", env={"THIMSY_FAKE_FAIL": "wpa_cli"})
        d = self.wait_for("udhcpc")
        self.assertEqual(len(d), 1)
        self.assertEqual(d[0][d[0].index("-s") + 1], "/" + DHCP_SCRIPT)
        self.assertIn("wpa_cli failed", self.w.boot_log())

    def test_the_image_hostname_only_while_the_kernel_has_none(self) -> None:
        # W40-C9: thimsy-session's SystemName sets the name from System Name before rcD runs.
        self.props(**{"persist.thimsy.wifi.enabled": "0"})
        self.w.write("etc/hostname", "thimsy\n")
        self.w.write("proc/sys/kernel/hostname", "(none)\n")
        self.w.run(D30, "start")
        self.assertEqual(self.args_of("hostname"), [["-F", "/etc/hostname"]])
        self.w.write("proc/sys/kernel/hostname", "kris-s-pad\n")
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("hostname")), 1)

    def test_stop_ends_wpa_cli_udhcpc_and_wpa_supplicant(self) -> None:
        self.w.write("run/thimsy/net/active", "ip=dhcp\n")
        for f in ("wpa_cli", "udhcpc", "wpa_supplicant"):
            self.w.write("run/%s.pid" % f, "999999\n")
        self.w.run(D30, "stop")
        for f in ("wpa_cli", "udhcpc", "wpa_supplicant"):
            self.assertFalse((self.w.root / ("run/%s.pid" % f)).exists(), f)
        self.assertFalse((self.w.root / "run/thimsy/net/active").exists())

    # RG ARC-D, first start (2026-12-26): the switch was never set.
    def test_a_switch_never_set_starts_nothing(self) -> None:
        self.w.run(D30, "start")
        self.assertEqual(self.args_of("wpa_supplicant"), [])

    def test_no_wlan_interface_is_said_and_the_switch_stays_on(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        shutil.rmtree(str(self.w.root / "sys/class/net/wlan0"))
        self.w.run(D30, "start")
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        self.assertIn("there is no wlan interface", self.w.boot_log())
        self.assertIn("persist.thimsy.wifi.enabled=1", self.w.read(PERSIST))
        # It appears, and the session runs the script again.
        self.w.write("sys/class/net/wlan0/mtu", "1500\n")
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)

    def test_an_interface_that_comes_during_the_wait_is_used(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        shutil.rmtree(str(self.w.root / "sys/class/net/wlan0"))
        t = threading.Timer(1.5, lambda: self.w.write("sys/class/net/wlan0/mtu", "1500\n"))
        t.start()
        self.addCleanup(t.join)
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)

    def test_what_wpa_supplicant_says_when_it_fails_is_logged(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        fake_tool(self.w, "wpa_supplicant",
                  "echo 'Successfully initialized wpa_supplicant'\n"
                  "echo 'nl80211: Could not set interface up' >&2\n"
                  "echo \"Line 7: Invalid PSK 'my secret'.\"\n"
                  "exit 255\n")
        r = self.w.run(D30, "start", check=False)
        self.assertEqual(r.returncode, 1)
        log = self.w.boot_log()
        self.assertIn("wpa_supplicant failed on wlan0", log)
        self.assertIn("wpa_supplicant: nl80211: Could not set interface up", log)
        # a password in a bad line of the network list never gets there
        self.assertIn("wpa_supplicant: Line 7: Invalid PSK", log)
        self.assertNotIn("secret", log)
        self.assertFalse((self.w.root / "run/thimsy/net/wpa.out").exists())
        self.assertEqual(self.args_of("wpa_cli"), [])

    def test_a_stale_pidfile_does_not_stop_a_start(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.w.write("run/wpa_supplicant.pid", "999999\n")
        self.w.run(D30, "start")
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)

    def daemon_wpa(self, before: str = "") -> None:
        """wpa_supplicant -B as the real one: a process of its own that writes its -P file, is named in
        /proc and removes the file as it ends; a second one fails on the first one's control socket, and
        takes the file with it."""
        root = posix(self.w.root)
        fake_tool(self.w, "wpa_supplicant",
                  'while [ $# -gt 0 ]; do [ "$1" = -P ] && pf=$2; shift; done\n' + before +
                  'if [ -e "%s/ctrl" ]; then rm -f "$pf"; exit 255; fi\n: > "%s/ctrl"\n' % (root, root) +
                  '(trap \'sleep 0.4; rm -f "$pf" "%s/ctrl"; exit 0\' TERM\n' % root +
                  'while [ ! -e "%s/end" ]; do sleep 0.1; done) > /dev/null 2>&1 &\n' % root +
                  'mkdir -p "%s/proc/$!"\necho wpa_supplicant > "%s/proc/$!/comm"\n' % (root, root) +
                  'echo $! > "$pf"\nexit 0\n')
        self.addCleanup(lambda: self.w.write("end", ""))

    @unittest.skipUnless(os.name == "posix", "signals real processes")
    def test_a_second_start_keeps_the_running_one_and_its_pidfile(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.daemon_wpa()
        self.w.run(D30, "start")
        pid = self.w.read("run/wpa_supplicant.pid")
        self.w.run(D30, "start")
        self.assertEqual(self.w.read("run/wpa_supplicant.pid"), pid)
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)
        self.assertEqual(len(self.args_of("wpa_cli")), 1)
        self.assertIn("Wi-Fi runs already", self.w.boot_log())

    @unittest.skipUnless(os.name == "posix" and shutil.which("flock"), "needs flock(1)")
    def test_two_starts_at_the_same_moment_run_one(self) -> None:
        # rcD's and the one the setup's scan asks for.
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        fake_tool(self.w, "flock", 'exec flock "$@"\n')
        self.daemon_wpa(before="sleep 0.5\n")
        runs = [threading.Thread(target=self.w.run, args=(D30, "start")) for _ in range(2)]
        for t in runs:
            t.start()
        for t in runs:
            t.join()
        self.assertEqual(len(self.args_of("wpa_supplicant")), 1)
        self.assertTrue((self.w.root / "run/wpa_supplicant.pid").exists())

    @unittest.skipUnless(os.name == "posix", "signals real processes")
    def test_off_then_on_waits_for_the_old_one(self) -> None:
        # It removes its pidfile as it ends, which must not be the new one's.
        self.props(**{"persist.thimsy.wifi.enabled": "1"})
        self.daemon_wpa()
        self.w.run(D30, "start")
        old = self.w.read("run/wpa_supplicant.pid")
        self.w.run(D30, "stop")
        self.assertFalse((self.w.root / "run/wpa_supplicant.pid").exists())
        self.w.run(D30, "start")
        self.assertNotEqual(self.w.read("run/wpa_supplicant.pid"), old)


@needs_sh
class TestD30NetInterfaces(NetCase):
    """Which interface Wi-Fi runs on, as interfaces come and go. wpa_supplicant, wpa_cli and udhcpc
    are processes that run on until they are ended, as the real ones do with -B."""

    def setUp(self) -> None:
        super().setUp()
        (self.w.root / "sys/class/net/wlan0/mtu").unlink()
        (self.w.root / "sys/class/net/wlan0").rmdir()
        for t in ("wpa_supplicant", "wpa_cli"):
            fake_tool(self.w, t, 'while [ $# -gt 0 ]; do [ "$1" = -P ] && pf=$2; shift; done\n'
                                 "sleep 60 > /dev/null 2>&1 < /dev/null &\n"
                                 'mkdir -p "$THIMSY_ROOT/proc/$!"\n'
                                 "echo " + t + ' > "$THIMSY_ROOT/proc/$!/comm"\n'
                                 'echo $! > "$pf"\n')
        self.addCleanup(lambda: self.w.run(D30, "stop", check=False))
        self.props(**{"persist.thimsy.wifi.enabled": "1"})

    def plug(self, name: str, index: int, usb: bool = True) -> None:
        self.w.write("sys/class/net/%s/ifindex" % name, "%d\n" % index)
        if usb:
            self.w.write("sys/class/net/%s/device/bInterfaceNumber" % name, "02\n")

    def pull(self, name: str) -> None:
        shutil.rmtree(str(self.w.root / "sys/class/net" / name))

    def ran_on(self) -> List[str]:
        """The interface of each wpa_supplicant started, in order."""
        return [a[a.index("-i") + 1] for a in self.args_of("wpa_supplicant")]

    def pids(self) -> List[str]:
        return [self.w.read("run/%s.pid" % t).strip() for t in ("wpa_supplicant", "wpa_cli")]

    def assert_ended(self, pids: List[str]) -> None:
        for pid in pids:
            r = subprocess.run(SH + ["-c", "kill -0 " + pid], stderr=subprocess.DEVNULL)
            self.assertNotEqual(r.returncode, 0, "process %s still runs" % pid)

    def test_a_stick_plugged_in_starts_wifi_once(self) -> None:
        self.w.run(D30, "follow")
        self.assertEqual(self.ran_on(), [])
        self.plug("wlan0", 5)
        self.w.run(D30, "follow")
        self.assertEqual(self.ran_on(), ["wlan0"])
        pids = self.pids()
        self.w.run(D30, "follow")
        self.w.run(D30, "start")   # a second wpa_supplicant would take the first one's pidfile with it
        self.assertEqual(self.ran_on(), ["wlan0"])
        self.assertEqual(self.pids(), pids)

    def test_a_pulled_stick_leaves_nothing_running(self) -> None:
        self.plug("wlan0", 5)
        self.w.run(D30, "follow")
        pids = self.pids()
        self.w.write("run/thimsy/net/active", "ip=dhcp\n")
        self.pull("wlan0")
        self.w.run(D30, "follow")
        self.assert_ended(pids)
        for f in ("wpa_supplicant.pid", "wpa_cli.pid", "thimsy/net/on", "thimsy/net/active"):
            self.assertFalse((self.w.root / "run" / f).exists(), f)

    def test_a_stick_that_came_back_is_another_interface(self) -> None:
        # A wake: wlan0 again before anything looked, but the old wpa_supplicant's interface is gone.
        self.plug("wlan0", 5)
        self.w.run(D30, "follow")
        pids = self.pids()
        self.plug("wlan0", 6)
        self.w.run(D30, "follow")
        self.assert_ended(pids)
        self.assertEqual(self.ran_on(), ["wlan0", "wlan0"])

    def test_built_in_wifi_stays_in_charge(self) -> None:
        # Also where the stick was first and has the lower name.
        self.plug("wlan0", 5)
        self.w.run(D30, "follow")
        self.plug("wlan1", 6, usb=False)
        self.w.run(D30, "follow")
        self.assertEqual(self.ran_on(), ["wlan0", "wlan1"])
        self.pull("wlan0")
        self.w.run(D30, "follow")
        self.assertEqual(self.ran_on(), ["wlan0", "wlan1"])

    def test_a_second_stick_changes_nothing(self) -> None:
        self.plug("wlan1", 5)
        self.w.run(D30, "follow")
        self.plug("wlan0", 6)
        self.w.run(D30, "follow")
        self.assertEqual(self.ran_on(), ["wlan1"])
        self.pull("wlan1")
        self.w.run(D30, "follow")
        self.assertEqual(self.ran_on(), ["wlan1", "wlan0"])

    def test_a_pid_that_is_another_programs_now_is_left_alone(self) -> None:
        # wpa_supplicant crashed and its number went to a game: stop runs as root and must not end it.
        self.plug("wlan0", 5)
        self.w.run(D30, "follow")
        pid = self.pids()[0]
        self.w.write("proc/%s/comm" % pid, "retroarch\n")
        self.w.run(D30, "stop")
        r = subprocess.run(SH + ["-c", "kill -0 " + pid], stderr=subprocess.DEVNULL)
        self.assertEqual(r.returncode, 0)
        subprocess.run(SH + ["-c", "kill " + pid], stderr=subprocess.DEVNULL)
        self.assertFalse((self.w.root / "run/wpa_supplicant.pid").exists())

    def test_follow_with_the_switch_off_ends_what_runs(self) -> None:
        self.plug("wlan0", 5)
        self.w.run(D30, "follow")
        pids = self.pids()
        self.props(**{"persist.thimsy.wifi.enabled": "0"})
        self.w.run(D30, "follow")
        self.assert_ended(pids)
        self.assertEqual(self.ran_on(), ["wlan0"])


@needs_sh
class TestD30NetAirplane(NetCase):
    """CU-NET-WIFI-7: airplane mode at boot."""

    def sets(self) -> List[List[str]]:
        """The stored settings written."""
        return [a[1:] for a in self.args_of("thimsy-prop")
                if a and a[0] == "set" and a[1].startswith("persist.")]

    def bluetooth_device(self) -> None:
        self.w.write("run/thimsy/props/ro/ro.thimsy.device.bluetooth", "true\n")

    def test_airplane_not_applied_by_nano_leaves_wifi_off(self) -> None:
        self.props(**{"persist.thimsy.wifi.enabled": "1", "persist.thimsy.airplane": "1"})
        self.w.run(D30, "start")
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        # applied the Radios seam's way, the switch first; no Bluetooth on this device
        self.assertEqual(self.sets(), [["persist.thimsy.wifi.enabled", "0"],
                                       ["persist.thimsy.airplane.wifi", "1"],
                                       ["persist.thimsy.airplane.bluetooth", "0"]])
        self.assertIn("airplane mode: Wi-Fi and Bluetooth left off", self.w.boot_log())

    def test_airplane_at_boot_keeps_bluetooth_off_too(self) -> None:
        # D35bluetooth runs after D30net and reads its switch: off, so Bluetooth stays off.
        self.bluetooth_device()
        self.props(**{"persist.thimsy.wifi.enabled": "1", "persist.thimsy.bluetooth.enabled": "1",
                      "persist.thimsy.airplane": "1"})
        self.w.run(D30, "start")
        self.assertEqual(self.args_of("wpa_supplicant"), [])
        self.assertEqual(self.sets(), [["persist.thimsy.wifi.enabled", "0"],
                                       ["persist.thimsy.bluetooth.enabled", "0"],
                                       ["persist.thimsy.airplane.wifi", "1"],
                                       ["persist.thimsy.airplane.bluetooth", "1"]])

    @unittest.skipUnless(os.name == "posix" and shutil.which("flock"), "needs flock(1)")
    def test_two_starts_at_boot_keep_that_wifi_was_on(self) -> None:
        # rcD's and the session's for a late wlan: the second must not keep the switch the first turned off.
        self.props(**{"persist.thimsy.wifi.enabled": "1", "persist.thimsy.airplane": "1"})
        fake_tool(self.w, "flock", 'exec flock "$@"\n')
        fake_tool(self.w, "thimsy-prop", 'sleep 0.3\n[ "$1" = set ] && printf "%%s=%%s\\n" "$2" "$3" >> "%s"\n'
                  "exit 0\n" % posix(self.w.root / PERSIST))
        runs = [threading.Thread(target=self.w.run, args=(D30, "start")) for _ in range(2)]
        for t in runs:
            t.start()
        for t in runs:
            t.join()
        self.assertEqual([s for s in self.sets() if s[0] == "persist.thimsy.airplane.wifi"],
                         [["persist.thimsy.airplane.wifi", "1"]])
        self.assertEqual(self.args_of("wpa_supplicant"), [])

    def test_airplane_at_boot_with_wifi_off(self) -> None:
        # Wi-Fi off: only Bluetooth's switch is turned, and Wi-Fi's memory is "was off".
        self.bluetooth_device()
        self.props(**{"persist.thimsy.wifi.enabled": "0", "persist.thimsy.bluetooth.enabled": "1",
                      "persist.thimsy.airplane": "1"})
        self.w.run(D30, "start")
        self.assertEqual(self.sets(), [["persist.thimsy.bluetooth.enabled", "0"],
                                       ["persist.thimsy.airplane.wifi", "0"],
                                       ["persist.thimsy.airplane.bluetooth", "1"]])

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
@rust_programs.needed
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
        self.assertIn(["addr", "replace", "192.168.1.50/24", "broadcast", "+", "dev", "wlan0", "noprefixroute"], ip)
        self.assertIn(["route", "replace", "192.168.1.0/24", "dev", "wlan0", "scope", "link", "src", "192.168.1.50",
                       "metric", "600"], ip)
        self.assertIn(["route", "replace", "default", "via", "192.168.1.1", "dev", "wlan0", "metric", "600"], ip)
        self.assertEqual([l for l in self.w.read("etc/resolv.conf").splitlines() if not l.startswith("#")],
                         ["nameserver 1.1.1.1", "nameserver 9.9.9.9"])
        time.sleep(0.3)
        self.assertEqual(self.args_of("udhcpc"), [])
        self.assertIn(["set", "persist.thimsy.net.proxy", "proxy.lan:3128"], self.args_of("thimsy-prop"))
        active = self.w.read("run/thimsy/net/active")
        self.assertIn("ip=static\n", active)
        self.assertIn("id=%s\n" % HOME_HEX, active)

    # Review fix for #58 to #60: /run/thimsy is group nano's to write, so a folder that is a link
    # (one Nano's user put there before root made it) gets no lock and no settings, and nothing
    # is applied.
    @needs_links
    def test_a_link_for_the_run_folder_is_not_written_through(self) -> None:
        self.conf(HOME_HEX, ip="static", address="192.168.1.50")
        net = self.w.root / "run/thimsy/net"
        (net / "mtu.wlan0").unlink()
        net.rmdir()
        (self.w.root / "storage/elsewhere").mkdir(parents=True)
        os.symlink(posix(self.w.root / "storage/elsewhere"), str(net))
        r = self.w.run(ACTION, "wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX}, check=False)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(os.listdir(self.w.root / "storage/elsewhere"), [])
        self.assertEqual(self.ip_calls(), [])
        self.assertIn("/run/thimsy/net is not root's own folder", self.w.boot_log())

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
        # and the script, as udhcpc runs it, takes it from there
        self.w.run(DHCP_SCRIPT, "bound", env=TestUdhcpcScript.LEASE)
        self.assertEqual([l for l in self.w.read("etc/resolv.conf").splitlines() if l.startswith("nameserver")],
                         ["nameserver 8.8.8.8"])

    def test_static_gateway_outside_the_subnet(self) -> None:
        self.conf(HOME_HEX, ip="static", address="10.0.0.7", prefix="24", gateway="10.0.9.1")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        self.assertEqual([a for a in self.ip_calls() if a[0] == "route"],
                         [["route", "replace", "10.0.0.0/24", "dev", "wlan0", "scope", "link", "src", "10.0.0.7",
                           "metric", "600"],
                          ["route", "replace", "10.0.9.1/32", "dev", "wlan0", "scope", "link", "src", "10.0.0.7",
                           "metric", "600"],
                          ["route", "replace", "default", "via", "10.0.9.1", "dev", "wlan0", "metric", "600"]])

    def test_static_without_a_gateway(self) -> None:
        self.conf(HOME_HEX, ip="static", address="10.0.0.7", prefix="24")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        self.assertEqual([a[2] for a in self.ip_calls() if a[0] == "route"], ["10.0.0.0/24"])
        self.assertNotIn("no default route", self.w.boot_log())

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
        self.assertIn(["addr", "replace", "10.0.0.10/8", "broadcast", "+", "dev", "wlan0", "noprefixroute"],
                      self.ip_calls())
        # CONNECTED always applies (a new association needs its address again).
        n = len(self.ip_calls())
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        self.assertGreater(len(self.ip_calls()), n)

    def test_apply_after_a_failed_run_applies_again(self) -> None:
        # The wizard's second try on a network that is connected sees no new connection, only APPLY.
        self.conf(HOME_HEX, ip="static", address="10.0.0.9", prefix="8")
        r = self.w.run(ACTION, "wlan0", "CONNECTED", check=False,
                       env={"WPA_ID_STR": HOME_HEX, "THIMSY_FAKE_FAIL": "ip"})
        self.assertEqual(r.returncode, 1)
        self.w.clear_calls()
        self.action("wlan0", "APPLY", HOME_HEX)
        self.assertIn(["addr", "replace", "10.0.0.9/8", "broadcast", "+", "dev", "wlan0", "noprefixroute"],
                      self.ip_calls())
        self.assertNotIn("already applied", self.w.boot_log())
        self.w.clear_calls()
        self.action("wlan0", "APPLY", HOME_HEX)
        self.assertEqual(self.ip_calls(), [])
        self.assertIn("already applied", self.w.boot_log())

    def test_a_route_name_servers_or_proxy_that_failed_are_not_applied(self) -> None:
        # Each fails inside net.rs.
        self.conf(HOME_HEX, ip="static", address="10.0.0.9", prefix="8", gateway="10.0.0.1", dns1="1.1.1.1",
                  proxy="proxy.lan:3128")

        def refuse(what: str) -> None:
            fake_tool(self.w, "ip", 'case "$*" in *"' + what + '"*) exit 2 ;; esac\nexit 0\n')

        def no_name_servers(broken: bool) -> None:
            path = self.w.root / "etc/resolv.conf"
            if broken:
                path.unlink()
                path.mkdir()
            else:
                path.rmdir()
                self.w.write("etc/resolv.conf", "")

        def no_proxy(broken: bool) -> None:
            fake_tool(self.w, "thimsy-prop", "exit 1\n" if broken else "exit 0\n")

        for name, broken in (("address", lambda on: refuse("addr replace" if on else "none")),
                             ("subnet", lambda on: refuse("route replace 10.0.0.0/8" if on else "none")),
                             ("default route", lambda on: refuse("route replace default" if on else "none")),
                             ("name servers", no_name_servers), ("proxy", no_proxy)):
            with self.subTest(failed=name):
                broken(True)
                r = self.w.run(ACTION, "wlan0", "CONNECTED", check=False, env={"WPA_ID_STR": HOME_HEX})
                self.assertEqual(r.returncode, 1)
                self.assertEqual(self.w.read("run/thimsy/net/active").splitlines()[-1], "pending=1")
                broken(False)
                n = len(self.ip_calls())
                self.action("wlan0", "APPLY", HOME_HEX)
                self.assertGreater(len(self.ip_calls()), n)
                self.assertNotIn("pending", self.w.read("run/thimsy/net/active"))
                self.assertIn("nameserver 1.1.1.1\n", self.w.read("etc/resolv.conf"))

    def test_a_network_without_a_proxy_clears_the_last_ones(self) -> None:
        # The proxy of the last place would leave every download without a connection.
        self.props(**{"persist.thimsy.net.proxy": "proxy.lan:3128"})
        self.action("wlan0", "CONNECTED")
        self.assertIn(["set", "persist.thimsy.net.proxy", ""], self.args_of("thimsy-prop"))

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

    def test_an_address_that_is_none_is_left_out(self) -> None:
        # It used to flush the interface's address and record the network as applied.
        for address in ("999.1.1.1", "10.0.0.256", "10.0.0", "10.0.0.1.2", "10.0.0.0001"):
            with self.subTest(address=address):
                self.conf(HOME_HEX, ip="static", address=address, dns1="1.1.1.300")
                self.w.clear_calls()
                self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
                self.wait_for("udhcpc")
                active = self.w.read("run/thimsy/net/active")
                self.assertIn("ip=dhcp\n", active)
                self.assertIn("dns1=\n", active)
                self.assertNotIn(["-4", "addr", "flush", "dev", "wlan0"], self.ip_calls())

    def test_bad_id_is_automatic(self) -> None:
        self.conf(HOME_HEX, ip="static", address="10.0.0.9")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": "../" + HOME_HEX})
        self.wait_for("udhcpc")
        self.assertIn("ip=dhcp\n", self.w.read("run/thimsy/net/active"))

    def old_udhcpc(self, on_term: str) -> subprocess.Popen:
        """A running udhcpc named by run/udhcpc.pid (its /proc/PID/comm in the fake root), which runs
        `on_term` at TERM; reaped by a thread, as init reaps the real one."""
        assert SH is not None
        pidfile = posix(self.w.root / "run/udhcpc.pid")
        proc = subprocess.Popen(SH + ["-c", "trap '" + on_term + "' TERM; while :; do sleep 0.1; done",
                                      "sh", pidfile])
        self.addCleanup(lambda: proc.poll() is None and proc.kill())
        threading.Thread(target=proc.wait, daemon=True).start()
        self.w.write("proc/%d/comm" % proc.pid, "udhcpc\n")
        self.w.write("run/udhcpc.pid", "%d\n" % proc.pid)
        return proc

    def new_udhcpc(self) -> None:
        """udhcpc as BusyBox runs it: writes its -p file and runs on."""
        fake_tool(self.w, "udhcpc", 'while [ $# -gt 0 ]; do [ "$1" = -p ] && pf=$2; shift; done\n'
                                    'echo $$ > "$pf"\nexec sleep 30\n')

    def kill_new_udhcpc(self) -> None:
        try:
            os.kill(int(self.w.read("run/udhcpc.pid").strip()), 9)
        except (OSError, ValueError):
            pass

    @unittest.skipUnless(os.name == "posix", "signals real processes")
    def test_old_udhcpc_is_waited_for(self) -> None:
        # BusyBox udhcpc removes its -p file as it exits, after its script returns: an old one that
        # lingers after TERM must not take the new one's pidfile with it.
        old = self.old_udhcpc('sleep 0.5; rm -f "$1"; exit 0')
        self.new_udhcpc()
        self.addCleanup(self.kill_new_udhcpc)
        self.action("wlan0", "CONNECTED")
        self.assertEqual(old.wait(timeout=5), 0)   # it had ended by its own TERM handling
        self.assertEqual(len(self.wait_for("udhcpc")), 1)
        end = time.time() + 10
        while time.time() < end and not (self.w.root / "run/udhcpc.pid").exists():
            time.sleep(0.05)
        time.sleep(0.3)
        pid = int(self.w.read("run/udhcpc.pid").strip())
        self.assertNotEqual(pid, old.pid)
        os.kill(pid, 0)   # the new one runs, and its pidfile is there
        self.assertNotIn("did not end", self.w.boot_log())

    @unittest.skipUnless(os.name == "posix", "signals real processes")
    def test_old_udhcpc_that_stays_is_killed(self) -> None:
        old = self.old_udhcpc("")   # ignores TERM
        self.conf(HOME_HEX, ip="static", address="10.0.0.9", prefix="8")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        self.assertEqual(old.wait(timeout=10), -9)
        self.assertIn("did not end; killed", self.w.boot_log())
        self.assertFalse((self.w.root / "run/udhcpc.pid").exists())
        self.assertIn(["addr", "replace", "10.0.0.9/8", "broadcast", "+", "dev", "wlan0", "noprefixroute"],
                      self.ip_calls())

    def test_udhcpc_script_closes_the_lock(self) -> None:
        # udhcpc lives on after wpa-action: it must not keep the lock's descriptor. As a background job it has
        # no terminal, and no Ctrl-C at one ends it.
        fake_tool(self.w, "udhcpc", 'cd "$THIMSY_ROOT"\n(ls -l /proc/$$/fd; grep SigIgn /proc/$$/status) > said.new\n'
                                    "mv said.new said\nexit 0\n")
        self.action("wlan0", "CONNECTED")
        end = time.time() + 10
        while time.time() < end and not (self.w.root / "said").exists():
            time.sleep(0.05)
        said = self.w.read("said")
        self.assertNotIn("run/thimsy", said)
        for fd in "012":
            self.assertIn(" %s -> /dev/null\n" % fd, said)
        self.assertEqual(int(said.splitlines()[-1].split()[1], 16) & 0b110, 0b110)   # SIGINT and SIGQUIT

    def test_disconnected_changes_nothing(self) -> None:
        self.action("wlan0", "DISCONNECTED")
        self.assertEqual(self.ip_calls(), [])
        self.assertEqual(self.args_of("udhcpc"), [])

    def test_usage(self) -> None:
        r = self.w.run(ACTION, "", "CONNECTED", check=False)
        self.assertEqual(r.returncode, 2)


# --- udhcpc.script ----------------------------------------------------------------------------------

@needs_sh
@rust_programs.needed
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
        self.assertIn(["addr", "replace", "192.168.1.20/24", "broadcast", "+", "dev", "wlan0", "noprefixroute"], ip)
        routes = [a for a in ip if a[:2] == ["route", "replace"]]
        self.assertEqual(routes, [["route", "replace", "192.168.1.0/24", "dev", "wlan0", "scope", "link",
                                   "src", "192.168.1.20", "metric", "600"],
                                  ["route", "replace", "default", "via", "192.168.1.1", "dev", "wlan0",
                                   "metric", "600"]])
        self.assertIn(["link", "set", "dev", "wlan0", "mtu", "1492"], ip)   # no MTU of the network's own
        lines = self.w.read("etc/resolv.conf").splitlines()
        self.assertIn("search lan", lines)
        self.assertEqual([l for l in lines if l.startswith("nameserver")],
                         ["nameserver 192.168.1.1", "nameserver 9.9.9.9"])

    def test_a_router_outside_the_subnet_gets_a_route_first(self) -> None:
        for mask in ("32", "24"):
            with self.subTest(mask=mask):
                before = len(self.args_of("ip"))
                self.script("bound", mask=mask, router="192.168.9.1")
                routes = [a for a in self.args_of("ip")[before:] if a[0] == "route"]
                self.assertEqual(routes[-2:],
                                 [["route", "replace", "192.168.9.1/32", "dev", "wlan0", "scope", "link",
                                   "src", "192.168.1.20", "metric", "600"],
                                  ["route", "replace", "default", "via", "192.168.9.1", "dev", "wlan0",
                                   "metric", "600"]])

    def test_manual_dns_and_mtu_kept(self) -> None:
        self.w.write("run/thimsy/net/active", "iface=wlan0\nip=dhcp\ndns1=8.8.8.8\ndns2=\nmtu=1400\n")
        self.script("renew")
        ip = self.args_of("ip")
        self.assertNotIn(["-4", "addr", "flush", "dev", "wlan0"], ip)   # a renewal keeps the address
        self.assertNotIn(["link", "set", "dev", "wlan0", "mtu", "1492"], ip)
        self.assertEqual([l for l in self.w.read("etc/resolv.conf").splitlines() if l.startswith("nameserver")],
                         ["nameserver 8.8.8.8"])

    def test_an_mtu_android_would_not_take_is_left_out(self) -> None:
        # 576 (some routers offer it) makes every transfer slow; Android takes 1280 to 1500.
        for mtu in ("576", "1279", "1501", "9000", ""):
            with self.subTest(mtu=mtu):
                self.w.clear_calls()
                self.script("bound", mtu=mtu)
                self.assertEqual([a for a in self.args_of("ip") if "mtu" in a], [])

    def test_deconfig_flushes(self) -> None:
        self.script("deconfig")
        self.assertIn(["-4", "addr", "flush", "dev", "wlan0"], self.args_of("ip"))
        self.assertIn(["link", "set", "dev", "wlan0", "up"], self.args_of("ip"))


# --- the wired network ------------------------------------------------------------------------------

@needs_sh
@rust_programs.needed
class TestWired(NetCase):
    ETH = {"interface": "eth0", "ip": "10.0.0.20", "mask": "24", "router": "10.0.0.1", "dns": "10.0.0.1",
           "domain": "", "mtu": ""}
    WLAN = {"interface": "wlan0", "ip": "192.168.1.20", "mask": "24", "router": "192.168.1.1",
            "dns": "192.168.1.1", "domain": "lan", "mtu": ""}

    def setUp(self) -> None:
        super().setUp()
        (self.w.root / "sys/class/net/eth0").mkdir(parents=True)
        (self.w.root / "run/thimsy/net").mkdir(parents=True, exist_ok=True)

    def wired(self, *args: str, check: bool = True):
        return self.w.run(WIRED, *args, check=check)

    def lease(self, event: str, env: Dict[str, str], **extra: str):
        return self.w.run(DHCP_SCRIPT, event, env=dict(env, **extra))

    def servers(self) -> List[str]:
        return [l.split()[1] for l in self.w.read("etc/resolv.conf").splitlines() if l.startswith("nameserver")]

    def proxies(self) -> List[str]:
        return [a[2] for a in self.args_of("thimsy-prop") if a[:2] == ["set", "persist.thimsy.net.proxy"]]

    def test_link_sets_the_adapter_up(self) -> None:
        for f, v in (("ipv4/conf/all/ignore_routes_with_linkdown", "0"), ("ipv6/conf/eth0/ra_defrtr_metric", "1024")):
            self.w.write("proc/sys/net/" + f, v + "\n")
        self.wired("eth0", "link")
        self.assertEqual(self.args_of("ip"), [["link", "set", "dev", "eth0", "up"]])
        self.assertEqual(self.w.read("proc/sys/net/ipv4/conf/all/ignore_routes_with_linkdown"), "1\n")
        self.assertEqual(self.w.read("proc/sys/net/ipv6/conf/eth0/ra_defrtr_metric"), "100\n")
        self.assertEqual(self.args_of("udhcpc"), [])

    def test_up_starts_its_own_udhcpc(self) -> None:
        self.w.write("run/udhcpc.pid", "999999\n")        # Wi-Fi's stays
        self.w.write("run/udhcpc.eth0.pid", "999999\n")   # an old one of its own goes
        self.wired("eth0", "up")
        d = self.wait_for("udhcpc")
        self.assertEqual(len(d), 1)
        self.assertEqual(d[0][d[0].index("-i") + 1], "eth0")
        self.assertEqual(d[0][d[0].index("-p") + 1], "/run/udhcpc.eth0.pid")
        self.assertEqual(d[0][d[0].index("-s") + 1], "/" + DHCP_SCRIPT)
        self.assertNotIn("-n", d[0])   # it goes on trying
        self.assertEqual(d[0][d[0].index("-A") + 1], "10")
        self.assertTrue((self.w.root / "run/udhcpc.pid").exists())
        self.assertFalse((self.w.root / "run/udhcpc.eth0.pid").exists())

    def test_a_wired_lease_comes_before_wifis(self) -> None:
        self.props(**{"persist.thimsy.net.proxy": "proxy.lan:3128"})
        # Wi-Fi's own DNS servers and MTU are not the cable's.
        self.w.write("run/thimsy/net/active", "iface=wlan0\nip=dhcp\ndns1=8.8.8.8\ndns2=\nproxy=proxy.lan:3128\nmtu=1400\n")
        self.lease("bound", self.WLAN)
        self.assertEqual(self.servers(), ["8.8.8.8"])
        self.assertEqual(self.proxies(), [])
        self.lease("bound", self.ETH, mtu="1492")
        self.assertEqual(self.servers(), ["10.0.0.1"])
        self.assertEqual(self.proxies(), [""])
        ip = self.args_of("ip")
        self.assertIn(["route", "replace", "default", "via", "192.168.1.1", "dev", "wlan0", "metric", "600"], ip)
        self.assertIn(["route", "replace", "default", "via", "10.0.0.1", "dev", "eth0", "metric", "100"], ip)
        self.assertIn(["link", "set", "dev", "eth0", "mtu", "1492"], ip)
        self.lease("bound", self.ETH)   # another network, which names no MTU
        self.assertEqual([a[-1] for a in self.args_of("ip") if a[:4] == ["link", "set", "dev", "eth0"] and "mtu" in a],
                         ["1492", "1500"])
        # Wi-Fi's renewal meanwhile takes nothing back.
        self.lease("renew", self.WLAN)
        self.assertEqual(self.servers(), ["10.0.0.1"])

    def test_a_wired_mtu_android_would_not_take(self) -> None:
        # The interface goes back to 1500, and is asked for that only.
        self.lease("bound", self.ETH, mtu="576")
        self.assertEqual([a[-1] for a in self.args_of("ip") if "mtu" in a], ["1500"])

    def test_a_wifi_network_joined_behind_the_cable(self) -> None:
        self.props(**{"persist.thimsy.net.proxy": ""})
        self.lease("bound", self.ETH)
        self.conf(HOME_HEX, ip="static", address="192.168.1.50", gateway="192.168.1.1", dns1="1.1.1.1",
                  proxy="proxy.lan:3128")
        self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
        self.assertEqual(self.servers(), ["10.0.0.1"])
        self.assertEqual(self.proxies(), [])
        self.wired("eth0", "down")
        self.assertEqual(self.servers(), ["1.1.1.1"])
        self.assertEqual(self.proxies(), ["proxy.lan:3128"])

    def test_down_takes_the_address_and_its_servers_away(self) -> None:
        self.lease("bound", self.WLAN)
        self.lease("bound", self.ETH)
        self.w.write("run/udhcpc.eth0.pid", "999999\n")
        before = len(self.args_of("ip"))
        self.wired("eth0", "down")
        self.assertEqual(self.args_of("ip")[before:],
                         [["-4", "addr", "flush", "dev", "eth0"], ["link", "set", "dev", "eth0", "down"],
                          ["link", "set", "dev", "eth0", "up"]])
        self.assertFalse((self.w.root / "run/udhcpc.eth0.pid").exists())
        self.assertFalse((self.w.root / "run/thimsy/net/resolv.eth0").exists())
        self.assertEqual(self.servers(), ["192.168.1.1"])

    def test_down_of_an_adapter_that_is_gone(self) -> None:
        self.lease("bound", self.WLAN)
        self.lease("bound", self.ETH)
        (self.w.root / "sys/class/net/eth0").rmdir()
        before = len(self.args_of("ip"))
        self.wired("eth0", "down")
        self.assertEqual(len(self.args_of("ip")), before)
        self.assertEqual(self.servers(), ["192.168.1.1"])

    def test_a_lease_that_ends_gives_wifi_back(self) -> None:
        self.lease("bound", self.WLAN)
        self.lease("bound", self.ETH)
        self.lease("deconfig", self.ETH)
        self.assertEqual(self.servers(), ["192.168.1.1"])

    def test_a_wired_network_without_a_router_is_not_the_one_in_use(self) -> None:
        # A computer sharing no Internet on the other end of the cable.
        self.lease("bound", self.WLAN)
        self.lease("bound", self.ETH, router="", dns="10.0.0.1")
        self.assertEqual(self.servers(), ["192.168.1.1"])
        self.assertEqual([a for a in self.args_of("ip") if a[:3] == ["route", "replace", "default"] and "eth0" in a],
                         [])

    def routes(self) -> List[List[str]]:
        """The IPv4 routes the scripts' ip calls leave: [NET, DEV, METRIC], the first in use first."""
        out: List[List[str]] = []
        for a in self.args_of("ip"):
            if a[0] == "route":
                r = [a[2], a[a.index("dev") + 1], a[a.index("metric") + 1]]
                if r in out:
                    out.remove(r)
                if a[1] == "replace":
                    out.append(r)
            elif a[:3] == ["-4", "addr", "flush"]:
                out = [r for r in out if r[1] != a[4]]
        return sorted(out, key=lambda r: (r[0], int(r[2])))

    HOME = {"interface": "eth0", "ip": "192.168.1.77", "mask": "24", "router": "192.168.1.1",
            "dns": "192.168.1.1", "domain": "", "mtu": ""}   # the cable in the range WLAN has

    def test_a_cable_without_a_router_leaves_wifi_its_own_subnet(self) -> None:
        for router in ("", "0.0.0.0", "192.168.1.77"):
            with self.subTest(router=router):
                self.lease("bound", self.WLAN)
                self.lease("bound", self.HOME, router=router, dns="")
                self.assertEqual(self.routes(), [["192.168.1.0/24", "wlan0", "600"], ["192.168.1.0/24", "eth0", "700"],
                                                 ["default", "wlan0", "600"]])
                self.assertEqual(self.servers(), ["192.168.1.1"])

    def test_a_renewal_that_brings_or_loses_the_router(self) -> None:
        self.lease("bound", self.WLAN)
        self.lease("bound", self.HOME, router="")
        behind = self.routes()
        self.lease("renew", self.HOME, dns="192.168.1.9")
        self.assertEqual(self.routes(), [["192.168.1.0/24", "eth0", "100"], ["192.168.1.0/24", "wlan0", "600"],
                                         ["default", "eth0", "100"], ["default", "wlan0", "600"]])
        self.assertEqual(self.servers(), ["192.168.1.9"])
        self.lease("renew", self.HOME, router="")
        self.assertEqual(self.routes(), behind)
        self.assertEqual(self.servers(), ["192.168.1.1"])

    def test_a_wired_router_outside_the_subnet(self) -> None:
        self.lease("bound", self.WLAN)
        for mask, router, subnet in (("32", "10.0.0.1", []), ("24", "10.0.9.1", [["10.0.0.0/24", "eth0", "100"]])):
            with self.subTest(mask=mask):
                self.lease("bound", self.ETH, mask=mask, router=router)
                self.assertEqual([r for r in self.routes() if r[1] == "eth0"],
                                 subnet + [[router + "/32", "eth0", "100"], ["default", "eth0", "100"]])
                self.assertEqual(self.servers(), ["10.0.0.1"])

    def test_a_default_route_the_kernel_refuses_leaves_wifi_in_use(self) -> None:
        self.lease("bound", self.WLAN)
        fake_tool(self.w, "ip", 'case "$*" in "route replace default "*eth0*) exit 2 ;; esac\nexit 0\n')
        self.props(**{"persist.thimsy.net.proxy": ""})
        for lease in (dict(self.HOME), dict(self.HOME, mask="32")):
            with self.subTest(mask=lease["mask"]):
                before = len(self.args_of("ip"))
                self.lease("bound", lease, dns="192.168.1.9")
                ran = [a for a in self.args_of("ip")[before:] if a[0] == "route"]
                self.assertIn(["route", "del", "default", "dev", "eth0", "metric", "100"], ran)
                if lease["mask"] == "24":
                    self.assertEqual([a[-1] for a in ran if a[:3] == ["route", "replace", "192.168.1.0/24"]], ["700"])
                else:
                    self.assertIn(["route", "del", "192.168.1.1/32", "dev", "eth0", "scope", "link",
                                   "metric", "100"], ran)
                self.assertEqual(self.servers(), ["192.168.1.1"])
                self.assertFalse((self.w.root / "run/thimsy/net/resolv.eth0").exists())
        self.assertIn("no default route through 192.168.1.1", self.w.boot_log())

    def test_the_cable_goes_before_wifi_inside_one_home_network_too(self) -> None:
        self.lease("bound", self.WLAN)
        self.lease("bound", self.WLAN, interface="eth0", ip="192.168.1.30")
        self.assertEqual(self.routes()[:2], [["192.168.1.0/24", "eth0", "100"], ["192.168.1.0/24", "wlan0", "600"]])
        # The kernel makes none itself: its route has metric 0.
        self.assertEqual([a[-1] for a in self.args_of("ip") if a[:2] == ["addr", "replace"]], ["noprefixroute"] * 2)

    def test_the_subnet_of_an_address(self) -> None:
        for ip, mask, net in (("10.1.2.3", "8", "10.0.0.0/8"), ("172.16.99.7", "20", "172.16.96.0/20"),
                              ("192.168.1.130", "25", "192.168.1.128/25"), ("192.168.1.131", "30", "192.168.1.128/30"),
                              ("169.254.7.9", "16", "169.254.0.0/16"), ("192.168.1.7", "31", "192.168.1.6/31"),
                              ("10.0.0.7", "32", None), ("192.168.001.9", "24", None), ("10.1.7", "24", None)):
            with self.subTest(ip=ip, mask=mask):
                before = len(self.args_of("ip"))
                self.lease("bound", self.ETH, ip=ip, mask=mask, router="", dns="")
                ran = self.args_of("ip")[before:]
                routes = [a[2] for a in ran if a[:2] == ["route", "replace"]]
                self.assertEqual(routes, [net] if net else [])
                # Without a subnet of its own making, the kernel's.
                self.assertEqual(["noprefixroute" in a for a in ran if a[:2] == ["addr", "replace"]], [bool(net)])

    def test_no_dhcp_server_is_logged_once(self) -> None:
        def said() -> int:
            return self.w.read("run/thimsy/log/boot.log").count("no DHCP server answers on eth0")
        self.lease("deconfig", self.ETH)
        for _ in range(3):
            self.lease("leasefail", self.ETH)
        self.assertEqual(said(), 1)
        self.lease("bound", self.ETH)
        self.lease("leasefail", self.ETH)
        self.assertEqual(said(), 2)
        self.lease("deconfig", self.ETH)   # a new start
        self.lease("leasefail", self.ETH)
        self.assertEqual(said(), 3)

    def test_two_adapters_have_routes_of_their_own(self) -> None:
        self.lease("bound", self.ETH)
        self.lease("bound", self.ETH, interface="eth1", ip="10.0.1.20", router="10.0.1.1", dns="10.0.1.1")
        self.assertEqual(self.routes(), [["10.0.0.0/24", "eth0", "100"], ["10.0.1.0/24", "eth1", "101"],
                                         ["default", "eth0", "100"], ["default", "eth1", "101"]])
        self.assertEqual(self.servers(), ["10.0.0.1"])

    def test_only_a_wired_name(self) -> None:
        for name in ("usb0", "rndis0", "wlan0", "eth10", "../eth0", ""):
            with self.subTest(name=name):
                self.assertEqual(self.wired(name, "up", check=False).returncode, 2)
        self.assertEqual(self.wired("eth0", "other", check=False).returncode, 2)
        self.assertEqual(self.args_of("ip") + self.args_of("udhcpc"), [])

    @needs_links
    def test_a_link_for_the_run_folder_is_not_written_through(self) -> None:
        (self.w.root / "run/thimsy/net").rmdir()
        (self.w.root / "storage/elsewhere").mkdir(parents=True)
        os.symlink(posix(self.w.root / "storage/elsewhere"), str(self.w.root / "run/thimsy/net"))
        self.assertEqual(self.wired("eth0", "up", check=False).returncode, 1)
        self.lease("bound", self.ETH)
        self.assertEqual(os.listdir(self.w.root / "storage/elsewhere"), [])
        self.assertEqual(self.w.read("etc/resolv.conf"), "")
        self.assertEqual(self.args_of("udhcpc"), [])


# --- what a stranger sends --------------------------------------------------------------------------

@needs_sh
@rust_programs.needed
class TestHostile(NetCase):
    """A DHCP server, a network's id and Nano's settings file are not trusted. BusyBox's udhcpc checks a lease's texts
    itself (a domain with a space becomes "bad"); these get past it."""

    TEXTS = ("$(touch PWNED)", "`touch PWNED`", "; touch PWNED", "| touch PWNED", "&& touch PWNED", "> PWNED", "'", '"',
             "\\", "*", "/*", "../../PWNED", "/etc/passwd", "--help", "%s%n", "\nnameserver 6.6.6.6", "lan\nnameserver 6.6.6.6\n",
             "a\rnameserver 6.6.6.6", "\x1b[2J", "caf\u00e9 \u65e5\u672c", "\udcff\udcfe", "x" * 5000, "6.6.6.6 " * 5000)

    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/net", "run/thimsy/props", NET_CONF):
            (self.w.root / d).mkdir(parents=True)
        self.w.write("run/thimsy/props/persist.thimsy.net.proxy", "")   # the fake thimsy-prop's

    def files(self) -> Set[str]:
        """Every file in the folders that a run may write in."""
        root = str(self.w.root)
        return {os.path.join(top, name)[len(root) + 1:] for part in ("etc", "run", "storage", "dev", "tmp")
                for top, _, names in os.walk(os.path.join(root, part)) for name in names}

    def check(self, before: Set[str]) -> None:
        allowed = {"run/thimsy/net/" + n for n in ("active", "lock", "publish.lock", "resolv.wifi", "resolv.eth0")}
        self.assertLessEqual(self.files() - before, allowed | {"run/thimsy/log/boot.log"})
        self.assertEqual([p for p in (Path("PWNED"), Path("/PWNED"), self.w.root / "PWNED") if p.exists()], [])
        resolv = (self.w.root / "etc/resolv.conf").read_bytes().split(b"\n")
        self.assertEqual(resolv.pop(), b"")
        for n, line in enumerate(resolv):
            self.assertTrue(line.startswith((b"# ", b"search ", b"nameserver ")), line)
            self.assertNotIn(b"\r", line.replace(b"nameserver a\r", b""))
            self.assertEqual(line.startswith(b"# "), n == 0)
            if line.startswith(b"nameserver "):
                self.assertEqual(len(line.split(b" ")), 2)
        self.assertLessEqual(sum(l.startswith(b"search ") for l in resolv), 1)
        # Each line of the log is one that the program began.
        for line in (self.w.root / "run/thimsy/log/boot.log").read_bytes().split(b"\n")[:-1]:
            self.assertRegex(line, rb"^1\.25 (udhcpc|wpa-action): ")

    def test_a_lease_brings_no_command_no_file_and_no_line(self) -> None:
        keys = ("ip", "mask", "router", "dns", "domain", "mtu", "hostname", "ntpsrv")
        for text in self.TEXTS:
            for iface, bad in [("eth0", keys)] + [("wlan0", (key,)) for key in keys]:
                with self.subTest(iface=iface, bad=bad, text=text[:40]):
                    before = self.files()
                    lease = dict(TestUdhcpcScript.LEASE, interface=iface)
                    lease.update((key, text) for key in bad)
                    self.w.run(DHCP_SCRIPT, "bound", env=lease)
                    self.check(before)
                    if bad == ("domain",) and "\n" in text:
                        self.assertEqual(self.w.read("run/thimsy/net/resolv.wifi"),
                                         "# udhcpc on wlan0\nnameserver 192.168.1.1\nnameserver 9.9.9.9\n")

    def test_a_value_is_one_argument(self) -> None:
        fake_tool(self.w, "ip", 'printf "%s:" $# >> "$THIMSY_ROOT/counts"\nexit 0\n')
        for text in ("$(touch PWNED)", "1.1.1.1; reboot", "-h --help", "* /*", "a'b\"c"):
            with self.subTest(text=text):
                self.w.write("counts", "")
                self.w.run(DHCP_SCRIPT, "renew", env=dict(TestUdhcpcScript.LEASE, ip=text, router="", mtu=""))
                self.assertEqual(self.w.read("counts"), "7:")   # addr replace IP/24 broadcast + dev wlan0
                self.assertEqual(self.args_of("ip")[-1][2], text + "/24")

    def test_an_interface_that_is_none_is_refused(self) -> None:
        for iface in ("../../PWNED", "a/b", "wlan0\nnameserver 6.6.6.6", "wlan0 up"):
            with self.subTest(iface=iface):
                self.w.clear_calls()
                before = self.files()
                for event in ("deconfig", "bound", "leasefail"):
                    r = self.w.run(DHCP_SCRIPT, event, env=dict(TestUdhcpcScript.LEASE, interface=iface), check=False)
                    self.assertEqual(r.returncode, 1)
                self.assertEqual(self.w.run(ACTION, iface, "CONNECTED", check=False).returncode, 2)
                self.assertEqual(self.w.run(WIRED, iface, "up", check=False).returncode, 2)
                self.assertEqual(self.w.calls(), [])
                self.assertEqual(self.files(), before)

    def test_an_id_names_no_other_file_and_adds_no_line(self) -> None:
        self.w.write("storage/.config/thimsy/PWNED.conf", "ip=static\naddress=6.6.6.6\n")
        for text in self.TEXTS + ("../PWNED", HOME_HEX + "\nproxy=evil:1", HOME_HEX + "\n", HOME_HEX.upper()):
            with self.subTest(text=text[:40]):
                self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": text})
                active = (self.w.root / "run/thimsy/net/active").read_bytes().split(b"\n")
                self.assertEqual([l.split(b"=")[0] for l in active],
                                 [b"iface", b"id", b"ip", b"address", b"prefix", b"gateway", b"dns1", b"dns2", b"proxy",
                                  b"mtu", b""])
                self.assertEqual(active[2:4] + active[8:9], [b"ip=dhcp", b"address=", b"proxy="])

    def test_a_settings_file_of_strange_bytes(self) -> None:
        for text in self.TEXTS:
            for key in ("address", "gateway", "dns1", "proxy", "mtu", "prefix"):
                with self.subTest(key=key, text=text[:40]):
                    conf = {"ip": "static", "address": "10.0.0.9", key: text}
                    (self.w.root / NET_CONF / (HOME_HEX + ".conf")).write_bytes(
                        "".join("%s=%s\n" % kv for kv in conf.items()).encode("utf-8", "surrogateescape"))
                    before = self.files()
                    self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
                    self.check(before)
                    self.assertNotIn(b"6.6.6.6", (self.w.root / "etc/resolv.conf").read_bytes())

    @needs_links
    def test_a_settings_file_that_is_a_link_or_a_fifo_is_not_read(self) -> None:
        self.w.write("etc/secret", "ip=static\naddress=10.0.0.9\n")
        conf = self.w.root / NET_CONF / (HOME_HEX + ".conf")
        for make in (lambda: os.symlink(str(self.w.root / "etc/secret"), str(conf)), lambda: os.mkfifo(str(conf))):
            make()
            self.action("wlan0", "CONNECTED", env={"WPA_ID_STR": HOME_HEX})
            self.assertIn("ip=dhcp\n", self.w.read("run/thimsy/net/active"))
            conf.unlink()


# --- static ------------------------------------------------------------------------------------------

class TestNetStatic(unittest.TestCase):
    def test_wpa_cli_fragment(self) -> None:
        frag = (LINUX / "configs/fragments/features/wpacli.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_WPA_SUPPLICANT_CLI=y", frag.splitlines())


if __name__ == "__main__":
    unittest.main()
