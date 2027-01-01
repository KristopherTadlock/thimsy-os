"""linux/tools/tree_changes.py (what an output tree must build again) and the part of linux/build.sh's
container script that acts on it, run here with a make that only writes down what it is asked."""
from __future__ import annotations

import contextlib
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))
import tree_changes  # noqa: E402

BUILD = LINUX / "build.sh"
SH = shutil.which("sh")
GIT = shutil.which("git")
SHA = "0123456789abcdef0123456789abcdef01234567"


def posix(path) -> str:
    return str(path).replace("\\", "/")


class Changes(unittest.TestCase):
    """state() on a small tree: one file changes, and exactly the packages made from it are named."""

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-changes-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.ids = {"mods/shaders": "s1", "nano": "n1", "nano/shade": "sh1"}
        self.archives = {"emulator-shaders": "mods/shaders", "nano": "nano", "nano-assets": "sha256:a1"}
        for path, text in {
                "package/retroarch/retroarch.mk":
                    "RETROARCH_VERSION = 1.22\nX = $(THIMSY_SRC_DIR)/emulator-shaders-$(THIMSY_GIT_SHA).tar.gz\n",
                "gpl/patches/retroarch/0001-a.patch": "a",
                "package/libthimsy-shade/libthimsy-shade.mk":
                    "LIBTHIMSY_SHADE_VERSION = $(or $(THIMSY_GIT_SHA),dev)\n"
                    "LIBTHIMSY_SHADE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/libthimsy-shade\n"
                    "\ttar -xzf nano-$(THIMSY_GIT_SHA).tar.gz nano-$(THIMSY_GIT_SHA)/shade\n",
                "src/libthimsy-shade/a.c": "int a;",
                "package/thimsy-data/thimsy-data.mk":
                    "THIMSY_DATA_VERSION = $(THIMSY_GIT_SHA)\n"
                    "THIMSY_DATA_SOURCE = nano-assets-$(THIMSY_DATA_VERSION).tar.gz\n",
                "package/libretro/libretro.mk": "shared",
                "package/libretro-stella/libretro-stella.mk": "LIBRETRO_STELLA_VERSION = 1\n",
                "package/mesa3d/26.3.3/0001-x.patch": "x",
                "gpl/generated/rk3566/linux/patches/04-device/0001.patch": "p",
                "gpl/generated/rk3566/linux/config": "CONFIG_A=y",
                "board/rk3566/linux.d/00-base.fragment": "CONFIG_B=y",
                "board/rk3566/linux.d/usb.fragment": "CONFIG_C=y",
                "board/rk3566/linux-dev.fragment": "CONFIG_D=y",
                "board/rk3566/uboot/uboot.fragment": "CONFIG_D=y",
                "board/common/busybox.fragment": "CONFIG_E=y",
                "gpl/board/rk3566/uboot/patches/0900.patch": "u"}.items():
            self.write(path, text)
        self.old = self.state()

    def write(self, path, text):
        f = self.dir / path
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(text, encoding="utf-8")

    def state(self):
        return tree_changes.state(self.dir, self.archives, self.ids.__getitem__)

    def after(self):
        return tree_changes.changed(self.old, self.state())

    def test_each_input_names_its_package(self):
        self.assertEqual(self.after(), [])
        for path, want in (("gpl/patches/retroarch/0001-a.patch", ["retroarch"]),
                           ("gpl/patches/retroarch/0002-new.patch", ["retroarch"]),
                           ("src/libthimsy-shade/a.c", ["libthimsy-shade"]),
                           ("package/libretro/libretro.mk", ["libretro-stella"]),
                           ("package/mesa3d/26.3.3/0001-x.patch", ["mesa3d"]),
                           ("gpl/generated/rk3566/linux/patches/04-device/0001.patch", ["linux"]),
                           ("gpl/generated/rk3566/linux/config", ["linux"]),
                           ("board/rk3566/linux.d/00-base.fragment", ["linux"]),
                           ("board/rk3566/linux-dev.fragment", ["linux"]),
                           ("board/rk3566/uboot/uboot.fragment", ["uboot"]),
                           ("board/common/busybox.fragment", ["busybox"]),
                           ("gpl/board/rk3566/uboot/patches/0900.patch", ["uboot"])):
            with self.subTest(path=path):
                self.old = self.state()
                self.write(path, "changed")
                self.assertEqual(self.after(), want)

    def test_a_removed_patch_counts(self):
        (self.dir / "gpl/patches/retroarch/0001-a.patch").unlink()
        self.assertEqual(self.after(), ["retroarch"])
        self.old = self.state()
        (self.dir / "board/rk3566/linux.d/usb.fragment").unlink()
        self.assertEqual(self.after(), ["linux"])

    def test_tarballs(self):
        self.ids["nano"] = "n2"       # Nano changed, but not the folder libthimsy-shade unpacks
        self.assertEqual(self.after(), [])
        self.ids["nano/shade"] = "sh2"
        self.assertEqual(self.after(), ["libthimsy-shade"])
        self.ids["mods/shaders"] = "s2"   # RetroArch's version stays 1.22
        self.archives["nano-assets"] = "sha256:a2"
        self.assertEqual(self.after(), ["libthimsy-shade", "retroarch", "thimsy-data"])

    def test_our_first_patch_for_a_package_of_buildroots_own(self):
        # The tree has built zlib and wayland-protocols from Buildroot's recipes alone.
        self.write("package/wayland-protocols/1.50/wayland-protocols.hash", "h")
        self.write("gpl/patches/zlib/0001.patch", "z")
        self.assertEqual(self.after(), ["wayland-protocols", "zlib"])
        self.old = self.state()
        self.write("gpl/patches/zlib/0001.patch", "z2")
        self.assertEqual(self.after(), ["zlib"])

    def test_an_option_external_mk_gives_a_package_of_buildroots_own(self):
        # A tree that already built libxml2 with ICU would keep it so: the option is not in any file of a package.
        self.write("external.mk", "# LIBXML2_CONF_OPTS += --no\ninclude x\nLIBXML2_CONF_OPTS += --without-icu\n")
        self.assertEqual(self.after(), ["libxml2"])
        with_it = self.state()
        self.write("external.mk", "include y\nLIBXML2_CONF_OPTS += --without-icu\n")   # nothing of libxml2's
        self.assertEqual(tree_changes.changed(with_it, self.state()), [])
        self.write("external.mk", "include y\nLIBXML2_CONF_OPTS += --with-icu\n")
        self.assertEqual(tree_changes.changed(with_it, self.state()), ["libxml2"])
        (self.dir / "external.mk").unlink()   # Buildroot's recipe is still there, without our option
        self.assertEqual(tree_changes.changed(with_it, self.state()), ["libxml2"])
        # With our patches for it too, both count.
        self.write("gpl/patches/libpsl/0001-a.patch", "a")
        patched = self.state()
        self.write("external.mk", "LIBPSL_CONF_OPTS += -Druntime=no\n")
        self.assertEqual(tree_changes.changed(patched, self.state()), ["libpsl"])

    def test_our_last_patch_for_a_package_of_buildroots_own_goes(self):
        shutil.rmtree(str(self.dir / "package/mesa3d"))
        self.assertEqual(self.after(), ["mesa3d"])

    def test_a_removed_package_of_ours_needs_nothing(self):
        # No recipe is left that could clean it, and the image takes only selected packages.
        shutil.rmtree(str(self.dir / "package/libretro-stella"))
        self.assertEqual(self.after(), [])

    def test_a_tree_nothing_is_known_of_names_nothing(self):
        self.assertEqual(tree_changes.changed({}, self.state()), [])


