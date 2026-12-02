"""D1 in a new image: mame_opt.py turns libretro MAME's per-game button profiles on in the RetroArch
payload's MAME/MAME.opt, and 10-update-emulators.sh puts that file in the payload (arcade_controls_plan.md
§6.3). An existing install is changed once by Nano instead (NanoMameProfiles_test)."""
import os

from tests import util

mo = util.load_script("mame_opt")


class Enable(util.TestCase):
    def test_new_file(self):
        opt = self.path("tree/sdcard/RetroArch/config/MAME/MAME.opt")
        proc = self.assertOk(util.run_script("mame_opt", opt))
        self.assertEqual('mame_buttons_profiles = "enabled"\n', util.slurp(opt, text=True))
        self.assertIn("added", proc.stdout)
        # A second run changes nothing.
        proc = self.assertOk(util.run_script("mame_opt", opt))
        self.assertEqual('mame_buttons_profiles = "enabled"\n', util.slurp(opt, text=True))
        self.assertIn("already enabled", proc.stdout)

    def test_existing_file_keeps_its_other_lines(self):
        self.assertEqual(('a = "1"\nmame_buttons_profiles = "enabled"\nb = "2"\n', "set"),
                         mo.enable('a = "1"\nmame_buttons_profiles = "disabled"\nb = "2"\n'))
        self.assertEqual(('a = "1"\nmame_buttons_profiles = "enabled"\n', "added"), mo.enable('a = "1"'))
        self.assertEqual(('x = "1"\r\nmame_buttons_profiles = "enabled"\r\n', "set"),
                         mo.enable('x = "1"\r\nmame_buttons_profiles = "disabled"\r\n'))
        self.assertEqual(('mame_buttons_profiles_x = "1"\nmame_buttons_profiles = "enabled"\n', "added"),
                         mo.enable('mame_buttons_profiles_x = "1"\n'))

    def test_refuses_a_link(self):
        target = self.write("real.opt", "")
        link = self.path("MAME.opt")
        os.symlink(target, link)
        self.assertFails(util.run_script("mame_opt", link), "symbolic link")

    def test_usage(self):
        self.assertFails(util.run_script("mame_opt"), "mame_opt.py MAME_OPT")


class Payload(util.TestCase):
    def test_update_emulators_adds_mame_opt(self):
        """10-update-emulators.sh writes MAME.opt into the payload tree on Nano's base, before it is
        repacked, and adds the file to the repacked paths when no path above takes it in."""
        text = util.slurp(os.path.join(util.MODS, "10-update-emulators.sh"), text=True)
        made = 'mame_opt="$work/tree/sdcard/RetroArch/config/MAME/MAME.opt"\n'
        call = '  python3 -I "$MODS/../scripts/mame_opt.py" "$mame_opt"\n'
        self.assertEqual(1, text.count(made))
        self.assertEqual(1, text.count(call))
        at = text.index(call)
        self.assertGreater(at, text.index(made))
        self.assertLess(text.rindex("if is_nano_base \"$SYSTEM\"; then\n", 0, at), at)
        root = 'grep -qxF "$c" "$work/roots" || echo "sdcard/RetroArch/config/MAME/MAME.opt" >>"$work/roots"\n'
        self.assertEqual(1, text.count(root))
        self.assertLess(text.index('tar -tf "$work/in.tar" | python3 -I'), text.index(root))
        self.assertLess(text.index(root), text.index('(cd "$work/tree" && tar -cpf "$work/out.tar"'))
        self.assertLess(at, text.index('(cd "$work/tree" && tar -cpf "$work/out.tar"'))
