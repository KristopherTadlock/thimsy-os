#!/usr/bin/env python3
"""Writes mods/retroarch-cores.src.lock: the source commit of each libretro core the
Linux image builds, read from the Android build's pinned binaries.

  core_sources.py [--lock FILE] [--cache DIR] [--out FILE] [--resolve [--at TIME --core NAME ...]]
                  [--dry-run]

mods/retroarch-cores.lock pins the buildbot's Android binaries by sha256, not their
source commits, so the Linux recipes (linux/package/libretro-<core>/) have nothing to
build "at the commit the lock pins" (linux_handheld_plan.md 6.2) without this file
(docs/linux/IMPLEMENTATION.md E.3, decision I10). For each Linux core this reads the
core's zip from the build cache (<cache>/emulators/buildbot/<sha256>, where
scripts/refresh_cores.sh puts it), finds the git hash the core embeds in its version
string (retro_get_system_info's library_version usually ends in the short hash the
buildbot built), and writes one line per core, except the cores pinned in their
recipe to an upstream release tag (LINUX_PINNED, CU-PARITY03-4):

  core  repository  commit  source

commit is a full 40-digit commit; "short:<hash>" when only the short hash is known
(--resolve looks it up on GitHub, which needs the network); or "pending:<reason>":
not-in-cache, bundled (the base image's own core ships, so no buildbot binary is
pinned), not-in-android-build (the core is Linux's alone and its commit is chosen
there), no-hash or ambiguous (the binary's strings gave no single hash). source is
the lock's file and sha256 the commit was read from ("-" for none). A full commit
already in the file is kept while its source and short hash still match, so running
this again offline loses nothing --resolve found.

--at TIME (with --resolve and one --core per core) is for a core whose binary is not
in the cache (or gave no hash; never a bundled core or one Android does not build): the buildbot builds the head of the core's branch every night, so the
commit Android's binary was built from is the branch's head at the hour the nightly
was built. That is read along the branch's own line, each commit's first parent back
from today's head: GitHub's list of a branch's commits by date also holds the commits
that came in with a merge, from before it was merged, so the newest by date can be one
the branch did not have yet (FBNeo's was upstream's, without the libretro folder). TIME is that hour (ISO 8601, UTC; the lock's nightlies of
2026-12-05 were built between about 05:00 and 08:00 UTC, so 2026-12-05T05:00:00Z
leaves out a commit the nightly may not have had). The commit is looked up on GitHub
and its source is written as <lock file>@<sha256>~at:<TIME>, so the file says it was
found by time, not read from the binary. A full commit found that way (or chosen by
hand for a core Android does not build) is kept on later runs while the core's
repository and lock file and sha256 stay the same; a short hash the cache later reads
from the binary replaces it unless the commit starts with it.

linux/tools/lint_packages.py checks each recipe's _VERSION against this file and
reports the cores as pending until their commit is full. Never writes to the cache.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
import urllib.parse
import urllib.request
import zipfile
from typing import Dict, List, Optional, Tuple

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOCK = os.path.join(ROOT, "mods", "retroarch-cores.lock")
OUT = os.path.join(ROOT, "mods", "retroarch-cores.src.lock")
CACHE = os.path.join(ROOT, "work", "cache")

# The Linux image's cores (IMPLEMENTATION.md E.3): library name -> (repository, the
# Android lock's file for the same source, or None). The repositories are the ones
# linux/package/libretro-<core>/ builds from; linux/tests/test_packages.py keeps the
# two lists equal.
LINUX_CORES: Dict[str, Tuple[str, Optional[str]]] = {
    "snes9x": ("https://github.com/libretro/snes9x", "snes9x_libretro_android.so.zip"),
    "genesis_plus_gx": ("https://github.com/libretro/Genesis-Plus-GX", "genesis_plus_gx_libretro_android.so.zip"),
    "picodrive": ("https://github.com/libretro/picodrive", "picodrive_libretro_android.so.zip"),
    "mgba": ("https://github.com/libretro/mgba", "mgba_libretro_android.so.zip"),
    # The buildbot's SameBoy binary is built from the upstream repository's libretro branch
    # (the binary names 90e2899, "Update libretro branch to v1.0.5", the head of
    # LIJI32/SameBoy's libretro branch; libretro/SameBoy's own branches are older; read
    # 2026-12-20, BUILD-3).
    "sameboy": ("https://github.com/LIJI32/SameBoy", "sameboy_libretro_android.so.zip"),
    "mesen": ("https://github.com/libretro/Mesen", "mesen_libretro_android.so.zip"),
    "fceumm": ("https://github.com/libretro/libretro-fceumm", "fceumm_libretro_android.so.zip"),
    "pcsx_rearmed": ("https://github.com/libretro/pcsx_rearmed", "pcsx_rearmed_libretro_android.so.zip"),
    "fbneo": ("https://github.com/libretro/FBNeo", "fbneo_libretro_android.so.zip"),
    "mame2003_plus": ("https://github.com/libretro/mame2003-plus-libretro", "mame2003_plus_libretro_android.so.zip"),
    "mamearcade": ("https://github.com/libretro/mame", "mamearcade_libretro_android.so.zip"),
    "stella": ("https://github.com/stella-emu/stella", "stella_libretro_android.so.zip"),
    "prosystem": ("https://github.com/libretro/prosystem-libretro", "prosystem_libretro_android.so.zip"),
    "a5200": ("https://github.com/libretro/a5200", "a5200_libretro_android.so.zip"),
    "gearcoleco": ("https://github.com/drhelius/Gearcoleco", "gearcoleco_libretro_android.so.zip"),
    "bluemsx": ("https://github.com/libretro/blueMSX-libretro", "bluemsx_libretro_android.so.zip"),
    "mednafen_vb": ("https://github.com/libretro/beetle-vb-libretro", "mednafen_vb_libretro_android.so.zip"),
    "mednafen_ngp": ("https://github.com/libretro/beetle-ngp-libretro", "mednafen_ngp_libretro_android.so.zip"),
    "mednafen_pce_fast": ("https://github.com/libretro/beetle-pce-fast-libretro",
                          "mednafen_pce_fast_libretro_android.so.zip"),
    "mednafen_wswan": ("https://github.com/libretro/beetle-wswan-libretro", "mednafen_wswan_libretro_android.so.zip"),
    "mednafen_lynx": ("https://github.com/libretro/beetle-lynx-libretro", "mednafen_lynx_libretro_android.so.zip"),
    "fake08": ("https://github.com/jtothebell/fake-08", "fake08_libretro_android.so.zip"),
    "opera": ("https://github.com/libretro/opera-libretro", "opera_libretro_android.so.zip"),
    # Android dropped this core at yaba49 (Beetle Saturn is its Saturn core); the Linux image keeps it (W39-SYNC035B).
    "yabasanshiro": ("https://github.com/libretro/yabause", None),
    # The same source as Android's mupen64plus_next_gles3 (plan 6.2's alias); Android dropped that core at
    # joey64def49 (Joey64 plays N64 there), the Linux image keeps it (W39-SYNC035B).
    "mupen64plus_next": ("https://github.com/libretro/mupen64plus-libretro-nx", None),
    "melondsds": ("https://github.com/JesseTG/melonds-ds", None),
    "flycast": ("https://github.com/flyinghead/flycast", "flycast_libretro_android.so.zip"),
    # Android's other cores (CU-CORES, Q-20); DoubleCherryGB keeps the buildbot's capitals.
    "DoubleCherryGB": ("https://github.com/TimOelrichs/doublecherryGB-libretro",
                       "DoubleCherryGB_libretro_android.so.zip"),
    "gpsp": ("https://github.com/libretro/gpsp", "gpsp_libretro_android.so.zip"),
    # libretro-super's Android recipe builds bsnes from libretro/bsnes-libretro (a fork of
    # bsnes-emu/bsnes; its master is the commit the buildbot's binary names), not from
    # libretro/bsnes, whose master stopped in 2023 (read 2026-12-20, BUILD-3).
    "bsnes": ("https://github.com/libretro/bsnes-libretro", "bsnes_libretro_android.so.zip"),
    "mednafen_saturn": ("https://github.com/libretro/beetle-saturn-libretro",
                        "mednafen_saturn_libretro_android.so.zip"),
    "swanstation": ("https://github.com/libretro/swanstation", "swanstation_libretro_android.so.zip"),
    "mednafen_psx_hw": ("https://github.com/libretro/beetle-psx-libretro", "mednafen_psx_hw_libretro_android.so.zip"),
}

# The branch the buildbot builds a core from, where it is not the repository's default
# branch (--at looks the commit up on it).
NIGHTLY_BRANCHES: Dict[str, str] = {
    "sameboy": "libretro",
}

# Cores Android does not build that the Linux image pins in their recipe to an upstream release
# tag's commit, outside decision I10 (CU-PARITY03-4): no line is written for them, and
# linux/tools/lint_packages.py (its LINUX_PINNED_CORES, kept equal by test_packages) checks their
# _VERSION without the lock.
LINUX_PINNED = frozenset({"melondsds"})

HEADER = """\
# The source commit of each libretro core the Linux image builds (decision I10), read
# from the Android build's binaries that mods/retroarch-cores.lock pins. Written by
# scripts/core_sources.py; don't edit. Columns: core, repository, commit, source.
# commit: a full commit; short:<hash> until --resolve looks it up (network);
# pending:<reason> when none could be read. source: <lock file>@<sha256>, or "-";
# ~at:<time> after it: the commit is the head the core's branch had at the hour the
# buildbot built that file (--at), not read from the binary.
"""

FULL_RE = re.compile(r"^[0-9a-f]{40}$")
# "1.62.3 a1b2c3d", "v2.0-rc1 a1b2c3d", "1.0.0-a1b2c3d", "a1b2c3d" (the hash at the end).
VERSIONED_RE = re.compile(r"^v?\d+(?:\.\w+)+[-\w.]*[\s\-_]+g?([0-9a-f]{7,12})$")
BARE_RE = re.compile(r"^\s*g?([0-9a-f]{7,12})\s*$")
STRING_RE = re.compile(rb"[\x20-\x7e]{4,200}")


def read_lock(path: str) -> Dict[str, Tuple[str, Optional[str]]]:
    """mods/retroarch-cores.lock: file -> (sha256 or "bundled", url)."""
    out: Dict[str, Tuple[str, Optional[str]]] = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split()
            out[parts[0]] = (parts[1] if len(parts) > 1 else "", parts[2] if len(parts) > 2 else None)
    return out


def read_src_lock(path: str) -> Dict[str, Tuple[str, str, str]]:
    """An existing src.lock: core -> (repository, commit, source)."""
    out: Dict[str, Tuple[str, str, str]] = {}
    if not os.path.isfile(path):
        return out
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split()
            if len(parts) >= 4:
                out[parts[0]] = (parts[1], parts[2], parts[3])
    return out


def hash_candidates(data: bytes) -> Tuple[List[str], List[str]]:
    """Short hashes in a binary's strings: (version-prefixed ones, bare ones), each sorted.
    A hash needs a digit and a letter, which leaves out words and plain numbers; game
    databases' md5 sums (32 digits) are longer than any short hash."""
    versioned, bare = set(), set()
    for mo in STRING_RE.finditer(data):
        s = mo.group().decode("ascii").strip()
        for regex, bucket in ((VERSIONED_RE, versioned), (BARE_RE, bare)):
            m = regex.match(s)
            if m:
                h = m.group(1)
                if re.search(r"[0-9]", h) and re.search(r"[a-f]", h):
                    bucket.add(h)
                break
    return sorted(versioned), sorted(bare)


