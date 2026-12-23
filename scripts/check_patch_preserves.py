#!/usr/bin/env python3
"""Checks that the working tree's patch (and mods/) still carries what another branch added since the
two branches parted: the guard against a regenerated Thimsy patch (patches/thimsy/) dropping a
commit that landed on nano-144 meanwhile (the regenerated sections are `git diff` of real files, so
a file whose section was rebuilt from an older copy silently loses newer changes).

    check_patch_preserves.py [--ref nano-144] [--base MERGE-BASE] [--quiet]

REF is the branch to preserve (default nano-144); BASE the commit the work parted at (default
`git merge-base REF HEAD`; give an older one to check commits REF already merged). For every file the
patch changes in REF since BASE, each line REF's section ADDS that BASE's did not (a multiset difference
of the added lines) must be among the added lines of the working patch's section of that file; the same
for every other file REF changed under mods/ and tools/ (a line must be in the working copy). Lines REF
removed must not come back in a section. Exit 0 when nothing is lost (also when REF has no commit past
BASE), 1 with a list otherwise.
"""
import argparse
import collections
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PATCH = "patches/thimsy/"      # the series' parts, or nano-144's one file: either form is read whole
# Plain files other branches change: compared line by line against the working copy.
TREES = ("mods/", "tools/", "tests/fixtures/", "scripts/")


def series():
    """tools/nano-tree/nanotree/series.py, which reads the patch in either form."""
    tool_dir = os.path.join(ROOT, "tools", "nano-tree")
    if tool_dir not in sys.path:
        sys.path.insert(0, tool_dir)
    from nanotree import series as module
    return module


class Revision:
    """What patch_at_rev needs of a repository."""

    @staticmethod
    def show(rev, path):
        return show(rev, path)


def patch_at(rev):
    return series().patch_at_rev(Revision, rev)


def git(*args, check=True):
    r = subprocess.run(["git", "-C", ROOT, *args], capture_output=True)
    if check and r.returncode:
        raise SystemExit("git %s: %s" % (" ".join(args[:3]), r.stderr.decode(errors="replace").strip()))
    return r.stdout


def sections(patch):
    """{path: (added lines, removed lines)} of a patch (bytes lines, no prefix)."""
    out = {}
    cur = None
    for line in patch.split(b"\n"):
        if line.startswith(b"diff --git "):
            cur = line.rsplit(b" b/", 1)[-1].decode("utf-8", "surrogateescape")
            out[cur] = ([], [])
        elif cur is None:
            continue
        elif line.startswith(b"+") and not line.startswith(b"+++ "):
            out[cur][0].append(line[1:])
        elif line.startswith(b"-") and not line.startswith(b"--- "):
            out[cur][1].append(line[1:])
    return out


def lines_of(blob):
    return blob.split(b"\n") if blob is not None else []


def lost_lines(base_lines, ref_lines, have_lines, forbidden_lines=()):
    """Lines REF added over BASE (multiset) that HAVE does not hold, and lines REF removed that HAVE
    holds again (FORBIDDEN: only lines BASE had at least once more than REF)."""
    added = collections.Counter(ref_lines) - collections.Counter(base_lines)
    removed = collections.Counter(base_lines) - collections.Counter(ref_lines)
    have = collections.Counter(have_lines)
    missing = [(l, n - have[l]) for l, n in added.items() if l.strip() and have[l] < n]
    back = [l for l in removed if l.strip() and have[l] > 0 and l not in forbidden_lines]
    return missing, back


def deliberate(lines, merge_lines):
    """The (line, count) pairs of LINES that the merge base itself already held that often: REF added
    them since BASE, but the work (parted at the merge base) had them and has since changed them."""
    held = collections.Counter(merge_lines)
    return [(l, n) for l, n in lines if held[l] >= n]


