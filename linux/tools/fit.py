#!/usr/bin/env python3
"""Write a family's boot FIT: the .its, the FIT (through mkimage), the header.

Design: E.6 of docs/linux/IMPLEMENTATION.md and plan 8.2. The `boot`
partition holds a 512-byte header, the start system (an EROFS, whose first
1024 bytes are not used, so the header lies in front of it in the same
sectors; linux/docs/update.md) and from 4 MiB a FIT of the zstd kernel and
the device's DTB, with no hash nodes (a hash over the kernel is the work this
path exists to delete; bootm treats hashes as optional). U-Boot's boot script
finds `boot` by GPT name, reads the header, checks the magic, reads exactly
the FIT's sectors and runs bootm (FlipBase's docs/uboot.md, "How this build
works", and board/my355/uboot.env).

Subcommands:
  its    write the .its for one device of a family (golden-tested)
  build  compress the kernel if needed, write the .its, run mkimage when it
         is on PATH, read the FIT back, and write boot.img (header, start
         system, FIT)
  wrap   check a FIT made elsewhere and put the header in front of it
  check  read a boot.img (or a bare FIT) back and check it
  words  add words to the kernel's command line of a finished boot.img, for a
         test card: nothing is built again

build, wrap and check make the same checks (verify_fit): the nodes, addresses
and bootargs are the family's, the DTB parses, and the kernel unpacks whole
into an arm64 Image that U-Boot can load. They need zstd for the last one.

Bootargs: the FIT's configuration node carries a `bootargs` property, the
family's static command line (init=/init and the EROFS root options; no
root=). bootm does not read it: the family's boot script reads it from the
loaded FIT with `fdt get value` and appends root=PARTUUID= of the boot
disk's entry 3 (from `part uuid`), which is what S00base resolves the boot
disk from (E.5). The DTB is not edited.

Exit codes: 0 ok; 1 a check failed; 2 usage or input error; 3 a tool
(mkimage, zstd) is missing.

Python 3.8+, standard library only.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from typing import Any, Dict, List, Optional, Tuple

SECTOR = 512
MIB = 1024 * 1024
START_ROOM = 4 * MIB        # the start system's part of the boot half; the FIT is behind it
EROFS_SUPER = 1024          # where an EROFS has its superblock
EROFS_MAGIC = 0xE0F5E1E2
ZSTD_MAGIC = bytes((0x28, 0xB5, 0x2F, 0xFD))
FDT_MAGIC = 0xD00DFEED
ARM64_IMAGE_MAGIC = 0x644D5241  # "ARM\x64" at offset 56 of an arm64 Image
KERNEL_NAME = "Image.zst"
# FlipBase's encoder settings, tuned for U-Boot's decoder (docs/uboot.md, "zstd").
ZSTD_ARGS = ["--ultra", "-22", "--zstd=wlog=18,mml=6", "--no-check"]

# Family facts. Device facts (the DTB) come from the device's JSON.
FAMILIES: Dict[str, Dict[str, Any]] = {
    "rk3566": {
        "arch": "arm64",
        # DRAM map (FlipBase's, without OP-TEE): the kernel decompressed at
        # 32 MiB (2 MiB-aligned), the FIT read to 160 MiB, its header at 192 MiB.
        "kernel_load": 0x02000000,
        "fit_load": 0x0A000000,
        "header_load": 0x0C000000,
        "boot_slot": 40 * MIB,
        # U-Boot's CONFIG_SYS_BOOTM_LEN (uboot.fragment): bootm refuses a kernel that unpacks to more.
        "bootm_len": 64 * MIB,
        # gpt: a primary GPT torn by a cut-off write (D60firstboot's repartition) makes the
        # kernel read the backup at the card's end, as U-Boot does, instead of finding no
        # partitions and no root (device-safety-1).
        # rootwait: at most 15 s (U-Boot has just read this kernel from the same card, and a card shows up
        # in well under one). A root that is never found then ends in a panic, which restarts the device
        # (CONFIG_PANIC_TIMEOUT, and panic=5 on an update's trial): a new kernel that cannot see the card
        # uses up its three tries and the old system comes back, where it used to wait for ever.
        # console, vt.global_cursor_default: the kernel writes to the serial port and never to the panel.
        # Without a console= it takes the text screen (tty0) whatever the DT's stdout-path says, and
        # the panel shows that text screen again each time the last program on it ends, between Nano and
        # a game too (drm_lastclose, the RG ARC-D's second run). Nothing writes there now and its cursor
        # is off, so what shows between two programs is black. Never add console=tty0.
        # snd_usb_audio.index: a negative index is a mask of the card numbers allowed; -4 is all but
        # 0 and 1. The driver is built in, so a USB headset or dock that is there at power-on could
        # register before the HDMI card or the codec and take the number device.json gives them
        # (audio.hdmi_card_index 0, audio.card_index 1): no sound from the handheld until a restart.
        # driver_async_probe: the touchscreen's driver resets its chip and reads its firmware's version
        # with waits of its own (0.11 s in the RG ARC-D's log), so it probes beside the other drivers
        # (BOOT-1500). The kernel waits for it before /init, so the touchscreen is there as before; only
        # its event number and those of other input devices may differ, and nothing reads them. Only a driver whose device takes no
        # number a file of ours names may be added here: a sound card, a display or a card slot may not.
        # Since BOOT-1S 1.3 the driver is a module that loads after the menu (late-drivers.fragment), and
        # the word is for the way back only: modprobe ends when the probe has.
        # init_on_free=0: ROCKNIX's kernel clears memory as it is freed, and so all of it at every start, as
        # it is first handed to the allocator (BOOT-1S 1.1; the owner, 2026-12-28: "Yes, allow it"). Now it
        # is cleared as it is given out, before a program or the kernel gets it (init_on_alloc, on in the
        # kernel's config).
        # rg_arc_restart_off_ms=120: the RG Arc's panel is switched off with one wait at a restart, not two
        # (patch 0125, CU-RESTART-8). No other panel reads it.
        "bootargs": "init=/init rootfstype=erofs ro rootwait=15 gpt quiet loglevel=3 "
                    "vt.global_cursor_default=0 console=ttyS2,1500000n8 snd_usb_audio.index=-4,-4,-4,-4 "
                    "driver_async_probe=Goodix-TS init_on_free=0 "
                    "panel_sitronix_st7701.rg_arc_restart_off_ms=120",
        "magic": b"THIMSFIT",
    },
}
NO_FIT = {"qemu-aarch64-virt": "QEMU boots the kernel with -kernel (E.2); it has no FIT"}


class FitError(Exception):
    pass


class ToolMissing(Exception):
    pass


# --------------------------------------------------------------------------
# The 512-byte header


def make_header(fit_len: int, magic: bytes, fit_sector: int = 1, start_len: int = 0) -> bytes:
    """The boot half's first sector.

    boot.cmd reads it, compares the u32 words at +0 and +4 with the magic, and reads
    `*(u32 *)(hdr + 8)` sectors of FIT from sector `*(u32 *)(hdr + 12)` of the half. +16 is the start
    system's length in bytes (0: there is none). The rest is zero.
    """
    if len(magic) != 8:
        raise FitError("the header magic must be 8 bytes")
    sectors = (fit_len + SECTOR - 1) // SECTOR
    if sectors > 0xFFFFFFFF:
        raise FitError("FIT too large for the header")
    return (magic + struct.pack("<III", sectors, fit_sector, start_len)).ljust(SECTOR, b"\0")


def parse_header(blob: bytes) -> Tuple[bytes, int, int, int]:
    """The magic, the FIT's sectors, its first sector in the half, the start system's bytes."""
    if len(blob) < SECTOR:
        raise FitError("shorter than the 512-byte header")
    sectors, first, start_len = struct.unpack_from("<III", blob, 8)
    if any(blob[20:SECTOR]):
        raise FitError("header bytes 20-511 are not zero")
    if first == 0 or start_len > first * SECTOR:
        raise FitError("the FIT lies over the header or the start system")
    return blob[:8], sectors, first, start_len


def magic_words(magic: bytes) -> List[str]:
    """The two u32 values a U-Boot script compares (setexpr.l reads LE)."""
    return ["%08x" % struct.unpack_from("<I", magic, i)[0] for i in (0, 4)]


# --------------------------------------------------------------------------
# A small flattened-device-tree reader (a FIT is an FDT)


class Node:
    def __init__(self, name: str) -> None:
        self.name = name
        self.props: Dict[str, bytes] = {}
        self.at: Dict[str, int] = {}     # where each value is in the blob
        self.children: Dict[str, "Node"] = {}

    def walk(self, path: str = ""):
        here = path + "/" + self.name if self.name else (path or "/")
        yield here, self
        for c in self.children.values():
            yield from c.walk(here if here != "/" else "")

    def str(self, prop: str) -> Optional[str]:
        v = self.props.get(prop)
        if v is None:
            return None
        return v.split(b"\0", 1)[0].decode("utf-8", "replace")

    def u32(self, prop: str) -> Optional[int]:
        v = self.props.get(prop)
        if v is None or len(v) < 4:
            return None
        if len(v) >= 8:
            return struct.unpack(">Q", v[:8])[0]
        return struct.unpack(">I", v[:4])[0]


def read_fdt(blob: bytes) -> Tuple[Node, int]:
    """Parse an FDT; returns the root node and the blob's total size."""
    if len(blob) < 40:
        raise FitError("too short for an FDT header")
    (magic, total, off_struct, off_strings, _rsv, version, _last, _cpu,
     size_strings, size_struct) = struct.unpack_from(">10I", blob)
    if magic != FDT_MAGIC:
        raise FitError("no FDT magic")
    if total > len(blob) or off_struct + size_struct > total or \
            off_strings + size_strings > total or version < 16:
        raise FitError("FDT header out of range (version %d)" % version)
    strings = blob[off_strings:off_strings + size_strings]
    pos = off_struct
    end = off_struct + size_struct
    stack: List[Node] = []
    root: Optional[Node] = None

    def name_at(off: int) -> str:
        z = strings.find(b"\0", off)
        return strings[off:z].decode("ascii", "replace")

    while pos < end:
        (tok,) = struct.unpack_from(">I", blob, pos)
        pos += 4
        if tok == 1:  # FDT_BEGIN_NODE
            z = blob.index(b"\0", pos)
            node = Node(blob[pos:z].decode("ascii", "replace"))
            pos = (z + 4) & ~3
            if stack:
                stack[-1].children[node.name] = node
            elif root is None:
                root = node
            else:
                raise FitError("FDT has two roots")
            stack.append(node)
        elif tok == 2:  # FDT_END_NODE
            if not stack:
                raise FitError("FDT: unbalanced END_NODE")
            stack.pop()
        elif tok == 3:  # FDT_PROP
            length, nameoff = struct.unpack_from(">II", blob, pos)
            pos += 8
            if not stack:
                raise FitError("FDT: property outside a node")
            stack[-1].props[name_at(nameoff)] = blob[pos:pos + length]
            stack[-1].at[name_at(nameoff)] = pos
            pos = (pos + length + 3) & ~3
        elif tok == 4:  # FDT_NOP
            continue
        elif tok == 9:  # FDT_END
            break
        else:
            raise FitError("FDT: bad token 0x%x at %d" % (tok, pos - 4))
    if root is None or stack:
        raise FitError("FDT: structure block incomplete")
    return root, total


