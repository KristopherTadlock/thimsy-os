#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Linux device catalog, its release lock and the cards file the installer reads.

    catalog.py build    [--linux DIR] [--check]
    catalog.py check    [--linux DIR] [--release] [--sizes FILE]
    catalog.py lock     --release VER --images DIR --out DIR [--linux DIR] [--previous FILE]
                        [--modinfo FILE] [--cache DIR] [--epoch N] [--zstd PATH]
    catalog.py export   --lock FILE --assets-url URL --out DIR [--linux DIR] [--min-installer VER]
    catalog.py board-id --device ID [--linux DIR]

docs/linux/DEVICE-CATALOG.md is the design. In short:

* build: generated/catalog-index.json (thimsy-import --list-only: every ROCKNIX product),
  generated/<family>/firmware.json (the import's firmware lists) or, for a family not
  imported yet, catalog/families.json's reading of ROCKNIX, the device descriptors
  (board/<family>/devices/<id>.json), and the hand overrides (catalog/devices/<id>.json)
  make catalog/catalog.json: one entry per exact device, committed, deterministic, no
  hashes. It also writes board/<family>/devices/<id>.board-id, the board identity
  S04board checks (section 7). No network.
* check: the schema and the rules of section 4.5 (FAT-safe paths, no case-only clashes,
  the firmware fits the family's info FAT by the spec's count, status rules). --release
  also refuses an imported device that is not installable. No network.
* lock: at release time, with the network, after the images are built: every firmware
  file of every installable device fetched once by its URLs and pinned by size and
  sha256; the release's -firmware-fixes.tar; each device's card parts (D13) compressed
  with their bmap, named by hash, listed once; the parity check of the parts against
  genimage's image. Writes thimsy-linux-<release>-lock.json and the assets.
* export: the catalog and the lock make thimsy-linux-<release>-cards.json and the same
  bytes as thimsy-linux-cards.json (for the fixed linux-cards release tag), format 1,
  schema/cards.schema.json. The installer reads only that file. No network.

Standard library only; Python 3.8+.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tarfile
import urllib.request
from collections import OrderedDict
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE / "thimsy-import"))

import gpt_check  # noqa: E402
from thimsy_import import devicejson  # noqa: E402
from thimsy_import import firmware as fwmod  # noqa: E402

CATALOG_SCHEMA = "schema/catalog.schema.json"
CARDS_SCHEMA = "schema/cards.schema.json"
INDEX = "generated/catalog-index.json"
FAMILIES = "catalog/families.json"
OVERRIDES = "catalog/devices"
CATALOG = "catalog/catalog.json"
MIB = 1024 * 1024
FAT_BAD = set('"*:<>?\\|')
PART_OF_IMAGE = OrderedDict([("idbloader.img", "idbloader"), ("u-boot.itb", "uboot"),
                             ("boot.img", "boot"), ("rootfs.erofs", "root"), ("data.ext4", "data")])
INFO_IMAGE = "info.vfat"
OVERRIDE_KEYS = {"id", "status", "reason", "name", "maker", "wave", "boot", "firmware", "notes"}


class CatalogError(Exception):
    pass


def jdump(obj: Any) -> str:
    return json.dumps(obj, indent=2, ensure_ascii=False) + "\n"


def read_json(path: Path) -> Any:
    try:
        return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=OrderedDict)
    except FileNotFoundError:
        raise CatalogError("missing %s" % path)
    except ValueError as e:
        raise CatalogError("%s is not JSON: %s" % (path, e))


def merge(base: Any, over: Any) -> Any:
    return devicejson.merge(base, over)


# --- names -------------------------------------------------------------------------------

def generated_name(pid: str, makers: Dict[str, str]) -> Tuple[str, str]:
    """(maker, name) from a product id: the maker table for the first word, then each word
    upper-cased when it holds a digit, has two letters or fewer or starts like a model
    code (rg, rk, rp, ...), else capitalised."""
    toks = pid.split("-")
    maker = makers.get(toks[0], toks[0].capitalize())
    rest = []
    for t in toks[1:]:
        if re.search(r"\d", t) or len(t) <= 2 or re.match(r"^(rg|rk|rp|xu|cm|mq|ps|pf)", t):
            rest.append(t.upper())
        else:
            rest.append(t.capitalize())
    return maker, " ".join([maker] + rest)


# --- the build ---------------------------------------------------------------------------

def _variant(fam_cfg: dict, entry: dict) -> Tuple[Optional[str], "OrderedDict[str, str]"]:
    v = fam_cfg.get("variants")
    if not v:
        return None, OrderedDict()
    answers: "OrderedDict[str, str]" = OrderedDict()
    base = entry["product"]
    for rule in v.get("suffixes", []):
        if base.endswith(rule["suffix"]):
            base = base[:-len(rule["suffix"])]
            answers[rule["question"]] = rule["answer"]
    for q, a in v.get("default_answers", {}).items():
        answers.setdefault(q, a)
    for q, a in v.get("images", {}).get(entry["image"], {}).items():
        answers[q] = a
    return base, OrderedDict(sorted(answers.items()))


def _reading_firmware(fam: str, fam_cfg: dict, families: dict, rocknix_commit: str) -> Tuple[Optional[list], str]:
    """Entries from families.json's reading of ROCKNIX, for a family not imported yet."""
    r = fam_cfg.get("firmware_reading") or {}
    note = r.get("note") or ""
    if r.get("patterns") != "any.dat":
        return None, ("Firmware list not read: %s The import lists it." % note).strip()
    any_dat = families["any_dat"]
    out = []
    for driver, pat in any_dat["lines"]:
        e = fwmod.Entry(pat, "file", OrderedDict([("kind", "linux-firmware"), ("tag", None), ("path", pat)]),
                        ["%s: %s (read on GitHub)" % (any_dat["path"], pat)])
        e.driver = driver
        e.unexpanded = bool(re.search(r"[*?\[]", pat))
        e.licence_note = "not known until the import reads linux-firmware's WHENCE"
        out.append(e.to_json())
    for pkg in r.get("packages", []):
        if pkg == "extra-firmware":
            files = r.get("extra_firmware")
            if files:
                for f in files:
                    e = fwmod.Entry(f["path"], "file", OrderedDict([
                        ("kind", "rocknix-extra-firmware"), ("commit", "925dfb5efbe5d6c3ca654f81e3e1f367f8492777"),
                        ("path", "%s/%s" % (fam.upper(), f["path"]))]),
                        ["projects/ROCKNIX/packages/linux-firmware/extra-firmware/package.mk: cp -a %s/* "
                         "(read on GitHub)" % fam.upper()])
                    e.licence = "proprietary"
                    e.licence_note = "ROCKNIX extra-firmware, no licence file"
                    out.append(e.to_json())
                continue
        e = fwmod.Entry("*", "file", OrderedDict([("kind", "upstream"), ("package", pkg), ("repo", None),
                                                  ("commit", None), ("path", "*")]),
                        ["projects/ROCKNIX/devices/%s/options FIRMWARE (read on GitHub)" % fam.upper()])
        e.unexpanded = True
        e.licence_note = "not read yet"
        e.note = "files not listed: the import reads the package"
        out.append(e.to_json())
    return out, ("ROCKNIX's lists read on GitHub, patterns not expanded yet: %s" % note).strip()


