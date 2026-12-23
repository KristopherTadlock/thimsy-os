#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Records which build files each libretro core has at its pinned commit.

Usage:
  core_build_files.py [--gh] [-n]

For every libretro-* recipe with a full commit, asks GitHub for the names in the
folder the recipe builds in (_SUBDIR) at that commit and writes the build files
among them (makefiles, CMakeLists.txt) and the licence files the recipe names to
package/libretro/build-files.tsv, one line per core:

  core  commit  folder  build files  licence files found

lint_packages.py then holds each recipe to its line without a network: the
recorded commit is the recipe's, the makefile (or CMakeLists.txt) it runs is
there, and so is every licence file. A core whose folder does not exist gets "-"
for its files. Run this again after a pin moves (scripts/core_sources.py, then
lint_packages.py --sync-cores).

--gh asks through the gh program instead of Python's own HTTPS. -n prints the
file and writes nothing. Exit status: 0 done, 1 GitHub gave no answer for a core.
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import urllib.error
import urllib.parse
from pathlib import Path
from typing import List, Optional

TOOLS = Path(__file__).resolve().parent
LINUX = TOOLS.parent
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(LINUX.parent / "scripts"))

import lint_packages as lp  # noqa: E402

HEADER = """\
# The build files of each libretro core at its pinned commit, read from GitHub by
# tools/core_build_files.py; don't edit. lint_packages.py checks the recipes against it.
# Columns (tabs): core, commit, the folder the recipe builds in ("." for the top),
# the makefiles and CMakeLists.txt in it, the recipe's licence files found.
"""
BUILD_FILE_RE = re.compile(r"^(?:(?:GNU)?[Mm]akefile(?:\..*)?|CMakeLists\.txt)$")


class NoAnswer(Exception):
    pass


def ask(repo: str, path: str, gh: bool):
    """The JSON of repos/<owner>/<repo>PATH, or None for a 404."""
    if gh:
        run = subprocess.run(["gh", "api", "repos/" + repo.split("github.com/", 1)[1] + path],
                             stdin=subprocess.DEVNULL, capture_output=True, encoding="utf-8")
        if run.returncode == 0:
            return json.loads(run.stdout)
        if "HTTP 404" in run.stderr:
            return None
        raise NoAnswer(run.stderr.strip())
    import core_sources
    try:
        return core_sources.github_api(repo, path)
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return None
        raise NoAnswer(str(e)) from e
    except (OSError, ValueError) as e:
        raise NoAnswer(str(e)) from e


def names_at(repo: str, folder: str, commit: str, gh: bool) -> Optional[List[str]]:
    data = ask(repo, "/contents/%s?ref=%s" % (urllib.parse.quote(folder), commit), gh)
    return None if data is None else [f["name"] for f in data] if isinstance(data, list) else []


def line_for(d: Path, gh: bool) -> Optional[str]:
    recipe = lp.Recipe(d / (d.name + ".mk"))
    prefix = lp.prefix_of(d.name)
    commit = recipe.vars.get(prefix + "_VERSION", "")
    if not lp.FULL_COMMIT_RE.match(commit):
        return None
    repo = lp.site_repository(recipe.vars[prefix + "_SITE"])
    folder = recipe.vars.get(prefix + "_SUBDIR", "")
    listed = {folder: names_at(repo, folder, commit, gh)}
    build = sorted(n for n in listed[folder] or [] if BUILD_FILE_RE.match(n))
    found = []
    for f in recipe.vars.get(prefix + "_LICENSE_FILES", "").split():
        parent, _, name = f.rpartition("/")
        if parent not in listed:
            listed[parent] = names_at(repo, parent, commit, gh)
        if name in (listed[parent] or []):
            found.append(f)
    return "\t".join([lp.core_name(d.name, recipe), commit, folder or ".",
                      " ".join(build) or "-", " ".join(found) or "-"])


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--gh", action="store_true", help="ask through the gh program")
    ap.add_argument("-n", "--dry-run", action="store_true", help="print the file, write nothing")
    args = ap.parse_args(argv)
    lines = []
    for d in lp.package_dirs(LINUX):
        if not d.name.startswith("libretro-"):
            continue
        try:
            line = line_for(d, args.gh)
        except NoAnswer as e:
            print("core_build_files: %s: %s" % (d.name, e), file=sys.stderr)
            return 1
        if line:
            lines.append(line)
    text = HEADER + "\n".join(lines) + "\n"
    if args.dry_run:
        sys.stdout.write(text)
        return 0
    with open(str(LINUX / lp.CORE_BUILD_FILES), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("core_build_files: %d cores" % len(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