def image_data(blob: bytes, fit_size: int, node: Node) -> bytes:
    """An image's data: embedded, or external (mkimage -E / -p)."""
    if "data" in node.props:
        return node.props["data"]
    size = node.u32("data-size")
    if size is None:
        raise FitError("image %r has no data" % node.name)
    if "data-position" in node.props:
        off = node.u32("data-position") or 0
    elif "data-offset" in node.props:
        off = ((fit_size + 3) & ~3) + (node.u32("data-offset") or 0)
    else:
        raise FitError("image %r has data-size but no offset" % node.name)
    data = blob[off:off + size]
    if len(data) != size:
        raise FitError("image %r's external data runs past the file" % node.name)
    return data


def unpack_zstd(data: bytes, zstd: str) -> bytes:
    """The unpacked data; FitError when it is cut short or damaged."""
    p = subprocess.run([zstd, "-q", "-d", "-c"], input=data, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE)
    if p.returncode != 0:
        raise FitError("zstd cannot unpack it: %s" % p.stderr.decode("utf-8", "replace").strip())
    return p.stdout


def kernel_problems(kdata: bytes, fam: Dict[str, Any], zstd: str) -> Tuple[List[str], Optional[int]]:
    """What stops U-Boot from starting this zstd kernel, and the memory it takes unpacked (with
    BSS). Unpacked rather than read from the frame's header: kbuild's own Image.zst is made
    through a pipe and records no size."""
    try:
        image = unpack_zstd(kdata, zstd)
    except FitError as exc:
        return ["kernel data: %s" % exc], None
    if len(image) < 64 or struct.unpack_from("<I", image, 56)[0] != ARM64_IMAGE_MAGIC:
        return ["the kernel unpacks to %d bytes that are not an arm64 Image" % len(image)], None
    problems = []
    if len(image) > fam["bootm_len"]:
        problems.append("the kernel unpacks to %d bytes; U-Boot's bootm takes %d "
                        "(CONFIG_SYS_BOOTM_LEN)" % (len(image), fam["bootm_len"]))
    return problems, max(len(image), arm64_image_size(image) or 0)


