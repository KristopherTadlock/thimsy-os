#!/usr/bin/env python3
"""Writes the -build-manifest.json for tools/yabasanshiro2/build.sh: every
source revision, patch, tool and output hash, so a build can be checked and
redone.

Usage: manifest.py OUT_JSON SRC HERE OUTDIR URL SHA256 THIMSY_BUILD ABI API CMAKE_DOWNLOADS SUBMODULE...
(SUBMODULE: "path url commit tag", as build.sh's SUBMODULES.)"""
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


def tool_version(cmd):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True)
        return (r.stdout + r.stderr).strip().splitlines()[0]
    except (OSError, IndexError):
        return None


def badging(apk):
    """The facts aapt2 reads from the APK's manifest."""
    sdk = os.environ.get("ANDROID_HOME", "")
    aapt2 = os.path.join(sdk, "build-tools", "36.0.0", "aapt2")
    out = subprocess.run([aapt2, "dump", "badging", apk], capture_output=True, text=True, check=True).stdout
    def one(pattern):
        m = re.search(pattern, out)
        return m.group(1) if m else None
    tree = subprocess.run([aapt2, "dump", "xmltree", "--file", "AndroidManifest.xml", apk],
                          capture_output=True, text=True, check=True).stdout
    activity = re.search(r'name\(0x01010003\)="org\.uoyabause\.android\.Yabause".*?(?=\n\s*E: activity|\Z)',
                         tree, re.S)
    certs = subprocess.run([os.path.join(sdk, "build-tools", "36.0.0", "apksigner"), "verify", "--print-certs", apk],
                           capture_output=True, text=True, check=True).stdout
    libs = subprocess.run(["unzip", "-Z1", apk], capture_output=True, text=True, check=True).stdout.split()
    return {
        "package": one(r"package: name='([^']*)'"),
        "versionCode": one(r"versionCode='([^']*)'"),
        "versionName": one(r"versionName='([^']*)'"),
        "minSdkVersion": one(r"minSdkVersion:'([^']*)'"),
        "targetSdkVersion": one(r"targetSdkVersion:'([^']*)'"),
        "native-code": one(r"native-code: (.*)"),
        "emulator_core": [l for l in libs if l.endswith("libyabause_native.so")],
        "launcher_activity": one(r"launchable-activity: name='([^']*)'"),
        "yabause_activity_has_view_filter": bool(activity and "android.intent.action.VIEW" in activity.group(0)),
        "signer_certificate_sha256": (re.search(r"certificate SHA-256 digest: ([0-9a-f]+)", certs) or [None, None])[1],
        "apk_signature_schemes_verified": re.findall(r"Verified using (v[\d.]+) scheme[^:]*: true", certs),
    }


def main():
    out, src, here, outdir, url, sha, build, abi, api, cmake_dl, *subs = sys.argv[1:]
    gradle = open(os.path.join(src, "yabause/src/android/app/build.gradle"), encoding="utf-8").read()
    root_gradle = open(os.path.join(src, "yabause/src/android/build.gradle"), encoding="utf-8").read()
    wrapper = open(os.path.join(src, "yabause/src/android/gradle/wrapper/gradle-wrapper.properties"),
                   encoding="utf-8").read()
    patches = []
    for line in open(os.path.join(here, "patches/series"), encoding="utf-8"):
        if line.strip() and not line.startswith("#"):
            name, reason = line.split(None, 1)
            patches.append({"file": name, "sha256": sha256(os.path.join(here, "patches", name)),
                            "reason": reason.strip()})
    name = os.environ["YABA_NAME"]
    apk = os.path.join(outdir, name + ".apk")
    manifest = {
        "yabasanshiro2": {
            "source_distribution": url,
            "source_distribution_sha256": sha,
            "licence": "GPL-2.0-or-later (source headers: version 2 or any later); LICENSE in the tree is the GPLv3 text, "
                       "yabause/COPYING.txt the GPLv2 text",
            "applicationId": re.search(r'applicationId "(.*?)"', gradle).group(1),
            "versionName": re.search(r"versionName '(.*?)'", gradle).group(1),
            "versionCode": int(re.search(r"versionCode (\d+)", gradle).group(1)),
            "variant": "release (minified, shrinkResources; the free build: no .pro suffix)",
            "abi": abi,
            "thimsy_build": int(build),
        },
        "patches": patches,
        "submodules": [{"path": p, "repository": u, "commit": c, "tag": t}
                       for p, u, c, t in (s.split() for s in subs)],
        "downloaded_by_the_projects_cmake": cmake_dl,
        "toolchain": {
            "compileSdk": int(re.search(r"compileSdkVersion (\d+)", gradle).group(1)),
            "buildTools": re.search(r"buildToolsVersion '(.*?)'", gradle).group(1),
            "agp": re.search(r"com.android.tools.build:gradle:([\d.]+)", root_gradle).group(1),
            "kotlin": re.search(r"kotlin-gradle-plugin:([\d.]+)", root_gradle).group(1),
            "gradle": re.search(r"gradle-([\d.]+)-", wrapper).group(1),
            "ndk_used": os.path.basename(os.environ.get("ANDROID_NDK", "")) or None,
            "native_platform": "android-" + api,
            "cmake": tool_version(["cmake", "--version"]),
            "java": tool_version(["java", "-version"]),
            "build_image": "tools/yabasanshiro2/Dockerfile (ubuntu:24.04, linux/amd64)",
        },
        "signing": "A THROWAWAY debug key generated inside the build container (CN=YabaSanshiro 2 Thimsy build "
                   "(throwaway debug key)); not this project's key. The owner can re-sign the APK with the "
                   "project key (apksigner), which changes its sha256 (mods/added-apps.txt pins it).",
        "gradle_wrapper": {
            "used": False,
            "jar_sha256": sha256(os.path.join(src, "yabause/src/android/gradle/wrapper/gradle-wrapper.jar")),
            "published_8_13_jar_sha256": "81a82aaea5abcc8ff68b3dfcb58b3c3c429378efd98e7433460610fecd7ae45f",
            "note": "the distribution's gradle-wrapper.jar is not the jar Gradle publishes for 8.13 "
                    "(https://services.gradle.org/distributions/gradle-8.13-wrapper.jar.sha256); the build never runs it "
                    "and uses Gradle 8.13 from services.gradle.org, checked against the published sha256",
        },
        "apk": badging(apk) if os.path.exists(apk) else None,
        "outputs": {n: sha256(os.path.join(outdir, n))
                    for n in sorted(os.listdir(outdir))
                    if n.startswith(name) and n.endswith((".apk", ".tar.xz"))},
    }
    with open(out, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main()