def _apply_override_firmware(entries: list, ch: dict, packs: list) -> list:
    if not ch:
        return entries
    out = []
    removed = ch.get("remove", [])
    scope = ch.get("scope", {})
    replace = {e["path"]: e for e in ch.get("replace", [])}
    by_pack: "OrderedDict[str, list]" = OrderedDict()
    for e in entries:
        if any(fwmod.seg_match(e["path"], r) or e["path"] == r for r in removed):
            continue
        if e["path"] in replace:
            e = replace[e["path"]]
        pk = next((v for k, v in scope.items() if fwmod.seg_match(e["path"], k) or e["path"] == k), None)
        if pk:
            e = OrderedDict(e)
            e["scope"] = "pack"
            by_pack.setdefault(pk, []).append(e)
            continue
        out.append(e)
    out += list(ch.get("add", []))
    names = {"usb-wifi": "USB Wi-Fi and Bluetooth adapter firmware"}
    for pid, items in by_pack.items():
        packs.append(OrderedDict([("id", pid), ("name", names.get(pid, pid)), ("default", False),
                                  ("firmware", items)]))
    return out


def layout_info(linux: Path, layout: Optional[str]) -> Optional[dict]:
    """The family's layout from its genimage.cfg, read the way gpt_check.py reads it."""
    if not layout:
        return None
    p = linux / layout
    if not p.is_file():
        return None
    images, problems = gpt_check.genimage_layout(p.read_text(encoding="utf-8"))
    if problems or len(images) != 1:
        raise CatalogError("%s: %s" % (layout, "; ".join(problems) or "not exactly one image"))
    return images[0]


