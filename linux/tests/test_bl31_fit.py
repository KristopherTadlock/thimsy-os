"""linux/tools/bl31_fit.py: a unit's own BL31 put into the card's U-Boot FIT (decision 18,
catch-up package DEEPSLEEP).

The FITs here are made by a small FDT writer of this file's own, independent of the tool's, in
the three data layouts U-Boot's mkimage writes: data-offset (mkimage -E), data-position
(mkimage -E -p, binman's fit,external-offset) and embedded data.
"""
from __future__ import annotations

import hashlib
import importlib.util
import io
import json
import os
import struct
import sys
import tempfile
import unittest
import zlib
from contextlib import redirect_stderr, redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tools"))

import bl31_fit  # noqa: E402


# -- an FDT writer independent of bl31_fit's

def cstr(text):
    return text.encode() + b"\0"


def be32(*vals):
    return b"".join(struct.pack(">I", v) for v in vals)


def write_fdt(root):
    """root: (name, [(prop, bytes)], [children]); version 17, no reservations."""
    strings = bytearray()
    offs = {}
    body = bytearray()

    def stroff(name):
        if name not in offs:
            offs[name] = len(strings)
            strings.extend(cstr(name))
        return offs[name]

    def pad():
        while len(body) % 4:
            body.append(0)

    def emit(node):
        name, props, children = node
        body.extend(be32(1) + cstr(name))
        pad()
        for k, v in props:
            body.extend(be32(3, len(v), stroff(k)) + v)
            pad()
        for c in children:
            emit(c)
        body.extend(be32(2))

    emit(root)
    body.extend(be32(9))
    off_rsv = 40
    off_struct = off_rsv + 16
    off_strings = off_struct + len(body)
    total = off_strings + len(strings)
    hdr = be32(0xD00DFEED, total, off_struct, off_strings, off_rsv, 17, 16, 0, len(strings), len(body))
    return hdr + bytes(16) + bytes(body) + bytes(strings)


def sha256_node(data):
    return ("hash", [("algo", cstr("sha256")), ("value", hashlib.sha256(data).digest())], [])


def crc_node(data):
    return ("hash-1", [("algo", cstr("crc32")), ("value", be32(zlib.crc32(data) & 0xFFFFFFFF))], [])


UBOOT = bytes(range(256)) * 40
UBOOT_DTB = b"\xd0\x0d\xfe\xed" + b"dtb!" * 300
RKBIN = [(0x40000, b"\x11" * 3000), (0xFDCC1000, b"\x22" * 700), (0xFDCCE000, b"\x33" * 200)]
TEE = b"\x44" * 1500


def make_fit(mode, atf=RKBIN, with_tee=False, signed="", loadables=None):
    """A Rockchip-style U-Boot FIT: uboot, atf-1..N, [tee], fdt-1 (binman's order)."""
    imgs = [("uboot", "u-boot", "U-Boot", 0x00A00000, UBOOT)]
    for i, (load, data) in enumerate(atf, 1):
        imgs.append(("atf-%d" % i, "arm-trusted-firmware", "ARM Trusted Firmware", load, data))
    if with_tee:
        imgs.append(("tee", "tee", "OP-TEE", 0x08400000, TEE))
    imgs.append(("fdt-1", None, "U-Boot dtb", None, UBOOT_DTB))

    datas = []
    nodes = []
    for name, os_, desc, load, data in imgs:
        props = [("description", cstr(desc)), ("type", cstr("flat_dt" if os_ is None else "firmware"))]
        if os_ is not None:
            props += [("arch", cstr("arm64")), ("os", cstr(os_)), ("compression", cstr("none"))]
        else:
            props += [("compression", cstr("none"))]
        if mode == "embedded":
            props.append(("data", data))
        else:
            props.append(("data-size", be32(len(data))))
            props.append(("PLACE", be32(0)))
        if load is not None:
            props += [("load", be32(load))]
            if os_ == "arm-trusted-firmware":
                props += [("entry", be32(0x40000))]
        children = [sha256_node(data)] if name != "fdt-1" else [crc_node(data)]
        if signed and name == "uboot":
            children.append((signed, [("algo", cstr("sha256,rsa2048"))], []))
        nodes.append([name, props, children])
        datas.append(data)
    if loadables is None:
        loadables = ["uboot"] + ["atf-%d" % i for i in range(2, len(atf) + 1)] + (["tee"] if with_tee else [])
    cfg = ("config-1", [("description", cstr("rk3566-anbernic-rgxx3")),
                        ("firmware", cstr("atf-1")),
                        ("loadables", b"".join(cstr(x) for x in loadables)),
                        ("fdt", cstr("fdt-1"))], [])
    configs = ("configurations", [("default", cstr("config-1"))], [cfg])

    def tree():
        images = ("images", [], [tuple(n) for n in nodes])
        return ("", [("description", cstr("FIT image for U-Boot with bl31 (TF-A)")),
                     ("#address-cells", be32(1))], [images, configs])

    if mode == "embedded":
        return write_fdt(tree())
    # Two passes: placeholders first to learn the FDT's size, then the real offsets.
    fdt = write_fdt(tree())
    base = (len(fdt) + 3) & ~3 if mode == "offset" else 0x1000
    blob_data = bytearray()
    for node, data in zip(nodes, datas):
        off = len(blob_data)
        blob_data.extend(data)
        while len(blob_data) % 4:
            blob_data.append(0)
        prop = "data-offset" if mode == "offset" else "data-position"
        node[1] = [(prop if k == "PLACE" else k, (be32(off) if mode == "offset" else be32(base + off))
                    if k == "PLACE" else v) for k, v in node[1]]
    fdt = write_fdt(tree())
    if mode == "offset":
        return fdt + bytes(((len(fdt) + 3) & ~3) - len(fdt)) + bytes(blob_data)
    assert len(fdt) <= base
    return fdt + bytes(base - len(fdt)) + bytes(blob_data)


