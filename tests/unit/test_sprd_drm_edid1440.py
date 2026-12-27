"""sprd_drm.py's EDID1440 switch (owner, 2026-12-01; display_modes_plan.md section 10): one 2560x1440
mode, the EDID's own 2560x1440 at 59 to 61 Hz when it lists one the 1440p bypass path can drive (at most
297 MHz, sync polarity flags only, even horizontal timings), else the table's 2560x1440 at 59.93 Hz as
before. On by default since build 44; EDID1440 = False or build.sh EDID_1440=0 gives the table's timing
(TABLE1440_SHA256). These tests cover which mode the monitor gets, not whether the Cube can show it: the
H27S17's 241.5 MHz mode was not stable on the owner's Cube (2026-12-16; TODO.md, "1440p timing").

The code runs here on test_sprd_drm_refresh.py's model of the connector, fed with every mode DRM lists for
the Dell AW3423DW's and the KTC H27S17's EDIDs (detailed timings with their real porches and sync flags).
"""
import hashlib
import os
import re
import struct
from unittest import mock

from tests import a64, util
from tests.unit import test_sprd_drm_refresh as rt
from tests.unit import test_vendor_patches as vp

sprd_drm = vp.sprd_drm
HOOK, NOT_IN_TABLE = 0x20364, 0x249dc          # GET_MODES's "add it", MODE_FILTER's last word
PICK, MARK = 0x20c60, 0x20b74
MARK_BIT = 0x20                                 # DRM_MODE_TYPE_USERDEF, the pick's mark
TYPE_ALL = 0x68                                 # DRM_MODE_TYPE_PREFERRED | USERDEF | DRIVER
CAVES = [(0x20c60, 0x20cb4), (0x20cb8, 0x20d1c), (0x20b74, 0x20bb4)]
RECORD_1440 = 0x22890                           # the table's fourth record
LINK, CLOCK_HIGH, Y420_RECHECK = 0x8db8, 0x8dd8, 0x1f2c0

# The Dell AW3423DW's EDID (out/dp-evidence/aw3423dw/edid.bin), its serial number and serial string
# zeroed and the base block's checksum made again.
DELL = bytes.fromhex(
    "00ffffffffffff0010ace3a1000000000c200103805123782af2b1b04d3db7250e505421080001010101010101010101"
    "010101010101e77c70a0d0a029503020350029623100001a000000ff0030303030303030303030303030000000fd0018"
    "781e963c010a202020202020000000fc0044656c6c2041573334323344570151020337f148101f04130312013f230907"
    "018301000068030c002000383c006ad85dc401788000000278e305c000e2006ae60605018d4b004ed470a0d0a0465030"
    "20350029623100001a9d6770a0d0a022503020350029623100001a565e00a0a0a029503020350029623100001a6fc200"
    "a0a0a055503020350029623100001a3c")
# CTA-861 VICs the Dell lists that test_sprd_drm_refresh.py's table lacks (720x576 at 50 Hz).
MORE_VICS = {17: (720, 576, 27000, 864, 625), 18: (720, 576, 27000, 864, 625)}
# Both monitors' 2560x1440 at 59.95 Hz CVT-RB, as DRM makes it from their detailed timing: clock,
# horizontal, vertical, flags (+hsync -vsync).
CVT_RB_1440 = [241500, 2560, 2608, 2640, 2720, 0, 1440, 1443, 1448, 1481, 0, 0x9]
TABLE_1440 = [297000, 2560, 2608, 2640, 3346, 0, 1440, 1443, 1448, 1481, 0, 0x9]

# What each new word is, as GNU objdump prints it (aarch64-linux-gnu-as of the code at its address,
# then aarch64-linux-android-objdump -d; "<symbol>" and "// comment" parts left out, b.cs is b.hs).
DISASSEMBLY = {
    0x20c60: ["adr x9, 0x22890", "cmp x21, x9", "b.ne 0x20d14", "cbz x20, 0x20d14", "cbz x23, 0x20d14",
              "ldr x12, [x23]", "cmp x12, x23", "b.eq 0x20d14", "ldr w13, [x12, #60]", "cmp w13, #0xa00",
              "b.ne 0x20d0c", "ldr w13, [x12, #80]", "cmp w13, #0x5a0", "b.ne 0x20d0c", "ldr w13, [x12, #100]",
              "lsr w13, w13, #4", "cbnz w13, 0x20d0c", "ldp w13, w14, [x12, #64]", "orr w13, w13, w14",
              "ldr w14, [x12, #72]", "b 0x20cb8"],
    0x20cb8: ["orr w13, w13, w14", "tbnz w13, #0, 0x20d0c", "ldr w13, [x12, #56]", "mov w15, #0x8828",
              "movk w15, #0x4, lsl #16", "cmp w13, w15", "b.hi 0x20d0c", "ldr w15, [x12, #92]",
              "mul w14, w14, w15", "mov w15, #0x3e8", "mul w13, w13, w15", "add w13, w13, w14, lsr #1",
              "udiv w13, w13, w14", "sub w15, w13, #0x3b", "cmp w15, #0x2", "b.hi 0x20d0c",
              "ldr w15, [x12, #52]", "orr w15, w15, #0x20", "str w15, [x12, #52]", "str w13, [x12, #180]",
              "b 0x203f0", "ldr x12, [x12]", "b 0x20c78", "ldr x0, [x19]", "b 0x20368"],
    0x20b74: ["ldr w13, [x19, #52]", "tbz w13, #5, 0x20bb0", "ldr w13, [x19, #60]", "cmp w13, #0xa00",
              "b.ne 0x20bb0", "ldr w13, [x19, #80]", "cmp w13, #0x5a0", "b.ne 0x20bb0", "mov w13, #0x8828",
              "movk w13, #0x4, lsl #16", "cmp w10, w13", "b.hi 0x20bb0", "mov w13, #0x60",
              "str w13, [x19, #52]", "b 0x8db8", "b 0x8dd8"],
}


def patched(**kw):
    return rt.patched(**kw)


