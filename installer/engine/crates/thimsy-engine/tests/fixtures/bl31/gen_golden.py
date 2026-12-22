#!/usr/bin/env python3
"""Regenerate the BL31 golden fixtures from the Python reference.

Run from the repository root:

    python3 -I installer/engine/crates/thimsy-engine/tests/fixtures/bl31/gen_golden.py

With --check it writes nothing and exits 1 when a file is missing, stale
or no longer made; linux/tests/test_bl31_fit.py runs the same comparison
in the Python suite, so a change to bl31_fit.py that would move the
fixtures fails there.

Each golden-*-input.hex is a synthetic FIT (uboot + atf-1 + atf-2 +
fdt-1, crc32+sha256 hash nodes, one configuration naming atf-1 as
firmware with loadables [uboot, atf-2]) in one layout mode:
data-position (golden-input.hex, the original name), data-offset
(golden-offset-input.hex) and embedded data
(golden-embedded-input.hex). Three more, in data-position, have a default
configuration that names no BL31: U-Boot as firmware with no loadables
(golden-no-loadables), with loadables of its own (golden-no-bl31), and one
that is only the default because the FIT's names none it has, next to a
second configuration that must stay as it is (golden-lost-default). Each
matching *-swap.hex is linux/tools/bl31_fit.py's swap() of that FIT with
the three segments the Rust test in bl31.rs uses. The Rust port must
reproduce all of them byte for byte.
"""
import argparse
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


def config(name, firmware, loadables):
    cfg = bf.Node(name)
    cfg.props = [("firmware", bf.enc_str(firmware)), ("fdt", bf.enc_str("fdt-1"))]
    if loadables is not None:
        cfg.props.append(("loadables", bf.enc_strlist(loadables)))
    return cfg


def make_blob(mode, default="conf-1", configurations=(("conf-1", "atf-1", ["uboot", "atf-2"]),)):
    datas = [("uboot", b"UBOOT-CODE"), ("atf-1", b"OLD-BL31-ONE"),
             ("atf-2", b"OLD-BL31-TWO"), ("fdt-1", b"DTB!")]
    images = bf.Node("images")
    images.children = [
        image("uboot", "u-boot", datas[0][1], 0x200000, mode),
        image("atf-1", bf.ATF_OS, datas[1][1], 0x40000, mode),
        image("atf-2", bf.ATF_OS, datas[2][1], 0x80000, mode),
        image("fdt-1", "flat_dt", datas[3][1], 0, mode),
    ]
    configs = bf.Node("configurations")
    configs.props = [("default", bf.enc_str(default))]
    configs.children = [config(*c) for c in configurations]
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


SEGS = [
    bf.Segment(0x40000, 0x40000, b"UNIT-BL31-ONE-LONGER"),
    bf.Segment(0x90000, 0x40000, b"UNIT-BL31-TWO"),
    bf.Segment(0xA0000, 0x40000, b"UNIT-BL31-THREE"),
]


def blobs():
    """(fixture stem, FIT) for every case."""
    yield "golden", make_blob("position")
    yield "golden-offset", make_blob("offset")
    yield "golden-embedded", make_blob("embedded")
    yield "golden-no-loadables", make_blob("position", configurations=[("conf-1", "uboot", None)])
    yield "golden-no-bl31", make_blob("position", configurations=[("conf-1", "uboot", ["fdt-1"])])
    yield "golden-lost-default", make_blob("position", default="gone", configurations=[
        ("conf-1", "uboot", None), ("conf-2", "uboot", ["fdt-1"])])


def render():
    """{file name: its text} for every fixture."""
    out = {}
    for stem, blob in blobs():
        swapped = bf.swap(blob, SEGS, bf.UBOOT_PARTITION_BYTES)
        for name, data in ((stem + "-input.hex", blob), (stem + "-swap.hex", swapped)):
            hexed = data.hex()
            out[name] = "\n".join(hexed[i:i + 64] for i in range(0, len(hexed), 64)) + "\n"
    return out


def problems():
    """What is wrong with the committed fixtures, one line each."""
    want = render()
    have = {p.name for p in here.parent.glob("golden*.hex")}
    bad = ["%s is not made any more" % n for n in sorted(have - set(want))]
    for name, text in want.items():
        if name not in have:
            bad.append("%s is missing" % name)
        elif (here.parent / name).read_text(encoding="ascii") != text:
            bad.append("%s is stale" % name)
    return bad


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--check", action="store_true", help="compare only; exit 1 on a difference")
    if p.parse_args().check:
        bad = problems()
        print("\n".join(bad) or "current")
        return 1 if bad else 0
    for name, text in render().items():
        with open(here.parent / name, "w", encoding="ascii", newline="\n") as f:
            f.write(text)
        print(name, len(text.replace("\n", "")) // 2, "bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
