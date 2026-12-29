"""Bringing changes into nano/: an applied AOSP folder (import-tree), nano-144's patch changes
(import-patch and the merge driver), and a new GammaOS base (import-base). IMPLEMENTATION.md A.5."""
from __future__ import annotations

import os
import shutil
import sys
import tempfile
import time
from typing import Dict, List, Optional, Tuple

from .compose import (MARKER, Entries, composed_entries, dirty_nano, files_problems,
                      refuse_unfinished, tracked_entries, worktree_entries, write_file)
from .config import PATCH_REL, Layout, NanoTreeError, Upstream, base_from_fetch_script
from .gitcache import ZERO, Cache, Fork, posix
from .patchfile import Patch, merge_outside, sha256
from .series import (SERIES_REL, manifest_text, parse_manifest, part_bodies, patch_at_rev,
                     split_patch)

Entry = Tuple[str, str]  # (mode, blob)


def _err(msg: str) -> None:
    print(msg, file=sys.stderr)


def is_binary(data: bytes) -> bool:
    return b"\0" in data[:8000]


# ---------------------------------------------------------------------------------------------
# Trees in the cache


def tree_with_block(cfg: Upstream, cache: Cache, base: str, block: bytes) -> Entries:
    """{path relative to Nano's folder: (mode, blob)} of BASE's Nano folder with BLOCK applied."""
    index = cache.base_index(base, cfg.prefix)
    try:
        if block:
            ok, err = cache.apply_cached(index, block)
            if not ok:
                raise NanoTreeError("the Nano block does not apply to base %s: %s" % (base[:12], err.strip()[:500]))
        return cache.index_tree(index, cfg.prefix)
    finally:
        cache.cleanup()


def base_of_commit(fork: Fork, rev: str) -> Optional[str]:
    """The GammaOS base a commit records: upstream.json where it has one, else fetch_nano.sh's BASE=."""
    data = fork.show(rev, "tools/nano-tree/upstream.json")
    if data:
        return Upstream.from_text(data.decode("utf-8")).base
    data = fork.show(rev, "tools/android-launcher/fetch_nano.sh")
    if data:
        return base_from_fetch_script(data.decode("utf-8", "replace"))
    return None


# ---------------------------------------------------------------------------------------------
# The three-way merge per path


class Plan:
    def __init__(self):
        self.write: Dict[str, Tuple[str, bytes]] = {}   # rel -> (mode, data)
        self.delete: List[str] = []
        self.conflicts: List[Tuple[str, str]] = []      # (rel, reason)
        # rel -> (mode, data) of the old, nano/'s and the incoming version (None: there is none) of
        # each file written with conflict markers in it
        self.unmerged: Dict[str, List[Optional[Tuple[str, bytes]]]] = {}


def merge_file(cache: Cache, ours: bytes, base: bytes, theirs: bytes, labels=("nano/", "old", "new")
               ) -> Tuple[bytes, int]:
    tmp = tempfile.mkdtemp(prefix="nano-merge-")
    try:
        paths = []
        for name, data in (("ours", ours), ("base", base), ("theirs", theirs)):
            p = os.path.join(tmp, name)
            with open(p, "wb") as f:
                f.write(data)
            paths.append(posix(p))
        code, out, err = cache.git_rc("merge-file", "-p", "-L", labels[0], "-L", labels[1], "-L", labels[2],
                                      *paths)
        if code < 0 or code > 127:
            raise NanoTreeError("git merge-file failed: %s" % err.decode("utf-8", "replace"))
        return out, code
    finally:
        shutil.rmtree(tmp, True)


def three_way(cache: Cache, O: Entries, T: Entries, M: Entries, labels=("nano/", "old", "new")) -> Plan:
    """Changes from O to T, merged into M, per path (A.5 step 3)."""
    plan = Plan()
    todo = []
    for rel in sorted(set(O) | set(T)):
        o, t, m = O.get(rel), T.get(rel), M.get(rel)
        if o == t or m == t:
            continue
        if t is not None and t[0] not in ("100644", "100755"):
            # write_file would make an ordinary file holding the link's target.
            plan.conflicts.append((rel, "a symbolic link on the incoming side; nano/ holds only files"))
            continue
        if m == o:
            if t is None:
                plan.delete.append(rel)
            else:
                todo.append((rel, "take", o, t, m))
            continue
        if m is not None and m[0] not in ("100644", "100755"):
            plan.conflicts.append((rel, "a symbolic link in nano/, a file on the incoming side"
                                   if t is not None else "deleted on the incoming side, a symbolic link in nano/"))
            continue
        if o is not None and t is not None and m is not None and o[1] == m[1] and o[0] != m[0]:
            todo.append((rel, "take-content", o, t, m))  # only our mode changed
            continue
        if o is not None and t is not None and m is not None and o[1] == t[1]:
            if o[0] == m[0]:  # only their mode changed, only our content
                todo.append((rel, "take-mode", o, t, m))
            continue
        if t is None:
            plan.conflicts.append((rel, "deleted on the incoming side, changed in nano/"))
            continue
        if m is None:
            plan.conflicts.append((rel, "changed on the incoming side, deleted in nano/"))
            continue
        todo.append((rel, "merge", o, t, m))
    shas = []
    for _rel, _kind, o, t, m in todo:
        shas += [e[1] for e in (o, t, m) if e is not None]
    blobs = cache.cat_blobs(shas)
    for rel, kind, o, t, m in todo:
        if kind == "take":
            plan.write[rel] = (t[0], blobs[t[1]])
            continue
        if kind == "take-content":
            plan.write[rel] = (m[0], blobs[t[1]])
            continue
        if kind == "take-mode":
            plan.write[rel] = (t[0], blobs[m[1]])
            continue
        od = blobs[o[1]] if o else b""
        td, md = blobs[t[1]], blobs[m[1]]
        mode = t[0] if (o is None or o[0] == m[0]) else m[0]
        if is_binary(od) or is_binary(td) or is_binary(md):
            plan.conflicts.append((rel, "binary file changed on both sides (nano/'s version kept)"))
            continue
        merged, nconf = merge_file(cache, md, od, td, labels)
        plan.write[rel] = (mode, merged)
        if nconf:
            plan.conflicts.append((rel, "%d conflicting hunk(s), markers left in the file" % nconf))
            plan.unmerged[rel] = [(o[0], od) if o else None, (mode, md), (t[0], td)]
    return plan