def bootargs_problems(bootargs: str, fam: Dict[str, Any]) -> List[str]:
    """The rules for the FIT's command line: the family's, then at most a device's own words."""
    problems = []
    words, family = bootargs.split(), fam["bootargs"].split()
    if words[:len(family)] != family:
        problems.append("bootargs %r do not start with the family's %r" % (bootargs, fam["bootargs"]))
    if any(w.startswith("root=") for w in words):
        problems.append("bootargs must not carry root=: the boot script appends "
                        "root=PARTUUID= of the boot disk")
    if [w for w in words if w.startswith("init=")][-1:] != ["init=/init"]:   # the kernel takes the last
        problems.append("bootargs must carry init=/init, and no other init= after it "
                        "(a disk root never tries /init)")
    return problems


def verify_fit(blob: bytes, fam: Dict[str, Any], zstd: str, *,
               expect_kernel: Optional[bytes] = None,
               expect_dtb: Optional[bytes] = None) -> Dict[str, Any]:
    """Check that a FIT is one the family's boot script and bootm can start: the family's
    addresses, architecture and bootargs, a whole zstd kernel, a whole DTB, no hash nodes."""
    root, total = read_fdt(blob)
    problems: List[str] = []
    for path, node in root.walk():
        if node.name.startswith("hash") or node.name.startswith("signature"):
            problems.append("%s: a hash or signature node (the boot FIT has none)" % path)
    images = root.children.get("images")
    confs = root.children.get("configurations")
    if images is None or confs is None:
        raise FitError("not a FIT: no /images or /configurations")
    default = confs.str("default")
    conf = confs.children.get(default or "")
    if conf is None:
        raise FitError("configurations/default %r names no configuration" % default)
    kname, fname = conf.str("kernel"), conf.str("fdt")
    kernel = images.children.get(kname or "")
    fdt = images.children.get(fname or "")
    if kernel is None or fdt is None:
        raise FitError("configuration %r: kernel %r or fdt %r missing" % (default, kname, fname))
    kdata = image_data(blob, total, kernel)
    fdata = image_data(blob, total, fdt)
    if kernel.str("type") not in ("kernel", "kernel_noload"):
        problems.append("kernel image type is %r" % kernel.str("type"))
    if kernel.str("compression") != "zstd":
        problems.append("kernel compression is %r, not zstd" % kernel.str("compression"))
    kproblems, image_size = kernel_problems(kdata, fam, zstd)
    problems += kproblems
    if kernel.str("os") != "linux":
        problems.append("kernel os is %r" % kernel.str("os"))
    for prop in ("load", "entry"):
        if kernel.u32(prop) != fam["kernel_load"]:
            problems.append("kernel %s address is %s, not the family's 0x%08x"
                            % (prop, "missing" if kernel.u32(prop) is None else "0x%08x" % kernel.u32(prop),
                               fam["kernel_load"]))
    for node in (kernel, fdt):
        if node.str("arch") != fam["arch"]:
            problems.append("%s arch is %r, not %s" % (node.name, node.str("arch"), fam["arch"]))
    if fdt.str("type") != "flat_dt":
        problems.append("fdt image type is %r" % fdt.str("type"))
    if fdt.str("compression") not in (None, "none"):
        problems.append("fdt compression is %r, not none" % fdt.str("compression"))
    try:
        read_fdt(fdata)
    except (FitError, ValueError, struct.error) as exc:
        problems.append("fdt data is not a whole device tree blob: %s" % exc)
    bootargs = conf.str("bootargs")
    if not bootargs:
        problems.append("configuration %r has no bootargs" % default)
    else:
        problems += bootargs_problems(bootargs, fam)
    if expect_kernel is not None and kdata != expect_kernel:
        problems.append("kernel data differs from the input kernel")
    if expect_dtb is not None and fdata != expect_dtb:
        problems.append("fdt data differs from the input DTB")
    return {
        "ok": not problems, "problems": problems, "fdt_size": total,
        "default": default, "kernel": {"name": kname, "size": len(kdata),
                                       "image_size": image_size,
                                       "load": kernel.u32("load"),
                                       "compression": kernel.str("compression")},
        "fdt": {"name": fname, "size": len(fdata), "description": fdt.str("description")},
        "bootargs": bootargs,
        "board": board_node(root),
    }


