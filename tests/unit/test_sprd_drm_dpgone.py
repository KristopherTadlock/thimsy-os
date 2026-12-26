"""sprd_drm.py's fix G (DP_GONE, build 53; the owner's Cube on 2026-12-16): an unplug while DisplayPort
is off is reported (G1, DP_GONE_UNPLUG), and the DisplayPort audio ops never touch the controller while
it holds no clock (G2, DP_AUDIO_PATCHES).

The evidence: the dock was pulled while the Cube slept with the monitor as its main screen. The
encoder was off (DPMS), fix E had IEN at 0, so pd_event off powered DisplayPort down with no HPD
interrupt: the threaded handler's unplug path never ran, extcon kept HDMI=1 and the link state kept
"trained" (dptx + 0x1161). 13 minutes later a Dolphin game opened DisplayPort audio:
sprd_dp_audio_hw_params saw "trained" and dptx_audio_core_config read the powered-down controller (a
synchronous external abort, kernel panic; crash53/dmesg-ramoops-0).

Each case runs the new words on a model of struct sprd_dp and struct dptx (tests/a64.py's decoding);
the real module's checks need out/.dock/work/dpmodes-kernel/sprd-drm.orig.ko and skip without it. Not
run on a Cube yet.
"""
import hashlib
import os
import struct
from unittest import mock

from tests import a64, util
from tests.unit import test_vendor_patches as vp

sprd_drm = vp.sprd_drm
word, words, branch_target = vp.word, vp.words, vp.branch_target

# objdump's text of every new word (a64.disassemble), by address.
DISASSEMBLY = {
    # G1: pd_event off, from fix F's cave (its flag clear and mutex_unlock come first).
    0x24ae0: "ldrb w9, [x20, #2960]",       # encoder enabled
    0x24ae4: "cbnz w9, 0x24b28",            # on: the vendor's HPD interrupt path reports it
    0x24ae8: "ldr x9, [x20, #2984]",        # dptx
    0x24aec: "mov w10, #0x1156",
    0x24af0: "add x10, x9, x10",            # the link state (x23 in the threaded handler)
    0x24af4: "strb wzr, [x10]",
    0x24af8: "strb wzr, [x10, #11]",        # dptx + 0x1161: trained
    0x24afc: "str wzr, [x9, #3548]",        # dptx + 0xddc: a link check pending
    0x24b00: "ldr x0, [x9, #1840]",         # dptx->extcon
    0x24b04: "mov w1, #0x28",               # EXTCON_DISP_HDMI
    0x24b08: "mov w2, wzr",
    0x24b0c: "adr x9, 0x37888",             # the handler's bl extcon_set_state_sync
    0x24b10: "bl 0x328d4",                  # fix F's call helper
    0x24b14: "ldr x9, [x20, #2984]",
    0x24b18: "ldr x0, [x9, #48]",           # dptx->drm
    0x24b1c: "cbz x0, 0x24b28",
    0x24b20: "adr x9, 0x37894",             # its bl drm_helper_hpd_irq_event
    0x24b24: "bl 0x328d4",
    0x24b28: "b 0x8b1c",                    # pd_event's printk and return
    # G2: hw_params.
    0x24b2c: "ldrb w9, [x8, #2960]",
    0x24b30: "ldrb w10, [x8, #3001]",
    0x24b34: "orr w9, w9, w10",
    0x24b38: "cbz w9, 0x24b4c",
    0x24b3c: "add x8, x19, #0x1, lsl #12",
    0x24b40: "ldrb w8, [x8, #353]",
    0x24b44: "cbz w8, 0x24b4c",
    0x24b48: "b 0x38be8",                   # mov x0, x19; bl dptx_audio_core_config: as before
    0x24b4c: "ldr x19, [sp, #16]",
    0x24b50: "mov w0, #0xffffffed",         # -ENODEV
    0x24b54: "b 0x38c88",
    # shutdown.
    0x24b58: "ldrb w10, [x8, #2960]",
    0x24b5c: "ldrb w11, [x8, #3001]",
    0x24b60: "orr w10, w10, w11",
    0x24b64: "cbz w10, 0x38b98",
    0x24b68: "ldr x8, [x8, #2984]",
    0x24b6c: "b 0x38b00",
    # digital_mute.
    0x24b7c: "ldrb w10, [x8, #2960]",
    0x24b80: "ldrb w11, [x8, #3001]",
    0x24b84: "orr w10, w10, w11",
    0x24b88: "cbz w10, 0x38cec",
    0x24b8c: "ldr x8, [x8, #2984]",
    0x24b90: "b 0x38ca4",
    # The hooks.
    0x38afc: "b 0x24b58",
    0x38bdc: "b 0x24b2c",
    0x38ca0: "b 0x24b7c",
}
HOOK_WORD = 0x32a20                          # fix F's cave's last word: b 0x8b1c -> b 0x24ae0
SITES = set(DISASSEMBLY)
CAVES = [(0x24ae0, 0x24b70), (0x24b7c, 0x24b94)]
# Fake call targets for the model: what the handler's bl words call (+4 MB, -32 KB, +8 MB, +12 MB).
UNLOCK, EXTCON, HPD = 0x37924 - 0x8000, 0x37888 + 0x800000, 0x37894 + 0xc00000
BL = {0x37924: 0x97ffe000, 0x37888: 0x94200000, 0x37894: 0x94300000}
ENODEV = 0xffffffed
DP, DPTX, SP = 0x10000, 0x20000, 0x7000
ENC, PD = DP + 2960, DP + 3001


