#!/usr/bin/env python3
"""Fetches what the tests read of the pinned GammaOS base, without its history or its other files.

Usage: scripts/fetch_aosp_base.py DEST

Makes DEST a bare partial clone of the public base repository at the commit scripts/make_test_aosp_tree.py
pins: every folder listing, and the contents of the files the patch touches and the tests read. Then
AOSP_GIT=DEST THIMSY_REQUIRE_AOSP=1 tests/run.sh runs the tests that need an AOSP tree. For a machine without
a checkout, such as a GitHub runner; a few hundred MB instead of the whole base.
"""
import importlib.util
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
URL = "https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14"


def load_maker():
    spec = importlib.util.spec_from_file_location("make_test_aosp_tree", os.path.join(HERE, "make_test_aosp_tree.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def git(dest, *args, **kwargs):
    return subprocess.run(["git", "-C", dest, *args], check=True, **kwargs)


def main(argv):
    if len(argv) != 1 or argv[0].startswith("-"):
        print(__doc__)
        return 2
    dest = os.path.abspath(argv[0])
    maker = load_maker()
    os.makedirs(dest, exist_ok=True)
    git(dest, "init", "-q", "--bare")
    if subprocess.run(["git", "-C", dest, "remote", "get-url", "origin"], capture_output=True).returncode:
        git(dest, "remote", "add", "origin", URL)
    git(dest, "config", "gc.auto", "0")
    git(dest, "fetch", "-q", "--depth", "1", "--no-tags", "--filter=blob:none", "origin", maker.BASE)
    listing = git(dest, "apply", "--numstat", "-z", maker.PATCH, capture_output=True).stdout
    paths = maker.parse_numstat(listing) + list(maker.EXTRA_DIRS) + list(maker.EXTRA_FILES)
    blobs = set()
    for i in range(0, len(paths), 200):
        out = git(dest, "ls-tree", "-r", "-z", maker.BASE, "--", *paths[i:i + 200], capture_output=True).stdout
        for entry in out.split(b"\0"):
            if entry and entry.split()[1] == b"blob":
                blobs.add(entry.split()[2])
    # In one request; git itself would ask for each missing file on its own.
    git(dest, "-c", "fetch.negotiationAlgorithm=noop", "fetch", "-q", "--no-tags", "--no-write-fetch-head",
        "--filter=blob:none", "--stdin", "origin", input=b"\n".join(sorted(blobs)) + b"\n")
    print(f"{dest}: base {maker.BASE}, {len(blobs)} files")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
