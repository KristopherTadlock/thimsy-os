#!/usr/bin/env python3
"""Does the Thimsy patch fit a LineageOS branch? By topic, in a minute or two, and nothing is compiled.

    fit.py BRANCH [--cache DIR] [--files]      for example: fit.py lineage-21.0 --files

It fetches the newest commit of each project upstreams.txt names, and of that only the files the patch
changes (some MB), into DIR (default: work/lineage-fit, which git ignores). Then `git apply` tries every piece
outside Nano on them. A piece that doesn't fit is work for a person; one that fits can still be wrong.
Pieces are counted by topic (topics.txt). --files names each file with work.

"Not there" are files of GammaOS's own, or ones LineageOS moved or dropped since; counted with them are new
files of ours whose name LineageOS uses by now ("already there" in --files). Translations (res/values-*) are left out.
"""
from __future__ import annotations

import argparse
import collections
import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile
from typing import Dict, List, Optional, Sequence, Tuple

import patch_topics as pt

UPSTREAMS = os.path.join(pt.HERE, "upstreams.txt")
_REJECTED = re.compile(rb"(?m)^@@ -(\d+)(?:,(\d+))? ")
_TRANSLATION = re.compile(r"/res/values-[^/]+/")


def git(args: Sequence[str], stdin: Optional[bytes] = None, ok: Tuple[int, ...] = (0,)) -> bytes:
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0")
    r = subprocess.run(["git", "-c", "core.autocrlf=false", *args], input=stdin, capture_output=True, env=env)
    if r.returncode not in ok:
        raise pt.TopicError("git %s: %s" % (" ".join(args[:6]), r.stderr.decode("utf-8", "replace").strip()[-400:]))
    return r.stdout


def parse_upstreams(text: str, branch: str) -> Dict[str, Tuple[str, str]]:
    """{project path: (URL, branch)}; the URL is "-" for a folder only GammaOS has."""
    out = {}
    for n, raw in enumerate(text.splitlines(), 1):
        words = re.sub(r"(^|\s)#.*$", "", raw).split()
        if not words:
            continue
        own = [w.partition("=") for w in words[2:]]
        if len(words) < 2 or words[0] in out or any(not (a and b and c) for a, b, c in own):
            raise pt.TopicError("upstreams.txt:%d: PATH URL [BRANCH=ITS-BRANCH ...], each path once" % n)
        out[words[0]] = (words[1], {a: c for a, _, c in own}.get(branch, branch))
    return out


class File:
    """One file of the patch: its pieces as (old start, old count, topic)."""

    def __init__(self, section, topics: List[Tuple[Optional[pt.Hunk], str]]):
        self.path, self.data, self.added = section.path, section.data, section.added
        self.hunks = any(h for h, _ in topics)
        self.pieces = [(h.old, h.nold, t) if h else (0, 0, t) for h, t in topics]


def files_of(split: pt.Split) -> List[File]:
    out = []
    for s, t in split.whole:
        if t != pt.NANO:
            out.append(File(s, [(h, t) for h in pt.cut(s)[1]] or [(None, t)]))
    out += [File(s, got) for s, _, got in split.shared]
    return sorted((f for f in out if not _TRANSLATION.search("/" + f.path)), key=lambda f: f.path)


def fetch(url: str, branch: str, repo: str, paths: List[str]) -> Tuple[str, Dict[str, bytes]]:
    """The branch's newest commit id, and the contents of those PATHS it has."""
    if not os.path.isdir(repo):
        git(["init", "-q", "--bare", repo])
    one = ["-C", repo, "-c", "fetch.negotiationAlgorithm=noop", "fetch", "-q", "--no-tags", "--filter=blob:none"]
    git(one + ["--depth=1", url, "+%s:refs/fit" % (branch if branch.startswith("refs/") else "refs/heads/" + branch)])
    commit = git(["-C", repo, "rev-parse", "refs/fit^{commit}"]).decode().strip()
    ids = {}
    for start in range(0, len(paths), 100):
        for line in git(["-C", repo, "ls-tree", "-z", "refs/fit", "--", *paths[start:start + 100]]).split(b"\0"):
            if line:
                meta, name = line.split(b"\t", 1)
                if meta.split()[1] == b"blob":
                    ids[name.decode("utf-8")] = meta.split()[2]
    if ids:
        git(one + ["--no-write-fetch-head", url, "--stdin"], stdin=b"\n".join(sorted(set(ids.values()))) + b"\n")
    data = git(["-C", repo, "cat-file", "--batch"], stdin=b"".join(oid + b"\n" for oid in ids.values()))
    out, at = {}, 0
    for name in ids:
        end = data.index(b"\n", at)
        size = int(data[at:end].split()[2])
        out[name] = data[end + 1:end + 1 + size]
        at = end + size + 2
    return commit, out