def detailed(edid):
    """[timing] of EDID's detailed timings, the base block's and then the CTA block's, as DRM lists
    them first (drm_add_edid_modes: add_detailed_modes): the twelve words of drm_display_mode +56..+103."""
    out = []
    cta = edid[128:256]
    for d in [edid[o:o + 18] for o in (54, 72, 90, 108)] + \
            [cta[o:o + 18] for o in range(cta[2], 128 - 18, 18)]:
        clock = struct.unpack_from("<H", d)[0] * 10
        if not clock:
            continue
        ha, hb = d[2] | (d[4] & 0xf0) << 4, d[3] | (d[4] & 0x0f) << 8
        va, vb = d[5] | (d[7] & 0xf0) << 4, d[6] | (d[7] & 0x0f) << 8
        hso, hsw = d[8] | (d[11] & 0xc0) << 2, d[9] | (d[11] & 0x30) << 4
        vso, vsw = d[10] >> 4 | (d[11] & 0x0c) << 2, d[10] & 0x0f | (d[11] & 0x03) << 4
        assert d[17] & 0x98 == 0x18                    # progressive, digital separate sync
        flags = (0x1 if d[17] & 2 else 0x2) | (0x4 if d[17] & 4 else 0x8)
        out.append([clock, ha, ha + hso, ha + hso + hsw, ha + hb, 0, va, va + vso, va + vso + vsw, va + vb,
                    0, flags])
    return out


def listed(edid):
    """Every mode DRM lists for EDID before GET_MODES: its detailed timings with their real timings,
    then the standard timings' and CTA VICs' (test_sprd_drm_refresh.edid_modes, with its porches)."""
    dtds = detailed(edid)
    with mock.patch.dict(rt.VICS, MORE_VICS):
        rest = rt.edid_modes(edid)
    for t in dtds:
        rest.remove((t[1], t[6], t[0], t[4], t[9]))
    return dtds + [[c, hd, hd + 8, hd + 16, ht, 0, vd, vd + 1, vd + 2, vt, 0, 0x5] for hd, vd, c, ht, vt in rest]


def get_modes(out, modes, y420=True, bit=MARK_BIT):
    """GET_MODES of OUT from its hook on a connector whose EDID gave MODES (full timings; None: no EDID).
    The first mode is the EDID's preferred one, as DRM marks the first detailed timing of all three
    monitors here (the H27S17's is its 2560x1440). Gives the records it added (hdisplay, vdisplay,
    vrefresh), the EDID's modes it marked (their timing and vrefresh), and the machine."""
    m = rt.Machine(out, y420)
    before = []
    for timing in modes or []:
        a = m.new_mode()
        for off, value in zip(range(56, 104, 4), timing):
            m.store(a + off, 4, value)
        m.store(a + 52, 4, 0x40 if before else 0x48)   # DRM_MODE_TYPE_DRIVER, the first PREFERRED too
        m.add_tail(a)
        before.append(a)
    hook = 0x8c7c if modes is not None else 0x8ca0
    saved = {"x%d" % r: 0x1000 + r for r in range(21, 26)}
    regs = {"x0": len(before), "x19": rt.CONN, "x20": 0xedd0000 if modes is not None else 0x77, "sp": rt.SP,
            "x30": 0x8c18, **saved}
    pc, regs = m.run(vp.branch_target(hook, rt.word(out, hook)), regs, {0x8c80})
    assert {r: regs[r] for r in saved} == saved and regs["sp"] == rt.SP
    added = m.listed()[len(before):]
    assert regs["x19"] & 0xffffffff == len(before) + len(added)
    for a in before:                                   # only the mark bit of the type and vrefresh change
        assert m.load(a + 52, 4) & ~bit == (0x48 if a == before[0] else 0x40)
    marked = [(m.timing(a), m.load(a + 180, 4)) for a in before if m.load(a + 52, 4) & bit]
    return [(m.load(a + 60, 4), m.load(a + 80, 4), m.load(a + 180, 4)) for a in added], marked, m


def mode_valid(out, m, a):
    """MODE_FILTER of OUT on the mode at A (mode_valid after its clock cap): where it goes (the link and
    width checks, Y420's recheck before them, or MODE_CLOCK_HIGH), and the mode's type and vrefresh."""
    clock = m.load(a + 56, 4)
    pc, regs = m.run(0x2497c, {"x19": a, "x20": rt.CONN, "x10": clock}, {LINK, CLOCK_HIGH, Y420_RECHECK})
    assert regs["x10"] == clock
    return pc, m.load(a + 52, 4), m.load(a + 180, 4)


def core_prunes(type_):
    """drm_mode_validate_basic (kernel 5.4, reached from drm_helper_probe_single_connector_modes through
    drm_mode_validate_driver before the driver's mode_valid): MODE_BAD for a type with a bit outside
    DRM_MODE_TYPE_ALL, so the mode is pruned and mode_valid never sees it."""
    return bool(type_ & ~TYPE_ALL)


def kept(out, modes, y420=True, bit=MARK_BIT, core=True):
    """The probe as DRM runs it: GET_MODES, the core's basic check (core=False leaves it out, as the
    model did before 2026-12-08), then mode_valid's filter on every mode left on the list (equal modes
    are merged before it, which keeps the type's mark either way). Gives the modes MODE_FILTER keeps:
    (hdisplay, vdisplay, clock, htotal, type, vrefresh)."""
    _, _, m = get_modes(out, modes, y420, bit)
    seen, got = [], []
    for a in m.listed():
        t = m.timing(a)
        if t in seen:
            continue
        seen.append(t)
        if core and core_prunes(m.load(a + 52, 4)):
            continue
        pc, type_, hz = mode_valid(out, m, a)
        if pc != CLOCK_HIGH:
            got.append((t[1], t[6], t[0], t[4], type_, hz))
    return got