def apply_plan(layout: Layout, cfg: Upstream, plan: Plan, base_tree: Entries, nano: Entries,
               cache: Cache) -> Tuple[List[str], Dict[str, str]]:
    """Write PLAN into nano/ (the working tree only). Asset paths that end up equal to BASE_TREE's
    file are removed from nano/ instead (they are fetched), and asset deletions of base files go to
    upstream.json's "deleted". Returns (paths touched, {path: mode wanted})."""
    touched: List[str] = []
    modes: Dict[str, str] = {}
    deleted = set(cfg.deleted)
    # Deletions first: a file may have become a folder, or a folder a file.
    for rel in plan.delete:
        dest = os.path.join(layout.nano, *rel.split("/"))
        if os.path.lexists(dest):
            os.remove(dest)
            _prune_dirs(layout.nano, os.path.dirname(dest))
        touched.append(rel)
        if cfg.is_asset(rel) and rel in base_tree:
            deleted.add(rel)
    for rel, (mode, data) in sorted(plan.write.items()):
        dest = os.path.join(layout.nano, *rel.split("/"))
        if cfg.is_asset(rel):
            deleted.discard(rel)
            b = base_tree.get(rel)
            if b is not None and b[0] == mode and cache.hash_bytes(data) == b[1]:
                if os.path.exists(dest):
                    os.remove(dest)
                    touched.append(rel)
                continue
        write_file(dest, data, mode)
        touched.append(rel)
        modes[rel] = mode
    if deleted != set(cfg.deleted):
        cfg.deleted = sorted(deleted)
        cfg.save()
    return touched, modes


def _prune_dirs(top: str, d: str) -> None:
    top = os.path.abspath(top)
    d = os.path.abspath(d)
    while d.startswith(top) and d != top:
        try:
            os.rmdir(d)
        except OSError:
            return
        d = os.path.dirname(d)


def stage(fork: Fork, touched: List[str], modes: Dict[str, str], unmerged=None) -> None:
    """Stage TOUCHED (paths relative to nano/) and set the index modes MODES. The files of UNMERGED
    (Plan.unmerged) become unmerged entries instead, as git's own merge leaves them, so that
    nothing is committed until they are settled and added again."""
    unmerged = unmerged or {}
    touched = [r for r in touched if r not in unmerged]
    modes = {r: m for r, m in modes.items() if r not in unmerged}
    recs = []
    for rel, versions in sorted(unmerged.items()):
        recs.append("0 %s\tnano/%s" % (ZERO, rel))
        for number, version in enumerate(versions, 1):
            if version is not None:
                sha = fork.git("hash-object", "-w", "--no-filters", "--stdin", input=version[1])
                recs.append("%s %s %d\tnano/%s" % (version[0], sha.decode().strip(), number, rel))
    if recs:
        fork.git("update-index", "-z", "--index-info",
                 input=b"\0".join(r.encode("utf-8", "surrogateescape") for r in recs) + b"\0")
    if touched:
        paths = ["nano/" + r for r in sorted(set(touched))]
        fork.git("update-index", "--add", "--remove", "--replace", "-z", "--stdin",
                 input=b"\0".join(p.encode("utf-8", "surrogateescape") for p in paths) + b"\0")
    current = tracked_entries(fork)
    plus = [r for r, m in modes.items() if m == "100755" and current.get(r, ("",))[0] != "100755"]
    minus = [r for r, m in modes.items() if m == "100644" and current.get(r, ("",))[0] == "100755"]
    for flag, rels in (("--chmod=+x", plus), ("--chmod=-x", minus)):
        for i in range(0, len(rels), 100):
            fork.git("update-index", flag, "--", *["nano/" + r for r in rels[i:i + 100]])


def report_conflicts(plan: Plan) -> None:
    for rel, why in plan.conflicts:
        _err("CONFLICT nano/%s: %s" % (rel, why))


def check_files(layout: Layout, cfg: Upstream, fork: Fork, cache: Optional[Cache]) -> List[str]:
    """The A.2 set check (test_nano_files.py's) on the fork's index."""
    block = Patch.parse(layout.read_patch()).block_sections(cfg.prefix)
    base_tree = None
    if cache is not None and cache.has_commit(cfg.base):
        base_tree = cache.ls_tree("%s:%s" % (cfg.base, cfg.path))
    return files_problems(cfg, tracked_entries(fork), block, base_tree)


# ---------------------------------------------------------------------------------------------
# import-tree


def _work_in_the_way(layout: Layout, cfg: Upstream, fork: Fork, src: str, keep: set) -> List[str]:
    """The nano/ files whose content is only in the working tree (git has no copy) and which an
    import of SRC, taking the files KEEP from it, would overwrite or remove. SRC holds fork-only
    files too when compose wrote it."""
    lost = []
    tracked = tracked_entries(fork)
    for rel in _unstaged_nano(fork):
        path = os.path.join(layout.nano, *rel.split("/"))
        if not os.path.isfile(path):
            continue
        if rel in keep:
            with open(path, "rb") as f, open(os.path.join(src, *rel.split("/")), "rb") as g:
                if f.read() != g.read():
                    lost.append(rel)
        elif rel in tracked and not cfg.is_fork_only(rel):
            lost.append(rel)
    return lost


