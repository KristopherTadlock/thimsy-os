"""The Nano block of the patch, built from nano/ with pinned git plumbing (IMPLEMENTATION.md A.3)."""
from __future__ import annotations

import sys
from typing import List, Optional, Tuple

from .compose import Entries, dirty_nano, worktree_entries
from .config import Layout, NanoTreeError, Upstream
from .gitcache import ZERO, Cache, Fork
from .patchfile import Patch, first_difference, sha256
from .series import patch_at_rev


def diff_args(cfg: Upstream) -> List[str]:
    return ["diff-index", "--cached", "-p", "--binary", "--abbrev=%d" % cfg.abbrev, "--no-renames",
            "--no-textconv", "--no-ext-diff", "--no-color", "--diff-algorithm=myers",
            "--src-prefix=a/", "--dst-prefix=b/", "--ignore-submodules=none"]


def stage_tree(cfg: Upstream, cache: Cache, base_tree: Entries, nano: Entries) -> str:
    """A temporary index holding the base with nano/ applied (fork-only paths left as the base has
    them). Returns the index path; the caller cleans up through cache.cleanup()."""
    prefix = cfg.prefix
    index = cache.base_index(cfg.base, prefix)
    deleted = set(cfg.deleted)
    entries = []
    for rel, (mode, sha) in base_tree.items():
        if cfg.is_fork_only(rel):
            continue
        if rel in nano:
            continue
        if not cfg.is_asset(rel) or rel in deleted:
            entries.append(("0", ZERO, prefix + rel))
    for rel, (mode, sha) in nano.items():
        if cfg.is_fork_only(rel):
            continue
        entries.append((mode, sha, prefix + rel))
    cache.index_info(index, entries)
    return index


def diff_block(cfg: Upstream, cache: Cache, index: str) -> bytes:
    # git before 2.31 ignores --abbrev for the patch's `index` lines and uses core.abbrev, so set
    # both. Binary sections are deflated at core.compression (set to 1, git's default, which
    # matches the committed patch) by Cache.git.
    args = ["-c", "core.abbrev=%d" % cfg.abbrev] + diff_args(cfg) + [cfg.base, "--", cfg.prefix]
    return cache.git(*args, index=index)


def _same_header(a, b) -> bool:
    keys = ("index", "new file mode", "deleted file mode", "old mode", "new mode")
    return all(a.header.get(k) == b.header.get(k) for k in keys)


def keep_committed_binaries(generated: bytes, committed_blocks: List[bytes]) -> bytes:
    """Binary sections are zlib output, which differs between zlib builds and settings: where a
    binary section's header (its `index` line and modes) equals a committed one's, keep the
    committed bytes."""
    gen = Patch.parse(generated)
    old: dict = {}
    for block in committed_blocks:
        for s in Patch.parse(block).sections:
            if s.binary:
                old.setdefault(s.path, []).append(s)
    changed = False
    for i, s in enumerate(gen.sections):
        if not s.binary:
            continue
        for o in old.get(s.path, ()):
            if _same_header(o, s):
                if o.data != s.data:
                    gen.sections[i] = o
                    changed = True
                break
    return gen.to_bytes() if changed else generated


def files_with_markers(block: bytes) -> List[str]:
    """The files whose lines BLOCK adds hold git's conflict markers. A line of `=======` alone is
    ordinary text, so only the outer two count."""
    marks = (b"\n+<<<<<<< ", b"\n+>>>>>>> ")
    if not any(m in block for m in marks):
        return []
    return [s.path for s in Patch.parse(block).sections if any(m in s.data for m in marks)]


def build_block(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, committed_block: bytes,
                nano: Optional[Entries] = None, extra_blocks: Optional[List[bytes]] = None) -> bytes:
    if not cache.has_commit(cfg.base):
        raise NanoTreeError("the cache %s lacks the base commit %s: run nano_tree.py fetch "
                            "(or fetch --from-cache DIR)" % (cache.path, cfg.base))
    stray = fork_only_sections(cfg, [committed_block] + list(extra_blocks or []))
    if stray:
        raise NanoTreeError("the Nano block has sections for fork-only paths (upstream.json fork_only), "
                            "which nano/ never holds: %s" % ", ".join(stray[:5]))
    cache.alternates = [fork.objects_dir()]
    try:
        base_tree = cache.ls_tree("%s:%s" % (cfg.base, cfg.path))
        if nano is None:
            nano = worktree_entries(fork, cache, layout.root)
        index = stage_tree(cfg, cache, base_tree, nano)
        generated = diff_block(cfg, cache, index)
    finally:
        cache.cleanup()
    marked = files_with_markers(generated)
    if marked:
        raise NanoTreeError("conflict markers left in %s: settle the conflict and `git add` the file first"
                            % ", ".join("nano/" + p[len(cfg.prefix):] for p in marked[:5]))
    return keep_committed_binaries(generated, [committed_block] + list(extra_blocks or []))


def fork_only_sections(cfg: Upstream, blocks: List[bytes]) -> List[str]:
    """The fork-only paths (relative to Nano's folder) that any of BLOCKS has a section for."""
    out = set()
    for b in blocks:
        if not b:
            continue
        for s in Patch.parse(b).sections:
            if s.path.startswith(cfg.prefix) and cfg.is_fork_only(s.path[len(cfg.prefix):]):
                out.add(s.path[len(cfg.prefix):])
    return sorted(out)


