"""The sprd-drm.ko the release ships, with every switch as it stands in sprd_drm.py: vendor_dlkm's
(all_modes) and recovery's (without). The other test_sprd_drm_*.py files and test_vendor_patches.py
take the fixes one at a time, most with the newer ones pinned off, against the modules that ran on
the Cube; here nothing is pinned, so a fix that changes another's words, or a default that is
switched, shows up. It needs no vendor file.
"""
import os
import struct
from unittest import mock

from tests import a64, util
from tests.unit import test_sprd_drm_dpgone as dg
from tests.unit import test_sprd_drm_edid1440 as ed
from tests.unit import test_vendor_patches as vp

sprd_drm = vp.sprd_drm
MUTEX_LOCK = vp.MUTEX_LOCK
BL_LOCK = {0x37528: 0x94100000}              # the handler's bl mutex_lock, as a loader fills it in

# Words one fix changes in another's code, in both modules.
SWAPPED = {
    0x8a94: "b 0x328e4",                     # pd_event off: to fix F's lock first
    0x32a20: "b 0x24ae0",                    # after fix F's unlock: to fix G's report
}
# What all_modes adds to the dictionaries of the other files: UHD's and Y420's code, and the words
# they, EDID1440 and the mode table change.
ALL_MODES = {
    0x8ce0: "cmp w10, #0x92, lsl #12",       # mode_valid: the cap at 598016 kHz
    0x8ce8: "b 0x2497c",                     # the mode table's filter
    0x8e2c: "b.hi 0x8dd8",                   # 3840 wide passes
    0x8e3c: "b 0x8e54",                      # MODE_OK
    0x90f0: "strb w8, [x20, #3461]",         # encoder_mode_set: pixel mode = the bypass flag
    0x90f4: "cbz w8, 0x913c",
    0x90f8: "ldr w10, [x19, #56]",           # above 299008 kHz: 4:2:0, single pixel
    0x90fc: "cmp w10, #0x49, lsl #12",
    0x9100: "b.ls 0x913c",
    0x9104: "strb wzr, [x20, #3461]",
    0x9108: "mov w8, #0x1",
    0x910c: "b 0x9140",
    **{a: "nop" for a in range(0x9110, 0x913c, 4)},
    0x913c: "mov w8, wzr",
    0x9140: "mov w9, #0x8",
    0x943c: "b.ne 0x319f4",                  # RGB: slot 0's VSC off
    0x945c: "mov w25, #0x31810000",          # the VSC SDP: BT.709, CTA range, 8 bpc
    0x9510: "add x8, x19, #0xee1",           # always sdp_list slot 0
    0x9514: "add x1, sp, #0x10",
    0x9518: "mov x0, x19",
    0x951c: "str wzr, [x8]",
    0x319f4: "ldr x8, [x19, #3432]",
    0x319f8: "ldr w9, [x8, #1280]",
    0x319fc: "and w9, w9, #0xfffffffb",
    0x31a00: "dmb oshst",
    0x31a04: "str w9, [x8, #1280]",
    0x31a08: "b 0x9528",
    0x36fb8: "mov w8, #0x20000000",          # MISC0: 8 bpc
    0x202d0: "mov w24, #0x6",                # six records
    0x20364: "b 0x20c60",                    # EDID1440's pick
    0x203f8: "b.ne 0x1f278",                 # the next record: Y420's step, then UHD's
    0x24980: "mov w12, #0x6",
    0x249cc: "b 0x1f2c0",                    # a match: 4:2:0 checked again above 299 MHz
    0x249d8: "b.ne 0x1f2ac",
    0x249dc: "b 0x20b74",                    # not in the table: the EDID's 2560x1440?
    0x1f278: "adr x9, 0x24a30",              # GET_MODES past the 4K30 record
    0x1f27c: "cmp x21, x9",
    0x1f280: "b.ne 0x24a30",
    0x1f284: "mov w9, #0x1",
    0x1f288: "strb w9, [x19, #127]",         # ycbcr_420_allowed
    0x1f28c: "ldrb w9, [x19, #196]",         # the sink takes 4:2:0
    0x1f290: "tbz w9, #3, 0x203fc",
    0x1f294: "ldr x9, [x19, #248]",          # for VIC 97
    0x1f298: "ldr x10, [x19, #264]",
    0x1f29c: "orr x9, x9, x10",
    0x1f2a0: "tbz x9, #33, 0x203fc",
    0x1f2a4: "adr x21, 0x1f228",
    0x1f2a8: "b 0x202e4",
    0x1f2ac: "adr x13, 0x24a30",             # MODE_FILTER likewise
    0x1f2b0: "cmp x11, x13",
    0x1f2b4: "b.ne 0x24a44",
    0x1f2b8: "adr x11, 0x1f228",
    0x1f2bc: "b 0x24984",
    0x1f2c0: "cmp w10, #0x49, lsl #12",
    0x1f2c4: "b.ls 0x8db8",
    0x1f2c8: "ldrb w13, [x20, #196]",
    0x1f2cc: "tbz w13, #3, 0x1f2e8",
    0x1f2d0: "ldr x13, [x20, #248]",
    0x1f2d4: "ldr x14, [x20, #264]",
    0x1f2d8: "orr x13, x13, x14",
    0x1f2dc: "tbz x13, #33, 0x1f2e8",
    0x1f2e0: "lsr w10, w10, #1",             # 12 bits a pixel
    0x1f2e4: "b 0x8db8",
    0x1f2e8: "b 0x8dd8",
    0x24a30: "adr x9, 0x228e0",              # GET_MODES past the 2560x1440 record
    0x24a34: "cmp x21, x9",
    0x24a38: "b.ne 0x202e4",
    0x24a3c: "adr x21, 0x249e0",
    0x24a40: "b 0x202e4",
    0x24a44: "adr x13, 0x228e0",
    0x24a48: "cmp x11, x13",
    0x24a4c: "b.ne 0x24984",
    0x24a50: "adr x11, 0x249e0",
    0x24a54: "b 0x24984",
}
# The records, in the order the code walks them: address, name, clock, size, rate, type.
RECORDS = [
    (0x227a0, b"1280x720", 74250, (1280, 720), 60, 0x60),
    (0x227f0, b"1920x1080", 148500, (1920, 1080), 60, 0x68),
    (0x22840, b"1920x1080", 297000, (1920, 1080), 120, 0x60),
    (0x22890, b"2560x1440", 297000, (2560, 1440), 60, 0x60),
    (0x249e0, b"3840x2160", 297000, (3840, 2160), 30, 0x60),
    (0x1f228, b"3840x2160", 594000, (3840, 2160), 60, 0x60),
]