def compare_patches(base_patch, ref_patch, cur_patch, merge_patch=None):
    """([(path, kind, line)], changed sections): REF's patch changes that CUR's patch lacks (kind
    "missing"), and BASE lines REF's section removed that CUR's section no longer removes."""
    base_s, ref_s, cur_s = sections(base_patch), sections(ref_patch), sections(cur_patch)
    merge_s = sections(merge_patch) if merge_patch is not None else None
    problems = []
    changed = deliberate_edits = 0
    for path, (r_add, r_rem) in ref_s.items():
        b_add, b_rem = base_s.get(path, ([], []))
        if (r_add, r_rem) == (b_add, b_rem):
            continue                                   # REF did not change this section
        changed += 1
        c_add, c_rem = cur_s.get(path, ([], []))
        missing, _ = lost_lines(b_add, r_add, c_add)
        if merge_s is not None:
            edited = deliberate(missing, merge_s.get(path, ([], []))[0])
            deliberate_edits += len(edited)
            missing = [m for m in missing if m not in edited]
        problems += [(path, "missing", l) for l, _ in missing]
        # what REF's section stopped removing/adding is judged by the added lines only: a removal
        # (a BASE line REF's section deletes) must stay deleted in CUR's section
        gone = collections.Counter(r_rem) - collections.Counter(b_rem)
        cur_rem = collections.Counter(c_rem)
        problems += [(path, "removal lost", l) for l, n in gone.items() if l.strip() and cur_rem[l] < n]
    return problems, changed, deliberate_edits


def compare_files(path, base_blob, ref_blob, cur_blob, merge_blob=None):
    """([(path, kind, line)], deliberate edits) for one plain file."""
    if base_blob == ref_blob:
        return [], 0
    if cur_blob is None:
        return ([(path, "file lost", b"")] if ref_blob is not None else []), 0
    missing, back = lost_lines(lines_of(base_blob), lines_of(ref_blob), lines_of(cur_blob))
    edited = []
    if merge_blob is not None:
        edited = deliberate(missing, lines_of(merge_blob))
        missing = [m for m in missing if m not in edited]
    return [(path, "missing", l) for l, _ in missing] + [(path, "came back", l) for l in back], len(edited)


def show(rev, path):
    r = subprocess.run(["git", "-C", ROOT, "show", "%s:%s" % (rev, path)], capture_output=True)
    return r.stdout if r.returncode == 0 else None


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--ref", default="nano-144")
    ap.add_argument("--base")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args(argv)
    ref = git("rev-parse", args.ref).decode().strip()
    base = args.base or git("merge-base", ref, "HEAD").decode().strip()
    commits = git("log", "--format=%h %s", "%s..%s" % (base, ref)).decode().splitlines()
    changed = [p for p in git("diff", "--name-only", "-z", base, ref).decode().split("\0") if p]
    relevant = [p for p in changed if p.startswith(TREES)]
    if any(p.startswith(PATCH) for p in changed):
        relevant.insert(0, PATCH)
    print("REF %s (%s), BASE %s: %d commits past BASE, %d of %d changed files are the patch or %s"
          % (args.ref, ref[:8], base[:8], len(commits), len(relevant), len(changed), "/".join(TREES)))
    # Lines REF added since BASE that the work (parted at the merge base) already held and has since
    # rewritten are the work's own edits, counted but not failed. With BASE the merge base itself (the
    # normal case) there are none: whatever is missing is lost.
    merge = git("merge-base", ref, "HEAD").decode().strip()
    use_merge = merge != base
    problems = []
    deliberate_edits = 0
    checked = 0
    for path in relevant:
        read_at = (lambda rev, _path: patch_at(rev)) if path == PATCH else show
        base_blob, ref_blob = read_at(base, path), read_at(ref, path)
        merge_blob = read_at(merge, path) if use_merge else None
        cur_path = os.path.join(ROOT, path)
        if path == PATCH:
            cur_blob = series().read_series_dir(cur_path)
            found, n, edited = compare_patches(base_blob or b"", ref_blob or b"", cur_blob or b"",
                                               (merge_blob or b"") if use_merge else None)
            problems += found
            checked += n
            deliberate_edits += edited
        else:
            cur_blob = open(cur_path, "rb").read() if os.path.isfile(cur_path) else None
            found, edited = compare_files(path, base_blob, ref_blob, cur_blob, merge_blob)
            problems += found
            checked += 1
            deliberate_edits += edited
    if not args.quiet:
        for c in commits:
            print("  commit", c)
    print("checked %d changed sections/files; %d lines of REF's were rewritten by the work itself "
          "(they were in the merge base already)" % (checked, deliberate_edits))
    for path, kind, line in problems[:200]:
        print("LOST %s [%s]: %s" % (path, kind, line.decode("utf-8", "replace")[:160]))
    if len(problems) > 200:
        print("... and %d more" % (len(problems) - 200))
    print("OK: nothing REF added since BASE is lost" if not problems else "FAILED: %d lines lost" % len(problems))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