def read_patch(layout: Layout) -> bytes:
    return layout.read_patch()


def _stderr(msg: str) -> None:
    print(msg, file=sys.stderr)


def warn_uncommitted(fork: Fork, cfg: Upstream, warn=_stderr, limit: int = 10) -> List[str]:
    """Warn (not fail) when the block built from the working tree includes nano/ files that are
    not committed: untracked, or with staged or unstaged changes. A commit of the regenerated
    patch without them leaves a patch that the committed nano/ does not produce, and a merge
    that git resolves without the driver (a trivial merge) carries that patch on unchecked
    (review open problem android-safety-4). Returns the paths."""
    dirty = dirty_nano(fork, cfg)
    if dirty:
        shown = ", ".join("nano/" + p for p in dirty[:limit])
        more = " and %d more" % (len(dirty) - limit) if len(dirty) > limit else ""
        warn("regen: warning: the block includes %d nano/ file(s) that are not committed "
             "(untracked or changed): %s%s. Commit them together with the regenerated patch "
             "and tools/nano-tree/block.sha256." % (len(dirty), shown, more))
    return dirty


def regen(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, check: bool = False,
          force: bool = False, log=print, warn=_stderr, framework_of: Optional[str] = None) -> int:
    """FRAMEWORK_OF: a revision whose patch's sections outside the Nano block replace the series', in
    path order: how a merge from nano-144 whose import-patch stopped on conflicts takes that side's
    framework changes (import-patch does it itself when it does not stop). In a running merge of two
    fork commits both sides' sections are merged (importer.framework_of_running_merge)."""
    from .importer import framework_of_running_merge
    extra: List[bytes] = []
    merged = None
    try:
        data = read_patch(layout)
        before, block, after = Patch.parse(data).split_block(cfg.prefix)
    except NanoTreeError as e:
        # A merge that stopped can leave a manifest and parts that do not belong together.
        head = patch_at_rev(fork, "HEAD") if force and not check and fork.rev_parse("MERGE_HEAD") else None
        if head is None:
            raise
        if framework_of is None:
            merged = framework_of_running_merge(layout, cfg, fork, None, warn)
            if merged is None:
                raise NanoTreeError("%s; `regen --force --framework-of HEAD` or `--framework-of MERGE_HEAD` "
                                    "writes the series anew with that side's framework sections" % e)
        data = head
        before, block, after = Patch.parse(data).split_block(cfg.prefix)
    else:
        if not check and framework_of is None:
            merged = framework_of_running_merge(layout, cfg, fork, data, warn)
    if merged is not None:
        before, after, extra = merged
    if framework_of is not None:
        incoming = patch_at_rev(fork, framework_of)
        if incoming is None:
            raise NanoTreeError("%s has no Thimsy patch" % framework_of)
        before, incoming_block, after = Patch.parse(incoming).in_path_order().split_block(cfg.prefix)
        extra.append(incoming_block)
    new_block = build_block(layout, cfg, fork, cache, block, extra_blocks=extra)
    new_data = before + new_block + after
    warn_uncommitted(fork, cfg, warn)
    recorded = layout.read_block_sha()
    if check:
        status = 0
        for problem in layout.patch_problems(cfg.prefix):
            log("regen --check: %s" % problem)
            status = 1
        diff = first_difference(data, new_data)
        if diff is not None:
            n, a, b = diff
            log("regen --check: the patch differs from what nano/ produces, first at line %d:" % n)
            log("  committed: %s" % a.decode("utf-8", "replace")[:200])
            log("  nano/:     %s" % b.decode("utf-8", "replace")[:200])
            status = 1
        if recorded != sha256(block):
            log("regen --check: tools/nano-tree/block.sha256 (%s) is not the committed block's hash "
                "(%s)" % (recorded, sha256(block)))
            status = 1
        if status == 0:
            log("regen --check: ok (%d bytes, block %s)" % (len(data), sha256(block)[:16]))
        return status
    if recorded is not None and recorded != sha256(block) and not force:
        raise NanoTreeError(
            "the patch's Nano block was changed outside regen (its hash is not block.sha256): a "
            "merge or an edit brought changes nano/ does not have. Import them first with "
            "`nano_tree.py import-patch` (see --help), or pass --force to overwrite them")
    if recorded is None and new_block != block and not force:
        raise NanoTreeError("no tools/nano-tree/block.sha256 and the block would change: pass --force")
    problems = layout.patch_problems(cfg.prefix)
    if new_data != data or problems:
        names = layout.write_patch(new_data, cfg.prefix)
        log("regen: wrote patches/thimsy/series and %d part(s) (%d bytes)"
            % (len(names), len(new_data)))
    else:
        log("regen: the patch is already up to date")
    layout.write_block_sha(sha256(new_block))
    return 0


def regen_bytes(layout: Layout, cfg: Upstream, fork: Fork, cache: Cache, patch_data: bytes,
                nano: Optional[Entries] = None, extra_blocks: Optional[List[bytes]] = None
                ) -> Tuple[bytes, bytes]:
    """PATCH_DATA with its Nano block regenerated from nano/; returns (new patch, new block)."""
    before, block, after = Patch.parse(patch_data).split_block(cfg.prefix)
    new_block = build_block(layout, cfg, fork, cache, block, nano, extra_blocks)
    return before + new_block + after, new_block