@unittest.skipIf(GIT is None, "needs git")
class RealTree(unittest.TestCase):
    def test_every_tarball_of_build_sh_is_followed(self):
        """A recipe that unpacks one of build.sh's tarballs in a form tarballs() does not read would keep the old one."""
        build = BUILD.read_text(encoding="utf-8")
        archives = {name: src for name, src in re.findall(r"(?m)^archive \S+ (\S+) (\S+)$", build)}
        archives.update({"nano-assets": "sha256:0", "pack-ins": "sha256:0"})
        self.assertIn("yabasanshiro2", archives)
        seen = set()
        for mk in LINUX.glob("package/*/*.mk"):
            seen |= {name for name, _ in tree_changes.tarballs(mk.read_text(encoding="utf-8"), archives)}
        self.assertEqual(seen, set(archives))

    def test_every_configuration_file_is_followed(self):
        """A configuration file for Buildroot's own packages, named in a defconfig, that UPSTREAM lacks."""
        followed = {f for globs in tree_changes.UPSTREAM.values() for g in globs
                    for p in LINUX.glob(g) for f in tree_changes.files_of(p)}
        seen = set()
        for conf in list(LINUX.glob("configs/*_defconfig")) + list(LINUX.glob("configs/fragments/**/*.fragment")):
            for value in re.findall(r'(?m)^BR2_\w+_(?:CONFIG_FRAGMENT_FILES|CUSTOM_CONFIG_FILE|PACKAGE_\w+_CONFIG)="(.*)"$',
                                    conf.read_text(encoding="utf-8")):
                seen |= {f for p in tree_changes.OUR_PATH.findall(value) for f in tree_changes.files_of(LINUX / p)}
        self.assertIn(LINUX / "board/common/busybox.fragment", seen)
        self.assertEqual(sorted(seen - followed), [])

    def test_the_packages_with_options_of_ours_are_followed(self):
        self.assertEqual(sorted(tree_changes.options(LINUX)), ["gst1-plugins-bad", "libpsl", "libxml2"])

    def test_command_line(self):
        d = Path(tempfile.mkdtemp(prefix="thimsy-changes-"))
        self.addCleanup(shutil.rmtree, str(d), True)
        git = [GIT, "-C", str(d), "-c", "user.name=t", "-c", "user.email=t@example.invalid"]
        (d / "linux/package/joey64").mkdir(parents=True)
        (d / "linux/package/joey64/joey64.mk").write_text("T = joey64-seed-$(THIMSY_GIT_SHA).tar.gz\n")
        (d / "mods").mkdir()
        (d / "archives").write_text("joey64-seed=mods\n")
        args = ["--linux", str(d / "linux"), "--repo", str(d), "--archives", str(d / "archives"),
                "--old", str(d / "old"), "--out", str(d / "new")]

        def run():
            subprocess.run(git + ["add", "mods"], check=True)
            subprocess.run(git + ["commit", "-q", "-m", "x"], check=True)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(tree_changes.main(args), 0)
            os.replace(str(d / "new"), str(d / "old"))
            return out.getvalue()

        subprocess.run(git[:3] + ["init", "-q"], check=True)
        (d / "mods/seed.sh").write_text("1")
        self.assertEqual(run(), "")          # nothing known of the tree: nothing named
        (d / "mods/seed.sh").write_text("2")
        self.assertEqual(run(), "joey64\n")
        (d / "archives").write_text("joey64-seed=no-such-folder\n")
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(tree_changes.main(args), 2)


