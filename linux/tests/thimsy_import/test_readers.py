"""The readers on their own: options, package.mk evaluation, YAML, quirks, links, schema."""

from __future__ import annotations

import json
import os
import shutil
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402
from thimsy_import import devicejson, inputplumber, linuxmk, options, quirks, rocknix  # noqa: E402
from thimsy_import.rocknix import ImportError_  # noqa: E402

MK = (c.FIXTURE / "projects/ROCKNIX/packages/linux/package.mk").read_text(encoding="utf-8")


class OptionsTest(unittest.TestCase):
    def test_real_rk3566_options(self):
        o = options.Options().read((c.FIXTURE / "projects/ROCKNIX/devices/RK3566/options")
                                   .read_text(encoding="utf-8"), "options")
        self.assertEqual(o.get("TARGET_CPU"), "cortex-a55")       # the aarch64 branch, not arm
        self.assertIsNone(o.get("TARGET_FPU"))                    # only in the arm branch
        self.assertEqual(o.get("FIRMWARE"), "extra-firmware")
        self.assertEqual(o.get("HW_CPU"), "Rockchip RK3566")
        self.assertIsNone(o.get("KERNEL_MAKE_EXTRACMD"))          # dynamic: never expanded
        self.assertIn("KERNEL_MAKE_EXTRACMD", o.dynamic)

    def test_append(self):
        o = options.Options().read('UBOOT_FIRMWARE="rkbin"\nUBOOT_FIRMWARE+=" atf"\n', "x")
        self.assertEqual(o.get("UBOOT_FIRMWARE"), "rkbin atf")


