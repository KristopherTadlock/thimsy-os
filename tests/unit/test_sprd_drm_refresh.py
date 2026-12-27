"""sprd_drm.py's REFRESH switch (refresh_matching_plan.md phase 2): CEA 1080p50 (VIC 31) and
1080p100 (VIC 64), each offered only when the monitor's EDID lists it (the LISTED gate: exactly
1920x1080, from 50 to 50 Hz or from 100 to 100 Hz). Off by default: the release keeps its module
(MOD-Y1-E with fix F), and build.sh REFRESH_MODES=1 builds the test module REFRESH_SHA256 pins (not run on a Cube yet).
The gate code runs here on a model of the connector (tests/a64.py's text), fed with the modes DRM
lists for the owner's two monitors' EDIDs.
"""
import hashlib
import os
import re
import struct
from unittest import mock

from tests import a64, util
from tests.unit import test_vendor_patches as vp

sprd_drm = vp.sprd_drm
STOCK = os.path.join(util.ROOT, "out", ".dock", "work", "dpmodes-kernel", "sprd-drm.orig.ko")
CONN, HEAD, DEV, SP = 0x100000, 0x100800, 0xdead0000, 0x300000
CREATE, PROBED_ADD = 0x7000000, 0x7000100
BL = {0x10dec: CREATE, 0x10ce8: PROBED_ADD}
# Where GET_MODES's and MODE_FILTER's code may run with REFRESH: GET_MODES, MODE_FILTER, UHD's
# steps, Y420's steps, REFRESH's code, and EDID1440's pick (GET_MODES's "add it", on by default) and
# its mark check (MODE_FILTER's "not in the table"; test_sprd_drm_edid1440.py).
CODE = [(0x202b4, 0x20414), (0x2497c, 0x249e0), (0x24a30, 0x24a58), (0x1f278, 0x1f2c0), (0x24a58, 0x24a94),
        (0x20c60, 0x20cb4), (0x20cb8, 0x20d1c), (0x20b74, 0x20bb4)]

# The two monitors' EDIDs (out/dp-evidence/edid-H27S17-first256.hex and test42/B8/edid.bin), their
# serial numbers zeroed and the base block's checksum made again.
H27S17 = bytes.fromhex(
    "00ffffffffffff004d674827000000000e230103803c2178af2b85ac5343a2260a5054a5cb0081c081fc9500a9c0b300"
    "d1c0d1fca9fc565e00a0a0a029503020350055502100001a000000ff0030303030303030303030303030000000fd0030"
    "901ef03c000a202020202020000000fc004832375331370a202020202020017b020349f34e031304293104041f04403f"
    "5d5f6123090707830100006a030c002000387820000067d85dc40178c000681a000001013c90ede305e301e6060f0160"
    "5000e200d5e30f003c1a3680a070381f403020350055502100001e6fc200a0a0a055503020350055502100001ef9e300"
    "a0a0a032501040350055502100001e36")
HISENSE = bytes.fromhex(
    "00ffffffffffff0020a300000000000025210103808f50780a3041a5554d9c27105054adcf00714f8140818081009500"
    "b300d1c081c004740030f2705a80b0588a0020c23100001e023a801871382d40582c450020c23100001e000000fc0036"
    "53657269657336350a202020000000fd00174c0f5122000a20202020202001a6020348714e5f5d646210222004043e3c"
    "0201042c0907071507505707006704006d030c003000b83c200060010304e200cfe30e6166e6110000000000eb010000"
    "0000000000000000011d007251d01e206e28550020c23100001e662150b051001b304070360000000000001800000000"
    "0000000000000000000000000000007f")
# CTA-861 VICs the two EDIDs list: (hdisplay, vdisplay, clock in kHz, htotal, vtotal).
VICS = {
    1: (640, 480, 25175, 800, 525), 2: (720, 480, 27000, 858, 525), 3: (720, 480, 27000, 858, 525),
    4: (1280, 720, 74250, 1650, 750), 16: (1920, 1080, 148500, 2200, 1125),
    19: (1280, 720, 74250, 1980, 750), 31: (1920, 1080, 148500, 2640, 1125),
    32: (1920, 1080, 74250, 2750, 1125), 34: (1920, 1080, 74250, 2200, 1125),
    41: (1280, 720, 148500, 1980, 750), 49: (720, 480, 54000, 858, 525),
    60: (1280, 720, 59400, 3300, 750), 62: (1280, 720, 74250, 3300, 750),
    63: (1920, 1080, 297000, 2200, 1125), 64: (1920, 1080, 297000, 2640, 1125),
    93: (3840, 2160, 297000, 5500, 2250), 95: (3840, 2160, 297000, 4400, 2250),
    97: (3840, 2160, 594000, 4400, 2250), 98: (4096, 2160, 297000, 5500, 2250),
    100: (4096, 2160, 297000, 4400, 2250), 102: (4096, 2160, 594000, 4400, 2250),
}


