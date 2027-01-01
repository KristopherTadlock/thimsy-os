"""Firmware per family, in ROCKNIX's order; every file kept, its licence recorded.

Owner, 2026-11-29 (docs/linux/DEVICE-CATALOG.md 4.2 and 5.1): a device's card holds what
ROCKNIX installs for its family, after ROCKNIX's own fixes. Licences are recorded, never
used to leave a file out; this replaces decision 24's licence gate for the Linux build.

ROCKNIX names firmware in these places, all read here and never run:

1. The kernel-firmware package (projects/ROCKNIX/packages/linux-firmware/kernel-firmware):
   its makeinstall_target reads one list of .dat files, in this order:
     * config/kernel-firmware.dat, by find_file_path's search (seven places, first wins);
       else the package's firmwares/any.dat and firmwares/${TARGET_ARCH}.dat;
     * then projects/ROCKNIX/config/kernel-firmware-{any,${TARGET_ARCH}}.dat;
     * then projects/ROCKNIX/devices/<FAMILY>/config/kernel-firmware-{any,${TARGET_ARCH}}.dat.
   A list that does not exist is skipped. Each line is a pattern (read -r strips the
   blanks around it, so ROCKNIX's "starts with a space" test never fires; empty lines and
   "#" lines are skipped): the shell globs it inside the copied tree and find walks every
   match, so "rt*/*" takes every file under every top-level folder starting with "rt". A
   pattern that matches nothing stops ROCKNIX's build, and stops this import too.
   The copied tree is what linux-firmware's copy-firmware.sh installs after the package's
   patches are applied (WHENCE's File, RawFile and Link entries, with the entries the patches
   add to WHENCE), with the package's extra-firmware/ folder copied over it. A file a patch
   adds or changes is in it only when that WHENCE lists it: copy-firmware.sh copies nothing
   else, so a patch that adds a file and no WHENCE entry changes nothing ROCKNIX installs
   (firmware.json lists such files under "patch_files_not_installed"). A patch in any other
   folder scripts/unpack applies stops the import. After the copy come
   ROCKNIX's fixes (remove, link, move,
   copy), read from makeinstall_target's lines as data; a line this module does not know
   stops the import, and a scripts/cleanup.sh found by find_file_path stops it too (exit 3).
2. The family's CONFIG_EXTRA_FIRMWARE block in packages/linux/package.mk (built into the
   kernel), plus regulatory.db when CONFIG_CFG80211=y
   (ROCKNIX's or ours; ours may make ROCKNIX's built-in one a module and keep the database).
3. The FIRMWARE="..." option: whole packages. extra-firmware copies <FAMILY>/* from the
   ROCKNIX/extra-firmware repository at its PKG_VERSION commit; others are recorded with
   their source, their files not listed (said so in the entry).

Without linux-firmware's WHENCE (--linux-firmware DIR or --whence FILE) patterns stay
patterns, marked "unexpanded"; tools/catalog.py refuses to make a card from one.

The document's "downloads" say where package/thimsy-firmware fetches the bytes (fwinstall.py,
DECISIONS.md BUILD-14): linux-firmware's tarball from kernel-firmware's PKG_URL with its
PKG_SHA256, and each ROCKNIX file an entry takes at its commit, with the sum of what was read.
"""

from __future__ import annotations

import fnmatch
import hashlib
import os
import re
from collections import OrderedDict

from . import fwinstall, patches
from .linuxmk import LinuxMk
from .options import _value
from .rocknix import GuardStop, ImportError_, normalise_newlines

FORMAT = 2
KF_NAME = "kernel-firmware"
EF_NAME = "extra-firmware"
LICENCE_DIR = "LICENCES"

_UNKNOWN_LICENCE = re.compile(r"unknown|not redistributable|no licen[cs]e", re.I)
_LICENCE_FILE = re.compile(r"\b(LICEN[CS]E[A-Za-z0-9_.\-]*|GPL-[23](?!\.?[\w\-]))")
_GLOB = re.compile(r"[*?\[]")
_KCONFIG = re.compile(r"^[A-Z][A-Z0-9]*(?:_[A-Z0-9]+)*$")


# --- linux-firmware's WHENCE ------------------------------------------------------------

class Whence:
    """WHENCE's entries: files (File/RawFile/Link) with each one's licence text, and the
    links' targets."""

    def __init__(self):
        self.files: "OrderedDict[str, str]" = OrderedDict()   # path -> licence ("" unknown)
        self.links: "OrderedDict[str, str]" = OrderedDict()   # link path -> target path

    def licence(self, path: str) -> str:
        return self.files.get(path, "")


def parse_whence(text: str) -> Whence:
    """Blocks between dashed lines; each File/RawFile/Link takes the next Licence line
    after it in its block, as WHENCE writes a licence after the files it covers (a block may
    have several: rtl_bt's Intel-licensed files, then Realtek's); files after a block's last
    Licence line take that last one (BUILD-14 review). A Link's target is relative to the link's directory, as copy-firmware.sh
    makes it. Names are read as copy-firmware.sh reads them, with the shell's read: a
    backslash keeps the character after it and is dropped ("Raspberry\\ Pi" is
    "Raspberry Pi"; BUILD-14)."""
    w = Whence()
    pending: list = []
    licence = None    # the block's last Licence line so far

    def flush():
        lic = licence if licence and not _UNKNOWN_LICENCE.search(licence) else ""
        for kind, name, target in pending:
            w.files.setdefault(name, lic)
            if kind == "link":
                w.links[name] = target
        pending.clear()
    for line in text.splitlines():
        if line.startswith("----------"):
            flush()
            licence = None
            continue
        m = re.match(r"^(File|RawFile):\s*(.+?)\s*$", line)
        if m:
            pending.append(("file", _read_unescape(_unquote(m.group(2))), None))
            continue
        m = re.match(r"^Link:\s*(.+?)\s*->\s*(.+?)\s*$", line)
        if m:
            link = _read_unescape(_unquote(m.group(1)))
            base = link.rsplit("/", 1)[0] if "/" in link else ""
            target = _read_unescape(_unquote(m.group(2)))
            pending.append(("link", link, norm_path(base + "/" + target if base else target)))
            continue
        m = re.match(r"^Licen[cs]e:\s*(.*?)\s*$", line)
        if m:
            licence = m.group(1)
            flush()
    flush()
    return w


def _read_unescape(s: str) -> str:
    """S as the shell's read (without -r) gives it: each backslash dropped and the character
    after it kept, so an escaped blank stays in the name."""
    return re.sub(r"\\(.)", r"\1", s)


def _unquote(s: str) -> str:
    if len(s) >= 2 and s[0] == s[-1] == '"':
        return s[1:-1]
    return s


def norm_path(path: str) -> str:
    out: list = []
    for part in path.split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            if out:
                out.pop()
            continue
        out.append(part)
    return "/".join(out)


def licence_files(text) -> list:
    """The licence texts a WHENCE licence line names (LICENCE.x, LICENSE.x, and the GPL texts
    GPL-2 and GPL-3, as in "See GPL-2 for details."; not a version such as GPL-2.0)."""
    if not text:
        return []
    return sorted(set(m.rstrip(".") for m in _LICENCE_FILE.findall(text)))


