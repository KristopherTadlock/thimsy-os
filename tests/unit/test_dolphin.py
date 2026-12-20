"""tools/dolphin (Dolphin's Android app from source in Docker).

A test build for now: mods/added-apps.txt still installs upstream's prebuilt Dolphin. These check
the pins and the patch series, what the build installs as (Dolphin's debug build type, beside the
installed Dolphin, by default), and run tools/dolphin's helpers and source tarball step on fixtures."""
import hashlib
import importlib.util
import json
import os
import re
import shutil
import sys
import unittest

from tests import util

DOLPHIN = os.path.join(util.ROOT, "tools", "dolphin")
PATCHES = os.path.join(DOLPHIN, "patches")


def build_sh():
    return util.slurp(os.path.join(DOLPHIN, "build.sh"), text=True)


def commit():
    return re.search(r"^DOLPHIN_COMMIT=([0-9a-f]{40})$", build_sh(), re.M).group(1)


def series():
    """[(patch file, source)] from tools/dolphin/patches/series."""
    out = []
    for line in util.slurp(os.path.join(PATCHES, "series"), text=True).splitlines():
        if line.strip() and not line.startswith("#"):
            name, source = line.split(None, 1)
            out.append((name, source))
    return out


def load(name):
    """tools/dolphin/NAME.py as a module, leaving no __pycache__ beside it (the source tarball packs tools/dolphin)."""
    spec = importlib.util.spec_from_file_location("dolphin_" + name, os.path.join(DOLPHIN, name + ".py"))
    module = importlib.util.module_from_spec(spec)
    dont_write, sys.dont_write_bytecode = sys.dont_write_bytecode, True
    try:
        spec.loader.exec_module(module)
    finally:
        sys.dont_write_bytecode = dont_write
    return module


class DolphinPins(util.TestCase):
    def test_commit(self):
        sha = commit()
        self.assertIn(f"to dolphin-emu/dolphin {sha}", util.slurp(os.path.join(PATCHES, "series"), text=True))
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn(f"`{sha[:9]}`", readme)
        self.assertIn("docker compose run --rm dolphin", readme)

    def test_thimsy_still_ships_upstreams_build(self):
        """The source build is a test build: Dolphin's line in mods/added-apps.txt is upstream's APK."""
        lines = [line for line in util.slurp(f"{util.MODS}/added-apps.txt", text=True).splitlines()
                 if line.startswith("apk ") and "package=org.dolphinemu.dolphinemu " in line + " "]
        self.assertEqual(len(lines), 1, lines)
        self.assertRegex(lines[0], r"  url=https://dl\.dolphin-emu\.org/builds/\S+/dolphin-master-[\d-]+\.apk  ")

    def test_side_by_side_by_default(self):
        """The default build is Dolphin's debug build type (org.dolphinemu.dolphinemu.debug); build.sh
        checks the APK's versionName has the debug suffix and arm64-v8a alone."""
        text = build_sh()
        self.assertIn('\nVARIANT="${VARIANT:-debug}"\n', text)
        self.assertIn('want_version="$version-debug"', text)
        self.assertIn("grep -qx \"native-code: 'arm64-v8a'\"", text)
        init = util.slurp(os.path.join(DOLPHIN, "thimsy.init.gradle"), text=True)
        self.assertIn('abiFilters.retainAll(["arm64-v8a"])', init)
        self.assertIn('-I "$HERE/thimsy.init.gradle"', text)

    def test_skips_only_windows_submodules(self):
        skipped = re.search(r"^SKIP_SUBMODULES=\((.*)\)$", build_sh(), re.M).group(1).split()
        self.assertEqual(skipped, ["Externals/Qt", "Externals/FFmpeg-bin", "Externals/wil"])

    def test_image_has_what_build_sh_needs(self):
        """Every ANDROID_* variable build.sh stops without is set in the image."""
        dockerfile = util.slurp(os.path.join(DOLPHIN, "Dockerfile"), text=True)
        needed = re.findall(r'^: "\$\{(ANDROID_\w+):\?', build_sh(), re.M)
        self.assertEqual(needed, ["ANDROID_NDK", "ANDROID_CMAKE", "ANDROID_BUILD_TOOLS"])
        for name in needed:
            self.assertRegex(dockerfile, rf"(?m)^ENV {name}=\$ANDROID_HOME/\S+$", name)
        for arg in ("NDK_VERSION", "CMAKE_VERSION", "BUILD_TOOLS"):
            self.assertRegex(dockerfile, rf"(?m)^ARG {arg}=\d+(\.\d+)+$", arg)


