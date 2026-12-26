"""A patch series made to apply with zero fuzz on the pinned source tarball (BUILD-12).

Buildroot applies every patch with `patch -F0 -g0 -p1 -t -N` (2026.08.2's
support/scripts/apply-patches.sh): no fuzz, no git lookups, no questions, never a patch
that looks reversed. ROCKNIX's scripts/unpack runs patch with its default fuzz of 2, so a
ROCKNIX patch whose context drifted still applies there and stops Buildroot's patch step.

refresh_series() applies the series in order to the files it touches, taken from the
pinned tarball. A patch that applies at -F0 is kept byte for byte. A patch that does not is
applied file section by file section: a section that applies at -F0 is kept, a section
that needs fuzz is applied with patch's default fuzz and its hunks are written again from
the file before and after (a unified diff, three lines of context). The patch's header,
each section's own lines (diff --git, index, ---, +++) and the trailer are kept. The
rewritten patch is then applied at -F0 to the files as they were before it and must give
the same files, or the refresh stops.

check_series() is the same apply at -F0 without rewriting: linux/tools/kernel_patches.py
runs it on a target's whole series, ROCKNIX's and Thimsy's patches in Buildroot's order.

Whether a patch applies is decided by applying it, never by --dry-run: a dry run reads each
section against the files as they were before the patch, so with two sections for one file
(a patch file of several mails) it passes what then fails, and fails what applies.

Standard library only, plus GNU patch on PATH (Git for Windows has one).
"""

from __future__ import annotations

import difflib
import hashlib
import os
import re
import shutil
import subprocess
import tarfile
import tempfile
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Tuple

from .rocknix import ImportError_

# The Buildroot (linux/build.sh's BR_VERSION) whose support/scripts/apply-patches.sh the
# options below (its line 119) and _refused() follow: read that script again for another one.
BUILDROOT = "2026.08.2"
APPLY_F0 = ["-F0", "-g0", "-p1", "-t", "-N", "--no-backup-if-mismatch"]
# patch's default fuzz, as ROCKNIX's scripts/unpack applies its series.
APPLY_FUZZ = ["-F2", "-g0", "-p1", "-t", "-N", "--no-backup-if-mismatch"]

_HUNK = re.compile(rb"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")
_GIT_ONLY = (b"GIT binary patch", b"rename from ", b"rename to ", b"copy from ", b"copy to ")


def _lines(data: bytes) -> List[bytes]:
    """Lines with their "\\n"; the last one without it when the data does not end in one."""
    if not data:
        return []
    out = [l + b"\n" for l in data.split(b"\n")]
    if data.endswith(b"\n"):
        out.pop()
    else:
        out[-1] = out[-1][:-1]
    return out


def _strip1(path: bytes) -> Optional[str]:
    p = path.split(b"\t", 1)[0].strip()
    if p == b"/dev/null":
        return None
    parts = p.decode("utf-8", "surrogateescape").split("/", 1)
    if len(parts) != 2:
        return None
    # The name becomes a path in the scratch tree. git puts an unusual name in quotes, with
    # escapes; no file of the kernel or U-Boot needs them.
    if re.search(r'["\\:]', p.decode("utf-8", "replace")) or {"", ".", ".."} & set(parts[1].split("/")):
        raise ImportError_("file name %r in a patch is not a plain path" % p.decode("utf-8", "replace"))
    return parts[1]


class Section:
    """One file's part of a patch: its own lines up to the first hunk, the hunks, and any
    text after the last hunk (the trailer, for the last section)."""

    def __init__(self):
        self.preamble: List[bytes] = []
        self.hunks: List[List[bytes]] = []
        self.tail: List[bytes] = []

    def _path(self, prefix: bytes) -> Optional[str]:
        for l in self.preamble:
            if l.startswith(prefix):
                return _strip1(l[len(prefix):])
        return None

    @property
    def old(self) -> Optional[str]:
        return self._path(b"--- ")

    @property
    def new(self) -> Optional[str]:
        return self._path(b"+++ ")

    @property
    def path(self) -> Optional[str]:
        """The file the section writes (-p1): the new name, else the old one (a deletion)."""
        return self.new or self.old

    def body(self) -> bytes:
        """The section as a patch of its own (without the tail)."""
        return b"".join(self.preamble) + b"".join(b"".join(h) for h in self.hunks)

    def data(self) -> bytes:
        return self.body() + b"".join(self.tail)


