#!/usr/bin/env python3
"""Writes dolphin-build-manifest.json for tools/dolphin/build.sh: every source
revision, patch, tool, the APK's package, versions and signer, and the output
hashes, so a build can be checked and redone.

Usage: manifest.py OUT_JSON SRC HERE OUTDIR REPO COMMIT THIMSY_BUILD VARIANT BADGING CERTS [SKIPPED...]
(BADGING: aapt2 dump badging of the APK; CERTS: apksigner verify --print-certs;
SKIPPED: the submodules build.sh does not fetch.)"""
import hashlib
import json
import os
import re
import subprocess
import sys


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def git(*args):
    return subprocess.run(["git", *args], capture_output=True, text=True, check=True).stdout.strip()


def tool_version(cmd):
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True)
        return (proc.stdout + proc.stderr).strip().splitlines()[0]
    except (OSError, IndexError):
        return None


def badging(text):
    """The package, versions, SDK levels and ABIs from aapt2 dump badging."""
    pkg = re.search(r"^package: name='([^']*)' versionCode='(\d+)' versionName='([^']*)'", text, re.M)
    sdk = re.search(r"^(?:minSdkVersion|sdkVersion):'(\d+)'", text, re.M)
    target = re.search(r"^targetSdkVersion:'(\d+)'", text, re.M)
    abis = re.search(r"^native-code: (.*)$", text, re.M)
    label = re.search(r"^application-label:'([^']*)'", text, re.M)
    return {
        "package": pkg.group(1),
        "versionCode": int(pkg.group(2)),
        "versionName": pkg.group(3),
        "label": label.group(1) if label else None,
        "minSdk": int(sdk.group(1)) if sdk else None,
        "targetSdk": int(target.group(1)) if target else None,
        "abis": re.findall(r"'([^']+)'", abis.group(1)) if abis else [],
    }


def signers(text):
    """[{dn, sha256}] from apksigner verify --print-certs, whose lines start "Signer #1: " or, when
    one scheme signs, "V2 Signer: "."""
    out = []
    for m in re.finditer(r"^(.*?Signer\b[^:]*):? certificate DN: (.*)$", text, re.M):
        digest = re.search(rf"^{re.escape(m.group(1))}:? certificate SHA-256 digest: ([0-9a-f]+)$", text, re.M)
        signer = {"dn": m.group(2).strip(), "sha256": digest.group(1) if digest else None}
        if signer not in out:
            out.append(signer)
    return out


def submodules(text):
    """{path: commit} from git submodule status --recursive: " <commit> <path> (<describe>)" a line, with "+"
    or "U" for the space when it is not at the recorded commit, "-" when it was not fetched (left out). The
    first line's space may be gone (git() strips what git says)."""
    found = {}
    for line in text.splitlines():
        m = re.match(r"[ +U]?([0-9a-f]{40}) (.+?)(?: \([^()]*\))?$", line)
        if m:
            found[m.group(2)] = m.group(1)
        elif not line.startswith("-"):
            raise ValueError(f"git submodule status: {line!r}")
    return found


def fetched_libraries(src):
    """What Dolphin's CMake would fetch while it configures (dolphin_fetchcontent_declare in
    Externals/*/CMakeLists.txt; build.sh fetches each first): {name: {repository, commit, patched}},
    patched being the patch its PATCH_COMMAND applies, or None."""
    fetched = {}
    externals = os.path.join(src, "Externals")
    for folder in sorted(os.listdir(externals)) if os.path.isdir(externals) else []:
        path = os.path.join(externals, folder, "CMakeLists.txt")
        if not os.path.isfile(path):
            continue
        text = open(path, encoding="utf-8").read()
        m = re.search(r"^dolphin_fetchcontent_declare\(\s*(\w+)", text, re.M)
        if not m:
            continue
        patch = re.search(r"^\s*PATCH_COMMAND .* apply \$\{CMAKE_CURRENT_LIST_DIR\}/(\S+)$", text, re.M)
        fetched[m.group(1)] = {
            "repository": re.search(r"^\s*GIT_REPOSITORY (\S+)$", text, re.M).group(1),
            "commit": re.search(r"^\s*GIT_TAG ([0-9a-f]{40})$", text, re.M).group(1),
            "patched": f"Externals/{folder}/{patch.group(1)}" if patch else None,
        }
    return fetched


def main():
    out, src, here, outdir, repo, commit, build, variant, badging_file, certs_file, *skipped = sys.argv[1:]
    app = os.path.join(src, "Source/Android")
    gradle = open(os.path.join(app, "app/build.gradle.kts"), encoding="utf-8").read()
    wrapper = open(os.path.join(app, "gradle/wrapper/gradle-wrapper.properties"), encoding="utf-8").read()
    versions = open(os.path.join(app, "gradle/libs.versions.toml"), encoding="utf-8").read()
    patches = []
    for line in open(os.path.join(here, "patches/series"), encoding="utf-8"):
        if line.strip() and not line.startswith("#"):
            name, source = line.split(None, 1)
            patches.append({"file": name, "sha256": sha256(os.path.join(here, "patches", name)),
                            "source": source.strip()})
    fetched = fetched_libraries(src)
    apk = badging(open(badging_file, encoding="utf-8").read())
    cmake = os.environ.get("ANDROID_CMAKE", "")
    manifest = {
        "dolphin": {
            "repository": repo,
            "commit": commit,
            "commit_date": git("-C", src, "show", "-s", "--format=%cI", commit),
            "describe": git("-C", src, "describe", "--always", "--long"),
            "variant": variant,
            "thimsy_build": int(build),
            **apk,
            "signers": signers(open(certs_file, encoding="utf-8").read()),
        },
        "patches": patches,
        "submodules": submodules(git("-C", src, "submodule", "status", "--recursive")),
        "submodules_skipped": skipped,
        "fetched": fetched,
        "toolchain": {
            "compileSdk": int(re.search(r"compileSdk = (\d+)", gradle).group(1)),
            "ndk": re.search(r'ndkVersion = "(.*?)"', gradle).group(1),
            "ndk_used": os.path.basename(os.environ.get("ANDROID_NDK", "")) or None,
            "cmake_used": tool_version([os.path.join(cmake, "bin", "cmake"), "--version"]) if cmake else None,
            "build_tools_used": os.path.basename(os.environ.get("ANDROID_BUILD_TOOLS", "")) or None,
            "agp": re.search(r'^agp = "(.*?)"', versions, re.M).group(1),
            "kotlin": re.search(r'^kotlin = "(.*?)"', versions, re.M).group(1),
            "gradle": re.search(r"gradle-([\d.]+)-", wrapper).group(1),
            "java": tool_version(["java", "-version"]),
            "build_image": "tools/dolphin/Dockerfile (ubuntu:24.04, linux/amd64)",
        },
        "outputs": {name: sha256(os.path.join(outdir, name))
                    for name in sorted(os.listdir(outdir))
                    if name.startswith(os.environ.get("DOLPHIN_NAME", "")) and name.endswith((".apk", ".tar.xz"))},
    }
    with open(out, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main()