def try_files(files: List[File], have: Dict[str, bytes]) -> List[Tuple[File, Tuple[str, List[str]]]]:
    """For each file: what becomes of it on the contents HAVE, and the topics of its pieces that don't fit."""
    out, tried = [], []
    for f in files:
        every = [t for _, _, t in f.pieces]
        if f.added:
            out.append((f, ("already there", every) if f.path in have else ("fits", [])))
        elif f.path not in have:
            out.append((f, ("not there", every)))
        else:
            tried.append(f)
    if not tried:
        return out
    with tempfile.TemporaryDirectory() as d:
        full = {f.path: os.path.join(d, *f.path.split("/")) for f in tried}
        for path, name in full.items():
            os.makedirs(os.path.dirname(name), exist_ok=True)
            with open(name, "wb") as o:
                o.write(have[path])
        git(["-C", d, "init", "-q"])
        said = git(["-C", d, "apply", "--whitespace=nowarn", "--reject", "-"],
                   stdin=b"".join(f.data for f in tried), ok=(0, 1))
        for f in tried:
            left = []
            if os.path.exists(full[f.path] + ".rej"):
                with open(full[f.path] + ".rej", "rb") as r:
                    left = [(int(m[1]), 1 if m[2] is None else int(m[2])) for m in _REJECTED.finditer(r.read())]
            elif f.hunks:
                with open(full[f.path], "rb") as r:
                    if r.read() == have[f.path]:
                        raise pt.TopicError("git apply left %s alone: %s" % (f.path, said[-300:]))
            left = [next((t for o, c, t in f.pieces if (o, c) == x), f.pieces[0][2]) for x in left]
            out.append((f, ("work", left) if left else ("fits", [])))
    return out


def run(split: pt.Split, upstreams: Dict[str, Tuple[str, str]], cache: str, jobs: int = 8):
    files = files_of(split)
    of: Dict[str, List[File]] = collections.defaultdict(list)
    for f in files:
        project = max((p for p in upstreams if f.path.startswith(p + "/")), key=len, default=None)
        if project is None:
            raise pt.TopicError("%s: upstreams.txt names no project for it" % f.path)
        of[project].append(f)

    def project_files(p: str):
        url, branch = upstreams[p]
        if url == "-":
            return None, {}
        commit, got = fetch(url, branch, os.path.join(cache, p.replace("/", "_") + ".git"),
                            [f.path[len(p) + 1:] for f in of[p]])
        return commit, {p + "/" + name: data for name, data in got.items()}

    os.makedirs(cache, exist_ok=True)
    commits, results = {}, []
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for p, (commit, have) in zip(of, pool.map(project_files, of)):
            if commit:
                commits[p] = commit
            results += try_files(of[p], have)
    return commits, sorted(results, key=lambda r: r[0].path)


def table(split: pt.Split, results) -> List[Tuple[str, int, int, int]]:
    """(topic, pieces that don't fit, pieces tried, files not there or already there)"""
    bad, tried = collections.Counter(), collections.Counter()
    missing = collections.defaultdict(set)
    for f, (state, topics) in results:
        if state in ("not there", "already there"):
            for t in topics:
                missing[t].add(f.path)
        elif not f.added:
            tried.update(t for _, _, t in f.pieces)
            bad.update(topics)
    return [(t, bad[t], tried[t], len(missing[t])) for t in split.order() if t != pt.NANO]


def main(argv: List[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("branch")
    ap.add_argument("--cache", default=os.path.join(pt.ROOT, "work", "lineage-fit"))
    ap.add_argument("--files", action="store_true")
    a = ap.parse_args(argv)
    split = pt.load()
    if split.problems:
        raise pt.TopicError("\n".join(split.problems))
    with open(UPSTREAMS, encoding="utf-8") as f:
        ups = parse_upstreams(f.read(), a.branch)
    commits, results = run(split, ups, a.cache)
    rows = table(split, results)
    print("%-13s %9s %7s %10s" % ("topic", "don't fit", "tried", "not there"))
    for t, bad, tried, missing in rows + [("all", *(sum(r[i] for r in rows) for i in (1, 2, 3)))]:
        print("%-13s %9d %7d %10d" % (t, bad, tried, missing))
    if a.files:
        for f, (state, topics) in results:
            if state != "fits":
                print("%-13s %s  (%s)" % (state, f.path, ", ".join(
                    "%s %d" % x for x in sorted(collections.Counter(topics).items()))))
    for p, c in sorted(commits.items()):
        print("%s %s" % (c, p))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (pt.TopicError, pt.NanoTreeError) as e:
        print(e, file=sys.stderr)
        sys.exit(1)