def commit_from_binary(data: bytes) -> str:
    versioned, bare = hash_candidates(data)
    for found in (versioned, bare):
        if len(found) == 1:
            return "short:" + found[0]
        if len(found) > 1:
            return "pending:ambiguous"
    return "pending:no-hash"


def core_binary(zip_path: str) -> bytes:
    """The .so inside a buildbot zip (the largest member, normally its only one)."""
    with zipfile.ZipFile(zip_path) as z:
        members = [i for i in z.infolist() if i.filename.endswith(".so")] or z.infolist()
        if not members:
            raise ValueError("%s is empty" % zip_path)
        best = max(members, key=lambda i: i.file_size)
        return z.read(best)


def github_api(repo: str, path: str, timeout: float = 20.0):
    """GET https://api.github.com/repos/<owner>/<repo>/PATH for REPO (a github.com URL), as
    JSON; None for a REPO that is not one. GITHUB_TOKEN, when set, lifts the unauthenticated
    rate limit."""
    mo = re.match(r"^https://github\.com/([^/]+)/([^/]+?)(?:\.git)?$", repo)
    if not mo:
        return None
    url = "https://api.github.com/repos/%s/%s%s" % (mo.group(1), mo.group(2), path)
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "core-sources-script"}
    if os.environ.get("GITHUB_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GITHUB_TOKEN"]
    req = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.load(r)


