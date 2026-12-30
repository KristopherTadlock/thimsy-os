# SPDX-License-Identifier: MIT
"""What carries an order to root, and who may write it (ROOT-ORDERS; linux/docs/session.md, "Users").

Root's programs take orders from the config store alone: a request, a power action, a switch they
watch. The store's two folders let in group nano, which no game and no app is in. These tests hold
that to the sources: the folders' modes, the users' groups, and that no root program has got a
second door (a watched folder, a socket, a FIFO) that is not listed here with who may use it.
"""
from __future__ import annotations

import re
import unittest
import xml.etree.ElementTree as ET
from collections import Counter
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
REPO = LINUX.parent
OVERLAY = LINUX / "board/common/rootfs-overlay"
S00BASE = (OVERLAY / "etc/init.d/S00base").read_text(encoding="utf-8")
SESSION = REPO / "rust/crates/thimsy-session/src"

# The programs that run as root and stay so. (thimsy-stage, thimsy-sharefs and thimsy-shaders run as nano.)
ROOT_PROGRAMS = ("thimsy-session", "thimsy-padd", "thimsy-update", "thimsy-start", "thimsy-charge", "thimsy-btagent")

# Every place one of them listens or watches, and why no game or app gets an order in there.
DOORS = {
    ("thimsy-session/src/io/watch.rs", "inotify_add"): (1, "for the three below, its only callers"),
    ("thimsy-session/src/session/watches.rs", "add"): (
        2, "the store's folder (root:nano 2770), and for the two below"),
    ("thimsy-session/src/session/watches.rs", "add_file_folder"): (
        2, "the config folder (root:nano 1770) and padd's own folder, whose list only names devices (root's, 0755)"),
    ("thimsy-session/src/io/netlink.rs", "join_groups"): (1, "the kernel's uevents"),
    ("thimsy-session/src/io/netlink.rs", "make_fifo"): (1, "fake hardware only"),
    ("thimsy-session/src/io/sys/file.rs", "mkfifo"): (1, "make_fifo itself"),
    ("thimsy-session/src/modules/debug.rs", "bind_addr"): (1, "answers of wpa_supplicant, connected to it alone"),
    ("thimsy-session/src/modules/wired.rs", "join_groups"): (
        1, "the kernel's network links: only root may send there, and a message only has the adapters read again"),
    ("thimsy-padd/src/io/Control.cpp", "bind"): (1, "the tap, root:nano 0660"),
    ("thimsy-padd/src/io/Control.cpp", "listen"): (1, "the tap, root:nano 0660"),
    ("thimsy-padd/src/io/EvdevSource.cpp", "inotify_add_watch"): (1, "/dev/input, which only root makes nodes in"),
    ("thimsy-charge/src/screen.rs", "uevents"): (1, "the kernel's uevents"),
}


def users() -> dict:
    """{user: (uid, gid, supplementary groups)} from users.table."""
    out = {}
    for line in (LINUX / "board/common/users.table").read_text(encoding="utf-8").splitlines():
        f = line.split()
        if len(f) > 7 and not line.startswith("#") and f[0] != "-":
            out[f[0]] = (int(f[1]), int(f[3]), set(f[7].split(",")))
    return out


def sources(program: str):
    """(name, text) of a program's sources: its own folder's, in C++, or its crate's, in Rust, without the tests."""
    for top, kinds in ((LINUX / "src", (".cpp", ".h", ".c", ".inc")), (REPO / "rust/crates", (".rs",))):
        for p in sorted((top / program / "src").rglob("*")):
            tests = "tests" in p.relative_to(top).parts or p.name in ("tests.rs", "testing.rs")
            if p.suffix in kinds and not tests:
                yield p.relative_to(top).as_posix(), p.read_text(encoding="utf-8")


# The calls that open a door. In Rust, thimsy-base's (socket.rs, sys.rs), the standard library's, C's, and the session's
# own names for them. None is a method (`.uevents("net")` is a module's wish, `.bind(` the USB gadget's) but the two that
# add a folder to the session's watch, one of them with its events (IN_...).
CPP_DOOR = re.compile(r"(?<![\w>.])(inotify_add_watch|bind|listen|mkfifo|mkfifoat)\(")
RUST_DOOR = re.compile(r"(?:(?<!fn )(?<![.\w])|\.(?=add))(inotify_add|inotify_add_watch|uevents|listen_for_packets|bind|"
                       r"bind_addr|join_groups|listen|mkfifo|mkfifoat|make_fifo|add_file_folder|"
                       r"add(?=\([^()]*\bIN_))\(")


