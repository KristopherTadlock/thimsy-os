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
  hashes. The family's list, with its Thimsy additions (families.json's thimsy_additions:
  linux-firmware files beyond ROCKNIX's pool that a driver asks for, OA-65), is the pool;
  each device's list is the pool files its own hardware loads (OA-62):
  catalog/hardware.json names the device's components and its
  own files, catalog/components.json gives each component's path patterns, and the
  optional packs (USB adapters) come from the same pool. It also writes
  board/<family>/devices/<id>.board-id, the board identity S04board checks (section 7).
  It reports each family's info size (OA-63): its largest device, the step that holds
  that device's list, the 32 MiB of padding and the room left. No network.
* check: the schema, each imported device's descriptor against device.schema.json (with its
  device.d/ blocks), and the rules of section 4.5 (FAT-safe paths, no case-only clashes,
  link targets on the card, the firmware fits the family's info FAT by the spec's count,
  status rules, no installable device of a family whose board check is not enforced), and
  each family's info size (section 6.1, OA-63): a multiple of 32 MiB; while info_fixed is
  false, the smallest step that holds the family's largest single device's list (its packs
  that are on by default included) plus 32 MiB of padding; once it is true, kept, and that
  list must still fit it; and whether the largest device's list with each optional pack
  fits. --release also refuses an imported device that is not installable. No network.
* lock: at release time, with the network, after the images are built: every firmware
  file of every installable device fetched once by its URLs and pinned by size and
  sha256; the release's -firmware-fixes.tar; each device's card parts (D13) compressed
  with their bmap, named by hash, listed once; the parity check of the parts against
  genimage's image; each device's default firmware counted against its info FAT with the
  fetched sizes, and each optional pack with it; with --modinfo, a note for each device
  file no module of the device's hardware declares. Writes thimsy-linux-<release>-lock.json
  and the assets.
* export: the catalog and the lock make thimsy-linux-<release>-cards.json and the same
  bytes as thimsy-linux-cards.json (for the fixed linux-cards release tag), format 1,
  schema/cards.schema.json, in the shape the installer's linuxcat.rs reads (installer
  docs/engine-protocol.md, "The cards file (format 1)"). The installer reads only that
  file. No network.

Standard library only; Python 3.8+.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tarfile
import urllib.parse
import urllib.request
from collections import OrderedDict
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE / "thimsy-import"))

import card_image  # noqa: E402
import gpt_check  # noqa: E402
from thimsy_import import devicejson  # noqa: E402
from thimsy_import import firmware as fwmod  # noqa: E402

CATALOG_SCHEMA = "schema/catalog.schema.json"
# device.json's schema, with its block files in schema/device.d/ (CU-REG-BUILD), which
# devicejson.load_schema inlines.
DEVICE_SCHEMA = "schema/device.schema.json"
CARDS_SCHEMA = "schema/cards.schema.json"
INDEX = "generated/catalog-index.json"
FAMILIES = "catalog/families.json"
OVERRIDES = "catalog/devices"
COMPONENTS = "catalog/components.json"
HARDWARE = "catalog/hardware.json"
COMPONENTS_SCHEMA = "schema/components.schema.json"
HARDWARE_SCHEMA = "schema/hardware.schema.json"
CATALOG = "catalog/catalog.json"
README_TEMPLATE = "board/common/card-info/README.txt"
MIB = 1024 * 1024
FAT_BAD = set('"*:<>?\\|')
PART_OF_IMAGE = OrderedDict([("idbloader.img", "idbloader"), ("u-boot.itb", "uboot"),
                             ("boot.img", "boot"), ("rootfs.erofs", "root"), ("data.ext4", "data")])
INFO_IMAGE = "info.vfat"
INFO_STEP_MIB = 32      # OA-61: an info partition is a whole number of 32 MiB steps
INFO_PADDING_MIB = 32   # OA-63: added to the step that holds the largest device's list
INFO_MAX_MIB = 256      # the largest info_mib schema/catalog.schema.json allows
OVERRIDE_KEYS = {"id", "status", "reason", "name", "maker", "wave", "boot", "firmware", "notes"}
GLOB = re.compile(r"[*?\[]")
NAMED_FROM = "named from the pool's "


class CatalogError(Exception):
    pass


def jdump(obj: Any) -> str:
    return json.dumps(obj, indent=2, ensure_ascii=False) + "\n"


def _object(pairs: List[Tuple[str, Any]]) -> "OrderedDict[str, Any]":
    """A JSON object; a key written twice is an error (json keeps the last one, silently)."""
    out: "OrderedDict[str, Any]" = OrderedDict()
    for k, v in pairs:
        if k in out:
            raise ValueError("the key %r is there twice in one object" % k)
        out[k] = v
    return out


def read_json(path: Path) -> Any:
    try:
        return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=_object)
    except FileNotFoundError:
        raise CatalogError("missing %s" % path)
    except ValueError as e:
        raise CatalogError("%s is not JSON: %s" % (path, e))


def put_file(path: Path, data: bytes) -> None:
    """Write a file whole: a run that is stopped leaves the old one, never half of the new."""
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_bytes(data)
    os.replace(str(tmp), str(path))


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
        if note:
            return None, "Firmware list not read yet: %s%s The import will list the files." % (note[:1].lower(), note[1:])
        return None, "Firmware list not read yet. The import will list the files."
    any_dat = families["any_dat"]
    out = []
    for comment, pat in any_dat["lines"]:
        e = fwmod.Entry(pat, "file", OrderedDict([("kind", "linux-firmware"), ("tag", None), ("path", pat)]),
                        ["%s: %s (read on GitHub)" % (any_dat["path"], pat)])
        e.comment = comment or None
        e.driver = fwmod.dat_driver(comment)
        e.unexpanded = bool(re.search(r"[*?\[]", pat))
        e.licence_note = "not known until the import reads linux-firmware's WHENCE"
        out.append(e.to_json())
    if r.get("regdb"):
        rd = families["wireless_regdb"]
        for f in rd["files"]:
            e = fwmod.Entry(f, "file", OrderedDict([("kind", "upstream"), ("package", rd["package"]),
                                                    ("repo", None), ("commit", None), ("path", f)]),
                            [rd["origin"]])
            e.licence = rd["licence"]
            e.licence_note = "wireless-regdb's LICENSE (%s), the whole package" % rd["licence"]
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


def _apply_override_firmware(entries: list, ch: dict, packs: list, pack_names: Dict[str, str]) -> list:
    """An override's firmware changes (DEVICE-CATALOG.md 4.6): remove, replace, add, and
    scope (files moved into a pack: the device's pack of that id, or a new one, off). A
    remove, replace or scope that names no file of the device's list is an error: a mistyped
    or outdated one would leave the file as it was."""
    if not ch:
        return entries
    out = []
    removed = ch.get("remove", [])
    scope = ch.get("scope", {})
    replace = {e["path"]: e for e in ch.get("replace", [])}
    by_pack: "OrderedDict[str, list]" = OrderedDict()
    for what, names in (("remove", removed), ("replace", replace), ("scope", scope)):
        for n in names:
            if not any(e["path"] == n or (what != "replace" and fwmod.seg_match(e["path"], n)) for e in entries):
                raise CatalogError("an override's %s names %s, which is not in the device's list" % (what, n))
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
    for pid, items in by_pack.items():
        pk = next((p for p in packs if p["id"] == pid), None)
        if pk is None:
            if pid not in pack_names:
                raise CatalogError("an override scopes files to the pack %r, which %s does not name"
                                   % (pid, COMPONENTS))
            pk = OrderedDict([("id", pid), ("name", pack_names[pid]), ("default", False), ("firmware", [])])
            packs.append(pk)
        have = {e["path"] for e in pk["firmware"]}
        pk["firmware"] += [e for e in items if e["path"] not in have]
    return out


# --- per-device lists (OA-62) -------------------------------------------------------------

def split_pattern(pattern: str) -> Tuple[Optional[str], str]:
    """("package", "path") for "package:path", (None, path) otherwise. A FAT path never holds
    a colon, so the colon is free for naming a package."""
    if ":" in pattern:
        pkg, _, path = pattern.partition(":")
        return pkg, path
    return None, pattern