def import_tree(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, src: str, log=print) -> int:
    src = os.path.abspath(src)
    if not os.path.isfile(os.path.join(src, "Android.bp")):
        # Any other folder would be copied into nano/ whole, and nano/'s own files removed.
        raise NanoTreeError("%s is not an applied Nano folder (it has no Android.bp)" % src)
    refuse_unfinished(src)   # the files it lacks would be removed from nano/
    if not cache.has_commit(cfg.base):
        raise NanoTreeError("the cache lacks the base commit %s: run nano_tree.py fetch" % cfg.base)
    cache.alternates = [fork.objects_dir()]
    base_tree = cache.ls_tree("%s:%s" % (cfg.base, cfg.path))
    files: List[str] = []
    for dirpath, dirnames, filenames in os.walk(src):
        rel_dir = os.path.relpath(dirpath, src).replace(os.sep, "/")
        if rel_dir == ".":
            rel_dir = ""
            dirnames[:] = [d for d in dirnames if d not in (".git", "_siblings")]
        else:
            dirnames[:] = [d for d in dirnames if d != ".git"]
        for name in filenames:
            rel = (rel_dir + "/" + name) if rel_dir else name
            if rel == MARKER:
                continue
            files.append(rel)
    files.sort()
    present = set(files)
    tracked = tracked_entries(fork)
    # A tracked file that a rule matches is Nano's: left out, it would be removed below.
    ignored = {p[len("nano/"):] for p in fork.ignored(["nano/" + r for r in files])} - set(tracked)
    for r in sorted(ignored):
        log("import-tree: skipped (ignored): %s" % r)
    files = [r for r in files if r not in ignored]
    assets = [r for r in files if cfg.is_asset(r)]
    ids = dict(zip(assets, cache.hash_files([os.path.join(src, *r.split("/")) for r in assets])))
    keep = [r for r in files if not cfg.is_asset(r) or base_tree.get(r, ("", ""))[1] != ids[r]]
    lost = _work_in_the_way(layout, cfg, fork, src, set(keep))
    if lost:
        raise NanoTreeError("nano/ has unstaged changes or untracked files that the import would overwrite "
                            "or remove (%s%s); stage, commit or stash them, then import again"
                            % (", ".join(lost[:5]), ", ..." if len(lost) > 5 else ""))
    patch_modes = {}
    for s in Patch.parse(layout.read_patch()).block_sections(cfg.prefix):
        m = s.new_mode()
        if m:
            patch_modes[s.path[len(cfg.prefix):]] = m
    modes: Dict[str, str] = {}
    touched: List[str] = []
    for rel in keep:
        sp = os.path.join(src, *rel.split("/"))
        dp = os.path.join(layout.nano, *rel.split("/"))
        with open(sp, "rb") as f:
            data = f.read()
        old = None
        if os.path.isfile(dp):
            with open(dp, "rb") as f:
                old = f.read()
        touched.append(rel)
        if os.name == "posix":
            modes[rel] = "100755" if os.stat(sp).st_mode & 0o111 else "100644"
        elif rel in tracked:
            modes[rel] = tracked[rel][0]
        elif rel in patch_modes:
            modes[rel] = patch_modes[rel]
        elif rel in base_tree:
            modes[rel] = base_tree[rel][0]
        else:
            modes[rel] = "100644"
        if old != data or os.name == "posix":
            write_file(dp, data, modes[rel])
    keep_set = set(keep)
    for rel in sorted(tracked):
        if rel in keep_set or cfg.is_fork_only(rel):
            continue
        dp = os.path.join(layout.nano, *rel.split("/"))
        if os.path.lexists(dp):
            os.remove(dp)
            _prune_dirs(layout.nano, os.path.dirname(dp))
        touched.append(rel)
        log("import-tree: removed %s" % rel)
    deleted = sorted(r for r in base_tree if cfg.is_asset(r) and r not in present)
    if deleted != sorted(cfg.deleted):
        for rel in sorted(set(deleted) - set(cfg.deleted)):
            log("import-tree: the base's %s is deleted (upstream.json \"deleted\")" % rel)
        cfg.deleted = deleted
        cfg.save()
    stage(fork, touched, modes)
    log("import-tree: %d files from %s (%d assets that differ from the base)"
        % (len(keep), src, len([r for r in keep if cfg.is_asset(r)])))
    return 0


# ---------------------------------------------------------------------------------------------
# import-patch and the merge driver


def import_blocks(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, old_block: bytes,
                  new_block: bytes, stage_result: bool = True, log=print) -> Tuple[Plan, List[str]]:
    """Merge the change from OLD_BLOCK to NEW_BLOCK (both against cfg.base) into nano/."""
    cache.alternates = [fork.objects_dir()]
    base_tree = cache.ls_tree("%s:%s" % (cfg.base, cfg.path))
    O = tree_with_block(cfg, cache, cfg.base, old_block)
    T = tree_with_block(cfg, cache, cfg.base, new_block)
    nano = worktree_entries(fork, cache, layout.root)
    M = composed_entries(cfg, base_tree, nano)
    # nano/ never takes a fork-only path from a patch and regen never writes one, so a change the
    # incoming side made to one would vanish without a word: a conflict instead (android-safety-2).
    fork_only_changes = sorted(r for r in set(O) | set(T) if cfg.is_fork_only(r) and O.get(r) != T.get(r))
    for d in (O, T, M):
        for rel in [r for r in d if cfg.is_fork_only(r)]:
            del d[rel]
    plan = three_way(cache, O, T, M)
    for rel in fork_only_changes:
        plan.conflicts.append((rel, "the incoming patch %s this path, but it is fork-only (upstream.json "
                                    "fork_only): nano/ never imports it and regen never writes it, so "
                                    "the change would be lost. Carry it over by hand (outside nano/, or "
                                    "narrow fork_only)" % ("adds" if rel not in O else "deletes" if rel not in T
                                                           else "changes")))
    touched, modes = apply_plan(layout, cfg, plan, base_tree, nano, cache)
    if stage_result:
        stage(fork, touched, modes, plan.unmerged)
    log("import: %d file(s) written, %d deleted, %d conflict(s)"
        % (len(plan.write), len(plan.delete), len(plan.conflicts)))
    return plan, touched