# --- the .dat lists ------------------------------------------------------------------------

def parse_dat(text: str) -> list:
    """[(comment, pattern)] from a kernel-firmware .dat file, as ROCKNIX reads it: each
    pattern with the nearest "#" line above it ("" when there is none).

    One difference, on purpose: a last line without a line end is read. ROCKNIX's `while
    read` drops it. Its SM6450 image so lacks the files of its only Wi-Fi line
    (ath10k/WCN3990); SM8750's gen80000_aqe.fw is left out of /lib/firmware, but its kernel
    has the file built in (CONFIG_EXTRA_FIRMWARE)."""
    out = []
    comment = ""
    for line in text.splitlines():
        s = line.strip()           # read -r with the default IFS strips the blanks
        if not s:
            continue
        if s.startswith("#"):
            comment = s.lstrip("#").strip()
            continue
        out.append((comment, s))
    return out


def dat_driver(comment) -> "str | None":
    """The driver a .dat comment names, or None. Only a comment that looks like a Kconfig
    symbol (RTW_88, DRM_MSM) is taken as one; any.dat's comments are section labels
    ("aarch64", "mediatek", "Panthor GPU firmware") and stay comments."""
    c = (comment or "").strip()
    return c if _KCONFIG.match(c) else None


def find_file_path(tree, family: str, rel: str, pkg_name: str, pkg_dir):
    """ROCKNIX's find_file_path (config/functions, find_path): the first existing file."""
    for base in (tree.project / "devices" / family / "packages" / pkg_name,
                 tree.project / "devices" / family,
                 tree.project / "packages" / pkg_name,
                 tree.project,
                 tree.root / "distributions" / "ROCKNIX" / "packages" / pkg_name,
                 tree.root / "distributions" / "ROCKNIX",
                 pkg_dir):
        p = base / rel
        if tree.resolve(p) is not None:
            return p
    return None


def find_package(tree, name: str):
    """get_pkg_directory: the project's package of that name, else the distribution's."""
    for base in (tree.project / "packages", tree.root / "packages"):
        if not base.is_dir():
            continue
        hits = sorted(p.parent for p in base.rglob("package.mk") if p.parent.name == name)
        if len(hits) > 1:
            raise ImportError_("two packages named %s: %s" % (name, ", ".join(tree.rel(h) for h in hits)))
        if hits:
            return hits[0]
    return None


def dat_lists(tree, family: str, arch: str, pkg_dir) -> list:
    """[(path, exists)] in makeinstall_target's order."""
    dat = find_file_path(tree, family, "config/kernel-firmware.dat", KF_NAME, pkg_dir)
    if dat is not None:
        lists = [dat]
    else:
        lists = [pkg_dir / "firmwares" / "any.dat", pkg_dir / "firmwares" / ("%s.dat" % arch)]
    for base in (tree.project / "config", tree.project / "devices" / family / "config"):
        lists += [base / "kernel-firmware-any.dat", base / ("kernel-firmware-%s.dat" % arch)]
    return [(p, tree.resolve(p) is not None) for p in lists]


def package_var(text: str, key: str, where: str):
    """KEY's value in a package.mk, or None when it is never set. One plain KEY=value at the
    top level is read; a second one, an append or one under a condition stops the import."""
    rx = re.compile(r"^(\s*|.*(?:&&|\|\||;)\s*)%s(\+?=)(.*)$" % re.escape(key))
    hits = [(n, m) for n, m in ((n, rx.match(line)) for n, line in enumerate(text.splitlines(), 1)
                                if not line.lstrip().startswith("#")) if m]
    if not hits:
        return None
    n, m = hits[-1]
    if len(hits) > 1 or m.group(1) or m.group(2) != "=":
        raise _by_hand(where, n, "%s set twice or under a condition" % key, m.group(0))
    return _value(m.group(3))[0]


# --- the copied tree -----------------------------------------------------------------------

def _is_link(p) -> bool:
    """P is a symbolic link, or one a Windows checkout stored as its target's name."""
    if p.is_symlink():
        return True
    if not p.is_file() or not 0 < p.stat().st_size <= 255:
        return False
    data = p.read_bytes()
    if data.startswith(b"/") or any(b < 32 for b in data):
        return False
    try:
        return os.path.lexists(os.path.join(str(p.parent), data.decode("utf-8")))
    except (UnicodeDecodeError, ValueError):
        return False


def star_files(base) -> list:
    """[(path, Path, is a link)] of what the shell's "cp -r BASE/*" copies: every file under
    BASE but those under a name that starts with a dot at the top, which * does not match."""
    out = []
    for p in sorted(base.rglob("*"), key=lambda q: q.as_posix()):
        rel = p.relative_to(base).as_posix()
        if rel.startswith("."):
            continue
        link = _is_link(p)
        if link or p.is_file():
            out.append((rel, p, link))
    return out


class Node:
    """One file of the copied tree, or of the installed set: where its bytes come from."""

    def __init__(self, path: str, source: dict, licence, link_to=None):
        self.path = path
        self.source = source
        self.licence = licence
        self.link_to = link_to
        self.replaces = None
        self.made_from = None
        self.note = None
        self.origin: list = []
        self.driver = None
        self.comment = None

    def installed(self) -> "Node":
        """A copy for the installed set, so fixes and origins never touch the tree."""
        n = Node(self.path, self.source, self.licence, self.link_to)
        n.replaces, n.made_from, n.note = self.replaces, self.made_from, self.note
        return n


