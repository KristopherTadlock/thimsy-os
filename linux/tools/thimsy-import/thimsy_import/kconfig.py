"""Kernel configs: the family's base config, and the conformance check of Thimsy's fragment.

The base config is ROCKNIX's file as kernel_config_path() (config/functions) finds it:

    devices/$DEVICE/linux/$version/linux.$ARCH.conf
    devices/$DEVICE/linux/$LINUX/linux.$ARCH.conf
    devices/$DEVICE/linux/linux.$ARCH.conf
    linux/$version/...  linux/$LINUX/...  linux/...          (under projects/ROCKNIX)
    <linux package>/config/$version/... /$LINUX/... /...

The conformance check merges the base config and Thimsy's fragments the way
merge_config.sh does (a later value wins) and compares the result with the Thimsy-critical
options of kernel-critical.conf and kernel-critical.d/*.conf. Thimsy's fragments are
board/common/linux.d/*.fragment (every board's, CU-MEMORY), then
board/<family>/linux.d/*.fragment, each in name order (CU-REG-BUILD: a package adds its kernel
options as its own file there, and a critical one as its own kernel-critical.d/<name>.conf). It is a text merge: Kconfig dependencies resolved later by
olddefconfig are not modelled, so it catches a flipped option, not an unmet dependency.
"""

from __future__ import annotations

import re
from collections import OrderedDict
from pathlib import Path

from .rocknix import ImportError_

_SET = re.compile(r"^(CONFIG_[A-Za-z0-9_]+)=(.*)$")
_UNSET = re.compile(r"^# (CONFIG_[A-Za-z0-9_]+) is not set$")


def parse(text: str) -> "OrderedDict[str, str]":
    """CONFIG_X -> value; '# CONFIG_X is not set' -> 'n'; string values keep their quotes."""
    out: "OrderedDict[str, str]" = OrderedDict()
    for line in text.splitlines():
        s = line.strip()
        m = _SET.match(s)
        if m:
            out[m.group(1)] = m.group(2)
            continue
        m = _UNSET.match(s)
        if m:
            out[m.group(1)] = "n"
    return out


def config_path(tree, family: str, version: str, linux_var: str, arch: str):
    name = "linux.%s.conf" % arch
    dev = tree.device_dir(family) / "linux"
    prj = tree.project / "linux"
    pkg = tree.linux_pkg_dir() / "config"
    cands = []
    for base in (dev, prj, pkg):
        cands += [base / version / name, base / linux_var / name if linux_var else None, base / name]
    for c in cands:
        if c is not None and tree.resolve(c) is not None:
            return c
    raise ImportError_("no kernel config %s for %s" % (name, family))


def read_critical(path: Path, family: str) -> "OrderedDict[str, tuple]":
    """kernel-critical.conf: CONFIG_X=value lines under [all] or [FAMILY]; '=n' means off.

    Returns CONFIG_X -> (value, reason) for the family (a family line overrides [all])."""
    out: "OrderedDict[str, tuple]" = OrderedDict()
    section = None
    reason = ""
    for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        s = line.strip()
        if not s:
            reason = ""
            continue
        if s.startswith("#"):
            reason = s.lstrip("#").strip()
            continue
        m = re.match(r"^\[([A-Za-z0-9_-]+)\]$", s)
        if m:
            section = m.group(1)
            continue
        m = _SET.match(s)
        if not m or section is None:
            raise ImportError_("%s:%d: not a critical-option line: %s" % (path, n, s))
        if section in ("all", family):
            out[m.group(1)] = (m.group(2), reason)
    return out


def critical_files(path: Path) -> "list[Path]":
    """PATH, then every *.conf of the .d directory beside it (kernel-critical.conf's
    kernel-critical.d/), in name order."""
    files = [path]
    d = path.parent / (path.stem + ".d")
    if d.is_dir():
        files += sorted((p for p in d.iterdir() if p.is_file() and p.name.endswith(".conf")),
                        key=lambda p: p.name)
    return files