def pool_match(pattern: str, entry: dict) -> Optional["OrderedDict"]:
    """The part of a pool entry a component's pattern names, or None. A bare pattern names
    linux-firmware, ROCKNIX and extra-firmware entries; "package:path" names the files of
    that upstream package. An entry that is itself a pattern (a list not expanded yet) gives
    the pattern's narrower name: a concrete path from "rt*/*" for "rtw88/rtw8821c_fw.bin",
    still a pattern when the name is one."""
    pkg, pat = split_pattern(pattern)
    src = entry["source"]
    if (src.get("kind") == "upstream") != (pkg is not None):
        return None
    if pkg is not None and src.get("package") != pkg:
        return None
    path = entry["path"]
    if path == pat or fwmod.seg_match(path, pat):
        return entry
    # "*" stands for a package's files not listed yet, at any depth
    if not entry.get("unexpanded") or not (path == "*" or fwmod.seg_match(pat, path)):
        return None
    e = copy.deepcopy(entry)
    sp = e["source"]["path"]
    if sp == path:
        e["source"]["path"] = pat
    elif sp.endswith("/" + path):
        e["source"]["path"] = sp[:len(sp) - len(path)] + pat
    else:
        raise CatalogError("cannot name %s from the pool entry %s (source path %s)" % (pat, path, sp))
    e["path"] = pat
    e["purpose"] = fwmod.purpose(pat)
    e["origin"] = list(e.get("origin", [])) + ["%s%s by %s" % (NAMED_FROM, path, COMPONENTS)]
    if not GLOB.search(pat):
        e.pop("unexpanded", None)
        e.pop("note", None)
    return e


def pick_firmware(pool: List[dict], patterns: List[Tuple[str, str]], who: str, fam: str,
                  strict: bool = True) -> Tuple[List["OrderedDict"], set]:
    """(entries, the pool's used indexes) for patterns [(pattern, what names it)]: the pool's
    entries the patterns name, in the patterns' order, each path once, with the targets of
    their links. strict: a pattern that names nothing in the pool is an error."""
    out: "OrderedDict[str, OrderedDict]" = OrderedDict()
    used = set()
    for pattern, what in patterns:
        hits = 0
        for i, e in enumerate(pool):
            m = pool_match(pattern, e)
            if m is None:
                continue
            hits += 1
            used.add(i)
            prev = out.get(m["path"])
            if prev is not None:
                if source_key(prev["source"]) != source_key(m["source"]):
                    raise CatalogError("%s: two pool entries give %s (%s and %s): name one with its package"
                                       % (who, m["path"], source_key(prev["source"]), source_key(m["source"])))
                continue
            m = OrderedDict(m)
            if not m.get("driver") and what.get("module"):
                m["driver"] = what["module"]
            if what.get("purpose") and m["path"] != e["path"]:
                m["purpose"] = what["purpose"]            # named from a pattern: the component says
            out[m["path"]] = m
        if not hits and strict:
            raise CatalogError("%s: %s's pattern %s matches nothing in the %s pool"
                               % (who, what["name"], pattern, fam))
    for e in list(out.values()):
        target = e.get("link_to")
        link = e
        while target and target not in out:
            i = next((i for i, x in enumerate(pool) if x["path"] == target and not x.get("unexpanded")), None)
            if i is None:
                # The target is not in the pool: ROCKNIX's lists name the link (WHENCE "Link:")
                # and cp -L copies its bytes, so its image has no file at the target's path.
                # The card writes the link as a copy of its target (info-fat.md), so the target
                # comes along from the link's own source, which names it in linux-firmware.
                src = link.get("source") or {}
                if link.get("unexpanded") or src.get("path") != target:
                    break
                t = OrderedDict((k, copy.deepcopy(v)) for k, v in link.items() if k != "link_to")
                t["path"] = target
                t["purpose"] = fwmod.purpose(target)
                t["origin"] = list(link.get("origin", [])) + [
                    "the target of %s (a WHENCE link): not in ROCKNIX's lists, on the card so the "
                    "link can be written as its copy" % link["path"]]
                out[target] = t
                break
            used.add(i)
            t = OrderedDict(pool[i])
            if not t.get("driver") and link.get("driver"):
                t["driver"] = link["driver"]          # loaded under the link's name
            out[target] = t
            link = t
            target = t.get("link_to")
    return list(out.values()), used


def load_components(linux: Path) -> dict:
    """catalog/components.json, checked against its schema and its own rules."""
    doc = read_json(linux / COMPONENTS)
    errs = devicejson.validate(doc, read_json(linux / COMPONENTS_SCHEMA))
    if errs:
        raise CatalogError("%s fails its schema:\n  %s" % (COMPONENTS, "\n  ".join(errs)))
    for cid, c in doc["components"].items():
        for p in c["patterns"]:
            _pkg, path = split_pattern(p)
            if path.startswith("/") or ".." in path.split("/") or "\\" in path:
                raise CatalogError("%s: %s: pattern %r is not a relative path" % (COMPONENTS, cid, p))
    for pid, pk in doc["packs"].items():
        for cid in pk["components"]:
            if cid not in doc["components"]:
                raise CatalogError("%s: pack %s names the unknown component %s" % (COMPONENTS, pid, cid))
    return doc


def load_hardware(linux: Path, components: dict) -> Dict[str, dict]:
    """catalog/hardware.json's devices (by product), checked: known components, Wi-Fi said
    the same way as the components say it, regulatory.db wherever Wi-Fi may be."""
    doc = read_json(linux / HARDWARE)
    errs = devicejson.validate(doc, read_json(linux / HARDWARE_SCHEMA))
    if errs:
        raise CatalogError("%s fails its schema:\n  %s" % (HARDWARE, "\n  ".join(errs)))
    comps = components["components"]
    regdb = components["regdb_component"]
    for prod, hw in doc["devices"].items():
        bad = [c for c in hw["components"] if c not in comps]
        if bad:
            raise CatalogError("%s: %s names unknown components: %s" % (HARDWARE, prod, ", ".join(bad)))
        wifi = [c for c in hw["components"] if comps[c]["purpose"] == "wifi"]
        wifi += [f["path"] for f in hw["files"] if fwmod.purpose(split_pattern(f["path"])[1]) == "wifi"]
        if hw["wifi"] == "built-in" and not wifi:
            raise CatalogError("%s: %s has built-in Wi-Fi but no Wi-Fi component or file" % (HARDWARE, prod))
        if hw["wifi"] == "none" and wifi:
            raise CatalogError("%s: %s has no Wi-Fi but the Wi-Fi parts %s" % (HARDWARE, prod, ", ".join(wifi)))
        if (hw["wifi"] != "none") != (regdb in hw["components"]):
            raise CatalogError("%s: %s: %s goes with Wi-Fi, built in or from a USB adapter, and only then"
                               % (HARDWARE, prod, regdb))
    return doc["devices"]


def hardware_doc(hw: dict, components: dict) -> "OrderedDict":
    """A device's hardware as catalog.json has it: its components, its own files, its Wi-Fi,
    where the facts come from, and the kernel modules its components load."""
    comps = components["components"]
    mods = sorted({m for c in hw["components"] for m in comps[c]["modules"]})
    return OrderedDict([("components", list(hw["components"])), ("files", [f["path"] for f in hw["files"]]),
                        ("wifi", hw["wifi"]), ("source", hw["hardware_source"]), ("note", hw["note"]),
                        ("modules", mods)])


