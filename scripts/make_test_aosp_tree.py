#!/usr/bin/env python3
"""Makes the small AOSP tree the host tests read (tests/util.py AOSP) from an AOSP git repository:
BASE (0bc531e2) with patches/thimsy/0001-thimsy.patch applied, cut down to what the tests need.

A clean checkout of this repository has no AOSP files. This is how the tests that need some (NanoJson
for the NanoHotkeys engine fixture, the daemon compile, the policy and Settings Java, git apply of the
patch on BASE) run instead of skipping.

    python3 scripts/make_test_aosp_tree.py            make (or refresh) the tree, print its path
    python3 scripts/make_test_aosp_tree.py DEST       ... at DEST/gammaos-src
    python3 scripts/make_test_aosp_tree.py --check    only check that the patch applies to BASE
                                                      (git apply --cached on a scratch index)
    python3 scripts/make_test_aosp_tree.py --force    rebuild even when the tree is up to date

Then run the tests on it:   AOSP=<the printed path> tests/run.sh quick
(THIMSY_TEST_AOSP=1 tests/run.sh does both; THIMSY_REQUIRE_AOSP=1 does both and fails where a tree is missing.)

The AOSP git repository is $AOSP_GIT, else /aosp/gammaos, else $AOSP, else ~/gammaos-src: the first that
has BASE. Its working tree may be at any commit (only its objects are read) and nothing is written to it:
the objects of the patched files go to a scratch directory. The tree is DEST/gammaos-src; DEST defaults to
$THIMSY_TEST_TREE, else ${TMPDIR:-/tmp}/thimsy-test-aosp-<uid>. A non-empty folder without the marker this
script writes (.thimsy-test-tree) is never touched or replaced.

Exit status: 0 done; 1 the patch does not apply to BASE, or another failure; 3 no AOSP git repository with
BASE was found (the tests that need a tree skip, or fail with THIMSY_REQUIRE_AOSP=1).
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = "0bc531e2d64698316f28cedc8992ffa0e44f1a76"
PATCH = os.path.join(ROOT, "patches/thimsy/0001-thimsy.patch")
# What the tests read besides every file the patch touches: whole folders of BASE, then single files.
EXTRA_DIRS = (
    "frameworks/base/cmds/gammaos-nano",
    "frameworks/native/services/gammapad",
    "frameworks/base/services/core/java/com/android/server/policy",
    "frameworks/base/data/keyboards",
    "libcore/json/src/main/java/org/json",
    # Who may set which property (tests/unit/test_app_lockdown_guard.py).
    "system/sepolicy/private",
    "system/sepolicy/public",
    "device/lineage/sepolicy/common/private",
    "device/phh/treble/sepolicy",
    # The C library host modules are compiled with (tests/unit/test_app_lockdown_host_headers.py).
    "prebuilts/gcc/linux-x86/host/x86_64-linux-glibc2.17-4.8/sysroot/usr/include",
)
EXTRA_FILES = (
    "frameworks/base/core/java/android/view/KeyEvent.java",
    "frameworks/base/core/java/com/android/internal/os/ZygoteInit.java",
    "packages/apps/GammaScreenMapper/AndroidManifest.xml",   # whose app the touch maps are
    "frameworks/base/cmds/gammaos-sharefs/gammaos-sharefs.rc",   # when a share starts
    "packages/apps/Settings/AndroidManifest.xml",   # who calls update_engine: apps that are system
    "packages/apps/Updater/app/src/main/AndroidManifest.xml",
)


class Failure(Exception):
    def __init__(self, message, code=1):
        super().__init__(message)
        self.code = code


def find_repo():
    for cand in (os.environ.get("AOSP_GIT"), "/aosp/gammaos", os.environ.get("AOSP"),
                 os.path.expanduser("~/gammaos-src")):
        if not cand or not os.path.exists(cand):
            continue
        r = subprocess.run(["git", "-c", "safe.directory=*", "-C", cand, "cat-file", "-e", BASE + "^{commit}"],
                           capture_output=True)
        if r.returncode == 0:
            out = subprocess.run(["git", "-c", "safe.directory=*", "-C", cand, "rev-parse", "--absolute-git-dir"],
                                 capture_output=True, text=True, check=True)
            return cand, out.stdout.strip()
    raise Failure(f"no AOSP git repository with BASE {BASE} (set AOSP_GIT=<a checkout of "
                  "GammaOSNextDistribution-14>)", 3)


class Git:
    def __init__(self, gitdir, scratch):
        os.makedirs(os.path.join(scratch, "objects"), exist_ok=True)
        self.env = dict(os.environ, GIT_DIR=gitdir, GIT_INDEX_FILE=os.path.join(scratch, "index"),
                        GIT_OBJECT_DIRECTORY=os.path.join(scratch, "objects"),
                        GIT_ALTERNATE_OBJECT_DIRECTORIES=os.path.join(gitdir, "objects"),
                        GIT_LFS_SKIP_SMUDGE="1")

    def run(self, *args, input=None, check=True):
        r = subprocess.run(["git", "-c", "safe.directory=*", *args], input=input, capture_output=True,
                           env=self.env)
        if check and r.returncode:
            raise Failure("git %s: %s" % (" ".join(args[:3]), r.stderr.decode(errors="replace").strip()))
        return r


def touched_paths(git):
    """Every path the patch touches (git apply --numstat -z; a rename gives both names)."""
    return parse_numstat(git.run("apply", "--numstat", "-z", PATCH).stdout)


def parse_numstat(listing):
    data = listing.split(b"\0")
    paths, i = [], 0
    while i < len(data):
        rec = data[i]
        i += 1
        if not rec:
            continue
        cols = rec.split(b"\t", 2)
        if len(cols) == 3 and cols[2] == b"":      # rename: "a\td\t\0old\0new\0"
            paths += [data[i], data[i + 1]]
            i += 2
        elif len(cols) == 3:
            paths.append(cols[2])
    return [p.decode("utf-8", "surrogateescape") for p in paths if p]


def ls_tree(git, tree, paths):
    """{path: (mode, sha)} of the files under PATHS in TREE."""
    out = {}
    if not paths:
        return out
    raw = git.run("ls-tree", "-r", "-z", tree, "--", *paths).stdout
    for rec in raw.split(b"\0"):
        if rec:
            meta, path = rec.split(b"\t", 1)
            mode, _kind, sha = meta.split()
            out[path.decode("utf-8", "surrogateescape")] = (mode.decode(), sha.decode())
    return out


def write_files(git, entries, dest):
    wanted = sorted({sha for mode, sha in entries.values() if mode != "160000"})
    out = git.run("cat-file", "--batch", input=("\n".join(wanted) + "\n").encode()).stdout
    blobs, pos = {}, 0
    for sha in wanted:
        end = out.index(b"\n", pos)
        _sha, kind, size = out[pos:end].split()
        if kind != b"blob":
            raise Failure(f"{sha} is a {kind.decode()}, not a blob")
        start = end + 1
        blobs[sha] = out[start:start + int(size)]
        pos = start + int(size) + 1
    for path, (mode, sha) in entries.items():
        if mode == "160000":
            continue
        full = os.path.join(dest, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        if mode == "120000":
            os.symlink(blobs[sha].decode("utf-8", "surrogateescape"), full)
            continue
        with open(full, "wb") as f:
            f.write(blobs[sha])
        if mode == "100755":
            os.chmod(full, 0o755)


def main(argv):
    check_only = force = False
    dest = None
    for a in argv:
        if a == "--check":
            check_only = True
        elif a == "--force":
            force = True
        elif a.startswith("-"):
            print(__doc__)
            return 2
        else:
            dest = a
    repo, gitdir = find_repo()
    dest = dest or os.environ.get("THIMSY_TEST_TREE") or os.path.join(
        os.environ.get("TMPDIR", "/tmp"), "thimsy-test-aosp-%d" % os.getuid())
    tree_dir = os.path.join(dest, "gammaos-src")
    marker = os.path.join(tree_dir, ".thimsy-test-tree")
    with open(PATCH, "rb") as f:
        stamp = "%s %s" % (hashlib.sha256(f.read()).hexdigest(), BASE)
    if not check_only and not force and os.path.isfile(marker):
        with open(marker) as f:
            if f.read().strip() == stamp:
                print(tree_dir)
                return 0
    scratch = tempfile.mkdtemp(prefix="thimsy-aosp-tree-")
    try:
        git = Git(gitdir, scratch)
        # git apply --cached reads only the index entries of the files the patch touches, so the
        # scratch index holds just those: seconds, where read-tree of BASE's whole tree takes minutes.
        # A file the patch creates that BASE has is in the index and refused, as a full apply would.
        touched = touched_paths(git)
        base_entries = ls_tree(git, BASE, touched)
        index_info = b"".join(b"%s %s 0\t%s\0" % (m.encode(), s.encode(), p.encode("utf-8", "surrogateescape"))
                              for p, (m, s) in base_entries.items())
        git.run("update-index", "-z", "--index-info", input=index_info)
        r = git.run("apply", "--cached", "--whitespace=nowarn", PATCH, check=False)
        if r.returncode:
            raise Failure(f"{PATCH} does not apply to BASE {BASE}:\n{r.stderr.decode(errors='replace')}")
        if check_only:
            print(f"applies cleanly to BASE {BASE} (git apply --cached, repository {repo})")
            return 0
        patched = git.run("write-tree").stdout.decode().strip()   # the touched files only
        entries = ls_tree(git, BASE, [d for d in EXTRA_DIRS] + list(EXTRA_FILES))
        after = ls_tree(git, patched, touched)
        for path in touched:                                      # patched, or deleted by the patch
            if path in after:
                entries[path] = after[path]
            else:
                entries.pop(path, None)
        if os.path.isdir(tree_dir) and os.listdir(tree_dir) and not os.path.isfile(marker):
            raise Failure(f"{tree_dir} exists and is not a test tree made by this script; not touching it")
        shutil.rmtree(tree_dir, ignore_errors=True)
        os.makedirs(tree_dir)
        write_files(git, entries, tree_dir)
        with open(marker, "w") as f:
            f.write(stamp + "\n")
        print(tree_dir)
        return 0
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except Failure as e:
        print("make_test_aosp_tree: %s" % e, file=sys.stderr)
        sys.exit(e.code)
