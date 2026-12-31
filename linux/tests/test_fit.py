"""linux/tools/fit.py: the golden .its per device, the header, the read-back (D.4).

When mkimage, dtc and zstd are on PATH (GitHub's host tests), a FIT is also
built and read back; elsewhere those tests skip. The read-back is still covered
by FITs this file assembles itself with a small FDT writer, and by a stand-in
for zstd (fake_unpack).
"""
from __future__ import annotations

import glob
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from contextlib import redirect_stderr, redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tools"))

import fit  # noqa: E402

FIX = os.path.join(HERE, "fixtures", "fit")
DEVICES = sorted(glob.glob(os.path.join(FIX, "devices", "*.json")))
ZSTD = bytes((0x28, 0xB5, 0x2F, 0xFD))


# -- a tiny FDT writer, independent of fit.py's reader

def s(text):
    return text.encode() + b"\0"


def u32(*vals):
    return b"".join(struct.pack(">I", v) for v in vals)


def fdt(root):
    """root: (name, [(prop, bytes)], [children])."""
    strings = bytearray()
    offs = {}
    body = bytearray()

    def stroff(name):
        if name not in offs:
            offs[name] = len(strings)
            strings.extend(s(name))
        return offs[name]

    def pad():
        while len(body) % 4:
            body.append(0)

    def emit(node):
        name, props, children = node
        body.extend(u32(1) + s(name))
        pad()
        for k, v in props:
            body.extend(u32(3, len(v), stroff(k)) + v)
            pad()
        for c in children:
            emit(c)
        body.extend(u32(2))

    emit(root)
    body.extend(u32(9))
    off_struct = 40 + 16
    off_strings = off_struct + len(body)
    total = off_strings + len(strings)
    hdr = struct.pack(">10I", 0xD00DFEED, total, off_struct, off_strings, 40, 17, 16, 0,
                      len(strings), len(body))
    return hdr + bytes(16) + bytes(body) + bytes(strings)


DTB = fdt(("", [("compatible", s("anbernic,rg-arc-d"))], []))
FAM = fit.FAMILIES["rk3566"]
MIB = 1024 * 1024