def board_node(root: "Node") -> Optional[Dict[str, str]]:
    """boot.cmd's board check's facts, from the FIT's /thimsy node (None without one)."""
    node = root.children.get("thimsy")
    if node is None:
        return None
    return {k: node.str(k) or "" for k in ("device", "model", "fdtfile", "enforced")}


# --------------------------------------------------------------------------
# Inputs


def load_device(path: str) -> Dict[str, Any]:
    with open(path, "r", encoding="utf-8") as f:
        dev = json.load(f)
    if not isinstance(dev, dict):
        raise FitError("%s: not a JSON object" % path)
    return dev


# device.json's "dtb" (linux/schema/device.schema.json): <vendor>/<name>.dtb.
SCHEMA_DTB = re.compile(r"^[a-z0-9-]+/[A-Za-z0-9._,+-]+\.dtb$")


def device_from_json(path: str, family: str) -> Tuple[str, str]:
    """(id, DTB file name) of a device.json (linux/schema/device.schema.json): "id", "family",
    and "dtb" as <vendor>/<name>.dtb, of which the FIT carries the file name (Buildroot copies
    DTBs to BINARIES_DIR without their directory)."""
    dev = load_device(path)
    dev_id = dev.get("id")
    if not isinstance(dev_id, str) or not dev_id:
        raise FitError("%s has no \"id\" (linux/schema/device.schema.json)" % path)
    if dev.get("family") != family:
        raise FitError("%s is for family %r, not %r" % (path, dev.get("family"), family))
    dtb = dev.get("dtb")
    if dtb is None:
        raise FitError("%s has \"dtb\": null (the firmware provides the device tree), so it "
                       "has no FIT" % path)
    if not isinstance(dtb, str) or not SCHEMA_DTB.match(dtb):
        raise FitError("%s: \"dtb\" must be <vendor>/<name>.dtb, got %r" % (path, dtb))
    return dev_id, dtb.rsplit("/", 1)[1]


