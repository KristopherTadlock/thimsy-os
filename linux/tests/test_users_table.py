"""users.table (OA-27, nonroot_nano_plan.md 4.2): the nano user and its groups, in makeusers' format,
and the names the rest of the image gives them (the node rules, the launcher, S00base, D30net)."""
# SPDX-License-Identifier: MIT
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
TABLE = LINUX / "board/common/users.table"
OVERLAY = LINUX / "board/common/rootfs-overlay"


USERS_H = LINUX.parent / "libthimsy/include/thimsy/users.h"
PLANE_PROTO_H = LINUX / "src/libthimsy-plane/src/core/menu_proto.h"


def ids():
    """users.h's THIMSY_* numbers by name."""
    return {m.group(1): int(m.group(2)) for m in
            re.finditer(r"^#define THIMSY_([UG]ID_[A-Z]+) (\d+)$", USERS_H.read_text(encoding="utf-8"), re.M)}


def rows():
    out = []
    for line in TABLE.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        f = line.split(None, 8)
        out.append(f)
    return out


class TestUsersTable(unittest.TestCase):
    def test_makeusers_fields(self) -> None:
        for f in rows():
            # username uid group gid password home shell groups comment
            self.assertEqual(len(f), 9, f)
            self.assertNotIn("'", f[8], "makeusers reads the comment unquoted")

    def test_nano(self) -> None:
        nano = [f for f in rows() if f[0] == "nano"]
        self.assertEqual(len(nano), 1)
        u, uid, g, gid, pw, home, shell, groups, _ = nano[0]
        self.assertEqual((uid, g, gid), ("1000", "nano", "1000"))
        self.assertEqual(pw, "*", "no password login")
        self.assertEqual(shell, "/bin/false")
        self.assertEqual(groups.split(","), ["video", "render", "input", "audio"])

    def test_a_launched_program_is_never_in_nanos_group(self) -> None:
        # ROOT-ORDERS-1: group nano may write the store, which is where the orders to root travel.
        for name, uid in (("game", "1001"), ("app", "1002")):
            f = [r for r in rows() if r[0] == name]
            self.assertEqual(len(f), 1, name)
            self.assertEqual((f[0][1], f[0][2], f[0][3]), (uid, name, uid))
            self.assertEqual((f[0][4], f[0][6]), ("*", "/bin/false"), "no login")
            groups = f[0][7].split(",")
            self.assertEqual(groups, ["video", "render", "input", "audio"])
            for never in ("nano", "root", "uinput", "disk", "shadow"):
                self.assertNotIn(never, groups)

    def test_syncthing_is_neither_nano_nor_a_launch(self) -> None:
        # ROOT-ORDERS-9: any program on the device can steer the daemon through its page.
        f = [r for r in rows() if r[0] == "syncthing"]
        self.assertEqual(len(f), 1)
        self.assertEqual(f[0][1:8], ["1004", "syncthing", "1004", "*", "-", "/bin/false", "-"])
        self.assertEqual((ids()["UID_SYNCTHING"], ids()["GID_SYNCTHING"]), (1004, 1004))

    def test_library_is_a_group_without_members(self) -> None:
        g = [f for f in rows() if f[0] == "-" and f[2] == "library"]
        self.assertEqual([(f[1], f[3]) for f in g], [("-1", "1003")])

    def test_no_two_share_an_id(self) -> None:
        uids = [f[1] for f in rows() if f[1] != "-1"]
        gids = [f[3] for f in rows() if f[3] != "-1"]
        self.assertEqual(len(uids), len(set(uids)))
        self.assertEqual(len(gids), len(set(gids)))

    def test_uinput_is_a_group_without_members(self) -> None:
        g = [f for f in rows() if f[0] == "-" and f[2] == "uinput"]
        self.assertEqual(len(g), 1)
        nano = [f for f in rows() if f[0] == "nano"][0]
        self.assertNotIn("uinput", nano[7].split(","))

    def test_the_node_rules_name_only_known_groups(self) -> None:
        known = {"root", "nano"} | set(rows()[0][7].split(",")) | {f[2] for f in rows()}
        for conf in sorted((OVERLAY / "etc/mdev.d").glob("*.conf")):
            for line in conf.read_text(encoding="utf-8").splitlines():
                if not line.strip() or line.startswith("#"):
                    continue
                regex, owner, mode = line.split()
                user, group = owner.split(":")
                self.assertEqual(user, "root", line)
                self.assertIn(group, known, line)
                # An evdev node is only read (ROOT-ORDERS-5; test_root_orders).
                self.assertEqual(mode, "0640" if regex.startswith("input/") else "0660", line)
                re.compile(regex)

    def test_the_ids_match_the_code(self) -> None:
        table = {("UID_" + f[0].upper()): int(f[1]) for f in rows() if f[1] != "-1"}
        table.update({("GID_" + f[2].upper()): int(f[3]) for f in rows() if f[3] != "-1"})
        self.assertEqual(ids(), table)
        # The programs in Rust, and that the session's launches take their ids from there.
        users = (LINUX.parent / "rust/crates/thimsy-base/src/users.rs").read_text(encoding="utf-8")
        self.assertEqual({name: int(value) for name, value in
                          re.findall(r"^pub const ([UG]ID_[A-Z]+): u32 = (\d+);$", users, re.M)}, table)
        acc = (LINUX.parent / "rust/crates/thimsy-session/src/core/accounts.rs").read_text(encoding="utf-8")
        for ids_of in ("(users::UID_NANO, users::GID_NANO)", "(users::UID_GAME, users::GID_GAME)",
                       "(users::UID_APP, users::GID_APP)"):
            self.assertIn(ids_of, acc)
        # Built without libthimsy, so it has the number itself.
        self.assertIn("\n#define TP_NANO_UID %d\n" % table["UID_NANO"], PLANE_PROTO_H.read_text(encoding="utf-8"))
        s00 = (OVERLAY / "etc/init.d/S00base").read_text(encoding="utf-8")
        self.assertIn("\nNANO_ID=1000\n", s00)
        self.assertIn("\nLIBRARY_ID=%d\n" % table["GID_LIBRARY"], s00)
        d30 = (OVERLAY / "etc/init.d/deferred/D30net").read_text(encoding="utf-8")
        self.assertIn("GROUP=nano'", d30)


if __name__ == "__main__":
    unittest.main()