class Orders(unittest.TestCase):
    def test_no_launched_user_is_in_the_stores_group(self):
        u = users()
        for name in ("game", "app", "syncthing"):
            uid, gid, groups = u[name]
            self.assertNotIn(uid, (0, u["nano"][0]), name)
            self.assertNotIn(gid, (0, u["nano"][1]), name)
            self.assertFalse(groups & {"root", "nano", "uinput", "disk", "wheel", "shadow", "adm"}, name)

    def test_the_stores_folders_let_nobody_else_in(self):
        # The last digit is what a game or an app gets.
        self.assertRegex(S00BASE, r'"\$CHOWN" "0:\$NANO_ID" "\$R/run/thimsy" "\$R/run/thimsy/props"')
        self.assertIn('chmod 2770 "$R/run/thimsy/props"', S00BASE)
        modes = re.findall(r'chmod (\d+) "\$THIMSY_CONFIG"', S00BASE)
        self.assertTrue(modes)
        for mode in modes:
            self.assertEqual(mode[-1], "0", "the config folder at %s" % mode)

    def test_a_request_comes_from_the_store(self):
        """Every verb and watched key is the store's: the one parser of requests reads a key, and
        a module is handed a request by nothing else."""
        text = (SESSION / "session/requests.rs").read_text(encoding="utf-8")
        self.assertIn('KEY_REQUEST: &str = "sys.thimsy.session.request"', text)
        callers = [name for name, code in sources("thimsy-session")
                   if re.search(r"(?<!fn )\bparse_request\(", code)]
        # requests.rs: Nano's key and padd's. session.rs: what the session asks of itself (its power key).
        self.assertEqual(callers, ["thimsy-session/src/session/requests.rs", "thimsy-session/src/session.rs"])

    def test_no_other_door(self):
        found = Counter()
        for program in ROOT_PROGRAMS:
            files = list(sources(program))
            self.assertTrue(files, program)
            for name, text in files:
                for line in text.splitlines():
                    code = line.split("//")[0]
                    for call in (RUST_DOOR if name.endswith(".rs") else CPP_DOOR).findall(code):
                        if re.search(r"virtual|override", code):
                            continue
                        found[(name, call)] += 1
        self.assertEqual(dict(found), {k: v[0] for k, v in DOORS.items()},
                         "a root program listens or watches somewhere new (or no more): make sure users 1001 "
                         "(game) and 1002 (app) cannot write there, then say so in DOORS")

    def test_padds_own_nodes_open(self):
        """The folder padd makes its device nodes in is on a mount that lets them open (not nodev: root
        cannot either), and no user can reach it."""
        header = (LINUX / "src/thimsy-padd/src/io/EvdevSource.h").read_text(encoding="utf-8")
        folder = re.search(r'kPrivateDir = "([^"]+)";', header).group(1)
        self.assertIn("privateDir = EvdevSource::kPrivateDir;",
                      (LINUX / "src/thimsy-padd/src/main.cpp").read_text(encoding="utf-8"))
        text = S00BASE.replace("\\\n", " ")
        mounts = {m.group(2): m.group(1).split(",") for m in
                  re.finditer(r'"\$MOUNT" -t \S+ -o (\S+) \S+ "\$R(/\S+)"', text)}
        self.assertLessEqual({"/dev", "/run", "/tmp"}, set(mounts))
        on = max((m for m in mounts if folder.startswith(m + "/")), key=len)
        self.assertNotIn("nodev", mounts[on], "%s is on %s" % (folder, on))
        self.assertFalse(folder.startswith("/dev/input/"), "programs watch /dev/input")
        self.assertIn("makeDirs(paths.privateDir, 0700)",
                      (LINUX / "src/thimsy-padd/src/io/EvdevSource.cpp").read_text(encoding="utf-8"))

    def test_padds_tap_is_nanos(self):
        text = (LINUX / "src/thimsy-padd/src/io/Control.cpp").read_text(encoding="utf-8")
        self.assertIn("chmod(path.c_str(), 0660);", text)
        self.assertIn('getgrnam("nano")', (LINUX / "src/thimsy-padd/src/main.cpp").read_text(encoding="utf-8"))

    def test_the_syncthing_daemon_is_not_nano(self):
        """Its page has no password, so whatever it may do a game may have it do (ROOT-ORDERS-9)."""
        text = (SESSION / "modules/syncthing.rs").read_text(encoding="utf-8")
        self.assertIn("drop_to_user(&daemon_creds())", text)
        self.assertRegex(text, r"fn daemon_creds\(\) -> UserCreds \{[^}]*\buid: UID_SYNCTHING,")
        self.assertRegex(text, r"fn enter_sandbox\([^{]*\{[^}]*Sandbox \{[^}]*\}")
        self.assertIn("apply_launch_views(&RealViewSys, views, true)?;",
                      (SESSION / "io/syncthing.rs").read_text(encoding="utf-8"))
        self.assertNotIn("drop_privileges(", text)

    def test_only_nano_and_root_pair_a_keyboard(self):
        """BlueZ lets every user call it; a keyboard a game let in would press Nano's buttons."""
        conf = ET.parse(OVERLAY / "etc/dbus-1/system.d/thimsy-nano.conf").getroot()
        rules = {(k, v): [(r.tag, r.attrib) for r in p] for p in conf for k, v in p.attrib.items()}
        bluez = {"send_destination": "org.bluez"}
        self.assertEqual(rules.pop(("group", "nano")), [("allow", bluez)])
        # By user, which dbus-daemon applies after every file's default and group rules.
        others = sorted(name for name in users() if name != "nano")
        self.assertEqual(rules, {("user", name): [("deny", bluez)] for name in others})

    def test_an_event_node_is_only_read(self):
        """The image's rule: group input reads. padd's pads are the session's exception."""
        conf = (OVERLAY / "etc/mdev.d/nano.conf").read_text(encoding="utf-8")
        rules = [ln.split() for ln in conf.splitlines() if ln.strip() and not ln.startswith("#")]
        first = next(r for r in rules if re.fullmatch(r[0], "input/event3"))
        self.assertEqual(first[1:], ["root:input", "0640"])
        self.assertEqual(next(r for r in rules if re.fullmatch(r[0], "uinput"))[1:], ["root:uinput", "0660"])