def resolve(family: str, device: Optional[str], dtb: Optional[str],
            device_json: Optional[str], append: str = "") -> Dict[str, Any]:
    if family in NO_FIT:
        raise FitError("%s: %s" % (family, NO_FIT[family]))
    if family not in FAMILIES:
        raise FitError("unknown family %r (known: %s)" % (family, ", ".join(sorted(FAMILIES))))
    fam = FAMILIES[family]
    if device_json:
        # The schema has no bootargs: the family's come from FAMILIES, a device's own from
        # --bootargs-append.
        dev_id, dev_dtb = device_from_json(device_json, family)
        device = device or dev_id
        dtb = dtb or dev_dtb
    if not device or not dtb:
        raise FitError("need a device and its DTB (--device-json, or --device and --dtb)")
    if os.path.basename(dtb) != dtb or not dtb.endswith(".dtb"):
        raise FitError("dtb must be a file name ending .dtb, got %r" % dtb)
    bootargs = " ".join(x for x in (fam["bootargs"], append) if x)
    problems = bootargs_problems(bootargs, fam)
    if problems:
        raise FitError(problems[0])
    cfg = dict(fam)
    cfg.update({"family": family, "device": device, "dtb": dtb, "bootargs": bootargs})
    return cfg


# The board identity tools/catalog.py writes (board/<family>/devices/<id>.board-id; DEVICE-CATALOG.md
# 7): what boot.cmd's board check reads from the FIT's /thimsy node (CU-W40-D16-3).
BOARD_FDTFILE = re.compile(r"^[a-z0-9_-]+/[A-Za-z0-9_.,-]+\.dtb$")


def read_board_id(path: str, device: str) -> Optional[Dict[str, str]]:
    """The /thimsy node's properties from a board-id file: device, model, fdtfile (the name the
    device's mainline U-Boot sets ${fdtfile} to) and enforced ("1" or "0"). None when the device's
    identity is not known yet (BOARD_ID_KNOWN=0, or no BOARD_ID_UBOOT_FDTFILE): the card's U-Boot
    then checks nothing, as S04board does."""
    keys: Dict[str, str] = {}
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            k, sep, v = line.partition("=")
            if not sep:
                raise FitError("%s: not a KEY=value line: %r" % (path, line))
            keys[k] = v
    if keys.get("BOARD_ID_DEVICE") != device:
        raise FitError("%s is for %r, not %r" % (path, keys.get("BOARD_ID_DEVICE"), device))
    fdtfile = keys.get("BOARD_ID_UBOOT_FDTFILE", "")
    if keys.get("BOARD_ID_KNOWN") != "1" or not fdtfile:
        return None
    if not BOARD_FDTFILE.match(fdtfile):
        raise FitError("%s: BOARD_ID_UBOOT_FDTFILE must be <vendor>/<name>.dtb, got %r" % (path, fdtfile))
    enforced = keys.get("BOARD_ID_ENFORCED", "0")
    if enforced not in ("0", "1"):
        raise FitError("%s: BOARD_ID_ENFORCED must be 0 or 1, got %r" % (path, enforced))
    model = keys.get("BOARD_ID_MODEL") or device
    if any(c in model for c in '"\\$;') or not model.isprintable():
        raise FitError("%s: BOARD_ID_MODEL %r has a character boot.cmd cannot print" % (path, model))
    return {"device": device, "model": model, "fdtfile": fdtfile, "enforced": enforced}


def _dts_str(s: str) -> str:
    return '"%s"' % s.replace("\\", "\\\\").replace('"', '\\"')


def write_its(cfg: Dict[str, Any]) -> str:
    """The .its text. Paths in /incbin/ are basenames next to the .its."""
    load = "<0x%08x>" % cfg["kernel_load"]
    lines = [
        "/dts-v1/;",
        "",
        "/ {",
        "\tdescription = %s;" % _dts_str("Thimsy boot FIT: %s %s" % (cfg["family"], cfg["device"])),
        "\t#address-cells = <1>;",
        "",
        "\timages {",
        "\t\tkernel {",
        "\t\t\tdescription = \"Linux kernel\";",
        "\t\t\tdata = /incbin/(%s);" % _dts_str(KERNEL_NAME),
        "\t\t\ttype = \"kernel\";",
        "\t\t\tarch = %s;" % _dts_str(cfg["arch"]),
        "\t\t\tos = \"linux\";",
        "\t\t\tcompression = \"zstd\";",
        "\t\t\tload = %s;" % load,
        "\t\t\tentry = %s;" % load,
        "\t\t};",
        "",
        "\t\tfdt {",
        "\t\t\tdescription = %s;" % _dts_str(cfg["dtb"]),
        "\t\t\tdata = /incbin/(%s);" % _dts_str(cfg["dtb"]),
        "\t\t\ttype = \"flat_dt\";",
        "\t\t\tarch = %s;" % _dts_str(cfg["arch"]),
        "\t\t\tcompression = \"none\";",
        "\t\t};",
        "\t};",
        "",
        "\tconfigurations {",
        "\t\tdefault = \"conf\";",
        "",
        "\t\tconf {",
        "\t\t\tdescription = %s;" % _dts_str(cfg["device"]),
        "\t\t\tkernel = \"kernel\";",
        "\t\t\tfdt = \"fdt\";",
        "\t\t\tbootargs = %s;" % _dts_str(cfg["bootargs"]),
        "\t\t};",
        "\t};",
    ]
    board = cfg.get("board")
    if board:
        # boot.cmd's board check (CU-W40-D16-3): every value a string, read with "fdt get value".
        lines += ["", "\tthimsy {"]
        lines += ["\t\t%s = %s;" % (k, _dts_str(board[k])) for k in ("device", "model", "fdtfile", "enforced")]
        lines += ["\t};"]
    lines += ["};", ""]
    return "\n".join(lines)


