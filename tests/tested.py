"""Which images' tests have passed, and on exactly which files (tests/before_build.sh): a second build of the
same files, and a build of both images, run no test twice, nor does a build of files that GitHub tested.

  python3 -I tests/tested.py digest               a hash of every file of the checkout that git does not ignore
  python3 -I tests/tested.py passed IMAGE DIGEST  exits 0 when IMAGE's tests passed on them (android, linux, both)
  python3 -I tests/tested.py record IMAGE DIGEST  says that they did (github-IMAGE: on GitHub, which passed does
                                                  not count where THIMSY_TESTS_HERE=1)
  python3 -I tests/tested.py github               prints the address of a run of GitHub's in which both images'
                                                  tests passed on exactly these files, or fails and says why not

The record is out/.tests-passed, beside the packages: the checkout's own, so that a build in Docker sees what a
run outside it passed. Only the last few runs are kept, and deleting it makes the next build run its tests again.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RECORD = os.path.join(ROOT, "out", ".tests-passed")
KEEP = 20
# GitHub's runs for the pushes to linux-next that passed, the newest first. Not a pull request's: such a run tests
# the merge with its base, and only names the commit before it. Nor one started by hand: it may be one image's.
API = os.environ.get("THIMSY_GITHUB_API") or "https://api.github.com"
RUNS = "/repos/KristopherTadlock/thimsy-os/actions/workflows/host-tests.yml/runs?branch=linux-next&event=push&status=success&per_page=50"


def git(*args: str) -> bytes:
    # safe.directory: in Docker the checkout isn't root's.
    return subprocess.run(["git", "-c", "safe.directory=" + ROOT, "-C", ROOT, *args], check=True,
                          stdout=subprocess.PIPE).stdout


def digest() -> str:
    """Of every file's name, mode and content as git would commit it, new files too: the same for the same files,
    whatever the machine and whether they are committed yet."""
    files = {}
    for entry in git("ls-tree", "-r", "-z", "HEAD").split(b"\0"):
        if entry:
            about, name = entry.split(b"\t", 1)
            mode, _type, blob = about.split()
            files[name] = mode + b" " + blob
    changed = git("diff", "--name-only", "--no-ext-diff", "-z", "HEAD") + git("ls-files", "-z", "-o", "--exclude-standard")
    for name in set(changed.split(b"\0")) - {b""}:
        path = os.path.join(os.fsencode(ROOT), name)
        if os.path.islink(path):
            files[name] = b"120000 " + hashlib.sha1(b"blob %d\0" % len(os.readlink(path)) + os.readlink(path)).hexdigest().encode()
        elif os.path.isfile(path):
            blob = git("hash-object", "--", os.fsdecode(name)).strip()   # with .gitattributes' line ends
            files[name] = (b"100755 " if os.access(path, os.X_OK) else b"100644 ") + blob
        else:
            files.pop(name, None)
    return hashlib.sha256(b"\0".join(name + b" " + files[name] for name in sorted(files))).hexdigest()


def lines() -> list[str]:
    try:
        with open(RECORD, encoding="utf-8") as f:
            return [line for line in f.read().splitlines() if len(line.split()) == 2]
    except FileNotFoundError:
        return []


def passed(image: str, files: str) -> bool:
    """Both's tests are each image's too, and the two images' together are both's (tests/unit/test_images.py)."""
    done = {line.split()[0] for line in lines() if line.split()[1] == files}
    if os.environ.get("THIMSY_TESTS_HERE") != "1":
        done = {name.split("github-")[-1] for name in done}
    return "both" in done or image in done or (image == "both" and {"android", "linux"} <= done)


def record(image: str, files: str) -> None:
    keep = [line for line in lines() if line != "%s %s" % (image, files)][-(KEEP - 1):]
    os.makedirs(os.path.dirname(RECORD), exist_ok=True)
    with open(RECORD + ".new", "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join([*keep, "%s %s" % (image, files)]) + "\n")
    os.replace(RECORD + ".new", RECORD)


def github() -> str:
    """The address of the run, or a ValueError or OSError that says why there is none. A commit's tree is the hash
    of every file's name, mode and content, the workflow's too, so the same tree is the same files and tests."""
    if git("status", "--porcelain", "--untracked-files=all", "--ignore-submodules=none"):
        raise ValueError("there are changes that are not committed, and GitHub tests commits")
    tree = git("rev-parse", "HEAD^{tree}").decode().strip()
    # No name of this machine's or its owner's is sent.
    with urllib.request.urlopen(urllib.request.Request(API + RUNS, headers={"User-Agent": "thimsy-tests"}), timeout=20) as r:
        runs = json.load(r)["workflow_runs"]
    for run in runs:
        if (run["event"], run["head_branch"], run["status"], run["conclusion"], run["head_commit"]["tree_id"]) == (
                "push", "linux-next", "completed", "success", tree):
            return run["html_url"]
    raise ValueError("no push to linux-next with these files has passed there")


def main(argv: list[str]) -> int:
    if argv == ["github"]:
        try:
            print(github())
            return 0
        except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError) as e:
            print("GitHub's tests don't count for this build: %s" % (e if str(e) else type(e).__name__), file=sys.stderr)
            return 1
    if argv == ["digest"]:
        print(digest())
        return 0
    images = ("android", "linux", "both") + (("github-android", "github-linux", "github-both") if argv[:1] == ["record"] else ())
    if len(argv) == 3 and argv[0] in ("passed", "record") and argv[1] in images and argv[2]:
        if argv[0] == "passed":
            return 0 if passed(argv[1], argv[2]) else 1
        record(argv[1], argv[2])
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