def _starts_section(lines: List[bytes], i: int) -> bool:
    l = lines[i]
    if l.startswith(b"diff "):
        return True
    return l.startswith(b"--- ") and i + 1 < len(lines) and lines[i + 1].startswith(b"+++ ")


def split(data: bytes) -> Tuple[bytes, List[Section]]:
    """(header, sections). The header is everything before the first file section; the
    concatenation of header and every section's data() is the patch again, byte for byte."""
    lines = _lines(data)
    i = 0
    while i < len(lines) and not _starts_section(lines, i):
        i += 1
    header = b"".join(lines[:i])
    sections: List[Section] = []
    while i < len(lines):
        s = Section()
        sections.append(s)
        s.preamble.append(lines[i])
        seen_minus = lines[i].startswith(b"--- ")
        i += 1
        # The section's own lines, up to its first hunk.
        while i < len(lines) and not lines[i].startswith(b"@@ "):
            if lines[i].startswith(b"diff ") or (seen_minus and _starts_section(lines, i)):
                break
            if lines[i].startswith(b"--- "):
                seen_minus = True
            s.preamble.append(lines[i])
            i += 1
        # Its hunks, counted by their headers.
        while i < len(lines) and lines[i].startswith(b"@@ "):
            m = _HUNK.match(lines[i])
            if not m:
                raise ImportError_("unreadable hunk header: %r" % lines[i][:80])
            old_n = int(m.group(2)) if m.group(2) is not None else 1
            new_n = int(m.group(4)) if m.group(4) is not None else 1
            hunk = [lines[i]]
            i += 1
            while (old_n > 0 or new_n > 0) and i < len(lines):
                l = lines[i]
                c = l[:1]
                # A context line whose leading space a mailer ate starts with a tab or is
                # empty; GNU patch reads both as context (ROCKNIX's 0019 has one).
                if c in (b" ", b"\t", b"\n", b"\r"):
                    old_n -= 1
                    new_n -= 1
                elif c == b"-":
                    old_n -= 1
                elif c == b"+":
                    new_n -= 1
                elif c != b"\\":
                    raise ImportError_("hunk ends early at %r" % l[:80])
                hunk.append(l)
                i += 1
            if old_n > 0 or new_n > 0:
                raise ImportError_("the patch ends inside a hunk")
            if i < len(lines) and lines[i].startswith(b"\\"):
                hunk.append(lines[i])
                i += 1
            s.hunks.append(hunk)
        # Text after the hunks, up to the next section (a format-patch signature).
        while i < len(lines) and not _starts_section(lines, i):
            s.tail.append(lines[i])
            i += 1
    return header, sections


def touched_paths(data: bytes) -> List[str]:
    """Every -p1 path a patch reads or writes."""
    out = []
    for s in split(data)[1]:
        for p in (s.old, s.new):
            if p and p not in out:
                out.append(p)
    return out


def _series_paths(datas: Iterable[Tuple[str, bytes]]) -> List[str]:
    """Every path the (name, data) patches read or write, each once."""
    paths: Dict[str, None] = {}
    for name, d in datas:
        try:
            paths.update(dict.fromkeys(touched_paths(d)))
        except ImportError_ as e:
            raise ImportError_("%s: %s" % (name, e))
    return list(paths)


def _range(start: int, stop: int) -> bytes:
    length = stop - start
    beginning = start + 1
    if length == 1:
        return b"%d" % beginning
    if not length:
        beginning -= 1
    return b"%d,%d" % (beginning, length)