def edid_modes(edid):
    """[(hdisplay, vdisplay, clock, htotal, vtotal)] of the modes drm_add_edid_modes lists for EDID
    that a gate can see: detailed timings (base and CTA blocks), standard timings (a GTF-like
    timing at their rate), the CTA video data block's and YCbCr 4:2:0 video data block's VICs. The
    1920x1080 modes kernel 5.4 infers from a range descriptor are all 60 Hz, so none opens a refresh
    gate; established timings are all smaller than 1920x1080. No more than the tests' own EDIDs need:
    no DisplayID, not every VIC."""
    assert sum(edid[:128]) % 256 == 0 and sum(edid[128:256]) % 256 == 0
    out = []

    def dtd(d):
        clock = struct.unpack_from("<H", d)[0] * 10
        if not clock:
            return
        ha, hb = d[2] | (d[4] & 0xf0) << 4, d[3] | (d[4] & 0x0f) << 8
        va, vb = d[5] | (d[7] & 0xf0) << 4, d[6] | (d[7] & 0x0f) << 8
        out.append((ha, va, clock, ha + hb, va + vb))
    for off in (54, 72, 90, 108):
        dtd(edid[off:off + 18])
    for i in range(38, 54, 2):
        b1, b2 = edid[i], edid[i + 1]
        if (b1, b2) == (1, 1):
            continue
        w = (b1 + 31) * 8
        aspect_w, aspect_h = {0: (16, 10), 1: (4, 3), 2: (5, 4), 3: (16, 9)}[b2 >> 6]   # EDID 1.3
        h = w * aspect_h // aspect_w
        hz = (b2 & 0x3f) + 60
        out.append((w, h, (w + 160) * (h + 45) * hz // 1000, w + 160, h + 45))
    cta = edid[128:256]
    assert cta[0] == 2
    pos, end = 4, cta[2]
    while pos < end:
        tag, n = cta[pos] >> 5, cta[pos] & 0x1f
        body = cta[pos + 1:pos + 1 + n]
        vics = []
        if tag == 2:
            vics = [s & 0x7f if 129 <= s <= 192 else s for s in body]
        elif tag == 7 and body[0] == 14:
            vics = list(body[1:])
        out += [VICS[v] for v in vics]
        pos += 1 + n
    for off in range(end, 128 - 18, 18):
        dtd(cta[off:off + 18])
    return out


def rate(clock, htotal, vtotal):
    """The rate GET_MODES's gate gives a mode: Hz, rounded."""
    return (clock * 1000 + htotal * vtotal // 2) // (htotal * vtotal)


def fake_module():
    """A module image with the original words at every patch site REFRESH has, and its sha256."""
    sites = sprd_drm.patches(True, refresh=True) + sprd_drm.patches(False)
    end = max(addr + 4 * len(old) for addr, old, _ in sites)
    ko = bytearray(b"\x5a" * (sprd_drm.TEXT_OFFSET + end + 64))
    for addr, old, _ in sites:
        struct.pack_into("<%dI" % len(old), ko, sprd_drm.TEXT_OFFSET + addr, *old)
    return bytes(ko), hashlib.sha256(ko).hexdigest()


def patched(**kw):
    ko, sha = fake_module()
    with mock.patch.object(sprd_drm, "MODULE_SHA256", sha):
        return sprd_drm.patch_module(ko, True, **kw)


def word(out, addr):
    return struct.unpack_from("<I", out, sprd_drm.TEXT_OFFSET + addr)[0]


class Machine:
    """The patched module's code and records, a connector with its probed-mode list, and
    drm_mode_create and drm_mode_probed_add (as test_vendor_patches.py's test_mode_table_code).
    drm_mode_probed_add only appends: equal modes, such as the H27S17's own VIC 31 and 64 and the
    records', become one later, in drm_connector_list_update (their timings are equal word for word, and
    GET_MODES clears the picture aspect ratios)."""

    def __init__(m, out, y420=True):
        m.out, m.mem, m.modes = out, {}, []
        m.store(CONN, 8, DEV)
        m.store(HEAD, 8, HEAD)
        m.store(HEAD + 8, 8, HEAD)
        # The sink's YCbCr 4:2:0 (both monitors take it for VIC 97): color_formats bit 3, and
        # bit 33 of y420_cmdb_modes (VICs 64-127).
        m.store(CONN + 196, 1, 8 if y420 else 0)
        m.store(CONN + 248, 8, 0)
        m.store(CONN + 264, 8, 1 << 33 if y420 else 0)

    def load(m, a, n):
        if a in BL and n == 4:
            return 0x94000000 | ((BL[a] - a) // 4 & 0x3ffffff)
        if all(a + i in m.mem for i in range(n)):
            return int.from_bytes(bytes(m.mem[a + i] for i in range(n)), "little")
        assert 0 <= a < len(m.out) - sprd_drm.TEXT_OFFSET, hex(a)
        return int.from_bytes(m.out[sprd_drm.TEXT_OFFSET + a:sprd_drm.TEXT_OFFSET + a + n], "little")

    def store(m, a, n, v):
        assert a >= CONN, hex(a)                      # never into the module
        for i, b in enumerate((v & ((1 << 8 * n) - 1)).to_bytes(n, "little")):
            m.mem[a + i] = b

    def new_mode(m):
        a = 0x200000 + 0x100 * len(m.modes)
        m.modes.append(a)
        for i in range(0xc8):
            m.mem[a + i] = 0
        return a

    def add_tail(m, a):
        prev = m.load(HEAD + 8, 8)
        m.store(a, 8, HEAD)
        m.store(a + 8, 8, prev)
        m.store(prev, 8, a)
        m.store(HEAD + 8, 8, a)

    def listed(m):
        out, a = [], m.load(HEAD, 8)
        while a != HEAD:
            out.append(a)
            a = m.load(a, 8)
        return out

    def timing(m, a):
        return [m.load(a + off, 4) for off in range(56, 104, 4)]

    def run(m, pc, regs, ends):
        flags = (0, 0)                                # z, c

        def get(r):
            if r in ("wzr", "xzr"):
                return 0
            v = regs.get(r if r == "sp" else "x" + r[1:], 0)
            return v & 0xffffffff if r[0] == "w" else v

        def put(r, v):
            if r not in ("wzr", "xzr"):
                regs[r if r == "sp" else "x" + r[1:]] = v & (0xffffffff if r[0] == "w" else (1 << 64) - 1)

        def compare(a, b, bits):
            mask = (1 << bits) - 1
            return (int((a - b) & mask == 0), int(a & mask >= b & mask))

        def holds(c):
            z, cy = flags
            return {"eq": z, "ne": not z, "cs": cy, "cc": not cy, "hi": cy and not z,
                    "ls": not cy or z}[c]

        def val(t):
            return int(t[1:], 0) if t[0] == "#" else get(t)

        for _ in range(50000):
            if pc in ends:
                return pc, regs
            if pc in (CREATE, PROBED_ADD):
                if pc == CREATE:
                    assert regs["x0"] == DEV
                    regs["x0"] = m.new_mode()
                else:
                    assert regs["x0"] == CONN
                    m.add_tail(regs["x1"])
                for r in range(1, 19):
                    regs["x%d" % r] = 0x5a5a5a5a5a5a5a5a
                pc = regs["x30"]
                continue
            assert any(a <= pc < b for a, b in CODE), hex(pc)
            text = a64.disassemble(pc, word(m.out, pc))
            op, _, rest = text.partition(" ")
            operands, _, addr = rest.partition("[")
            args = [t.strip() for t in operands.split(",") if t.strip()]
            if addr:
                base, _, off = addr.rstrip("]").partition(", #")
                addr = get(base) + int(off or 0)
            pc += 4
            bits = 64 if args and args[0][0] in "xs" else 32
            if op == "mov":
                put(args[0], val(args[1]))
            elif op in ("add", "sub", "subs"):
                b = val(args[2])
                if len(args) == 4:
                    kind, amount = args[3].split(" #")
                    b = b << int(amount) if kind == "lsl" else b >> int(amount)
                if op == "subs":
                    flags = compare(get(args[1]), b, bits)
                put(args[0], get(args[1]) + b if op == "add" else get(args[1]) - b)
            elif op == "cmp":
                flags = compare(get(args[0]), val(args[1]), bits)
            elif op == "ccmp":
                nzcv = int(args[2][1:], 0)
                flags = compare(get(args[0]), get(args[1]), bits) if holds(args[3]) else \
                    (nzcv >> 2 & 1, nzcv >> 1 & 1)
            elif op in ("and", "orr"):
                b = val(args[2])
                put(args[0], get(args[1]) & b if op == "and" else get(args[1]) | b)
            elif op == "lsr":
                put(args[0], get(args[1]) >> val(args[2]))
            elif op in ("sbfx", "ubfx"):
                lsb, width = val(args[2]), val(args[3])
                v = get(args[1]) >> lsb & ((1 << width) - 1)
                put(args[0], v - (1 << width) if op == "sbfx" and v >> (width - 1) else v)
            elif op == "mul":
                put(args[0], get(args[1]) * get(args[2]))
            elif op == "udiv":
                put(args[0], get(args[1]) // get(args[2]) if get(args[2]) else 0)
            elif op == "adr":
                put(args[0], int(args[1], 16))
            elif op in ("ldr", "ldp", "ldrb"):
                n = 1 if op == "ldrb" else 8 if args[0][0] == "x" else 4
                for i, r in enumerate(args):
                    put(r, m.load(addr + n * i, n))
            elif op in ("str", "stp", "strb"):
                n = 1 if op == "strb" else 8 if args[0][0] == "x" else 4
                for i, r in enumerate(args):
                    m.store(addr + n * i, n, get(r))
            elif op == "blr":
                pc, regs["x30"] = get(args[0]), pc
                assert pc in (CREATE, PROBED_ADD)
            elif op == "b":
                pc = int(args[0], 16)
            elif op.startswith("b."):
                pc = int(args[0], 16) if holds(op[2:]) else pc
            elif op in ("cbz", "cbnz"):
                pc = int(args[1], 16) if (get(args[0]) == 0) == (op == "cbz") else pc
            elif op in ("tbz", "tbnz"):
                bit = get(args[0]) >> int(args[1][1:]) & 1
                pc = int(args[2], 16) if bool(bit) == (op == "tbnz") else pc
            elif op == "movk":
                shift = int(args[2].split("#")[1]) if len(args) > 2 else 0
                put(args[0], get(args[0]) & ~(0xffff << shift) | val(args[1]) << shift)
            else:
                raise AssertionError("%s at 0x%x" % (text, pc - 4))
        raise AssertionError("no end")


def get_modes(out, modes, y420=True):
    """GET_MODES of OUT from its hook, on a connector whose EDID gave MODES (None: no EDID): the
    names and rates of the records it added, in order, and the machine."""
    m = Machine(out, y420)
    before = []
    for hd, vd, clock, ht, vt in modes or []:
        a = m.new_mode()
        for off, value in zip(range(56, 104, 4), [clock, hd, hd + 8, hd + 16, ht, 0, vd, vd + 1, vd + 2,
                                                   vt, 0, 0x5]):
            m.store(a + off, 4, value)
        m.add_tail(a)
        before.append(a)
    hook = 0x8c7c if modes is not None else 0x8ca0
    saved = {"x%d" % r: 0x1000 + r for r in range(21, 26)}
    regs = {"x0": len(before), "x19": CONN, "x20": 0xedd0000 if modes is not None else 0x77, "sp": SP,
            "x30": 0x8c18, **saved}
    pc, regs = m.run(vp.branch_target(hook, word(out, hook)), regs, {0x8c80})
    assert {r: regs[r] for r in saved} == saved and regs["sp"] == SP
    added = m.listed()[len(before):]
    assert regs["x19"] & 0xffffffff == len(before) + len(added)
    return [(m.load(a + 60, 4), m.load(a + 80, 4), m.load(a + 180, 4)) for a in added], m


class Refresh(util.TestCase):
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
        # The pins below whatever the caller's THIMSY_DP_EDID1440 (build.sh EDID_1440) is.
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop("THIMSY_DP_EDID1440", None)

    def test_off_by_default(self):
        """REFRESH is off, so every default variant is as before (the release's for all_modes); it needs
        Y420 (and so all_modes), and without it nothing changes."""
        self.assertFalse(sprd_drm.REFRESH)
        self.assertEqual(sprd_drm.patches(True), sprd_drm.patches(True, refresh=False))
        self.assertEqual(sprd_drm.patches(False, refresh=True), sprd_drm.patches(False))
        self.assertEqual(sprd_drm.patches(True, y420=False, refresh=True), sprd_drm.patches(True, y420=False))
        self.assertEqual(sprd_drm.patches(True, wide=False, refresh=True), sprd_drm.patches(True, wide=False))
        on, off = dict((a, n) for a, _, n in sprd_drm.patches(True, refresh=True)), \
            dict((a, n) for a, _, n in sprd_drm.patches(True))
        self.assertEqual(sorted(set(on) - set(off)), [0x23010, 0x24a58])
        changed = sorted(a + 4 * i for a in off for i, w in enumerate(off[a]) if on[a][i] != w)
        self.assertEqual(changed, [0x1f278, 0x1f280, 0x1f2ac, 0x1f2b4, 0x202d0, 0x20358, 0x24980])
        self.assertEqual(sprd_drm.REFRESH_PATCHES, [sprd_drm.REFRESH_RECORDS, sprd_drm.REFRESH_CODE])

    def test_records(self):
        """CEA 1080p50 and 1080p100: 297 MHz over a whole number, each real rate rounding to its
        vrefresh, no two records of one size with one vrefresh, within the display controller's
        fields, never preferred, gated LISTED."""
        recs = sprd_drm.REFRESH_RECORDS[2]
        self.assertEqual(len(recs), 40)
        self.assertEqual(recs, [w for mode in sprd_drm.REFRESH_MODES for w in sprd_drm._record(*mode)])
        self.assertEqual(sprd_drm.REFRESH_RECORDS[0] % 16, 0)
        got = []
        for i in range(2):
            r = recs[20 * i:20 * i + 20]
            name = struct.pack("<4I", *r[:4]).rstrip(b"\0").decode()
            clock, hd, hss, hse, ht, hskew, vd, vss, vse, vt, vscan, flags = r[4:16]
            vrefresh, type_, size, gate = r[16:20]
            self.assertEqual((name, hskew, vscan, flags, type_), ("1920x1080", 0, 0, 0x5, 0x60))
            self.assertEqual(297000 % clock, 0)
            self.assertEqual(round(clock * 1000 / (ht * vt)), vrefresh)
            self.assertEqual(clock * 1000 / (ht * vt), vrefresh)            # exactly: CEA timings
            self.assertLessEqual(max(hse - hss, vse - vss), 255)
            self.assertLessEqual(max(hss - hd, ht - hse, vss - vd, vt - vse, ht, vt), 4095)
            self.assertGreaterEqual((vse - vss) + (vt - vse), 32)           # no vsync+vbp underflow
            got.append((clock, (hd, hss, hse, ht), (vd, vss, vse, vt), vrefresh, size, gate))
        self.assertEqual(got, [
            (148500, (1920, 2448, 2492, 2640), (1080, 1084, 1089, 1125), 50, 0x04380780, 0x80003232),
            (297000, (1920, 2448, 2492, 2640), (1080, 1084, 1089, 1125), 100, 0x04380780, 0x80006464),
        ])
        every = (sprd_drm.MODES + [sprd_drm.UHD_MODE, sprd_drm.Y420_MODE] + sprd_drm.REFRESH_MODES)
        keys = [(m[0], m[5]) for m in every]
        self.assertEqual(len(keys), len(set(keys)), keys)
        # The other records' gates have no highest rate: their words are as before.
        for mode in sprd_drm.MODES + [sprd_drm.UHD_MODE, sprd_drm.Y420_MODE]:
            self.assertEqual(sprd_drm._record(*mode)[19] >> 8 & 0xff, 0)

    def test_code(self):
        """REFRESH's code and the words it changes, as objdump prints them."""
        want = ["adr x9, 0x24a30", "cmp x21, x9", "b.ne 0x24a30", "adr x21, 0x23010", "b 0x202e4",
                "adr x13, 0x24a30", "cmp x11, x13", "b.ne 0x24a44", "adr x11, 0x23010", "b 0x24984",
                "ubfx w17, w11, #8, #8", "cbz w17, 0x20364", "cmp w14, w17", "b.ls 0x20364", "b 0x2035c"]
        addr, _, new = sprd_drm.REFRESH_CODE
        self.assertEqual([a64.disassemble(addr + 4 * i, w) for i, w in enumerate(new)], want)
        swapped = {(0x1f228, 20): "adr x9, 0x230b0", (0x1f228, 22): "b.ne 0x24a58",
                   (0x1f228, 33): "adr x13, 0x230b0", (0x1f228, 35): "b.ne 0x24a6c",
                   (0x202b4, 7): "mov w24, #0x8", (0x202b4, 41): "b.cs 0x24a80",
                   (0x2497c, 1): "mov w12, #0x8"}
        before = {(0x1f228, 20): "adr x9, 0x24a30", (0x1f228, 22): "b.ne 0x24a30",
                  (0x1f228, 33): "adr x13, 0x24a30", (0x1f228, 35): "b.ne 0x24a44",
                  (0x202b4, 7): "mov w24, #0x6", (0x202b4, 41): "b.cs 0x20364",
                  (0x2497c, 1): "mov w12, #0x6"}
        for site, index, without, with_ in sprd_drm.REFRESH_WORDS:
            a = site + 4 * index
            self.assertEqual(a64.disassemble(a, with_), swapped[site, index])
            self.assertEqual(a64.disassemble(a, without), before[site, index])
        self.assertEqual(sorted((s, i) for s, i, _, _ in sprd_drm.REFRESH_WORDS), sorted(swapped))
        # The end of the 1080p100 record is what Y420's steps now look for.
        self.assertEqual(sprd_drm.REFRESH_RECORDS[0] + 4 * len(sprd_drm.REFRESH_RECORDS[2]), 0x230b0)

    def test_gate_on_the_real_edids(self):
        """The H27S17 lists VIC 31 and 64, so both open; the Hisense TV lists no 1920x1080 at 50 or
        100 Hz, so neither does; with no EDID neither does. Every other record is added as the
        default module adds it."""
        default, refresh = patched(), patched(refresh=True)
        modes = {"H27S17": edid_modes(H27S17), "Hisense": edid_modes(HISENSE), "no EDID": None}
        fhd = {name: sorted({rate(c, ht, vt) for hd, vd, c, ht, vt in ms if (hd, vd) == (1920, 1080)})
               for name, ms in modes.items() if ms}
        self.assertEqual(fhd, {"H27S17": [50, 60, 100, 120], "Hisense": [24, 30, 60]})
        want = {"H27S17": [(1920, 1080, 50), (1920, 1080, 100)], "Hisense": [], "no EDID": []}
        for name, ms in modes.items():
            with self.subTest(name):
                base, _ = get_modes(default, ms)
                got, _ = get_modes(refresh, ms)
                new = [r for r in got if r not in base]
                self.assertEqual(new, want[name])
                self.assertEqual([r for r in got if r not in new], base)
                if new:   # 6th and 7th of 8, after 4K30's and before 4K60's
                    rest = [r for r in got if r[:2] != (3840, 2160)]
                    self.assertEqual(rest[-2:], new)
        # The table's 2560x1440 record with EDID1440 off; on (the default), the H27S17's own 2560x1440
        # at 59.95 Hz is kept instead (test_sprd_drm_edid1440.py), so no record of that size is added.
        self.assertEqual(get_modes(patched(edid1440=False), modes["H27S17"])[0][:4],
                         [(1280, 720, 60), (1920, 1080, 60), (1920, 1080, 120), (2560, 1440, 60)])
        self.assertEqual(get_modes(default, modes["H27S17"])[0][:4],
                         [(1280, 720, 60), (1920, 1080, 60), (1920, 1080, 120), (3840, 2160, 30)])
        self.assertEqual(get_modes(refresh, None)[0], [(1280, 720, 60), (1920, 1080, 60)])

    def test_gate_bounds(self):
        """The gate on lists of one mode: 50 opens only at 50 Hz exactly 1920x1080, 100 only at
        100 Hz; a 1080p60 or 1080p120 (the table's own too) opens neither, nor does 2560x1440 at 50
        or a sink without 4:2:0 (the step to 4K60 ends the loop then, after them)."""
        refresh = patched(refresh=True)
        cases = [
            ((1920, 1080, 148500, 2640, 1125), [50]),                  # VIC 31
            ((1920, 1080, 297000, 2640, 1125), [100]),                 # VIC 64
            ((1920, 1080, 148500, 2200, 1125), []),                    # 60
            ((1920, 1080, 297000, 2200, 1125), []),                    # 120
            ((1920, 1080, 126000, 2200, 1125), []),                    # 50.9: rounds to 51
            ((1920, 1080, 144000, 2640, 1125), []),                    # 48.5: rounds to 48
            ((1920, 1080, 145000, 2560, 1125), [50]),                  # 50.35: rounds to 50
            ((1920, 1080, 290000, 2580, 1125), [100]),                 # 99.9
            ((1920, 1080, 297000, 2620, 1125), []),                    # 100.8: rounds to 101
            ((2560, 1440, 241500, 3346, 1443), []),                    # 2560x1440 at 50
            ((3840, 2160, 297000, 5280, 2250), []),                    # 4K25
        ]
        for mode, want in cases:
            for y420 in (True, False):
                with self.subTest(mode=mode, y420=y420):
                    got, _ = get_modes(refresh, [mode], y420)
                    self.assertEqual([hz for hd, vd, hz in got if (hd, vd) == (1920, 1080) and hz in (50, 100)],
                                     want)
        self.assertEqual(rate(145000, 2560, 1125), 50)
        self.assertEqual(rate(144000, 2640, 1125), 48)
        # Without the highest-rate check, "at least 50 Hz" opens 1080p50 on a 1080p60 monitor.
        words = [w for w in sprd_drm.REFRESH_WORDS if w[:2] != (0x202b4, 41)]
        with mock.patch.object(sprd_drm, "REFRESH_WORDS", words):
            got, _ = get_modes(patched(refresh=True), [(1920, 1080, 148500, 2200, 1125)])
        self.assertIn((1920, 1080, 50), got)

    def test_mode_valid_keeps_them(self):
        """MODE_FILTER keeps the two timings, with their vrefresh and type, and goes on (to Y420's
        recheck, which passes anything at or below 299 MHz to the link check); the same with
        another front porch is dropped."""
        refresh = patched(refresh=True)
        for i, (clock, hz) in enumerate(((148500, 50), (297000, 100))):
            for good in (True, False):
                m = Machine(refresh)
                a = m.new_mode()
                timing = [clock, 1920, 2448 if good else 2008, 2492 if good else 2052, 2640, 0,
                          1080, 1084, 1089, 1125, 0, 0x5]
                for off, value in zip(range(56, 104, 4), timing):
                    m.store(a + off, 4, value)
                m.store(a + 180, 4, 0x77)
                m.store(a + 52, 4, 0x48)
                pc, regs = m.run(0x2497c, {"x19": a, "x20": CONN, "x10": clock}, {0x1f2c0, 0x8db8, 0x8dd8})
                self.assertEqual(pc, 0x1f2c0 if good else 0x8dd8, (hz, good))
                self.assertEqual((m.load(a + 180, 4), m.load(a + 52, 4)), (hz, 0x60) if good else (0x77, 0x48))
                self.assertEqual(regs["x10"], clock)
        self.assertEqual(a64.disassemble(0x1f2c0, word(refresh, 0x1f2c0)), "cmp w10, #0x49, lsl #12")
        self.assertEqual(a64.disassemble(0x1f2c4, word(refresh, 0x1f2c4)), "b.ls 0x8db8")

    def test_release_and_build_switch(self):
        """patch_release takes refresh from THIMSY_DP_REFRESH, else from REFRESH, and pins the
        result; recovery's (all_modes off) is the plain module whatever they say. build.sh sets it
        from REFRESH_MODES: unset by default (REFRESH decides), 0, or 1 only with SYSTEM_IMG; and
        build_144.sh passes REFRESH_MODES to Docker. So turning REFRESH on ships the module
        REFRESH_SHA256 pins, and REFRESH_MODES=0 still gives the release's module."""
        text = util.slurp(util.SCRIPTS + "/build.sh", text=True)
        self.assertIn('REFRESH_MODES="${REFRESH_MODES:-}"\n', text)
        self.assertIn('  "") unset THIMSY_DP_REFRESH ;;\n'
                      '  0) export THIMSY_DP_REFRESH=0 ;;\n'
                      '  1)\n'
                      '    [[ -n "${SYSTEM_IMG:-}" ]] || { echo "REFRESH_MODES=1 needs SYSTEM_IMG" >&2; exit 1; }\n'
                      '    export THIMSY_DP_REFRESH=1\n'
                      '    ;;\n'
                      '  *) echo "REFRESH_MODES must be 0 or 1" >&2; exit 1 ;;\n', text)
        self.assertLess(text.index("export THIMSY_DP_ALL_MODES=0"), text.index('REFRESH_MODES="${REFRESH_MODES:-}"'))
        self.assertLess(text.index('REFRESH_MODES="${REFRESH_MODES:-}"'), text.index("\nsudo -v\n"))
        # The test module's build has a name and version of its own (never the release's .pac).
        named = text.index('  VARIANT+="_REFRESH"\n  export THIMSY_BUILD_VERSION="Thimsy_OS_v$VERSION$VARIANT"\n'
                           '  export THIMSY_RELEASE="${THIMSY_RELEASE:+$THIMSY_RELEASE }REFRESH"\n')
        # Nano's System Information shows ro.thimsy.release (05-version.sh),
        # not THIMSY_BUILD_VERSION: the release name is what tells the test module's build apart.
        version_mod = util.slurp(util.MODS + "/05-version.sh", text=True)
        self.assertIn('RELEASE="${THIMSY_RELEASE:-}"\n', version_mod)
        self.assertIn('echo "ro.thimsy.release=$RELEASE"', version_mod)
        self.assertLess(text.index('  *) echo "REFRESH_MODES must be 0 or 1"'), named)
        self.assertLess(named, text.index('pac="$OUT/RG_Cube_Thimsy_OS_v$VERSION$VARIANT.pac"'))
        self.assertIn('r = sys.argv[2]; sys.exit(0 if r == "1" or (r == "" and sprd_drm.REFRESH) else 1)', text)
        b144 = util.slurp(util.SCRIPTS + "/build_144.sh", text=True)
        self.assertRegex(b144, r"\n  for v in [A-Z_0-9 ]*\bREFRESH_MODES\b[A-Z_0-9 ]*; do\n")
        ko, sha = fake_module()
        with mock.patch.object(sprd_drm, "MODULE_SHA256", sha):
            on = sprd_drm.patch_module(ko, True, refresh=True)
            plain = sprd_drm.patch_module(ko, False)
            pins = {True: hashlib.sha256(sprd_drm.patch_module(ko, True)).hexdigest(),
                    False: hashlib.sha256(plain).hexdigest()}
            with mock.patch.object(sprd_drm, "RELEASE_SHA256", pins), \
                    mock.patch.object(sprd_drm, "REFRESH_SHA256", hashlib.sha256(on).hexdigest()):
                for env, all_modes, want in (("1", True, on), ("1", False, plain), ("0", True, None)):
                    with mock.patch.dict(os.environ, {"THIMSY_DP_REFRESH": env}):
                        got = sprd_drm.patch_release(ko, all_modes)
                        self.assertEqual(got, want or sprd_drm.patch_module(ko, True))
                self.assertEqual(sprd_drm.patch_release(ko, True, refresh=True), on)
                off = sprd_drm.patch_module(ko, True, refresh=False)
                unset = {k: v for k, v in os.environ.items() if k != "THIMSY_DP_REFRESH"}
                for default in (False, True):   # unset or empty: REFRESH decides
                    with mock.patch.object(sprd_drm, "REFRESH", default):
                        for env in (unset, {**unset, "THIMSY_DP_REFRESH": ""}):
                            with mock.patch.dict(os.environ, env, clear=True):
                                self.assertEqual(sprd_drm.patch_release(ko, True), on if default else off)
                                self.assertEqual(sprd_drm.patch_release(ko, False), plain)
                        with mock.patch.dict(os.environ, {"THIMSY_DP_REFRESH": "0"}):
                            self.assertEqual(sprd_drm.patch_release(ko, True), off)
            with mock.patch.object(sprd_drm, "RELEASE_SHA256", pins):
                with self.assertRaises(SystemExit) as e:
                    sprd_drm.patch_release(ko, True, refresh=True)
                self.assertIn("no longer gives the REFRESH test module", str(e.exception.code))

    def test_real_module(self):
        """In the real module: REFRESH gives the pinned test module and the default stays the release's;
        no relocation or alternative applies to a word it patches; the record cave is in
        dpu_flip.1626, reached only through its CFI slot, which only sharkl3's core ops use; and no
        branch or adr outside the two caves' functions goes into them."""
        util.vendor_file(self, STOCK)
        ko = util.slurp(STOCK)
        self.assertEqual(hashlib.sha256(ko).hexdigest(), sprd_drm.MODULE_SHA256)
        out = sprd_drm.patch_module(ko, True, refresh=True)
        self.assertEqual(hashlib.sha256(out).hexdigest(), sprd_drm.REFRESH_SHA256)
        self.assertEqual(hashlib.sha256(sprd_drm.patch_module(ko, True)).hexdigest(), sprd_drm.RELEASE_SHA256[True])
        self.assertEqual(sprd_drm.patch_release(ko, True, refresh=True), out)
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
        alts = {v for sec, off, _, symsec, v in relocs if sec == alt and symsec == text}
        sites = [(a, a + 4 * len(old)) for a, old, _ in sprd_drm.REFRESH_PATCHES]
        self.assertEqual(sites, [(0x23010, 0x230b0), (0x24a58, 0x24a94)])
        for a, b in sites:
            for w in range(a, b, 4):
                self.assertNotIn(w, in_text, hex(w))
                self.assertNotIn(w, alts, hex(w))
        flip, init = funcs["dpu_flip.1626"], funcs["dpu_init.1724"]
        self.assertTrue(flip[0] < 0x23010 and 0x230b0 <= flip[0] + flip[1], flip)
        self.assertTrue(init[0] < 0x24a58 and 0x24a9c <= init[0] + init[1], init)
        self.assertEqual(min(o for o in in_text if o >= 0x24a58), 0x24a9c)
        # dpu_flip.1626 is reached only through one CFI slot, and that slot only from
        # dpu_r2p0_core_ops, the ops sharkl3's match data names (test_vendor_patches.py).
        slots = [(sec, off) for sec, off, _, symsec, v in relocs if symsec == text and v == flip[0]]
        self.assertEqual(len(slots), 1)
        self.assertEqual(slots[0][0], text)
        users = [(secs[sec][0], off) for sec, off, _, symsec, v in relocs if symsec == text and v == slots[0][1]]
        ops = {cstr(names + s[0]): (s[4], s[5]) for s in syms if s[3] == rodata}
        r2p0 = ops["dpu_r2p0_core_ops"]
        self.assertEqual(len(users), 1)
        self.assertEqual(users[0][0], ".rodata")
        self.assertTrue(r2p0[0] <= users[0][1] < r2p0[0] + r2p0[1])
        # Nothing refers into either function past its entry, and no branch or adr outside them
        # goes into the caves.
        for f in (flip, init):
            inside = [v for _, _, _, symsec, v in relocs if symsec == text and f[0] < v < f[0] + f[1]
                      and v not in alts]
            self.assertEqual(inside, [])
        for i in range(secs[text][3] // 4):
            addr = 4 * i
            if addr in in_text or any(f[0] <= addr < f[0] + f[1] for f in (flip, init)):
                continue
            w = vp.word(ko, addr)
            target = vp.branch_target(addr, w)
            if w & 0x9f000000 == 0x10000000:
                target = int(a64.disassemble(addr, w).split(", ")[1], 16)
            self.assertFalse(target is not None and any(a <= target < b for a, b in sites), hex(addr))

    def test_docs(self):
        """The plan and README say how to build and test the module."""
        plan = util.slurp(os.path.join(util.ROOT, "refresh_matching_plan.md"), text=True)
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        for text in (plan, readme):
            self.assertIn("REFRESH_MODES=1", text)
        self.assertRegex(plan, re.compile(r"Phase 2.*REFRESH_SHA256", re.S))


if __name__ == "__main__":
    import unittest
    unittest.main()
