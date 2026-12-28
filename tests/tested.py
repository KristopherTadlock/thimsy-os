"""Which images' tests have passed, and on exactly which files (tests/before_build.sh): a second build of the
same files, and a build of both images, run no test twice.

  python3 -I tests/tested.py digest               a hash of every file of the checkout that git does not ignore
  python3 -I tests/tested.py passed IMAGE DIGEST  exits 0 when IMAGE's tests passed on them (android, linux, both)
  python3 -I tests/tested.py record IMAGE DIGEST  says that they did

The record is out/.tests-passed, beside the packages: the checkout's own, so that a build in Docker sees what a
run outside it passed. Only the last few runs are kept, and deleting it makes the next build run its tests again.
"""
from __future__ import annotations

import hashlib
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RECORD = os.path.join(ROOT, "out", ".tests-passed")
KEEP = 20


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
    return "both" in done or image in done or (image == "both" and {"android", "linux"} <= done)


def record(image: str, files: str) -> None:
    keep = [line for line in lines() if line != "%s %s" % (image, files)][-(KEEP - 1):]
    os.makedirs(os.path.dirname(RECORD), exist_ok=True)
    with open(RECORD + ".new", "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join([*keep, "%s %s" % (image, files)]) + "\n")
    os.replace(RECORD + ".new", RECORD)


def main(argv: list[str]) -> int:
    if argv == ["digest"]:
        print(digest())
        return 0
    if len(argv) == 3 and argv[0] in ("passed", "record") and argv[1] in ("android", "linux", "both") and argv[2]:
        if argv[0] == "passed":
            return 0 if passed(argv[1], argv[2]) else 1
        record(argv[1], argv[2])
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