class LinuxMkTest(unittest.TestCase):
    def setUp(self):
        self.mk = linuxmk.LinuxMk(MK, "package.mk")

    def test_quoted_regex_is_literal(self):
        env = {"DEVICE": "H700"}
        self.assertFalse(linuxmk.eval_test('[[ "${DEVICE}" =~ "RK3326|RK3399|S922X|H700" ]]', env))
        self.assertTrue(linuxmk.eval_test('[[ "${DEVICE}" =~ RK3326|H700 ]]', env))
        self.assertTrue(linuxmk.eval_test('[[ "${DEVICE}" == H7* ]]', env))
        self.assertFalse(linuxmk.eval_test('[[ "${DEVICE}" == "H7*" ]]', env))

    def test_patch_dirs_and_version(self):
        self.assertEqual(self.mk.patch_dirs("RK3566", ""), ["mainline", "RK3566", "default", "mainline-rockchip", "7.3"])
        self.assertEqual(self.mk.patch_dirs("H700", ""), ["mainline", "H700", "default"])
        self.assertEqual(self.mk.patch_dirs("RK3588", "x"), ["x", "RK3588", "default"])
        v = self.mk.version("RK3566")
        self.assertEqual(v["url"], "https://www.kernel.org/pub/linux/kernel/v7.x/linux-7.3.5.tar.xz")
        self.assertEqual(self.mk.version("RK3588")["url"],
                         "https://github.com/armbian/linux-rockchip/archive/b8e62bed74766b6c8c423a767b35495e78b64caf.tar.gz")

    def test_family_without_branch(self):
        with self.assertRaises(ImportError_):
            self.mk.version("S922X")

    def edited(self, old, new):
        self.assertIn(old, MK)
        return linuxmk.LinuxMk(MK.replace(old, new, 1), "package.mk")

    def test_a_kernel_source_set_outside_the_case_stops(self):
        # Once the branch has it bash takes the later line; the import would keep the branch's.
        for line in ('PKG_VERSION="7.3.6"\n', 'PKG_URL="https://example.org/${PKG_VERSION}.tar.xz"\n',
                     '[ "${DEVICE}" = "RK3566" ] && PKG_SHA256="00"\n'):
            with self.subTest(line=line), self.assertRaisesRegex(ImportError_, "outside the case"):
                self.edited("esac\n\nPKG_KERNEL_CFG_FILE", "esac\n" + line + "\nPKG_KERNEL_CFG_FILE").version("RK3566")

    def test_patch_dirs_under_a_condition_stop(self):
        for block in ('if [ "${TARGET_ARCH}" = "arm" ]; then\n  PKG_PATCH_DIRS+=" arm"\nfi\n',
                      'if [ "${TARGET_ARCH}" = "arm" ]; then\nPKG_PATCH_DIRS+=" arm"\nfi\n',
                      'case ${TARGET_ARCH} in\n  arm)\n    PKG_PATCH_DIRS+=" arm"\n    ;;\nesac\n'):
            with self.subTest(block=block), self.assertRaisesRegex(ImportError_, "under a condition"):
                self.edited("case ${DEVICE} in\n", block + "case ${DEVICE} in\n").patch_dirs("RK3566", "")

    def test_a_value_of_more_than_one_word_stops(self):
        old = '    PKG_PATCH_DIRS+=" 7.3"\n'
        self.assertEqual(self.edited(old, old[:-1] + "  # note\n").patch_dirs("RK3566", "")[-1], "7.3")
        for new in ('+=" 7.3 "${DEVICE}"-x"', '+=" 7.3"$(x)', "+=' ${DEVICE}'", '+=" \\${DEVICE}"', '+=" 7.3 \\'):
            with self.subTest(new=new), self.assertRaisesRegex(ImportError_, "value not understood"):
                self.edited(old, "    PKG_PATCH_DIRS" + new + "\n").patch_dirs("RK3566", "")
        with self.assertRaisesRegex(ImportError_, "needs the shell"):
            self.edited('PKG_VERSION="7.3.5"', 'PKG_VERSION="${KERNEL_VERSION}"').version("RK3566")

    def test_shapes_bash_reads_another_way_stop(self):
        env = {"DEVICE": "RK3566", "V": "a1b2"}
        for cond in ('[[ "${DEVICE}" == ${OTHER} ]]', '[[ "${DEVICE}" == "RK"* ]]', '[[ "${DEVICE}" == "${OTHER}" ]]',
                     '[[ "${DEVICE}" =~ ^[[:alnum:]]+$ ]]', '[[ "${DEVICE}" =~ \\d ]]', '[[ "${DEVICE}" =~ *66 ]]',
                     '[[ "${DEVICE}" == @(RK3566|H700) ]]', '[ "${DEVICE}" =~ RK3566 ]'):
            with self.subTest(cond=cond), self.assertRaises(ImportError_):
                linuxmk.eval_test(cond, env)
        with self.assertRaises(ImportError_):
            linuxmk.expand("${V//[0-9]/}", env)
        self.assertEqual(linuxmk.expand("${V/a/\\1}", env), "\\11b2")

    def test_a_test_that_is_turned_round(self):
        for line, rk3566, h700 in (
                ('if [ ! "${DEVICE}" = "H700" ]; then', True, False),
                ('if [ ! "${DEVICE}" != "H700" ]; then', False, True),
                ('if [ "${ARCH}" = "arm" -a ! "${DEVICE}" = "H700" ]; then', True, False),
                ('if [[ ! "${DEVICE}" =~ RK3326|H700 ]]; then', True, False),
                ('if ! [[ "${DEVICE}" == RK* ]]; then', False, True),
                ('if ! [ "${ARCH}" = "arm" ] && [ "${DEVICE}" = "H700" ]; then', False, True)):
            with self.subTest(line=line):
                self.assertEqual((linuxmk.device_test(line, "RK3566"), linuxmk.device_test(line, "H700")),
                                 (rk3566, h700))

    def test_which_branches_of_a_chain_are_the_familys(self):
        def names(text, family):
            mk = linuxmk.LinuxMk("f() {\n%s}\n" % text, "p", require_case=False)
            return [b.name.split(":")[-1] for b in mk.device_blocks(family)]
        chain = '  if [ "${DEVICE}" = "H700" ]; then\n    a\n  elif [ "${X}" = "1" ]; then\n    b\n  else\n    c\n  fi\n'
        self.assertEqual(names(chain, "H700"), ["if#1"])
        self.assertEqual(names(chain, "RK3566"), ["elif#1", "else#2"])
        # An else of another question is nobody's, also inside a branch for one device.
        plain = '  if [ "${X}" = "1" ]; then\n    a\n  else\n    b\n  fi\n'
        self.assertEqual(names(plain, "RK3566"), [])
        self.assertEqual(names('  if [ "${DEVICE}" = "H700" ]; then\n%s  fi\n' % plain, "RK3566"), [])
        # One line for every device but one is left out.
        self.assertEqual(names('  [ ! "${DEVICE}" = "H700" ] && a\n', "RK3566"), [])
        self.assertEqual(names('  [ ! "${DEVICE}" != "RK3566" ] && a\n', "RK3566"), ["device-lines"])

    def test_the_other_way_to_install_dtbs_is_named_as_its_own(self):
        does = {h["block"]: h["does"] for h in self.mk.handport("S922X")}
        self.assertEqual(does, {"package.mk:makeinstall_target:else#1": "family-specific shell block"})

    def test_two_firmware_blocks_stop(self):
        mk = self.edited("pre_make_target() {\n", 'pre_make_target() {\n  if [ "${DEVICE}" = "H700" ]; then\n'
                         "    config CONFIG_EXTRA_FIRMWARE x\n  fi\n")
        with self.assertRaisesRegex(ImportError_, "two blocks"):
            mk.extra_firmware_block("H700")

    def test_extra_firmware_block(self):
        self.assertIsNone(self.mk.extra_firmware_block("RK3566"))
        self.assertIn('"H700"', self.mk.extra_firmware_block("H700").lines[0])


