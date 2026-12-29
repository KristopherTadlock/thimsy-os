"""nano/ as git sees it (index plus working tree), the composed applied folder, and the A.2 file set."""
from __future__ import annotations

import json
import os
import shutil
import stat
import sys
from typing import Dict, List, Optional, Tuple

from .config import Layout, NanoTreeError, Upstream
from .gitcache import Cache, Fork
from .patchfile import Patch, Section

Entries = Dict[str, Tuple[str, str]]  # path relative to nano/ -> (mode, blob id)
MARKER = ".nano-compose.json"
# In the folder from before its first file goes or comes until all are there: a compose that was stopped (Ctrl+C, a
# full disk) left it, so the next one may take the folder up again, and what reads the folder refuses it.
# nano/test/host/Makefile and nano/cmake/unit_data.cmake look for it by this name.
UNFINISHED = ".nano-compose-unfinished"


def _decode(b: bytes) -> str:
    return b.decode("utf-8", "surrogateescape")


def tracked_entries(fork: Fork, nano_dir: str = "nano") -> Entries:
    """{path relative to nano/: (mode, blob)} of the fork's index (stage 0, else stage 2)."""
    out = fork.git("ls-files", "-s", "-z", "--", nano_dir + "/")
    result: Entries = {}
    prefix = nano_dir + "/"
    for rec in out.split(b"\0"):
        if not rec:
            continue
        meta, _, path = rec.partition(b"\t")
        mode, sha, stage = meta.decode().split()
        p = _decode(path)
        if not p.startswith(prefix):
            continue
        rel = p[len(prefix):]
        if stage == "0" or (stage == "2" and rel not in result):
            result[rel] = (mode, sha)
    return result


def worktree_entries(fork: Fork, cache: Cache, root: str, nano_dir: str = "nano") -> Entries:
    """nano/ as it is in the working tree: the index's entries with their modes, files changed
    since staging re-hashed (into the cache's object store), intent-to-add entries (`git add -N`)
    hashed from the file on disk, deleted files left out, untracked
    files that are not ignored added with mode 100644. Modes always come from the index, never
    from the filesystem (Windows checkouts lose executable bits)."""
    entries = tracked_entries(fork, nano_dir)
    out = fork.git("status", "--porcelain=v1", "-z", "--no-renames", "--untracked-files=all",
                   "--", nano_dir + "/")
    prefix = nano_dir + "/"
    dirty: List[str] = []
    for rec in out.split(b"\0"):
        if len(rec) < 4:
            continue
        xy, path = rec[:2].decode(), _decode(rec[3:])
        if not path.startswith(prefix):
            continue
        rel = path[len(prefix):]
        x, y = xy[0], xy[1]
        if xy == "??":
            dirty.append(rel)
            entries.setdefault(rel, ("100644", ""))
        elif (y == "D" and x != "U") or (x == "D" and y == " "):
            entries.pop(rel, None)
        elif y in "MTUA" or x == "U":
            # " A" is an intent-to-add entry (`git add -N`): the index holds the empty blob, so
            # the file on disk is what counts. So it is for "UD", a file the other side of a merge
            # deleted and this side changed: git leaves it on disk until the conflict is settled.
            if os.path.isfile(os.path.join(root, nano_dir, *rel.split("/"))):
                dirty.append(rel)
                entries.setdefault(rel, ("100644", ""))
            else:
                entries.pop(rel, None)
    if dirty:
        ids = cache.hash_files([os.path.join(root, nano_dir, *r.split("/")) for r in dirty])
        for rel, sha in zip(dirty, ids):
            entries[rel] = (entries[rel][0], sha)
    return entries