class CopiedTree:
    """PKG_FW_SOURCE after post_patch: files by path; directories derived from them."""

    def __init__(self):
        self.nodes: "OrderedDict[str, Node]" = OrderedDict()
        self.not_installed: list = []   # patched files the patched WHENCE does not list
        self.overlay_links: set = set()   # overlay files (ROCKNIX paths) that are links
        self._dirs = None

    def add(self, node: Node) -> None:
        self.nodes[node.path] = node
        self._dirs = None

    def dirs(self) -> set:
        if self._dirs is None:
            out = set()
            for p in self.nodes:
                parts = p.split("/")
                for i in range(1, len(parts)):
                    out.add("/".join(parts[:i]))
            self._dirs = out
        return self._dirs

    def children(self, d: str) -> list:
        prefix = d + "/" if d else ""
        names = set()
        for p in list(self.nodes) + sorted(self.dirs()):
            if p.startswith(prefix) and p != d:
                names.add(p[len(prefix):].split("/", 1)[0])
        return sorted(names)

    def glob(self, pattern: str) -> list:
        """The shell's expansion of an unquoted word inside the tree: each component
        matched against the names below the previous matches; "*" and "?" never match a
        leading "." or a "/"."""
        segs = [s for s in pattern.split("/") if s not in ("", ".")]
        cur = [""]
        dirs = self.dirs()
        for i, seg in enumerate(segs):
            nxt = []
            last = i == len(segs) - 1
            for d in cur:
                if d and d not in dirs:
                    continue
                if not _GLOB.search(seg):
                    cand = (d + "/" + seg) if d else seg
                    if cand in self.nodes or cand in dirs:
                        nxt.append(cand)
                    continue
                for name in self.children(d):
                    if name.startswith(".") and not seg.startswith("."):
                        continue
                    if fnmatch.fnmatchcase(name, seg):
                        cand = (d + "/" + name) if d else name
                        if last or cand in dirs:
                            nxt.append(cand)
            cur = nxt
        return sorted(set(c for c in cur if c))

    def walk(self, p: str) -> list:
        """find P: P itself when it is a file, else every file under it."""
        if p in self.nodes:
            return [p]
        prefix = p + "/"
        return sorted(q for q in self.nodes if q.startswith(prefix))

    def chosen(self, path: str) -> Node:
        """The file at PATH, which a list or the kernel takes. A link that leads to no file
        stops the import, as cp -L stops ROCKNIX's build; so does a link in ROCKNIX's
        overlay, whose download would be the link's text."""
        node = self.nodes[path]
        target = node if node.link_to is None else self.nodes.get(node.link_to)
        if target is None or target.link_to is not None:
            raise ImportError_("WHENCE's link %s leads to %s, which is not a file linux-firmware installs"
                               % (path, node.link_to))
        if target.source.get("path") in self.overlay_links:
            raise ImportError_("%s is a symbolic link: port it by hand" % target.source["path"])
        return node

    def copied(self, node: Node, listed: set) -> Node:
        """NODE, or for a link whose target is not installed (not in LISTED) and whose
        target's bytes are a patch's or the overlay's, a copy of that target: cp -L's file."""
        target = self.nodes.get(node.link_to) if node.link_to else None
        if target is None or node.link_to in listed or target.source["kind"] == "linux-firmware":
            return node
        n = Node(node.path, target.source, target.licence)
        n.replaces, n.made_from = target.replaces, target.made_from
        n.note = "a WHENCE link to %s, which is not installed: a copy of that file" % node.link_to
        n.origin, n.driver, n.comment = node.origin, node.driver, node.comment
        return n


def build_tree(whence: Whence, lf_tag: str, overlay: list, patched: list,
               patch_whence: "Whence | None" = None, overlay_links=()) -> CopiedTree:
    """The copied tree, in post_patch's order: copy-firmware.sh copies what the patched
    WHENCE lists (linux-firmware's entries plus patch_whence's), a file a patch adds or
    changes with the patch's bytes; then the overlay over them. overlay: [(path,
    rocknix_rel)]; patched: [(path, patch_rel, "added"|"changed")]. A patched file the
    patched WHENCE does not list is not copied: it goes to the tree's not_installed.
    overlay_links: the overlay's rocknix_rel that are symbolic links."""
    t = CopiedTree()
    t.overlay_links = set(overlay_links)
    listed = Whence()
    for w in (whence, patch_whence):
        if w is None:
            continue
        for path, lic in w.files.items():
            listed.files.setdefault(path, lic)
        listed.links.update(w.links)
    for path, lic in listed.files.items():
        target = listed.links.get(path)
        src_path = path
        if target is not None:
            seen = set()
            while target in listed.links and target not in seen:
                seen.add(target)
                target = listed.links[target]
            src_path = target
        t.add(Node(path, OrderedDict([("kind", "linux-firmware"), ("tag", lf_tag), ("path", src_path)]),
                   lic or None, link_to=target))
    for path, patch_rel, made in patched:
        if path not in listed.files:
            t.not_installed.append(OrderedDict([("path", path), ("patch", patch_rel), ("change", made)]))
            continue
        n = Node(path, OrderedDict([("kind", "thimsy-release"), ("path", path)]), listed.licence(path) or None)
        n.made_from = OrderedDict([("patch", patch_rel), ("change", made)])
        if made == "added":
            n.note = ("added by ROCKNIX's patch with its WHENCE entry, so copy-firmware.sh installs it; "
                      "Thimsy ships the patch's text as ROCKNIX's fix")
        t.add(n)
    for path, rel in overlay:
        old = t.nodes.get(path)
        if old is not None and old.link_to in t.nodes and rel not in t.overlay_links:
            path = old.link_to       # cp writes through a link: its target gets the bytes
            old = t.nodes[path]
        n = Node(path, OrderedDict([("kind", "rocknix"), ("path", rel)]), None)
        if old is not None:
            n.replaces = ("linux-firmware %s" % path if old.source.get("kind") == "linux-firmware"
                          else "%s from ROCKNIX's patch" % path)
        t.add(n)
    return t


_DIFF = re.compile(r"^diff --git a/(\S+) b/(\S+)$")


def patch_files(text: str, rel: str) -> list:
    """[(path, "added"|"changed")] a kernel-firmware patch touches, WHENCE left out (see
    patch_whence). A binary patch, a deletion, a rename or a patch that is not git's stops the
    import (a hand port)."""
    if not re.search(r"^diff --git ", text, re.M):
        raise ImportError_("%s is not a git patch: port it by hand" % rel)
    out = []
    cur = None
    new = False

    def end():
        if cur is not None and cur != "WHENCE":
            out.append((cur, "added" if new else "changed"))
    for line in text.splitlines():
        m = _DIFF.match(line)
        if m:
            end()
            if m.group(1) != m.group(2):
                raise ImportError_("%s renames %s: port it by hand" % (rel, m.group(1)))
            cur, new = m.group(2), False
            continue
        if line.startswith("diff --git "):
            raise ImportError_("%s: file name not understood, port it by hand: %s" % (rel, line))
        if line.startswith("new file mode"):
            new = True
        elif line.startswith("deleted file mode"):
            raise ImportError_("%s deletes %s: port it by hand" % (rel, cur))
        elif line.startswith("GIT binary patch") or line.startswith("Binary files "):
            raise ImportError_("%s changes the binary %s: port it by hand" % (rel, cur))
    end()
    return out


_WHENCE_ENTRY = re.compile(r"^(File|RawFile|Link|Licen[cs]e):")


def patch_whence(text: str, rel: str) -> Whence:
    """The File, RawFile and Link entries a patch adds to WHENCE (its added lines read as
    WHENCE text, so an added Licence line gives their licence). A patch that removes or
    changes an entry stops the import (a hand port)."""
    added: list = []
    inside = False
    in_hunk = False
    for line in text.splitlines():
        m = _DIFF.match(line)
        if m:
            inside, in_hunk = m.group(2) == "WHENCE", False
            continue
        if not inside:
            continue
        if line.startswith("@@"):
            in_hunk = True
            continue
        if not in_hunk:
            continue
        if line.startswith("+"):
            added.append(line[1:])
        elif line.startswith("-") and _WHENCE_ENTRY.match(line[1:]):
            raise ImportError_("%s removes or changes WHENCE's %r: port it by hand" % (rel, line[1:].strip()))
    return parse_whence("\n".join(added))