def import_patch(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, ref: Optional[str],
                 old: Optional[str], log=print) -> int:
    from .regen import regen_bytes
    # The patch is regenerated from nano/ as it is on disk, so uncommitted nano/ files must not ride
    # along (android-safety-4, as the merge driver held it).
    _refuse_unsaved(fork, cfg)
    if ref:
        new_data = patch_at_rev(fork, ref)
        if new_data is None:
            raise NanoTreeError("%s has no Thimsy patch (patches/thimsy/series or %s)"
                                % (ref, PATCH_REL))
    else:
        # The working patch as the new side: the single file a merge from
        # nano-144 left in the tree (modify/delete against the series)
        # when there is one; else, during a merge whose incoming side holds
        # the single file, that side's patch (git's rename detection can pair
        # nano-144's 0001-thimsy.patch with a series part, merge its change
        # into that part through the driver, which keeps this side's, and
        # leave no single file); else the series itself.
        single = os.path.join(layout.patch_dir, os.path.basename(PATCH_REL))
        incoming = fork.rev_parse("MERGE_HEAD")
        if os.path.isfile(single):
            with open(single, "rb") as f:
                new_data = f.read()
        elif (incoming and fork.show(incoming, SERIES_REL) is None
              and fork.show(incoming, PATCH_REL) is not None):
            new_data = fork.show(incoming, PATCH_REL)
        else:
            new_data = layout.read_patch()
    if old is None:
        if not ref:
            raise NanoTreeError("import-patch without REF needs --old REV (the commit whose patch "
                                "nano/ last matched)")
        old = fork.git("merge-base", "HEAD", ref).decode().strip()
    old_data = patch_at_rev(fork, old)
    if old_data is None:
        raise NanoTreeError("%s has no Thimsy patch (patches/thimsy/series or %s)"
                            % (old, PATCH_REL))
    old_base = base_of_commit(fork, old)
    new_base = base_of_commit(fork, ref) if ref else cfg.base
    for name, b in (("the old side (%s)" % old[:12], old_base), ("the new side", new_base)):
        if b and b != cfg.base:
            raise NanoTreeError("%s is based on GammaOS %s, nano/ on %s: run `nano_tree.py import-base "
                                "%s` first" % (name, b[:12], cfg.base[:12], b))
    # In path order: nano-144's single file may have sections appended out of it (padmerge56).
    old_block = Patch.parse(old_data).in_path_order().split_block(cfg.prefix)[1]
    new_before, new_block, new_after = Patch.parse(new_data).in_path_order().split_block(cfg.prefix)
    if ref:
        # Importing a ref keeps this branch's framework sections (the fork
        # never edits them; they differ only by imports already taken).
        before, _block, after = Patch.parse(layout.read_patch()).split_block(cfg.prefix)
    else:
        # Finishing a merge takes the incoming side's framework sections.
        before, after = new_before, new_after
    if old_block != new_block:
        plan, _ = import_blocks(layout, cfg, fork, cache, old_block, new_block, log=log)
        if plan.conflicts:
            report_conflicts(plan)
            # A plain regen keeps the series' framework sections; the incoming side's need asking for.
            _err("import-patch: resolve the conflicts in nano/, `git add` them, then run "
                 "nano_tree.py regen --force%s" % ("" if ref else " --framework-of MERGE_HEAD"))
            return 1
    else:
        log("import-patch: the Nano block did not change between %s and %s"
            % (old[:12], ref or "the working patch"))
    # Regenerate from nano/ over the chosen framework sections and write
    # the series (removing a single file the merge left, if any). This runs
    # even when the block did not change, so an outside-only incoming
    # change and the series form itself still land.
    data, block = regen_bytes(layout, cfg, fork, cache, before + old_block + after,
                              extra_blocks=[new_block])
    layout.write_patch(data, cfg.prefix)
    layout.write_block_sha(sha256(block))
    problems = check_files(layout, cfg, fork, cache)
    for p in problems:
        _err("import-patch: %s" % p)
    return 1 if problems else 0


BLOCK_SHA_REL = "tools/nano-tree/block.sha256"
UPSTREAM_REL = "tools/nano-tree/upstream.json"


def _incoming_candidates(fork: Fork) -> List[str]:
    """Commits that may be the incoming side of the running merge, most likely first: the
    GITHEAD_<sha> variables `git merge` sets for its drivers, MERGE_HEAD and friends, then every
    local and remote branch."""
    revs: List[str] = []
    for key in sorted(os.environ):
        if key.upper().startswith("GITHEAD_") and len(key) == len("GITHEAD_") + 40:
            revs.append(key[len("GITHEAD_"):].lower())
    for special in ("MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "REBASE_HEAD", "FETCH_HEAD",
                    "AUTO_MERGE"):
        r = fork.rev_parse(special)
        if r:
            revs.append(r)
    out = fork.git("for-each-ref", "--format=%(objectname)", "refs/heads", "refs/remotes", check=False)
    revs += out.decode().split()
    seen = set()
    return [r for r in revs if not (r in seen or seen.add(r))]


def _merging_commit(fork: Fork) -> Optional[str]:
    """The commit being merged: the GITHEAD_<sha> variable git sets for its drivers, or MERGE_HEAD."""
    heads = [k[len("GITHEAD_"):].lower() for k in os.environ
             if k.upper().startswith("GITHEAD_") and len(k) == len("GITHEAD_") + 40]
    head = fork.rev_parse("HEAD")
    others = [h for h in heads if h != head]
    return others[0] if len(others) == 1 else fork.rev_parse("MERGE_HEAD")


