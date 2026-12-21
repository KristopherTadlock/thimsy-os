"""tools/yabasanshiro2 (YabaSanshiro 2 from source in Docker) against the build mods/added-apps.txt installs.

tools/yabasanshiro2/build.sh pins the source distribution, its two submodules and the build number
(THIMSY_BUILD); YabaSanshiro 2's line in mods/added-apps.txt must be that build. These check the two
agree, check the pins and the patch series, and that the image installs what the build uses."""
import ast
import os
import re

from tests import util

TOOL = os.path.join(util.ROOT, "tools", "yabasanshiro2")
PATCHES = os.path.join(TOOL, "patches")
PACKAGE = "org.devmiyax.yabasanshioro2"


def read(*parts):
    return util.slurp(os.path.join(TOOL, *parts), text=True)


def build_sh():
    return read("build.sh")


def var(name):
    return re.search(rf"^{name}=(\S+)", build_sh(), re.M).group(1)


def submodules():
    block = re.search(r"^SUBMODULES=\(\n(.*?)^\)", build_sh(), re.M | re.S).group(1)
    return [line.strip().strip('"').split() for line in block.splitlines()]


def series():
    """[(file, reason)] from tools/yabasanshiro2/patches/series."""
    out = []
    for line in read("patches", "series").splitlines():
        if line.strip() and not line.startswith("#"):
            name, reason = line.split(None, 1)
            out.append((name, reason))
    return out


def added_entry():
    """(file, fields) of YabaSanshiro 2's line in mods/added-apps.txt, split the way 40-added-apps.sh does."""
    found = []
    for line in util.slurp(f"{util.MODS}/added-apps.txt", text=True).splitlines():
        if line.startswith("apk ") and f"package={PACKAGE}" in line:
            _kind, file, *pairs = re.split(r" {2,}", line)
            found.append((file, dict(p.split("=", 1) for p in pairs)))
    assert len(found) == 1, found
    return found[0]


class YabaSanshiro2Pins(util.TestCase):
    def test_source_distribution_is_pinned(self):
        self.assertRegex(var("YABA_URL"), r"^https://d1t36rsydvwkyk\.cloudfront\.net/yabasanshiro-src-[\d.]+\.tar\.gz$")
        self.assertRegex(var("YABA_SHA256"), r"^[0-9a-f]{64}$")
        self.assertIn(var("YABA_VERSION"), var("YABA_URL"))

    def test_submodules(self):
        """Both submodules .gitmodules names, each at a full commit of an https repository."""
        subs = submodules()
        self.assertEqual([s[0] for s in subs],
                         ["yabause/src/android/oboe", "yabause/src/retroachievements/rcheevos"])
        for path, url, rev, _tag in subs:
            self.assertRegex(url, r"^https://github\.com/\S+\.git$", path)
            self.assertRegex(rev, r"^[0-9a-f]{40}$", path)

    def test_added_apps_entry_is_this_build(self):
        """The file build.sh names (YabaSanshiro2-<version>-thimsy<N>.apk) from the mirror release, its
        source being the mirrored source tarball; and the line is for the free build, never the Pro one."""
        file, fields = added_entry()
        n = int(var("THIMSY_BUILD"))
        version = var("YABA_VERSION")
        self.assertEqual(file, f"YabaSanshiro2-{version}-thimsy{n}.apk")
        self.assertRegex(fields["url"], r"^https://github\.com/KristopherTadlock/thimsy-os/releases/download/app-mirror-\d+/")
        self.assertTrue(fields["url"].endswith("/" + file), fields["url"])
        self.assertRegex(fields["sha256"], r"^[0-9a-f]{64}$")
        self.assertEqual(fields["name"], "YabaSanshiro 2 Saturn emulator")
        self.assertEqual(fields["package"], PACKAGE)
        self.assertEqual(fields["source"], fields["url"].rsplit("/", 1)[0] + f"/YabaSanshiro2-{version}-thimsy{n}-source.tar.xz")
        self.assertNotIn(".pro", file)

    def test_throwaway_key_is_not_the_project_key(self):
        """The build signs with a key made in the container; it never reads keys/ or a key.properties."""
        text = build_sh()
        self.assertIn("keytool -genkeypair", text)
        self.assertNotIn("keys/", re.sub(r"^\s*#.*$", "", text, flags=re.M))
        self.assertNotIn("KEY_PROPERTIES", re.sub(r"^\s*#.*$", "", text, flags=re.M))

    def test_downloads_come_from_official_hosts(self):
        hosts = set(re.findall(r"https?://([^/\s\"')]+)", build_sh() + read("Dockerfile")))
        self.assertLessEqual(hosts, {"d1t36rsydvwkyk.cloudfront.net", "github.com", "dl.google.com",
                                     "services.gradle.org", "download.sourceforge.net", "www.yabasanshiro.com"})


class YabaSanshiro2Image(util.TestCase):
    def test_image_is_pinned(self):
        dockerfile = read("Dockerfile")
        self.assertRegex(dockerfile, r"(?m)^FROM --platform=linux/amd64 ubuntu:24\.04@sha256:[0-9a-f]{64}$")
        self.assertRegex(dockerfile, r"(?m)^ARG CMDLINE_TOOLS_SHA1=[0-9a-f]{40}$")
        self.assertRegex(dockerfile, r"(?m)^ARG GRADLE_SHA256=[0-9a-f]{64}$")
        self.assertIn("sdkmanager --licenses", dockerfile)
        self.assertIn("sha256sum -c", dockerfile)

    def test_toolchain_matches_the_project(self):
        """Build tools, Gradle and JDK the image installs are what the source's Gradle files name (checked
        against the unpacked source when the build runs; here against build.sh and manifest.py)."""
        dockerfile = read("Dockerfile")
        self.assertIn('"build-tools;36.0.0"', dockerfile)
        self.assertIn("build-tools/36.0.0", build_sh())
        self.assertIn("openjdk-17-jdk-headless", dockerfile)
        self.assertIn("ARG GRADLE_VERSION=8.13", dockerfile)


class YabaSanshiro2Patches(util.TestCase):
    def test_series_lists_every_patch_once(self):
        names = [name for name, _ in series()]
        self.assertEqual(names, sorted(f for f in os.listdir(PATCHES) if f != "series"))
        self.assertEqual(len(names), len(set(names)))
        for i, name in enumerate(names, 1):
            self.assertTrue(name.startswith(f"{i:04d}-"), name)
            self.assertTrue(name.endswith((".patch", ".sh")), name)

    def test_build_sh_accepts_every_series_name(self):
        # build.sh refuses a series entry that is not NNNN-<slug>.patch/.sh before
        # applying anything; every name the real series lists must pass that
        # check (a slug may hold "_": 0002-memory-ww_check-... does), while
        # a path out of the folder still may not.
        self.assertIn("*[!a-z0-9_-]*", build_sh())
        self.assertNotIn("*[!a-z0-9-]*", build_sh())
        for name, _ in series():
            self.assertRegex(name, r"^\d{4}-[a-z0-9][a-z0-9_-]*\.(patch|sh)$", name)

    def test_patch_scripts_fail_when_the_source_is_not_what_they_expect(self):
        for name, _ in series():
            body = read("patches", name)
            if name.endswith(".sh"):
                self.assertIn("set -euo pipefail", body, name)
                self.assertRegex(body, r"assert |exit 1", name)

    def test_tools_parse(self):
        ast.parse(read("manifest.py"))
        self.assertTrue(build_sh().startswith("#!/usr/bin/env bash\n"))
