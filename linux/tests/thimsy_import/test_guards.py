"""E.7: a changed case block stops the import (hash guard); --accept-guards records it."""

from __future__ import annotations

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402

MK = "projects/ROCKNIX/packages/linux/package.mk"


def edit(src, rel, old, new):
    p = src / rel
    text = p.read_text(encoding="utf-8")
    assert old in text, old
    p.write_bytes(text.replace(old, new, 1).encode("utf-8"))


class GuardTest(unittest.TestCase):
    def setUp(self):
        self.tmp = c.TempDir()
        root = self.tmp.__enter__()
        self.src = c.copy_fixture(root)
        self.out = root / "out"
        for fam in c.FAMILIES:
            code, _o, err = c.run(self.out, fam, self.src)
            self.assertEqual(code, 0, err)
        self.before = c.snapshot(self.out)

    def tearDown(self):
        self.tmp.__exit__(None, None, None)

    def test_changed_case_block_stops_the_import(self):
        edit(self.src, MK, '    PKG_PATCH_DIRS+=" 7.3"\n', '    PKG_PATCH_DIRS+=" 7.3 rk-extra"\n')
        code, _o, err = c.run(self.out, "RK3566", self.src)
        self.assertEqual(code, 3)
        self.assertIn("changed: %s:case:RK3566" % MK, err)
        self.assertEqual(c.snapshot(self.out), self.before, "a stopped import must write nothing")
        code, _o, err = c.run(self.out, "RK3566", self.src, "--accept-guards")
        self.assertEqual(code, 0, err)
        code, _o, err = c.run(self.out, "RK3566", self.src)
        self.assertEqual(code, 0, err)

    def test_other_family_branch_does_not_stop(self):
        edit(self.src, MK, 'PKG_GIT_CLONE_BRANCH="rk-6.1-rkr3"', 'PKG_GIT_CLONE_BRANCH="rk-6.1-rkr4"')
        code, out, err = c.run(self.out, "RK3566", self.src)
        self.assertEqual(code, 0, err)
        self.assertIn("wrote 0, removed 0", out)

    def test_firmware_block_and_unpack_order_are_guarded(self):
        edit(self.src, MK, "rtw88/rtw8821c_fw.bin ${PKG_BUILD}", "rtl_bt/rtl8723ds_fw.bin ${PKG_BUILD}")
        code, _o, err = c.run(self.out, "H700", self.src)
        self.assertEqual(code, 3)
        self.assertIn(":pre_make_target:elif#1", err)
        edit(self.src, "scripts/unpack", "      ${PATCH_DIRS_PKG} \\\n", "      ${PATCH_DIRS_PRJ} \\\n")
        code, _o, err = c.run(self.out, "RK3566", self.src)
        self.assertEqual(code, 3)
        self.assertIn("scripts/unpack:patch-order", err)

    def test_how_the_patches_are_applied_is_guarded(self):
        edit(self.src, "scripts/unpack", 'patch -d "${PKG_BUILD}" -p1 <', 'patch -d "${PKG_BUILD}" -p1 -F3 <')
        code, _o, err = c.run(self.out, "RK3566", self.src)
        self.assertEqual(code, 3)
        self.assertIn("changed: scripts/unpack:patch-order", err)

    def test_a_new_block_for_the_family_stops_however_it_is_written(self):
        # ROCKNIX's packages use each of these forms.
        for new, name in (
                ('  if [[ "${DEVICE}" =~ RK3326|RK3566|RK3576 ]]; then\n    x\n  fi\n', "pre_make_target:if#1"),
                ('  if [[ "${DEVICE}" == RK* ]]; then\n    x\n  fi\n', "pre_make_target:if#1"),
                ('  if [ ${DEVICE} != "RK3326" ]; then\n    x\n  fi\n', "pre_make_target:if#1"),
                ('  if [ ! "${DEVICE}" = "RK3326" ]; then\n    x\n  fi\n', "pre_make_target:if#1"),
                ('  if [ "${DEVICE}" = "H700" ]; then\n    x\n  else\n    y\n  fi\n', "pre_make_target:else#1"),
                ('  case ${DEVICE} in\n    RK3399|RK3566)\n      x\n      ;;\n  esac\n', "pre_make_target:case#1"),
                ('  [[ "${DEVICE}" == RK* ]] && x\n', "device-lines"),
                ("  if grep -q '^CONFIG_CFG80211=[ym]' .config; then\n    x\n  fi\n", None)):
            with self.subTest(new=new):
                p = self.src / MK
                was = p.read_bytes()
                try:
                    edit(self.src, MK, "pre_make_target() {\n", "pre_make_target() {\n" + new)
                    if name is None:
                        mk = c.cli.linuxmk.LinuxMk(p.read_text(encoding="utf-8"), MK)
                        self.assertIn("[ym]", "".join(b.text for b in mk.cfg80211_blocks()))
                        continue
                    code, _o, err = c.run(self.out, "RK3566", self.src)
                    self.assertEqual(code, 3, err)
                    self.assertIn("added: %s:%s" % (MK, name), err)
                finally:
                    p.write_bytes(was)

    def test_a_new_one_line_quirk_for_the_family_stops(self):
        rel = "projects/ROCKNIX/packages/hardware/quirks/package.mk"
        edit(self.src, rel, "  enable_service led-poweroff.service\n", "  enable_service led-poweroff.service\n"
             '  [ "${DEVICE}" = "RK3566" ] && enable_service x.service\n')
        code, _o, err = c.run(self.out, "RK3566", self.src)
        self.assertEqual(code, 3, err)
        self.assertIn("added: %s:device-lines" % rel, err)
        code, _o, err = c.run(self.out, "H700", self.src)
        self.assertEqual(code, 0, err)

    def test_a_new_block_for_other_families_does_not_stop(self):
        edit(self.src, MK, "pre_make_target() {\n",
             'pre_make_target() {\n  if [[ "${DEVICE}" == SM* ]]; then\n    x\n  fi\n'
             '  case ${DEVICE} in\n    S922X)\n      x\n      ;;\n  esac\n')
        code, _o, err = c.run(self.out, "RK3566", self.src)
        self.assertEqual(code, 0, err)

    def test_comment_only_change_does_not_stop(self):
        edit(self.src, MK, "    # Note that the patch dir 7.2", "    # NB: the patch dir 7.2")
        code, _o, err = c.run(self.out, "H700", self.src)
        self.assertEqual(code, 0, err)

    def test_unknown_patch_dir_shape_stops(self):
        edit(self.src, MK, '[[ "${DEVICE}" == RK* ]] && PKG_PATCH_DIRS+=" mainline-rockchip"',
             '[[ "${DEVICE}" == RK* || "${DEVICE}" == H7* ]] && PKG_PATCH_DIRS+=" mainline-rockchip"')
        code, _o, err = c.run(self.out, "RK3566", self.src, "--accept-guards")
        self.assertEqual(code, 2)
        self.assertIn("not supported", err)


if __name__ == "__main__":
    unittest.main()