def _blobs_at(fork: Fork, revs: List[str], path: str) -> List[Optional[str]]:
    """The blob id of PATH in each of REVS (None where it is missing)."""
    if not revs:
        return []
    query = "".join("%s:%s\n" % (r, path) for r in revs).encode()
    res = fork.git("cat-file", "--batch-check", input=query, check=False).decode().splitlines()
    result: List[Optional[str]] = []
    for line in res:
        parts = line.split()
        result.append(parts[0] if len(parts) >= 2 and parts[1] == "blob" else None)
    return result + [None] * (len(revs) - len(result))


def _commit_with_blob(fork: Fork, blob: str, path: str = PATCH_REL) -> Optional[str]:
    """A commit that may be the incoming side (see _incoming_candidates) whose PATH is BLOB."""
    revs = _incoming_candidates(fork)
    for rev, b in zip(revs, _blobs_at(fork, revs, path)):
        if b == blob:
            return rev
    return None


def _commit_for_patch_blob(fork: Fork, blob: str) -> Optional[str]:
    return _commit_with_blob(fork, blob, PATCH_REL)


def _hash(fork: Fork, data: bytes) -> str:
    return fork.git("hash-object", "--no-filters", "--stdin", input=data).decode().strip()


def _nano_entries_at(fork: Fork, rev: str) -> Entries:
    out = fork.git("ls-tree", "-r", "-z", rev, "--", "nano/")
    result: Entries = {}
    for rec in out.split(b"\0"):
        if not rec:
            continue
        meta, _, path = rec.partition(b"\t")
        mode, typ, sha = meta.decode().split()
        p = path.decode("utf-8", "surrogateescape")
        if typ == "blob" and p.startswith("nano/"):
            result[p[len("nano/"):]] = (mode, sha)
    return result


class ForkMerge(object):
    """A merge of two fork commits that both hold nano/ (a step branch into linux, say). The patch
    and block.sha256 are generated, so the merged ones are regenerated from the merge of the two
    nano/ trees, computed from git's objects rather than from the working tree (merge-ort runs
    the drivers before it writes the working tree, merge-recursive in path order)."""

    def __init__(self, ours: str, theirs: str, base: str):
        self.ours, self.theirs, self.base = ours, theirs, base


def identify_fork_merge(fork: Fork, path: str, o_data: bytes, a_data: bytes, b_data: bytes,
                        theirs: Optional[str] = None) -> Tuple[Optional[ForkMerge], str]:
    """The (ours, theirs, merge base) commits of the running merge, checked against the driver's
    three versions of PATH; (None, why) when they can't be told for certain."""
    ours = fork.rev_parse("HEAD")
    if not ours:
        return None, "no HEAD"
    if _blobs_at(fork, [ours], path)[0] != _hash(fork, a_data):
        return None, "this side's %s is not HEAD's (a rebase or cherry-pick?)" % path
    if theirs is None:
        theirs = _commit_with_blob(fork, _hash(fork, b_data), path)
    if not theirs:
        return None, "can't find the incoming commit"
    bases = fork.git("merge-base", "--all", ours, theirs, check=False, ok_codes=(0, 1)).decode().split()
    if len(bases) != 1:
        return None, "%d merge bases" % len(bases)
    if _blobs_at(fork, bases, path)[0] != _hash(fork, o_data):
        return None, "the merge base's %s is not the driver's ancestor version" % path
    return ForkMerge(ours, theirs, bases[0]), ""


def compute_fork_merge(layout: Layout, fork: Fork, cache: Cache, fm: ForkMerge, log=_err
                       ) -> Optional[Tuple[bytes, str]]:
    """(merged patch, its block's sha256), or None (with the reasons logged) when nano/ or the
    patch's framework sections do not merge cleanly. Kept in the git directory for a day, since
    git runs the patch's driver and block.sha256's separately, in either order."""
    key = sha256(("%s %s %s" % (fm.ours, fm.theirs, fm.base)).encode())[:32]
    store = os.path.join(fork.git_dir(), "nanotree-merge")
    pfile, sfile = os.path.join(store, key + ".patch"), os.path.join(store, key + ".sha256")
    if os.path.isfile(pfile) and os.path.isfile(sfile):
        with open(pfile, "rb") as f:
            data = f.read()
        with open(sfile, "r", encoding="ascii") as f:
            return data, f.read().strip()
    texts = [fork.show(r, UPSTREAM_REL) for r in (fm.base, fm.ours, fm.theirs)]
    if any(t is None for t in texts):
        log("nanopatch: a side of the merge has no %s" % UPSTREAM_REL)
        return None
    t_o, t_a, t_b = texts
    if t_a == t_b or t_b == t_o:
        cfg_text = t_a
    elif t_a == t_o:
        cfg_text = t_b
    else:
        log("nanopatch: both sides changed %s; merge it by hand" % UPSTREAM_REL)
        return None
    if len({Upstream.from_text(t.decode("utf-8")).base for t in texts}) != 1:
        log("nanopatch: the sides are on different GammaOS bases; run `nano_tree.py import-base` "
            "on one side first")
        return None
    cfg = Upstream.from_text(cfg_text.decode("utf-8"))
    if not cache.has_commit(cfg.base):
        log("nanopatch: the base cache is missing (run nano_tree.py fetch)")
        return None
    patches = [patch_at_rev(fork, r) for r in (fm.base, fm.ours, fm.theirs)]
    if any(p is None for p in patches):
        log("nanopatch: a side of the merge has no Thimsy patch")
        return None
    parts = [Patch.parse(p).split_block(cfg.prefix) for p in patches]
    cache.alternates = [fork.objects_dir()]
    outside, clash = merge_outside(*[(p[0], p[2]) for p in parts], cfg.prefix)
    if outside is None:
        log("nanopatch: both sides changed the same framework sections of the patch (outside the "
            "Nano block): %s" % ", ".join(clash[:5]))
        return None
    before, after = outside
    # Fork-only files are not in the patch: git merges them, and may stop at one, by itself.
    O, M, T = ({rel: e for rel, e in _nano_entries_at(fork, r).items() if not cfg.is_fork_only(rel)}
               for r in (fm.base, fm.ours, fm.theirs))
    plan = three_way(cache, O, T, M, labels=("ours", "base", "theirs"))
    if plan.conflicts:
        for rel, why in plan.conflicts:
            log("nanopatch: nano/%s does not merge cleanly: %s" % (rel, why))
        return None
    merged = dict(M)
    for rel in plan.delete:
        merged.pop(rel, None)
    for rel, (mode, data) in plan.write.items():
        merged[rel] = (mode, cache.hash_bytes(data))
    from .regen import regen_bytes
    new_data, new_block = regen_bytes(layout, cfg, fork, cache, before + parts[1][1] + after,
                                      nano=merged, extra_blocks=[parts[2][1], parts[0][1]])
    digest = sha256(new_block)
    try:
        os.makedirs(store, exist_ok=True)
        _prune_store(store)
        with open(pfile + ".tmp", "wb") as f:
            f.write(new_data)
        with open(sfile, "w", encoding="ascii", newline="\n") as f:
            f.write(digest + "\n")
        os.replace(pfile + ".tmp", pfile)
    except OSError:
        pass
    return new_data, digest