def read_critical_set(path: Path, family: str) -> "OrderedDict[str, tuple]":
    """The critical options of PATH and of its .d directory's files, for FAMILY. A later file
    may repeat an option with the same value; a different value is an error, since two
    packages cannot both need their own value of one option."""
    out: "OrderedDict[str, tuple]" = OrderedDict()
    where: "dict[str, Path]" = {}
    for f in critical_files(path):
        for opt, (want, reason) in read_critical(f, family).items():
            if opt in out and out[opt][0] != want:
                raise ImportError_("%s: %s=%s, but %s says %s=%s" % (f, opt, want, where[opt], opt, out[opt][0]))
            if opt not in out:
                out[opt] = (want, reason)
                where[opt] = f
    return out


def fragment_files(path: Path) -> "list[Path]":
    """Thimsy's kernel fragments at PATH: a linux.d directory's *.fragment in name order, or
    one file."""
    if path.is_dir():
        return sorted((p for p in path.iterdir() if p.is_file() and p.name.endswith(".fragment")),
                      key=lambda p: p.name)
    return [path] if path.is_file() else []


def read_fragments(paths: "list[Path]") -> "OrderedDict[str, str]":
    """The fragments merged in order, a later value winning (merge_config.sh)."""
    out: "OrderedDict[str, str]" = OrderedDict()
    for p in paths:
        for k, v in parse(p.read_text(encoding="utf-8")).items():
            out.pop(k, None)
            out[k] = v
    return out


def _norm(v: str | None) -> str:
    return "n" if v is None else v


def conformance(base: dict, fragment: "dict | None", critical: dict) -> dict:
    """Effective value of each critical option after the fragment; violations listed.

    A violation is 'flipped' when the fragment itself sets the wrong value, and
    'not-covered' when the base config is wrong and the fragment does not set it."""
    rows = []
    violations = []
    for opt, (want, reason) in critical.items():
        b = base.get(opt)
        f = fragment.get(opt) if fragment is not None else None
        eff = f if f is not None else b
        ok = _norm(eff) == want
        row = OrderedDict([("option", opt), ("want", want), ("base", _norm(b))])
        if f is not None:
            row["fragment"] = f
        row["ok"] = ok
        if not ok:
            row["problem"] = "flipped" if f is not None else "not-covered"
            violations.append(row)
        rows.append(row)
    if "CONFIG_VFAT_FS" in critical:
        row = iocharset_row(base, fragment)
        if row["option"] not in critical:      # else checked above already
            rows.append(row)
            if not row["ok"]:
                violations.append(row)
    return {"rows": rows, "violations": violations}


def nls_option(charset: str) -> str:
    """The NLS option a vfat I/O charset needs: iso8859-1 -> CONFIG_NLS_ISO8859_1,
    cp437 -> CONFIG_NLS_CODEPAGE_437, utf8 -> CONFIG_NLS_UTF8, koi8-r -> CONFIG_NLS_KOI8_R."""
    c = charset.strip().strip('"').lower()
    m = re.match(r"^cp(\d+)$", c)
    if m:
        return "CONFIG_NLS_CODEPAGE_%s" % m.group(1)
    return "CONFIG_NLS_" + re.sub(r"[^A-Za-z0-9]", "_", c).upper()


def iocharset_row(base: dict, fragment: "dict | None") -> "OrderedDict":
    """vfat loads its default I/O charset (CONFIG_FAT_DEFAULT_IOCHARSET, iso8859-1 when
    unset) even with the utf8 mount option; without that NLS built in, the info FAT does
    not mount and the device has no firmware (docs/linux/DEVICE-CATALOG.md 6.2)."""
    def eff(opt):
        f = fragment.get(opt) if fragment is not None else None
        return f if f is not None else base.get(opt)
    cs = eff("CONFIG_FAT_DEFAULT_IOCHARSET") or '"iso8859-1"'
    opt = nls_option(cs)
    row = OrderedDict([("option", opt), ("want", "y"), ("base", _norm(base.get(opt)))])
    if fragment is not None and fragment.get(opt) is not None:
        row["fragment"] = fragment[opt]
    row["ok"] = _norm(eff(opt)) == "y"
    if not row["ok"]:
        row["problem"] = "the FAT I/O charset %s needs it" % cs
    return row