def device_lists(pool: Optional[List[dict]], hw: dict, components: dict, did: str,
                 fam: str) -> Tuple[Optional[List["OrderedDict"]], List["OrderedDict"], set]:
    """(the device's list, its packs, the pool indexes they use) from the family's pool
    (OA-62): the pool files its components' patterns name, with its own files; then each pack,
    the pool files the pack's components name that the list does not hold, on by default
    only for a device whose Wi-Fi comes from a USB adapter. None when the pool is not read."""
    if pool is None:
        return None, [], set()
    comps = components["components"]
    pats = [(p, {"name": "component %s" % c, "module": (comps[c]["modules"] or [None])[0],
                 "purpose": comps[c]["purpose"]})
            for c in hw["components"] for p in comps[c]["patterns"]]
    pats += [(f["path"], {"name": "its own file", "module": None}) for f in hw["files"]]
    fw, used = pick_firmware(pool, pats, did, fam)
    have = {e["path"] for e in fw}
    packs = []
    for pid, pk in components["packs"].items():
        ppats = [(p, {"name": "component %s" % c, "module": (comps[c]["modules"] or [None])[0],
                      "purpose": comps[c]["purpose"]})
                 for c in pk["components"] for p in comps[c]["patterns"]]
        items, pused = pick_firmware(pool, ppats, "%s pack %s" % (did, pid), fam, strict=False)
        items = [e for e in items if e["path"] not in have and e.get("load") != "builtin"]
        if not items:
            continue
        used |= pused
        for e in items:
            e["scope"] = "pack"
        packs.append(OrderedDict([("id", pid), ("name", pk["name"]),
                                  ("default", hw["wifi"] in pk["default_for_wifi"]), ("firmware", items)]))
    return fw, packs, used


def unused_report(fam: str, pool: List[dict], used: set) -> Optional[str]:
    """build's line for the pool files no device of the family and no pack uses (OA-62: kept
    in the pool, reported, not an error)."""
    left = [("%s:%s" % (e["source"]["package"], e["path"]) if e["source"].get("kind") == "upstream" else e["path"])
            for i, e in enumerate(pool) if i not in used and e.get("load") != "builtin"]
    if not left:
        return None
    shown = ", ".join(left[:12]) + (" and %d more" % (len(left) - 12) if len(left) > 12 else "")
    return "%s: %d pool entr%s no device or pack uses: %s" % (fam, len(left), "y" if len(left) == 1 else "ies", shown)


def add_thimsy_files(fam: str, pool: List[dict], additions: List[dict],
                     lf_tag: Optional[str]) -> Tuple[List[dict], List[str]]:
    """(the family's pool with its Thimsy additions, build's report lines). An addition
    (families.json's thimsy_additions, OA-65) is a linux-firmware file beyond ROCKNIX's pool
    that a driver of the family's hardware asks for: its path, why, and the driver source that
    names it (citation). Each joins the pool as a linux-firmware entry at lf_tag (the import's
    tag; None for a reading), marked in its origin and note. A path the pool already holds as
    a bare (not a package's) file, or one of its bare patterns covers, is not added: build
    reports it, so the addition can go."""
    out = list(pool)
    lines: List[str] = []
    for a in additions:
        path = a.get("path") or ""
        if path_problems(path) or GLOB.search(path):
            raise CatalogError("%s: %s's Thimsy addition %r is not a plain relative path" % (FAMILIES, fam, path))
        if not a.get("why") or not a.get("citation"):
            raise CatalogError("%s: %s's Thimsy addition %s needs why and citation" % (FAMILIES, fam, path))
        if any(e["source"].get("kind") != "upstream"
               and (e["path"] == path or (e.get("unexpanded") and fwmod.seg_match(path, e["path"])))
               for e in out):
            lines.append("%s: the Thimsy addition %s is in the pool already: drop it from %s" % (fam, path, FAMILIES))
            continue
        e = fwmod.Entry(path, "file", OrderedDict([("kind", "linux-firmware"), ("tag", lf_tag), ("path", path)]),
                        ["Thimsy addition beyond ROCKNIX's pool (OA-65): %s" % a["citation"]])
        e.licence_note = "not known until the import reads linux-firmware's WHENCE"
        e.note = "Thimsy addition: %s" % a["why"]
        if a.get("purpose"):
            e.purpose = a["purpose"]
        out.append(e.to_json())
    return out, lines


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
    components = load_components(linux)
    hardware = load_hardware(linux, components)
    pack_names = {pid: pk["name"] for pid, pk in components["packs"].items()}
    hw_used = set()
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
        enforced = cfg.get("board_check_enforced")
        if not isinstance(enforced, bool):
            raise CatalogError("%s: %s needs board_check_enforced, true or false" % (FAMILIES, FAM))
        fixed = cfg.get("info_fixed")
        if not isinstance(fixed, bool):
            raise CatalogError("%s: %s needs info_fixed, true or false" % (FAMILIES, FAM))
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
        if fam_fw is not None and cfg.get("thimsy_additions"):
            lf_tag = ((gen_fw or {}).get("linux_firmware") or {}).get("tag")
            fam_fw, lines = add_thimsy_files(fam, fam_fw, cfg["thimsy_additions"], lf_tag)
            report += lines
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
                            ("wave", cfg["wave"]), ("board_check_enforced", enforced),
                            ("layout", cfg.get("layout")), ("info_mib", cfg.get("info_mib")),
                            ("info_fixed", fixed), ("questions", questions), ("firmware_source", fw_source),
                            ("firmware_lists", lists)])
        meas = cfg.get("firmware_measured")
        if meas:
            fdoc["firmware_measured"] = meas
        fdoc["fixes"] = fixes
        if cfg.get("thimsy_additions"):
            fdoc["thimsy_additions"] = [OrderedDict(a) for a in cfg["thimsy_additions"]]
        fdoc["note"] = cfg.get("info_note")
        fam_docs.append(fdoc)
        fam_used: set = set()
        fam_lists: "OrderedDict[str, Optional[List[dict]]]" = OrderedDict()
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
            hw = hardware.get(entry["product"])
            if hw is None:
                raise CatalogError("%s: no hardware for %s in %s: each card carries only its own device's "
                                   "firmware (OA-62)" % (did, entry["product"], HARDWARE))
            hw_used.add(entry["product"])
            fw, packs, used = device_lists(fam_fw, hw, components, did, fam)
            fam_used |= used
            if fw is not None:
                card = []
                for e in fw:
                    if e.get("load") == "builtin":
                        continue
                    e = OrderedDict(e)
                    e.setdefault("declared_by", [])
                    card.append(e)
                for p in packs:
                    p["firmware"] = [OrderedDict(e) for e in p["firmware"]]
                    for e in p["firmware"]:
                        e.setdefault("declared_by", [])
                fw = _apply_override_firmware(card, ov.get("firmware", {}), packs, pack_names)
            # the device's list with its packs that are on by default (OA-63)
            fam_lists[did] = None if fw is None else list(fw) + [e for p in packs if p["default"]
                                                                 for e in p["firmware"]]
            builtin = sorted(e["path"] for e in (fam_fw or []) if e.get("load") == "builtin")
            blockers = []
            if status != "imported":
                blockers.append("status %s" % status)
            if level in ("none", "imported"):
                blockers.append("level %s: no build of it reported yet" % level)
            if boot.get("board_id") is None:
                blockers.append("no board identity (DEVICE-CATALOG.md 7)")
            if not enforced:
                blockers.append("the family's board check is not enforced yet: a card must start only on "
                                "its own device (DEVICE-CATALOG.md 7)")
            if fw is None:
                blockers.append("firmware list not read")
            elif any(e.get("unexpanded") or any(o.startswith(NAMED_FROM) for o in e.get("origin", []))
                     for e in fw + [x for p in packs for x in p["firmware"]]):
                blockers.append("firmware has unexpanded patterns: run thimsy-import with --linux-firmware "
                                "and --extra-firmware (the device's files are named, not yet found in the pool)")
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
            dev["hardware"] = hardware_doc(hw, components)
            dev["firmware"] = fw
            dev["firmware_note"] = fw_note
            dev["packs"] = packs
            dev["builtin_firmware"] = builtin
            dev["installable"] = not blockers
            dev["blockers"] = blockers
            dev["notes"] = OrderedDict(ov.get("notes", {}))
            devices.append(dev)
            if status == "imported" and (linux / "board" / fam / "devices").is_dir():
                files["board/%s/devices/%s.board-id" % (fam, did)] = board_id_text(dev, enforced).encode("utf-8")
        report.append(info_report(fam, cfg.get("info_mib"), fixed, (meas or {}).get("per_device"), fam_lists))
        if fam_fw is not None:
            line = unused_report(fam, fam_fw, fam_used)
            if line:
                report.append(line)
    extra_hw = sorted(set(hardware) - hw_used)
    if extra_hw:
        raise CatalogError("%s: hardware for products not in the index: %s" % (HARDWARE, ", ".join(extra_hw)))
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


