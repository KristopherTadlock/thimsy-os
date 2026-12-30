"""The disc swap hotkey (disc_next, Anbernic + the left face button) in the shipped hotkey profiles.

RetroArch's disk_next only works with the core's virtual disc tray open, and the Android build has no
network commands, so its profile taps the eject toggle, next disc and eject toggle keys in turn
(the key_sequence driver) and binds those two keys in retroarch.cfg. The keys are Page Up (tray) and
Page Down (next disc): free in every profile, in the shipped retroarch.cfg, on every device's key
table, and neither F9 (a real key on the RG Rotate and RG Vita) nor F10 (the Anbernic button). Every
other emulator has no disc swap a key can reach, so its disc_next is "none" (Not available).

The binding is also run through Nano's own provisioning (NanoHotkeys.cpp provisionFile, built with
g++ beside tests/fixtures/nano_hotkeys): RetroArch writes an unbound key as "nul", and its shipped
config has the disc keys that way.
"""
import glob
import json
import os
import re
import shutil

from tests import util
from tests.unit import test_nano_units as units

HOTKEYS = os.path.join(util.MODS, "hotkeys")
FIXTURE = os.path.join(util.TESTS, "fixtures", "nano_hotkeys")
RA_CONFIG = "${sdcard}/Android/data/com.retroarch.aarch64/files/retroarch.cfg"
RA_PAYLOAD = os.path.join(util.AOSP, "gammaos/retroarch/retroarch.tar.zst")
RA_MEMBER = "sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg"
EJECT, NEXT = "PAGE_UP", "PAGE_DOWN"
# The RetroArch profile's keys: Android KeyEvent name, keycode, and RetroArch's config name.
RA_KEYS = {"F2": (132, "f2"), "F4": (134, "f4"), "SPACE": (62, "space"), "R": (46, "r"),
           EJECT: (92, "pageup"), NEXT: (93, "pagedown")}
# RetroArch's binds for the profile's key actions.
RA_BINDS = {"save_state": "input_save_state", "load_state": "input_load_state",
            "fast_forward": "input_toggle_fast_forward", "rewind": "input_rewind"}


def profiles():
    out = {}
    for path in sorted(glob.glob(os.path.join(HOTKEYS, "*.json"))):
        with open(path, encoding="utf-8") as f:
            p = json.load(f)
        out[p["id"]] = p
    return out


def action_keys(spec):
    """The keys a driver spec presses, as named in the profile."""
    keys = list(spec.get("keys", []))
    if "key" in spec:
        keys.append(spec["key"])
    return keys + list(spec.get("mods", []))


def ra_values():
    # The hotkey rules; the shader setting on the same file is a "once" rule with its own test
    # (owner54-6), and the player-slot reservations are a "onceIfDefault" rule (padmerge56,
    # checked exactly by scripts/check_player_provisioning.py).
    rules = [r for r in profiles()["retroarch"].get("provision", [])
             if r.get("file") == RA_CONFIG and r.get("mode") not in ("once", "onceIfDefault")]
    values = {}
    for r in rules:
        values.update(r["values"])
    return rules, values