# --------------------------------------------------------------------------
# Size checks against the family's DRAM map and slot


def arm64_image_size(data: bytes) -> Optional[int]:
    """image_size (with BSS) from an uncompressed arm64 Image header."""
    if len(data) >= 64 and struct.unpack_from("<I", data, 56)[0] == ARM64_IMAGE_MAGIC:
        size = struct.unpack_from("<Q", data, 16)[0]
        return size or None
    return None


def check_map(cfg: Dict[str, Any], *, fit_len: int,
              kernel_size: Optional[int], fit_sector: int = START_ROOM // SECTOR) -> List[str]:
    problems = []
    if cfg["kernel_load"] % (2 * MIB):
        problems.append("kernel load address is not 2 MiB-aligned")
    fit_room = cfg["header_load"] - cfg["fit_load"]
    if fit_len > fit_room:
        problems.append("FIT is %d bytes; it is read to 0x%x and must end before the "
                        "header at 0x%x (%d bytes)" % (fit_len, cfg["fit_load"],
                                                       cfg["header_load"], fit_room))
    img_len = fit_sector * SECTOR + ((fit_len + SECTOR - 1) // SECTOR) * SECTOR
    if img_len > cfg["boot_slot"]:
        problems.append("boot.img is %d bytes; the boot partition holds %d"
                        % (img_len, cfg["boot_slot"]))
    if kernel_size is not None and cfg["kernel_load"] + kernel_size > cfg["fit_load"]:
        problems.append("the kernel decompresses to %d bytes at 0x%x, over the FIT at 0x%x"
                        % (kernel_size, cfg["kernel_load"], cfg["fit_load"]))
    return problems


# --------------------------------------------------------------------------
# Commands


def find_tool(name: str, override: Optional[str]) -> Optional[str]:
    if override is not None:
        return None if override in ("", "none") else override
    return shutil.which(name)


def need_zstd(override: Optional[str] = None) -> str:
    zstd = find_tool("zstd", override)
    if zstd is None:
        raise ToolMissing("zstd is not on PATH; without it the kernel cannot be checked")
    return zstd


def prepare_kernel(kernel: str, out: str, zstd: Optional[str]) -> None:
    """Write out/Image.zst; what is in it is checked when the FIT is read back."""
    with open(kernel, "rb") as f:
        magic = f.read(len(ZSTD_MAGIC))
    if magic == ZSTD_MAGIC:
        shutil.copyfile(kernel, out)
        return
    if not zstd:
        raise ToolMissing("zstd is not on PATH and %s is not zstd-compressed" % kernel)
    subprocess.run([zstd] + ZSTD_ARGS + ["-q", "-f", "-o", out, kernel], check=True)


def start_problems(start: bytes) -> List[str]:
    """The start system is an EROFS that leaves its first 1024 bytes and the FIT's part free."""
    if len(start) < 2 * EROFS_SUPER or struct.unpack_from("<I", start, EROFS_SUPER)[0] != EROFS_MAGIC:
        return ["the start system is no EROFS"]
    if any(start[:EROFS_SUPER]):
        return ["the start system uses its first %d bytes, where the header goes" % EROFS_SUPER]
    if len(start) > START_ROOM:
        return ["the start system has %d bytes; there is room for %d" % (len(start), START_ROOM)]
    return []


def wrap(fit: bytes, magic: bytes, start: bytes = b"") -> bytes:
    pad = (-len(fit)) % SECTOR
    first = START_ROOM // SECTOR if start else 1
    head = make_header(len(fit), magic, first, len(start)) + start[SECTOR:]
    return head.ljust(first * SECTOR, b"\0") + fit + b"\0" * pad


def with_board(cfg: Dict[str, Any], board_id: Optional[str]) -> Dict[str, Any]:
    if board_id:
        cfg["board"] = read_board_id(board_id, cfg["device"])
    return cfg


def cmd_its(args: argparse.Namespace) -> int:
    cfg = with_board(resolve(args.family, args.device, args.dtb, args.device_json, " ".join(args.bootargs_append)),
                     args.board_id)
    text = write_its(cfg)
    if args.output and args.output != "-":
        with open(args.output, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    else:
        sys.stdout.write(text)
    return 0


def cmd_build(args: argparse.Namespace) -> int:
    cfg = with_board(resolve(args.family, args.device, args.dtb, args.device_json, " ".join(args.bootargs_append)),
                     args.board_id)
    out = args.out_dir
    os.makedirs(out, exist_ok=True)
    kz = os.path.join(out, KERNEL_NAME)
    prepare_kernel(args.kernel, kz, find_tool("zstd", args.zstd))
    dtb_out = os.path.join(out, cfg["dtb"])
    if os.path.abspath(args.dtb_file) != os.path.abspath(dtb_out):
        shutil.copyfile(args.dtb_file, dtb_out)
    its = os.path.join(out, "boot.its")
    with open(its, "w", encoding="utf-8", newline="\n") as f:
        f.write(write_its(cfg))
    mkimage = find_tool("mkimage", args.mkimage)
    if mkimage is None:
        if args.its_only:
            print("wrote %s (mkimage not used)" % its)
            return 0
        raise ToolMissing("mkimage is not on PATH; wrote %s only" % its)
    if not args.start:
        raise FitError("--start is needed: the start system of the boot half")
    with open(args.start, "rb") as f:
        start = f.read()
    zstd = need_zstd(args.zstd)
    itb = os.path.join(out, "boot.itb")
    env = dict(os.environ, SOURCE_DATE_EPOCH="0")   # reproducible: FIT timestamp 0
    subprocess.run([mkimage, "-f", "boot.its", "boot.itb"], cwd=out, env=env, check=True,
                   stdout=subprocess.DEVNULL)
    with open(itb, "rb") as f:
        fit = f.read()
    with open(kz, "rb") as f:
        kdata = f.read()
    with open(dtb_out, "rb") as f:
        ddata = f.read()
    res = verify_fit(fit, cfg, zstd, expect_kernel=kdata, expect_dtb=ddata)
    problems = res["problems"] + start_problems(start) + check_map(
        cfg, fit_len=len(fit), kernel_size=res["kernel"]["image_size"])
    if res.get("bootargs") != cfg["bootargs"]:
        problems.append("bootargs read back differ from those written")
    if res.get("board") != cfg.get("board"):
        problems.append("the /thimsy node read back differs from the board identity written")
    if problems:
        for p in problems:
            print("FAIL: %s" % p)
        return 1
    with open(os.path.join(out, "boot.img"), "wb") as f:
        f.write(wrap(fit, cfg["magic"], start))
    print("wrote %s (%d-byte FIT)" % (os.path.join(out, "boot.img"), len(fit)))
    return 0


def cmd_wrap(args: argparse.Namespace) -> int:
    fam = FAMILIES[args.family]
    with open(args.fit, "rb") as f:
        fit = f.read()
    res = verify_fit(fit, fam, need_zstd())
    problems = res["problems"] + check_map(fam, fit_len=len(fit), kernel_size=res["kernel"]["image_size"],
                                           fit_sector=1)
    if problems:
        for p in problems:
            print("FAIL: %s" % p)
        return 1
    with open(args.output, "wb") as f:
        f.write(wrap(fit, fam["magic"]))
    return 0


def check_boot_img(blob: bytes, family: str, zstd: str) -> Dict[str, Any]:
    fam = FAMILIES[family]
    res: Dict[str, Any] = {"family": family}
    problems: List[str] = []
    first = START_ROOM // SECTOR
    if blob[:4] == struct.pack(">I", FDT_MAGIC):
        fit = blob
        res["header"] = None
    else:
        magic, sectors, first, start_len = parse_header(blob)
        res["header"] = {"magic": magic.decode("latin-1"), "sectors": sectors,
                         "first": first, "start": start_len,
                         "magic_words": magic_words(magic)}
        if magic != fam["magic"]:
            problems.append("header magic %r, expected %r" % (magic, fam["magic"]))
        if start_len:
            problems += start_problems(bytes(SECTOR) + blob[SECTOR:start_len])
        fit = blob[first * SECTOR:(first + sectors) * SECTOR]
        if len(fit) < sectors * SECTOR:
            problems.append("header says %d sectors; the file has fewer" % sectors)
    v = verify_fit(fit, fam, zstd)
    res.update({k: v[k] for k in ("default", "kernel", "fdt", "bootargs", "fdt_size", "board")})
    problems += v["problems"]
    if res["header"] is not None and \
            (v["fdt_size"] + SECTOR - 1) // SECTOR > res["header"]["sectors"]:
        problems.append("the FIT is longer than the header's sector count")
    problems += check_map(fam, fit_len=len(fit), kernel_size=v["kernel"]["image_size"], fit_sector=first)
    res["problems"] = problems
    res["ok"] = not problems
    return res


def add_words(fit: bytes, words: List[str]) -> bytes:
    """The FIT with WORDS at the end of its default configuration's bootargs. The kernel takes the
    last of two words for one parameter, so a word that is there already is overruled."""
    for w in words:
        if not re.fullmatch(r"[!-~]+", w):
            raise FitError("%r is not one word of a command line" % w)
    root, total = read_fdt(fit)
    confs = root.children.get("configurations")
    conf = confs.children.get(confs.str("default") or "") if confs else None
    if conf is None or not conf.str("bootargs"):
        raise FitError("not a boot FIT: no bootargs")
    if any("data-size" in n.props for _path, n in root.walk()):
        raise FitError("a FIT with its data outside is not changed")
    head = list(struct.unpack_from(">10I", fit))
    pos = conf.at["bootargs"]
    old = (len(conf.props["bootargs"]) + 3) & ~3
    if head[3] < head[2] + head[9]:
        raise FitError("the FIT's strings are not behind its nodes")
    value = " ".join([conf.str("bootargs") or ""] + words).encode("ascii") + b"\0"
    data = value + b"\0" * (-len(value) % 4)
    more = len(data) - old
    head[1] += more     # the whole, the strings' place, the nodes' size
    head[3] += more
    head[9] += more
    return struct.pack(">10I", *head) + fit[40:pos - 8] + struct.pack(">I", len(value)) + \
        fit[pos - 4:pos] + data + fit[pos + old:total]


def cmd_words(args: argparse.Namespace) -> int:
    with open(args.image, "rb") as f:
        blob = f.read()
    magic, sectors, first, start_len = parse_header(blob)
    start = bytes(SECTOR) + blob[SECTOR:start_len] if start_len else b""
    new = wrap(add_words(blob[first * SECTOR:(first + sectors) * SECTOR], args.word), magic, start)
    res = check_boot_img(new, args.family, need_zstd())
    if not res["ok"]:
        for p in res["problems"]:
            print("FAIL: %s" % p)
        return 1
    with open(args.output, "wb") as f:
        f.write(new)
    print("%s: %s" % (args.output, res["bootargs"]))
    return 0


def cmd_check(args: argparse.Namespace) -> int:
    with open(args.image, "rb") as f:
        blob = f.read()
    res = check_boot_img(blob, args.family, need_zstd())
    if args.json:
        print(json.dumps(res, indent=2, sort_keys=True))
    else:
        for p in res["problems"]:
            print("FAIL: %s" % p)
        print("%s: %s" % (args.image, "ok" if res["ok"] else "%d problem(s)" % len(res["problems"])))
    return 0 if res["ok"] else 1


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Thimsy's boot FIT (E.6).")
    sub = ap.add_subparsers(dest="cmd")
    sub.required = True

    def device_args(p: argparse.ArgumentParser) -> None:
        p.add_argument("--family", required=True)
        p.add_argument("--device-json", help="the device's device.json (its id, family and dtb)")
        p.add_argument("--device", help="the device id (overrides the JSON)")
        p.add_argument("--dtb", help="the DTB's file name (overrides the JSON)")
        p.add_argument("--bootargs-append", action="append", default=[], help="appended to the bootargs (may be given again)")
        p.add_argument("--board-id", help="the device's board-id (tools/catalog.py): the FIT's /thimsy "
                                          "node, which boot.cmd's board check reads")

    p = sub.add_parser("its", help="write the .its")
    device_args(p)
    p.add_argument("-o", "--output", help="the .its to write (default: stdout)")
    p.set_defaults(func=cmd_its)

    p = sub.add_parser("build", help="kernel + DTB -> boot.its, boot.itb, boot.img")
    device_args(p)
    p.add_argument("--kernel", required=True, help="arm64 Image, or Image.zst")
    p.add_argument("--dtb-file", required=True, help="the compiled DTB")
    p.add_argument("--start", help="the start system, an EROFS (linux/docs/update.md)")
    p.add_argument("--out-dir", required=True)
    p.add_argument("--its-only", action="store_true",
                   help="succeed after writing the .its when mkimage is missing")
    p.add_argument("--mkimage", help="mkimage to use ('none': do not run it)")
    p.add_argument("--zstd", help="zstd to use ('none': as if it were missing)")
    p.set_defaults(func=cmd_build)

    p = sub.add_parser("wrap", help="check a FIT and put the 512-byte header in front of it")
    p.add_argument("--family", required=True, choices=sorted(FAMILIES))
    p.add_argument("fit")
    p.add_argument("output")
    p.set_defaults(func=cmd_wrap)

    p = sub.add_parser("check", help="read a boot.img or FIT back")
    p.add_argument("--family", required=True, choices=sorted(FAMILIES))
    p.add_argument("--json", action="store_true")
    p.add_argument("image")
    p.set_defaults(func=cmd_check)

    p = sub.add_parser("words", help="add words to a boot.img's kernel command line, for a test card")
    p.add_argument("--family", required=True, choices=sorted(FAMILIES))
    p.add_argument("image")
    p.add_argument("output")
    p.add_argument("word", nargs="+")
    p.set_defaults(func=cmd_words)

    args = ap.parse_args(argv)
    try:
        return args.func(args)
    except ToolMissing as exc:
        print("fit: %s" % exc, file=sys.stderr)
        return 3
    except FitError as exc:
        print("fit: %s" % exc, file=sys.stderr)
        return 1 if args.cmd in ("check", "wrap") else 2
    except (OSError, subprocess.CalledProcessError, ValueError) as exc:
        print("fit: %s" % exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