def dirty_nano(fork: Fork, cfg: Upstream) -> List[str]:
    """nano/'s paths (relative to it) with uncommitted changes, staged, unstaged or untracked;
    fork-only paths, which never reach the patch, are left out."""
    out = fork.git("status", "--porcelain=v1", "-z", "--no-renames", "--untracked-files=all", "--", "nano/")
    dirty = []
    for rec in out.split(b"\0"):
        if len(rec) < 4:
            continue
        path = rec[3:].decode("utf-8", "surrogateescape")
        if path.startswith("nano/") and not cfg.is_fork_only(path[len("nano/"):]):
            dirty.append(path[len("nano/"):])
    return sorted(dirty)


def composed_entries(cfg: Upstream, base_tree: Entries, nano: Entries) -> Entries:
    """The applied folder: base files under the asset globs (unless deleted), overlaid by nano/."""
    result: Entries = {}
    deleted = set(cfg.deleted)
    for rel, ent in base_tree.items():
        if cfg.is_asset(rel) and rel not in deleted:
            result[rel] = ent
    result.update(nano)
    return result


def write_file(path: str, data: bytes, mode: str) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.islink(path):
        os.remove(path)  # else the file it points at would be written
    with open(path, "wb") as f:
        f.write(data)
    if os.name == "posix":
        st = os.stat(path).st_mode
        if mode == "100755":
            os.chmod(path, st | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        else:
            os.chmod(path, st & ~(stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH))


def prepare_out(out: str) -> None:
    """Empty OUT for a new composition and mark it UNFINISHED; refuse a non-empty directory not made by compose."""
    if os.path.isdir(out) and os.listdir(out):
        if not any(os.path.isfile(os.path.join(out, m)) for m in (MARKER, UNFINISHED)):
            raise NanoTreeError("%s exists and was not written by compose; remove it first" % out)
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, UNFINISHED), "wb"):
        pass
    for name in os.listdir(out):
        path = os.path.join(out, name)
        if os.path.isdir(path) and not os.path.islink(path):
            shutil.rmtree(path)
        elif name != UNFINISHED:
            os.remove(path)


def refuse_unfinished(folder: str) -> None:
    if os.path.lexists(os.path.join(folder, UNFINISHED)):
        raise NanoTreeError("%s is only half written: its compose was stopped; run nano_tree.py compose %s again"
                            % (folder, folder))


def compose(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, out: str,
            with_siblings: bool = True, log=None) -> Entries:
    log = log or (lambda msg: print(msg, file=sys.stderr))
    if not cache.has_commit(cfg.base):
        raise NanoTreeError("the cache %s lacks the base commit %s: run nano_tree.py fetch"
                            % (cache.path, cfg.base))
    base_tree = cache.ls_tree("%s:%s" % (cfg.base, cfg.path))
    nano = worktree_entries(fork, cache, layout.root)
    want = composed_entries(cfg, base_tree, nano)
    prepare_out(out)
    from_base = {rel: ent for rel, ent in want.items() if rel not in nano}
    blobs = cache.cat_blobs([sha for _m, sha in from_base.values()])
    for rel, (mode, sha) in sorted(from_base.items()):
        write_file(os.path.join(out, *rel.split("/")), blobs[sha], mode)
    for rel, (mode, _sha) in sorted(nano.items()):
        with open(os.path.join(layout.nano, *rel.split("/")), "rb") as f:
            write_file(os.path.join(out, *rel.split("/")), f.read(), mode)
    missing: List[str] = []
    if with_siblings and cfg.siblings:
        missing = export_siblings(layout, cfg, cache, os.path.join(out, "_siblings"))
        for m in missing:
            log("compose: sibling %s is not in the cache (run nano_tree.py fetch to get it)" % m)
    with open(os.path.join(out, MARKER), "w", encoding="utf-8", newline="\n") as f:
        json.dump({"base": cfg.base, "files": len(want), "siblings_missing": missing}, f, indent=2)
        f.write("\n")
    os.remove(os.path.join(out, UNFINISHED))
    return want