def board_id_text(dev: dict, enforced: bool) -> str:
    """The board identity S04board reads: KEY=value lines, no quoting (DEVICE-CATALOG.md 7).
    BOARD_ID_ENFORCED is the family's board_check_enforced: with it, S04board stops the card on a
    mismatch (and on an unchecked known identity) and Nano powers off (CU-W40-D16-2)."""
    lines = ["# Generated by tools/catalog.py build from linux/catalog. Do not edit.",
             "BOARD_ID_DEVICE=%s" % dev["id"],
             "BOARD_ID_MODEL=%s" % (dev["model"] or dev["name"]),
             "BOARD_ID_ENFORCED=%d" % (1 if enforced else 0)]
    b = (dev.get("boot") or {}).get("board_id")
    if not b:
        lines.append("BOARD_ID_KNOWN=0")
    else:
        lines += ["BOARD_ID_KNOWN=1",
                  "BOARD_ID_ADC_IIO=%s" % b["adc"]["iio"],
                  "BOARD_ID_ADC_CHANNEL=%d" % b["adc"]["channel"],
                  "BOARD_ID_ADC_VALUE=%d" % b["adc"]["value"],
                  "BOARD_ID_ADC_TOLERANCE=%d" % b["adc"]["tolerance"],
                  "BOARD_ID_EMMC=%d" % (1 if b["emmc"] else 0),
                  # boot.cmd's board check, through the FIT's /thimsy node (fit.py, CU-W40-D16-3)
                  "BOARD_ID_UBOOT_FDTFILE=%s" % b["uboot_fdtfile"]]
    return "\n".join(lines) + "\n"


# --- the FAT count ------------------------------------------------------------------------

def fat_geometry(part_bytes: int) -> Dict[str, int]:
    """The info FAT's shape for a partition size (DEVICE-CATALOG.md 6.1, 6.1.1), by
    docs/linux/info-fat.md's rule, which card_image.py writes and the installer's fatpack.rs
    follows: FAT16 from 16 MiB, FAT12 below; 512-byte sectors, 1 reserved sector, two FATs,
    512 root entries; the smallest power-of-two cluster that gives a FAT12 of 16 to 4,068
    clusters or a FAT16 of 4,101 to 32,768 clusters (2 KiB clusters at 64 MiB, 4 KiB at
    96 and 128 MiB, 8 KiB at 256 MiB). card_image.fat_geometry is the one copy of the rule."""
    try:
        g = card_image.fat_geometry(part_bytes)
    except card_image.Refused as exc:
        raise CatalogError(str(exc))
    return {"bits": 16 if g.fat16 else 12, "cluster_bytes": g.cluster_bytes, "clusters": g.clusters,
            "root_entries": card_image.ROOT_ENTRIES}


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


# The LICENCES/ texts a measured total leaves out, as an upper bound: the counts made so far
# name at most 14 texts and 63,379 bytes for one family (docs/linux/firmware-sizes.md 1).
LICENCE_BOUND = OrderedDict([("files", 20), ("bytes", 80000)])


def info_use(entries: List[dict], info_bytes: int, sizes: Dict[str, int], measured: Optional[dict] = None,
             bound: Optional[dict] = None) -> Tuple[Optional[int], int, int, Dict[str, int]]:
    """(clusters used, root entries, files of unknown size, the FAT's geometry) for firmware on
    an info FAT: README.TXT and firmware.json at the root, every file under firmware/.
    Unknown sizes use the family's measured total ({"files", "bytes"}) as an upper bound;
    bound adds such a total in any case. A measured total leaves out the LICENCES/ texts,
    so LICENCE_BOUND comes with it. used is None when sizes are unknown and no measured
    total bounds them."""
    geo = fat_geometry(info_bytes)
    files: List[Tuple[str, int]] = []
    missing = 0
    for e in entries:
        b = e.get("bytes", sizes.get(e["path"]))
        if b is None:
            missing += 1
            continue
        files.append(("firmware/" + e["path"], b))
    totals = [bound] if bound else []
    if missing:
        if not measured:
            return None, 0, missing, geo
        totals.append(measured)
    if totals:
        totals.append(LICENCE_BOUND)
    listed = len(entries) + (bound["files"] if bound else 0) + (LICENCE_BOUND["files"] if totals else 0)
    known = [("README.TXT", 4096), ("firmware.json", 200 + 220 * listed)] + files
    used, root = clusters_needed(known, geo["cluster_bytes"])
    for t in totals:
        # an upper bound: every file wastes at most one cluster, its folders a few more
        used += t["bytes"] // geo["cluster_bytes"] + t["files"] + 64
    return used, root, missing, geo


def pack_fits(entries: List[dict], info_bytes: int, sizes: Dict[str, int],
              measured: Optional[dict] = None, bound: Optional[dict] = None) -> Tuple[bool, str]:
    """Whether a device's default firmware fits its info FAT, counted by info_use."""
    used, root, missing, geo = info_use(entries, info_bytes, sizes, measured, bound)
    if used is None:
        return True, "sizes unknown for %d file(s): not counted" % missing
    if root > geo["root_entries"]:
        return False, "%d root entries, the FAT has %d" % (root, geo["root_entries"])
    return used <= geo["clusters"], "%d of %d clusters (%d bytes each)" % (used, geo["clusters"],
                                                                         geo["cluster_bytes"])


def size_basis(entries: Optional[List[dict]], sizes: Optional[Dict[str, int]],
               measured: Optional[dict]) -> Optional[Tuple[List[dict], Dict[str, int], Optional[dict], str]]:
    """What an info size is counted from: (entries, sizes, bound, name). The list itself when
    it has no unexpanded pattern and every file's size is known (its bytes, or sizes); else
    the measured total; None when neither is known."""
    sizes = sizes or {}
    if entries is not None and all(not e.get("unexpanded") and e.get("bytes", sizes.get(e["path"])) is not None
                                   for e in entries):
        return entries, sizes, None, "the list"
    if measured:
        return [], {}, measured, "the measured list"
    return None


def fit_step_mib(entries: Optional[List[dict]] = None, sizes: Optional[Dict[str, int]] = None,
                 measured: Optional[dict] = None) -> Optional[int]:
    """The smallest multiple of INFO_STEP_MIB whose FAT holds the firmware by info_use's count
    (cluster slack, folders, the licence texts, firmware.json and README.TXT included), before
    the padding. Counted from the list once every size in it is known, else from the measured
    total (size_basis); None when neither is known. CatalogError when no step leaves room for
    the padding up to INFO_MAX_MIB."""
    basis = size_basis(entries, sizes, measured)
    if basis is None:
        return None
    for mib in range(INFO_STEP_MIB, INFO_MAX_MIB - INFO_PADDING_MIB + 1, INFO_STEP_MIB):
        if pack_fits(basis[0], mib * MIB, basis[1], bound=basis[2])[0]:
            return mib
    raise CatalogError("no info size up to %d MiB holds %s with %d MiB of padding: move files to packs"
                       % (INFO_MAX_MIB, basis[3], INFO_PADDING_MIB))


def right_size_mib(entries: Optional[List[dict]] = None, sizes: Optional[Dict[str, int]] = None,
                   measured: Optional[dict] = None) -> Optional[int]:
    """The info partition's right size (OA-63, DEVICE-CATALOG.md 6.1): the step that holds the
    firmware (fit_step_mib) plus INFO_PADDING_MIB. None when nothing is known."""
    step = fit_step_mib(entries, sizes, measured)
    return None if step is None else step + INFO_PADDING_MIB


def info_free_bytes(mib: int, entries: Optional[List[dict]] = None, sizes: Optional[Dict[str, int]] = None,
                    measured: Optional[dict] = None) -> Optional[int]:
    """The bytes left on a FAT of mib MiB after the firmware, counted as right_size_mib counts
    it; None when nothing is known, negative when it does not fit."""
    basis = size_basis(entries, sizes, measured)
    if basis is None:
        return None
    used, _root, _missing, geo = info_use(basis[0], mib * MIB, basis[1], bound=basis[2])
    return (geo["clusters"] - used) * geo["cluster_bytes"]


