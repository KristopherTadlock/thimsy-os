"""What a family's firmware.json puts in the hardware pack's /lib/firmware (DECISIONS.md BUILD-14).

package/thimsy-firmware installs exactly the files firmware.json (format 2) lists, after
ROCKNIX's fixes, so a card has the firmware ROCKNIX installs for the family: the Wi-Fi and
Bluetooth files among them (the RG ARC-D's RTL8821CS). The bytes come from three downloads:

  linux-firmware   ROCKNIX's kernel-firmware tarball (PKG_URL at PKG_VERSION, PKG_SHA256),
                   unpacked by Buildroot; a "linux-firmware" entry's source path is in it
  rocknix          a file of ROCKNIX's kernel-firmware overlay (extra-firmware/), one download
                   each from the ROCKNIX tree at the imported commit
  rocknix-extra-firmware
                   a file of ROCKNIX/extra-firmware at the package's commit, one download each

Every entry is a file at its own path, as ROCKNIX's makeinstall_target copies it (cp -L): an
entry with link_to whose target is also installed becomes a relative symbolic link to that
target, so a link to a file ROCKNIX's overlay replaced gives the overlay's bytes as cp -L
did (rtl_bt/rtl8821cs_config.bin -> rtl8761b_config.bin); a link whose target is not listed
is a copy of its source. The regulatory database (an "upstream" wireless-regdb entry) is
Buildroot's wireless-regdb package's, not this one's.

problems() says why a document cannot be installed (the importer then selects no package);
plan() is the install, as data, for linux/tools/fw_install.py; package_mk() is the
generated/<family>/firmware.mk the package's recipe reads ($(eval $(file <...)), never include:
Buildroot names a package after the last makefile's folder). Standard library only.
"""

from __future__ import annotations

import re
from collections import OrderedDict

INSTALL_KINDS = ("linux-firmware", "rocknix", "rocknix-extra-firmware")
DOWNLOAD_KINDS = ("rocknix", "rocknix-extra-firmware")
ROCKNIX_REPO = "https://github.com/ROCKNIX/distribution"

_GITHUB = re.compile(r"^https://github\.com/([^/\s]+)/([^/\s]+?)(?:\.git)?/?$")
# A download's name and path: what Buildroot's download step and a make word list take as is.
_SAFE_NAME = re.compile(r"^[A-Za-z0-9._,+@=-]+$")
_SAFE_PATH = re.compile(r"^[A-Za-z0-9._,+@=/-]+$")
_SHA256 = re.compile(r"^[0-9a-f]{64}$")
_LF_TARBALL = re.compile(r"^linux-firmware-[A-Za-z0-9._-]+\.tar\.(?:gz|xz)$")


def raw_url(site, commit, path) -> "str | None":
    """The raw.githubusercontent.com address of PATH in a GitHub repository at COMMIT, or None
    when the site is not GitHub's or the path is not one a download can name."""
    m = _GITHUB.match(site or "")
    if not m or not commit or not _SAFE_PATH.match(path or ""):
        return None
    return "https://raw.githubusercontent.com/%s/%s/%s/%s" % (m.group(1), m.group(2), commit, path)


def path_problem(path) -> "str | None":
    """Why PATH cannot be a file under /lib/firmware, or None."""
    if not isinstance(path, str) or not path:
        return "an empty path"
    if path.startswith("/") or "\\" in path:
        return "not a relative path with / between its parts"
    parts = path.split("/")
    if any(p in ("", ".", "..") for p in parts):
        return "a path with an empty, . or .. part"
    if any(ord(c) < 32 or ord(c) == 127 for c in path):
        return "a control character in the path"
    return None


def _is_regdb(e: dict) -> bool:
    s = e.get("source") or {}
    return s.get("kind") == "upstream" and s.get("package") == "wireless-regdb" and e.get("load") == "builtin"


def _installed(doc: dict) -> list:
    """The entries this package installs, in the document's order."""
    return [e for e in doc.get("entries", []) if not _is_regdb(e)]