class PlayersDevices(unittest.TestCase):
    """The players' own devices (SLOTS-1) under the games' users (CU-BATCH-NEXT3-1): the session knows them
    by padd's list alone, which must name each before a launch that waited for it can open it."""

    PADD = (LINUX / "src/thimsy-padd/src/main.cpp").read_text(encoding="utf-8")

    def body(self, text, name):
        m = re.search(r"^[\w:&*<> ]*%s\([^;{]*\) (?:const )?\{\n(.*?)^\}" % re.escape(name), text, re.S | re.M)
        self.assertIsNotNone(m, name)
        return m.group(1)

    def in_order(self, text, *parts):
        at = -1
        for part in parts:
            here = text.find(part, at + 1)
            self.assertGreater(here, at, part)
            at = here

    def test_a_players_device_is_listed_when_it_is_made_and_when_it_goes(self):
        self.in_order(self.body(self.PADD, "Daemon::createPlayer"), "UinputSink::create(",
                      "players_[player] = std::move(p);", "publishDevices();", "return true;")
        self.in_order(self.body(self.PADD, "Daemon::destroyPlayer"), "players_[player].reset();", "publishDevices();")
        self.assertIn("for (const auto& p : players_)", self.body(self.PADD, "Daemon::publishDevices"))

    def test_the_list_is_read_before_the_request_that_waited_for_it(self):
        watches = (SESSION / "session/watches.rs").read_text(encoding="utf-8")
        drain = re.search(r"^    pub\(super\) fn drain_store\(&self\) \{\n(.*?)^    \}", watches, re.S | re.M)
        assert drain
        self.in_order(drain.group(1), "if input_list {", "self.update_input_nodes(false);",
                      "self.on_key_changed(key);")

    def test_games_and_apps_may_open_a_players_device(self):
        # The session makes it root:input 0660 (core/input_nodes.rs).
        for name in ("game", "app"):
            self.assertIn("input", users()[name][2], name)


class GameSettings(unittest.TestCase):
    """The keys the programs inside a game read are the ones the GameStore module shows them
    (ROOT-ORDERS-3): a new key of theirs that it does not copy would read as unset in every game."""

    READERS = ("libthimsy-plane/src", "libthimsy-shade/src", "libthimsy-audioroute/src", "thimsy-eq/src")
    # The keyboard bridge's keys, which are files of its own folder (ROOT-ORDERS-4).
    ELSEWHERE = re.compile(r"sys\.gammaos\.nano\.osk_")

    def shown(self):
        text = (SESSION / "modules/game_store.rs").read_text(encoding="utf-8")
        whole = re.search(r"const SHOWN: [^=]*= \[(.*?)\];", text, re.S)
        families = re.search(r"const SHOWN_FAMILIES: [^=]*= \[(.*?)\];", text, re.S)
        assert whole and families
        keys = re.findall(r'"([^"]+)"', whole.group(1))
        return keys, [f + "." for f in re.findall(r'"([^"]+)"', families.group(1))]

    def test_every_key_they_read(self):
        keys, families = self.shown()
        seen = set()
        for reader in self.READERS:
            for p in sorted((LINUX / "src" / reader).rglob("*")):
                if p.suffix not in (".c", ".cpp", ".h", ".inc"):
                    continue
                for line in p.read_text(encoding="utf-8").splitlines():
                    if line.lstrip().startswith(("//", "*", "/*")):
                        continue
                    seen.update(re.findall(r'"((?:persist|sys|ro)\.[A-Za-z0-9_.]+)"', line))
        self.assertGreater(len(seen), 40)
        for key in sorted(seen):
            if self.ELSEWHERE.match(key):
                continue
            with self.subTest(key=key):
                self.assertTrue(key in keys or any(k.endswith(".") and key.startswith(k) for k in keys) or
                                any(key.startswith(f) for f in families),
                                "%s: add it to game_store.rs's lists, or say where it is read from" % key)


if __name__ == "__main__":
    unittest.main()
