"""What a launched game or app may write (ROOT-ORDERS-2): thimsy-session's list of folders
(core/LaunchViews.cpp) against the tree S00base makes, and the paths both sides name."""
# SPDX-License-Identifier: MIT
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
SESSION = LINUX / "src/thimsy-session/src"
S00 = (LINUX / "board/common/rootfs-overlay/etc/init.d/S00base").read_text(encoding="utf-8")
PLAN = (SESSION / "core/LaunchViews.cpp").read_text(encoding="utf-8")
HEADER = (SESSION / "core/LaunchViews.h").read_text(encoding="utf-8")


def function(text: str, name: str) -> str:
    m = re.search(r"^" + re.escape(name) + r"\(\) \{\n(.*?)^\}", text, re.S | re.M)
    assert m, name
    return m.group(1)


def planned() -> dict:
    """path -> (access, only for games) of planLaunchViews, with the config folders' loop added."""
    out = {}
    folders = re.search(r"folders = \{(.*?)\};", PLAN, re.S).group(1)
    for path in re.findall(r'"([^"]+)"', folders):
        out[path] = ("ReadWrite", False)
    for line in PLAN.splitlines():
        m = re.search(r'(if \(!app\) )?add\((?:"([^"]+)"|(kInternalStorage|kPortsFolder)), ViewAccess::(\w+)', line)
        if m:
            out[m.group(2) or {"kInternalStorage": "/storage/emulated/0", "kPortsFolder": "/storage/ports"}[m.group(3)]] = (m.group(4), bool(m.group(1)))
    return out


class TestLaunchViews(unittest.TestCase):
    def test_the_config_folders_are_the_ones_first_boot_makes(self) -> None:
        tree = function(S00, "first_boot_tree")
        made = {"/storage" + p for p in re.findall(r'"\$R/storage(/\.config/[^"]+)"', tree)}
        views = {p for p in planned() if p.startswith("/storage/.config/")}
        self.assertEqual(views, made)

    def test_every_other_writable_folder_is_made_too(self) -> None:
        tree = function(S00, "first_boot_tree")
        for path in ("/storage/.local/share", "/storage/.cache", "/storage/ports", "/storage/emulated/0"):
            self.assertIn('"$R%s"' % path, tree)
            self.assertEqual(planned()[path][0], "ReadWrite")

    def test_every_folder_nano_is_given_is_a_launchs_too(self) -> None:
        # What nano_owner hands to nano under /storage for games to write.
        owner = function(S00, "nano_owner")
        for path in re.findall(r"/storage/(?:\.config/(?!thimsy)[a-z0-9]+|\.local|\.cache|ports)\b", owner):
            self.assertIn(path, planned())

    def test_what_a_game_does_not_see(self) -> None:
        p = planned()
        self.assertEqual(p["/storage/.local/share/cog"], ("Hidden", True))    # an app does
        self.assertEqual(p["/storage/.cache/cog"], ("Hidden", True))
        self.assertEqual(p["/storage/.cache/thimsy-sharefs"], ("Hidden", False))
        self.assertEqual(p["/storage/.cache/thimsy"], ("ReadOnly", False))

    def test_the_config_folder_is_never_a_view(self) -> None:
        self.assertIn('kConfigFolder = "/storage/.config/thimsy"', HEADER)
        for path in planned():
            self.assertFalse(path.startswith("/storage/.config/thimsy"), path)
            self.assertNotIn(path, ("/storage", "/storage/.config", "/storage/thimsy", "/storage/emulated"))

    def test_syncthing_sees_neither_the_settings_nor_the_browser(self) -> None:
        plan = re.search(r"planSyncthingViews\(\) \{(.*?)^\}", PLAN, re.S | re.M)
        assert plan
        views = dict(re.findall(r'\{(?:"([^"]+)"|kInternalStorage), ViewAccess::(\w+)', plan.group(1)))
        self.assertEqual(views["/storage/.local/share/cog"], "Hidden")
        self.assertEqual(views["/storage/.cache"], "Hidden")
        self.assertFalse([p for p in views if p.startswith("/storage/.config")])
        self.assertIn("p.noexec = true;", plan.group(1))

    def test_the_browsers_folders_are_the_hidden_ones(self) -> None:
        # cog-start's own folders: if they move, a game must not see the new ones either.
        text = (LINUX / "gpl/package/thimsy-cog/cog-start").read_text(encoding="utf-8")
        homes = dict(re.findall(r"(XDG_\w+_HOME)=\"\$\{\1:-([^}]+)\}\"", text))
        made = re.search(r"^mkdir -p (.*)$", text, re.M)
        assert made
        folders = {re.sub(r"\$(\w+)", lambda m: homes[m.group(1)], p) for p in re.findall(r'"([^"]+)"', made.group(1))}
        self.assertEqual(folders, {p for p, (access, games) in planned().items() if access == "Hidden" and games})
        self.assertEqual(len(folders), 2)


if __name__ == "__main__":
    unittest.main()