def expected(all_modes):
    """{address: text} of every new code word of the shipped module."""
    out = {}
    for name in ["PATCHES", "HPD_PATCHES", "IRQ_GUARD_PATCHES", "IRQ_MASK_PATCHES"] + (
            ["MODE_CHANGE_PATCHES", "GET_MODES_HOOKS", "GET_MODES", "MODE_FILTER", "WIDE_PATCHES",
             "WIDE_MP_PATCHES"] if all_modes else []):
        out.update(vp.DISASSEMBLY[name])
    out.update(vp.IRQ_LOCK_DISASSEMBLY)
    out.update(dg.DISASSEMBLY)
    out.update(SWAPPED)
    if all_modes:
        out.update({a + 4 * i: t for a, texts in ed.DISASSEMBLY.items() for i, t in enumerate(texts)})
        out.update(ALL_MODES)
    return out


class Shipped(util.TestCase):
    def setUp(self):
        super().setUp()
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        for k in ("THIMSY_DP_ALL_MODES", "THIMSY_DP_REFRESH", "THIMSY_DP_EDID1440"):
            os.environ.pop(k, None)

    def test_switches(self):
        on = ("WIDE", "WIDE_MP", "UHD", "Y420", "IRQ_MASK", "IRQ_LOCK", "DP_GONE", "EDID1440")
        self.assertEqual({k: getattr(sprd_drm, k) for k in on + ("REFRESH", "Y420_GUARDED")},
                         {**dict.fromkeys(on, True), "REFRESH": False, "Y420_GUARDED": False})

    def test_every_word(self):
        """Each module's new words are exactly the instructions listed, and its records those listed;
        no two patches overlap."""
        data = {a + 4 * i for a, *_ in RECORDS for i in range(20)}
        for all_modes in (False, True):
            table = sprd_drm.patches(all_modes)
            for (a, old, _), (b, _, _) in zip(table, table[1:]):
                self.assertLessEqual(a + 4 * len(old), b)
            new = vp.words(table)
            code = {a: a64.disassemble(a, w) for a, w in new.items() if not all_modes or a not in data}
            self.assertEqual(code, expected(all_modes))
            if all_modes:
                self.assertLessEqual(data, set(new))
        for addr, name, clock, size, rate, type_ in RECORDS:
            r = [new[addr + 4 * i] for i in range(20)]
            self.assertEqual((struct.pack("<4I", *r[:4]).rstrip(b"\0"), r[4], (r[5], r[10]), r[16], r[17]),
                             (name, clock, size, rate, type_))
            self.assertEqual(round(clock * 1000 / (r[8] * r[13])), rate)

    def test_what_the_build_writes(self):
        """patch_module as the build calls it (all_modes from THIMSY_DP_ALL_MODES) writes those words
        over the stock ones and touches nothing else."""
        for all_modes, value in ((True, "1"), (False, "0")):
            with mock.patch.dict(os.environ, {"THIMSY_DP_ALL_MODES": value}):
                ko, out = vp.patched(None, dict(os.environ))
            new = vp.words(sprd_drm.patches(all_modes))
            changed = {i - sprd_drm.TEXT_OFFSET for i in range(0, len(ko), 4) if ko[i:i + 4] != out[i:i + 4]}
            self.assertEqual(changed, {a for a, w in new.items() if vp.word(ko, a) != w})
            self.assertEqual({a: vp.word(out, a) for a in new}, new)

    def test_choice_from_the_environment(self):
        """Only "1" switches on; empty or unset leaves REFRESH and EDID1440 at their defaults; neither
        does anything without all_modes. Each choice has its own pin. Anything but 0 or 1 stops: taken for
        off, it would give another pinned module."""
        pins = {(True, False, True): sprd_drm.RELEASE_SHA256[True], (True, False, False): sprd_drm.TABLE1440_SHA256,
                (True, True, True): sprd_drm.REFRESH_SHA256, (True, True, False): sprd_drm.REFRESH_TABLE1440_SHA256,
                (False, False, False): sprd_drm.RELEASE_SHA256[False]}
        self.assertEqual(len(set(pins.values())), 5)
        for name in ("THIMSY_DP_ALL_MODES", "THIMSY_DP_REFRESH", "THIMSY_DP_EDID1440"):
            for value in ("true", "yes", " 1", "2"):
                with mock.patch.dict(os.environ, {name: value}), self.assertRaises(SystemExit) as e:
                    sprd_drm.release_choice()
                self.assertIn(name + " must be 0 or 1", str(e.exception.code))
        for all_modes in (None, "", "0", "1"):
            for refresh in (None, "", "0", "1"):
                for edid in (None, "", "0", "1"):
                    env = {"THIMSY_DP_ALL_MODES": all_modes, "THIMSY_DP_REFRESH": refresh, "THIMSY_DP_EDID1440": edid}
                    with mock.patch.dict(os.environ, {k: v for k, v in env.items() if v is not None}):
                        got = sprd_drm.release_choice()
                    want = (all_modes == "1", all_modes == "1" and refresh == "1",
                            all_modes == "1" and edid in (None, "", "1"))
                    self.assertEqual(got, want + (pins[want],), env)

    def test_without_fix_f(self):
        """The way back to the modules of builds up to 42 (README, TODO.md): IRQ_LOCK and DP_GONE off, with
        EDID_1440=0. Any part of it left out stops where build.sh asks for the pin, before its long steps,
        and says what is missing."""
        with mock.patch.object(sprd_drm, "IRQ_LOCK", False):
            for all_modes in (True, False):
                with self.assertRaises(SystemExit) as e:
                    sprd_drm.release_choice(all_modes, edid1440=False)
                self.assertIn("DP_GONE = False", str(e.exception.code))
            with mock.patch.object(sprd_drm, "DP_GONE", False):
                for switches in ({}, {"edid1440": False, "refresh": True}):
                    with self.assertRaises(SystemExit) as e:
                        sprd_drm.release_choice(True, **switches)
                    self.assertIn("EDID_1440=0", str(e.exception.code))
                self.assertEqual(sprd_drm.release_choice(True, edid1440=False)[3], sprd_drm.RELEASE_NOLOCK_SHA256[True])
                self.assertEqual(sprd_drm.release_choice(False)[3], sprd_drm.RELEASE_NOLOCK_SHA256[False])

    def test_docs(self):
        """The device checks and the build's texts name the modules a build writes now, not those before the
        last fix: a tester compares the sha256 of the module on the Cube with them."""
        def text(name):
            return util.slurp(os.path.join(util.ROOT, name), text=True)
        release, table = sprd_drm.RELEASE_SHA256[True], sprd_drm.TABLE1440_SHA256
        self.assertIn("sprd-drm.ko'` gives `%s`" % release, text("TODO.md"))
        plan = text("refresh_matching_plan.md")
        self.assertIn("must have sha256 `%s`" % sprd_drm.REFRESH_SHA256, plan)
        self.assertIn("with `EDID_1440=0` too, `%s`" % sprd_drm.REFRESH_TABLE1440_SHA256, plan)
        for name, pins in (("README.md", (release, table, sprd_drm.RELEASE_SHA256[False])), ("TODO.md", (table,)),
                           ("display_modes_plan.md", (release, table, sprd_drm.REFRESH_SHA256)),
                           ("refresh_matching_plan.md", (release, table))):
            for pin in pins:
                self.assertIn("`%s..." % pin[:8], text(name), name)
        for pin in (release, table, sprd_drm.RELEASE_SHA256[False]):
            self.assertIn(pin[:8] + "...", sprd_drm.__doc__)

    def test_unplug_from_lock_to_report(self):
        """pd_event off as a whole, in both modules: the threaded handler's mutex, then IEN, then
        glb->disable; the flag cleared, the same mutex let go, once; then, with the encoder off, extcon
        and DRM told. The stock code between the two pieces (0x8aa4 to 0x8adc: glb->disable and
        pm_runtime_idle) is not here: it is taken as the calls it makes, which leave only x19-x29."""
        names = {MUTEX_LOCK: "lock", dg.UNLOCK: "unlock", dg.EXTCON: "extcon", dg.HPD: "hotplug"}
        glb, base, drm = 0x40000, 0x30000, 0x50000
        ien = base + 0xd04
        for all_modes in (False, True):
            _, out = vp.patched(all_modes)
            for enc_on in (0, 1):
                for disable in (0xf00d0, 0):
                    mem = {dg.ENC: enc_on, dg.PD: 1, dg.DP + 2984: dg.DPTX, dg.DP + 2840: glb, glb + 16: disable,
                           dg.DPTX + 3432: base, ien: 0xffffffff, dg.DPTX + 0x1156: 1, dg.DPTX + 0x1161: 1,
                           dg.DPTX + 0xddc: 1, dg.DPTX + 1840: 0x60000, dg.DPTX + 48: drm, **dg.BL, **BL_LOCK}
                    regs = {"20": dg.DP}
                    pc, down = dg.run(self, out, 0x8a94, {0x8aa4, 0x8ac4}, regs, mem, names)
                    self.assertEqual((pc, regs["20"]), (0x8aa4 if disable else 0x8ac4, dg.DP))
                    pc, after = dg.run(self, out, 0x8adc, {0x8b1c}, {"20": dg.DP}, mem, names)
                    self.assertEqual(pc, 0x8b1c)
                    got = [t[:2] if t[0] in names.values() else t for t in down + after if t[0] != "ldr"]
                    want = [("lock", dg.DPTX), ("str", ien, 0x15 if enc_on else 0),
                            ("str", dg.PD, 0), ("unlock", dg.DPTX)]
                    if not enc_on:
                        want += [("str", dg.DPTX + 0x1156, 0), ("str", dg.DPTX + 0x1161, 0),
                                 ("str", dg.DPTX + 0xddc, 0), ("extcon", 0x60000), ("hotplug", drm)]
                    self.assertEqual(got, want, (all_modes, enc_on, disable))