class YamlTest(unittest.TestCase):
    def test_subset(self):
        doc = inputplumber.load_yaml(
            "a: 1\nb:\n  - x: \"q\"\n    y: [1, 2]\n  - plain\nc:\n  d: true  # c\nempty: []\n")
        self.assertEqual(json.loads(json.dumps(doc)),
                         {"a": 1, "b": [{"x": "q", "y": [1, 2]}, "plain"], "c": {"d": True}, "empty": []})

    def test_refuses_anchors(self):
        with self.assertRaises(ImportError_):
            inputplumber.load_yaml("a: &x 1\n")


class QuirksTest(unittest.TestCase):
    def test_facts_only_from_profile_heredocs(self):
        text = ("#!/bin/sh\ncat <<EOF >/storage/.config/profile.d/020-gpios\nDEVICE_PWM_MOTOR=\"pwmchip1\"\n"
                "BAD=\"$(id)\"\nEOF\necho 1 > /sys/x\ncat <<EOF >/storage/x.ini\nNOT_A_FACT=1\nEOF\n")
        facts, rejected = quirks.read_facts(text)
        self.assertEqual(dict(facts), {"DEVICE_PWM_MOTOR": "pwmchip1"})
        self.assertEqual(rejected, ['BAD="$(id)"'])

    def test_text_link_followed(self):
        tree = rocknix.RocknixTree(str(c.FIXTURE), "next", c.COMMIT)
        qf = quirks.for_device(tree, "RK3566", "Anbernic RG ARC-S")
        self.assertEqual(qf.facts.get("DEVICE_PWM_MOTOR"), "pwmchip1")
        self.assertIn("projects/ROCKNIX/packages/hardware/quirks/devices/Anbernic RG ARC-S/020-gpios", qf.sources)


    def test_a_text_link_out_of_the_tree_is_refused(self):
        with c.TempDir() as tmp:
            tree = tmp / "tree"
            shutil.copytree(str(c.FIXTURE), str(tree))
            (tmp / "host.txt").write_text("host file\n", encoding="utf-8")
            (tree / "planted").write_text("../host.txt", encoding="utf-8")
            t = rocknix.RocknixTree(str(tree), "next", c.COMMIT)
            with self.assertRaises(ImportError_):
                t.read_text(t.path("planted"))