def build(linux: Path) -> Tuple["OrderedDict[str, bytes]", List[str]]:
    """The files build writes (relpath -> bytes) and its report lines."""
    index = read_json(linux / INDEX)
    families = read_json(linux / FAMILIES)
    report: List[str] = []
    overrides: Dict[str, dict] = {}
    od = linux / OVERRIDES
    if od.is_dir():
        for p in sorted(od.glob("*.json")):
            o = read_json(p)
            if o.get("id") != p.stem:
                raise CatalogError("%s: id %r is not the file's name" % (p, o.get("id")))
            bad = set(o) - OVERRIDE_KEYS
            if bad:
                raise CatalogError("%s: unknown keys %s" % (p, ", ".join(sorted(bad))))
            overrides[p.stem] = o
    makers = families.get("makers", {})
    names = families.get("names", {})
    fam_docs = []
    devices = []
    seen_ids = set()
    files: "OrderedDict[str, bytes]" = OrderedDict()
    for f in index["families"]:
        FAM = f["family"]
        fam = FAM.lower()
        cfg = families["families"].get(FAM)
        if cfg is None:
            raise CatalogError("%s has no entry for %s" % (FAMILIES, FAM))
        gen_fw_path = linux / "generated" / fam / "firmware.json"
        gen_fw = read_json(gen_fw_path) if gen_fw_path.is_file() else None
        gen_cat_path = linux / "generated" / fam / "catalog.json"
        gen_cat = read_json(gen_cat_path) if gen_cat_path.is_file() else None
        models = {p["id"]: p.get("model") for p in (gen_cat or {}).get("products", [])}
        if gen_fw is not None:
            if gen_fw.get("format") != 2:
                raise CatalogError("%s: format %r, catalog.py reads format 2" % (gen_fw_path, gen_fw.get("format")))
            fam_fw = [OrderedDict(e) for e in gen_fw["entries"]]
            fw_source = "import"
            fw_note = None
            lists = [l["path"] for l in gen_fw.get("lists", []) if l.get("read")]
            fixes = gen_fw.get("fixes", [])
        else:
            fam_fw, fw_note = _reading_firmware(fam, cfg, families, index["rocknix_commit"])
            fw_source = "reading" if fam_fw is not None else "none"
            lists = list((cfg.get("firmware_reading") or {}).get("lists", []))
            fixes = [fx for fx in families.get("rocknix_fixes", [])
                     if all(fwmod.condition_holds(c, {"family": FAM, "target_arch": cfg["target_arch"],
                                                      "kernel_config": {}, "firmware_packages": []})
                            for c in fx.get("when", []))]
        layout = layout_info(linux, cfg.get("layout"))
        questions = []
        if cfg.get("variants"):
            qids = sorted(set(r["question"] for r in cfg["variants"].get("suffixes", []))
                          | set(q for img in cfg["variants"].get("images", {}).values() for q in img))
            for qid in qids:
                q = families["questions"][qid]
                questions.append(OrderedDict([
                    ("id", qid), ("text", q["text"]),
                    ("answers", [OrderedDict([("value", v), ("text", a["text"]), ("how_to_tell", a["how_to_tell"]),
                                              ("picture", a["picture"])]) for v, a in q["answers"].items()])]))
        fdoc = OrderedDict([("family", fam), ("soc", cfg["soc"]), ("target_arch", cfg["target_arch"]),
                            ("wave", cfg["wave"]), ("layout", cfg.get("layout")), ("info_mib", cfg.get("info_mib")),
                            ("questions", questions), ("firmware_source", fw_source), ("firmware_lists", lists)])
        meas = (cfg.get("firmware_reading") or {}).get("measured")
        if meas:
            fdoc["firmware_measured"] = meas
        fdoc["fixes"] = fixes
        fdoc["note"] = cfg.get("info_note")
        fam_docs.append(fdoc)
        for entry in f["entries"]:
            did = entry["id"]
            if did in seen_ids:
                raise CatalogError("two entries named %s" % did)
            seen_ids.add(did)
            ov = overrides.pop(did, {})
            desc_path = linux / "board" / fam / "devices" / (entry["product"] + ".json")
            desc = read_json(desc_path) if desc_path.is_file() else None
            img_cfg = cfg.get("images", {}).get(entry["image"], {})
            if desc is not None:
                status, reason, level = "imported", None, desc.get("status", "imported")
            else:
                status = cfg["status"]
                reason = img_cfg.get("reason", cfg["reason"])
                level = "none"
            status = ov.get("status", status)
            if "reason" in ov:
                reason = ov["reason"]
            model = (desc or {}).get("model") or models.get(entry["product"])
            maker, gname = generated_name(entry["product"], makers)
            if "name" in ov:
                name, nsrc = ov["name"], "override"
            elif model:
                name, nsrc = model, "model"
            elif entry["product"] in names:
                name, nsrc = names[entry["product"]], "table"
            else:
                name, nsrc = gname, "generated"
            maker = ov.get("maker", maker)
            variant_of, variant = _variant(cfg, entry)
            if variant_of is not None and nsrc != "override":
                vname = names.get(variant_of) or generated_name(variant_of, makers)[1]
                name = "%s (%s)" % (vname, variant_label(variant))
                nsrc = "generated"
            boot = merge(OrderedDict(families["boot_default"]), ov.get("boot", {}))
            packs: list = []
            if fam_fw is None:
                fw = None
            else:
                fw = []
                for e in fam_fw:
                    if e.get("load") == "builtin":
                        continue
                    e = OrderedDict(e)
                    e.setdefault("declared_by", [])
                    fw.append(e)
                fw = _apply_override_firmware(fw, ov.get("firmware", {}), packs)
            builtin = sorted(e["path"] for e in (fam_fw or []) if e.get("load") == "builtin")
            blockers = []
            if status != "imported":
                blockers.append("status %s" % status)
            if boot.get("board_id") is None:
                blockers.append("no board identity (DEVICE-CATALOG.md 7)")
            if fw is None:
                blockers.append("firmware list not read")
            elif any(e.get("unexpanded") for e in fw):
                blockers.append("firmware has unexpanded patterns: run thimsy-import with --linux-firmware "
                                "and --extra-firmware")
            if layout is None:
                blockers.append("no card layout")
            elif cfg.get("info_mib"):
                info = next((p for p in layout["partitions"] if p["name"] == "info"), None)
                if info is None or info["size"] != cfg["info_mib"] * MIB:
                    blockers.append("the layout's info partition is %s, the catalog needs %d MiB"
                                    % ("missing" if info is None else "%d bytes" % info["size"], cfg["info_mib"]))
            dev = OrderedDict()
            dev["id"] = did
            dev["family"] = fam
            dev["image"] = entry["image"]
            dev["dtb"] = entry["dtb"]
            dev["product"] = entry["product"]
            dev["model"] = model
            dev["name"] = name
            dev["name_source"] = nsrc
            dev["maker"] = maker
            dev["status"] = status
            dev["reason"] = reason
            dev["level"] = level
            dev["wave"] = ov.get("wave", img_cfg.get("wave", cfg["wave"]))
            dev["variant_of"] = variant_of
            dev["variant"] = variant
            dev["card"] = OrderedDict([("layout", fam if layout is not None else None),
                                       ("min_bytes", cfg["card"]["min_bytes"]),
                                       ("recommended_bytes", cfg["card"]["recommended_bytes"])])
            dev["boot"] = boot
            dev["firmware"] = fw
            dev["firmware_note"] = fw_note
            dev["packs"] = packs
            dev["builtin_firmware"] = builtin
            dev["installable"] = not blockers
            dev["blockers"] = blockers
            dev["notes"] = OrderedDict(ov.get("notes", {}))
            devices.append(dev)
            if status == "imported" and (linux / "board" / fam / "devices").is_dir():
                files["board/%s/devices/%s.board-id" % (fam, did)] = board_id_text(dev).encode("utf-8")
    if overrides:
        raise CatalogError("overrides for devices not in the index: %s" % ", ".join(sorted(overrides)))
    doc = OrderedDict([("format", 1), ("kind", "thimsy-linux-catalog"),
                       ("about", "Written by tools/catalog.py build. Do not edit: change generated/, "
                                 "catalog/families.json or catalog/devices/ and build again."),
                       ("rocknix", OrderedDict([("tag", index["rocknix_tag"]), ("commit", index["rocknix_commit"])])),
                       ("families", fam_docs), ("devices", devices)])
    files[CATALOG] = jdump(doc).encode("utf-8")
    files.move_to_end(CATALOG, last=False)
    n_inst = sum(1 for d in devices if d["installable"])
    report.append("catalog: %d devices in %d families, %d imported, %d installable"
                  % (len(devices), len(fam_docs), sum(1 for d in devices if d["status"] == "imported"), n_inst))
    return files, report


def variant_label(variant: Dict[str, str]) -> str:
    """"DDR3, rev6 panel" for {"ddr": "ddr3", "panel": "rev6"}; the first panel is not named."""
    out = []
    for q, a in variant.items():
        if q == "ddr":
            out.append(a.upper())
        elif q == "panel":
            if a != "original":
                out.append("%s panel" % a)
        else:
            out.append(a)
    return ", ".join(out)


def board_id_text(dev: dict) -> str:
    """The board identity S04board reads: KEY=value lines, no quoting (DEVICE-CATALOG.md 7)."""
    lines = ["# Generated by tools/catalog.py build from linux/catalog. Do not edit.",
             "BOARD_ID_DEVICE=%s" % dev["id"],
             "BOARD_ID_MODEL=%s" % (dev["model"] or dev["name"])]
    b = (dev.get("boot") or {}).get("board_id")
    if not b:
        lines.append("BOARD_ID_KNOWN=0")
    else:
        lines += ["BOARD_ID_KNOWN=1",
                  "BOARD_ID_ADC_IIO=%s" % b["adc"]["iio"],
                  "BOARD_ID_ADC_CHANNEL=%d" % b["adc"]["channel"],
                  "BOARD_ID_ADC_VALUE=%d" % b["adc"]["value"],
                  "BOARD_ID_ADC_TOLERANCE=%d" % b["adc"]["tolerance"],
                  "BOARD_ID_EMMC=%d" % (1 if b["emmc"] else 0)]
    return "\n".join(lines) + "\n"


# --- the FAT count ------------------------------------------------------------------------