class DolphinPatches(util.TestCase):
    def test_series_lists_every_patch_once(self):
        names = [name for name, _ in series()]
        self.assertEqual(names, sorted(f for f in os.listdir(PATCHES) if f.endswith(".patch")))
        self.assertEqual(len(names), len(set(names)))
        for i, name in enumerate(names, 1):
            self.assertTrue(name.startswith(f"{i:04d}-"), name)

    def test_build_sh_accepts_every_series_name(self):
        # build.sh refuses a series entry that is not NNNN-<slug>.patch before
        # applying anything; every name the real series lists must pass that
        # check (a slug may hold "_": 0002-memory-ww_check-... does), while
        # a path out of the folder still may not.
        self.assertIn("*[!a-z0-9_-]*", build_sh())
        self.assertNotIn("*[!a-z0-9-]*", build_sh())
        for name, _ in series():
            self.assertRegex(name, r"^\d{4}-[a-z0-9][a-z0-9_-]*\.patch$", name)

    def test_each_patch_names_its_source(self):
        for name, source in series():
            first = util.slurp(os.path.join(PATCHES, name), text=True).split("\n", 1)[0]
            m = re.match(r"From ([0-9a-f]{40}) ", first)
            self.assertTrue(m, f"{name}: not a git format-patch file")
            if not source.startswith("thimsy: "):
                self.assertIn(m.group(1), source, name)
                self.assertRegex(source, r"^https://github\.com/", name)
        own = [source.startswith("thimsy: ") for _name, source in series()]
        self.assertEqual(own, sorted(own))

    def test_own_patches_name_no_person(self):
        for name, source in series():
            if not source.startswith("thimsy: "):
                continue
            head = util.slurp(os.path.join(PATCHES, name), text=True).split("\n---\n", 1)[0]
            self.assertTrue(head.startswith("From " + "0" * 40 + " "), name)
            self.assertIn("\nFrom: Thimsy OS\n", head, name)
            self.assertNotRegex(head, r"[\w.+-]+@[\w-]+\.[\w.]+", name)

    def test_build_fix_touches_only_the_build(self):
        """0001 changes Dolphin's CMake only: the test build runs upstream's code."""
        text = util.slurp(os.path.join(PATCHES, "0001-build-under-a-w-path.patch"), text=True)
        self.assertEqual(re.findall(r"^\+\+\+ b/(\S+)$", text, re.M), ["CMake/DolphinDisableWarnings.cmake"])
        self.assertIn('+    if (NOT flag MATCHES "^[-/][Ww][^/]*$")\n', text)


class DolphinManifestParsing(util.TestCase):
    BADGING = ("package: name='org.dolphinemu.dolphinemu.debug' versionCode='45679' versionName='2609-332-debug'"
               " platformBuildVersionName='17'\nminSdkVersion:'24'\ntargetSdkVersion:'37'\n"
               "application-label:'Dolphin Debug'\nnative-code: 'arm64-v8a'\n")
    CERTS = ("Signer #1 certificate DN: C=US, O=Android, CN=Android Debug\n"
             "Signer #1 certificate SHA-256 digest: " + "ab" * 32 + "\n"
             "Signer #1 certificate SHA-1 digest: " + "cd" * 20 + "\n")

    def test_badging(self):
        self.assertEqual(load("manifest").badging(self.BADGING), {
            "package": "org.dolphinemu.dolphinemu.debug", "versionCode": 45679, "versionName": "2609-332-debug",
            "label": "Dolphin Debug", "minSdk": 24, "targetSdk": 37, "abis": ["arm64-v8a"]})

    def test_signers(self):
        debug = [{"dn": "C=US, O=Android, CN=Android Debug", "sha256": "ab" * 32}]
        self.assertEqual(load("manifest").signers(self.CERTS), debug)
        # One signing scheme (v2 alone, as Gradle's debug signing gives): apksigner names it.
        v2 = ("V2 Signer: certificate DN: C=US, O=Android, CN=Android Debug\n"
              "V2 Signer: certificate SHA-256 digest: " + "ab" * 32 + "\n")
        self.assertEqual(load("manifest").signers(v2), debug)
        self.assertEqual(load("manifest").signers(""), [])