def patched_file(cfg: Upstream, cache: Cache, path: str, sec: Optional[Section]
                 ) -> Optional[Tuple[str, bytes]]:
    """(mode, contents) of PATH, a path in the AOSP tree, as the base plus its section of the patch (SEC,
    None without one) leave it; None when the patch deletes it. NanoTreeError when it can't be made: the
    base file is not in the cache, or the section does not apply to it. The section's index line is not
    looked at: only the hunks count."""
    code, out_ls, _ = cache.git_rc("ls-tree", "-z", cfg.base, "--", path)
    index = cache.temp_index()
    try:
        if code == 0 and out_ls.strip(b"\0"):
            mode, _typ, sha = out_ls.strip(b"\0").partition(b"\t")[0].decode().split()
            if not cache.has_object(sha):
                raise NanoTreeError("%s of the base is not in the cache" % path)
            cache.index_info(index, [(mode, sha, path)])
        elif sec is None or not sec.added:
            raise NanoTreeError("neither the base nor the patch has %s" % path)
        if sec is not None:
            ok, err = cache.apply_cached(index, sec.data)
            if not ok:
                raise NanoTreeError("the patch does not apply to %s: %s" % (path, err.strip()))
        ent = cache.index_tree(index, "")
        if path not in ent:
            return None
        mode, sha = ent[path]
        return mode, cache.cat_blobs([sha])[sha]
    finally:
        cache.cleanup()


def export_siblings(layout: Layout, cfg: Upstream, cache: Cache, out: str) -> List[str]:
    """Write each sibling file (a path in the AOSP tree outside Nano's folder) as the base plus the
    patch's section leave it, under OUT/<path>. Returns the siblings that could not be made."""
    patch = Patch.parse(layout.read_patch())
    sections = {s.path: s for s in patch.sections}
    missing = []
    for path in cfg.siblings:
        try:
            made = patched_file(cfg, cache, path, sections.get(path))
        except NanoTreeError:
            missing.append(path)
            continue
        if made is not None:   # None: the patch deletes it
            write_file(os.path.join(out, *path.split("/")), made[1], made[0])
    return missing


def expected_tracked(cfg: Upstream, block_sections, base_tree: Optional[Entries]) -> Tuple[set, set]:
    """The A.2 rule as two sets of paths relative to nano/: (required, allowed). REQUIRED is every
    path the Nano block adds or modifies, plus (when BASE_TREE is known) every base file outside
    the asset globs that the block does not delete. ALLOWED adds fork-only paths, which are checked
    by pattern instead."""
    prefix = cfg.prefix
    required = set()
    deleted = set()
    for s in block_sections:
        rel = s.path[len(prefix):]
        if s.deleted:
            deleted.add(rel)
        else:
            required.add(rel)
    if base_tree is not None:
        for rel in base_tree:
            if not cfg.is_asset(rel) and rel not in deleted:
                required.add(rel)
    return required, deleted


def files_problems(cfg: Upstream, tracked: Entries, block_sections, base_tree: Optional[Entries]
                   ) -> List[str]:
    """Differences between nano/'s tracked files and the A.2 rule, as messages (empty: none)."""
    required, deleted = expected_tracked(cfg, block_sections, base_tree)
    problems = []
    for rel in sorted(required - set(tracked)):
        problems.append("missing from nano/: %s" % rel)
    prefix = cfg.prefix
    in_block = {s.path[len(prefix):] for s in block_sections}
    for rel in sorted(set(tracked) - required):
        if cfg.is_fork_only(rel):
            continue
        if rel in deleted:
            problems.append("in nano/ but deleted by the patch: %s" % rel)
        elif base_tree is not None and cfg.is_asset(rel) and rel not in in_block:
            problems.append("asset in nano/ without a patch section (it equals the base): %s" % rel)
        elif base_tree is None:
            continue
        elif rel not in in_block:
            problems.append("in nano/ but neither in the base nor in the patch: %s" % rel)
    return problems