def problems(doc: dict) -> list:
    """Why DOC's files cannot be installed by thimsy-firmware; empty when they can."""
    out: list = []

    def say(msg):
        if msg not in out:
            out.append(msg)
    if doc.get("format") != 2:
        say("firmware.json is not format 2")
    lf = doc.get("linux_firmware") or {}
    if not lf.get("expanded"):
        say("ROCKNIX's lists are not expanded (the import had no linux-firmware WHENCE)")
    for p in doc.get("packages", []):
        if p.get("files") == "unexpanded":
            say("package %s: files not listed" % p.get("name"))
    dls = doc.get("downloads") or []
    names: dict = {}
    for d in dls:
        names.setdefault(d.get("name"), []).append(d)
        name = d.get("name") or "?"
        if not _SAFE_NAME.match(d.get("name") or ""):
            say("download %r: not a name a download can take" % name)
        if not d.get("url"):
            say("download %s: no address" % name)
        elif re.search(r"\s", d["url"]) or d["url"].rsplit("/", 1)[-1] != name:
            say("download %s: its address %s does not end in its name" % (name, d["url"]))
        if not _SHA256.match(d.get("sha256") or ""):
            say("download %s: no sha256" % name)
    for name, ds in names.items():
        if len(ds) > 1:
            say("two downloads named %s" % name)
    tarballs = [d for d in dls if d.get("kind") == "linux-firmware"]
    by_src = {(d.get("kind"), d.get("path")) for d in dls if d.get("kind") in DOWNLOAD_KINDS}
    need_tarball = False
    for e in doc.get("entries", []):
        src = e.get("source") or {}
        kind = src.get("kind")
        where = e.get("path")
        if e.get("unexpanded"):
            say("%s %s is not expanded" % (kind, src.get("path")))
            continue
        if _is_regdb(e):
            continue
        if kind == "upstream":
            say("%s comes from package %s, which thimsy-firmware does not build" % (where, src.get("package")))
            continue
        if kind not in INSTALL_KINDS:
            say("%s is a %s file, which thimsy-firmware cannot make" % (where, kind))
            continue
        why = path_problem(where)
        if why:
            say("%r: %s" % (where, why))
            continue
        if e.get("load") == "builtin" and not _SAFE_PATH.match(where):
            say("%r: a built-in file's path must be one a make list can take" % where)
        if e.get("link_to") is not None and path_problem(e["link_to"]):
            say("%r: its link target %r is not a firmware path" % (where, e["link_to"]))
        if kind == "linux-firmware":
            need_tarball = True
            why = path_problem(src.get("path"))
            if why:
                say("%r: its linux-firmware path: %s" % (where, why))
            elif e.get("purpose") == "licence" and not _SAFE_PATH.match(src["path"]):
                say("%r: licence %r is not a name a make list can take" % (where, src["path"]))
            if src.get("tag") != lf.get("tag"):
                say("%s: linux-firmware %s, the document's tag is %s" % (where, src.get("tag"), lf.get("tag")))
        elif (kind, src.get("path")) not in by_src:
            say("%s: no download for %s %s" % (where, kind, src.get("path")))
    if need_tarball:
        if len(tarballs) != 1:
            say("no linux-firmware tarball to download (ROCKNIX's kernel-firmware PKG_URL)")
        elif not _LF_TARBALL.match(tarballs[0].get("name") or ""):
            say("the linux-firmware download %s is not a linux-firmware tarball" % tarballs[0].get("name"))
    for path, srcs in _sources(doc).items():
        if len(srcs) > 1:
            say("%s: two different sources (%s)" % (path, ", ".join(sorted(srcs))))
    return out


def _sources(doc: dict) -> "OrderedDict[str, set]":
    """dest -> the distinct sources the installable entries give it."""
    out: "OrderedDict[str, set]" = OrderedDict()
    for e in _installed(doc):
        src = e.get("source") or {}
        if src.get("kind") not in INSTALL_KINDS or e.get("unexpanded"):
            continue
        key = "%s:%s" % (src.get("kind"), src.get("path"))
        if e.get("link_to"):
            key += " (link to %s)" % e["link_to"]
        out.setdefault(e.get("path"), set()).add(key)
    return out


class Plan:
    """The install as data. files: [(dest, "tree", path in the unpacked tarball) or
    (dest, "dl", download name)]; links: [(dest, relative target)]; both in the document's
    order, each dest once."""

    def __init__(self):
        self.files: list = []
        self.links: list = []
        self.tag = None

    def dests(self) -> list:
        return [d for d, _k, _r in self.files] + [d for d, _t in self.links]


def relative_link(dest: str, target: str) -> str:
    """TARGET (a path under /lib/firmware) as a link at DEST names it."""
    a = dest.split("/")[:-1]
    b = target.split("/")
    i = 0
    while i < len(a) and i < len(b) - 1 and a[i] == b[i]:
        i += 1
    return "/".join([".."] * (len(a) - i) + b[i:])


def plan(doc: dict) -> Plan:
    """The install; raises ValueError with every problem when there is one."""
    bad = problems(doc)
    if bad:
        raise ValueError("firmware.json cannot be installed:\n  " + "\n  ".join(bad))
    p = Plan()
    p.tag = (doc.get("linux_firmware") or {}).get("tag")
    dl_name = {(d["kind"], d["path"]): d["name"] for d in doc.get("downloads", [])
               if d.get("kind") in DOWNLOAD_KINDS}
    entries = _installed(doc)
    listed = {e["path"] for e in entries}
    seen = set()
    for e in entries:
        dest = e["path"]
        if dest in seen:
            continue
        seen.add(dest)
        target = e.get("link_to")
        if target and target in listed and target != dest:
            p.links.append((dest, relative_link(dest, target)))
            continue
        src = e["source"]
        if src["kind"] == "linux-firmware":
            p.files.append((dest, "tree", src["path"]))
        else:
            p.files.append((dest, "dl", dl_name[(src["kind"], src["path"])]))
    return p