def framework_of_running_merge(layout: Layout, cfg: Upstream, fork: Fork, on_disk: Optional[bytes],
                               warn=_err) -> Optional[Tuple[bytes, bytes, List[bytes]]]:
    """What regen puts around the Nano block while a merge runs: (before, after, blocks whose binary
    sections may be kept), or None for what the patch on disk has. ON_DISK is that patch, None when
    its parts do not make one.

    A merge of two fork commits that stops (a conflict in nano/, or part boundaries that moved)
    leaves the series as this side's, or as a mixture of both sides' parts, so the other side's
    framework sections would be missing from what regen writes. They are merged here from the
    commits instead. A patch edited by hand is kept, with a warning; so is this side's in a merge
    of nano-144, which import-patch or --framework-of finishes."""
    theirs = fork.rev_parse("MERGE_HEAD")
    if not theirs:
        return None
    ours_data, theirs_data = patch_at_rev(fork, "HEAD"), patch_at_rev(fork, theirs)
    if ours_data is None or theirs_data is None:
        return None
    ob, ours_block, oa = Patch.parse(ours_data).split_block(cfg.prefix)
    tb, theirs_block, ta = Patch.parse(theirs_data).in_path_order().split_block(cfg.prefix)
    disk = None
    if on_disk is not None:
        d = Patch.parse(on_disk).split_block(cfg.prefix)
        disk = (d[0], d[2])
    theirs_cfg = fork.show(theirs, UPSTREAM_REL)
    if theirs_cfg is None:
        if disk == (ob, oa) and disk != (tb, ta):
            warn("regen: warning: the patch keeps this side's framework sections (outside the Nano "
                 "block); MERGE_HEAD's differ. `regen --force --framework-of MERGE_HEAD` takes them.")
        return None
    bases = fork.git("merge-base", "--all", "HEAD", theirs, check=False, ok_codes=(0, 1)).decode().split()
    base_data = patch_at_rev(fork, bases[0]) if len(bases) == 1 else None
    if (ob, oa) == (tb, ta):
        merged, why = (ob, oa), ""
    elif base_data is None:
        merged, why = None, "%d merge bases" % len(bases)
    elif base_of_commit(fork, "HEAD") != Upstream.from_text(theirs_cfg.decode("utf-8")).base:
        merged, why = None, "the sides are on different GammaOS bases"
    else:
        bb, _block, ba = Patch.parse(base_data).split_block(cfg.prefix)
        merged, clash = merge_outside((bb, ba), (ob, oa), (tb, ta), cfg.prefix)
        why = "both sides changed %s" % ", ".join(clash[:5])
    if disk is not None and disk == merged:
        return None
    if merged is None:
        if disk is not None and disk != (ob, oa):
            return None  # one side was chosen, or they were merged by hand
        raise NanoTreeError("the two sides of this merge have different framework sections (outside the "
                            "Nano block), and they can't be merged here (%s). Merge them by hand in "
                            "patches/thimsy, or take one side's with `regen --force --framework-of HEAD` "
                            "or `--framework-of MERGE_HEAD`" % why)
    known = set()
    for data in (ours_data, theirs_data, merged[0] + ours_block + merged[1]):
        known.update(body for _name, body in split_patch(data, cfg.prefix))
    if any(body not in known and any(not s.path.startswith(cfg.prefix) for s in Patch.parse(body).sections)
           for body in part_bodies(layout.patch_dir)):
        warn("regen: warning: the framework sections (outside the Nano block) were edited by hand and are "
             "not the merge of HEAD's and MERGE_HEAD's; they are kept as they are")
        return None
    warn("regen: the framework sections (outside the Nano block) are HEAD's and MERGE_HEAD's merged; "
         "--framework-of takes one side's")
    return merged[0], merged[1], [ours_block, theirs_block]


_dirty_nano = dirty_nano


def _unstaged_nano(fork: Fork) -> List[str]:
    """nano/ paths whose working-tree state is not what a merge commit would
    hold: unstaged changes and untracked files (staged changes are fine --
    they are in the commit the regenerated patch joins)."""
    out = fork.git("status", "--porcelain=v1", "-z", "--no-renames",
                   "--untracked-files=all", "--", "nano/")
    dirty = []
    for rec in out.split(b"\0"):
        if len(rec) < 4:
            continue
        x, y = chr(rec[0]), chr(rec[1])
        path = rec[3:].decode("utf-8", "surrogateescape")
        if not path.startswith("nano/"):
            continue
        if (x, y) == ("?", "?") or y not in " !":
            dirty.append(path[len("nano/"):])
    return sorted(dirty)