class Profiles(util.TestCase):
    def test_retroarch_opens_the_tray_around_next_disc(self):
        spec = profiles()["retroarch"]["actions"]["disc_next"]
        self.assertEqual(spec["driver"], "key_sequence")
        self.assertEqual(spec["keys"], [EJECT, NEXT, EJECT])
        # Each tap is held 100 ms (ThimsyHotkeyController.TAP_HOLD_MS): the next starts after it.
        self.assertGreater(spec.get("gap_ms", 150), 100)

    def test_retroarch_binds_the_keys_it_sends(self):
        """Every key the RetroArch profile taps is the one bound in retroarch.cfg, disc keys included.
        Added only where unset ("add"), so a user's own disc keys stay."""
        rules, values = ra_values()
        self.assertTrue(rules)
        self.assertTrue(all(r.get("mode", "add") == "add" for r in rules))
        self.assertEqual(values["input_disk_eject_toggle"], RA_KEYS[EJECT][1])
        self.assertEqual(values["input_disk_next"], RA_KEYS[NEXT][1])
        self.assertNotIn("input_disk_prev", values)   # no previous-disc hotkey
        actions = profiles()["retroarch"]["actions"]
        for action, bind in RA_BINDS.items():
            if actions[action]["driver"] in ("key", "key_toggle", "key_hold"):
                self.assertEqual(values[bind], RA_KEYS[actions[action]["key"]][1], action)

    def test_disc_keys_clash_with_nothing(self):
        """No other action of any profile sends them, no provisioning binds their keycodes, they are
        not F9 or F10, and no device's key table maps them."""
        disc = {EJECT, NEXT}
        for pid, p in profiles().items():
            for action, spec in p["actions"].items():
                if pid == "retroarch" and action == "disc_next":
                    continue
                self.assertFalse(disc & set(action_keys(spec)), f"{pid} {action}")
            # Slot descriptors (40 hex, padmerge56) are not keycodes: their
            # hex can contain "93" between letters (ARMSX2's pins).
            text = re.sub(r"(?<![0-9a-f])[0-9a-f]{40}(?![0-9a-f])", "", json.dumps(p.get("provision", [])))
            for code in (RA_KEYS[EJECT][0], RA_KEYS[NEXT][0]):
                self.assertIsNone(re.search(r'(?<![\d.])%d(?![\d.])' % code, text), f"{pid} binds keycode {code}")
        self.assertFalse(disc & {"F9", "F10"})
        with open(os.path.join(util.MODS, "device-keys.json"), encoding="utf-8") as f:
            device_keys = f.read()
        names = set(re.findall(r'"android":\s*"([A-Z0-9_]+)"', device_keys))
        self.assertTrue(names)
        self.assertFalse(disc & names)

    def test_disc_keys_are_free_in_the_shipped_retroarch_cfg(self):
        """Nothing in RetroArch's shipped config is on Page Up or Page Down, and its disc keys are
        unbound ("nul"), so the provisioning has to bind them."""
        if not os.path.isfile(RA_PAYLOAD):
            self.skipTest(f"no {RA_PAYLOAD}")
        if not shutil.which("tar") or not shutil.which("zstd"):
            self.skipTest("tar or zstd isn't on PATH")
        proc = self.assertOk(util.run(["tar", "--zstd", "-xOf", RA_PAYLOAD, RA_MEMBER], timeout=300))
        cfg = dict(re.findall(r'^(\w+) = "(.*)"$', proc.stdout, re.M))
        self.assertIn("input_save_state", cfg)
        users = {k: v for k, v in cfg.items() if k.startswith("input_") and v in ("pageup", "pagedown")}
        self.assertEqual(users, {})
        for bind in ("input_disk_eject_toggle", "input_disk_next"):
            self.assertEqual(cfg.get(bind), "nul", bind)
        # The other keys the profile sends are RetroArch's own defaults there.
        _rules, values = ra_values()
        for bind in RA_BINDS.values():
            self.assertEqual(cfg.get(bind), values[bind], bind)

    def test_only_retroarch_swaps_discs(self):
        """Standalone emulators (Flycast, ARMSX2, Dolphin and the rest) have no disc swap a key can
        reach: Not available, and the fallback too."""
        for pid, p in profiles().items():
            if pid == "retroarch":
                continue
            self.assertEqual(p["actions"].get("disc_next"), {"driver": "none"}, pid)


class Engine(util.TestCase):
    def test_provisioning_binds_the_disc_keys(self):
        """Through Nano's own code: "nul" (unbound) disc keys become Page Up and Page Down, missing
        ones are added, and the user's own keys stay."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp", "NanoHotkeysRun.cpp")
        work = self.path("src")
        os.makedirs(work)
        for rel, text in zip(rels, units.nano_sources(rels, patch)):
            if text is None:
                self.skipTest(f"neither the AOSP tree nor the patch has {rel}")
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = self.path("ra_disc")
        stubs = os.path.join(FIXTURE, "stubs")
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-I", stubs, "-I", units.GTEST, "-I", work,
                                os.path.join(FIXTURE, "ra_disc_test.cpp"), os.path.join(work, "NanoHotkeys.cpp"),
                                os.path.join(work, "NanoJson.cpp"),
                                os.path.join(work, "NanoProvisionFile.cpp"), os.path.join(work, "NanoHotkeysRun.cpp")]
                              + util.nano_rust(work) + ["-o", exe], timeout=300))
        cfgs = self.path("cfgs")
        os.makedirs(cfgs)
        env = dict(os.environ, THIMSY_HOTKEYS=HOTKEYS, THIMSY_WORK=os.path.realpath(cfgs))
        proc = self.assertOk(util.run([exe], env=env))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
        for name in ("RaDiscKeys.UnboundKeysGetPageUpAndPageDown", "RaDiscKeys.MissingKeysAreAdded",
                     "RaDiscKeys.TheUsersOwnDiscKeysStay"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))