@unittest.skipIf(SH is None, "needs sh")
class Container(unittest.TestCase):
    """build.sh's container script on a scratch folder in place of /build, /images, /dl, /thimsy and /tmp."""

    MAKE = """#!/bin/sh
echo "$*" >>"$LOG"
for a in "$@"; do
  case "$a" in
    O=*) O="${a#O=}" ;;
    defconfig) mkdir -p "$O"; { echo BR2_DOWNLOAD_FORCE_CHECK_HASHES=y; cat "$ROOT/options"; } >"$O/.config" ;;
    libretro-bsnes-* | newcomer-*) echo "No rule to make target $a" >&2; exit 2 ;;
    libthimsy-plane-show-recursive-rdepends) echo "ppsspp rootfs-erofs thimsy-sdl2" ;;
    *-show-recursive-rdepends) echo ;;
    *-dirclean) [ ! -e "$ROOT/stop-at-${a%-dirclean}" ] || exit 2
      rm -rf "$O/per-package/${a%-dirclean}" "$O/build/${a%-dirclean}-$VER" ;;
    all) [ ! -e "$ROOT/fail" ] || exit 2
      mkdir -p "$O/images" "$O/target"; echo new >"$O/images/rootfs.erofs"; ls "$O/target" >"$ROOT/target-before" ;;
  esac
done
"""

    ON = "".join("BR2_PACKAGE_%s=y\n" % p for p in ("LIBTHIMSY_PLANE", "THIMSY_SDL2", "PPSSPP", "SCUMMVM"))

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-container-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        text = BUILD.read_text(encoding="utf-8")
        body = text.split("\"$DOCKER_IMAGE\" sh -euc '", 1)[1].split("\n' || die 1", 1)[0]
        root = posix(self.dir)
        body = re.sub(r'(?<![\w.}])(?<!O")/(build|images|dl|thimsy|tmp)(?=[/\s"])', root + r"/\1", body)
        with open(str(self.dir / "body.sh"), "w", newline="\n") as f:
            f.write(body + "\n")
        for d in ("bin", "build/buildroot-1", "images", "tmp", "thimsy/tools"):
            (self.dir / d).mkdir(parents=True)
        for f in ("build/buildroot-1/package/zlib/zlib.mk", "build/buildroot-1/linux/linux.mk",
                  "thimsy/gpl/package/thimsy-cog/thimsy-cog.mk", "thimsy/package/libretro/libretro.mk"):
            (self.dir / f).parent.mkdir(parents=True)
            (self.dir / f).write_text("")
        self.recipes("libthimsy-plane", "thimsy-sdl2", "ppsspp", "scummvm")
        for name, script in (("make", self.MAKE), ("apt-get", "#!/bin/sh\n"),
                             ("python3", '#!/bin/sh\n[ ! -e "$ROOT/verify-fails" ]\n')):
            with open(str(self.dir / "bin" / name), "w", newline="\n") as f:
                f.write(script)
            (self.dir / "bin" / name).chmod(0o755)
        (self.dir / "build/defconfig").write_text("")
        (self.dir / "build/state.json").write_text("{}")
        (self.dir / "options").write_text(self.ON)
        self.out = self.dir / "build/output-t"
        self.stamp = self.out / "images/thimsy-build.stamp"

    def recipes(self, *names):
        for n in names:
            (self.dir / "thimsy/package" / n).mkdir(parents=True)
            (self.dir / "thimsy/package" / n / (n + ".mk")).write_text("")

    def run_it(self, targets="all sdk", ok=True, **env):
        base = dict(os.environ, BR_VERSION="1", TARGET="t", KIND="tier", SDK_FROM="", SDK_NAME="", CLEAN="0",
                    MAKE_TARGETS=targets, THIMSY_GIT_SHA=SHA, THIMSY_BUILD_TARGET="t", THIMSY_DEVICES="",
                    THIMSY_VERSION="v", THIMSY_DIRTY="0", PUBLISH="0", STAMP_NAME="thimsy-build.stamp",
                    THIMSY_COMMIT="0123456", THIMSY_RELEASE="", THIMSY_OS_VERSION="", DEFCONFIG_NAME="defconfig",
                    FETCH="0", OUT_NAME="output-t", LOG_NAME="build.log", SS_CREDS_H="", SS_HEADER="h", REBUILD="",
                    STATE_NAME="state.json", VER="1", ROOT=posix(self.dir), LOG=posix(self.dir / "log"))
        base["PATH"] = str(self.dir / "bin") + os.pathsep + base.get("PATH", "")
        base.update(env)
        (self.dir / "log").write_text("")
        p = subprocess.run([SH, "-eu", posix(self.dir / "body.sh")], env=base, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True, timeout=60)
        self.assertEqual(p.returncode == 0, ok, p.stderr)
        return p.stderr, (self.dir / "log").read_text()

    def built(self, *names, version="1"):
        for n in names:
            (self.out / "build" / (n + "-" + version)).mkdir(parents=True, exist_ok=True)
            (self.out / "per-package" / n / "target").mkdir(parents=True, exist_ok=True)

    def left(self, folder="per-package"):
        return sorted(p.name for p in (self.out / folder).iterdir())

    def test_a_changed_library_takes_its_dependents_along(self):
        self.built("libthimsy-plane", "thimsy-sdl2", "ppsspp", "zlib", "rootfs-erofs")
        err, _ = self.run_it(REBUILD="libthimsy-plane scummvm")
        self.assertIn("cleaning: libthimsy-plane ppsspp thimsy-sdl2\n", err)
        self.assertEqual(self.left(), ["rootfs-erofs", "zlib"])
        self.assertEqual(self.left("build"), ["rootfs-erofs-1", "zlib-1"])
        self.assertTrue((self.out / "thimsy-tree.json").is_file())

    def test_cleaning_leaves_no_folder_of_another_version(self):
        # ppsspp was built at commit A. Cleaned at B and not built again before a stop, its finished folder
        # of A would count as built at A again, with nothing of it in per-package/.
        self.built("libthimsy-plane", "ppsspp", version="a" * 40)
        self.built("linux-headers", "host-ppsspp-tools")
        self.run_it(REBUILD="libthimsy-plane linux", VER="b" * 40)
        self.assertEqual(self.left("build"), ["host-ppsspp-tools-1", "linux-headers-1"])
        self.assertEqual(self.left(), ["host-ppsspp-tools", "linux-headers"])

    def test_a_finished_folder_without_its_files_is_built_again(self):
        # Stopped between the two removals of Buildroot's own dirclean.
        self.built("zlib")
        shutil.rmtree(str(self.out / "per-package/zlib"))
        self.assertIn("cleaning: zlib\n", self.run_it(REBUILD="zlib")[0])
        self.assertEqual(self.left("build"), [])

    def test_a_stopped_cleaning_is_ended_by_the_next_run(self):
        # libthimsy-plane is gone, its dependents are not; the next run is at the older commit, where nothing changed.
        self.built("libthimsy-plane", "thimsy-sdl2", "ppsspp", "zlib")
        (self.dir / "stop-at-ppsspp").write_text("")
        self.run_it(REBUILD="libthimsy-plane", ok=False)
        self.assertEqual(self.left(), ["ppsspp", "thimsy-sdl2", "zlib"])
        self.assertFalse((self.out / "thimsy-tree.json").exists())
        (self.dir / "stop-at-ppsspp").unlink()
        self.run_it()
        self.assertEqual(self.left(), ["zlib"])
        self.assertNotIn("cleaning", self.run_it()[0])

    def test_a_package_without_a_recipe_is_removed_without_make(self):
        # libretro-bsnes' recipe is gone, but not our patches for it: named, and make has no rule for it.
        self.built("libretro-bsnes", "libthimsy-plane", "ppsspp", "zlib")
        self.assertIn("removing libretro-bsnes,", self.run_it(REBUILD="libretro-bsnes libthimsy-plane")[0])
        self.assertEqual(self.left(), ["zlib"])
        self.assertEqual(self.left("build"), ["zlib-1"])
        # Left by a stopped run at a commit that had it; this commit does not.
        self.built("newcomer")
        (self.out / "thimsy-again").write_text("newcomer\n")
        self.run_it()
        self.assertEqual(self.left(), ["zlib"])
        self.assertFalse((self.out / "thimsy-again").exists())

    def test_a_package_that_is_off_leaves_the_tree(self):
        # thimsy-sdl2 may change while ppsspp is off: make names no package that is off as a dependent.
        self.built("ppsspp", "thimsy-sdl2", "thimsy-cog", "zlib")
        (self.dir / "options").write_text("BR2_PACKAGE_THIMSY_SDL2=y\n# BR2_PACKAGE_PPSSPP is not set\n")
        self.run_it()
        self.assertEqual(self.left(), ["thimsy-sdl2", "zlib"])
        self.assertEqual(self.left("build"), ["thimsy-sdl2-1", "zlib-1"])

    def test_a_pack_that_is_off_leaves_the_images(self):
        # Cards take the packs that lie in the tier's images folder.
        packs = [self.out / "images" / n for n in ("gpu-panfrost.erofs", "syncthing.erofs", "bluetooth.erofs")]
        self.recipes("syncthing")
        self.built("syncthing")
        packs[0].parent.mkdir(parents=True)
        for p in packs:
            p.write_text("old")
        (self.dir / "options").write_text(self.ON + "BR2_PACKAGE_SYNCTHING=y\n")
        self.run_it("seedlessds")            # one package: no pack is made again
        self.assertEqual([p.exists() for p in packs], [True, True, True])
        self.run_it()                        # syncthing is built already: only its first build made the pack
        self.assertEqual([p.exists() for p in packs], [False, True, True])
        self.assertTrue((self.dir / "images/syncthing.erofs").exists())
        (self.dir / "options").write_text(self.ON)
        self.run_it()
        self.assertEqual([p.exists() for p in packs], [False, False, True])
        self.assertFalse((self.dir / "images/syncthing.erofs").exists())
        self.assertEqual(self.left(), [])    # so it is built, and its pack made, when it comes back

    def test_a_changed_package_that_was_never_built_costs_nothing(self):
        self.built("zlib")
        err, log = self.run_it(REBUILD="scummvm")
        self.assertNotIn("cleaning", err)
        self.assertNotIn("dirclean", log)

    def test_a_file_no_overlay_has_any_more_leaves_the_image(self):
        self.built("zlib")
        (self.out / "target/etc-init.d-S03old").mkdir(parents=True)
        self.run_it()
        self.assertEqual((self.dir / "target-before").read_text(), "")

    def test_a_bluetooth_file_no_overlay_has_any_more_leaves_the_pack(self):
        # bt_pack.py takes a file target/ lacks from its earlier pack: a bus policy the overlay dropped
        # would come back from there, and an old bluetoothd for one that was not installed.
        self.built("zlib")
        self.run_it()
        old = self.out / "build/thimsy-bt-pack-work/bluetooth/etc/dbus-1/system.d/thimsy-nano.conf"
        old.parent.mkdir(parents=True)
        old.write_text("old")
        self.run_it("seedlessds")            # one package: target/ stays, and so does the pack
        self.assertTrue(old.is_file())
        self.run_it()
        self.assertFalse((self.out / "build/thimsy-bt-pack-work").exists())

    def test_only_a_finished_all_leaves_a_stamp(self):
        self.run_it()
        self.assertIn("sha=%s\n" % SHA, self.stamp.read_text())
        self.run_it("seedlessds")            # one package: the images are still the older ones
        self.assertFalse(self.stamp.exists())
        self.run_it("BR2_JLEVEL=4 all sdk")
        self.assertTrue(self.stamp.exists())
        (self.dir / "fail").write_text("")
        self.run_it(ok=False)
        self.assertFalse(self.stamp.exists())

    def test_card_keeps_the_tree_and_the_stamp(self):
        self.built("zlib")
        self.run_it()
        before = self.stamp.read_text()
        (self.out / "target/kept").mkdir(parents=True)
        self.run_it("target-post-image", KIND="hw", THIMSY_DEVICES="qemu-virt")
        self.assertEqual(self.stamp.read_text(), before)
        self.assertTrue((self.out / "target/kept").is_dir())

    def test_a_changed_option_is_named(self):
        self.run_it()
        (self.dir / "options").write_text(self.ON + "BR2_PACKAGE_FFMPEG_GPL=y\n")
        warning = "only --clean builds all with the new: BR2_PACKAGE_FFMPEG_GPL \n"
        (self.dir / "verify-fails").write_text("")
        self.run_it(ok=False)                # stopped before the warning, with the new .config in place
        (self.dir / "verify-fails").unlink()
        (self.dir / "fail").write_text("")
        self.assertIn(warning, self.run_it(ok=False)[0])
        (self.dir / "fail").unlink()
        self.assertIn(warning, self.run_it()[0])
        self.assertIn(warning, self.run_it()[0])   # ffmpeg is still the old one
        self.assertNotIn("options changed", self.run_it(CLEAN="1")[0])


if __name__ == "__main__":
    unittest.main()