def make_elf(segments, entry):
    """An AArch64 ELF64 with one PT_LOAD per (paddr, bytes) and a zero-size PT_LOAD (bss)."""
    phnum = len(segments) + 1
    phoff = 64
    data_off = phoff + 56 * phnum
    ident = b"\x7fELF" + bytes([2, 1, 1]) + bytes(9)
    hdr = ident + struct.pack("<HHIQQQIHHHHHH", 2, 183, 1, entry, phoff, 0, 0, 64, 56, phnum, 64, 0, 0)
    phdrs = bytearray()
    blob = bytearray()
    for paddr, data in segments:
        phdrs.extend(struct.pack("<IIQQQQQQ", 1, 7, data_off + len(blob), paddr, paddr,
                                 len(data), len(data) + 64, 0x1000))
        blob.extend(data)
    phdrs.extend(struct.pack("<IIQQQQQQ", 1, 6, data_off, 0x90000, 0x90000, 0, 4096, 0x1000))
    return hdr + bytes(phdrs) + bytes(blob)


VENDOR = [(0xFDCC1000, b"\xa2" * 900), (0x40000, b"\xa1" * 5000)]  # entry segment second in the file


class ElfTest(unittest.TestCase):
    def test_segments_entry_first_and_bss_skipped(self):
        segs = bl31_fit.elf_segments(make_elf(VENDOR, 0x40000))
        self.assertEqual([(s.load, s.entry, s.data) for s in segs],
                         [(0x40000, 0x40000, b"\xa1" * 5000), (0xFDCC1000, 0x40000, b"\xa2" * 900)])

    def test_not_aarch64_refused(self):
        elf = bytearray(make_elf(VENDOR, 0x40000))
        struct.pack_into("<H", elf, 18, 40)  # EM_ARM
        with self.assertRaises(bl31_fit.InputError):
            bl31_fit.elf_segments(bytes(elf))