def check_patch_places(tree, family: str, arch: str, kf, mk_text: str, version) -> None:
    """Stop when scripts/unpack would apply a kernel-firmware patch from a folder other than
    the package's patches/ (patches.py has the order): only that one is read here."""
    if re.search(r"^[^#\n]*\bPKG_PATCH_DIRS\b", mk_text, re.M):
        raise ImportError_("%s sets PKG_PATCH_DIRS: port its patches by hand" % tree.rel(kf / "package.mk"))
    for _label, d in patches.source_dirs(tree, family, version or "", [], arch, KF_NAME, kf)[1:]:
        found = sorted(d.glob("*.patch")) if d != kf / "patches" else []
        if found:
            raise ImportError_("%s: ROCKNIX applies it to kernel-firmware from a folder this import does "
                               "not read: port it by hand" % tree.rel(found[0]))


def patch_added_text(text: str, path: str):
    """The text a patch's new-file hunk gives PATH (for the release's fixes tar), or None."""
    lines = text.splitlines()
    out = None
    inside = False
    for line in lines:
        m = _DIFF.match(line)
        if m:
            inside = m.group(2) == path
            continue
        if not inside:
            continue
        if line.startswith("@@"):
            out = [] if out is None else out
            continue
        if out is None:
            continue
        if line.startswith("+"):
            out.append(line[1:])
        elif line.startswith("\\ No newline"):
            if out:
                return "\n".join(out)
    return None if out is None else "\n".join(out) + "\n"


# --- makeinstall_target: the copy loop and the fixes ---------------------------------------

_KNOWN_LINES = [re.compile(p) for p in (
    r"^makeinstall_target\(\)\s*\{$", r"^\}$",
    r"^(then|else|fi|do|done|esac|;;)$",
    r"^FW_TARGET_DIR=\S+$", r"^PKG_KERNEL_CFG_FILE=.*$",
    r"^FW_LISTS\+?=.*$",
    r"^if find_file_path config/kernel-firmware\.dat; then$",
    r"^for fwlist in \$\{FW_LISTS\}; do$",
    r'^\[ -f "\$\{fwlist\}" \] \|\| continue$',
    r"^while read -r fwline; do$", r"^while read -r fwfile; do$",
    r'^\[ -z "\$\{fwline\}" \] && continue$',
    r"^\[\[ \$\{fwline\} =~ .*\]\] && continue$",
    r'^eval .*find "\$\{fwline\}".*die "ERROR: Firmware pattern does not exist: \$\{fwline\}"$',
    r'^mkdir -p "?\$\{FW_TARGET_DIR\}"?$',
    r'^mkdir -p "\$\(dirname "\$\{FW_TARGET_DIR\}/\$\{fwfile\}"\)"$',
    r'^cp -Lv "\$\{PKG_FW_SOURCE\}/\$\{fwfile\}" "\$\{FW_TARGET_DIR\}/\$\{fwfile\}"$',
    r'^done <<<"\$\(cd \$\{PKG_FW_SOURCE\} && eval "find "\$\{fwline\}""\)"$',
    r'^done < ?"\$\{fwlist\}"$',
    # The real loop (in ROCKNIX since 2025-07, cut from the rocknix-mini fixture; first read at
    # tag 20261202): a directory find lists is skipped, a missing file stops the build. The
    # expansion below takes only the files under a match, never a directory, and a pattern
    # that matches nothing stops the import, so the lines add nothing to translate.
    r'^\[ -d "\$\{PKG_FW_SOURCE\}/\$\{fwfile\}" \] && continue$',
    r'^if \[ -f "\$\{PKG_FW_SOURCE\}/\$\{fwfile\}" \]; then$',
    r'^echo "ERROR: Firmware file \$\{fwfile\} does not exist - aborting"$',
    r"^exit 1$",
    r"^find_file_path scripts/cleanup\.sh && \$\{FOUND_PATH\} \$\{FW_TARGET_DIR\} \|\| true$",
)]
_REMOVE = re.compile(r'^\[ "\$\{TARGET_ARCH\}" (!=|=) "([^"]+)" \] && rm -fr \$\{FW_TARGET_DIR\}/(\S+)$')
_IF_DEVICE = re.compile(r'^if \[ "?\$\{DEVICE\}"? = "([A-Za-z0-9_]+)" \]; then$')
_FOR_LINK = re.compile(r"^for i in \$\{FW_TARGET_DIR\}/(\S+); do$")
_LN = re.compile(r'^ln -s "([^"$]+)/\$\(basename \$\{i\}\)" "\$\{FW_TARGET_DIR\}/\$\(basename \$\{i%\.\*\}\)"$')
_MOVE = re.compile(r"^mv \$\{FW_TARGET_DIR\}/(\S+)/\* \$\{FW_TARGET_DIR\}/(\S+?)/?$")
_COPY = re.compile(r"^cp -Lv \$\{FW_TARGET_DIR\}/(\S+) \$\{FW_TARGET_DIR\}/(\S+?)/?$")
# What seg_match does not read as the shell does: braces, variables, quotes, [[:class:]]. A
# fix may match nothing (rm -f), so a pattern misread would pass in silence.
_NOT_PLAIN_GLOB = re.compile(r"[{}$\"'\\`()]|\[:")


def _by_hand(where: str, line: int, why: str, text: str) -> ImportError_:
    return ImportError_("%s, line %d: %s, port it by hand: %s" % (where, line, why, text.strip()))


def read_fixes(lines: list, where: str, first: int = 1) -> list:
    """ROCKNIX's fixes after the copy, as data, in order. Each fix's "when" lists
    conditions that must all hold. A line this function does not know stops the import, and
    so do the shapes whose condition it would get wrong: the else of a family's if, and a fix
    inside one of the copy loop's own ifs. FIRST: the file's line number of lines[0]."""
    fixes = []
    cond: list = []        # the open if-blocks' conditions (None for a structural if)
    loop = None

    def when(n, s):
        if None in cond:
            raise _by_hand(where, n, "a fix under a condition this import does not model", s)
        return list(cond)

    def glob(n, s, pattern):
        pattern = pattern.rstrip("/")       # rm -fr dir/ removes dir
        if not pattern or _NOT_PLAIN_GLOB.search(pattern):
            raise _by_hand(where, n, "pattern not understood", s)
        return pattern
    for n, raw in enumerate(lines, first):
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        m = _IF_DEVICE.match(s)
        if m:
            cond.append(OrderedDict([("family", m.group(1))]))
            continue
        if re.match(r"^if\s", s) and any(rx.match(s) for rx in _KNOWN_LINES):
            cond.append(None)
            continue
        if s == "fi":
            if cond:
                cond.pop()
            continue
        if s == "else" and (not cond or cond[-1]):
            raise _by_hand(where, n, "the else of a family's if is not modelled", s)
        m = _REMOVE.match(s)
        if m:
            arch = OrderedDict([("target_arch", m.group(2)), ("not", m.group(1) == "!=")])
            fixes.append(OrderedDict([("kind", "remove"), ("pattern", glob(n, s, m.group(3))),
                                      ("when", when(n, s) + [arch])]))
            continue
        m = _FOR_LINK.match(s)
        if m:
            loop = glob(n, s, m.group(1))
            continue
        m = _LN.match(s)
        if m:
            if loop is None:
                raise _by_hand(where, n, "ln outside its loop", s)
            fixes.append(OrderedDict([("kind", "link_to"), ("glob", loop), ("dir", m.group(1)),
                                      ("link", "{stem}"), ("when", when(n, s))]))
            continue
        if s == "done" and loop is not None:
            loop = None
            continue
        m = _MOVE.match(s)
        if m:
            fixes.append(OrderedDict([("kind", "move"), ("from", m.group(1)), ("to", m.group(2)),
                                      ("when", when(n, s))]))
            continue
        m = _COPY.match(s)
        if m:
            fixes.append(OrderedDict([("kind", "copy"), ("from", m.group(1)), ("to", m.group(2)),
                                      ("when", when(n, s))]))
            continue
        if any(rx.match(s) for rx in _KNOWN_LINES):
            continue
        raise _by_hand(where, n, "install line not understood", s)
    return fixes