def family_info_size(per_device: Optional[dict], lists: Dict[str, Optional[List[dict]]],
                     sizes: Dict[str, int]) -> Optional["OrderedDict"]:
    """A family's info size by OA-63: the step that holds its largest single device's list
    (the packs on by default for that device included) plus INFO_PADDING_MIB. Counted from
    the devices' lists ({device id: list}) when every one is known file by file, else from
    per_device, the largest device measured at the newest linux-firmware tag (families.json's
    firmware_measured.per_device). None when neither is known. The result: mib, step,
    padding, device, files, bytes, basis ("lists" or "measured"), tag (measured only) and
    free_bytes (left at mib)."""
    if lists and all(l is not None and size_basis(l, sizes, None) is not None for l in lists.values()):
        best = None
        for did, l in lists.items():
            key = (fit_step_mib(l, sizes), sum(e.get("bytes", sizes.get(e["path"], 0)) for e in l))
            if best is None or key > best[0]:
                best = (key, did, l)
        (step, nbytes), did, entries = best
        files, basis, tag, args = len(entries), "lists", None, (entries, sizes, None)
    elif per_device:
        step = fit_step_mib(None, None, per_device)
        did, files, nbytes = per_device["device"], per_device["files"], per_device["bytes"]
        basis, tag, args = "measured", per_device["linux_firmware_tag"], (None, None, per_device)
    else:
        return None
    mib = step + INFO_PADDING_MIB
    return OrderedDict([("mib", mib), ("step", step), ("padding", INFO_PADDING_MIB), ("device", did),
                        ("files", files), ("bytes", nbytes), ("basis", basis), ("tag", tag),
                        ("free_bytes", info_free_bytes(mib, *args))])


def size_text(s: dict) -> str:
    """How a family's size came about: its largest device, the step that holds its list and
    the padding."""
    how = "at linux-firmware %s" % s["tag"] if s["basis"] == "measured" else "counted file by file"
    return ("the largest device, %s (%s, %d bytes %s), fits %d MiB, plus %d MiB of padding"
            % (s["device"], plural(s["files"], "file"), s["bytes"], how, s["step"], s["padding"]))


def info_report(fam: str, info_mib: Optional[int], fixed: bool, per_device: Optional[dict],
                lists: Dict[str, Optional[List[dict]]]) -> str:
    """build's line for a family's info size (OA-63): the right size, its largest device, the
    padding and the room left."""
    try:
        s = family_info_size(per_device, lists, {})
    except CatalogError as e:
        return "%s: info_mib %s; %s" % (fam, info_mib, e)
    if s is None:
        return "%s: info_mib %s; right size not known: no device's list is measured" % (fam, info_mib)
    line = "%s: info_mib %s, right size %d MiB: %s; %.2f MiB free at %d MiB" % (
        fam, info_mib, s["mib"], size_text(s), s["free_bytes"] / MIB, s["mib"])
    if fixed:
        line += "; fixed"
        if info_mib is not None and s["step"] > info_mib:
            line += ", outgrown: move files to packs"
    elif info_mib != s["mib"]:
        line += "; info_mib is not the right size: check refuses it"
    return line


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


def card_file_problems(fw: List[dict], packs: List[dict]) -> List[str]:
    """What keeps a device's files, or its files with one of its packs, off a FAT: a path it
    cannot hold, two files at one path (or paths that differ only by case), a file where
    another needs a folder, and a link whose target is not on the card with it: a pack that
    is off brings nothing for the device's own links."""
    out: List[str] = []
    base: Dict[str, dict] = {}      # the path in lower case -> its entry, the device's list
    for pack in [None] + list(packs):
        who = "" if pack is None else "pack %s: " % pack["id"]
        items = [e for e in (fw if pack is None else pack["firmware"]) if not e.get("unexpanded")]
        have = dict(base)
        for e in items:
            path = e["path"]
            out += ["%sfirmware path %r %s" % (who, path, p) for p in path_problems(path)]
            prev = have.get(path.lower())
            if prev is not None and prev["path"] != path:
                out.append("%s%r and %r differ only by case (the FAT is case insensitive)"
                           % (who, prev["path"], path))
            elif prev is not None:
                out.append("%s%s is there twice" % (who, path))
            have[path.lower()] = e
        folders = {"/".join(k.split("/")[:n]): e["path"] for k, e in have.items() for n in range(1, k.count("/") + 1)}
        paths = {e["path"] for e in have.values()}
        for e in items:
            if e["path"].lower() in folders:
                out.append("%s%s is a file and also the folder of %s" % (who, e["path"], folders[e["path"].lower()]))
            if e.get("link_to") and e["link_to"] not in paths:
                out.append("%s%s links to %s, which is not on the card" % (who, e["path"], e["link_to"]))
        if pack is None:
            base = have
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
    device_schema = None
    sizes = sizes or {}
    variants: Dict[Tuple[str, str], List[str]] = {}
    lists: Dict[str, "OrderedDict[str, Optional[List[dict]]]"] = {}
    for d in doc["devices"]:
        did = d["id"]
        fam = fams.get(d["family"])
        if fam is None:
            problems.append("%s: family %s not listed" % (did, d["family"]))
            continue
        desc = linux / "board" / d["family"] / "devices" / (d["product"] + ".json")
        if d["status"] == "imported" and not desc.is_file():
            problems.append("%s: imported, but %s does not exist" % (did, desc.relative_to(linux).as_posix()))
        elif d["status"] == "imported":
            if device_schema is None:
                device_schema = devicejson.load_schema(linux / DEVICE_SCHEMA)
            for e in devicejson.check(read_json(desc), device_schema):
                problems.append("%s: %s: %s" % (did, desc.relative_to(linux).as_posix(), e))
        if d["status"] in ("deferred", "catalogued") and not d["reason"]:
            problems.append("%s: %s needs a reason" % (did, d["status"]))
        if d["installable"] != (not d["blockers"]):
            problems.append("%s: installable does not match its blockers" % did)
        if d["installable"] and not fam["board_check_enforced"]:
            problems.append("%s: installable, but the family's board check is not enforced" % did)
        if d["installable"] and (d["status"] != "imported" or d["level"] in ("none", "imported")):
            problems.append("%s: installable, but its status is %s and its level %s: no build of it was reported"
                            % (did, d["status"], d["level"]))
        if d["installable"] and d["card"]["layout"] is None:
            problems.append("%s: installable with no card layout" % did)
        if d["installable"] and boot_doc(d["boot"]) is None:
            problems.append("%s: installable without all of its boot facts" % did)
        if d["variant_of"]:
            variants.setdefault((d["family"], d["variant_of"]), []).append(json.dumps(d["variant"], sort_keys=True))
        fw = d["firmware"]
        lists.setdefault(d["family"], OrderedDict())[did] = (
            None if fw is None else list(fw) + [e for p in d["packs"] if p["default"] for e in p["firmware"]])
        if fw is None:
            if d["installable"]:
                problems.append("%s: installable with no firmware list" % did)
            continue
        if d["installable"]:
            problems += ["%s: installable with the unexpanded pattern %s" % (did, e["path"])
                         for e in list(fw) + [e for p in d["packs"] for e in p["firmware"]] if e.get("unexpanded")]
        problems += ["%s: %s" % (did, p) for p in card_file_problems(fw, d["packs"])]
        if d["installable"] or (release and d["status"] == "imported"):
            if fam["info_mib"]:
                # the device's list with its packs that are on by default (OA-62); a size not
                # known yet is bounded by the family's largest device, measured (OA-63)
                on = [e for p in d["packs"] if p["default"] for e in p["firmware"]]
                ok, how = pack_fits([e for e in list(fw) + on if not e.get("unexpanded")], fam["info_mib"] * MIB,
                                    sizes.get(d["family"], {}), (fam.get("firmware_measured") or {}).get("per_device"))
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
    warnings += pack_fit_lines(doc)
    # the family's info size (DEVICE-CATALOG.md 6.1, OA-63): whole 32 MiB steps; while
    # info_fixed is false, the step that holds the largest single device's list (its default
    # packs included) plus 32 MiB of padding; once it is true the size is kept and that list
    # must still fit it
    for f in doc["families"]:
        fid, mib = f["family"], f["info_mib"]
        pd = (f.get("firmware_measured") or {}).get("per_device")
        if mib is not None and mib % INFO_STEP_MIB:
            problems.append("%s: info_mib %d is not a multiple of %d MiB (OA-61)" % (fid, mib, INFO_STEP_MIB))
            continue
        try:
            s = family_info_size(pd, lists.get(fid, OrderedDict()), sizes.get(fid, {}))
        except CatalogError as e:
            problems.append("%s: %s" % (fid, e))
            continue
        if s is None:
            continue
        if mib is None:
            problems.append("%s: no info_mib; the right size is %d MiB: %s" % (fid, s["mib"], size_text(s)))
        elif f["info_fixed"]:
            if s["step"] > mib:
                how = (" (%s)" % pack_fits([], mib * MIB, {}, bound=pd)[1]) if s["basis"] == "measured" else ""
                problems.append("%s: the largest device's list (%s) does not fit the %d MiB info FAT%s. The size "
                                "is fixed: move files to packs" % (fid, s["device"], mib, how))
        elif mib != s["mib"]:
            problems.append("%s: info_mib is %d MiB, the right size is %d MiB: %s; until info_fixed is true the "
                            "size follows the rule (OA-63)" % (fid, mib, s["mib"], size_text(s)))
    return problems, warnings