@unittest.skipUnless(shutil.which("git"), "needs git")
class DolphinManifest(util.TestCase):
    def test_manifest(self):
        src, out, here = self.path("src"), self.path("out"), self.path("dolphin")
        app = "src/Source/Android"
        self.write(f"{app}/app/build.gradle.kts", 'compileSdk = 37\nndkVersion = "30.0.15729638"\n')
        self.write(f"{app}/gradle/wrapper/gradle-wrapper.properties",
                   "distributionUrl=https\\://services.gradle.org/distributions/gradle-9.6.1-bin.zip\n")
        self.write(f"{app}/gradle/libs.versions.toml", '[versions]\nagp = "9.2.1"\nkotlin = "2.4.0"\n')
        self.write("src/Externals/cubeb/CMakeLists.txt", "dolphin_fetchcontent_declare(\n  cubeb\n"
                   "  GIT_REPOSITORY https://github.com/mozilla/cubeb.git\n  GIT_TAG " + "f" * 40 + "\n)\n")
        env = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
               "GIT_COMMITTER_DATE": "2026-11-29T20:57:34+01:00"}
        for cmd in (["git", "init", "-q"], ["git", "add", "-A"], ["git", "commit", "-q", "-m", "d"]):
            self.assertOk(util.run(cmd, cwd=src, env=env))
        sha = util.run(["git", "rev-parse", "HEAD"], cwd=src).stdout.strip()
        self.write("dolphin/patches/series", "# none\n")
        self.write("out/dolphin-a-debug.apk", b"apk")
        self.write("out/dolphin-a-source.tar.xz", b"src")
        self.write("out/notes.txt", "not an output")
        badging = self.write("badging.txt", DolphinManifestParsing.BADGING)
        certs = self.write("certs.txt", DolphinManifestParsing.CERTS)
        dest = self.path("out/dolphin-a-build-manifest.json")
        self.assertOk(util.run([sys.executable, "-I", os.path.join(DOLPHIN, "manifest.py"), dest, src, here, out,
                                "https://github.com/dolphin-emu/dolphin.git", sha, "1", "debug", badging, certs,
                                "Externals/Qt", "Externals/wil"], env={"DOLPHIN_NAME": "dolphin-a"}))
        m = json.loads(util.slurp(dest, text=True))
        d = m["dolphin"]
        self.assertEqual((d["commit"], d["commit_date"], d["variant"], d["thimsy_build"]),
                         (sha, "2026-11-29T20:57:34+01:00", "debug", 1))
        self.assertEqual((d["package"], d["versionName"], d["versionCode"], d["abis"]),
                         ("org.dolphinemu.dolphinemu.debug", "2609-332-debug", 45679, ["arm64-v8a"]))
        self.assertEqual(d["signers"][0]["sha256"], "ab" * 32)
        self.assertEqual(m["patches"], [])
        self.assertEqual(m["submodules"], {})
        self.assertEqual(m["submodules_skipped"], ["Externals/Qt", "Externals/wil"])
        self.assertEqual(m["fetched"], {"cubeb": {"repository": "https://github.com/mozilla/cubeb.git",
                                                  "commit": "f" * 40, "patched": "Externals/cubeb/cubeb.patch"}})
        t = m["toolchain"]
        self.assertEqual((t["compileSdk"], t["ndk"], t["agp"], t["kotlin"], t["gradle"]),
                         (37, "30.0.15729638", "9.2.1", "2.4.0", "9.6.1"))
        self.assertEqual(m["outputs"], {"dolphin-a-debug.apk": hashlib.sha256(b"apk").hexdigest(),
                                        "dolphin-a-source.tar.xz": hashlib.sha256(b"src").hexdigest()})