def condition_holds(c: dict, facts: dict) -> bool:
    """One condition of a fix. facts: family, target_arch, kernel_config (dict),
    firmware_packages (list)."""
    if "family" in c:
        return facts["family"] == c["family"]
    if "target_arch" in c:
        same = facts["target_arch"] == c["target_arch"]
        return not same if c.get("not") else same
    if "kernel_config" in c:
        val = facts.get("kernel_config", {}).get(c["kernel_config"], "n")
        if "is_not" in c:
            return val != c["is_not"]
        return val == c.get("is", "y")
    if "firmware_package" in c:
        return c["firmware_package"] in facts.get("firmware_packages", [])
    raise ImportError_("fix condition not known: %r" % (c,))


def seg_match(path: str, pattern: str) -> bool:
    """The shell's match of PATH against PATTERN, one component at a time."""
    ps, gs = path.split("/"), pattern.split("/")
    if len(ps) != len(gs):
        return False
    for p, g in zip(ps, gs):
        if p.startswith(".") and not g.startswith("."):
            return False
        if not fnmatch.fnmatchcase(p, g):
            return False
    return True


def apply_fixes(files: "OrderedDict[str, Node]", fixes: list, facts: dict) -> list:
    """Apply, in order, the fixes whose conditions hold to the installed files (path ->
    Node). Returns the fixes applied. A move or copy that would fail or do something else in
    ROCKNIX's build (nothing to move, a destination that is not a folder) stops the import; a
    remove that matches nothing does not, as rm -f does not."""
    applied = []

    def need_folder(kind, to):
        if not any(p.startswith(to.rstrip("/") + "/") for p in files):
            raise ImportError_("fix %s: %s is not a folder of the installed files" % (kind, to))
    for fx in fixes:
        if not all(condition_holds(c, facts) for c in fx.get("when", [])):
            continue
        kind = fx["kind"]
        if kind == "remove":
            # rm -fr PATTERN: the matching files, and everything under a matching folder
            for p in list(files):
                parts = p.split("/")
                if any(seg_match("/".join(parts[:i]), fx["pattern"]) for i in range(1, len(parts) + 1)):
                    del files[p]
        elif kind == "link_to":
            for p in sorted(p for p in files if seg_match(p, fx["glob"])):
                name = p.rsplit("/", 1)[-1]
                stem = name.rsplit(".", 1)[0] if "." in name else name
                src = files[p]
                if stem in files:
                    raise ImportError_("fix link_to: %s is already installed" % stem)
                n = Node(stem, src.source, src.licence, link_to=fx["dir"] + "/" + name)
                n.made_from = OrderedDict([("fix", "link_to")])
                n.origin = ["fix link_to %s" % fx["glob"]] + src.origin
                n.driver, n.comment = src.driver, src.comment
                files[stem] = n
        elif kind == "move":
            pre = fx["from"].rstrip("/") + "/"
            moved = [p for p in files if p.startswith(pre)]
            if not moved:
                raise ImportError_("fix move: nothing is installed under %s" % fx["from"])
            need_folder(kind, fx["to"])
            for p in moved:
                node = files.pop(p)
                np_ = fx["to"].rstrip("/") + "/" + p[len(pre):]
                node.path = np_
                node.origin = node.origin + ["fix move %s/*" % fx["from"]]
                files[np_] = node
        elif kind == "copy":
            if fx["from"] not in files:
                raise ImportError_("fix copy: %s is not installed" % fx["from"])
            need_folder(kind, fx["to"])
            src = files[fx["from"]]
            np_ = fx["to"].rstrip("/") + "/" + fx["from"].rsplit("/", 1)[-1]
            n = Node(np_, src.source, src.licence, link_to=src.link_to)
            n.made_from = OrderedDict([("fix", "copy"), ("from", fx["from"])])
            n.origin = ["fix copy %s" % fx["from"]] + src.origin
            n.driver, n.comment = src.driver, src.comment
            files[np_] = n
        else:
            raise ImportError_("fix kind not known: %s" % kind)
        applied.append(fx)
    return applied


# --- extra-firmware --------------------------------------------------------------------------

def extra_firmware_dirs(lines: list, where: str, first: int = 1) -> "OrderedDict[str, str]":
    """FAMILY -> the folder its case branch copies (cp -a <dir>/* into the firmware dir).
    A branch is either spread over lines (label, cp, ;;) or on one line, as at tag 20261202:
    "RK3566") cp -a RK3566/* ${INSTALL}/$(get_full_firmware_dir) ;;
    A label that is a pattern (*, RK35*) and a second copy for a family stop the import.
    FIRST: the file's line number of lines[0]."""
    out: "OrderedDict[str, str]" = OrderedDict()
    labels: list = []
    for n, raw in enumerate(lines, first):
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        m = re.match(r'^((?:"?[A-Za-z0-9_]+"?\|)*"?[A-Za-z0-9_]+"?)\)\s*(.*)$', s)
        if m:
            labels = [lab.strip('"') for lab in m.group(1).split("|")]
            s = m.group(2).strip()
            if not s:
                continue
        one_line = s.endswith(";;") and s != ";;"
        if one_line:
            s = s[:-2].strip()
        m = re.match(r'^cp -a "?([A-Za-z0-9_.-]+)"?/\* \$\{INSTALL\}/\$\(get_full_firmware_dir\)/?$', s)
        if m:
            if not labels:
                raise _by_hand(where, n, "a copy outside a case branch", raw)
            for lab in labels:
                if lab in out:
                    raise _by_hand(where, n, "a second copy for %s" % lab, raw)
                out[lab] = m.group(1)
            if one_line:
                labels = []
            continue
        if one_line:
            raise _by_hand(where, n, "install line not understood", raw)
        if s == ";;":
            labels = []
            continue
        if (s in ("makeinstall_target() {", "}", "esac")
                or re.match(r'^case "?\$\{DEVICE\}"? in$', s)
                or re.match(r"^mkdir -p \$\{INSTALL\}/\$\(get_full_firmware_dir\)$", s)):
            continue
        raise _by_hand(where, n, "install line not understood", raw)
    return out


# --- purposes ----------------------------------------------------------------------------------