def resolve_short(repo: str, short: str, timeout: float = 20.0) -> Optional[str]:
    """The full commit of SHORT in REPO (a github.com URL), from GitHub's API."""
    data = github_api(repo, "/commits/%s" % short, timeout)
    sha = data.get("sha", "") if isinstance(data, dict) else ""
    return sha if FULL_RE.match(sha) and sha.startswith(short) else None


LINE_PAGES = 60   # of 100 commits each: a branch's line this long back is not looked at


def commit_at(repo: str, branch: Optional[str], when: str, timeout: float = 20.0) -> Optional[str]:
    """The head BRANCH (the repository's default branch when None) in REPO had at WHEN (ISO
    8601, UTC): the first commit no newer than WHEN on the branch's own line, its first
    parents back from the head. A merged branch's commits, second parents, are not on it."""
    if branch is None:
        info = github_api(repo, "", timeout)
        branch = info.get("default_branch") if isinstance(info, dict) else None
        if not branch:
            return None
    known: Dict[str, Tuple[str, Optional[str]]] = {}   # commit -> (date, first parent)
    sha: Optional[str] = branch
    for _ in range(LINE_PAGES):
        data = github_api(repo, "/commits?sha=%s&per_page=100" % urllib.parse.quote(sha, safe=""), timeout)
        if not isinstance(data, list) or not data:
            return None
        for c in data:
            parents = c.get("parents") or []
            known[c["sha"]] = (c["commit"]["committer"]["date"], parents[0]["sha"] if parents else None)
        if sha == branch:
            sha = data[0]["sha"]   # the head comes first
        while sha in known:
            date, parent = known[sha]
            if date <= when:   # both are UTC, YYYY-MM-DDTHH:MM:SSZ
                return sha if FULL_RE.match(sha) else None
            if parent is None:
                return None
            sha = parent
    return None