def plural(n: int, word: str) -> str:
    return "%d %s%s" % (n, word, "" if n == 1 else "s")


def pack_fit_lines(doc: dict) -> List[str]:
    """check's lines: for each family with its largest device measured at the newest
    linux-firmware tag (its packs that are on by default included, OA-63), whether that list
    fits its info FAT; then the same list with each optional pack measured from the family's
    pool added on top, an upper bound for any device of the family with that pack on. The
    installer refuses a pack that does not fit."""
    out = []
    for f in doc["families"]:
        meas = f.get("firmware_measured") or {}
        dev, mib = meas.get("per_device"), f["info_mib"]
        if not dev or not mib:
            continue
        ok, how = pack_fits([], mib * MIB, {}, bound=dev)
        on = dev.get("default_packs") or []
        out.append("%s: the largest device's list (%s, %s, %d bytes at linux-firmware %s%s) %s the %d MiB "
                   "info FAT (%s)" % (f["family"], dev["device"], plural(dev["files"], "file"), dev["bytes"],
                                      dev["linux_firmware_tag"],
                                      ", with the %s pack%s on by default" % (", ".join(on), "s" if len(on) > 1 else "")
                                      if on else "", "fits" if ok else "does not fit", mib, how))
        for pid, pk in sorted((meas.get("packs") or {}).items()):
            both = {"files": dev["files"] + pk["files"], "bytes": dev["bytes"] + pk["bytes"]}
            ok, how = pack_fits([], mib * MIB, {}, bound=both)
            out.append("%s: with the %s pack added (%s, %d bytes) it %s (%s)%s"
                       % (f["family"], pid, plural(pk["files"], "file"), pk["bytes"], "fits" if ok else "does not fit",
                          how, "" if ok else "; the installer refuses the pack"))
    return out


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
            put_file(self.cache / key, data)
        return data


def source_key(src: dict) -> str:
    kind = src["kind"]
    ref = src.get("tag") or src.get("commit") or ""
    return "%s|%s|%s|%s" % (kind, src.get("package") or "", ref, src["path"])