_TOP_PURPOSE = {
    "rtw88": "wifi", "rtw89": "wifi", "rtlwifi": "wifi", "brcm": "wifi", "cypress": "wifi",
    "ath6k": "wifi", "ath9k_htc": "wifi", "ath10k": "wifi", "ath11k": "wifi", "ath12k": "wifi",
    "mediatek": "wifi", "iwlwifi": "wifi", "ti-connectivity": "wifi", "mrvl": "wifi",
    "rtl_bt": "bluetooth", "qca": "bluetooth", "intel": "bluetooth",
    "arm": "gpu", "amdgpu": "gpu", "i915": "gpu", "radeon": "gpu",
    "meson": "video", "panels": "panel", "cirrus": "audio", "rtl_nic": "other",
    LICENCE_DIR: "licence",
}
_ROOT_PURPOSE = [("ath3k-*", "bluetooth"), ("regulatory.db*", "regdb"), ("aw88*", "audio"),
                 ("htc_*.fw", "wifi"), ("ar5523.bin", "wifi"), ("carl9170-*", "wifi"),
                 ("rt2870.bin", "wifi"), ("rt73.bin", "wifi"), ("vntwusb.fw", "wifi"),
                 ("mt76*.bin", "wifi"), ("rtl8*", "bluetooth")]


def purpose(path: str) -> str:
    """wifi, bluetooth, gpu, video, audio, dsp, modem, panel, regdb, licence or other: from
    the path's top folder (or the name, at the root); overridable in the catalog."""
    parts = path.split("/")
    if len(parts) == 1:
        for pat, what in _ROOT_PURPOSE:
            if fnmatch.fnmatchcase(path, pat):
                return what
        return "other"
    top = parts[0]
    if top == "qcom":
        name = parts[-1]
        if re.search(r"(adsp|cdsp|slpi)", name):
            return "dsp"
        if "modem" in name or "wlanmdsp" in name:
            return "modem"
        if re.search(r"(zap|sqe|gmu|a\d{3}_)", name):
            return "gpu"
        if "vpu" in path or "venus" in path:
            return "video"
        if "tplg" in name:
            return "audio"
        return "other"
    return _TOP_PURPOSE.get(top, "other")


# --- entries -------------------------------------------------------------------------------------

class Entry:
    def __init__(self, path: str, load: str, source: dict, origin: list):
        self.path = path
        self.load = load            # "file" or "builtin"
        self.source = source
        self.origin = list(origin)
        self.driver = None
        self.comment = None
        self.licence = None
        self.licence_note = None
        self.licence_files: list = []
        self.link_to = None
        self.replaces = None
        self.made_from = None
        self.note = None
        self.unexpanded = False
        self.purpose = purpose(path)

    def to_json(self) -> dict:
        d = OrderedDict()
        d["path"] = self.path
        d["purpose"] = self.purpose
        d["driver"] = self.driver or None
        d["comment"] = self.comment or None
        d["load"] = self.load
        d["scope"] = "device"
        d["source"] = self.source
        d["licence"] = self.licence
        if self.licence_note:
            d["licence_note"] = self.licence_note
        d["licence_files"] = self.licence_files
        d["origin"] = self.origin
        if self.link_to:
            d["link_to"] = self.link_to
        if self.replaces:
            d["replaces"] = self.replaces
        if self.made_from:
            d["made_from"] = self.made_from
        if self.note:
            d["note"] = self.note
        if self.unexpanded:
            d["unexpanded"] = True
        return d


def _entry_from_node(node: Node, load: str, origin: list) -> Entry:
    e = Entry(node.path, load, node.source, origin)
    e.link_to = node.link_to if node.link_to and node.link_to != node.path else None
    e.replaces = node.replaces
    e.made_from = node.made_from
    e.note = node.note
    kind = node.source["kind"]
    if kind == "linux-firmware":
        e.licence = node.licence
        e.licence_files = licence_files(node.licence)
        if not node.licence:
            e.licence_note = "linux-firmware's WHENCE gives no usable licence for it"
    elif kind == "rocknix":
        e.licence_note = ("ROCKNIX's kernel-firmware overlay; no licence stated (the package's "
                          "PKG_LICENSE is \"other\")")
    elif kind == "thimsy-release":
        e.licence = node.licence
        e.licence_files = licence_files(node.licence)
        if not node.licence:
            e.licence_note = "made from ROCKNIX's patch; no licence stated"
    return e


class Collected:
    def __init__(self):
        self.entries: list = []
        self.lists: list = []
        self.fixes: list = []
        self.packages: list = []
        self.not_installed: list = []
        self.report: list = []
        self.lf_tag = None
        self.lf_url = None
        self.lf_sha256 = None
        self.expanded = False
        self.commit = None
        # (kind, source path) -> (sha256, bytes) of each ROCKNIX file read: the overlay's and
        # extra-firmware's, which thimsy-firmware downloads one by one (BUILD-14)
        self.file_sums: "OrderedDict[tuple, tuple]" = OrderedDict()


def _sum(data: bytes) -> tuple:
    """(sha256, size) of a file's bytes, read as the importer reads every file (a checkout
    that turned every line end into CRLF gives the same sum)."""
    return hashlib.sha256(data).hexdigest(), len(data)


def _source(kind: str, **kw) -> "OrderedDict":
    d = OrderedDict([("kind", kind)])
    for k in ("tag", "package", "repo", "commit", "path"):
        if k in kw:
            d[k] = kw[k]
    return d