def _refuse_unsaved(fork: Fork, cfg: Upstream) -> None:
    """Stop when nano/ holds work that git has no copy of (fork-only files, which no import writes,
    aside). An import that then fails halfway is undone with git and run again."""
    dirty = [r for r in _unstaged_nano(fork) if not cfg.is_fork_only(r)]
    if dirty:
        raise NanoTreeError("nano/ has unstaged changes or untracked files (%s%s); stage, stash or remove "
                            "them, then import again" % (", ".join(dirty[:5]), ", ..." if len(dirty) > 5 else ""))


def _prune_store(store: str, age: float = 86400.0) -> None:
    now = time.time()
    for n in os.listdir(store):
        p = os.path.join(store, n)
        try:
            if now - os.path.getmtime(p) > age:
                os.remove(p)
        except OSError:
            pass


def _series_merge_is_exact(fork: Fork, fm: ForkMerge, merged: bytes, prefix: str) -> bool:
    """Whether git's per-file merge of the series (this driver writing the
    canonical part wherever both sides changed one, git taking the changed
    side elsewhere) concatenates to MERGED, the regenerated logical patch.
    When it does not -- part boundaries moved, parts were added or renamed --
    the driver exits 1 and `regen --force` normalises the series after the
    merge, so a wrong concatenation is never committed silently."""
    canonical = split_patch(merged, prefix)
    names = [n for n, _ in canonical]
    for rev in (fm.base, fm.ours, fm.theirs):
        manifest = fork.show(rev, SERIES_REL)
        if manifest is None or parse_manifest(manifest) != names:
            return False
    predicted = []
    for name, body in canonical:
        rel = "patches/thimsy/" + name
        o = fork.show(fm.base, rel)
        a = fork.show(fm.ours, rel)
        b = fork.show(fm.theirs, rel)
        if None in (o, a, b):
            return False
        if a == b or b == o:
            predicted.append(a)
        elif a == o:
            predicted.append(b)
        else:
            predicted.append(body)  # both changed: this driver writes it
    return b"".join(predicted) == merged


def merge_patch(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, o_path: str, a_path: str,
                b_path: str, name: str, log=None) -> int:
    """The `nanopatch` merge driver: %O %A %B %P, for the series manifest, a
    series part, or the old single patch file. Writes the result to A_PATH.
    Exit 0 when the merge is complete, 1 when the user has to finish it
    (nano/ changed, a conflict, or the series needs `regen --force` to
    normalise its part boundaries)."""
    log = log or _err
    with open(o_path, "rb") as f:
        o_data = f.read()
    with open(a_path, "rb") as f:
        a_data = f.read()
    with open(b_path, "rb") as f:
        b_data = f.read()
    # The commit git names, whatever it has under NAME: git may have paired this part with one of
    # another name (the numbers moved), and another branch can hold the same bytes under this one.
    theirs = _merging_commit(fork) or _commit_with_blob(fork, _hash(fork, b_data), name)
    if theirs and fork.show(theirs, UPSTREAM_REL) is not None:
        # Both sides are the fork: git merges nano/ itself, and the patch is regenerated from the
        # merge of the two nano/ trees. The driver runs per series file; each
        # run writes that file's canonical form of the merged logical patch.
        fm, why = identify_fork_merge(fork, name, o_data, a_data, b_data, theirs)
        result = compute_fork_merge(layout, fork, cache, fm, log) if fm else None
        if result is None:
            if not fm:
                log("nanopatch: can't regenerate the patch for this merge (%s)." % why)
            log("nanopatch: %s was left as this side's. Once nano/ and %s are merged, and before the "
                "merge is committed, run `nano_tree.py regen --force` and `git add -A patches/thimsy %s`."
                % (name, UPSTREAM_REL, BLOCK_SHA_REL))
            return 1
        merged = result[0]
        if name == SERIES_REL:
            out = manifest_text([n for n, _ in split_patch(merged, cfg.prefix)], merged)
        elif name == PATCH_REL:
            out = merged
        else:
            part = dict(split_patch(merged, cfg.prefix)).get(os.path.basename(name))
            if part is None:
                log("nanopatch: %s is not a part of the merged series. Before the merge is "
                    "committed, run `nano_tree.py regen --force` and "
                    "`git add -A patches/thimsy %s`." % (name, BLOCK_SHA_REL))
                return 1
            out = part
        with open(a_path, "wb") as f:
            f.write(out)
        if b"merge-block" not in fork.git("config", "--get", "merge.nanoblock.driver", check=False,
                                          ok_codes=(0, 1)):
            log("nanopatch: the nanoblock driver is not installed (nano_tree.py install-driver), so "
                "%s may conflict; its merged value is %s" % (BLOCK_SHA_REL, result[1]))
        if name == PATCH_REL or _series_merge_is_exact(fork, fm, merged, cfg.prefix):
            return 0
        log("nanopatch: the merged series' part boundaries moved. Before the merge is committed, "
            "run `nano_tree.py regen --force` and `git add -A patches/thimsy %s`."
            % BLOCK_SHA_REL)
        return 1
    if name != PATCH_REL:
        # The incoming side is not the fork (nano-144, whose patch is the
        # single file): git leaves that file in the tree as a modify/delete
        # conflict, or, when its rename detection pairs the file with a
        # series part, runs this driver on that part; either way
        # import-patch (which then reads MERGE_HEAD's patch) is the way in.
        # A series file here means the sides disagree about the patch's
        # form; keep this side's.
        log("nanopatch: %s was left as this side's. To take the incoming patch, resolve "
            "the merge, then run `nano_tree.py import-patch --old <the previous merge "
            "base>` and `git add -A nano patches/thimsy tools/nano-tree`." % name)
        return 1
    if not cache.has_commit(cfg.base):
        log("nanopatch: the base cache is missing (run nano_tree.py fetch); the patch was left "
            "as nano/'s side")
        return 1
    # The block is regenerated from nano/ as it is on disk, so uncommitted or untracked files there
    # would go into the merge commit's patch (android-safety-4).
    dirty = _dirty_nano(fork, cfg)
    if dirty:
        log("nanopatch: nano/ has uncommitted changes or untracked files (%s%s); the patch was left as "
            "this side's. Commit, stash or remove them, abort the merge and merge again."
            % (", ".join(dirty[:5]), ", ..." if len(dirty) > 5 else ""))
        return 1
    o_before, o_block, o_after = Patch.parse(o_data).split_block(cfg.prefix)
    a_before, a_block, a_after = Patch.parse(a_data).split_block(cfg.prefix)
    b_before, b_block, b_after = Patch.parse(b_data).split_block(cfg.prefix)
    if (a_before, a_after) != (o_before, o_after):
        log("nanopatch: warning: this branch edited the patch outside the Nano block; the incoming "
            "side's framework sections are taken")
    if sha256(a_block) != (layout.read_block_sha() or sha256(a_block)):
        log("nanopatch: warning: this branch's Nano block does not match block.sha256")
    try:
        plan, touched = import_blocks(layout, cfg, fork, cache, o_block, b_block, stage_result=False,
                                      log=log)
    except NanoTreeError as e:
        log("nanopatch: %s. If the incoming side moved the GammaOS base, abort the merge and run "
            "`nano_tree.py import-base` first." % e)
        return 1
    from .regen import regen_bytes
    try:
        new_data, new_block = regen_bytes(layout, cfg, fork, cache, b_before + a_block + b_after,
                                          extra_blocks=[b_block])
    except NanoTreeError as e:
        report_conflicts(plan)
        log("nanopatch: %s; the patch was left as this side's." % e)
        return 1
    with open(a_path, "wb") as f:
        f.write(new_data)
    layout.write_block_sha(sha256(new_block))
    if plan.conflicts:
        report_conflicts(plan)
    if plan.conflicts or touched:
        log("nanopatch: nano/ was updated from the incoming patch (%d file(s)). Review it, then: "
            "`git add nano tools/nano-tree %s`, set any executable bit listed below with "
            "`git update-index --chmod=+x`, run `nano_tree.py regen --check`, and commit."
            % (len(touched), name))
        for rel, (mode, _d) in sorted(plan.write.items()):
            if mode == "100755":
                log("  executable: nano/%s" % rel)
        return 1
    return 0


