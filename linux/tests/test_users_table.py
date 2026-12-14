"""users.table (OA-27, nonroot_nano_plan.md 4.2): the nano user and its groups, in makeusers' format,
and the names the rest of the image gives them (the node rules, the launcher, S00base, D30net)."""
# SPDX-License-Identifier: MIT
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
TABLE = LINUX / "board/common/users.table"
OVERLAY = LINUX / "board/common/rootfs-overlay"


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
                self.assertEqual(mode, "0660", line)
                re.compile(regex)

    def test_the_ids_match_the_code(self) -> None:
        acc = (LINUX / "src/thimsy-session/src/core/Accounts.h").read_text(encoding="utf-8")
        self.assertIn("constexpr uid_t kNanoUid = 1000;", acc)
        self.assertIn("constexpr gid_t kNanoGid = 1000;", acc)
        s00 = (OVERLAY / "etc/init.d/S00base").read_text(encoding="utf-8")
        self.assertIn("\nNANO_ID=1000\n", s00)
        d30 = (OVERLAY / "etc/init.d/deferred/D30net").read_text(encoding="utf-8")
        self.assertIn("GROUP=nano'", d30)


if __name__ == "__main__":
    unittest.main()