def collect(tree, family: str, arch: str, builtin: list, cfg80211, option_firmware: list,
            whence, extra_firmware_dir=None, kernel_config=None) -> Collected:
    """Every firmware entry of a family, in a stable order (built-in first, then files by
    path). builtin: [(package, source, dest, origin)]; option_firmware: [(package, origin)];
    whence: a Whence or None; extra_firmware_dir: a Path of ROCKNIX/extra-firmware or None."""
    out = Collected()
    out.commit = tree.commit
    facts = {"family": family, "target_arch": arch, "kernel_config": kernel_config or {},
             "firmware_packages": [p for p, _o in option_firmware]}
    kf = find_package(tree, KF_NAME)
    ctree = None
    installed: "OrderedDict[str, Node]" = OrderedDict()
    pattern_entries: list = []
    if kf is None:
        out.report.append("firmware: no kernel-firmware package in the tree: no firmware lists read")
    else:
        mk_rel = tree.rel(kf / "package.mk")
        mk_text = tree.read_text(kf / "package.mk")
        out.lf_tag = package_var(mk_text, "PKG_VERSION", mk_rel)
        out.lf_sha256 = package_var(mk_text, "PKG_SHA256", mk_rel)
        url = package_var(mk_text, "PKG_URL", mk_rel)
        if url and out.lf_tag:
            url = url.replace("${PKG_VERSION}", out.lf_tag).replace("$PKG_VERSION", out.lf_tag)
        out.lf_url = url if url and "$" not in url else None
        if whence is not None:
            overlay = []
            links = []
            od = kf / "extra-firmware"
            if od.is_dir():
                for path, p, link in star_files(od):
                    overlay.append((path, tree.rel(p)))
                    if link:
                        links.append(tree.rel(p))
                    else:
                        out.file_sums[("rocknix", tree.rel(p))] = _sum(tree.read_bytes(p))
            patched = []
            pwhence = Whence()
            check_patch_places(tree, family, arch, kf, mk_text, out.lf_tag)
            pd = kf / "patches"
            if pd.is_dir():
                for p in sorted(pd.glob("*.patch")):
                    ptext = tree.read_text(p)
                    for path, made in patch_files(ptext, tree.rel(p)):
                        patched.append((path, tree.rel(p), made))
                    pw = patch_whence(ptext, tree.rel(p))
                    for path, lic in pw.files.items():
                        pwhence.files.setdefault(path, lic)
                    pwhence.links.update(pw.links)
            ctree = build_tree(whence, out.lf_tag or "", overlay, patched, pwhence, links)
            out.not_installed = list(ctree.not_installed)
            for ni in ctree.not_installed:
                out.report.append("firmware: %s, %s by %s, has no WHENCE entry: copy-firmware.sh does "
                                  "not copy it, so it is not installed" % (ni["path"], ni["change"], ni["patch"]))
            out.expanded = True
        for path, exists in dat_lists(tree, family, arch, kf):
            rel = tree.rel(path)
            out.lists.append(OrderedDict([("path", rel), ("read", exists)]))
            if not exists:
                continue
            for comment, pat in parse_dat(tree.read_text(path)):
                origin = "%s: %s" % (rel, pat)
                driver = dat_driver(comment)
                if ctree is None:
                    e = Entry(pat, "file", _source("linux-firmware", tag=out.lf_tag, path=pat), [origin])
                    e.driver = driver
                    e.comment = comment or None
                    e.unexpanded = bool(_GLOB.search(pat))
                    e.licence_note = "not known: WHENCE was not given to the import"
                    pattern_entries.append(e)
                    continue
                matches = ctree.glob(pat)
                if not matches:
                    raise ImportError_("%s: Firmware pattern does not exist: %s" % (rel, pat))
                for m in matches:
                    for f in ctree.walk(m):
                        node = installed.get(f)
                        if node is None:
                            node = installed[f] = ctree.chosen(f).installed()
                        if origin not in node.origin:
                            node.origin.append(origin)
                        if comment and not node.comment:
                            node.comment = comment
                        if driver and not node.driver:
                            node.driver = driver
        # ROCKNIX's fixes, as data
        lm = LinuxMk(mk_text, mk_rel, require_case=False)
        blk = lm.function_block("makeinstall_target")
        if blk is None:
            raise ImportError_("%s: no makeinstall_target" % mk_rel)
        fixes = read_fixes(blk.lines, blk.name, blk.line)
        cleanup = find_file_path(tree, family, "scripts/cleanup.sh", KF_NAME, kf)
        if cleanup is not None:
            raise GuardStop("%s: ROCKNIX runs this script on the firmware; a script cannot be "
                            "modelled: port it to fixes by hand" % tree.rel(cleanup))
        if ctree is not None:
            out.fixes = apply_fixes(installed, fixes, facts)
        else:
            out.fixes = [f for f in fixes if all(condition_holds(c, facts) for c in f.get("when", []))]
            if out.fixes:
                out.report.append("firmware: %d fix(es) recorded, not applied (WHENCE not given)"
                                  % len(out.fixes))
    listed_paths = set(installed) | {dest for _pkg, _src, dest, _origin in builtin}
    files: list = []
    for node in installed.values():
        node = ctree.copied(node, listed_paths)
        e = _entry_from_node(node, "file", node.origin)
        e.driver = node.driver
        e.comment = node.comment
        files.append(e)
    files += pattern_entries
    # the licence texts the files name, each under LICENCES/
    for name in sorted(set(n for e in files for n in e.licence_files)):
        e = Entry("%s/%s" % (LICENCE_DIR, name), "file", _source("linux-firmware", tag=out.lf_tag, path=name),
                  ["licence text named by WHENCE"])
        e.purpose = "licence"
        e.licence_note = "the licence text itself"
        files.append(e)
    # extra-firmware and the other FIRMWARE= packages
    for pkg, origin in option_firmware:
        pdir = find_package(tree, pkg)
        if pdir is None:
            raise ImportError_("FIRMWARE names %s, which is not a package in the tree" % pkg)
        prel = tree.rel(pdir / "package.mk")
        ptext = tree.read_text(pdir / "package.mk")
        ver = package_var(ptext, "PKG_VERSION", prel) or ""
        lic = package_var(ptext, "PKG_LICENSE", prel)
        site = package_var(ptext, "PKG_SITE", prel)
        rec = OrderedDict([("name", pkg), ("version", ver), ("licence", lic), ("site", site),
                           ("origin", origin)])
        if pkg == EF_NAME:
            blk = LinuxMk(ptext, prel, require_case=False).function_block("makeinstall_target")
            if blk is None:
                raise ImportError_("%s: no makeinstall_target" % prel)
            sub = extra_firmware_dirs(blk.lines, blk.name, blk.line).get(family)
            if sub is None:
                rec["files"] = 0
                rec["note"] = "its install copies nothing for %s" % family
                out.packages.append(rec)
                continue
            listed = []
            if extra_firmware_dir is not None:
                base = extra_firmware_dir / sub
                listed = star_files(base) if base.is_dir() else []
                if not listed:
                    raise ImportError_("--extra-firmware %s has no files in %s, which %s copies for %s: is it "
                                       "at commit %s?" % (extra_firmware_dir, sub, EF_NAME, family, ver))
            how = "%s: cp -a %s/*" % (blk.name, sub)
            for path, real, link in listed:
                if link:
                    raise ImportError_("%s's %s/%s is a symbolic link: port it by hand" % (EF_NAME, sub, path))
                out.file_sums[("rocknix-extra-firmware", "%s/%s" % (sub, path))] = \
                    _sum(normalise_newlines(real.read_bytes()))
                e = Entry(path, "file", _source("rocknix-extra-firmware", commit=ver,
                                                path="%s/%s" % (sub, path)), [how])
                e.licence = lic
                e.licence_note = "ROCKNIX extra-firmware, no licence file"
                files.append(e)
            if listed:
                rec["files"] = len(listed)
            else:
                e = Entry("*", "file", _source("rocknix-extra-firmware", commit=ver, path="%s/*" % sub), [how])
                e.unexpanded = True
                e.licence = lic
                e.licence_note = "ROCKNIX extra-firmware, no licence file"
                e.note = "files not listed: pass --extra-firmware DIR (a checkout at the commit)"
                files.append(e)
                rec["files"] = "unexpanded"
        else:
            e = Entry("*", "file", _source("upstream", package=pkg, repo=site, commit=ver, path="*"), [origin])
            e.unexpanded = True
            e.licence = lic
            e.licence_note = "the package's PKG_LICENSE"
            e.note = ("files not listed: the package's install is not modelled; list them by hand "
                      "after reading %s" % prel)
            files.append(e)
            rec["files"] = "unexpanded"
        out.packages.append(rec)
    # built into the kernel
    built = []
    for pkg, src, dest, origin in builtin:
        if pkg == KF_NAME:
            if ctree is not None:
                if src not in ctree.nodes:
                    raise ImportError_("%s: %s is not a file of WHENCE or ROCKNIX's overlay" % (origin, src))
                e = _entry_from_node(ctree.copied(ctree.chosen(src), listed_paths), "builtin", [origin])
                e.path = dest
                e.purpose = purpose(dest)
            else:
                e = Entry(dest, "builtin", _source("linux-firmware", tag=out.lf_tag, path=src), [origin])
                e.licence_note = "not known: WHENCE was not given to the import"
        else:
            e = Entry(dest, "builtin", _source("upstream", package=pkg, repo=None, commit=None, path=src),
                      [origin])
            e.licence_note = "package %s: licence not read by the import" % pkg
        built.append(e)
    if cfg80211:
        for f in ("regulatory.db", "regulatory.db.p7s"):
            e = Entry(f, "builtin", _source("upstream", package="wireless-regdb", repo=None, commit=None,
                                            path=f), [cfg80211])
            e.licence = "ISC"
            e.licence_note = "wireless-regdb's LICENSE (ISC), the whole package"
            built.append(e)
    seen: "OrderedDict[tuple, Entry]" = OrderedDict()
    for e in built + files:
        key = (e.path, e.load, e.source.get("kind"), e.source.get("package"))
        if key in seen:
            if seen[key].source != e.source:
                raise ImportError_("%s comes from two places: %s and %s" % (
                    e.path, seen[key].source.get("path"), e.source.get("path")))
            for o in e.origin:
                if o not in seen[key].origin:
                    seen[key].origin.append(o)
            continue
        seen[key] = e
    out.entries = sorted(seen.values(), key=lambda e: (e.load != "builtin", e.path,
                                                       e.source.get("kind", "")))
    for e in out.entries:
        if e.unexpanded:
            out.report.append("firmware: unexpanded %s %s" % (e.source["kind"], e.source.get("path")))
    return out