def urls_for(src: dict, rocknix_commit: str) -> List[str]:
    """The URLs a source's bytes come from (DEVICE-CATALOG.md 4.5); [] for thimsy-release."""
    kind = src["kind"]
    # a space, '#', '?' or '%' of a file's name is not the URL's
    at = urllib.parse.quote(src["path"], safe="/,+=@~:")
    if kind == "linux-firmware":
        tag = src["tag"]
        if not tag:
            raise CatalogError("linux-firmware %s has no tag" % src["path"])
        return ["https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/%s?h=%s"
                % (at, tag),
                "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/%s/%s" % (tag, at)]
    if kind == "rocknix":
        return ["https://raw.githubusercontent.com/ROCKNIX/distribution/%s/%s" % (rocknix_commit, at)]
    if kind == "rocknix-extra-firmware":
        return ["https://raw.githubusercontent.com/ROCKNIX/extra-firmware/%s/%s" % (src["commit"], at)]
    if kind == "upstream":
        repo, commit = src.get("repo"), src.get("commit")
        m = re.match(r"^https://github\.com/([^/]+/[^/]+?)(?:\.git)?/?$", repo or "")
        if not m or not commit:
            raise CatalogError("upstream %s %s: no raw URL known (repo %r, commit %r)"
                               % (src.get("package"), src["path"], repo, commit))
        return ["https://raw.githubusercontent.com/%s/%s/%s" % (m.group(1), commit, at)]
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
    GPT's entries as gpt_check.py reads them (names, types, offsets, sizes, pinned GUIDs). The
    image alone has the blank update record in its two places (linux/docs/update.md): a card
    without one has no update either."""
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
            for at in (o - p["offset"] for o in gpt_check.RECORD_OFFSETS):
                if len(part) <= at < p["size"] and got[at:at + 512] == gpt_check.make_record():
                    got = got[:at] + bytes(512) + got[at + 512:]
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
    mv = 1
    if previous is not None:
        # The devices check their firmware once per release and manifest_version: a number that
        # went back to 1 because of a mistyped path would skip that check. Read before the
        # downloads: --previous may also be the file this run writes.
        if not previous.is_file():
            raise CatalogError("--previous: no lock at %s" % previous)
        prev = read_json(previous)
        if prev.get("release") == release:
            mv = int(prev.get("manifest_version", 0)) + 1
    report: List[str] = []
    out.mkdir(parents=True, exist_ok=True)
    rcommit = cat["rocknix"]["commit"]
    files: "OrderedDict[str, OrderedDict]" = OrderedDict()
    fixes: Dict[str, bytes] = {}
    patches: Dict[str, str] = {}
    declared = read_modinfo(modinfo)
    dev_out: "OrderedDict[str, OrderedDict]" = OrderedDict()
    parts: List["OrderedDict"] = []
    parts_by_image: Dict[str, "OrderedDict"] = {}
    lf_tags = set()
    fams = {f["family"]: f for f in cat["families"]}
    for d in devices:
        entries = list(d["firmware"]) + [e for p in d["packs"] for e in p["firmware"]]
        dfw: "OrderedDict[str, OrderedDict]" = OrderedDict()
        for e in entries:
            src = e["source"]
            key = source_key(src)
            if src["kind"] == "linux-firmware" and src.get("tag"):
                lf_tags.add(src["tag"])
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
            mods = set((d.get("hardware") or {}).get("modules", []))
            for e in d["firmware"]:
                if not mods & set(dfw[e["path"]]["declared_by"]):
                    report.append("%s: warning: %s is declared by no module its hardware loads (%s): check the "
                                  "device's components" % (d["id"], e["path"], ", ".join(sorted(mods)) or "none"))
            missing = sorted(set(declared) - set(dfw) - set(d["builtin_firmware"]))
            if missing:
                report.append("%s: drivers declare %d file(s) the list lacks: %s"
                              % (d["id"], len(missing), ", ".join(missing[:10])))
        fam = fams[d["family"]]
        layout = layout_info(linux, fam["layout"])
        # the default firmware (the device's files and its default packs) fits the info FAT,
        # counted with the bytes just fetched (a link_to entry is a copy of its target)
        info = next((p for p in layout["partitions"] if p["name"] == "info"), None)
        if info is None:
            raise CatalogError("%s: the layout %s has no info partition" % (d["id"], fam["layout"]))
        default = list(d["firmware"]) + [e for p in d["packs"] if p["default"] for e in p["firmware"]]
        sizes = {e["path"]: files[source_key(e["source"])]["bytes"] for e in default}
        ok, how = pack_fits([OrderedDict([("path", e["path"])]) for e in default], info["size"], sizes)
        if not ok:
            raise CatalogError("%s: the firmware does not fit the %d-byte info FAT (%s)"
                               % (d["id"], info["size"], how))
        report.append("%s: info FAT %s" % (d["id"], how))
        for p in d["packs"]:
            if p["default"]:
                continue
            both = list(default) + list(p["firmware"])
            psizes = dict(sizes)
            psizes.update({e["path"]: files[source_key(e["source"])]["bytes"] for e in p["firmware"]})
            ok, how = pack_fits([OrderedDict([("path", e["path"])]) for e in both], info["size"], psizes)
            report.append("%s: with the %s pack the info FAT %s %s%s" % (
                d["id"], p["id"], "holds" if ok else "cannot hold", how,
                "" if ok else ": the installer refuses the pack"))
        # the card's parts
        cards = images / "cards" / d["id"]
        part_files: Dict[str, Path] = {}
        dparts: "OrderedDict[str, str]" = OrderedDict()
        for p in layout["partitions"]:
            name = PART_OF_IMAGE.get(p["image"] or "")
            if name is None:
                if p["name"] != "info":
                    raise CatalogError("%s: the partition %s holds %s, which is no part the card has"
                                       % (d["id"], p["name"], p["image"] or "nothing"))
                continue
            src = cards / p["image"]
            if not src.is_file():
                raise CatalogError("%s: missing part %s" % (d["id"], src))
            part_files[p["name"]] = src
            raw = src.read_bytes()
            h = sha256(raw)
            if h not in parts_by_image:
                z = compress(raw)
                bm = bmap(raw)
                fname = "thimsy-linux-%s-%s-%s.zst" % (release, name, h[:12])
                bname = fname[:-4] + ".bmap"
                put_file(out / fname, z)
                put_file(out / bname, bm)
                rec = OrderedDict([("name", name), ("file", fname), ("bytes", len(z)), ("sha256", sha256(z)),
                                   ("image_bytes", len(raw)), ("image_sha256", h),
                                   ("bmap", OrderedDict([("file", bname), ("bytes", len(bm)),
                                                         ("sha256", sha256(bm))]))])
                parts_by_image[h] = rec
                parts.append(rec)
            elif parts_by_image[h]["name"] != name:
                raise CatalogError("%s: the same bytes as part %s are used as %s"
                                   % (d["id"], parts_by_image[h]["name"], name))
            dparts[name] = parts_by_image[h]["sha256"]
        info_img = cards / INFO_IMAGE
        img = images / ("thimsy-%s.img" % d["id"])
        if not img.is_file():
            raise CatalogError("%s: missing genimage's image %s" % (d["id"], img))
        if not info_img.is_file():
            raise CatalogError("%s: missing %s" % (d["id"], info_img))
        probs = parity(img, layout, part_files, info_img, release, d["id"])
        if probs:
            raise CatalogError("%s: the parts do not give genimage's image:\n  %s" % (d["id"], "\n  ".join(probs)))
        dev_out[d["id"]] = OrderedDict([("parts", dparts), ("firmware", dfw)])
    tar_rec = None
    if fixes:
        # members named by their sha256: the installer finds a file's member by its hash
        tar = fixes_tar({sha256(data): data for data in fixes.values()}, epoch)
        tname = "thimsy-linux-%s-firmware-fixes.tar" % release
        put_file(out / tname, tar)
        tar_rec = OrderedDict([("file", tname), ("bytes", len(tar)), ("sha256", sha256(tar)),
                               ("members", OrderedDict((p, sha256(fixes[p])) for p in sorted(fixes)))])
    sources = OrderedDict([("rocknix_tag", cat["rocknix"]["tag"]), ("rocknix_commit", rcommit)])
    if lf_tags:
        sources["linux_firmware_tag"] = ", ".join(sorted(lf_tags))
    doc = OrderedDict([("format", 1), ("kind", "thimsy-linux-lock"), ("release", release),
                       ("manifest_version", mv), ("source_date_epoch", epoch),
                       ("catalog_sha256", sha256((linux / CATALOG).read_bytes())),
                       ("inputs", export_inputs(linux, [fams[f]["layout"] for f in
                                                        sorted({d["family"] for d in devices})])),
                       ("rocknix", cat["rocknix"]), ("sources", sources), ("files", files), ("parts", parts),
                       ("fixes_tar", tar_rec), ("devices", dev_out), ("report", report)])
    lp = out / ("thimsy-linux-%s-lock.json" % release)
    put_file(lp, jdump(doc).encode("utf-8"))
    return lp, report


# --- export ------------------------------------------------------------------------------------

# The installer's levels (linuxcat.rs Level): "imported" is the catalog's own step before a
# build, and the installer counts it as none.
CARDS_LEVELS = {"none": "none", "imported": "none", "built": "built", "boots": "boots", "works": "works",
                "certified": "certified"}


def export_inputs(linux: Path, layouts: List[str]) -> "OrderedDict[str, str]":
    """The files beside the catalog that the cards file is made from, by sha256: the layouts
    and the info volume's README."""
    return OrderedDict((rel, sha256((linux / rel).read_bytes()))
                       for rel in list(layouts) + [README_TEMPLATE] if (linux / rel).is_file())


def layout_doc(lay: dict, readme: str) -> "OrderedDict":
    """A family's layout as the installer reads it (engine-protocol.md, the cards file):
    the raw regions outside the table, the table's entries in order (info has no part: the
    installer makes it), the games start and the info volume's label and README."""
    regions = []
    entries = []
    by_offset = sorted(lay["partitions"], key=lambda p: p["offset"])
    for a, b in zip(by_offset, by_offset[1:]):
        if a["offset"] + a["size"] > b["offset"]:
            raise CatalogError("layout %s: %s overlaps %s" % (lay["name"], a["name"], b["name"]))
    for p in lay["partitions"]:
        part = PART_OF_IMAGE.get(p["image"] or "")
        if p["in_table"]:
            e = OrderedDict([("name", p["name"]), ("type_guid", p["type"]), ("offset", p["offset"]),
                             ("bytes", p["size"])])
            if p["name"] != "info":
                if part is None:
                    raise CatalogError("layout %s: the entry %s has no part" % (lay["name"], p["name"]))
                e["part"] = part
            entries.append(e)
        elif part is None:
            raise CatalogError("layout %s: the raw region %s has no part" % (lay["name"], p["name"]))
        else:
            regions.append(OrderedDict([("name", p["name"]), ("offset", p["offset"]), ("bytes", p["size"]),
                                        ("part", part)]))
    if not entries or not any(e["name"] == "info" for e in entries):
        raise CatalogError("layout %s has no info entry" % lay["name"])
    end = by_offset[-1]["offset"] + by_offset[-1]["size"]
    return OrderedDict([("image_bytes", lay["size"]), ("games_start", end + gpt_check.GAMES_GAP_MIB * MIB),
                        ("regions", regions), ("entries", entries),
                        ("info", OrderedDict([("label", card_image.INFO_LABEL), ("readme", readme)]))])


def made_from_text(mf: Optional[dict]) -> Optional[str]:
    """The catalog's made_from as the installer's one string: the patch's path, or the fix."""
    if not mf:
        return None
    if mf.get("patch"):
        return mf["patch"]
    if mf.get("fix"):
        return " ".join(["fix", mf["fix"]] + ([mf["from"]] if mf.get("from") else []))
    return "; ".join("%s %s" % (k, v) for k, v in mf.items())


def cards_source(e: dict, rocknix: dict, member: Optional[str]) -> "OrderedDict":
    """A firmware entry's source as the installer reads it (linuxcat.rs FwSource): kind,
    tag or commit, repo, path, replaces, made_from, and the fixes tar's member."""
    s = e["source"]
    kind = s["kind"]
    out = OrderedDict([("kind", kind)])
    if kind == "linux-firmware":
        out["tag"] = s.get("tag")
    elif kind == "rocknix":
        out["tag"] = rocknix["tag"]
        out["commit"] = rocknix["commit"]
    elif kind == "rocknix-extra-firmware":
        out["commit"] = s["commit"]
    elif kind == "upstream":
        out["repo"] = s.get("repo")
        out["commit"] = s.get("commit")
    out["path"] = s["path"]
    if e.get("replaces"):
        out["replaces"] = e["replaces"]
    mf = made_from_text(e.get("made_from"))
    if mf:
        out["made_from"] = mf
    if kind == "thimsy-release":
        out["member"] = member
    return out