def run(test, out, pc, ends, regs, mem, calls):
    """Runs OUT's words from PC to one of ENDS on a model of MEM {address: value}; CALLS {address: name}
    are logged with x0-x2 and return to x30. Returns the pc and the log [(op, address or name, value)]."""
    trace = []
    mask = {"w": 0xffffffff, "x": (1 << 64) - 1}

    def get(r):
        if r in ("wzr", "xzr"):
            return 0
        if r == "sp":
            return regs["sp"]
        return regs[r[1:]] & mask[r[0]]

    def put(r, v):
        regs[r[1:]] = v & mask[r[0]]
    for _ in range(80):
        if pc in ends:
            return pc, trace
        if pc in calls:
            trace.append((calls[pc], regs.get("0"), (regs.get("1", 0) & 0xffffffff, regs.get("2", 0) & 0xffffffff)))
            for r in range(18):         # a call may clobber x0-x17
                regs[str(r)] = 0xdead0000 + r
            pc = regs["30"]
            continue
        text = a64.disassemble(pc, word(out, pc))
        op, _, rest = text.partition(" ")
        args = rest.split(", ")
        pc += 4
        if op == "b":
            pc = int(args[0], 16)
        elif op == "bl":
            regs["30"], pc = pc, int(args[0], 16)
        elif op == "br":
            pc = get(args[0])
        elif op in ("cbz", "cbnz"):
            if (get(args[0]) == 0) == (op == "cbz"):
                pc = int(args[1], 16)
        elif op == "adr":
            put(args[0], int(args[1], 16))
        elif op == "mov":
            put(args[0], int(args[1][1:], 16) if args[1][0] == "#" else get(args[1]))
        elif op == "orr":
            test.assertIn(args[3:], ([], ["lsl #7"]), text)
            put(args[0], get(args[1]) | get(args[2]) << (7 if args[3:] else 0))
        elif op == "mul":
            put(args[0], get(args[1]) * get(args[2]))
        elif op == "dmb":
            pass
        elif op == "sbfx":
            test.assertEqual(args[2:], ["#0", "#26"])
            v = get(args[1]) & 0x3ffffff
            put(args[0], v - (1 << 26) if v >> 25 else v)
        elif op == "add":
            if args[2].startswith("#"):
                shift = 12 if args[3:] == ["lsl #12"] else 0
                put(args[0], get(args[1]) + (int(args[2][1:], 16) << shift))
            else:
                shift = int(args[3].split("#")[1]) if len(args) > 3 else 0
                test.assertIn(args[3:], ([], ["lsl #2"]), text)
                put(args[0], get(args[1]) + (get(args[2]) << shift))
        elif op in ("ldr", "ldrb", "str", "strb"):
            mem_op = rest.split("[")[1].rstrip("]").split(", #")
            addr = get(mem_op[0])
            addr += int(mem_op[1]) if len(mem_op) > 1 else 0
            size = 0xff if op.endswith("b") else mask[args[0][0]]
            if op.startswith("ldr"):
                test.assertIn(addr, mem, "%s: 0x%x" % (text, addr))
                put(args[0], mem[addr] & size)
                trace.append(("ldr", addr, mem[addr] & size))
            else:
                mem[addr] = get(args[0]) & size
                trace.append(("str", addr, mem[addr]))
        else:
            test.fail("0x%x: %s" % (pc - 4, text))
    test.fail("no end")


