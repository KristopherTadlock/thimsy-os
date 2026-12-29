#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks the external tree's package recipes (IMPLEMENTATION.md D.4, test_packages).

Usage:
  lint_packages.py [--strict] [--buildroot DIR] [-q]
  lint_packages.py --sync-cores      write each core's _VERSION from the source lock

For every package directory under package/ and gpl/package/ that has a Config.in:
- the Config.in is sourced from its Config.in menu (package/Config.in or
  gpl/package/Config.in) and defines BR2_PACKAGE_<NAME>;
- <pkg>.mk exists, starts with Buildroot's header block naming the package, sets
  only variables of its own prefix (<NAME>_...) apart from a few shared ones,
  sets no variable twice (make would take the last value, and this tool and its tests
  read the first; the branches of an ifeq are apart),
  sets _VERSION, _SITE, _LICENSE and _LICENSE_FILES (a package with _REDISTRIBUTE = NO
  may leave _LICENSE_FILES out until its archive is read: pending), names its own
  _VERSION in a $(call github,...) site, and ends with one
  $(eval $(<infrastructure>)) line of a known infrastructure; it includes no other
  makefile (Buildroot names the package after the folder of the last makefile read,
  pkg-utils.mk's pkgdir: read another file with $(eval $(file <FILE)); BUILD-14), and
  its _LICENSE and _LICENSE_FILES have no apostrophe (legal-info writes them inside
  single quotes, pkg-utils.mk's legal-manifest);
- <pkg>.hash exists, except for a local site and for the tarballs linux/build.sh
  writes (sites under $(THIMSY_SRC_DIR), whose hash files build.sh writes too),
  and every line of it is a comment or "<algo> <hex> <file>" with a hex length
  that fits the algorithm; it names no file outside the package's own folders, and no
  file twice with different hashes.
A folder with a <pkg>.mk and no Config.in is an error: no menu would show the package.
For the libretro cores (package/libretro-*): the _VERSION equals the commit of
mods/retroarch-cores.src.lock for the core, and the _SITE names the lock's
repository (decision I10); a core pinned to a commit has a .hash file with a
line (a hash or a placeholder) for the tarball Buildroot makes of that commit,
<pkg>-<commit>.tar.gz, or <pkg>-<commit>-git4.tar.gz for a git site (BUILD-2);
and package/libretro/build-files.tsv (tools/core_build_files.py), read at that
commit, has the folder, the makefile or CMakeLists.txt and the licence files the
recipe names.
For thimsy-data: package/thimsy-data/assets.list equals what
tools/assets_allowlist.py generates from ASSETS.md, it keeps everything (OA-64 A45:
no licence gate), and every original ASSETS.md records a replacement for
(assets_allowlist.py's REPLACED) is denied by it.
For the tarball packages built from the repository (libthimsy, thimsy-nano), the
licence files exist in the repository's folder.

Some findings are "pending", not errors: work that waits on something outside
this step, reported every run until it is done. A core whose _VERSION is TODO or
whose lock entry is not a full commit, a source lock that does not exist yet, a
.hash file with no hash yet (they need a download), a licence file the recipe
names in a TODO. --strict makes pending findings fail too.

With --buildroot DIR (a Buildroot tree at the pinned version), Buildroot's own
utils/check-package runs on every recipe too.

Exit status: 0 no errors (pending allowed unless --strict), 1 errors, 2 usage.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple

LINUX = Path(__file__).resolve().parent.parent
REPO = LINUX.parent

INFRAS = {
    "generic-package", "cmake-package", "autotools-package", "meson-package",
    "python-package", "libretro-core-package", "libretro-cmake-core-package",
    "golang-package",
}
# <PKG>_... names pkg-generic.mk's inner-generic-package assigns itself, over the recipe's value.
BUILDROOT_OWN_VARS = {"NAME", "RAWNAME", "PKGDIR", "BASENAME", "BASENAME_RAW", "DIR", "SRCDIR", "DL_DIR", "TYPE"}
# Variables a recipe may set that are not its own: hooks lists and the cores'
# shared list (package/libretro/libretro.mk).
SHARED_VARS = {"TARGET_FINALIZE_HOOKS", "ROOTFS_PRE_CMD_HOOKS", "LIBRETRO_CORE_NAMES"}
# A Buildroot package's variables one recipe of this tree may append to, by package: ldacbt builds
# Buildroot's bluez-alsa with LDAC, which its recipe has no option for (AUDIO-BT, CU-AUDIO-BT).
OTHER_PACKAGE_VARS = {"ldacbt": {"BLUEZ_ALSA_DEPENDENCIES", "BLUEZ_ALSA_CONF_OPTS"}}
HASH_LENGTHS = {"md5": 32, "sha1": 40, "sha224": 56, "sha256": 64, "sha384": 96, "sha512": 128}
# Packages built from the repository's own folders (E.1): package -> folder.
REPO_TARBALLS = {"libthimsy": "libthimsy", "thimsy-nano": "nano", "thimsy-nano-ffi": "rust"}

HEADER_SEP = "#" * 80
ASSIGN_RE = re.compile(r"^([A-Za-z0-9_.-]+)\s*(\+=|\?=|:=|=)\s*(.*)$")
DEFINE_RE = re.compile(r"^define\s+([A-Za-z0-9_.-]+)\s*$")
EVAL_RE = re.compile(r"^\$\(eval \$\(([a-z0-9-]+)\)\)$")
CONFIG_RE = re.compile(r"^\s*(?:menu)?config\s+(BR2_[A-Za-z0-9_]+)\s*$")
SOURCE_RE = re.compile(r'^\s*source\s+"\$BR2_EXTERNAL_THIMSY_PATH/([^"]+)"\s*$')
GITHUB_RE = re.compile(r"^\$\(call github,([^,]+),([^,]+),")
FULL_COMMIT_RE = re.compile(r"^[0-9a-f]{40}$")
# Cores the Android build does not have, pinned in their recipe to an upstream release tag's commit
# instead of mods/retroarch-cores.src.lock (an exception to decision I10, CU-PARITY03-4);
# scripts/core_sources.py writes no line for them (its LINUX_PINNED, kept equal by test_packages).
LINUX_PINNED_CORES = {"melondsds"}
# A hash file's line for a file whose hash waits for its first download (pin_hashes.py fills it).
PLACEHOLDER_RE = re.compile(r"^#\s*sha256\s+<hash>\s+(\S+)\s*$", re.M)
# A makefile include (GNU make's include, -include, sinclude).
INCLUDE_RE = re.compile(r"^\s*(?:-|s)?include\s")


class Report:
    def __init__(self) -> None:
        self.errors: List[str] = []
        self.pending: List[str] = []
        self.notes: List[str] = []

    def error(self, msg: str) -> None:
        self.errors.append(msg)

    def wait(self, msg: str) -> None:
        self.pending.append(msg)


class Recipe:
    """The variables a .mk file sets (first value of each, and every value in values), its
    defines and its eval line; replaced holds the lines that set a variable again outside an
    ifeq, where make drops the value vars has."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self.lines = path.read_text(encoding="utf-8").split("\n")
        self.vars: Dict[str, str] = {}
        self.values: Dict[str, List[str]] = {}
        self.defines: List[str] = []
        self.evals: List[str] = []
        self.assigned: List[Tuple[int, str]] = []
        self.replaced: List[Tuple[int, str]] = []
        in_define = 0
        in_if = 0
        joined: List[Tuple[int, str]] = []
        buf, start = "", 0
        for n, raw in enumerate(self.lines, 1):
            if buf:
                buf += " " + raw.strip()
            else:
                buf, start = raw, n
            if buf.endswith("\\"):
                buf = buf[:-1].rstrip()
                continue
            joined.append((start, buf))
            buf = ""
        for n, line in joined:
            s = line.strip()
            if in_define:
                if s == "endef":
                    in_define -= 1
                elif DEFINE_RE.match(s):
                    in_define += 1
                continue
            mo = DEFINE_RE.match(s)
            if mo:
                self.defines.append(mo.group(1))
                in_define = 1
                continue
            if s.startswith(("ifeq", "ifneq", "ifdef", "ifndef")):
                in_if += 1
            elif s.startswith("endif"):
                in_if -= 1
            if not s or s.startswith("#") or s.startswith(("ifeq", "ifneq", "ifdef", "ifndef", "else", "endif")):
                continue
            mo = EVAL_RE.match(s)
            if mo:
                self.evals.append(mo.group(1))
                continue
            mo = ASSIGN_RE.match(s)
            if mo:
                name, value = mo.group(1), re.sub(r"\s+", " ", mo.group(3)).strip()
                self.assigned.append((n, name))
                if name in self.vars and in_if == 0 and mo.group(2) in ("=", ":="):
                    self.replaced.append((n, name))
                self.vars.setdefault(name, value)
                self.values.setdefault(name, []).append(value)


def package_dirs(linux: Path) -> List[Path]:
    out = []
    for base in (linux / "package", linux / "gpl" / "package"):
        if base.is_dir():
            out.extend(sorted(p for p in base.iterdir() if (p / "Config.in").is_file()))
    return out


def prefix_of(name: str) -> str:
    return name.upper().replace("-", "_")


def sourced(linux: Path, menu: Path) -> List[str]:
    if not menu.is_file():
        return []
    out = []
    for line in menu.read_text(encoding="utf-8").splitlines():
        mo = SOURCE_RE.match(line)
        if mo:
            out.append(mo.group(1))
    return out


def check_header(rep: Report, rel: str, recipe: Recipe, name: str) -> None:
    want = [HEADER_SEP, "#", "# " + name, "#", HEADER_SEP, ""]
    if recipe.lines[:6] != want:
        rep.error("%s: must start with Buildroot's header block naming %s" % (rel, name))


def hash_files(d: Path, name: str) -> List[Path]:
    """A package's hash files: <pkg>.hash, or one <version>/<pkg>.hash for each version the
    recipe can pick. Buildroot reads a version folder's file in place of the package
    folder's (CU-W40-A4-2; to confirm in the pinned tree, G10)."""
    versioned = sorted(p for p in d.glob("*/%s.hash" % name) if p.is_file())
    top = d / (name + ".hash")
    return versioned + ([top] if top.is_file() else [])


def inside(name: str) -> bool:
    """Whether a file NAME of a recipe or hash file stays in the folder it is looked up in."""
    return not name.startswith("/") and ".." not in name.split("/")


def check_hash_file(rep: Report, rel: str, path: Path) -> int:
    """The number of hash lines; errors for malformed ones."""
    count = 0
    seen: Dict[Tuple[str, str], str] = {}
    text = path.read_text(encoding="utf-8")
    for name in PLACEHOLDER_RE.findall(text):
        if not inside(name):
            rep.error("%s: %s is outside the package's folders" % (rel, name))
    for n, raw in enumerate(text.splitlines(), 1):
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        parts = s.split()
        if len(parts) != 3 or parts[0] not in HASH_LENGTHS:
            rep.error("%s:%d: not '<algo> <hex> <file>' (algo one of %s)"
                      % (rel, n, ", ".join(sorted(HASH_LENGTHS))))
            continue
        if not re.match(r"^[0-9a-f]+$", parts[1]) or len(parts[1]) != HASH_LENGTHS[parts[0]]:
            rep.error("%s:%d: %s hash must be %d lowercase hex digits"
                      % (rel, n, parts[0], HASH_LENGTHS[parts[0]]))
            continue
        if not inside(parts[2]):
            rep.error("%s:%d: %s is outside the package's folders" % (rel, n, parts[2]))
        if seen.setdefault((parts[0], parts[2]), parts[1]) != parts[1]:
            rep.error("%s:%d: a second, different %s for %s" % (rel, n, parts[0], parts[2]))
        count += 1
    return count


def read_src_lock(path: Path) -> Dict[str, Tuple[str, str]]:
    """core -> (repository, commit); ValueError for a line that has neither or a core twice."""
    out: Dict[str, Tuple[str, str]] = {}
    for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        parts = s.split()
        if len(parts) < 3:
            raise ValueError("%s:%d: not '<core> <repository> <commit> ...'" % (path.name, n))
        if parts[0] in out:
            raise ValueError("%s:%d: a second line for %s" % (path.name, n, parts[0]))
        out[parts[0]] = (parts[1], parts[2])
    return out


def site_repository(site: str) -> Optional[str]:
    """https://github.com/<owner>/<repo> for a github macro or a .git URL."""
    mo = GITHUB_RE.match(site)
    if mo:
        return "https://github.com/%s/%s" % (mo.group(1).strip(), mo.group(2).strip())
    mo = re.match(r"^(https://github\.com/[^/\s]+/[^/\s]+?)(?:\.git)?/?$", site)
    return mo.group(1) if mo else None


CORE_BUILD_FILES = "package/libretro/build-files.tsv"


def read_build_files(path: Path) -> Dict[str, Tuple[str, str, List[str], List[str]]]:
    """package/libretro/build-files.tsv: core -> (commit, folder, build files, licence files)."""
    out: Dict[str, Tuple[str, str, List[str], List[str]]] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            core, commit, folder, build, licences = line.split("\t")
            out[core] = (commit, folder, [f for f in build.split() if f != "-"],
                         [f for f in licences.split() if f != "-"])
    return out


def check_core_build(rep: Report, rel_mk: str, core: str, prefix: str, recipe: Recipe,
                     known: Dict[str, Tuple[str, str, List[str], List[str]]]) -> None:
    """The recipe against what its pinned commit has (tools/core_build_files.py recorded it): a
    recipe that runs a makefile the commit lacks stops the first real build."""
    again = "run tools/core_build_files.py"
    if core not in known:
        rep.error("%s: core %s has no line in %s: %s" % (rel_mk, core, CORE_BUILD_FILES, again))
        return
    commit, folder, build, licences = known[core]
    here = recipe.vars.get(prefix + "_SUBDIR", "") or "."
    if commit != recipe.vars.get(prefix + "_VERSION") or folder != here:
        rep.error("%s: %s records %s at %s, not this recipe's folder and commit: %s"
                  % (rel_mk, CORE_BUILD_FILES, folder, commit, again))
        return
    cmake = "libretro-cmake-core-package" in recipe.evals
    want = "CMakeLists.txt" if cmake else recipe.vars.get(prefix + "_MAKEFILE", "Makefile")
    if want not in build:
        rep.error("%s: %s has no %s at %s (it has: %s)"
                  % (rel_mk, folder, want, commit, " ".join(build) or "no build file"))
    for f in recipe.vars.get(prefix + "_LICENSE_FILES", "").split():
        if f not in licences:
            rep.error("%s: licence file %s is not in the source at %s" % (rel_mk, f, commit))


def core_name(pkg: str, recipe: Recipe) -> str:
    prefix = prefix_of(pkg)
    return recipe.vars.get(prefix + "_CORE") or pkg[len("libretro-"):].replace("-", "_")


def lint(linux: Path = LINUX, repo: Optional[Path] = REPO, rep: Optional[Report] = None) -> Report:
    rep = rep or Report()
    dirs = package_dirs(linux)
    srcs = set(sourced(linux, linux / "package" / "Config.in")) | \
        set(sourced(linux, linux / "gpl" / "package" / "Config.in"))
    top = sourced(linux, linux / "Config.in")
    for menu in ("package/Config.in", "gpl/package/Config.in"):
        if (linux / menu).is_file() and menu not in top:
            rep.error("Config.in does not source %s" % menu)
    src_lock_path = repo / "mods" / "retroarch-cores.src.lock" if repo else None
    src_lock: Optional[Dict[str, Tuple[str, str]]] = None
    build_files = read_build_files(linux / CORE_BUILD_FILES) if (linux / CORE_BUILD_FILES).is_file() else None
    if src_lock_path is not None and src_lock_path.is_file():
        try:
            src_lock = read_src_lock(src_lock_path)
        except ValueError as e:
            rep.error("mods/%s" % e)
            src_lock = {}

    for mk in sorted(linux.glob("package/*/*.mk")) + sorted(linux.glob("gpl/package/*/*.mk")):
        if mk.stem == mk.parent.name and mk.stem != "libretro" and not (mk.parent / "Config.in").is_file():
            rep.error("%s: no Config.in beside it, so no menu has the package"
                      % mk.relative_to(linux).as_posix())
    if not (linux / "package" / "libretro" / "libretro.mk").is_file():
        rep.error("package/libretro/libretro.mk (the cores' shared recipe) is missing")

    cores_pending = []
    for d in dirs:
        name = d.name
        base = d.parent.relative_to(linux).as_posix()
        rel_cfg = "%s/%s/Config.in" % (base, name)
        prefix = prefix_of(name)
        if rel_cfg not in srcs:
            rep.error("%s is not sourced from %s/Config.in" % (rel_cfg, base))
        symbols = {mo.group(1) for line in (d / "Config.in").read_text(encoding="utf-8").splitlines()
                   for mo in [CONFIG_RE.match(line)] if mo}
        if "BR2_PACKAGE_" + prefix not in symbols:
            rep.error("%s does not define BR2_PACKAGE_%s" % (rel_cfg, prefix))
        mk = d / (name + ".mk")
        rel_mk = "%s/%s/%s.mk" % (base, name, name)
        if not mk.is_file():
            rep.error("%s is missing" % rel_mk)
            continue
        recipe = Recipe(mk)
        check_header(rep, rel_mk, recipe, name)
        allowed = SHARED_VARS | OTHER_PACKAGE_VARS.get(name, set())
        for n, var in recipe.assigned:
            if var not in allowed and not var.startswith(prefix + "_"):
                rep.error("%s:%d: %s is not %s_..." % (rel_mk, n, var, prefix))
            elif var.startswith(prefix + "_") and var[len(prefix) + 1:] in BUILDROOT_OWN_VARS:
                rep.error("%s:%d: %s is Buildroot's own (inner-generic-package sets it), so the recipe reads "
                          "Buildroot's value (CU-FIRST-IMAGE-9)" % (rel_mk, n, var))
        for n, var in recipe.replaced:
            rep.error("%s:%d: %s is set a second time; make takes this value, not the first" % (rel_mk, n, var))
        for f in recipe.vars.get(prefix + "_LICENSE_FILES", "").split():
            if not inside(f):
                rep.error("%s: licence file %s is outside the source" % (rel_mk, f))
        for define in recipe.defines:
            if define not in SHARED_VARS and not define.startswith(prefix + "_"):
                rep.error("%s: define %s is not %s_..." % (rel_mk, define, prefix))
        if len(recipe.evals) != 1 or recipe.evals[0] not in INFRAS:
            rep.error("%s: needs exactly one $(eval $(<infrastructure>)) line of %s"
                      % (rel_mk, ", ".join(sorted(INFRAS))))
        else:
            last = [l.strip() for l in recipe.lines if l.strip()]
            if not last or not EVAL_RE.match(last[-1]):
                rep.error("%s: the $(eval ...) line must be the last one" % rel_mk)
        for n, raw in enumerate(recipe.lines, 1):
            if INCLUDE_RE.match(raw):
                rep.error("%s:%d: includes a makefile: Buildroot would name the package after that "
                          "file's folder (pkg-utils.mk's pkgdir); read it with $(eval $(file <FILE)) "
                          "(BUILD-14)" % (rel_mk, n))
        for field in ("LICENSE", "LICENSE_FILES"):
            for value in recipe.values.get("%s_%s" % (prefix, field), []):
                if "'" in value:
                    rep.error("%s: %s_%s has an apostrophe, which ends legal-info's single-quoted "
                              "echo (pkg-utils.mk's legal-manifest)" % (rel_mk, prefix, field))
        for field in ("VERSION", "SITE", "LICENSE", "LICENSE_FILES"):
            if not recipe.vars.get("%s_%s" % (prefix, field)):
                if field == "LICENSE_FILES" and recipe.vars.get(prefix + "_REDISTRIBUTE") == "NO":
                    # A closed binary legal-info does not redistribute: its
                    # licence file is named once its archive has been looked at. A name for a
                    # file the archive lacks would stop --publish's legal-info, so until then the
                    # variable is left out and the package is pending, not wrong.
                    rep.wait("%s: %s_LICENSE_FILES is not set yet (_REDISTRIBUTE = NO)" % (rel_mk, prefix))
                    continue
                rep.error("%s: %s_%s is not set" % (rel_mk, prefix, field))

        # Buildroot names the download after _VERSION, whatever the site asks GitHub for. A commit
        # written out in the site would stay behind when the pin moves, and --fetch would pin the
        # old source's hash under the new name.
        for value in recipe.values.get(prefix + "_SITE", []):
            mo = GITHUB_RE.match(value)
            if mo and "$(%s_VERSION)" % prefix not in value[mo.end():]:
                rep.error("%s: _SITE's $(call github,...) must ask for $(%s_VERSION), the version the "
                          "download is named after" % (rel_mk, prefix))

        version = recipe.vars.get(prefix + "_VERSION", "")
        site = recipe.vars.get(prefix + "_SITE", "")
        method = recipe.vars.get(prefix + "_SITE_METHOD", "")
        is_core = name.startswith("libretro-")
        is_repo_tarball = "$(THIMSY_SRC_DIR)" in site
        # An upstream package that also takes a build.sh tarball as an extra
        # download (yabasanshiro2's fork): legal-info saves that tarball as
        # corresponding source, and build.sh writes the package's hash file
        # (the tarball's per-commit hash, then extra-downloads.hash's lines),
        # so there is no .hash here either.
        is_buildsh_extra = "$(THIMSY_GIT_SHA)" in recipe.vars.get(
            prefix + "_EXTRA_DOWNLOADS", "")
        if is_repo_tarball and version != "$(THIMSY_GIT_SHA)":
            rep.error("%s: a build.sh tarball package's _VERSION must be $(THIMSY_GIT_SHA)" % rel_mk)
        if method == "local" and "$(BR2_EXTERNAL_THIMSY_PATH)" in site and "$(THIMSY_GIT_SHA)" not in version:
            rep.error("%s: a local site in this tree needs a _VERSION of $(THIMSY_GIT_SHA), so each "
                      "commit builds again (Buildroot syncs a local site once per version)" % rel_mk)
        if is_repo_tarball and method != "file":
            rep.error("%s: a build.sh tarball package needs _SITE_METHOD = file (legal-info "
                      "saves no source for a local site)" % rel_mk)

        hashes = hash_files(d, name)
        if method == "local" or is_repo_tarball or is_buildsh_extra:
            if hashes:
                rep.error("%s: a %s package takes no .hash file here"
                          % (rel_mk, "local" if method == "local" else "build.sh tarball"))
        elif not hashes:
            if is_core and "TODO" in version:
                pass  # reported with the core's commit below
            else:
                rep.error("%s/%s/%s.hash is missing" % (base, name, name))
        else:
            versions = set(recipe.values.get(prefix + "_VERSION", []))
            in_folders = [p for p in hashes if p.parent != d]
            if in_folders and (d / (name + ".hash")).is_file():
                rep.error("%s/%s/%s.hash: Buildroot does not read it beside version folders' "
                          "hash files; keep one or the other" % (base, name, name))
            for p in in_folders:
                if p.parent.name not in versions:
                    rep.error("%s/%s/%s/%s.hash: %s is not a %s_VERSION of the recipe"
                              % (base, name, p.parent.name, name, p.parent.name, prefix))
            for p in hashes:
                rel = p.relative_to(d.parent).as_posix()
                shown = p.relative_to(d).as_posix()
                placeholders = PLACEHOLDER_RE.findall(p.read_text(encoding="utf-8"))
                if check_hash_file(rep, "%s/%s" % (base, rel), p) == 0:
                    rep.wait("%s: %s has no hash yet (needs the first download)" % (name, shown))
                elif placeholders:
                    rep.wait("%s: %s has no hash yet for %s (needs the first download)"
                             % (name, shown, ", ".join(placeholders)))
        # A build.sh tarball package's other downloads (build.sh appends these lines).
        extra = d / "extra-downloads.hash"
        if extra.is_file():
            if not (is_repo_tarball or is_buildsh_extra):
                rep.error("%s/%s/extra-downloads.hash: only build.sh tarball packages take one"
                          % (base, name))
            elif check_hash_file(rep, "%s/%s/extra-downloads.hash" % (base, name), extra) == 0:
                rep.error("%s/%s/extra-downloads.hash has no hash" % (base, name))
        elif is_buildsh_extra and not is_repo_tarball:
            # build.sh's generated hash file holds only the tarball's hash;
            # the upstream downloads' pinned lines belong in this file.
            rep.error("%s/%s/extra-downloads.hash is missing (the pinned "
                      "downloads' hashes for build.sh's hash file)" % (base, name))

        if is_core and FULL_COMMIT_RE.match(version) and hashes:
            want = "%s-%s%s.tar.gz" % (name, version, "-git4" if method == "git" else "")
            named = set()
            for p in hashes:
                text = p.read_text(encoding="utf-8")
                named.update(PLACEHOLDER_RE.findall(text))
                named.update(parts[2] for parts in (l.split() for l in text.splitlines())
                             if len(parts) == 3 and parts[0] in HASH_LENGTHS)
            if want not in named:
                rep.error("%s/%s/%s.hash has no line for %s, the download of _VERSION %s"
                          % (base, name, name, want, version))
        if is_core:
            core = core_name(name, recipe)
            repo_url = site_repository(site)
            if build_files is not None and FULL_COMMIT_RE.match(version):
                check_core_build(rep, rel_mk, core, prefix, recipe, build_files)
            if repo_url is None:
                rep.error("%s: _SITE must be a github site ($(call github,...) or a .git URL)" % rel_mk)
            if core in LINUX_PINNED_CORES:
                # Pinned in the recipe (CU-PARITY03-4); the source lock is not consulted.
                if "TODO" in version:
                    rep.wait("%s: _VERSION is TODO (Linux-pinned, CU-PARITY03-4)" % name)
                elif not FULL_COMMIT_RE.match(version):
                    rep.error("%s: _VERSION %s is not a full commit (a Linux-pinned core pins the "
                              "release tag's commit, CU-PARITY03-4)" % (rel_mk, version))
            elif src_lock is None:
                cores_pending.append(core)
            elif core not in src_lock:
                rep.error("%s: core %s has no line in mods/retroarch-cores.src.lock" % (rel_mk, core))
            else:
                lock_repo, lock_commit = src_lock[core]
                if repo_url and lock_repo.rstrip("/") != repo_url:
                    rep.error("%s: _SITE is %s but the source lock says %s" % (rel_mk, repo_url, lock_repo))
                if not FULL_COMMIT_RE.match(lock_commit):
                    rep.wait("%s: the source lock has %s, not a full commit" % (name, lock_commit))
                elif version != lock_commit:
                    if "TODO" in version:
                        rep.wait("%s: _VERSION is TODO; the lock has %s (lint_packages.py --sync-cores)"
                                 % (name, lock_commit))
                    else:
                        rep.error("%s: _VERSION %s is not the source lock's %s" % (rel_mk, version, lock_commit))
        elif "TODO" in version:
            rep.wait("%s: _VERSION is TODO" % name)

        if repo is not None and name in REPO_TARBALLS:
            folder = repo / REPO_TARBALLS[name]
            if folder.is_dir():
                for f in recipe.vars.get(prefix + "_LICENSE_FILES", "").split():
                    if not (folder / f).is_file():
                        rep.error("%s: licence file %s/%s does not exist" % (rel_mk, REPO_TARBALLS[name], f))
            if name == "thimsy-nano":
                # Decision I41: nano/'s Apache-2.0 LICENSE and its NOTICE of the other licences.
                listed = recipe.vars.get(prefix + "_LICENSE_FILES", "").split()
                for f in ("LICENSE", "NOTICE"):
                    if f not in listed:
                        rep.error("%s: _LICENSE_FILES must list nano/%s (decision I41)" % (rel_mk, f))

    if cores_pending:
        rep.wait("mods/retroarch-cores.src.lock does not exist yet (decision I10): %d cores have no "
                 "commit: %s" % (len(cores_pending), " ".join(sorted(cores_pending))))

    data = linux / "package" / "thimsy-data" / "assets.list"
    if (linux / "package" / "thimsy-data").is_dir():
        check_assets(rep, linux, repo, data)
    return rep


def check_assets(rep: Report, linux: Path, repo: Optional[Path], data: Path) -> None:
    sys.path.insert(0, str(linux / "tools"))
    try:
        import assets_allowlist as aa  # type: ignore
    finally:
        sys.path.pop(0)
    if not data.is_file():
        rep.error("package/thimsy-data/assets.list is missing (tools/assets_allowlist.py)")
        return
    try:
        entries = aa.read_list(data)
    except ValueError as e:
        rep.error(str(e))
        return
    if not any(e.action == "keep" for e in entries):
        rep.error("package/thimsy-data/assets.list keeps nothing")
    assets = (repo / "ASSETS.md") if repo else None
    bp = (repo / "nano" / "Android.bp") if repo else None
    if assets is None or not assets.is_file() or bp is None or not bp.is_file():
        rep.notes.append("ASSETS.md or nano/Android.bp not found: assets.list not regenerated")
        return
    try:
        fresh = aa.build(assets, bp)
    except (OSError, ValueError, ImportError) as e:
        rep.error("assets_allowlist.py failed: %s" % e)
        return
    if data.read_text(encoding="utf-8").replace("\r\n", "\n") != fresh:
        rep.error("package/thimsy-data/assets.list is stale: run tools/assets_allowlist.py")
        return
    # No licence gate (OA-64 A45): everything committed ships, so the list keeps every
    # file; only an original with a recorded replacement is denied, and every one is.
    al = aa.Allowlist(entries)
    if not any(e.action == "keep" and e.pattern == aa.EVERYTHING[0] for e in entries):
        rep.error("package/thimsy-data/assets.list does not keep everything (%s, OA-64 A45)"
                  % aa.EVERYTHING[0])
    mapper = aa.Mapper.from_blueprint(bp)
    rows = aa.read_assets(assets.read_text(encoding="utf-8"))
    zips: Dict[str, str] = {}
    for row in rows:
        for written in aa.row_paths(row, zips):
            inst = mapper.installed(written)
            if inst is None or aa.has_glob(inst) or aa.replaced_by(inst) is None:
                continue
            ok, _why = al.decide(inst)
            if ok:
                rep.error("assets.list would install %s, which ASSETS.md:%d says is replaced by %s"
                          % (inst, row.line_no, aa.replaced_by(inst)))


def check_package_tool(rep: Report, linux: Path, buildroot: Path) -> None:
    tool = buildroot / "utils" / "check-package"
    if not tool.is_file():
        rep.error("%s does not exist" % tool)
        return
    files = [str(p) for d in package_dirs(linux) for p in sorted(d.iterdir())
             if p.suffix in (".mk", ".hash", ".in") or p.name == "Config.in"]
    files.append(str(linux / "package" / "libretro" / "libretro.mk"))
    proc = subprocess.run([sys.executable, str(tool), "--br2-external"] + files,
                          cwd=str(linux), capture_output=True, text=True)
    before = len(rep.errors)
    for line in (proc.stdout + proc.stderr).splitlines():
        if line.strip() and not line.startswith(("0 lines processed", "lines processed", "warnings generated")) \
                and re.search(r":\d+:|: ", line) and "warnings generated" not in line:
            rep.error("check-package: %s" % line)
    if proc.returncode and len(rep.errors) == before:
        rep.error("check-package: exit status %d: %s"
                  % (proc.returncode, (proc.stdout + proc.stderr).strip() or "it said nothing"))


def sync_cores(linux: Path, repo: Path) -> int:
    path = repo / "mods" / "retroarch-cores.src.lock"
    if not path.is_file():
        print("lint_packages: %s does not exist (scripts/core_sources.py writes it)" % path, file=sys.stderr)
        return 1
    try:
        lock = read_src_lock(path)
    except ValueError as e:
        print("lint_packages: mods/%s" % e, file=sys.stderr)
        return 1
    changed = 0
    for d in package_dirs(linux):
        if not d.name.startswith("libretro-"):
            continue
        mk = d / (d.name + ".mk")
        recipe = Recipe(mk)
        core = core_name(d.name, recipe)
        if core in LINUX_PINNED_CORES:
            continue   # pinned in its recipe, never from the lock (CU-PARITY03-4)
        commit = lock.get(core, ("", ""))[1]
        if not FULL_COMMIT_RE.match(commit):
            continue
        prefix = prefix_of(d.name)
        text = mk.read_text(encoding="utf-8")
        new = re.sub(r"(?m)^%s_VERSION[ \t]*:?=.*$" % re.escape(prefix), "%s_VERSION = %s" % (prefix, commit), text)
        if new != text:
            with open(str(mk), "w", encoding="utf-8", newline="\n") as f:
                f.write(new)
            changed += 1
            print("%s: %s" % (d.name, commit))
    print("lint_packages: %d recipes updated" % changed)
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--linux", type=Path, default=LINUX, help="the linux/ tree (default: this one)")
    ap.add_argument("--repo", type=Path, default=REPO, help="the repository (ASSETS.md, mods/, nano/)")
    ap.add_argument("--strict", action="store_true", help="pending findings fail too")
    ap.add_argument("--buildroot", type=Path, help="also run that tree's utils/check-package")
    ap.add_argument("--sync-cores", action="store_true", help="write the cores' _VERSION from the lock")
    ap.add_argument("-q", "--quiet", action="store_true", help="print errors and the summary only")
    args = ap.parse_args(argv)
    if args.sync_cores:
        return sync_cores(args.linux, args.repo)
    rep = lint(args.linux, args.repo)
    if args.buildroot:
        check_package_tool(rep, args.linux, args.buildroot)
    if not args.quiet:
        for p in rep.pending:
            print("lint_packages: pending: %s" % p)
        for n in rep.notes:
            print("lint_packages: note: %s" % n)
    for e in rep.errors:
        print("lint_packages: error: %s" % e, file=sys.stderr)
    print("lint_packages: %d packages, %d errors, %d pending"
          % (len(package_dirs(args.linux)), len(rep.errors), len(rep.pending)))
    if rep.errors or (args.strict and rep.pending):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