def boot_doc(boot: dict) -> Optional["OrderedDict"]:
    """The boot facts when every one the installer needs is known, else None."""
    if any(boot.get(k) is None for k in ("slots", "slot", "internal", "start", "back_to_internal",
                                          "first_boot_minutes")):
        return None
    return OrderedDict((k, boot[k]) for k in ("slots", "slot", "slot_label", "internal", "start",
                                              "back_to_internal", "first_boot_minutes", "board_id"))


def export(linux: Path, lock_path: Path, assets_url: str, out: Path, min_installer: str = "0.1.0") -> List[Path]:
    """Write thimsy-linux-<release>-cards.json and thimsy-linux-cards.json (the same bytes), in
    the shape the installer's linuxcat.rs reads (engine-protocol.md, "The cards file")."""
    if not re.match(r"^(https://|file://)\S+/$", assets_url):
        raise CatalogError("--assets-url must be an https:// (or test file://) URL ending in /")
    cat = read_json(linux / CATALOG)
    lk = read_json(lock_path)
    if lk.get("kind") != "thimsy-linux-lock" or lk.get("format") != 1:
        raise CatalogError("%s is not a format 1 lock" % lock_path)
    if lk["catalog_sha256"] != sha256((linux / CATALOG).read_bytes()):
        raise CatalogError("the catalog changed since the lock: lock again")
    readme_path = linux / README_TEMPLATE
    if not readme_path.is_file():
        raise CatalogError("missing %s" % readme_path)
    for rel, want in (lk.get("inputs") or {}).items():
        if not (linux / rel).is_file() or sha256((linux / rel).read_bytes()) != want:
            raise CatalogError("%s changed since the lock: lock again" % rel)
    readme = readme_path.read_text(encoding="utf-8")
    release = lk["release"]
    fams = {f["family"]: f for f in cat["families"]}
    layouts = OrderedDict()
    for fam in sorted({d["family"] for d in cat["devices"] if d["id"] in lk["devices"]}):
        layouts[fam] = layout_doc(layout_info(linux, fams[fam]["layout"]), readme)
    parts = []
    for p in lk["parts"]:
        q = OrderedDict(p)
        q["urls"] = [assets_url + p["file"]]
        bm = OrderedDict(p["bmap"])
        bm["urls"] = [assets_url + bm["file"]]
        q["bmap"] = bm
        parts.append(q)
    tar = lk.get("fixes_tar")
    devices = []
    for d in cat["devices"]:
        locked = lk["devices"].get(d["id"])
        dd = OrderedDict()
        for k in ("id", "family", "image", "dtb", "model", "name", "maker"):
            dd[k] = d[k]
        dd["soc"] = fams[d["family"]]["soc"]
        dd["status"] = d["status"]
        dd["reason"] = d["reason"]
        dd["level"] = CARDS_LEVELS[d["level"]]
        for k in ("wave", "variant_of", "variant"):
            dd[k] = d[k]
        dd["card"] = None
        dd["boot"] = boot_doc(d["boot"])
        dd["firmware"] = []
        dd["packs"] = []
        if locked is not None:
            lay = layouts[d["family"]]
            if d["card"]["min_bytes"] <= lay["games_start"]:
                raise CatalogError("%s: min_bytes %d leaves no room for games (they start at %d)"
                                   % (d["id"], d["card"]["min_bytes"], lay["games_start"]))
            if dd["boot"] is None:
                raise CatalogError("%s: locked without all of its boot facts" % d["id"])
            names = [e["name"] for e in lay["entries"]]
            g = gpt_check.pinned_guids(release, d["id"], names)
            dd["card"] = OrderedDict([("layout", d["family"]), ("min_bytes", d["card"]["min_bytes"]),
                                      ("recommended_bytes", d["card"]["recommended_bytes"]),
                                      ("parts", locked["parts"]),
                                      ("pinned_guids", OrderedDict([("disk", g["disk"]),
                                                                    ("entries", OrderedDict((n, g[n]) for n in names))])),
                                      ("info_serial", card_image.volume_serial(release, d["id"]))])

            def locked_fw(e: dict) -> "OrderedDict":
                lf = locked["firmware"][e["path"]]
                rec = lk["files"][lf["source"]]
                member = tar["members"].get(e["source"]["path"]) if tar else None
                if e["source"]["kind"] == "thimsy-release" and member is None:
                    raise CatalogError("%s: %s is not in the fixes tar" % (d["id"], e["path"]))
                f = OrderedDict([("path", e["path"]), ("purpose", e["purpose"]), ("driver", e.get("driver")),
                                 ("load", e["load"]), ("scope", e["scope"]), ("declared_by", lf["declared_by"]),
                                 ("source", cards_source(e, cat["rocknix"], member)), ("licence", e["licence"])])
                if e.get("licence_note"):
                    f["licence_note"] = e["licence_note"]
                f["licence_files"] = e["licence_files"]
                f["origin"] = e["origin"]
                if e.get("link_to"):
                    f["link_to"] = e["link_to"]
                f["bytes"] = rec["bytes"]
                f["sha256"] = rec["sha256"]
                f["urls"] = [u for u in rec["urls"] if not u.startswith("fixes-tar:")]
                return f
            dd["firmware"] = [locked_fw(e) for e in d["firmware"]]
            dd["packs"] = [OrderedDict([("id", p["id"]), ("name", p["name"]), ("default", p["default"]),
                                        ("firmware", [locked_fw(x) for x in p["firmware"]])]) for p in d["packs"]]
        dd["builtin_firmware"] = [OrderedDict([("path", p)]) for p in d["builtin_firmware"]]
        dd["notes"] = d["notes"]
        devices.append(dd)
    questions = OrderedDict()
    for f in cat["families"]:
        if not f["questions"]:
            continue
        qs = []
        for q in f["questions"]:
            answers = []
            for a in q["answers"]:
                if a["picture"] is not None:
                    raise CatalogError("%s: question %s: pictures are not in the cards file yet" % (f["family"], q["id"]))
                answers.append(OrderedDict([("value", a["value"]), ("text", a["text"]),
                                            ("how_to_tell", a["how_to_tell"]), ("picture", None)]))
            qs.append(OrderedDict([("id", q["id"]), ("answers", answers)]))
        questions[f["family"]] = qs
    doc = OrderedDict([("kind", "thimsy-linux-cards"), ("format", 1), ("release", release),
                       ("manifest_version", lk["manifest_version"]), ("min_installer", min_installer),
                       ("source_date_epoch", lk["source_date_epoch"]), ("sources", lk["sources"]),
                       ("fixes", None if not tar else OrderedDict([("file", tar["file"]), ("bytes", tar["bytes"]),
                                                                   ("sha256", tar["sha256"]),
                                                                   ("urls", [assets_url + tar["file"]])])),
                       ("layouts", layouts), ("parts", parts), ("questions", questions), ("devices", devices)])
    errs = devicejson.validate(doc, read_json(linux / CARDS_SCHEMA))
    if errs:
        raise CatalogError("the cards file fails its schema:\n  " + "\n  ".join(errs))
    data = jdump(doc).encode("utf-8")
    out.mkdir(parents=True, exist_ok=True)
    paths = [out / ("thimsy-linux-%s-cards.json" % release), out / "thimsy-linux-cards.json"]
    for p in paths:
        put_file(p, data)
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
            put_file(p, data)
    return changed


def stale_board_ids(linux: Path, files: Dict[str, bytes]) -> List[str]:
    """The board-id files an earlier build wrote for devices it no longer writes one for."""
    found = (p.relative_to(linux).as_posix() for p in linux.glob("board/*/devices/*.board-id"))
    return sorted(p for p in found if p not in files)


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
            for p in stale_board_ids(linux, files):
                changed.append("%s (no device in the catalog)" % p)
                if not args.check:
                    (linux / p).unlink()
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
            fam = next((f for f in cat["families"] if f["family"] == d["family"]), None)
            if fam is None:
                raise CatalogError("no family %s in the catalog" % d["family"])
            sys.stdout.write(board_id_text(d, fam["board_check_enforced"]))
            return 0
        ap.print_help()
        return 2
    except CatalogError as e:
        print("catalog.py: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