def licence_files(doc: dict) -> list:
    """The linux-firmware licence texts the document installs (their tarball names), sorted."""
    return sorted({e["source"]["path"] for e in _installed(doc)
                   if e.get("purpose") == "licence" and (e.get("source") or {}).get("kind") == "linux-firmware"})


def builtin_files(doc: dict) -> list:
    """The built-in (CONFIG_EXTRA_FIRMWARE) files this package installs, sorted."""
    return sorted({e["path"] for e in _installed(doc) if e.get("load") == "builtin"})


def _words(name: str, words: list) -> list:
    if not words:
        return ["%s =" % name]
    return ["%s = \\" % name] + ["\t%s%s" % (w, " \\" if i < len(words) - 1 else "") for i, w in enumerate(words)]


def package_mk(doc: dict, family: str) -> str:
    """generated/<family>/firmware.mk: what package/thimsy-firmware downloads for DOC.
    Raises ValueError when DOC cannot be installed."""
    plan(doc)
    tag = doc["linux_firmware"]["tag"]
    commit = doc.get("rocknix_commit") or ""
    tar = next((d for d in doc["downloads"] if d["kind"] == "linux-firmware"), None)
    files = [d for d in doc["downloads"] if d["kind"] in DOWNLOAD_KINDS]
    lines = ["# Generated by thimsy-import from ROCKNIX %s (%s) for %s. Do not edit."
             % (doc.get("rocknix_tag"), commit[:12], family),
             "# package/thimsy-firmware's downloads for the files firmware.json lists (DECISIONS.md",
             "# BUILD-14): linux-firmware at ROCKNIX's kernel-firmware PKG_VERSION, and each file of",
             "# ROCKNIX's own at its commit. The hashes are in package/thimsy-firmware/thimsy-firmware.hash.",
             "THIMSY_FIRMWARE_PIN = %s-%s" % (tag, commit[:12])]
    lines.append("THIMSY_FIRMWARE_LF_TAG = %s" % tag)
    if tar is not None:
        lines.append("THIMSY_FIRMWARE_LF_SITE = %s" % tar["url"].rsplit("/", 1)[0])
        lines.append("THIMSY_FIRMWARE_LF_SOURCE = %s" % tar["name"])
    else:
        lines += ["THIMSY_FIRMWARE_LF_SITE =", "THIMSY_FIRMWARE_LF_SOURCE ="]
    lines += _words("THIMSY_FIRMWARE_FILE_URLS", [d["url"] for d in files])
    lines += _words("THIMSY_FIRMWARE_LF_LICENCES", licence_files(doc))
    lines += _words("THIMSY_FIRMWARE_BUILTIN", builtin_files(doc))
    return "\n".join(lines) + "\n"


def downloads(lf_url, lf_sha256, commit, packages: list, entries: list, sums: dict) -> list:
    """firmware.json's "downloads": the linux-firmware tarball (ROCKNIX's PKG_URL and
    PKG_SHA256), then each ROCKNIX file an entry takes, with its address at its commit and the
    sum of the bytes the import read. ENTRIES: the import's Entry objects; SUMS: (kind, path)
    -> (sha256, size)."""
    out = []
    if lf_url:
        out.append(OrderedDict([("kind", "linux-firmware"), ("name", lf_url.rsplit("/", 1)[-1]),
                                ("url", lf_url), ("sha256", lf_sha256),
                                ("sha256_from", "ROCKNIX's kernel-firmware PKG_SHA256")]))
    sites = {"rocknix": (ROCKNIX_REPO, commit)}
    for p in packages:
        if p.get("name") == "extra-firmware":
            sites["rocknix-extra-firmware"] = (p.get("site"), p.get("version"))
    used = sorted({(e.source.get("kind"), e.source.get("path")) for e in entries
                   if e.source.get("kind") in DOWNLOAD_KINDS and not e.unexpanded})
    for kind, path in used:
        site, at = sites.get(kind, (None, None))
        s = sums.get((kind, path))
        out.append(OrderedDict([("kind", kind), ("name", path.rsplit("/", 1)[-1]), ("path", path),
                                ("url", raw_url(site, at, path)),
                                ("sha256", s[0] if s else None), ("bytes", s[1] if s else None)]))
    return out
