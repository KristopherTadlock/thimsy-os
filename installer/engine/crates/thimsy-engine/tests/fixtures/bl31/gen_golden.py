#!/usr/bin/env python3
"""Regenerate the BL31 golden fixtures from the Python reference.

Run from the repository root:

    python3 -I installer/engine/crates/thimsy-engine/tests/fixtures/bl31/gen_golden.py

Each golden-*-input.hex is a synthetic FIT (uboot + atf-1 + atf-2 +
fdt-1, crc32+sha256 hash nodes, one configuration naming atf-1 as
firmware with loadables [uboot, atf-2]) in one layout mode:
data-position (golden-input.hex, the original name), data-offset
(golden-offset-input.hex) and embedded data
(golden-embedded-input.hex). Each matching *-swap.hex is
linux/tools/bl31_fit.py's swap() of that FIT with the three segments
the Rust test in bl31.rs uses. The Rust port must reproduce all three
byte for byte. (One deliberate difference is not covered here: for a
default configuration that names no BL31, the Rust fix_config adds
the new BL31 to its loadables where the Python reference leaves the
configuration alone; see bl31.rs.)
"""
import pathlib
import sys

here = pathlib.Path(__file__).resolve()
root = here.parents[7]  # fixtures/bl31 -> repository root
sys.path.insert(0, str(root / "linux" / "tools"))
import bl31_fit as bf  # noqa: E402


def image(name, os_, data, load, mode):
    n = bf.Node(name)
    n.props = [
        ("description", bf.enc_str(name)),
        ("type", bf.enc_str("firmware")),
        ("os", bf.enc_str(os_)),
        ("arch", bf.enc_str("arm64")),
        ("compression", bf.enc_str("none")),
    ]
    if mode == "embedded":
        n.props.append(("data", data))
    else:
        n.props.append(("data-size", len(data).to_bytes(4, "big")))
    n.props += [("load", bf.enc_addr(load)), ("entry", bf.enc_addr(load))]
    if mode != "embedded":
        n.props.append(("data-" + mode, (0).to_bytes(4, "big")))
    for algo in ("crc32", "sha256"):
        h = bf.Node("hash-" + algo)
        h.props = [("algo", bf.enc_str(algo)), ("value", bf.hash_value(algo, data))]
        n.children.append(h)
    return n


def make_blob(mode):
    datas = [("uboot", b"UBOOT-CODE"), ("atf-1", b"OLD-BL31-ONE"),
             ("atf-2", b"OLD-BL31-TWO"), ("fdt-1", b"DTB!")]
    images = bf.Node("images")
    images.children = [
        image("uboot", "u-boot", datas[0][1], 0x200000, mode),
        image("atf-1", bf.ATF_OS, datas[1][1], 0x40000, mode),
        image("atf-2", bf.ATF_OS, datas[2][1], 0x80000, mode),
        image("fdt-1", "flat_dt", datas[3][1], 0, mode),
    ]
    cfg = bf.Node("conf-1")
    cfg.props = [("firmware", bf.enc_str("atf-1")), ("fdt", bf.enc_str("fdt-1")),
                 ("loadables", bf.enc_strlist(["uboot", "atf-2"]))]
    configs = bf.Node("configurations")
    configs.props = [("default", bf.enc_str("conf-1"))]
    configs.children = [cfg]
    root_node = bf.Node("")
    root_node.props = [("description", bf.enc_str("synthetic"))]
    root_node.children = [images, configs]
    if mode == "embedded":
        return bf.build_fdt(root_node, [], bf.ALIGN)
    head_len = len(bf.build_fdt(root_node, [], bf.ALIGN))
    payload = bytearray()
    for (name, data), node in zip(datas, images.children):
        at = head_len + len(payload) if mode == "position" else len(payload)
        node.set("data-" + mode, at.to_bytes(4, "big"))
        payload += data
        payload += bytes(bf.align(len(payload), bf.ALIGN) - len(payload))
    blob = bf.build_fdt(root_node, [], bf.ALIGN) + bytes(payload)
    assert len(blob) == head_len + len(payload)
    return blob


segs = [
    bf.Segment(0x40000, 0x40000, b"UNIT-BL31-ONE-LONGER"),
    bf.Segment(0x90000, 0x40000, b"UNIT-BL31-TWO"),
    bf.Segment(0xA0000, 0x40000, b"UNIT-BL31-THREE"),
]
for mode, stem in (("position", "golden"), ("offset", "golden-offset"),
                   ("embedded", "golden-embedded")):
    blob = make_blob(mode)
    out = bf.swap(blob, segs, bf.UBOOT_PARTITION_BYTES)
    for name, data in ((stem + "-input.hex", blob), (stem + "-swap.hex", out)):
        hexed = data.hex()
        text = "\n".join(hexed[i:i + 64] for i in range(0, len(hexed), 64)) + "\n"
        (here.parent / name).write_text(text)
        print(name, len(data), "bytes")