class DolphinScripts(util.TestCase):
    def test_build_script(self):
        self.assertOk(util.run(["bash", "-n", os.path.join(DOLPHIN, "build.sh")]))
        text = build_sh()
        self.assertIn("\nset -euo pipefail\n", text)
        # git in work/dolphin never falls through to Thimsy's own repository.
        self.assertIn('\nexport GIT_CEILING_DIRECTORIES="$WORK"\n', text)
        # The signing passwords reach apksigner through its environment.
        self.assertIn("--ks-pass env:THIMSY_STOREPASS --key-pass env:THIMSY_KEYPASS", text)
        path = os.path.join(DOLPHIN, "manifest.py")
        compile(util.slurp(path, text=True), path, "exec")

    def test_refuses_a_key_in_tools_dolphin(self):
        self.assertIn('"$HERE"/*) echo "KEY_PROPERTIES: keep the key outside tools/dolphin', build_sh())

    def test_keys_stay_out_of_git(self):
        ignored = util.slurp(os.path.join(util.ROOT, ".gitignore"), text=True).splitlines()
        for pattern in ("key.properties", "*.jks", "*.keystore", "/work/", "/out/"):
            self.assertIn(pattern, ignored)


@unittest.skipUnless(shutil.which("git") and shutil.which("xz") and shutil.which("tar"), "needs git, tar and xz")
class DolphinSourceTarball(util.TestCase):
    """build.sh's source tarball step, run on a fixture: what git tracks in tools/dolphin, the patched
    sources and DOLPHIN_VERSION go in; a key, key.properties, .git and bytecode don't."""

    def tarball_step(self):
        text = build_sh()
        start = text.index('echo "== source tarball"\n')
        return text[start:text.index('echo "== app', start)]

    def test_packs_only_what_git_tracks(self):
        root, work, out = self.path("co"), self.path("co/work/dolphin"), self.path("co/out/dolphin")
        env = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
        self.write("co/tools/dolphin/build.sh", "#!/bin/sh\n")
        self.write("co/tools/dolphin/patches/series", "# none\n")
        self.assertOk(util.run(["git", "init", "-q"], cwd=root, env=env))
        self.assertOk(util.run(["git", "add", "tools"], cwd=root, env=env))
        self.assertOk(util.run(["git", "commit", "-q", "-m", "t"], cwd=root, env=env))
        # Left in the folder, not in git: none of it may be published.
        self.write("co/tools/dolphin/key.properties", "storePassword=secret\n")
        self.write("co/tools/dolphin/release.jks", b"key")
        self.write("co/tools/dolphin/__pycache__/m.cpython-312.pyc", b"pyc")
        self.write("co/work/dolphin/dolphin/Readme.md", "Dolphin\n")
        self.write("co/work/dolphin/dolphin/.git/HEAD", "ref\n")
        self.write("co/work/dolphin/dolphin/Externals/fmt/fmt/.git", "gitdir: x\n")
        self.write("co/work/dolphin/dolphin/Externals/fmt/fmt/format.h", "int x;\n")
        self.write("co/out/dolphin/dolphin-old-debug.apk", b"old")
        step = "set -euo pipefail\n" + self.tarball_step()
        proc = util.run(["bash", "-c", step], cwd=root, env={
            "ROOT": root, "WORK": work, "OUT": out, "name": "dx", "describe": "2609-332-gc241bf33a3",
            "count": "22839", "DOLPHIN_COMMIT": "c" * 40})
        self.assertOk(proc)
        self.assertEqual(sorted(os.listdir(out)), ["dx-source.tar.xz"])     # the last build's files go
        listing = util.run(["tar", "-tJf", f"{out}/dx-source.tar.xz"]).stdout.split()
        files = sorted(n for n in listing if not n.endswith("/"))
        self.assertEqual(files, ["dx-source/DOLPHIN_VERSION", "dx-source/dolphin/Externals/fmt/fmt/format.h",
                                 "dx-source/dolphin/Readme.md", "dx-source/tools/dolphin/build.sh",
                                 "dx-source/tools/dolphin/patches/series"])
        version = util.run(["tar", "-xJOf", f"{out}/dx-source.tar.xz", "dx-source/DOLPHIN_VERSION"]).stdout
        self.assertEqual(version, "DESCRIBE=2609-332-gc241bf33a3\nCOMMIT_COUNT=22839\nCOMMIT=" + "c" * 40
                         + "\nBRANCH=master\n")
        self.assertFalse(os.path.exists(f"{work}/source-tools"))