class Edid1440(util.TestCase):
    def setUp(self):
        super().setUp()
        # Fix G (DP_GONE, build 53) is pinned off: these are its pins before it (PREGONE_SHA256);
        # test_sprd_drm_dpgone.py and test_sprd_drm_shipped.py have the release's.
        pre = sprd_drm.PREGONE_SHA256
        pin = mock.patch.multiple(sprd_drm, DP_GONE=False, RELEASE_SHA256=pre["release"],
                                  TABLE1440_SHA256=pre["table1440"], REFRESH_SHA256=pre["refresh"],
                                  REFRESH_TABLE1440_SHA256=pre["refresh_table1440"])
        pin.start()
        self.addCleanup(pin.stop)
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        for k in ("THIMSY_DP_REFRESH", "THIMSY_DP_EDID1440"):
            os.environ.pop(k, None)

    def test_default_and_switch(self):
        """On by default, with all_modes and WIDE only; off is build 43's patch. It adds three caves and
        changes two words (GET_MODES's "add it", MODE_FILTER's "not in the table"), with REFRESH too."""
        self.assertTrue(sprd_drm.EDID1440)
        self.assertEqual(sprd_drm.patches(True), sprd_drm.patches(True, edid1440=True))
        self.assertEqual(sprd_drm.patches(False, edid1440=True), sprd_drm.patches(False))
        self.assertEqual(sprd_drm.patches(True, wide=False, edid1440=True), sprd_drm.patches(True, wide=False, edid1440=False))
        for refresh in (False, True):
            on = dict((a, n) for a, _, n in sprd_drm.patches(True, refresh=refresh))
            off = dict((a, n) for a, _, n in sprd_drm.patches(True, refresh=refresh, edid1440=False))
            self.assertEqual(sorted(set(on) - set(off)), [0x20b74, 0x20c60, 0x20cb8])
            self.assertEqual(set(off) - set(on), set())
            changed = sorted(a + 4 * i for a in off for i, w in enumerate(off[a]) if on[a][i] != w)
            self.assertEqual(changed, [HOOK, NOT_IN_TABLE])
        self.assertEqual(sprd_drm.EDID1440_PATCHES, sprd_drm.EDID1440_PICK + [sprd_drm.EDID1440_MARK])
        self.assertEqual(sum(len(n) for _, _, n in sprd_drm.EDID1440_PATCHES) + len(sprd_drm.EDID1440_WORDS), 64)

    def test_disassembly(self):
        """Every new word as objdump prints it, each branch inside the caves or to the code it names;
        the two swapped words; the original words they replace."""
        for addr, _, new in sprd_drm.EDID1440_PATCHES:
            self.assertEqual([a64.disassemble(addr + 4 * i, w) for i, w in enumerate(new)], DISASSEMBLY[addr])
        self.assertEqual([(a, len(o), len(n)) for a, o, n in sprd_drm.EDID1440_PATCHES],
                         [(0x20c60, 21, 21), (0x20cb8, 25, 25), (0x20b74, 16, 16)])
        for site, index, without, with_ in sprd_drm.EDID1440_WORDS:
            a = site + 4 * index
            self.assertEqual(a64.disassemble(a, with_), {HOOK: "b 0x20c60", NOT_IN_TABLE: "b 0x20b74"}[a])
            self.assertEqual(a64.disassemble(a, without), {HOOK: "ldr x0, [x19]", NOT_IN_TABLE: "b 0x8dd8"}[a])
        # The words they replace are GET_MODES's and MODE_FILTER's own, and no other swap touches them.
        self.assertEqual(sprd_drm.GET_MODES[2][44], 0xf9400260)
        self.assertEqual(sprd_drm.MODE_FILTER[2][24], 0x17ff90ff)
        others = (sprd_drm.ALL_MODES_WORDS + sprd_drm.NREC_WORDS + sprd_drm.UHD_WORDS + sprd_drm.Y420_WORDS
                  + sprd_drm.Y420_GUARD_WORDS + sprd_drm.REFRESH_WORDS + sprd_drm.IRQ_LOCK_WORDS)
        self.assertFalse({(s, i) for s, i, _, _ in others} & {(s, i) for s, i, _, _ in sprd_drm.EDID1440_WORDS})
        # Every branch target is in a cave, or GET_MODES's next record (0x203f0) or add (0x20368), or
        # mode_valid's link check (0x8db8) or MODE_CLOCK_HIGH (0x8dd8).
        allowed = {0x203f0, 0x20368, LINK, CLOCK_HIGH}
        for addr, _, new in sprd_drm.EDID1440_PATCHES:
            for i, w in enumerate(new):
                t = vp.branch_target(addr + 4 * i, w)
                if t is not None:
                    self.assertTrue(t in allowed or any(a <= t < b for a, b in CAVES), hex(addr + 4 * i))
        # adr x9 is the 2560x1440 record, and that record is the table's 2560x1440.
        self.assertEqual(sprd_drm.MODE_TABLE[0] + 3 * 80, RECORD_1440)
        rec = sprd_drm.MODE_TABLE[2][60:80]
        self.assertEqual(struct.pack("<4I", *rec[:4]).rstrip(b"\0"), b"2560x1440")
        self.assertEqual(rec[4:16], TABLE_1440)

    def test_real_edids(self):
        """The Dell and the H27S17 both list 2560x1440 at 59.95 Hz (241.5 MHz CVT-RB, first among their
        2560x1440 modes), and both now keep it instead of the table's 297 MHz timing: exactly one
        2560x1440, type 0x60, vrefresh 60. The Hisense TV lists no 2560x1440 and keeps none; with no
        EDID, 720p60 and 1080p60. With EDID1440 off: the table's timing, as build 43."""
        on, off = patched(), patched(edid1440=False)
        dell, h27, tv = listed(DELL), listed(rt.H27S17), listed(rt.HISENSE)
        self.assertEqual([t for t in dell if t[1] == 2560 and t[0] <= 297000], [CVT_RB_1440])
        self.assertEqual([t for t in h27 if t[1] == 2560 and t[0] <= 297000], [CVT_RB_1440])
        self.assertEqual(rt.rate(241500, 2720, 1481), 60)
        added, marked, _ = get_modes(on, dell)
        self.assertEqual(added, [(1280, 720, 60), (1920, 1080, 60), (1920, 1080, 120)])
        self.assertEqual(marked, [(CVT_RB_1440, 60)])
        added, marked, m = get_modes(on, h27)
        self.assertEqual(added, [(1280, 720, 60), (1920, 1080, 60), (1920, 1080, 120), (3840, 2160, 30),
                                 (3840, 2160, 60)])
        self.assertEqual(marked, [(CVT_RB_1440, 60)])
        # The H27S17's is its preferred mode: marked as well, and only 1080p60 is preferred in the end
        # (kept, below: type 0x60).
        self.assertEqual((h27[0], m.load(m.listed()[0] + 52, 4)), (CVT_RB_1440, 0x68))
        for edid in (dell, h27, tv, None):
            base, _, _ = get_modes(off, edid)
            got, marked, _ = get_modes(on, edid)
            self.assertEqual(got, [r for r in base if r[:2] != (2560, 1440)])
            if edid is tv or edid is None:
                self.assertEqual((got, marked), (base, []))
        # The whole probe: what mode_valid's filter keeps of the list.
        for edid in (dell, h27):
            self.assertEqual([k for k in kept(on, edid) if k[:2] == (2560, 1440)],
                             [(2560, 1440, 241500, 2720, 0x60, 60)])
            self.assertEqual([k for k in kept(off, edid) if k[:2] == (2560, 1440)],
                             [(2560, 1440, 297000, 3346, 0x60, 60)])
            # Everything else is kept as before.
            self.assertEqual([k for k in kept(on, edid) if k[:2] != (2560, 1440)],
                             [k for k in kept(off, edid) if k[:2] != (2560, 1440)])
        self.assertEqual(sorted({k[:2] for k in kept(on, dell)}), [(1280, 720), (1920, 1080), (2560, 1440)])
        self.assertEqual([k for k in kept(on, tv) if k[0] == 2560], [])
        # 3440x1440 never: above 297 MHz at 59.97 Hz, and not a table mode.
        self.assertFalse([k for k in kept(on, dell) if k[0] == 3440])

    def test_bounds(self):
        """The pick on short lists (a 1080p60 mode first, as on a real list): 2560x1440 exactly, 59 to
        61 Hz rounded, at most 297 MHz, sync flags only, even horizontal values; else the table's
        record as before (when its gate opens: 2560x1440 at 59 Hz or more). Always one 2560x1440."""
        on = patched()
        fhd = [148500, 1920, 2008, 2052, 2200, 0, 1080, 1084, 1089, 1125, 0, 0x5]

        def with_(**kw):
            t = list(CVT_RB_1440)
            for k, v in kw.items():
                t[["clock", "hd", "hss", "hse", "ht", "hskew", "vd", "vss", "vse", "vt", "vscan",
                   "flags"].index(k)] = v
            return t
        cases = [                                      # (mode, picked, table's record added)
            (CVT_RB_1440, True, False),
            (TABLE_1440, True, False),                 # the table's own timing, listed: picked, then the table's
            (with_(clock=297000, ht=3346), True, False),
            (with_(clock=297002, ht=3346), False, True),   # above 297 MHz: the record
            (with_(clock=312250, ht=3504, vt=1493), False, True),  # CVT 1440p60, 312.25 MHz
            (with_(clock=200000), False, False),       # 49.65 Hz: no pick, and the gate (59 Hz) stays shut
            (with_(clock=236000), True, False),        # 58.58 Hz rounds to 59
            (with_(clock=235500), False, False),       # 58.46 Hz rounds to 58
            (with_(clock=247600), True, False),        # 61.47 Hz rounds to 61
            (with_(clock=248000), False, True),        # 61.57 Hz rounds to 62: the record
            (with_(flags=0x5), True, False),           # +hsync +vsync
            (with_(flags=0x19), False, True),          # interlaced
            (with_(flags=0x29), False, True),          # double scan
            (with_(ht=2721), False, True),             # odd htotal
            (with_(hss=2609), False, True),            # odd hsync start
            (with_(hse=2641), False, True),            # odd hsync end
            (with_(vt=1482), True, False),             # an odd vertical value is fine
            (with_(hd=2560, vd=1600, vss=1603, vse=1609, vt=1646), False, False),  # 2560x1600
            (with_(hd=3440, hss=3488, hse=3520, ht=3600, clock=319750), False, False),
        ]
        for mode, picked, record in cases:
            with self.subTest(mode=mode):
                added, marked, _ = get_modes(on, [fhd, mode])
                self.assertEqual(bool(marked), picked)
                self.assertEqual((2560, 1440, 60) in added, record)
                k = [x for x in kept(on, [fhd, mode]) if x[:2] == (2560, 1440)]
                self.assertEqual(len(k), 1 if picked or record else 0)
        # Two that qualify: the first on the list only; the second is dropped by mode_valid.
        second = with_(clock=240000, ht=2702)
        _, marked, _ = get_modes(on, [fhd, CVT_RB_1440, second])
        self.assertEqual([t for t, _ in marked], [CVT_RB_1440])
        self.assertEqual([x[2] for x in kept(on, [fhd, second, CVT_RB_1440]) if x[0] == 2560], [240000])
        # A 2560x1440 at 120 Hz first (as the Dell's list has after its 59.95 Hz) is skipped, not taken.
        hz120 = [497750, 2560, 2608, 2640, 2720, 0, 1440, 1443, 1448, 1525, 0, 0x9]
        _, marked, _ = get_modes(on, [fhd, hz120, CVT_RB_1440])
        self.assertEqual([t for t, _ in marked], [CVT_RB_1440])
        # Without a sink 4:2:0 capability the same (the pick is before 4K60's step).
        _, marked, _ = get_modes(on, [fhd, CVT_RB_1440], y420=False)
        self.assertEqual([t for t, _ in marked], [CVT_RB_1440])

    def legacy(self):
        """The module with EDID1440's first version: the pick and the mark on type bit 0
        (DRM_MODE_TYPE_BUILTIN, words 0x320001ef and 0x360001cd), which shipped as the module
        807b35cb... and which the core's basic check prunes."""
        out = bytearray(patched())
        for addr, index, old in ((0x20cb8, 17, 0x320001ef), (0x20b74, 1, 0x360001cd)):
            struct.pack_into("<I", out, sprd_drm.TEXT_OFFSET + addr + 4 * index, old)
        return bytes(out)

    def test_marker_words(self):
        """The mark is USERDEF (0x20), a bit of DRM_MODE_TYPE_ALL, in both the pick and the mark check,
        and the words are the ones an independent encoder gives (orr of one bit, tbz of one bit)."""
        orr = 0x32000000 | ((32 - 5) % 32) << 16 | 15 << 5 | 15
        tbz = 0x36000000 | (5 << 19) | (((0x20bb0 - 0x20b78) >> 2) << 5) | 13
        self.assertEqual((orr, tbz), (0x321b01ef, 0x362801cd))
        self.assertEqual(sprd_drm.EDID1440_PICK[1][2][17], orr)
        self.assertEqual(sprd_drm.EDID1440_MARK[2][1], tbz)
        self.assertTrue(MARK_BIT & TYPE_ALL == MARK_BIT)
        self.assertEqual(a64.disassemble(0x20cd0, orr), "orr w15, w15, #0x20")
        self.assertEqual(a64.disassemble(0x20b78, tbz), "tbz w13, #5, 0x20bb0")
        # No word of the new code or the swaps sets or tests the bit 0 of a type.
        self.assertNotIn(0x320001ef, [w for _, _, n in sprd_drm.EDID1440_PATCHES for w in n])
        self.assertNotIn(0x360001cd, [w for _, _, n in sprd_drm.EDID1440_PATCHES for w in n])

    def test_core_check_regression(self):
        """The bug of 2026-12-08: with the mark on type bit 0 the core's drm_mode_validate_basic prunes
        the picked mode, so the Dell and the H27S17 had no 2560x1440 at all (dmesg: mode_valid only for
        1080p and 720p). Without the core step in the model the old words looked fine; with it they fail,
        and the fixed words keep exactly one 2560x1440."""
        old, new = self.legacy(), patched()
        self.assertNotEqual(old, new)
        self.assertTrue(core_prunes(0x41))
        self.assertFalse(core_prunes(0x60))
        self.assertFalse(core_prunes(0x68))
        for edid in (listed(DELL), listed(rt.H27S17)):
            only = lambda k: [x for x in k if x[:2] == (2560, 1440)]   # noqa: E731
            self.assertEqual(only(kept(old, edid, bit=1, core=False)), [(2560, 1440, 241500, 2720, 0x60, 60)])
            self.assertEqual(only(kept(old, edid, bit=1)), [])
            self.assertEqual(only(kept(new, edid)), [(2560, 1440, 241500, 2720, 0x60, 60)])
            # the 1080p and 720p modes are untouched either way
            self.assertEqual([k for k in kept(old, edid, bit=1) if k[:2] != (2560, 1440)],
                             [k for k in kept(new, edid) if k[:2] != (2560, 1440)])

    def test_dell_shape(self):
        """The Dell's EDID: two 2560x1440 detailed timings in the CTA block (241.5 MHz 59.95 Hz and
        497.75 MHz 120 Hz) and three 3440x1440. Through the pick, the mark and the core's check the
        probe keeps the 241.5 MHz mode only, and no 3440x1440, and nothing above 297 MHz."""
        dtds = detailed(DELL)
        self.assertEqual([t[0] for t in dtds if t[1] == 2560 and t[6] == 1440], [241500, 497750])
        self.assertEqual(len([t for t in dtds if t[1] == 3440]), 3)
        on = patched()
        _, marked, _ = get_modes(on, listed(DELL))
        self.assertEqual(marked, [(CVT_RB_1440, 60)])
        got = kept(on, listed(DELL))
        self.assertEqual([k for k in got if k[:2] == (2560, 1440)], [(2560, 1440, 241500, 2720, 0x60, 60)])
        self.assertFalse([k for k in got if k[0] == 3440])
        self.assertFalse([k for k in got if k[2] > 299008 and k[0] != 3840])
        # the H27S17 (no 3440x1440 in its list) is the same for the 1440p
        self.assertEqual([k for k in kept(on, listed(rt.H27S17)) if k[:2] == (2560, 1440)],
                         [(2560, 1440, 241500, 2720, 0x60, 60)])

    def test_inferred_mode(self):
        """A mode from the EDID's range descriptor with USERDEF (type 0x60 on the list, as the caveat in
        sprd_drm.py says) passes the core and the mark when it is a 2560x1440 at 297 MHz or less; the
        pick still marks the first 2560x1440 it finds, and a 3440x1440 or 297+ MHz one is still dropped."""
        on = patched()
        fhd = [148500, 1920, 2008, 2052, 2200, 0, 1080, 1084, 1089, 1125, 0, 0x5]
        for timing, want in ((CVT_RB_1440, LINK), ([297000] + CVT_RB_1440[1:], LINK),
                             ([312250] + CVT_RB_1440[1:], CLOCK_HIGH),
                             ([319750, 3440, 3488, 3520, 3600, 0, 1440, 1443, 1448, 1481, 0, 0x9], CLOCK_HIGH)):
            m = rt.Machine(on)
            a = m.new_mode()
            for off, value in zip(range(56, 104, 4), timing):
                m.store(a + off, 4, value)
            m.store(a + 52, 4, 0x60)
            m.store(a + 180, 4, 60)
            self.assertFalse(core_prunes(0x60))
            self.assertEqual(mode_valid(on, m, a)[0], want)
        # The pick still marks the first 2560x1440 on the list.
        _, marked, _ = get_modes(on, [fhd, CVT_RB_1440])
        self.assertEqual([t for t, _ in marked], [CVT_RB_1440])

    def test_table_fallback(self):
        """An EDID with no 2560x1440 listing within reach: the table's 297 MHz record (type 0x60,
        inside the core's TYPE_ALL) is added and kept when its gate opens, exactly one; with none
        listed at all, none."""
        on = patched()
        fhd = [148500, 1920, 2008, 2052, 2200, 0, 1080, 1084, 1089, 1125, 0, 0x5]
        cvt = [312250, 2560, 2752, 3024, 3504, 0, 1440, 1443, 1448, 1493, 0, 0x6]   # CVT 59.96 Hz, 312 MHz
        got = [k for k in kept(on, [fhd, cvt]) if k[:2] == (2560, 1440)]
        self.assertEqual(got, [(2560, 1440, 297000, 3346, 0x60, 60)])
        self.assertEqual([k for k in kept(on, listed(rt.HISENSE)) if k[0] == 2560], [])
        self.assertEqual([k for k in kept(on, None) if k[0] == 2560], [])
        # the table's own timing with the marker off (EDID1440 = False) is the same record
        off = patched(edid1440=False)
        self.assertEqual([k for k in kept(off, [fhd, cvt]) if k[:2] == (2560, 1440)], got)

    def test_mode_valid(self):
        """MODE_FILTER's new end: a mode with bit 5 (USERDEF) of its type, 2560x1440 and at most 297 MHz
        goes on to the link and width checks with type 0x60 (never preferred); without that bit, or
        another size, or above 297 MHz, MODE_CLOCK_HIGH as before. Table modes are matched first."""
        on = patched()
        cases = [                                      # (timing, type in, where, type out)
            (CVT_RB_1440, 0x60, LINK, 0x60),
            (CVT_RB_1440, 0x68, LINK, 0x60),           # preferred too: no longer
            (CVT_RB_1440, 0x40, CLOCK_HIGH, 0x40),
            (CVT_RB_1440, 0x41, CLOCK_HIGH, 0x41),     # the old bit 0 is no mark
            (CVT_RB_1440[:1] + [2562] + CVT_RB_1440[2:], 0x60, CLOCK_HIGH, 0x60),
            (CVT_RB_1440[:6] + [1442] + CVT_RB_1440[7:], 0x60, CLOCK_HIGH, 0x60),
            ([297001] + CVT_RB_1440[1:], 0x60, CLOCK_HIGH, 0x60),
            ([297000] + CVT_RB_1440[1:], 0x60, LINK, 0x60),
            ([319750, 3440, 3488, 3520, 3600, 0, 1440, 1443, 1448, 1481, 0, 0x9], 0x60, CLOCK_HIGH, 0x60),
            ([297000, 3840, 4016, 4104, 4500, 0, 2160, 2168, 2178, 2250, 0, 0x5], 0x60, CLOCK_HIGH, 0x60),
            ([497750] + CVT_RB_1440[1:], 0x60, CLOCK_HIGH, 0x60),
            (TABLE_1440, 0x60, Y420_RECHECK, 0x60),    # the table's record matches first
            (TABLE_1440, 0x40, Y420_RECHECK, 0x60),
        ]
        # A mode DRM infers from the EDID's range descriptor can carry USERDEF too (dp_dock_findings.md
        # M-03); a 2560x1440 of it at 297 MHz or less is let through like the pick's, the caveat the
        # code comment names. Its type was 0x60 already; the mark changes nothing.
        for timing, type_in, where, type_out in cases:
            with self.subTest(timing=timing, type_in=type_in):
                m = rt.Machine(on)
                a = m.new_mode()
                for off, value in zip(range(56, 104, 4), timing):
                    m.store(a + off, 4, value)
                m.store(a + 52, 4, type_in)
                m.store(a + 180, 4, 60)
                pc, type_, hz = mode_valid(on, m, a)
                self.assertEqual((pc, type_, hz), (where, type_out, 60))
        # With EDID1440 off the marked mode is dropped, as every mode outside the table.
        off = patched(edid1440=False)
        m = rt.Machine(off)
        a = m.new_mode()
        for o, value in zip(range(56, 104, 4), CVT_RB_1440):
            m.store(a + o, 4, value)
        m.store(a + 52, 4, 0x60)
        self.assertEqual(mode_valid(off, m, a)[0], CLOCK_HIGH)

    def test_release_and_build_switch(self):
        """patch_release takes edid1440 from THIMSY_DP_EDID1440, else from EDID1440, and pins the result:
        RELEASE_SHA256 on, TABLE1440_SHA256 off (REFRESH_SHA256 and REFRESH_TABLE1440_SHA256 with
        refresh); recovery's (all_modes off) is the plain module either way. build.sh sets it from
        EDID_1440 (unset: EDID1440 decides; 0; 1; SYSTEM_IMG only) and build_144.sh passes it to Docker."""
        text = util.slurp(util.SCRIPTS + "/build.sh", text=True)
        self.assertIn('EDID_1440="${EDID_1440:-}"\n', text)
        self.assertIn('  "") unset THIMSY_DP_EDID1440 ;;\n'
                      '  0) export THIMSY_DP_EDID1440=0 ;;\n'
                      '  1)\n'
                      '    [[ -n "${SYSTEM_IMG:-}" ]] || { echo "EDID_1440=1 needs SYSTEM_IMG" >&2; exit 1; }\n'
                      '    export THIMSY_DP_EDID1440=1\n'
                      '    ;;\n'
                      '  *) echo "EDID_1440 must be 0 or 1" >&2; exit 1 ;;\n', text)
        self.assertLess(text.index("export THIMSY_DP_ALL_MODES=0"), text.index('EDID_1440="${EDID_1440:-}"'))
        self.assertLess(text.index('EDID_1440="${EDID_1440:-}"'), text.index("\nsudo -v\n"))
        b144 = util.slurp(util.SCRIPTS + "/build_144.sh", text=True)
        self.assertRegex(b144, r"\n  for v in [A-Z_0-9 ]*\bEDID_1440\b[A-Z_0-9 ]*; do\n")
        ko, sha = rt.fake_module()
        with mock.patch.object(sprd_drm, "MODULE_SHA256", sha):
            def h(**kw):
                return hashlib.sha256(sprd_drm.patch_module(ko, **kw)).hexdigest()
            pins = {"RELEASE_SHA256": {True: h(all_modes=True), False: h(all_modes=False)},
                    "TABLE1440_SHA256": h(all_modes=True, edid1440=False),
                    "REFRESH_SHA256": h(all_modes=True, refresh=True),
                    "REFRESH_TABLE1440_SHA256": h(all_modes=True, refresh=True, edid1440=False)}
            self.assertEqual(len({pins["RELEASE_SHA256"][True], pins["TABLE1440_SHA256"], pins["REFRESH_SHA256"],
                                  pins["REFRESH_TABLE1440_SHA256"]}), 4)
            with mock.patch.multiple(sprd_drm, **pins):
                def got(all_modes, **kw):
                    return hashlib.sha256(sprd_drm.patch_release(ko, all_modes, **kw)).hexdigest()
                for env, want in (("", pins["RELEASE_SHA256"][True]), ("1", pins["RELEASE_SHA256"][True]),
                                  ("0", pins["TABLE1440_SHA256"])):
                    with mock.patch.dict(os.environ, {"THIMSY_DP_EDID1440": env}):
                        self.assertEqual(got(True), want)
                        self.assertEqual(got(False), pins["RELEASE_SHA256"][False])
                with mock.patch.dict(os.environ, {"THIMSY_DP_EDID1440": "0", "THIMSY_DP_REFRESH": "1"}):
                    self.assertEqual(got(True), pins["REFRESH_TABLE1440_SHA256"])
                with mock.patch.dict(os.environ, {"THIMSY_DP_REFRESH": "1"}):
                    self.assertEqual(got(True), pins["REFRESH_SHA256"])
                self.assertEqual(got(True, edid1440=False), pins["TABLE1440_SHA256"])
                with mock.patch.object(sprd_drm, "EDID1440", False):
                    self.assertEqual(got(True), pins["TABLE1440_SHA256"])
                # Without fix F: the table's module has its old pin (RELEASE_NOLOCK_SHA256); EDID1440 has none.
                nolock = {True: h(all_modes=True, irq_lock=False, edid1440=False),
                          False: h(all_modes=False, irq_lock=False)}
                with mock.patch.object(sprd_drm, "IRQ_LOCK", False), \
                        mock.patch.object(sprd_drm, "RELEASE_NOLOCK_SHA256", nolock):
                    self.assertEqual(got(True, edid1440=False), nolock[True])
                    with self.assertRaises(SystemExit) as e:
                        got(True)
                    self.assertIn("build with EDID_1440=0", str(e.exception.code))

    def test_build_name_and_log(self):
        """EDID1440 is build 44's default (owner, 2026-12-01; edid1440-3), so build.sh never names a
        build after it: no "_EDID1440" in the .pac's name and version, no "EDID1440" after the release
        name, with EDID_1440 unset, 1 or 0. Both switches are read before the build names the module it
        must write, and that name is release_choice's, the pin patch_release holds the module to."""
        text = util.slurp(util.SCRIPTS + "/build.sh", text=True)
        self.assertTrue(sprd_drm.EDID1440)
        edid = text.index('EDID_1440="${EDID_1440:-}"')
        refresh = text.index('REFRESH_MODES="${REFRESH_MODES:-}"')
        self.assertNotIn('VARIANT+="_EDID1440"', text)
        self.assertNotIn("}EDID1440", text)
        self.assertNotIn('"$EDID_1440"; then', text)
        self.assertNotIn("EDID", "".join(re.findall(r'VARIANT\+="[^"]*"', text)))
        log = text.index("print(sprd_drm.release_choice(True)[3][:8])")
        self.assertLess(max(edid, refresh), text.index('  VARIANT+="_REFRESH"'))
        self.assertLess(text.index('  VARIANT+="_REFRESH"'), log)
        self.assertLess(log, text.index('pac="$OUT/RG_Cube_Thimsy_OS_v$VERSION$VARIANT.pac"'))
        self.assertNotIn("REFRESH_SHA256[:8]", text)
        env = {k: v for k, v in os.environ.items() if k not in ("THIMSY_DP_REFRESH", "THIMSY_DP_EDID1440")}
        for refresh_env, edid_env, want in (("", "", sprd_drm.RELEASE_SHA256[True]),
                                            ("", "0", sprd_drm.TABLE1440_SHA256),
                                            ("1", "", sprd_drm.REFRESH_SHA256),
                                            ("1", "0", sprd_drm.REFRESH_TABLE1440_SHA256)):
            with mock.patch.dict(os.environ, {**env, "THIMSY_DP_REFRESH": refresh_env,
                                              "THIMSY_DP_EDID1440": edid_env}, clear=True):
                self.assertEqual(sprd_drm.release_choice(True)[3], want)
                self.assertEqual(sprd_drm.release_choice(False)[3], sprd_drm.RELEASE_SHA256[False])

    def test_real_module(self):
        """In the real module: the pins; the original words; no relocation or alternative (each over its
        own length) on a patched word; the caves in dpu_flip.1514 and dpu_dpi_init.1513, each reached
        only through its CFI slot, which only dpu_lite_r2p0_core_ops (sharkl5's) uses; nothing outside
        those functions branches or points into the caves."""
        util.vendor_file(self, rt.STOCK)
        ko = util.slurp(rt.STOCK)
        self.assertEqual(hashlib.sha256(ko).hexdigest(), sprd_drm.MODULE_SHA256)
        h = lambda **kw: hashlib.sha256(sprd_drm.patch_module(ko, **kw)).hexdigest()   # noqa: E731
        self.assertEqual(h(all_modes=True), sprd_drm.RELEASE_SHA256[True])
        self.assertEqual(sprd_drm.RELEASE_SHA256[True], "a26a8f8229cbcd793eb754946ab34176a5a35e5c7dd874c4d28384ea67e62d9e")
        self.assertEqual(h(all_modes=True, edid1440=False), sprd_drm.TABLE1440_SHA256)
        self.assertEqual(sprd_drm.TABLE1440_SHA256, "47ad1bd2a3b43483278be1da1edb7075824f5470976b734b797eb51494efc20e")
        self.assertEqual(h(all_modes=True, refresh=True), sprd_drm.REFRESH_SHA256)
        self.assertEqual(h(all_modes=True, refresh=True, edid1440=False), sprd_drm.REFRESH_TABLE1440_SHA256)
        self.assertEqual(sprd_drm.REFRESH_TABLE1440_SHA256, "f9a237f27c6371f3d37b22282a9938f6224fa564586b2732e9b92f19639c00b0")
        self.assertEqual(h(all_modes=False), sprd_drm.RELEASE_SHA256[False])
        self.assertEqual(hashlib.sha256(sprd_drm.patch_release(ko, True)).hexdigest(), sprd_drm.RELEASE_SHA256[True])
        with mock.patch.dict(os.environ, {"THIMSY_DP_EDID1440": "0"}):
            self.assertEqual(hashlib.sha256(sprd_drm.patch_release(ko, True)).hexdigest(), sprd_drm.TABLE1440_SHA256)
        out = sprd_drm.patch_module(ko, True)
        for addr, old, new in sprd_drm.EDID1440_PATCHES:
            self.assertEqual(list(struct.unpack_from("<%dI" % len(old), ko, sprd_drm.TEXT_OFFSET + addr)), old)
            self.assertEqual(list(struct.unpack_from("<%dI" % len(new), out, sprd_drm.TEXT_OFFSET + addr)), new)
        self.assertEqual(rt.word(out, HOOK), 0x1400023f)
        self.assertEqual(rt.word(out, NOT_IN_TABLE), 0x17fff066)
        # The ELF: sections, symbols, relocations (as test_sprd_drm_refresh.py's test_real_module).
        shoff, = struct.unpack_from("<Q", ko, 0x28)
        shnum, shstrndx = struct.unpack_from("<HH", ko, 0x3c)
        raw = [struct.unpack_from("<IIQQQQIIQQ", ko, shoff + 64 * i) for i in range(shnum)]

        def cstr(off):
            return ko[off:ko.index(b"\0", off)].decode()
        secs = [(cstr(raw[shstrndx][4] + s[0]), s[1], s[4], s[5], s[6], s[7]) for s in raw]
        idx = {s[0]: i for i, s in enumerate(secs)}
        text, rodata, alt = idx[".text"], idx[".rodata"], idx[".altinstructions"]
        symtab = [s for s in secs if s[1] == 2][0]
        syms = [struct.unpack_from("<IBBHQQ", ko, symtab[2] + 24 * i) for i in range(symtab[3] // 24)]
        names = secs[symtab[4]][2]
        funcs = {cstr(names + s[0]): (s[4], s[5]) for s in syms if s[3] == text and s[1] & 0xf == 2}
        relocs = []
        for s in secs:
            if s[1] == 4:
                for j in range(s[3] // 24):
                    off, info, addend = struct.unpack_from("<QQq", ko, s[2] + 24 * j)
                    sym = syms[info >> 32]
                    relocs.append((s[5], off, cstr(names + sym[0]), sym[3], sym[4] + addend))
        in_text = {off for sec, off, _, _, _ in relocs if sec == text}
        # Each alternative covers orig_len bytes (alt_instr: orig offset, alt offset, feature, orig_len,
        # alt_len; 12 bytes) from its orig_offset relocation's target.
        alt_bytes = set()
        for sec, off, _, symsec, v in relocs:
            if sec == alt and symsec == text and off % 12 == 0:
                n = ko[secs[alt][2] + off + 10]
                self.assertIn(n, (4, 8))
                alt_bytes.update(range(v, v + n))
        words = [addr + 4 * i for addr, old, _ in sprd_drm.EDID1440_PATCHES for i in range(len(old))]
        words += [HOOK, NOT_IN_TABLE]
        for w in words:
            self.assertNotIn(w, in_text, hex(w))
            self.assertFalse(alt_bytes & set(range(w, w + 4)), hex(w))
        self.assertIn(0x20cb4, in_text)              # the relocation PICK jumps over
        self.assertNotIn(0x20cb4, words)
        flip, dpi = funcs["dpu_flip.1514"], funcs["dpu_dpi_init.1513"]
        self.assertEqual(flip[0], PICK)
        self.assertTrue(flip[0] + flip[1] >= 0x20d1c)
        self.assertTrue(dpi[0] < MARK and MARK + 64 <= dpi[0] + dpi[1])
        self.assertTrue(set(range(0x20b70, 0x20b74)) <= alt_bytes)       # the readl just before MARK
        self.assertEqual(min(o for o in in_text if o >= MARK), 0x20bcc)
        self.assertEqual(sorted(o for o in in_text if flip[0] <= o < 0x20d1c), [0x20cb4])
        ops = {cstr(names + s[0]): (s[4], s[5]) for s in syms if s[3] == rodata}
        r2p0 = ops["dpu_lite_r2p0_core_ops"]
        for f in (flip, dpi):
            slots = [(sec, off) for sec, off, _, symsec, v in relocs if symsec == text and v == f[0]]
            self.assertEqual(len(slots), 1)
            self.assertEqual(slots[0][0], text)
            users = [(secs[sec][0], off) for sec, off, _, symsec, v in relocs if symsec == text and v == slots[0][1]]
            self.assertEqual(len(users), 1)
            self.assertEqual(users[0][0], ".rodata")
            self.assertTrue(r2p0[0] <= users[0][1] < r2p0[0] + r2p0[1])
            # Nothing refers into the function past its entry but its alternatives.
            alts = {v for sec, off, _, symsec, v in relocs if sec == alt and symsec == text}
            inside = [v for _, _, _, symsec, v in relocs if symsec == text and f[0] < v < f[0] + f[1] and v not in alts]
            self.assertEqual(inside, [])
        # The Cube's display controllers are dpu_r6p0 and dpu_lite_r3p0 (qogirn6pro), not dpu_lite_r2p0.
        self.assertNotEqual(r2p0, ops["dpu_lite_r3p0_core_ops"])
        for i in range(secs[text][3] // 4):
            addr = 4 * i
            if addr in in_text or any(f[0] <= addr < f[0] + f[1] for f in (flip, dpi)):
                continue
            w = vp.word(ko, addr)
            target = vp.branch_target(addr, w)
            if w & 0x9f000000 == 0x10000000:
                target = int(a64.disassemble(addr, w).split(", ")[1], 16)
            self.assertFalse(target is not None and any(a <= target < b for a, b in CAVES), hex(addr))

    def test_docs(self):
        """The README, the plan, TODO and the owner's decisions say what this is and how to test it."""
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        plan = util.slurp(os.path.join(util.ROOT, "display_modes_plan.md"), text=True)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        owner = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_44.md"), text=True)
        for text in (readme, plan, todo):       # the pins they name: test_sprd_drm_shipped.py's test_docs
            self.assertIn("EDID_1440=0", text)
        self.assertIn("## 10. One 1440p mode, its timing from the EDID", plan)
        self.assertIn("2173.5", plan)
        self.assertIn("1440p from the EDID (build 44 test)", todo)
        section = todo[todo.index("1440p from the EDID (build 44 test)"):]
        for needle in ("pixelpll", "DPI_CLK_SRC", "pixelpll clk rate failed", "HOT_UNPLUG", "15 s", "adb connect"):
            self.assertIn(needle, section)
        self.assertRegex(owner, re.compile(r"edid1440-1\b.*edid1440-2\b", re.S))
        self.assertIn("3440", owner)


if __name__ == "__main__":
    import unittest
    unittest.main()