def arm64_image(image_size=30 * MIB, length=4096):
    """An arm64 Image: image_size (with BSS) at 16, the magic at 56."""
    head = bytearray(64)
    head[16:24] = struct.pack("<Q", image_size)
    head[56:60] = b"ARMd"
    return bytes(head) + (b"kernel" * (length // 6 + 1))[:length - 64]


KERNEL = ZSTD + arm64_image()


def fake_unpack(data, _zstd):
    """Stands in for fit.unpack_zstd: here a "zstd frame" is the magic and the data as it is."""
    if not data.startswith(ZSTD):
        raise fit.FitError("zstd cannot unpack it: unsupported format")
    return data[4:]


class FakeZstd(unittest.TestCase):
    """No zstd needed: the FITs carry fake_unpack's frames."""

    def setUp(self):
        for name, new in (("unpack_zstd", fake_unpack), ("need_zstd", lambda override=None: "zstd")):
            p = mock.patch.object(fit, name, new)
            p.start()
            self.addCleanup(p.stop)

    def problems(self, **kw):
        return fit.verify_fit(fake_fit(**kw), FAM, "zstd")["problems"]


def fake_fit(*, compression="zstd", hash_node=False, bootargs=FAM["bootargs"],
             kernel=KERNEL, dtb=DTB, external=False, board=None, load=0x02000000,
             entry=0x02000000, arch="arm64", fdt_compression="none"):
    kprops = [("description", s("Linux kernel")), ("type", s("kernel")),
              ("arch", s(arch)), ("os", s("linux")), ("compression", s(compression)),
              ("load", u32(load)), ("entry", u32(entry))]
    fprops = [("type", s("flat_dt")), ("arch", s("arm64")), ("compression", s(fdt_compression))]
    if external:
        kprops.append(("data-offset", u32(0)))
        kprops.append(("data-size", u32(len(kernel))))
        pad = (-len(kernel)) % 4
        fprops.append(("data-offset", u32(len(kernel) + pad)))
        fprops.append(("data-size", u32(len(dtb))))
    else:
        kprops.insert(1, ("data", kernel))
        fprops.insert(0, ("data", dtb))
    kchildren = [("hash-1", [("algo", s("sha256"))], [])] if hash_node else []
    conf = [("kernel", s("kernel")), ("fdt", s("fdt"))]
    if bootargs is not None:
        conf.append(("bootargs", s(bootargs)))
    tree = ("", [("description", s("test")), ("#address-cells", u32(1))], [
        ("images", [], [("kernel", kprops, kchildren), ("fdt", fprops, [])]),
        ("configurations", [("default", s("conf"))], [("conf", conf, [])]),
    ] + ([("thimsy", [(k, s(v)) for k, v in board.items()], [])] if board else []))
    blob = fdt(tree)
    if external:
        blob += b"\0" * ((-len(blob)) % 4) + kernel + b"\0" * ((-len(kernel)) % 4) + dtb
    return blob


def run(argv):
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        rc = fit.main(argv)
    return rc, out.getvalue(), err.getvalue()


class GoldenTest(unittest.TestCase):
    def test_devices_present(self):
        names = [os.path.basename(p) for p in DEVICES]
        self.assertEqual(names, ["anbernic-rg-arc-d.json", "anbernic-rg-arc-s.json"])

    def test_its_matches_golden(self):
        for path in DEVICES:
            with open(path, encoding="utf-8") as f:
                dev = json.load(f)
            golden = os.path.join(FIX, "%s-%s.its" % (dev["family"], dev["id"]))
            with self.subTest(device=dev["id"]):
                cfg = fit.resolve(dev["family"], None, None, path)
                with open(golden, encoding="utf-8", newline="") as f:
                    want = f.read()
                self.assertEqual(fit.write_its(cfg), want)
                rc, out, _ = run(["its", "--family", dev["family"], "--device-json", path])
                self.assertEqual(rc, 0)
                self.assertEqual(out, want)

    def test_golden_content(self):
        for path in glob.glob(os.path.join(FIX, "*.its")):
            with open(path, encoding="utf-8") as f:
                text = f.read()
            with self.subTest(its=os.path.basename(path)):
                self.assertNotIn("hash", text)
                self.assertNotIn("signature", text)
                self.assertIn('compression = "zstd";', text)
                self.assertIn('data = /incbin/("Image.zst");', text)
                self.assertIn("load = <0x02000000>;", text)
                self.assertRegex(text, r'bootargs = "[^"]*init=/init[^"]*";')
                self.assertNotIn("root=", text)
                dtb = os.path.basename(path)[:-4] + ".dtb"
                self.assertIn('data = /incbin/("%s");' % dtb, text)

    def test_bootargs_rules(self):
        with self.assertRaisesRegex(fit.FitError, "root="):
            fit.resolve("rk3566", "x", "x.dtb", None, "root=/dev/mmcblk1p3")
        # The kernel takes the last init=.
        with self.assertRaisesRegex(fit.FitError, "no other init="):
            fit.resolve("rk3566", "x", "x.dtb", None, "init=/bin/sh")
        old = fit.FAMILIES["rk3566"]["bootargs"]
        try:
            fit.FAMILIES["rk3566"]["bootargs"] = "ro rootwait"
            with self.assertRaisesRegex(fit.FitError, "init=/init"):
                fit.resolve("rk3566", "x", "x.dtb", None)
        finally:
            fit.FAMILIES["rk3566"]["bootargs"] = old
        cfg = fit.resolve("rk3566", "x", "x.dtb", None, "console=ttyS2,1500000")
        self.assertTrue(cfg["bootargs"].endswith(" console=ttyS2,1500000"))
        self.assertIn('bootargs = "init=/init', fit.write_its(cfg))

    def test_bootargs_append_given_twice(self):
        # 25-boot-img.sh: a test card's words, then THIMSY_PANEL_CONSOLE's.
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "x.its")
            self.assertEqual(fit.main(["its", "--family", "rk3566", "--device", "x", "--dtb", "x.dtb",
                                       "--bootargs-append", "panic=30 a", "--bootargs-append", "b", "-o", out]), 0)
            with open(out, encoding="utf-8") as f:
                self.assertIn('bootargs = "%s panic=30 a b";' % fit.FAMILIES["rk3566"]["bootargs"], f.read())

    def test_usb_sound_cards_leave_the_devices_numbers(self):
        """A USB sound card that is there at power-on never takes the built-in or the HDMI card's
        number: the kernel's index mask refuses every number the board's device.json files give."""
        words = fit.FAMILIES["rk3566"]["bootargs"].split()
        masks = [int(n) for w in words if w.startswith("snd_usb_audio.index=")
                 for n in w.split("=", 1)[1].split(",")]
        self.assertTrue(masks)
        cards = set()
        for path in glob.glob(os.path.join(HERE, os.pardir, "board", "rk3566", "devices", "*.json")):
            with open(path, encoding="utf-8") as f:
                audio = json.load(f)["audio"]
            cards.update(audio[k] for k in ("card_index", "hdmi_card_index") if k in audio)
        self.assertTrue(cards)
        for mask in masks:
            self.assertLess(mask, 0)
            self.assertEqual([c for c in cards if mask >> c & 1], [])

    def test_a_root_that_is_never_found_ends_in_a_restart(self):
        """BOOT-1S 1.8: the wait for the root has a limit (an update's trial then falls back), and the
        kernel restarts after the panic that follows."""
        words = fit.FAMILIES["rk3566"]["bootargs"].split()
        waits = [w for w in words if w.startswith("rootwait")]
        self.assertEqual(waits, ["rootwait=15"])   # seconds; a bare rootwait waits for ever
        self.assertFalse([w for w in words if w.startswith("panic=")])   # boot.cmd's, on a trial
        frag = os.path.join(HERE, os.pardir, "board", "rk3566", "linux.d", "00-base.fragment")
        with open(frag, encoding="utf-8") as f:
            self.assertIn("\nCONFIG_PANIC_TIMEOUT=1\n", f.read())

    def test_memory_is_cleared_when_given_out_and_not_when_freed(self):
        """BOOT-1S 1.1: init_on_free=0, and nothing turns init_on_alloc off, which the kernel's config has on."""
        words = fit.FAMILIES["rk3566"]["bootargs"].split()
        self.assertEqual([w for w in words if w.startswith("init_on_")], ["init_on_free=0"])
        base = os.path.join(HERE, os.pardir, "gpl", "generated", "rk3566", "linux", "config")
        with open(base, encoding="utf-8") as f:
            self.assertIn("\nCONFIG_INIT_ON_ALLOC_DEFAULT_ON=y\n", f.read())

    def test_the_rg_arcs_panel_waits_once_at_a_restart(self):
        """CU-RESTART-4: the data sheet's one wait; =0 would be outside it."""
        words = fit.FAMILIES["rk3566"]["bootargs"].split()
        self.assertEqual([w for w in words if "rg_arc_" in w], ["panel_sitronix_st7701.rg_arc_restart_off_ms=120"])

    def test_only_the_touchscreen_probes_beside_the_others(self):
        """BOOT-1500: the drivers whose numbers our files name (card0, mmcblk1, sound cards) keep their
        order, so the list holds the touchscreen's driver alone, once."""
        words = fit.FAMILIES["rk3566"]["bootargs"].split()
        self.assertEqual([w for w in words if "async_probe" in w], ["driver_async_probe=Goodix-TS"])
        base = os.path.join(HERE, os.pardir, "gpl", "generated", "rk3566", "linux", "config")
        with open(base, encoding="utf-8") as f:
            self.assertIn("\nCONFIG_TOUCHSCREEN_GOODIX=y\n", f.read())
        # A module since BOOT-1S 1.3 (late-drivers.fragment), where the word changes nothing: modprobe waits
        # for the probe all the same. It is for the way back, the driver built in.

    def test_board_device_jsons(self):
        """Every board device.json with a DTB resolves; the FIT names the DTB without its
        directory, and the command line still overrides the JSON."""
        board = os.path.join(HERE, os.pardir, "board")
        seen = 0
        for path in sorted(glob.glob(os.path.join(board, "*", "devices", "*.json"))):
            with open(path, encoding="utf-8") as f:
                dev = json.load(f)
            if dev.get("family") not in fit.FAMILIES or not dev.get("dtb"):
                continue
            with self.subTest(device=dev["id"]):
                cfg = fit.resolve(dev["family"], None, None, path)
                self.assertEqual(cfg["device"], dev["id"])
                self.assertEqual(cfg["dtb"], os.path.basename(dev["dtb"]))
                self.assertIn('data = /incbin/("%s");' % cfg["dtb"], fit.write_its(cfg))
                seen += 1
        self.assertGreaterEqual(seen, 2)
        cfg = fit.resolve("rk3566", "other", "o.dtb", DEVICES[0])
        self.assertEqual((cfg["device"], cfg["dtb"]), ("other", "o.dtb"))

    def test_resolve_refusals(self):
        with self.assertRaisesRegex(fit.FitError, "-kernel"):
            fit.resolve("qemu-aarch64-virt", "x", "x.dtb", None)
        with self.assertRaisesRegex(fit.FitError, "unknown family"):
            fit.resolve("h700", "x", "x.dtb", None)
        with self.assertRaisesRegex(fit.FitError, "file name ending .dtb"):
            fit.resolve("rk3566", "x", "dts/x.dtb", None)
        with self.assertRaisesRegex(fit.FitError, "need a device"):
            fit.resolve("rk3566", None, None, None)
        d = tempfile.mkdtemp(prefix="fit")
        try:
            p = os.path.join(d, "dev.json")
            with open(p, "w", encoding="utf-8") as f:
                json.dump({"id": "x", "family": "h700", "dtb": "rockchip/x.dtb"}, f)
            with self.assertRaisesRegex(fit.FitError, "family"):
                fit.resolve("rk3566", None, None, p)
            for bad, text in (({"family": "rk3566", "dtb": "rockchip/x.dtb"}, '"id"'),
                              ({"device": "x", "family": "rk3566", "dtb": "rockchip/x.dtb"}, '"id"'),
                              ({"id": "x", "family": "rk3566", "dtb": None}, "no FIT"),
                              ({"id": "x", "family": "rk3566", "dtb": "x.dtb"}, "<vendor>/<name>.dtb"),
                              ({"id": "x", "family": "rk3566", "dtb": "a/b/x.dtb"}, "<vendor>/<name>.dtb")):
                with open(p, "w", encoding="utf-8") as f:
                    json.dump(bad, f)
                with self.subTest(json=bad), self.assertRaisesRegex(fit.FitError, text):
                    fit.resolve("rk3566", None, None, p)
            rc, _, err = run(["its", "--family", "qemu-aarch64-virt", "--device", "x",
                              "--dtb", "x.dtb"])
            self.assertEqual(rc, 2)
            self.assertIn("no FIT", err)
        finally:
            shutil.rmtree(d)


# A start system: an EROFS by its superblock's magic, longer than the seven sectors before 4 KiB.
START = bytes(1024) + struct.pack("<I", 0xE0F5E1E2) + b"start system" * 500


class HeaderTest(unittest.TestCase):
    def test_layout(self):
        h = fit.make_header(1000, b"THIMSFIT")
        self.assertEqual(len(h), 512)
        self.assertEqual(h[:8], b"THIMSFIT")
        self.assertEqual(struct.unpack_from("<I", h, 8)[0], 2)  # 1000 bytes -> 2 sectors
        self.assertEqual(h[12:], struct.pack("<I", 1) + bytes(496))
        self.assertEqual(fit.parse_header(h), (b"THIMSFIT", 2, 1, 0))
        self.assertEqual(struct.unpack_from("<I", fit.make_header(512, b"THIMSFIT"), 8)[0], 1)

    def test_flipbase_magic_words(self):
        # FlipBase's script compares *0xc000000 with 3533594d and *0xc000004
        # with 54494635: the bytes "MY355FIT", read as little-endian u32s.
        self.assertEqual(fit.magic_words(b"MY355FIT"), ["3533594d", "54494635"])
        self.assertEqual(fit.magic_words(b"THIMSFIT"), ["4d494854", "54494653"])

    def test_bad_magic_length(self):
        with self.assertRaises(fit.FitError):
            fit.make_header(10, b"SHORT")

    def test_wrap_pads_to_sectors(self):
        blob = fit.wrap(b"x" * 700, b"THIMSFIT")
        self.assertEqual(len(blob), 512 + 1024)
        self.assertEqual(blob[512:1212], b"x" * 700)

    def test_the_start_system_lies_under_the_header(self):
        blob = fit.wrap(b"x" * 700, b"THIMSFIT", START)
        self.assertEqual(fit.parse_header(blob), (b"THIMSFIT", 2, 8192, len(START)))
        self.assertEqual(blob[512:len(START)], START[512:])      # its superblock at 1024 and all behind it
        self.assertEqual(blob[len(START):4 * MIB], bytes(4 * MIB - len(START)))
        self.assertEqual(blob[4 * MIB:4 * MIB + 700], b"x" * 700)
        self.assertEqual(len(blob), 4 * MIB + 1024)

    def test_a_header_that_cannot_be(self):
        good = fit.wrap(b"x" * 700, b"THIMSFIT", START)[:512]
        for at, value in ((12, 0), (12, 7), (16, 4 * MIB + 1), (20, 1), (508, 1)):
            with self.subTest(at=at, value=value), self.assertRaises(fit.FitError):
                fit.parse_header(good[:at] + struct.pack("<I", value) + good[at + 4:])

    def test_what_is_no_start_system(self):
        self.assertEqual(fit.start_problems(START), [])
        for bad in (b"", bytes(5000), START[:1024] + b"x" + START[1025:], b"x" + START[1:],
                    START.ljust(4 * MIB + 1, b"\0")):
            with self.subTest(len(bad)):
                self.assertEqual(len(fit.start_problems(bad)), 1)


class ReadBackTest(FakeZstd):
    def test_good_fit(self):
        res = fit.verify_fit(fake_fit(), FAM, "zstd", expect_kernel=KERNEL, expect_dtb=DTB)
        self.assertEqual(res["problems"], [])
        self.assertEqual(res["kernel"]["compression"], "zstd")
        self.assertEqual(res["kernel"]["load"], 0x02000000)
        self.assertEqual(res["kernel"]["image_size"], 30 * MIB)
        self.assertEqual(res["bootargs"], FAM["bootargs"])

    def test_external_data(self):
        res = fit.verify_fit(fake_fit(external=True), FAM, "zstd", expect_kernel=KERNEL, expect_dtb=DTB)
        self.assertEqual(res["problems"], [])

    def test_hash_node_refused(self):
        self.assertTrue(any("hash" in p for p in self.problems(hash_node=True)))

    def test_gzip_refused(self):
        self.assertTrue(any("not zstd" in p for p in self.problems(compression="gzip")))

    def test_missing_bootargs(self):
        self.assertTrue(any("bootargs" in p for p in self.problems(bootargs=None)))

    def test_what_is_not_the_familys(self):
        """Each of these starts nothing, or something else, on the family's devices."""
        for kw, text in (({"load": 0}, "load address is 0x00000000"),
                         ({"entry": 0x02080000}, "entry address is 0x02080000"),
                         ({"arch": "arm"}, "arch is 'arm'"),
                         ({"fdt_compression": "gzip"}, "fdt compression"),
                         ({"bootargs": "init=/init ro"}, "do not start with the family's"),
                         ({"bootargs": FAM["bootargs"] + " init=/bin/sh"}, "no other init="),
                         ({"bootargs": FAM["bootargs"] + " root=/dev/mmcblk0p1"}, "root=")):
            with self.subTest(kw):
                got = self.problems(**kw)
                self.assertEqual(len(got), 1, got)
                self.assertIn(text, got[0])
        self.assertEqual(self.problems(bootargs=FAM["bootargs"] + " console=ttyS2,1500000"), [])

    def test_dtb_cut_short(self):
        got = self.problems(dtb=DTB[:-8])
        self.assertEqual(len(got), 1, got)
        self.assertIn("not a whole device tree blob", got[0])

    def test_kernel_that_is_no_kernel(self):
        for kernel, text in ((b"\x1f\x8b" + bytes(80), "cannot unpack"),
                             (ZSTD, "not an arm64 Image"),              # an empty file, compressed
                             (ZSTD + bytes(4096), "not an arm64 Image")):
            with self.subTest(text=text, size=len(kernel)):
                got = self.problems(kernel=kernel)
                self.assertEqual(len(got), 1, got)
                self.assertIn(text, got[0])

    def test_kernel_larger_than_bootm_takes(self):
        fam = dict(FAM, bootm_len=4095)
        got = fit.verify_fit(fake_fit(), fam, "zstd")["problems"]
        self.assertEqual(len(got), 1, got)
        self.assertIn("CONFIG_SYS_BOOTM_LEN", got[0])
        self.assertEqual(fit.verify_fit(fake_fit(), dict(FAM, bootm_len=4096), "zstd")["problems"], [])

    def test_kernel_whose_memory_reaches_the_fit(self):
        """The size in the Image's header, BSS included, counts, not the file's."""
        img = fit.wrap(fake_fit(kernel=ZSTD + arm64_image(image_size=129 * MIB)), FAM["magic"])
        got = fit.check_boot_img(img, "rk3566", "zstd")["problems"]
        self.assertEqual(len(got), 1, got)
        self.assertIn("over the FIT", got[0])

    def test_wrap_refuses_what_is_no_boot_fit(self):
        d = tempfile.mkdtemp(prefix="fit")
        self.addCleanup(shutil.rmtree, d)
        raw, img = os.path.join(d, "boot.itb"), os.path.join(d, "boot.img")
        for blob in (DTB, fake_fit(load=0)):
            with open(raw, "wb") as f:
                f.write(blob)
            rc, _, _ = run(["wrap", "--family", "rk3566", raw, img])
            self.assertEqual(rc, 1)
            self.assertFalse(os.path.exists(img))

    def test_wrong_kernel(self):
        res = fit.verify_fit(fake_fit(), FAM, "zstd", expect_kernel=KERNEL + b"!")
        self.assertTrue(any("kernel data differs" in p for p in res["problems"]))

    def test_not_fdt(self):
        with self.assertRaises(fit.FitError):
            fit.verify_fit(b"\0" * 64, FAM, "zstd")

    def test_check_boot_img(self):
        d = tempfile.mkdtemp(prefix="fit")
        try:
            img = os.path.join(d, "boot.img")
            with open(img, "wb") as f:
                f.write(fit.wrap(fake_fit(), b"THIMSFIT", START))
            rc, out, _ = run(["check", "--family", "rk3566", "--json", img])
            self.assertEqual(rc, 0, out)
            data = json.loads(out)
            self.assertEqual(data["header"]["start"], len(START))
            self.assertEqual(data["header"]["magic"], "THIMSFIT")
            self.assertEqual(data["fdt"]["size"], len(DTB))

            with open(img, "wb") as f:
                f.write(fit.wrap(fake_fit(), b"MY355FIT"))
            rc, out, _ = run(["check", "--family", "rk3566", img])
            self.assertEqual(rc, 1)
            self.assertIn("header magic", out)

            blob = bytearray(fit.wrap(fake_fit(), b"THIMSFIT"))
            blob[8:12] = struct.pack("<I", 1)   # too few sectors
            with open(img, "wb") as f:
                f.write(blob)
            rc, _, _ = run(["check", "--family", "rk3566", img])
            self.assertEqual(rc, 1)

            raw = os.path.join(d, "boot.itb")
            with open(raw, "wb") as f:
                f.write(fake_fit())
            rc, _, _ = run(["wrap", "--family", "rk3566", raw, img])
            self.assertEqual(rc, 0)
            rc, _, _ = run(["check", "--family", "rk3566", img])
            self.assertEqual(rc, 0)
        finally:
            shutil.rmtree(d)


class WordsTest(FakeZstd):
    """fit.py words: a test card's words, without a build (CU-RESTART-2)."""
    WORDS = ["panel_sitronix_st7701.rg_arc_restart_off_ms=0", "panel_sitronix_st7701.rg_arc_short_waits=1"]
    BOARD = {"device": "anbernic-rg-arc-d", "model": "Anbernic RG ARC-D",
             "fdtfile": "rockchip/rk3566-anbernic-rg-arc-d.dtb", "enforced": "0"}

    def words(self, blob, *words):
        with tempfile.TemporaryDirectory() as d:
            old, new = os.path.join(d, "boot.img"), os.path.join(d, "new.img")
            with open(old, "wb") as f:
                f.write(blob)
            rc, out, err = run(["words", "--family", "rk3566", old, new, *words])
            if not os.path.exists(new):
                return rc, out + err, None
            with open(new, "rb") as f:
                return rc, out + err, f.read()

    def test_only_the_command_line_changes(self):
        before = fit.wrap(fake_fit(board=self.BOARD), b"THIMSFIT", START)
        rc, out, after = self.words(before, *self.WORDS)
        self.assertEqual(rc, 0, out)
        a, b = (fit.check_boot_img(x, "rk3566", "zstd") for x in (before, after))
        self.assertEqual(b["bootargs"], " ".join([FAM["bootargs"]] + self.WORDS))
        self.assertTrue(b["ok"], b["problems"])
        for key in ("kernel", "fdt", "board"):
            self.assertEqual(a[key], b[key], key)
        first = fit.START_ROOM
        self.assertEqual(before[fit.SECTOR:first], after[fit.SECTOR:first])     # the start system
        root, _total = fit.read_fdt(after[first:])
        images = root.children["images"].children
        self.assertEqual((images["kernel"].props["data"], images["fdt"].props["data"]), (KERNEL, DTB))

    def test_every_length_of_the_line(self):
        for n in range(1, 9):
            rc, out, after = self.words(fit.wrap(fake_fit(), b"THIMSFIT", START), "x" * n)
            self.assertEqual(rc, 0, out)
            self.assertTrue(fit.check_boot_img(after, "rk3566", "zstd")["bootargs"].endswith(" " + "x" * n))

    def test_twice(self):
        _rc, _out, once = self.words(fit.wrap(fake_fit(), b"THIMSFIT", START), "a.b=1")
        rc, out, twice = self.words(once, "a.b=2")
        self.assertEqual(rc, 0, out)
        self.assertTrue(fit.check_boot_img(twice, "rk3566", "zstd")["bootargs"].endswith(" a.b=1 a.b=2"))

    def test_refusals_write_nothing(self):
        good = fit.wrap(fake_fit(), b"THIMSFIT", START)
        for blob, word in ((good, "root=/dev/mmcblk0p1"), (good, "init=/bin/sh"), (good, "two words"), (good, ""),
                           (fit.wrap(fake_fit(bootargs=None), b"THIMSFIT", START), "a=1"),
                           (fit.wrap(fake_fit(external=True), b"THIMSFIT", START), "a=1")):
            rc, out, after = self.words(blob, word)
            self.assertNotEqual(rc, 0, out)
            self.assertIsNone(after)


class MapTest(unittest.TestCase):
    cfg = fit.FAMILIES["rk3566"]

    def test_fits(self):
        self.assertEqual(fit.check_map(self.cfg, fit_len=20 * 1024 * 1024,
                                       kernel_size=60 * 1024 * 1024), [])

    def test_fit_over_header(self):
        p = fit.check_map(self.cfg, fit_len=33 * 1024 * 1024, kernel_size=None)
        self.assertTrue(any("before the header" in x for x in p), p)

    def test_kernel_over_fit(self):
        p = fit.check_map(self.cfg, fit_len=1024, kernel_size=129 * 1024 * 1024)
        self.assertTrue(any("decompresses" in x for x in p), p)

    def test_sizes_from_headers(self):
        self.assertEqual(fit.arm64_image_size(arm64_image()), 30 * MIB)
        self.assertIsNone(fit.arm64_image_size(bytes(64)))

    def test_uboot_takes_what_the_tool_lets_through(self):
        frag = os.path.join(os.path.dirname(HERE), "board", "rk3566", "uboot", "uboot.fragment")
        with open(frag, encoding="utf-8") as f:
            self.assertIn("CONFIG_SYS_BOOTM_LEN=0x%x\n" % self.cfg["bootm_len"], f.read())

    def test_uboot_can_unpack_the_kernel(self):
        """The board's U-Boot is built with the decoder for the compression the .its names: mainline's
        defconfig has none for zstd, and bootm then refuses every kernel."""
        its = fit.write_its(fit.resolve("rk3566", "x", "x.dtb", None))
        kernel = its[its.index("\t\tkernel {"):its.index("\t\tfdt {")]
        option = {'compression = "zstd";': "CONFIG_ZSTD=y"}
        want = [option[line.strip()] for line in kernel.splitlines() if "compression" in line]
        self.assertEqual(len(want), 1)
        frag = os.path.join(os.path.dirname(HERE), "board", "rk3566", "uboot", "uboot.fragment")
        with open(frag, encoding="utf-8") as f:
            self.assertIn(want[0], f.read().splitlines())


BOARD_ID = os.path.join(os.path.dirname(HERE), "board", "rk3566", "devices", "anbernic-rg-arc-d.board-id")
BOARD = {"device": "anbernic-rg-arc-d", "model": "Anbernic RG ARC-D",
         "fdtfile": "rockchip/rk3566-anbernic-rg-arc-d.dtb", "enforced": "0"}


class BoardNodeTest(FakeZstd):
    """The FIT's /thimsy node, which boot.cmd's board check reads (CU-W40-D16-3)."""

    def setUp(self):
        super().setUp()
        self.tmp = tempfile.mkdtemp(prefix="fitboard")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def board_id(self, **over):
        keys = {"BOARD_ID_DEVICE": "anbernic-rg-arc-d", "BOARD_ID_MODEL": "Anbernic RG ARC-D",
                "BOARD_ID_ENFORCED": "0", "BOARD_ID_KNOWN": "1",
                "BOARD_ID_UBOOT_FDTFILE": "rockchip/rk3566-anbernic-rg-arc-d.dtb"}
        keys.update(over)
        path = os.path.join(self.tmp, "x.board-id")
        with open(path, "w", encoding="utf-8") as f:
            f.write("# a comment\n" + "".join("%s=%s\n" % kv for kv in keys.items() if kv[1] is not None))
        return path

    def test_catalogs_board_id_gives_the_node(self):
        self.assertEqual(fit.read_board_id(BOARD_ID, "anbernic-rg-arc-d"), BOARD)

    def test_its_carries_the_node(self):
        cfg = fit.with_board(fit.resolve("rk3566", "anbernic-rg-arc-d", "rk3566-anbernic-rg-arc-d.dtb",
                                         None), BOARD_ID)
        its = fit.write_its(cfg)
        self.assertIn("\tthimsy {\n", its)
        for k, v in BOARD.items():
            self.assertIn('\t\t%s = "%s";' % (k, v), its)
        # Without --board-id the .its is the golden one: no node.
        plain = fit.write_its(fit.resolve("rk3566", "anbernic-rg-arc-d", "rk3566-anbernic-rg-arc-d.dtb", None))
        self.assertNotIn("thimsy {", plain)
        rc, out, err = run(["its", "--family", "rk3566", "--device", "anbernic-rg-arc-d",
                            "--dtb", "rk3566-anbernic-rg-arc-d.dtb", "--board-id", BOARD_ID])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.rstrip("\n"), its.rstrip("\n"))

    def test_read_back(self):
        self.assertIsNone(fit.verify_fit(fake_fit(), FAM, "zstd")["board"])
        res = fit.verify_fit(fake_fit(board=BOARD), FAM, "zstd")
        self.assertEqual(res["problems"], [])
        self.assertEqual(res["board"], BOARD)
        img = fit.check_boot_img(fit.wrap(fake_fit(board=BOARD), fit.FAMILIES["rk3566"]["magic"]), "rk3566",
                                 "zstd")
        self.assertEqual(img["board"], BOARD)

    def test_enforced_and_model_default(self):
        got = fit.read_board_id(self.board_id(BOARD_ID_ENFORCED="1", BOARD_ID_MODEL=None),
                                "anbernic-rg-arc-d")
        self.assertEqual(got["enforced"], "1")
        self.assertEqual(got["model"], "anbernic-rg-arc-d")

    def test_unknown_identity_checks_nothing(self):
        self.assertIsNone(fit.read_board_id(self.board_id(BOARD_ID_KNOWN="0"), "anbernic-rg-arc-d"))
        self.assertIsNone(fit.read_board_id(self.board_id(BOARD_ID_UBOOT_FDTFILE=None),
                                            "anbernic-rg-arc-d"))

    def test_refusals(self):
        for over, dev in (({}, "anbernic-rg-arc-s"),
                          ({"BOARD_ID_UBOOT_FDTFILE": "rk3566-anbernic-rg-arc-d.dtb"}, "anbernic-rg-arc-d"),
                          ({"BOARD_ID_UBOOT_FDTFILE": "rockchip/a;poweroff.dtb"}, "anbernic-rg-arc-d"),
                          ({"BOARD_ID_ENFORCED": "yes"}, "anbernic-rg-arc-d"),
                          ({"BOARD_ID_MODEL": 'RG "ARC"'}, "anbernic-rg-arc-d"),
                          ({"BOARD_ID_MODEL": "RG ${x}"}, "anbernic-rg-arc-d"),
                          ({"BOARD_ID_MODEL": "RG; reset"}, "anbernic-rg-arc-d")):
            with self.subTest(over=over, dev=dev):
                with self.assertRaises(fit.FitError):
                    fit.read_board_id(self.board_id(**over), dev)
        path = os.path.join(self.tmp, "bad.board-id")
        with open(path, "w", encoding="utf-8") as f:
            f.write("BOARD_ID_DEVICE\n")
        with self.assertRaises(fit.FitError):
            fit.read_board_id(path, "anbernic-rg-arc-d")


class BuildTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="fitbuild")
        self.kernel = os.path.join(self.tmp, "Image.zst.in")
        self.dtb = os.path.join(self.tmp, "in.dtb")
        with open(self.kernel, "wb") as f:
            f.write(KERNEL)
        with open(self.dtb, "wb") as f:
            f.write(DTB)
        self.start = os.path.join(self.tmp, "start.erofs")
        with open(self.start, "wb") as f:
            f.write(START)
        self.out = os.path.join(self.tmp, "out")
        self.dev = DEVICES[0]

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def build(self, *extra, kernel=None):
        return run(["build", "--family", "rk3566", "--device-json", self.dev,
                    "--kernel", kernel or self.kernel, "--dtb-file", self.dtb, "--start", self.start,
                    "--out-dir", self.out] + list(extra))

    def test_its_only_without_mkimage(self):
        rc, _, err = self.build("--mkimage", "none", "--zstd", "none", "--its-only")
        self.assertEqual(rc, 0, err)
        with open(os.path.join(self.out, "boot.its"), encoding="utf-8") as f:
            its = f.read()
        with open(os.path.join(FIX, "rk3566-anbernic-rg-arc-d.its"), encoding="utf-8") as f:
            self.assertEqual(its, f.read())
        with open(os.path.join(self.out, "Image.zst"), "rb") as f:
            self.assertEqual(f.read(), KERNEL)
        self.assertTrue(os.path.isfile(os.path.join(self.out, "rk3566-anbernic-rg-arc-d.dtb")))

    def test_missing_mkimage_is_exit_3(self):
        rc, _, err = self.build("--mkimage", "none", "--zstd", "none")
        self.assertEqual(rc, 3)
        self.assertIn("mkimage", err)

    def test_raw_kernel_without_zstd_is_exit_3(self):
        raw = os.path.join(self.tmp, "Image")
        with open(raw, "wb") as f:
            f.write(b"\0" * 128)
        rc, _, err = self.build("--mkimage", "none", "--zstd", "none", "--its-only", kernel=raw)
        self.assertEqual(rc, 3)
        self.assertIn("zstd", err)

    @unittest.skipUnless(all(map(shutil.which, ("mkimage", "dtc", "zstd"))),
                         "mkimage, dtc and zstd are not all on PATH")
    def test_mkimage_build_reads_back(self):
        raw = os.path.join(self.tmp, "Image")
        with open(raw, "wb") as f:
            f.write(arm64_image())
        rc, out, err = self.build(kernel=raw)
        self.assertEqual(rc, 0, out + err)
        img = os.path.join(self.out, "boot.img")
        rc, out, err = run(["check", "--family", "rk3566", "--json", img])
        self.assertEqual(rc, 0, out + err)
        res = json.loads(out)
        self.assertEqual(res["fdt"]["size"], len(DTB))
        self.assertEqual(res["kernel"]["image_size"], 30 * MIB)
        self.assertEqual(res["header"]["start"], len(START))
        # A start system that is none, or a DTB cut short by a bad copy: no boot.img.
        os.remove(img)
        rc, out, _ = self.build("--start", self.dtb, kernel=raw)
        self.assertEqual(rc, 1)
        self.assertIn("no EROFS", out)
        self.assertFalse(os.path.exists(img))
        with open(self.dtb, "wb") as f:
            f.write(DTB[:-8])
        rc, out, _ = self.build(kernel=raw)
        self.assertEqual(rc, 1)
        self.assertIn("not a whole device tree blob", out)
        self.assertFalse(os.path.exists(img))

    @unittest.skipUnless(shutil.which("zstd"), "zstd is not on PATH")
    def test_real_zstd_frames(self):
        """kbuild makes Image.zst through a pipe, so its frame records no size."""
        zstd = shutil.which("zstd")
        image = arm64_image(image_size=30 * MIB, length=300000)
        frame = subprocess.run([zstd, "-q", "-c"], input=image, stdout=subprocess.PIPE, check=True).stdout
        self.assertEqual(fit.kernel_problems(frame, FAM, zstd), ([], 30 * MIB))
        for cut in (4, len(frame) // 2, len(frame) - 1):
            with self.subTest(cut=cut):
                problems, size = fit.kernel_problems(frame[:cut], FAM, zstd)
                self.assertIsNone(size)
                self.assertEqual(len(problems), 1)
                self.assertIn("cannot unpack", problems[0])


if __name__ == "__main__":
    unittest.main()