def fat_geometry(part_bytes: int) -> Dict[str, int]:
    """The info FAT's shape for a partition size (DEVICE-CATALOG.md 6.1, 6.1.1): FAT16 at
    16 MiB and more, FAT12 below; 512-byte sectors, 1 reserved sector, two FATs, 512 root
    entries; the smallest cluster that keeps the count inside the FAT type's limit."""
    sectors = part_bytes // 512
    bits = 16 if part_bytes >= 16 * MIB else 12
    limit = 65524 if bits == 16 else 4084
    root_sectors = 512 * 32 // 512
    spc = 1
    while True:
        approx = sectors // spc
        fat_sectors = ((approx + 2) * bits // 8 + 511) // 512
        clusters = (sectors - 1 - 2 * fat_sectors - root_sectors) // spc
        if clusters <= limit:
            break
        spc *= 2
        if spc > 128:
            raise CatalogError("no FAT%d cluster size fits %d bytes" % (bits, part_bytes))
    return {"bits": bits, "cluster_bytes": spc * 512, "clusters": clusters, "root_entries": 512}


def _dir_entries(name: str) -> int:
    """Directory entries for one name: 1, plus the long-name entries when the name is not
    a plain upper-case 8.3 name."""
    if re.match(r"^[A-Z0-9_~-]{1,8}(\.[A-Z0-9_~-]{1,3})?$", name):
        return 1
    return 1 + (len(name.encode("utf-16-le")) // 2 + 12) // 13


def clusters_needed(files: List[Tuple[str, int]], cluster: int) -> Tuple[int, int]:
    """(data clusters, root entries) for files (path under the FAT's root, bytes)."""
    dirs: Dict[str, List[str]] = {"": []}
    used = 0
    for path, size in files:
        parts = path.split("/")
        for i in range(1, len(parts)):
            d = "/".join(parts[:i])
            if d not in dirs:
                dirs[d] = []
                dirs["/".join(parts[:i - 1])].append(parts[i - 1])
        dirs["/".join(parts[:-1])].append(parts[-1])
        used += (size + cluster - 1) // cluster
    root = 0
    for d, names in dirs.items():
        n = sum(_dir_entries(x) for x in set(names))
        if d == "":
            root = n
        else:
            used += max(1, ((n + 2) * 32 + cluster - 1) // cluster)
    return used, root


def pack_fits(entries: List[dict], info_bytes: int, sizes: Dict[str, int],
              measured: Optional[dict] = None, bound: Optional[dict] = None) -> Tuple[bool, str]:
    """Whether a device's default firmware fits its info FAT: README.TXT and firmware.json at
    the root, every file under firmware/. Unknown sizes use the family's measured total
    ({"files", "bytes"}) as an upper bound; bound adds such a total in any case."""
    geo = fat_geometry(info_bytes)
    known: List[Tuple[str, int]] = [("README.TXT", 4096), ("firmware.json", 200 + 220 * len(entries))]
    missing = 0
    for e in entries:
        b = e.get("bytes", sizes.get(e["path"]))
        if b is None:
            missing += 1
            continue
        known.append(("firmware/" + e["path"], b))
    used, root = clusters_needed(known, geo["cluster_bytes"])
    totals = [bound] if bound else []
    if missing:
        if not measured:
            return True, "sizes unknown for %d file(s): not counted" % missing
        totals.append(measured)
    for t in totals:
        # an upper bound: every file wastes at most one cluster, its folders a few more
        used += t["bytes"] // geo["cluster_bytes"] + t["files"] + 64
    if root > geo["root_entries"]:
        return False, "%d root entries, the FAT has %d" % (root, geo["root_entries"])
    return used <= geo["clusters"], "%d of %d clusters (%d bytes each)" % (used, geo["clusters"],
                                                                         geo["cluster_bytes"])


# --- check ----------------------------------------------------------------------------------

def path_problems(path: str) -> List[str]:
    out = []
    if not path or path.startswith("/") or path.startswith("./"):
        out.append("not relative")
    if "\\" in path:
        out.append("has a backslash")
    parts = path.split("/")
    if any(p in ("", ".", "..") for p in parts):
        out.append("has an empty, '.' or '..' component")
    if any(ch in FAT_BAD or ord(ch) < 32 for ch in path.replace("/", "")):
        out.append("has a character FAT refuses")
    if any(len(p) > 255 for p in parts):
        out.append("has a component longer than 255")
    if any(p.endswith(".") or p.endswith(" ") for p in parts):
        out.append("has a component ending in a dot or space")
    return out


def check(linux: Path, *, release: bool = False, sizes: Optional[Dict[str, Dict[str, int]]] = None,
          doc: Optional[dict] = None) -> Tuple[List[str], List[str]]:
    """(problems, warnings) for catalog/catalog.json (or doc)."""
    problems: List[str] = []
    warnings: List[str] = []
    doc = doc if doc is not None else read_json(linux / CATALOG)
    schema = read_json(linux / CATALOG_SCHEMA)
    problems += ["schema: %s" % e for e in devicejson.validate(doc, schema)]
    if problems:
        return problems, warnings
    index = read_json(linux / INDEX)
    want = [e["id"] for f in index["families"] for e in f["entries"]]
    have = [d["id"] for d in doc["devices"]]
    if sorted(want) != sorted(have) or len(set(have)) != len(have):
        problems.append("the devices are not exactly the index's entries")
    fams = {f["family"]: f for f in doc["families"]}
    sizes = sizes or {}
    variants: Dict[Tuple[str, str], List[str]] = {}
    for d in doc["devices"]:
        did = d["id"]
        fam = fams.get(d["family"])
        if fam is None:
            problems.append("%s: family %s not listed" % (did, d["family"]))
            continue
        desc = linux / "board" / d["family"] / "devices" / (d["product"] + ".json")
        if d["status"] == "imported" and not desc.is_file():
            problems.append("%s: imported, but %s does not exist" % (did, desc.relative_to(linux).as_posix()))
        if d["status"] in ("deferred", "catalogued") and not d["reason"]:
            problems.append("%s: %s needs a reason" % (did, d["status"]))
        if d["installable"] != (not d["blockers"]):
            problems.append("%s: installable does not match its blockers" % did)
        if d["variant_of"]:
            variants.setdefault((d["family"], d["variant_of"]), []).append(json.dumps(d["variant"], sort_keys=True))
        fw = d["firmware"]
        if fw is None:
            if d["installable"]:
                problems.append("%s: installable with no firmware list" % did)
            continue
        lower: Dict[str, str] = {}
        for e in fw:
            if e.get("unexpanded"):
                if d["installable"]:
                    problems.append("%s: installable with the unexpanded pattern %s" % (did, e["path"]))
                continue
            for p in path_problems(e["path"]):
                problems.append("%s: firmware path %r %s" % (did, e["path"], p))
            key = e["path"].lower()
            if key in lower and lower[key] != e["path"]:
                problems.append("%s: %r and %r differ only by case (the FAT is case insensitive)"
                                % (did, lower[key], e["path"]))
            lower[key] = e["path"]
        if d["installable"] or (release and d["status"] == "imported"):
            if fam["info_mib"]:
                ok, how = pack_fits([e for e in fw if not e.get("unexpanded")], fam["info_mib"] * MIB,
                                    sizes.get(d["family"], {}), fam.get("firmware_measured"))
                if not ok:
                    problems.append("%s: the firmware does not fit the %d MiB info FAT (%s)"
                                    % (did, fam["info_mib"], how))
                else:
                    warnings.append("%s: info FAT %s" % (did, how))
            if d["installable"] and d["boot"]["board_id"] is None:
                problems.append("%s: installable with no board identity" % did)
        if release and d["status"] == "imported" and not d["installable"]:
            problems.append("%s: imported but not installable: %s" % (did, "; ".join(d["blockers"])))
    for (fam, prod), sets in variants.items():
        if len(set(sets)) != len(sets):
            problems.append("%s/%s: two variants with the same answers" % (fam, prod))
    return problems, warnings


# --- lock -------------------------------------------------------------------------------------

class FetchError(Exception):
    pass


class UrlFetcher:
    """HTTPS GET with a content cache keyed by the URL's sha256. Used only by lock."""

    def __init__(self, cache: Optional[Path] = None, timeout: int = 60):
        self.cache = cache
        self.timeout = timeout

    def get(self, url: str) -> bytes:
        key = hashlib.sha256(url.encode("utf-8")).hexdigest()
        if self.cache is not None:
            p = self.cache / key
            if p.is_file():
                return p.read_bytes()
        req = urllib.request.Request(url, headers={"User-Agent": "thimsy-catalog-lock"})
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as r:
                data = r.read()
        except Exception as e:  # noqa: BLE001 - every failure drops the URL
            raise FetchError("%s: %s" % (url, e))
        if self.cache is not None:
            self.cache.mkdir(parents=True, exist_ok=True)
            (self.cache / key).write_bytes(data)
        return data


def source_key(src: dict) -> str:
    kind = src["kind"]
    ref = src.get("tag") or src.get("commit") or ""
    return "%s|%s|%s|%s" % (kind, src.get("package") or "", ref, src["path"])


def urls_for(src: dict, rocknix_commit: str) -> List[str]:
    """The URLs a source's bytes come from (DEVICE-CATALOG.md 4.5); [] for thimsy-release."""
    kind = src["kind"]
    if kind == "linux-firmware":
        tag, path = src["tag"], src["path"]
        if not tag:
            raise CatalogError("linux-firmware %s has no tag" % path)
        return ["https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/%s?h=%s"
                % (path, tag),
                "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/%s/%s" % (tag, path)]
    if kind == "rocknix":
        return ["https://raw.githubusercontent.com/ROCKNIX/distribution/%s/%s" % (rocknix_commit, src["path"])]
    if kind == "rocknix-extra-firmware":
        return ["https://raw.githubusercontent.com/ROCKNIX/extra-firmware/%s/%s" % (src["commit"], src["path"])]
    if kind == "upstream":
        repo, commit = src.get("repo"), src.get("commit")
        m = re.match(r"^https://github\.com/([^/]+/[^/]+?)(?:\.git)?/?$", repo or "")
        if not m or not commit:
            raise CatalogError("upstream %s %s: no raw URL known (repo %r, commit %r)"
                               % (src.get("package"), src["path"], repo, commit))
        return ["https://raw.githubusercontent.com/%s/%s/%s" % (m.group(1), commit, src["path"])]
    if kind == "thimsy-release":
        return []
    raise CatalogError("source kind %s not known" % kind)


def fetch_one(urls: List[str], fetcher, what: str) -> Tuple[bytes, List[str], List[str]]:
    """(bytes, the URLs that gave them, report lines). Every working URL must agree."""
    data = None
    good: List[str] = []
    notes: List[str] = []
    for u in urls:
        try:
            got = fetcher.get(u)
        except FetchError as e:
            notes.append("dropped %s" % e)
            continue
        if data is None:
            data = got
        elif got != data:
            raise CatalogError("%s: %s gives other bytes than %s" % (what, u, good[0]))
        good.append(u)
    if data is None:
        raise CatalogError("%s: no URL works (%s)" % (what, "; ".join(notes)))
    return data, good, notes


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def bmap(data: bytes, block: int = 4096) -> bytes:
    """bmap 2.0 for an image: every block that is not all zeros is mapped, in ranges, each
    with its sha256; BmapFileChecksum over the file with that field as 64 zeros."""
    n = (len(data) + block - 1) // block
    ranges: List[Tuple[int, int]] = []
    zero = bytes(block)
    start = None
    for i in range(n):
        chunk = data[i * block:(i + 1) * block]
        mapped = chunk != zero[:len(chunk)]
        if mapped and start is None:
            start = i
        if not mapped and start is not None:
            ranges.append((start, i - 1))
            start = None
    if start is not None:
        ranges.append((start, n - 1))
    mapped = sum(b - a + 1 for a, b in ranges)
    lines = ['<?xml version="1.0" ?>', '<bmap version="2.0">',
             "    <ImageSize> %d </ImageSize>" % len(data),
             "    <BlockSize> %d </BlockSize>" % block,
             "    <BlocksCount> %d </BlocksCount>" % n,
             "    <MappedBlocksCount> %d </MappedBlocksCount>" % mapped,
             "    <ChecksumType> sha256 </ChecksumType>",
             "    <BmapFileChecksum> %s </BmapFileChecksum>" % ("0" * 64),
             "    <BlockMap>"]
    for a, b in ranges:
        h = sha256(data[a * block:(b + 1) * block])
        lines.append('        <Range chksum="%s"> %s </Range>' % (h, str(a) if a == b else "%d-%d" % (a, b)))
    lines += ["    </BlockMap>", "</bmap>", ""]
    text = "\n".join(lines)
    return text.replace("0" * 64, sha256(text.encode("utf-8")), 1).encode("utf-8")


def zstd_cli(path: Optional[str]) -> Callable[[bytes], bytes]:
    def compress(data: bytes) -> bytes:
        exe = path or "zstd"
        r = subprocess.run([exe, "-19", "-T0", "-q", "-c"], input=data, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE)
        if r.returncode != 0:
            raise CatalogError("zstd failed: %s" % r.stderr.decode(errors="replace").strip())
        return r.stdout
    return compress


def fixes_tar(members: Dict[str, bytes], epoch: int) -> bytes:
    """The release's -firmware-fixes.tar: members by path, sorted, fixed time and owner."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.PAX_FORMAT) as t:
        for path in sorted(members):
            data = members[path]
            ti = tarfile.TarInfo(path)
            ti.size = len(data)
            ti.mtime = epoch
            ti.mode = 0o644
            ti.uid = ti.gid = 0
            ti.uname = ti.gname = ""
            t.addfile(ti, io.BytesIO(data))
    return buf.getvalue()


def read_modinfo(path: Optional[Path]) -> Dict[str, List[str]]:
    """firmware path -> modules, from lines "<module>\t<firmware>" (the release build writes
    them with modinfo -F firmware over the card's modules and modules.builtin.modinfo)."""
    out: Dict[str, List[str]] = {}
    if path is None:
        return out
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        mod, _, fw = line.partition("\t")
        if fw:
            out.setdefault(fw.strip(), [])
            if mod.strip() not in out[fw.strip()]:
                out[fw.strip()].append(mod.strip())
    return out


def parity(img_path: Path, layout: dict, part_files: Dict[str, Path], info_file: Optional[Path],
           release: str, device: str) -> List[str]:
    """The parts placed by the layout give genimage's image: each region's bytes, and the
    GPT's entries as gpt_check.py reads them (names, types, offsets, sizes, pinned GUIDs)."""
    probs: List[str] = []
    data_of = dict(part_files)
    if info_file is not None:
        data_of["info"] = info_file
    names = [p["name"] for p in layout["partitions"] if p["in_table"]]
    pinned = gpt_check.pinned_guids(release, device, names)
    img = gpt_check.Image(str(img_path), 512)
    try:
        if img.size != layout["size"]:
            probs.append("image is %d bytes, the layout %d" % (img.size, layout["size"]))
        for p in layout["partitions"]:
            src = data_of.get(p["name"])
            if src is None:
                continue
            part = src.read_bytes()
            if len(part) > p["size"]:
                probs.append("%s: part is %d bytes, its region %d" % (p["name"], len(part), p["size"]))
                continue
            got = img.read_at(p["offset"], p["size"])
            if got[:len(part)] != part:
                probs.append("%s: the image's bytes differ from the part" % p["name"])
            elif any(got[len(part):]):
                probs.append("%s: the image has bytes after the part in its region" % p["name"])
        rep = gpt_check.Report()
        h = gpt_check.parse_header(img.read(1), 512, rep, "primary", 1, img.size // 512 - 1)
        if h is None:
            probs.append("no primary GPT")
            return probs
        raw = img.read(h["entries_lba"], h["_entries_sectors"])
        entries = gpt_check.parse_entries(raw, h, rep)
        if h["disk_guid"] != pinned["disk"]:
            probs.append("disk GUID %s is not the pinned %s" % (h["disk_guid"], pinned["disk"]))
        table = [p for p in layout["partitions"] if p["in_table"]]
        if [e.name for e in entries] != [p["name"] for p in table]:
            probs.append("GPT names %s, the layout %s" % ([e.name for e in entries], [p["name"] for p in table]))
        for e, p in zip(entries, table):
            if e.type_guid != p["type"]:
                probs.append("%s: type %s, the layout %s" % (p["name"], e.type_guid, p["type"]))
            if e.first_lba * 512 != p["offset"] or e.sectors * 512 != p["size"]:
                probs.append("%s: at %d, %d bytes; the layout %d, %d" % (p["name"], e.first_lba * 512,
                                                                        e.sectors * 512, p["offset"], p["size"]))
            if e.part_guid != pinned[p["name"]]:
                probs.append("%s: GUID %s is not the pinned %s" % (p["name"], e.part_guid, pinned[p["name"]]))
        probs += ["gpt: %s" % m for m in rep.errors]
    finally:
        img.close()
    return probs


def lock(linux: Path, release: str, images: Path, out: Path, fetcher, *, compress: Callable[[bytes], bytes],
         previous: Optional[Path] = None, modinfo: Optional[Path] = None, epoch: int = 0,
         rocknix_tree: Optional[Path] = None) -> Tuple[Path, List[str]]:
    """Pin every firmware file and card part of the installable devices; write the assets
    and thimsy-linux-<release>-lock.json into out. Returns (lock path, report)."""
    if not re.match(r"^[0-9A-Za-z][0-9A-Za-z.+-]*$", release):
        raise CatalogError("release %r is not a plain version" % release)
    cat = read_json(linux / CATALOG)
    problems, _w = check(linux, doc=cat)
    if problems:
        raise CatalogError("the catalog fails its check:\n  " + "\n  ".join(problems))
    devices = [d for d in cat["devices"] if d["installable"]]
    if not devices:
        raise CatalogError("no installable device: nothing to lock")
    report: List[str] = []
    out.mkdir(parents=True, exist_ok=True)
    rcommit = cat["rocknix"]["commit"]
    files: "OrderedDict[str, OrderedDict]" = OrderedDict()
    fixes: Dict[str, bytes] = {}
    patches: Dict[str, str] = {}
    declared = read_modinfo(modinfo)
    dev_out: "OrderedDict[str, OrderedDict]" = OrderedDict()
    parts: "OrderedDict[str, OrderedDict]" = OrderedDict()
    fams = {f["family"]: f for f in cat["families"]}
    for d in devices:
        entries = list(d["firmware"]) + [e for p in d["packs"] for e in p["firmware"]]
        dfw: "OrderedDict[str, OrderedDict]" = OrderedDict()
        for e in entries:
            src = e["source"]
            key = source_key(src)
            if key not in files:
                if src["kind"] == "thimsy-release":
                    mf = e.get("made_from") or {}
                    if "patch" not in mf:
                        raise CatalogError("%s: thimsy-release %s has no made_from patch" % (d["id"], e["path"]))
                    if mf["patch"] not in patches:
                        if rocknix_tree is not None:
                            patches[mf["patch"]] = (rocknix_tree / mf["patch"]).read_text(encoding="utf-8")
                        else:
                            data, _g, _n = fetch_one(urls_for({"kind": "rocknix", "path": mf["patch"]}, rcommit),
                                                     fetcher, mf["patch"])
                            patches[mf["patch"]] = data.decode("utf-8")
                    text = fwmod.patch_added_text(patches[mf["patch"]], src["path"])
                    if text is None:
                        raise CatalogError("%s: %s adds no %s" % (d["id"], mf["patch"], src["path"]))
                    data = text.encode("utf-8")
                    fixes[src["path"]] = data
                    urls = ["fixes-tar:%s" % src["path"]]
                else:
                    data, urls, notes = fetch_one(urls_for(src, rcommit), fetcher, "%s %s" % (d["id"], e["path"]))
                    report += ["%s: %s" % (e["path"], n) for n in notes]
                files[key] = OrderedDict([("bytes", len(data)), ("sha256", sha256(data)), ("urls", urls)])
            dfw[e["path"]] = OrderedDict([("source", key), ("declared_by", declared.get(e["path"], []))])
        undeclared = [p for p, v in dfw.items() if not v["declared_by"] and not p.startswith("LICENCES/")]
        if declared:
            report.append("%s: %d of %d files declared by no built driver (pack candidates, kept)"
                          % (d["id"], len(undeclared), len(dfw)))
            missing = sorted(set(declared) - set(dfw) - set(d["builtin_firmware"]))
            if missing:
                report.append("%s: drivers declare %d file(s) the list lacks: %s"
                              % (d["id"], len(missing), ", ".join(missing[:10])))
        # the card's parts
        fam = fams[d["family"]]
        layout = layout_info(linux, fam["layout"])
        cards = images / "cards" / d["id"]
        part_files: Dict[str, Path] = {}
        dparts: "OrderedDict[str, str]" = OrderedDict()
        for p in layout["partitions"]:
            name = PART_OF_IMAGE.get(p["image"] or "")
            if name is None:
                continue
            src = cards / p["image"]
            if not src.is_file():
                raise CatalogError("%s: missing part %s" % (d["id"], src))
            part_files[p["name"]] = src
            raw = src.read_bytes()
            h = sha256(raw)
            if h not in parts:
                z = compress(raw)
                bm = bmap(raw)
                fname = "thimsy-linux-%s-%s-%s.zst" % (release, name, h[:12])
                (out / fname).write_bytes(z)
                (out / (fname[:-4] + ".bmap")).write_bytes(bm)
                parts[h] = OrderedDict([("name", name), ("file", fname), ("bytes", len(raw)), ("sha256", h),
                                        ("zst_bytes", len(z)), ("zst_sha256", sha256(z)),
                                        ("bmap", fname[:-4] + ".bmap"), ("bmap_sha256", sha256(bm))])
            elif parts[h]["name"] != name:
                raise CatalogError("%s: the same bytes as part %s are used as %s" % (d["id"], parts[h]["name"], name))
            dparts[name] = h
        info = cards / INFO_IMAGE
        img = images / ("thimsy-%s.img" % d["id"])
        if not img.is_file():
            raise CatalogError("%s: missing genimage's image %s" % (d["id"], img))
        probs = parity(img, layout, part_files, info if info.is_file() else None, release, d["id"])
        if probs:
            raise CatalogError("%s: the parts do not give genimage's image:\n  %s" % (d["id"], "\n  ".join(probs)))
        dev_out[d["id"]] = OrderedDict([("parts", dparts), ("firmware", dfw)])
    tar_rec = None
    if fixes:
        tar = fixes_tar(fixes, epoch)
        tname = "thimsy-linux-%s-firmware-fixes.tar" % release
        (out / tname).write_bytes(tar)
        tar_rec = OrderedDict([("file", tname), ("bytes", len(tar)), ("sha256", sha256(tar)),
                               ("members", sorted(fixes))])
    mv = 1
    if previous is not None and previous.is_file():
        prev = read_json(previous)
        if prev.get("release") == release:
            mv = int(prev.get("manifest_version", 0)) + 1
    doc = OrderedDict([("format", 1), ("kind", "thimsy-linux-lock"), ("release", release),
                       ("manifest_version", mv),
                       ("catalog_sha256", sha256((linux / CATALOG).read_bytes())),
                       ("rocknix", cat["rocknix"]), ("files", files), ("parts", parts),
                       ("fixes_tar", tar_rec), ("devices", dev_out), ("report", report)])
    lp = out / ("thimsy-linux-%s-lock.json" % release)
    lp.write_text(jdump(doc), encoding="utf-8", newline="\n")
    return lp, report


# --- export ------------------------------------------------------------------------------------

def layout_doc(lay: dict, devices: List[str], release: str) -> "OrderedDict":
    regions = []
    info = None
    last = None
    n = 0
    for p in lay["partitions"]:
        r = OrderedDict([("name", p["name"]), ("offset", p["offset"]), ("size", p["size"])])
        if p["in_table"]:
            n += 1
            r["index"] = n
            r["type"] = p["type"]
        else:
            r["index"] = None
            r["type"] = None
        r["part"] = PART_OF_IMAGE.get(p["image"] or "")
        if p["name"] == "info":
            info = OrderedDict([("index", n), ("offset", p["offset"]), ("size", p["size"]),
                                ("fat", "fat16" if p["size"] >= 16 * MIB else "fat12"),
                                ("label", "THIMSY-INFO")])
        regions.append(r)
        if p["in_table"]:
            last = p
    if info is None or last is None:
        raise CatalogError("layout %s has no info entry" % lay["name"])
    end = last["offset"] + last["size"]
    names = [p["name"] for p in lay["partitions"] if p["in_table"]]
    return OrderedDict([("image_bytes", lay["size"]), ("sector_bytes", 512), ("regions", regions),
                        ("info", info),
                        ("games", OrderedDict([("index", n + 1), ("start", end + gpt_check.GAMES_GAP_MIB * MIB),
                                               ("label", "THIMSY")])),
                        ("pinned_guids", OrderedDict((d, gpt_check.pinned_guids(release, d, names))
                                                     for d in devices))])


def export(linux: Path, lock_path: Path, assets_url: str, out: Path, min_installer: str = "0.1.0") -> List[Path]:
    """Write thimsy-linux-<release>-cards.json and thimsy-linux-cards.json (the same bytes)."""
    if not re.match(r"^(https://|file://)\S+/$", assets_url):
        raise CatalogError("--assets-url must be an https:// (or test file://) URL ending in /")
    cat = read_json(linux / CATALOG)
    lk = read_json(lock_path)
    if lk.get("kind") != "thimsy-linux-lock" or lk.get("format") != 1:
        raise CatalogError("%s is not a format 1 lock" % lock_path)
    if lk["catalog_sha256"] != sha256((linux / CATALOG).read_bytes()):
        raise CatalogError("the catalog changed since the lock: lock again")
    release = lk["release"]
    fams = {f["family"]: f for f in cat["families"]}
    by_fam: Dict[str, List[str]] = {}
    for did in lk["devices"]:
        d = next(x for x in cat["devices"] if x["id"] == did)
        by_fam.setdefault(d["family"], []).append(did)
    layouts = OrderedDict()
    for fam in sorted(by_fam):
        layouts[fam] = layout_doc(layout_info(linux, fams[fam]["layout"]), by_fam[fam], release)
    parts = OrderedDict()
    for h, p in lk["parts"].items():
        q = OrderedDict(p)
        q["url"] = assets_url + p["file"]
        q["bmap_url"] = assets_url + p["bmap"]
        parts[h] = q
    tar = lk.get("fixes_tar")
    tar_url = (assets_url + tar["file"]) if tar else None
    devices = []
    for d in cat["devices"]:
        dd = OrderedDict()
        for k in ("id", "family", "image", "dtb", "name", "maker", "status", "reason", "level", "wave",
                  "variant_of", "variant", "card", "boot"):
            dd[k] = d[k]
        locked = lk["devices"].get(d["id"])
        dd["installable"] = locked is not None
        dd["blockers"] = d["blockers"] if locked is None else []
        if locked is not None:
            dd["parts"] = locked["parts"]

            def locked_fw(e: dict) -> "OrderedDict":
                rec = lk["files"][locked["firmware"][e["path"]]["source"]]
                f = OrderedDict([("path", e["path"]), ("purpose", e["purpose"]), ("bytes", rec["bytes"]),
                                 ("sha256", rec["sha256"]),
                                 ("urls", [u for u in rec["urls"] if not u.startswith("fixes-tar:")])])
                if e["source"]["kind"] == "thimsy-release":
                    f["fixes_tar_member"] = e["source"]["path"]
                f["source"] = ("%s %s" % (e["source"]["kind"], e["source"].get("tag") or e["source"].get("commit")
                                          or "")).strip()
                f["licence"] = e["licence"]
                f["licence_files"] = e["licence_files"]
                if e.get("link_to"):
                    f["link_to"] = e["link_to"]
                return f
            dd["firmware"] = [locked_fw(e) for e in d["firmware"]]
            dd["packs"] = [OrderedDict([("id", p["id"]), ("name", p["name"]), ("default", p["default"]),
                                        ("firmware", [locked_fw(x) for x in p["firmware"]])]) for p in d["packs"]]
        else:
            dd["parts"] = None
            dd["firmware"] = None
            dd["packs"] = []
        devices.append(dd)
    questions = OrderedDict((f["family"], f["questions"]) for f in cat["families"] if f["questions"])
    doc = OrderedDict([("kind", "thimsy-linux-cards"), ("format", 1), ("release", release),
                       ("manifest_version", lk["manifest_version"]), ("min_installer", min_installer),
                       ("rocknix", cat["rocknix"]),
                       ("fixes_tar", None if not tar else OrderedDict([("url", tar_url), ("bytes", tar["bytes"]),
                                                                       ("sha256", tar["sha256"])])),
                       ("layouts", layouts), ("parts", parts), ("questions", questions), ("devices", devices)])
    errs = devicejson.validate(doc, read_json(linux / CARDS_SCHEMA))
    if errs:
        raise CatalogError("the cards file fails its schema:\n  " + "\n  ".join(errs))
    data = jdump(doc).encode("utf-8")
    out.mkdir(parents=True, exist_ok=True)
    paths = [out / ("thimsy-linux-%s-cards.json" % release), out / "thimsy-linux-cards.json"]
    for p in paths:
        p.write_bytes(data)
    return paths


# --- the command line ------------------------------------------------------------------------

def write_files(linux: Path, files: Dict[str, bytes], check_only: bool) -> List[str]:
    changed = []
    for rel, data in files.items():
        p = linux / rel
        if p.is_file() and p.read_bytes() == data:
            continue
        changed.append(rel)
        if not check_only:
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
    return changed


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(prog="catalog.py", description="The Linux device catalog (DEVICE-CATALOG.md).")
    ap.add_argument("--linux", default=str(LINUX), help="the linux/ tree (default: this tool's)")
    sub = ap.add_subparsers(dest="cmd")
    b = sub.add_parser("build")
    b.add_argument("--check", action="store_true", help="report differences, write nothing")
    c = sub.add_parser("check")
    c.add_argument("--release", action="store_true", help="every imported device must be installable")
    c.add_argument("--sizes", help="JSON {family: {path: bytes}} of known firmware sizes")
    lk = sub.add_parser("lock")
    lk.add_argument("--release", required=True)
    lk.add_argument("--images", required=True, help="the hardware build's images directory")
    lk.add_argument("--out", required=True)
    lk.add_argument("--previous", help="the last lock of this release (manifest_version goes up)")
    lk.add_argument("--modinfo", help="'module<TAB>firmware' lines for declared_by")
    lk.add_argument("--cache", help="a download cache directory")
    lk.add_argument("--rocknix", help="a ROCKNIX checkout at the catalog's commit, for the patches")
    lk.add_argument("--epoch", type=int, default=int(os.environ.get("SOURCE_DATE_EPOCH", "0") or 0))
    lk.add_argument("--zstd", help="the zstd program (default: zstd on PATH)")
    ex = sub.add_parser("export")
    ex.add_argument("--lock", required=True)
    ex.add_argument("--assets-url", required=True, help="where the release's assets are, ending in /")
    ex.add_argument("--out", required=True)
    ex.add_argument("--min-installer", default="0.1.0")
    bi = sub.add_parser("board-id")
    bi.add_argument("--device", required=True)
    args = ap.parse_args(argv)
    linux = Path(args.linux)
    try:
        if args.cmd == "build":
            files, report = build(linux)
            for line in report:
                print(line)
            changed = write_files(linux, files, args.check)
            for rel in changed:
                print("%s %s" % ("differs:" if args.check else "wrote", rel))
            return 1 if (args.check and changed) else 0
        if args.cmd == "check":
            sizes = read_json(Path(args.sizes)) if args.sizes else None
            problems, warnings = check(linux, release=args.release, sizes=sizes)
            for w in warnings:
                print("note: %s" % w)
            for p in problems:
                print("problem: %s" % p, file=sys.stderr)
            return 1 if problems else 0
        if args.cmd == "lock":
            fetcher = UrlFetcher(Path(args.cache) if args.cache else None)
            lp, report = lock(linux, args.release, Path(args.images), Path(args.out), fetcher,
                              compress=zstd_cli(args.zstd),
                              previous=Path(args.previous) if args.previous else None,
                              modinfo=Path(args.modinfo) if args.modinfo else None, epoch=args.epoch,
                              rocknix_tree=Path(args.rocknix) if args.rocknix else None)
            for line in report:
                print(line)
            print("wrote %s" % lp)
            return 0
        if args.cmd == "export":
            for p in export(linux, Path(args.lock), args.assets_url, Path(args.out), args.min_installer):
                print("wrote %s" % p)
            return 0
        if args.cmd == "board-id":
            cat = read_json(linux / CATALOG)
            d = next((x for x in cat["devices"] if x["id"] == args.device), None)
            if d is None:
                raise CatalogError("no device %s in the catalog" % args.device)
            sys.stdout.write(board_id_text(d))
            return 0
        ap.print_help()
        return 2
    except CatalogError as e:
        print("catalog.py: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