class DpGone(util.TestCase):
    def setUp(self):
        super().setUp()
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        for k in ("THIMSY_DP_REFRESH", "THIMSY_DP_EDID1440"):
            os.environ.pop(k, None)

    def fake(self, all_modes=False, **kw):
        """A stand-in module with the original words at every site of this variant, patched."""
        sites = sprd_drm.patches(all_modes, **kw)
        end = max(a + 4 * len(o) for a, o, _ in sites) + 0x10000
        ko = bytearray(b"\x5a" * (sprd_drm.TEXT_OFFSET + end))
        for a, o, _ in sites:
            struct.pack_into("<%dI" % len(o), ko, sprd_drm.TEXT_OFFSET + a, *o)
        for a, w in BL.items():
            struct.pack_into("<I", ko, sprd_drm.TEXT_OFFSET + a, w)
        ko = bytes(ko)
        with mock.patch.object(sprd_drm, "MODULE_SHA256", hashlib.sha256(ko).hexdigest()):
            return sprd_drm.patch_module(ko, all_modes, **kw)

    def stock(self):
        ko = util.slurp(util.vendor_file(self, vp.STOCK))
        self.assertEqual(hashlib.sha256(ko).hexdigest(), sprd_drm.MODULE_SHA256)
        return ko

    def test_table(self):
        """On by default, in every variant (recovery's too): G2's six patches always, G1's cave and its
        hook (fix F's last word) with fix F only; nothing else changes and no patch overlaps another.
        DP_GONE = False and dp_gone=False give the tables before build 53."""
        self.assertTrue(sprd_drm.DP_GONE)
        self.assertEqual([a for a, _, _ in sprd_drm.DP_AUDIO_PATCHES],
                         [0x24b2c, 0x24b58, 0x24b7c, 0x38afc, 0x38bdc, 0x38ca0])
        self.assertEqual(sprd_drm.DP_GONE_WORDS, [(0x32a10, 4, 0x17ff583f, 0x17ffc830)])
        for v, kw in (((False,), {}), ((True,), {}), ((True, False, False), {}), ((True, True, False), {}),
                      ((True,), {"edid1440": False}), ((True,), {"refresh": True}),
                      ((True,), {"refresh": True, "edid1440": False}),   # REFRESH_TABLE1440_SHA256's
                      ((True,), {"irq_mask": False}), ((True,), {"y420_guard": True})):
            for lock in (True, False):
                kw = dict(kw, irq_lock=lock)
                without = sprd_drm.patches(*v, dp_gone=False, **kw)
                swapped = [(a, o, n[:4] + [0x17ffc830] if a == 0x32a10 else n) for a, o, n in without]
                want = sorted(swapped + sprd_drm.DP_AUDIO_PATCHES + (sprd_drm.DP_GONE_UNPLUG if lock else []))
                self.assertEqual(sprd_drm.patches(*v, **kw), want, (v, kw))
                self.assertEqual(sprd_drm.patches(*v, dp_gone=True, **kw), want, (v, kw))
                with mock.patch.object(sprd_drm, "DP_GONE", False):
                    self.assertEqual(sprd_drm.patches(*v, **kw), without, (v, kw))
                sites = [(a, a + 4 * len(o)) for a, o, _ in want]
                for (_, end), (start, _) in zip(sites, sites[1:]):
                    self.assertLessEqual(end, start, (v, kw))
        unlock = [n for a, _, n in sprd_drm.IRQ_LOCK_PATCHES if a == 0x32a10][0]
        self.assertEqual(a64.disassemble(HOOK_WORD, unlock[4]), "b 0x8b1c")
        self.assertEqual(a64.disassemble(HOOK_WORD, sprd_drm.DP_GONE_WORDS[0][3]), "b 0x24ae0")

    def test_disassembly(self):
        """Each new word is what its comment says. G1 writes only x0-x2, x9, x10 and x30 (the bl's),
        never x18-x29 or sp; G2 only the registers its function had dead there (x8-x11; x19 and w0
        only on hw_params's way out, as its own epilogue does)."""
        table = sprd_drm.DP_AUDIO_PATCHES + sprd_drm.DP_GONE_UNPLUG
        got = {a: a64.disassemble(a, w) for a, w in words(table).items()}
        self.assertEqual(got, DISASSEMBLY)
        for a, text in got.items():
            op, _, args = text.partition(" ")
            dest = args.split(", ")[0]
            if op in ("ldr", "ldrb", "mov", "add", "adr", "orr"):
                allowed = ({"w9", "x9", "w10", "x10", "x0", "w1", "w2"} if a < 0x24b2c
                           else {"w8", "x8", "w9", "w10", "w11", "x19", "w0"})
                self.assertIn(dest, allowed, text)
                if dest in ("x19", "w0"):
                    self.assertIn(a, (0x24b4c, 0x24b50), text)
            elif op == "bl":
                self.assertLess(a, 0x24b2c, text)
            else:
                self.assertIn(op, ("b", "cbz", "cbnz", "strb", "str"), text)

    def test_unplug_while_off(self):
        """G1 on the model, from fix F's cave (0x32a10): with the encoder off (the screens asleep), after
        the vendor's flag clear and the mutex_unlock, the link state, its "trained" byte and the link
        check are cleared, extcon gets HDMI (40) = 0 and DRM a hotplug event, then pd_event goes on to
        its printk (0x8b1c). With a NULL drm it skips the event. With the encoder on (an unplug while
        awake) nothing is added: the HPD interrupt's vendor path reports it, as before."""
        for all_modes in (False, True):
            out = self.fake(all_modes)
            self.assertEqual(word(out, HOOK_WORD), 0x17ffc830)
            for enc_on in (0, 1):
                for drm in (0x50000, 0):
                    mem = {ENC: enc_on, PD: 1, DP + 2984: DPTX, DPTX + 0x1156: 1, DPTX + 0x1161: 1,
                           DPTX + 0xddc: 1, DPTX + 1840: 0x60000, DPTX + 48: drm}
                    mem.update(BL)
                    calls = {UNLOCK: "unlock", EXTCON: "extcon_set_state_sync", HPD: "drm_helper_hpd_irq_event"}
                    pc, trace = run(self, out, 0x32a10, {0x8b1c}, {"20": DP}, mem, calls)
                    self.assertEqual(pc, 0x8b1c)
                    self.assertEqual(mem[PD], 0)
                    called = [t for t in trace if t[0] not in ("ldr", "str")]
                    self.assertEqual(called[0][:2], ("unlock", DPTX))
                    if enc_on:
                        self.assertEqual(called, [called[0]])
                        self.assertEqual((mem[DPTX + 0x1156], mem[DPTX + 0x1161], mem[DPTX + 0xddc]), (1, 1, 1))
                        continue
                    self.assertEqual((mem[DPTX + 0x1156], mem[DPTX + 0x1161], mem[DPTX + 0xddc]), (0, 0, 0))
                    want = [("extcon_set_state_sync", 0x60000, (40, 0))]
                    if drm:
                        want.append(("drm_helper_hpd_irq_event", drm))
                    self.assertEqual([c[:3] if c[0] == "extcon_set_state_sync" else c[:2] for c in called[1:]], want)
                    # The state is cleared before anyone is told (detect reads it).
                    order = [t for t in trace if t[0] == "str" or t[0] in calls.values()]
                    self.assertLess(order.index(("str", DPTX + 0x1161, 0)),
                                    [i for i, t in enumerate(order) if t[0] == "extcon_set_state_sync"][0])
        # Without fix F there is no hook, and G1's cave is not written at all.
        out = self.fake(False, irq_lock=False)
        self.assertNotEqual(word(out, 0x24ae0), sprd_drm.DP_GONE_UNPLUG[0][2][0])

    def test_audio_refuses_without_clock(self):
        """G2 on the model: hw_params reaches dptx_audio_core_config (0x38be8) only while DisplayPort
        holds a clock (the encoder's or pd_event's flag) and the link is trained; otherwise it returns
        -ENODEV through its epilogue (0x38c88) with x19 restored, touching no register of the
        controller. shutdown and digital_mute go on (x8 the dptx, w9 0x1161, w1 kept) only while
        clocked; else they return (0x38b98, 0x38cec). The crash's case: both flags clear, trained 1."""
        out = self.fake(True)
        for enc in (0, 1):
            for pd in (0, 1):
                for trained in (0, 1):
                    clocked = bool(enc or pd)
                    mem = {ENC: enc, PD: pd, DPTX + 0x1161: trained, SP + 16: 0xabc}
                    regs = {"8": DP, "19": DPTX, "sp": SP}
                    pc, trace = run(self, out, 0x38bdc, {0x38be8, 0x38c88}, regs, mem, {})
                    self.assertFalse([t for t in trace if t[0] == "str"])
                    if clocked and trained:
                        self.assertEqual((pc, regs["19"]), (0x38be8, DPTX))
                    else:
                        self.assertEqual((pc, regs["0"], regs["19"]), (0x38c88, ENODEV, 0xabc))
                    mem = {ENC: enc, PD: pd, DP + 2984: DPTX}
                    for start, go, ret in ((0x38afc, 0x38b00, 0x38b98), (0x38ca0, 0x38ca4, 0x38cec)):
                        regs = {"8": DP, "9": 0x1161, "1": 1}
                        pc, _ = run(self, out, start, {go, ret}, regs, dict(mem), {})
                        if clocked:
                            self.assertEqual((pc, regs["8"], regs["9"], regs["1"]), (go, DPTX, 0x1161, 1))
                        else:
                            self.assertEqual(pc, ret)

    def elf(self, ko):
        """(relocations in .text {offset: symbol}, every reference into .text from any section,
        function symbols {name: (value, size)}) of the real module."""
        shoff, = struct.unpack_from("<Q", ko, 0x28)
        shnum, shstrndx = struct.unpack_from("<HH", ko, 0x3c)
        raw = [struct.unpack_from("<IIQQQQIIQQ", ko, shoff + 64 * i) for i in range(shnum)]

        def cstr(off):
            return ko[off:ko.index(b"\0", off)].decode()
        name = [cstr(raw[shstrndx][4] + s[0]) for s in raw]
        text, symtab = name.index(".text"), name.index(".symtab")
        names = raw[raw[symtab][6]][4]
        in_text, refs = {}, []
        for s in raw:
            if s[1] == 4:
                for j in range(s[5] // 24):
                    off, info, addend = struct.unpack_from("<QQq", ko, s[4] + 24 * j)
                    st_name, _, _, shndx, value, _ = struct.unpack_from(
                        "<IBBHQQ", ko, raw[symtab][4] + 24 * (info >> 32))
                    if name[s[7]] == ".text":
                        in_text[off] = cstr(names + st_name)
                    if shndx == text:
                        refs.append((name[s[7]], off, value + addend))
        funcs = {}
        for i in range(raw[symtab][5] // 24):
            st_name, info, _, shndx, value, size = struct.unpack_from("<IBBHQQ", ko, raw[symtab][4] + 24 * i)
            if shndx == text and info & 0xf == 2:
                funcs[cstr(names + st_name)] = (value, size)
        return in_text, refs, funcs, raw[text][5]

    def test_real_module(self):
        """In the real module: the stock code is what the comments say; the caves are in dpu_init.1724
        (sharkl5pro's display controller init, dead on the Cube) and nothing refers into them; no
        relocation, alternative or static key lands on a new word; and fix G changes exactly its words
        (and fix F's last one) against the modules before it, in every variant."""
        ko = self.stock()
        in_text, refs, funcs, text_size = self.elf(ko)

        def func_at(addr):
            return [f for f, (v, n) in funcs.items() if v <= addr < v + n][0]
        self.assertEqual({func_at(a) for a, _ in CAVES}, {"dpu_init.1724"})
        self.assertEqual((func_at(0x38afc), func_at(0x38bdc), func_at(0x38ca0)),
                         ("sprd_dp_audio_shutdown", "sprd_dp_audio_hw_params", "sprd_dp_audio_digital_mute"))
        self.assertEqual((func_at(0x37888), in_text[0x37888], in_text[0x37894], in_text[0x37924], in_text[0x38bec]),
                         ("dptx_threaded_irq", "extcon_set_state_sync", "drm_helper_hpd_irq_event", "mutex_unlock",
                          "dptx_audio_core_config"))
        text_of = {a: a64.disassemble(a, word(ko, a)) for a in (
            0x37588, 0x375f8, 0x375fc, 0x375f4, 0x3787c, 0x37884, 0x3788c, 0x37890,
            0x38af4, 0x38af8, 0x38afc, 0x38b98, 0x38bb4, 0x38bd8, 0x38bdc, 0x38be4, 0x38be8, 0x38c80, 0x38c84,
            0x38c98, 0x38c9c, 0x38ca0, 0x38cec, 0x8b1c)}
        self.assertEqual(text_of, {
            # The threaded handler's unplug path, which G1 follows.
            0x37588: "mov w8, #0x1156", 0x375f4: "str wzr, [x19, #3548]", 0x375f8: "strb wzr, [x23]",
            0x375fc: "strb wzr, [x23, #11]", 0x3787c: "ldr x0, [x19, #1840]", 0x37884: "mov w1, #0x28",
            0x3788c: "ldr x0, [x19, #48]", 0x37890: "cbz x0, 0x37898",
            # shutdown, hw_params, digital_mute.
            0x38af4: "mov w9, #0x1161", 0x38af8: "ldr x8, [x8, #16]", 0x38afc: "ldr x8, [x8, #2984]",
            0x38b98: "ret", 0x38bb4: "ldr x8, [x8, #16]", 0x38bd8: "ldr x19, [x8, #2984]",
            0x38bdc: "mov w8, #0x1161", 0x38be4: "cbz w8, 0x38c80", 0x38be8: "mov x0, x19",
            0x38c80: "ldr x19, [sp, #16]", 0x38c84: "mov w0, wzr", 0x38c98: "mov w9, #0x1161",
            0x38c9c: "ldr x8, [x8, #16]", 0x38ca0: "ldr x8, [x8, #2984]", 0x38cec: "mov w0, wzr",
            0x8b1c: "ldr w2, [sp, #16]"})
        self.assertEqual(word(ko, 0x38be0), 0x38686a68)       # ldrb w8, [x19, x8] (0x1161)
        self.assertEqual(word(ko, 0x38c88), 0xa8c27bfd)       # ldp x29, x30, [sp], #32
        self.assertFalse(sorted(hex(a) for a in SITES & set(in_text)))
        for section, off, value in refs:
            self.assertFalse(value & ~3 in SITES, (section, hex(off)))
            self.assertFalse(any(a <= value < b for a, b in CAVES), (section, hex(off)))
        for kw in ({}, {"irq_mask": False}, {"edid1440": False}, {"refresh": True}, {"wide": False}):
            for all_modes in (True, False):
                a = sprd_drm.patch_module(ko, all_modes, dp_gone=False, **kw)
                b = sprd_drm.patch_module(ko, all_modes, **kw)
                diff = {i - sprd_drm.TEXT_OFFSET for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]}
                self.assertEqual(diff, SITES | {HOOK_WORD}, (kw, all_modes))
                # No word outside dpu_init.1724 (dead itself: its own branches may land there) branches
                # into the caves.
                lo, n = funcs["dpu_init.1724"]
                for i in range(0, text_size, 4):
                    if i in SITES or i == HOOK_WORD or i in in_text or lo <= i < lo + n:
                        continue
                    t = branch_target(i, word(b, i))
                    if t is not None:
                        self.assertFalse(any(x <= t < y for x, y in CAVES), hex(i))

    def test_release_pins(self):
        """Every release pin has fix G: vendor_dlkm's (all_modes, EDID1440), recovery's plain one, EDID_1440=0's
        and the REFRESH test modules. Without it they are build 44 to 52's (PREGONE_SHA256). Fix G without
        fix F, and no fix G at all, have no pin: the build stops."""
        ko = self.stock()
        pre = sprd_drm.PREGONE_SHA256
        h = lambda **kw: hashlib.sha256(sprd_drm.patch_module(ko, **kw)).hexdigest()
        self.assertEqual(sprd_drm.RELEASE_SHA256, {True: h(all_modes=True), False: h(all_modes=False)})
        self.assertEqual(sprd_drm.TABLE1440_SHA256, h(all_modes=True, edid1440=False))
        self.assertEqual(sprd_drm.REFRESH_SHA256, h(all_modes=True, refresh=True))
        self.assertEqual(sprd_drm.REFRESH_TABLE1440_SHA256, h(all_modes=True, refresh=True, edid1440=False))
        self.assertEqual(pre, {"release": {True: h(all_modes=True, dp_gone=False), False: h(all_modes=False, dp_gone=False)},
                               "table1440": h(all_modes=True, edid1440=False, dp_gone=False),
                               "refresh": h(all_modes=True, refresh=True, dp_gone=False),
                               "refresh_table1440": h(all_modes=True, refresh=True, edid1440=False, dp_gone=False)})
        self.assertEqual(pre["release"], {True: vp.RELEASE_EDID1440_SHA256, False: vp.PLAIN_F_SHA256})
        for all_modes in (True, False):
            self.assertEqual(hashlib.sha256(sprd_drm.patch_release(ko, all_modes)).hexdigest(),
                             sprd_drm.RELEASE_SHA256[all_modes])
            for switch in ("DP_GONE", "IRQ_LOCK"):
                with mock.patch.object(sprd_drm, switch, False), self.assertRaises(SystemExit):
                    sprd_drm.patch_release(ko, all_modes)

    def test_docs(self):
        """README, build.sh and dp_dock_findings.md name fix G and the new pins."""
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        build = util.slurp(os.path.join(util.ROOT, "scripts", "build.sh"), text=True)
        findings = util.slurp(os.path.join(util.ROOT, "dp_dock_findings.md"), text=True)
        for pin in (sprd_drm.RELEASE_SHA256[True], sprd_drm.RELEASE_SHA256[False], sprd_drm.TABLE1440_SHA256):
            self.assertIn(pin[:8], readme)
            self.assertIn(pin[:8], build)
        self.assertIn("Fix G", findings)
        self.assertIn("DP_GONE", findings)