def compute(lock: Dict[str, Tuple[str, Optional[str]]], cache: str,
            old: Dict[str, Tuple[str, str, str]], resolve: bool = False,
            log=print, at: Optional[str] = None,
            at_cores: Optional[List[str]] = None) -> List[Tuple[str, str, str, str]]:
    rows = []
    buildbot = os.path.join(cache, "emulators", "buildbot")
    for core in sorted(LINUX_CORES):
        if core in LINUX_PINNED:
            continue   # pinned in its recipe (CU-PARITY03-4)
        repo, zip_name = LINUX_CORES[core]
        if zip_name is None:
            commit, source = "pending:not-in-android-build", "-"
        elif zip_name not in lock:
            commit, source = "pending:not-in-lock", "-"
        else:
            sha = lock[zip_name][0]
            if sha == "bundled":
                commit, source = "pending:bundled", "%s@bundled" % zip_name
            else:
                source = "%s@%s" % (zip_name, sha)
                path = os.path.join(buildbot, sha)
                if not os.path.isfile(path):
                    commit = "pending:not-in-cache"
                else:
                    try:
                        commit = commit_from_binary(core_binary(path))
                    except (OSError, ValueError, zipfile.BadZipFile) as e:
                        log("%s: cannot read %s: %s" % (core, path, e))
                        commit = "pending:unreadable"
        prev = old.get(core)
        if commit.startswith("short:") and prev and prev[0] == repo and prev[2] == source \
                and FULL_RE.match(prev[1]) and prev[1].startswith(commit[len("short:"):]):
            commit = prev[1]
        elif commit.startswith("pending:") and prev and prev[0] == repo and FULL_RE.match(prev[1]) \
                and (prev[2] == source or prev[2].startswith(source + "~")):
            # Found by --at, or chosen by hand for a core Android does not build: kept while
            # the core's repository and Android's file stay the same.
            commit, source = prev[1], prev[2]
        if resolve and at and core in (at_cores or []) and zip_name is not None \
                and commit.startswith("pending:") and commit != "pending:bundled" and source != "-":
            try:
                full = commit_at(repo, NIGHTLY_BRANCHES.get(core), at)
            except (OSError, ValueError) as e:
                log("%s: cannot look up the commit at %s: %s" % (core, at, e))
                full = None
            if full:
                commit, source = full, "%s~at:%s" % (source.split("~", 1)[0], at)
        if resolve and commit.startswith("short:"):
            try:
                full = resolve_short(repo, commit[len("short:"):])
            except (OSError, ValueError) as e:
                log("%s: cannot resolve %s: %s" % (core, commit, e))
                full = None
            if full:
                commit = full
        rows.append((core, repo, commit, source))
    return rows