def unified_hunks(before: bytes, after: bytes, context: int = 3) -> List[List[bytes]]:
    """The hunks of a unified diff from BEFORE to AFTER (no --- / +++ lines), with
    "\\ No newline at end of file" where a last line has none."""
    a, b = _lines(before), _lines(after)
    sm = difflib.SequenceMatcher(None, a, b, autojunk=False)
    hunks = []
    for group in sm.get_grouped_opcodes(context):
        i1, i2, j1, j2 = group[0][1], group[-1][2], group[0][3], group[-1][4]
        h = [b"@@ -" + _range(i1, i2) + b" +" + _range(j1, j2) + b" @@\n"]
        for tag, x1, x2, y1, y2 in group:
            if tag == "equal":
                h += [b" " + l for l in a[x1:x2]]
                continue
            if tag in ("replace", "delete"):
                h += [b"-" + l for l in a[x1:x2]]
            if tag in ("replace", "insert"):
                h += [b"+" + l for l in b[y1:y2]]
        hunks.append([l if l.endswith(b"\n") else l + b"\n\\ No newline at end of file\n" for l in h])
    return hunks


class Patcher:
    """GNU patch on a scratch tree."""

    def __init__(self, tree: Path, cmd: str = "patch"):
        self.tree = tree
        found = shutil.which(cmd)
        if found is None:
            raise ImportError_("GNU patch (%s) is not on PATH" % cmd)
        self.cmd = found

    def apply(self, data: bytes, flags: List[str]) -> Tuple[bool, str]:
        r = subprocess.run([self.cmd] + flags, input=data, cwd=str(self.tree), stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT)
        return r.returncode == 0, r.stdout.decode("utf-8", "replace")

    def apply_f0(self, data: bytes) -> Tuple[bool, str]:
        """Apply DATA as Buildroot does; when it fails, its files are as they were before."""
        before = self.snapshot(touched_paths(data))
        ok, out = self.apply(data, APPLY_F0)
        if not ok:
            self.restore(before)
        return ok, out

    def snapshot(self, paths: Iterable[str]) -> Dict[str, Optional[bytes]]:
        return {p: self.read(p) for p in paths}

    def restore(self, files: Dict[str, Optional[bytes]]):
        for p, data in files.items():
            self.write(p, data)

    def read(self, rel: str) -> Optional[bytes]:
        p = self.tree / rel
        return p.read_bytes() if p.is_file() else None

    def write(self, rel: str, data: Optional[bytes]):
        p = self.tree / rel
        if data is None:
            if p.exists():
                p.unlink()
            return
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with open(str(path), "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def extract(tarball: Path, paths: Iterable[str], dest: Path) -> List[str]:
    """Write the regular files <top>/<path> of TARBALL into DEST/<path>, the first path
    component taken off as Buildroot's extract step does (U-Boot's tarball's is
    u-boot-v2026.10); returns the paths found. A path the tarball does not have is a
    file a patch creates."""
    want = set(paths)
    found = []
    with tarfile.open(str(tarball), "r|*") as tf:
        for m in tf:
            parts = m.name.split("/", 1)
            if len(parts) != 2:
                continue
            rel = parts[1]
            if rel not in want:
                continue
            if not m.isfile():
                raise ImportError_("%s is not a regular file in %s" % (m.name, tarball.name))
            f = tf.extractfile(m)
            out = dest / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(f.read() if f is not None else b"")
            found.append(rel)
    return found


def _refresh_one(px: Patcher, data: bytes) -> Tuple[bytes, List[str]]:
    """Apply DATA (it did not apply at -F0) section by section; return the rewritten patch
    and the -p1 paths whose sections were rewritten."""
    header, sections = split(data)
    if any(l.startswith(_GIT_ONLY) for s in sections for l in s.preamble):
        raise ImportError_("a git binary, rename or copy patch cannot be refreshed")
    rewritten = []
    for s in sections:
        body = s.body()
        ok, out = px.apply_f0(body)
        if ok:
            continue
        if not s.hunks:
            raise ImportError_("a section without hunks does not apply: %s" % out.strip())
        path = s.path
        if path is None or s.old is None:
            raise ImportError_("a section that creates or deletes a file needs fuzz")
        before = px.read(path)
        ok, out = px.apply(body, APPLY_FUZZ)
        if not ok:
            raise ImportError_("%s does not apply even with fuzz:\n%s" % (path, out.strip()))
        after = px.read(path)
        s.hunks = unified_hunks(before or b"", after or b"")
        if path not in rewritten:
            rewritten.append(path)
    return header + b"".join(s.data() for s in sections), rewritten


def refresh_series(datas: List[Tuple[str, bytes]], tarball: Path, patch_cmd: str = "patch") -> List[Tuple[bytes, List[str]]]:
    """For each (name, data) in order: (data to write, rewritten paths). A patch that
    applies at -F0 comes back unchanged with no paths."""
    paths = _series_paths(datas)
    with tempfile.TemporaryDirectory(prefix="thimsy-refresh-") as tmp:
        tree = Path(tmp) / "tree"
        tree.mkdir()
        extract(tarball, paths, tree)
        px = Patcher(tree, patch_cmd)
        out = []
        for name, d in datas:
            ok, _ = px.apply_f0(d)
            if ok:
                out.append((d, []))
                continue
            touched = touched_paths(d)
            before = px.snapshot(touched)
            try:
                new, rewritten = _refresh_one(px, d)
            except ImportError_ as e:
                raise ImportError_("%s: %s" % (name, e))
            after = px.snapshot(touched)
            # The rewritten patch on the files as they were must give the same files.
            px.restore(before)
            ok, msg = px.apply(new, APPLY_F0)
            if not ok or px.snapshot(touched) != after:
                raise ImportError_("%s: the refreshed patch does not give the fuzzed result%s"
                                   % (name, (":\n" + msg.strip()) if not ok else ""))
            out.append((new, rewritten))
        return out


def _refused(name: str, data: bytes, applied: List[str]) -> Optional[str]:
    """Why Buildroot's apply-patches.sh stops at the patch NAME before it runs patch, or
    None. APPLIED: the names of the patches before it, from every folder. Written from memory
    of the script (2026-12-26); test_refresh.py compares it when THIMSY_BUILDROOT is set."""
    if name in applied:
        return "Buildroot refuses a second patch of the same file name"
    if re.search(rb"^rename from", data, re.M) and re.search(rb"^rename to", data, re.M):
        return "Buildroot refuses a patch that renames a file"
    return None


def check_series(patch_files: List[Path], tarball: Path, patch_cmd: str = "patch",
                 say=print) -> int:
    """Apply PATCH_FILES in order at -F0 -g0 -p1 -t -N to the files of TARBALL.
    Returns the number of patches that failed (0: Buildroot's patch step would pass).
    A failed patch is applied with fuzz, as far as it goes, so the ones after it are
    still checked against a tree close to the real one."""
    datas = [(p, p.read_bytes()) for p in patch_files]
    paths = _series_paths((p.as_posix(), d) for p, d in datas)
    failed = 0
    names: List[str] = []
    with tempfile.TemporaryDirectory(prefix="thimsy-patchcheck-") as tmp:
        tree = Path(tmp) / "tree"
        tree.mkdir()
        extract(tarball, paths, tree)
        px = Patcher(tree, patch_cmd)
        for p, d in datas:
            refused = _refused(p.name, d, names)
            names.append(p.name)
            ok, out = px.apply_f0(d)
            if ok and not refused:
                say("ok      %s" % p.as_posix())
                continue
            failed += 1
            say("FAILED  %s" % p.as_posix())
            for line in (refused or out).strip().splitlines():
                say("        " + line)
            if not ok:
                px.apply(d, APPLY_FUZZ)
    return failed


def series_dirs_patches(entries: List[Path]) -> List[Path]:
    """Buildroot's order for BR2_LINUX_KERNEL_PATCH / BR2_TARGET_UBOOT_PATCH entries: a
    directory gives its *.patch files in C-locale order (apply-patches.sh's `ls -d *.patch`
    under Buildroot's LC_ALL=C), a file gives itself."""
    out = []
    for e in entries:
        if e.is_dir():
            out += sorted((q for q in e.iterdir() if q.name.endswith(".patch")
                           and not q.name.startswith(".") and q.is_file()),
                          key=lambda q: q.name.encode("utf-8"))
        elif e.is_file():
            out.append(e)
        else:
            raise FileNotFoundError(str(e))
    return out


def environ_patch_cmd() -> str:
    return os.environ.get("THIMSY_PATCH", "patch")