class SwapTest(unittest.TestCase):
    def check_swapped(self, mode, **kw):
        fit = make_fit(mode, **kw)
        self.assertEqual(bl31_fit.check_hashes(fit), [])
        segs = bl31_fit.elf_segments(make_elf(VENDOR, 0x40000))
        out = bl31_fit.swap(fit, segs)
        self.assertEqual(bl31_fit.check_hashes(out), [])
        root, size, _rsv, images, configs = bl31_fit.fit_parts(out)
        names = [n.name for n in images.children]
        want = ["uboot", "atf-1", "atf-2"] + (["tee"] if kw.get("with_tee") else []) + ["fdt-1"]
        self.assertEqual(names, want)
        by = {n.name: n for n in images.children}
        self.assertEqual(bl31_fit.image_data(out, size, by["uboot"]), UBOOT)
        self.assertEqual(bl31_fit.image_data(out, size, by["fdt-1"]), UBOOT_DTB)
        self.assertEqual(bl31_fit.image_data(out, size, by["atf-1"]), b"\xa1" * 5000)
        self.assertEqual(by["atf-2"].num("load"), 0xFDCC1000)
        self.assertEqual(by["atf-2"].num("entry"), 0x40000)
        self.assertEqual(by["atf-1"].str("os"), "arm-trusted-firmware")
        self.assertEqual(by["atf-1"].str("description"), "ARM Trusted Firmware")
        cfg = configs.child("config-1")
        self.assertEqual(cfg.str("firmware"), "atf-1")
        self.assertEqual(cfg.strlist("loadables"),
                         ["uboot", "atf-2"] + (["tee"] if kw.get("with_tee") else []))
        self.assertEqual(cfg.str("fdt"), "fdt-1")
        self.assertEqual([(s.load, s.data) for s in bl31_fit.fit_segments(out)],
                         [(s.load, s.data) for s in segs])
        return out, images

    def test_data_offset_layout(self):
        out, images = self.check_swapped("offset")
        for n in images.children:
            self.assertTrue(n.has("data-offset"))
            self.assertFalse(n.has("data-position"))
            self.assertEqual(n.num("data-offset") % 512, 0)
        self.assertEqual(struct.unpack_from(">I", out, 4)[0] % 512, 0)  # totalsize padded

    def test_data_position_layout(self):
        _out, images = self.check_swapped("position")
        for n in images.children:
            self.assertTrue(n.has("data-position"))
            self.assertFalse(n.has("data-offset"))
            self.assertEqual(n.num("data-position") % 512, 0)

    def test_embedded_layout(self):
        _out, images = self.check_swapped("embedded")
        for n in images.children:
            self.assertTrue(n.has("data"))
            self.assertFalse(n.has("data-size"))

    def test_tee_kept(self):
        _out, images = self.check_swapped("offset", with_tee=True)
        self.assertEqual(images.child("tee").str("os"), "tee")

    def test_loadables_order_kept_around_bl31(self):
        fit = make_fit("offset", loadables=["uboot", "atf-2", "atf-3", "extra"])
        # "extra" is not an image; the tool only reorders names, so this still holds.
        out = bl31_fit.swap(fit, bl31_fit.elf_segments(make_elf(VENDOR, 0x40000)))
        cfg = bl31_fit.fit_parts(out)[4].child("config-1")
        self.assertEqual(cfg.strlist("loadables"), ["uboot", "atf-2", "extra"])

    def swap_configs(self, default, configs):
        """make_fit's FIT with these configurations, swapped: {name: (firmware, loadables)}."""
        root, _size, rsv, _images, node = bl31_fit.fit_parts(make_fit("embedded"))
        node.props = [("default", cstr(default))] if default is not None else []
        node.children = []
        for name, firmware, loadables in configs:
            c = bl31_fit.Node(name)
            c.props = [("firmware", cstr(firmware))]
            if loadables is not None:
                c.props.append(("loadables", bl31_fit.enc_strlist(loadables)))
            node.children.append(c)
        out = bl31_fit.swap(bl31_fit.build_fdt(root, rsv, 4),
                            bl31_fit.elf_segments(make_elf(VENDOR, 0x40000)))
        return {c.name: (c.str("firmware"), c.strlist("loadables"))
                for c in bl31_fit.fit_parts(out)[4].children}

    def test_a_default_configuration_naming_no_bl31_gets_the_new_one(self):
        # With no loadables, and at the end of those it has; else nothing would load it.
        self.assertEqual(self.swap_configs("a", [("a", "uboot", None)]),
                         {"a": ("uboot", ["atf-1", "atf-2"])})
        self.assertEqual(self.swap_configs("a", [("a", "uboot", ["fdt-1"])]),
                         {"a": ("uboot", ["fdt-1", "atf-1", "atf-2"])})

    def test_a_variant_naming_no_bl31_is_left_alone(self):
        self.assertEqual(
            self.swap_configs("b", [("a", "uboot", None), ("b", "atf-1", ["uboot"]),
                                    ("c", "uboot", ["fdt-1"]), ("d", "uboot", ["atf-2", "fdt-1"])]),
            {"a": ("uboot", None), "b": ("atf-1", ["uboot", "atf-2"]),
             "c": ("uboot", ["fdt-1"]), "d": ("uboot", ["atf-1", "atf-2", "fdt-1"])})

    def test_without_a_usable_default_the_first_configuration_is_it(self):
        for default in (None, "", "gone"):
            self.assertEqual(
                self.swap_configs(default, [("a", "uboot", None), ("b", "uboot", None)]),
                {"a": ("uboot", ["atf-1", "atf-2"]), "b": ("uboot", None)}, default)

    def test_the_firmware_is_the_bl31_that_starts_wherever_it_is_listed(self):
        # The loader enters the firmware image: another segment in its place does not start.
        # As the card's FIT: the image it starts from is not the first one listed.
        self.assertEqual(self.swap_configs("a", [("a", "atf-2", ["uboot", "atf-1", "atf-3"])]),
                         {"a": ("atf-1", ["uboot", "atf-2"])})
        # As the unit's: what its configuration starts from comes first.
        root, _size, rsv = bl31_fit.parse_fdt(
            make_fit("embedded", atf=[(0xFDCD0000, b"\xb2" * 64), (0x40000, b"\xb1" * 400)]))
        cfg = root.child("configurations").child("config-1")
        cfg.set("firmware", cstr("atf-2"))
        cfg.set("loadables", cstr("uboot") + cstr("atf-1"))
        segs = bl31_fit.fit_segments(bl31_fit.build_fdt(root, rsv))
        self.assertEqual([s.load for s in segs], [0x40000, 0xFDCD0000])

    def test_more_segments_than_before(self):
        segs = [bl31_fit.Segment(0x40000 + i * 0x10000, 0x40000, bytes([i]) * 100) for i in range(5)]
        out = bl31_fit.swap(make_fit("position"), segs)
        cfg = bl31_fit.fit_parts(out)[4].child("config-1")
        self.assertEqual(cfg.strlist("loadables"), ["uboot", "atf-2", "atf-3", "atf-4", "atf-5"])

    def test_fit_as_source_and_extract_round_trip(self):
        vendor_fit = make_fit("position", atf=[(0x40000, b"\xb1" * 4000), (0xFDCD0000, b"\xb2" * 64)])
        segs = bl31_fit.fit_segments(vendor_fit)
        self.assertEqual([s.load for s in segs], [0x40000, 0xFDCD0000])
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "uboot.part")
            with open(src, "wb") as f:
                f.write(vendor_fit + bytes(4096))  # a partition read whole: zeros after the FIT
            ext = os.path.join(d, "bl31")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(bl31_fit.main(["extract", src, "--out", ext]), 0)
            with open(os.path.join(ext, "bl31.json"), encoding="utf-8") as f:
                meta = json.load(f)
            self.assertEqual([s["load"] for s in meta["segments"]], ["0x00040000", "0xfdcd0000"])
            # The extract records that its source FIT's BL31 hashes verified.
            self.assertEqual(meta["source_kind"], "fit")
            self.assertIs(meta["source_hashes_verified"], True)
            card = os.path.join(d, "u-boot.itb")
            with open(card, "wb") as f:
                f.write(make_fit("offset"))
            new = os.path.join(d, "u-boot.new.itb")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(bl31_fit.main(["swap", card, "--bl31", ext, "--out", new]), 0)
                self.assertEqual(bl31_fit.main(["show", new]), 0)
            with open(new, "rb") as f:
                got = bl31_fit.fit_segments(f.read())
            want = [(0x40000, 0x40000, b"\xb1" * 4000), (0xFDCD0000, 0x40000, b"\xb2" * 64)]
            self.assertEqual([(s.load, s.entry, s.data) for s in got], want)
            # A changed segment file is refused.
            with open(os.path.join(ext, "atf-2.bin"), "ab") as f:
                f.write(b"x")
            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(bl31_fit.main(["swap", card, "--bl31", ext, "--out", new]), 2)
            self.assertIn("sha256", err.getvalue())

    def test_unverified_fit_is_not_extracted_or_swapped_in(self):
        # A bad read of the unit's FIT: one BL31 byte flipped, so its
        # hash nodes no longer match. Extract must refuse it rather
        # than write fresh segment hashes over corrupt BL31, and so
        # must fit_segments/swap-as-source.
        fit = bytearray(make_fit("embedded", atf=[(0x40000, b"\xb1" * 400)]))
        i = fit.index(b"\xb1" * 64)
        fit[i] ^= 0xFF
        with self.assertRaises(bl31_fit.InputError) as cm:
            bl31_fit.fit_segments(bytes(fit))
        self.assertIn("does not verify", str(cm.exception))
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "uboot.part")
            with open(src, "wb") as f:
                f.write(bytes(fit))
            ext = os.path.join(d, "bl31")
            with redirect_stderr(io.StringIO()):
                self.assertEqual(bl31_fit.main(["extract", src, "--out", ext]), 2)
            self.assertFalse(os.path.exists(os.path.join(ext, "bl31.json")))
        # A BL31 image with no hash node at all is refused the same way.
        root, _size, rsv = bl31_fit.parse_fdt(make_fit("embedded"))
        for img in root.child("images").children:
            if bl31_fit.is_bl31(img):
                img.children = [c for c in img.children if not c.name.startswith("hash")]
        with self.assertRaises(bl31_fit.InputError) as cm:
            bl31_fit.fit_segments(bl31_fit.build_fdt(root, rsv))
        self.assertIn("no hash node", str(cm.exception))

    def test_a_template_whose_bl31_has_no_hash_node_still_swaps(self):
        # Hash nodes on a release FIT's atf images depend on its U-Boot
        # config: the new images copy the template's, so with none the
        # read-back must not demand them (it compares the bytes).
        root, _size, rsv = bl31_fit.parse_fdt(make_fit("embedded"))
        for img in root.child("images").children:
            if bl31_fit.is_bl31(img):
                img.children = [c for c in img.children if not c.name.startswith("hash")]
        template = bl31_fit.build_fdt(root, rsv)
        with self.assertRaises(bl31_fit.InputError):
            bl31_fit.fit_segments(template)
        segs = bl31_fit.elf_segments(make_elf(VENDOR, 0x40000))
        out = bl31_fit.swap(template, segs)
        self.assertEqual(bl31_fit.check_hashes(out), [])
        self.assertEqual([(s.load, s.entry, s.data) for s in bl31_fit.fit_segments_raw(out)],
                         [(s.load, s.entry, s.data) for s in segs])

    def test_extract_without_a_verified_source_record_is_refused(self):
        # An extract written before the extract step verified the
        # source FIT records no source_kind/source_hashes_verified:
        # its segment hashes prove nothing about the source, so it is
        # refused until re-extracted. An ELF extract records honestly
        # that there were no hashes, and is accepted.
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "uboot.part")
            with open(src, "wb") as f:
                f.write(make_fit("position", atf=[(0x40000, b"\xb1" * 400)]))
            ext = os.path.join(d, "bl31")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(bl31_fit.main(["extract", src, "--out", ext]), 0)
            meta_path = os.path.join(ext, "bl31.json")
            with open(meta_path, encoding="utf-8") as f:
                meta = json.load(f)
            for drop in (("source_kind", "source_hashes_verified"),
                         ("source_hashes_verified",)):
                old = {k: v for k, v in meta.items() if k not in drop}
                with open(meta_path, "w", encoding="utf-8") as f:
                    json.dump(old, f)
                with self.assertRaises(bl31_fit.InputError) as cm:
                    bl31_fit.read_extract(ext)
                self.assertIn("re-extract", str(cm.exception))
            unverified = dict(meta, source_hashes_verified=False)
            with open(meta_path, "w", encoding="utf-8") as f:
                json.dump(unverified, f)
            with self.assertRaises(bl31_fit.InputError):
                bl31_fit.read_extract(ext)
            # ELF source: no hashes to verify, recorded as such.
            elf = os.path.join(d, "rk3568_bl31.elf")
            with open(elf, "wb") as f:
                f.write(make_elf(VENDOR, 0x40000))
            elf_ext = os.path.join(d, "bl31-elf")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(bl31_fit.main(["extract", elf, "--out", elf_ext]), 0)
            with open(os.path.join(elf_ext, "bl31.json"), encoding="utf-8") as f:
                elf_meta = json.load(f)
            self.assertEqual(elf_meta["source_kind"], "elf")
            self.assertIs(elf_meta["source_hashes_verified"], False)
            self.assertEqual(len(bl31_fit.read_extract(elf_ext)[0]), 2)
            # Re-extracting an ELF-sourced extract preserves the
            # honest record; it must not gain verified hashes.
            elf_ext2 = os.path.join(d, "bl31-elf-2")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(bl31_fit.main(["extract", elf_ext, "--out", elf_ext2]), 0)
            with open(os.path.join(elf_ext2, "bl31.json"), encoding="utf-8") as f:
                elf_meta2 = json.load(f)
            self.assertEqual(elf_meta2["source_kind"], "elf")
            self.assertIs(elf_meta2["source_hashes_verified"], False)

    def test_a_source_with_a_spare_bl31_is_refused(self):
        # Two boards' BL31 in one FIT: only the default configuration's is this unit's.
        fit = make_fit("position", loadables=["uboot", "atf-2"])  # atf-3 is there, not loaded
        with self.assertRaises(bl31_fit.InputError) as cm:
            bl31_fit.fit_segments(fit)
        self.assertIn("does not load BL31 image atf-3", str(cm.exception))

    def test_a_bl31_that_could_not_start_is_refused(self):
        # A FIT's hashes do not cover load and entry, so a bad read can change them unseen.
        seg = bl31_fit.Segment
        end = 0x00A00000 + len(UBOOT)
        for want, segs in (
                ("empty", [seg(0x40000, 0x40000, b"a" * 16), seg(0x50000, 0x40000, b"")]),
                ("entry point", [seg(0x40000, 0x40010, b"a" * 16)]),  # one past the last byte
                ("overlap", [seg(0x40000, 0x40000, b"a" * 17), seg(0x40010, 0x40000, b"b")]),
                ("over the image 'uboot'", [seg(0x00A00000 - 15, 0x00A00000 - 15, b"a" * 16)]),
                ("over the image 'uboot'", [seg(end - 1, end - 1, b"a")])):
            with self.assertRaises(bl31_fit.InputError) as cm:
                bl31_fit.swap(make_fit("position"), segs)
            self.assertIn(want, str(cm.exception))
        # Side by side is fine, with each other and with U-Boot.
        bl31_fit.swap(make_fit("position"), [
            seg(0x00A00000 - 16, 0x00A00000 - 1, b"a" * 16), seg(end, end, b"b" * 16),
            seg(end + 16, end, b"c")])

    def test_signed_fit_refused(self):
        for name in ("signature", "signature-1", "signature@1"):
            with self.assertRaises(bl31_fit.InputError):
                bl31_fit.swap(make_fit("offset", signed=name), [bl31_fit.Segment(0x40000, 0x40000, b"x")])

    def test_trust_image_refused_with_reason(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "trust.img")
            with open(p, "wb") as f:
                f.write(b"BL3X" + bytes(2044))
            with self.assertRaises(bl31_fit.InputError) as cm:
                bl31_fit.read_source(p)
            self.assertIn("trust image", str(cm.exception))

    def test_too_large_refused(self):
        segs = [bl31_fit.Segment(0x40000, 0x40000, b"\x01" * 9000)]
        with self.assertRaises(bl31_fit.CheckError):
            bl31_fit.swap(make_fit("offset"), segs, max_size=8192)

    def test_bad_hash_reported(self):
        fit = bytearray(make_fit("embedded"))
        i = fit.index(UBOOT[:64])
        fit[i] ^= 0xFF
        self.assertTrue(any("uboot" in b for b in bl31_fit.check_hashes(bytes(fit))))

    def test_round_trip_of_untouched_fdt(self):
        fit = make_fit("embedded")
        root, size, rsv = bl31_fit.parse_fdt(fit)
        again = bl31_fit.build_fdt(root, rsv)
        self.assertEqual(bl31_fit.parse_fdt(again)[0].children[0].children[0].get("data"), UBOOT)
        self.assertEqual(bl31_fit.check_hashes(again), [])


class GoldenFixtureTest(unittest.TestCase):
    def test_the_installers_golden_files_are_this_tools_output(self):
        """The installer's Rust port is held to these files (bl31.rs); this holds them to swap()."""
        path = os.path.join(os.path.dirname(os.path.dirname(HERE)), "installer", "engine", "crates",
                            "thimsy-engine", "tests", "fixtures", "bl31", "gen_golden.py")
        spec = importlib.util.spec_from_file_location("bl31_gen_golden", path)
        gen = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(gen)
        self.assertEqual(gen.problems(), [])


if __name__ == "__main__":
    unittest.main()