def render(rows: List[Tuple[str, str, str, str]]) -> str:
    width = [max(len(r[i]) for r in rows) for i in range(3)]
    lines = [HEADER.rstrip("\n")]
    for r in rows:
        lines.append("  ".join([r[0].ljust(width[0]), r[1].ljust(width[1]), r[2].ljust(width[2]), r[3]]))
    return "\n".join(lines) + "\n"


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--lock", default=LOCK, help="mods/retroarch-cores.lock")
    ap.add_argument("--cache", default=os.environ.get("THIMSY_CACHE", CACHE),
                    help="the build's cache (default work/cache)")
    ap.add_argument("--out", default=OUT, help="the file to write")
    ap.add_argument("--resolve", action="store_true", help="look short hashes up on GitHub (network)")
    ap.add_argument("--at", metavar="TIME",
                    help="with --resolve: for a --core not in the cache, the newest commit of its "
                         "branch at TIME (the nightly's build hour, ISO 8601 UTC)")
    ap.add_argument("--core", action="append", default=[], metavar="NAME",
                    help="a core --at looks up (repeatable)")
    ap.add_argument("--dry-run", action="store_true", help="print the file instead of writing it")
    args = ap.parse_args(argv)
    if args.at and not (args.resolve and args.core):
        ap.error("--at needs --resolve and at least one --core")
    if not re.match(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$", args.at or "2000-01-01T00:00:00Z"):
        ap.error("--at takes a UTC time as YYYY-MM-DDTHH:MM:SSZ")
    unknown = [c for c in args.core if c not in LINUX_CORES]
    if unknown:
        ap.error("unknown core(s): %s" % " ".join(unknown))
    try:
        lock = read_lock(args.lock)
    except OSError as e:
        print("core_sources: %s" % e, file=sys.stderr)
        return 1
    rows = compute(lock, args.cache, read_src_lock(args.out), resolve=args.resolve,
                   log=lambda m: print("core_sources: " + m, file=sys.stderr),
                   at=args.at, at_cores=args.core)
    text = render(rows)
    if args.dry_run:
        sys.stdout.write(text)
    else:
        tmp = args.out + ".partial"
        with open(tmp, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        os.replace(tmp, args.out)
    done = sum(1 for r in rows if FULL_RE.match(r[2]))
    short = sum(1 for r in rows if r[2].startswith("short:"))
    print("core_sources: %d cores: %d full commits, %d short hashes, %d pending%s"
          % (len(rows), done, short, len(rows) - done - short,
             "" if args.dry_run else "; wrote " + args.out), file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