def extra_firmware_value(entries: list) -> str:
    """CONFIG_EXTRA_FIRMWARE as ROCKNIX builds it: the family's built-in files sorted, then
    the regulatory database appended. Every built-in file, whatever its licence."""
    ship = [e for e in entries if e.load == "builtin"]
    main = sorted(e.path for e in ship if e.source.get("package") != "wireless-regdb")
    regdb = [e.path for e in ship if e.source.get("package") == "wireless-regdb"]
    return " ".join(main + sorted(regdb))


_CP = re.compile(
    r"^cp\s+(?:-[A-Za-z]+\s+)*\$\(get_build_dir\s+([A-Za-z0-9_.-]+)\)/(\S+)\s+"
    r"\$\{PKG_BUILD\}/external-firmware(/\S*)?\s*$")
_MKDIR = re.compile(r"^mkdir -p \$\{PKG_BUILD\}/external-firmware(/[^\s{}$\"']*)?$")
# The block's own statement of the list: every file under external-firmware, unfiltered.
_FW_LIST = re.compile(
    r"^(?:FW_LIST=\"\$\(find \$\{PKG_BUILD\}/external-firmware -type f \| sed 's\|\.\*external-firmware/\|\|' "
    r"\| sort \| xargs\)\""
    r"|\$\{PKG_BUILD\}/scripts/config --set-str CONFIG_EXTRA_FIRMWARE \"\$\{FW_LIST\}\""
    r"|\$\{PKG_BUILD\}/scripts/config --set-str CONFIG_EXTRA_FIRMWARE_DIR \"external-firmware\")$")


def parse_builtin_block(lines: list, block_name: str, first: int = 1) -> list:
    """[(package, source_path, dest_path)] from a family's CONFIG_EXTRA_FIRMWARE block.

    Every line must be one the translation knows; anything else stops the import so a
    human ports it (the block is hash-guarded as well). A copy goes into a folder one of the
    block's mkdir lines makes, since cp would take any other name as the file's new one.
    FIRST: the file's line number of lines[0]."""
    out = []
    folders = set()
    for n, raw in enumerate(lines[1:], first + 1):   # lines[0] is the elif/if header
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        m = _MKDIR.match(s)
        if m:
            parts = norm_path(m.group(1) or "").split("/")
            folders.update("/".join(parts[:i]) for i in range(len(parts) + 1))
            continue
        if _FW_LIST.match(s):
            continue
        m = _CP.match(s)
        if not m:
            raise _by_hand(block_name, n, "firmware line not understood", s)
        pkg, src, dest = m.group(1), m.group(2), norm_path(m.group(3) or "")
        if _GLOB.search(src) or _NOT_PLAIN_GLOB.search(src):
            raise _by_hand(block_name, n, "glob copy not supported", s)
        if dest not in folders:
            raise _by_hand(block_name, n, "a copy into a folder the block does not make", s)
        if pkg == KF_NAME:
            if not src.startswith(".copied-firmware/"):
                raise _by_hand(block_name, n, "unexpected kernel-firmware path", s)
            src = src[len(".copied-firmware/"):]
        base = src.rsplit("/", 1)[-1]
        out.append((pkg, src, dest + "/" + base if dest else base))
    return out


def guard_blocks(tree) -> list:
    """The package blocks whose behaviour this module reproduces, for guards.py:
    kernel-firmware's post_patch and makeinstall_target, extra-firmware's
    makeinstall_target. A missing one is recorded as absent."""
    from .linuxmk import Block
    out = []
    for name, funcs in ((KF_NAME, ("post_patch", "makeinstall_target")),
                        (EF_NAME, ("makeinstall_target",))):
        pdir = find_package(tree, name)
        for fn in funcs:
            blk = None
            rel = "packages/%s/package.mk" % name
            if pdir is not None:
                rel = tree.rel(pdir / "package.mk")
                blk = LinuxMk(tree.read_text(pdir / "package.mk"), rel,
                              require_case=False).function_block(fn)
            if blk is None:
                blk = Block("%s:%s()" % (rel, fn), rel, None, 0, "function")
            out.append(blk)
    return out


def document(family: str, tag: str, commit: str, arch: str, whence_given: bool, col: Collected) -> dict:
    d = OrderedDict()
    d["format"] = FORMAT
    d["family"] = family
    d["rocknix_tag"] = tag
    d["rocknix_commit"] = commit
    d["target_arch"] = arch
    d["licences"] = "recorded, never used to leave a file out (owner, 2026-11-29)"
    d["linux_firmware"] = OrderedDict([("tag", col.lf_tag), ("whence", "given" if whence_given else "not given"),
                                       ("expanded", col.expanded)])
    d["lists"] = col.lists
    d["fixes"] = col.fixes
    d["packages"] = col.packages
    d["patch_files_not_installed"] = col.not_installed
    # what package/thimsy-firmware downloads to install the entries (fwinstall.py, BUILD-14)
    d["downloads"] = fwinstall.downloads(col.lf_url, col.lf_sha256, col.commit, col.packages,
                                         col.entries, col.file_sums)
    d["entries"] = [e.to_json() for e in col.entries]
    return d