class SchemaTest(unittest.TestCase):
    BOARDS = ["board/rk3566/devices/anbernic-rg-arc-d.json", "board/rk3566/devices/anbernic-rg-arc-s.json",
              "board/qemu-aarch64-virt/devices/qemu-virt.json"]

    def test_board_files_valid(self):
        for rel in self.BOARDS:
            doc = json.loads((c.LINUX / rel).read_text(encoding="utf-8"))
            self.assertEqual(devicejson.check(doc), [], rel)

    def test_a_wrong_shape_is_named(self):
        """A pad block of the wrong shape gives the schema's message, as `catalog.py check` prints it. The
        cross-field rules ran on it too and raised, so neither the file nor the mistake was named."""
        text = (c.LINUX / self.BOARDS[0]).read_text(encoding="utf-8")
        for field, value in (("rumble", "vibrator"), ("rumble", None), ("sources", None),
                             ("buttons", {"south": 304}), ("sticks", ["left"]), ("triggers", {"l2": 312})):
            bad = json.loads(text)
            bad["pad"][field] = value
            errs = devicejson.check(bad)
            self.assertTrue(any("/pad/" + field in e for e in errs), "%s: %s" % (field, errs))

    def test_thimsy_prop_fields(self):
        """modules, product and props: the fields thimsy-prop boot reads (rust/crates/thimsy-tools/src/bin/thimsy-prop)."""
        doc = json.loads((c.LINUX / self.BOARDS[0]).read_text(encoding="utf-8"))
        ok = json.loads(json.dumps(doc))
        ok["modules"] = ["joypad", "rocknix-singleadc-joypad"]
        ok["product"] = {"manufacturer": "Anbernic", "model": "RG ARC-D", "platform": "rk3566"}
        ok["props"] = {"ro.gammaos.device": "arc-d", "ro.thimsy.audio.volume_control": "Master", "ro.x.n": 3}
        self.assertEqual(devicejson.check(ok), [])
        for field, value in (("modules", ["bad name"]), ("modules", "joypad"), ("modules", ["a", "a"]),
                             ("product", {"serial": "x"}), ("product", {"model": ""}),
                             ("props", {"sys.x": "1"}), ("props", {"ro.x": ["list"]})):
            bad = json.loads(json.dumps(doc))
            bad[field] = value
            self.assertTrue(devicejson.check(bad), "%s=%r accepted" % (field, value))

    def test_a_pattern_ends_at_the_end_of_the_text(self):
        schema = {"type": "string", "pattern": "^[a-z]+$"}
        self.assertEqual(devicejson.validate("abc", schema), [])
        self.assertTrue(devicejson.validate("abc\n", schema))

    def test_qemu_enter_is_south(self):
        doc = json.loads((c.LINUX / self.BOARDS[2]).read_text(encoding="utf-8"))
        self.assertIn({"source": "virtio-keyboard", "code": "KEY_ENTER", "to": "BTN_SOUTH"}, doc["pad"]["buttons"])

    def test_bad_pads_rejected(self):
        doc = json.loads((c.LINUX / self.BOARDS[0]).read_text(encoding="utf-8"))
        bad = json.loads(json.dumps(doc))
        bad["pad"]["buttons"][0]["to"] = "BTN_TRIGGER_HAPPY1"
        self.assertTrue(devicejson.check(bad))
        bad = json.loads(json.dumps(doc))
        bad["pad"]["buttons"][0]["source"] = "nope"
        self.assertTrue(any("unknown source" in e for e in devicejson.check(bad)))
        bad = json.loads(json.dumps(doc))
        bad["pad"]["face_buttons"] = 5
        self.assertTrue(devicejson.check(bad))
        bad = json.loads(json.dumps(doc))
        bad["quirk_facts"] = {"X": "$(reboot)"}
        self.assertTrue(devicejson.check(bad))
        bad = json.loads(json.dumps(doc))
        bad["pad"]["sticks"] = [{"name": "left", "source": "gpio-keys-control",
                                 "x": {"code": "ABS_X", "to": "ABS_Z"}, "y": {"code": "ABS_Y", "to": "ABS_Y"}}]
        self.assertTrue(devicejson.check(bad))

    def test_generated_matches_hand_written_pad_facts(self):
        """The importer's ARC facts agree with the hand-written board file where both speak.

        A and B differ on purpose: ROCKNIX, which the importer reads, swaps them, and an RG ARC-D showed them
        crossed that way (CU-ARCD-2). The board file passes both codes through."""
        crossed = {"BTN_SOUTH": "BTN_EAST", "BTN_EAST": "BTN_SOUTH"}
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            gen = json.loads((tmp / "generated/rk3566/devices/anbernic-rg-arc-d.json").read_text(encoding="utf-8"))
        hand = json.loads((c.LINUX / self.BOARDS[0]).read_text(encoding="utf-8"))
        self.assertEqual(gen["model"], hand["model"])
        gmap = {(b["source"], b["code"]): b["to"] for b in gen["pad"]["buttons"] if b["source"] == "gpio-keys-control"}
        for b in hand["pad"]["buttons"]:
            if b["source"] == "gpio-keys-control":
                got = gmap[(b["source"], b["code"])]
                if b["code"] in crossed:
                    self.assertEqual((b["to"], got), (b["code"], crossed[b["code"]]), b["code"])
                else:
                    self.assertEqual(got, b["to"], b["code"])
        self.assertEqual(gen["pad"]["face_buttons"], hand["pad"]["face_buttons"])
        self.assertEqual(gen["vibrator"], hand["vibrator"])

    def test_merge(self):
        m = devicejson.merge({"a": {"b": 1, "c": [1]}, "d": 1}, {"a": {"c": [2]}, "e": 2})
        self.assertEqual(json.loads(json.dumps(m)), {"a": {"b": 1, "c": [2]}, "d": 1, "e": 2})


if __name__ == "__main__":
    unittest.main()