def merge_block(layout: Layout, fork: Fork, cache: Cache, o_path: str, a_path: str, b_path: str,
                name: str, log=None) -> int:
    """The `nanoblock` merge driver for block.sha256 (%O %A %B %P). In a merge of two fork commits
    it writes the hash of the Nano block regenerated from the merged nano/ (what merge_patch
    writes into the patch). Otherwise, or when that merge is not clean, it keeps this side's value
    and exits 1."""
    log = log or _err
    with open(o_path, "rb") as f:
        o_data = f.read()
    with open(a_path, "rb") as f:
        a_data = f.read()
    with open(b_path, "rb") as f:
        b_data = f.read()
    if a_data == b_data:
        return 0
    fm, why = identify_fork_merge(fork, BLOCK_SHA_REL, o_data, a_data, b_data)
    result = compute_fork_merge(layout, fork, cache, fm, log) if fm else None
    if result is None:
        if not fm:
            log("nanoblock: can't compute the merged block's hash (%s)." % why)
        log("nanoblock: %s was left as this side's; once nano/ is merged, run `nano_tree.py regen "
            "--force` and `git add %s`." % (name, name))
        return 1
    with open(a_path, "w", encoding="ascii", newline="\n") as f:
        f.write(result[1] + "\n")
    return 0


# ---------------------------------------------------------------------------------------------
# import-base


def import_base(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, new: str, log=print) -> int:
    from .regen import regen
    if not cache.has_commit(new):
        raise NanoTreeError("the cache lacks %s: run `nano_tree.py fetch --base %s` first" % (new, new))
    new = cache.git("rev-parse", "--verify", new).decode().strip()  # upstream.json holds the full id
    cache.alternates = [fork.objects_dir()]
    old_tree = cache.ls_tree("%s:%s" % (cfg.base, cfg.path))
    new_tree = cache.ls_tree("%s:%s" % (new, cfg.path))
    missing = cache.missing_objects(sorted({e[1] for e in new_tree.values()}))
    if missing:
        raise NanoTreeError("%d blob(s) of %s's Nano folder are missing from the cache: run "
                            "`nano_tree.py fetch --base %s`" % (len(missing), new[:12], new))
    _refuse_unsaved(fork, cfg)
    nano = worktree_entries(fork, cache, layout.root)
    M = composed_entries(cfg, old_tree, nano)
    O = {r: e for r, e in old_tree.items() if not cfg.is_fork_only(r)}
    T = {r: e for r, e in new_tree.items() if not cfg.is_fork_only(r)}
    M = {r: e for r, e in M.items() if not cfg.is_fork_only(r)}
    plan = three_way(cache, O, T, M, labels=("nano/", "old base", "new base"))
    touched, modes = apply_plan(layout, cfg, plan, new_tree, nano, cache)
    # Overlay asset files that the new base now carries unchanged are no longer needed in nano/.
    for rel, ent in sorted(nano.items()):
        if cfg.is_asset(rel) and rel not in plan.write and new_tree.get(rel) == ent:
            os.remove(os.path.join(layout.nano, *rel.split("/")))
            touched.append(rel)
    stage(fork, touched, modes, plan.unmerged)
    # Only now: run again after a failure above, the merge must still start from the old base.
    old_base, cfg.base = cfg.base, new
    cfg.save()
    log("import-base: %s -> %s: %d written, %d deleted, %d conflict(s)"
        % (old_base[:12], new[:12], len(plan.write), len(plan.delete), len(plan.conflicts)))
    if plan.conflicts:
        report_conflicts(plan)
        _err("import-base: resolve the conflicts, `git add` them, then run nano_tree.py regen --force")
        return 1
    log("import-base: the patch's sections outside the Nano block still target the old base")
    return regen(layout, cfg, fork, cache, force=True, log=log)
