# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""rust/ against the rest of the repository, without a Rust compiler: one compiler version everywhere, no crate that a
build without a network would lack, and what the system image's manifest says of it. tests/run.sh rust (tests/rust.sh)
builds and tests the code itself."""
import os
import re
import subprocess
import unittest

from tests import util

RUST = os.path.join(util.ROOT, "rust")
NAMES = os.path.join(util.ROOT, "tools", "nano-tree", "patch_series.sh")


def text(*rel):
    return util.slurp(os.path.join(util.ROOT, *rel), text=True)


def crates():
    return sorted(os.listdir(os.path.join(RUST, "crates")))


class Rust(util.TestCase):
    def test_one_compiler_version(self):
        """toolchain.sh's, which Cargo.toml says and Nano logs. Buildroot's is held to it by the package's recipe."""
        version = re.search(r"(?m)^VERSION=(\S+)$", text("rust", "toolchain.sh")).group(1)
        self.assertIn('\nrust-version = "%s"\n' % version, text("rust", "Cargo.toml"))
        recipe = text("linux", "package", "thimsy-rust", "thimsy-rust.mk")
        self.assertIn("sed -n 's/^VERSION=//p' $(@D)/toolchain.sh", recipe)
        self.assertIn("THIMSY_RUST_PRE_BUILD_HOOKS += THIMSY_RUST_CHECK_COMPILER", recipe)

    def test_no_outside_crate(self):
        """Buildroot builds offline and nothing packs a crate's source for it; nor has anyone read its licence."""
        lock = text("rust", "Cargo.lock")
        self.assertEqual(sorted(re.findall(r'(?m)^name = "(.*)"$', lock)), crates())
        self.assertNotIn("\nsource = ", lock)

    def test_every_crate_is_checked(self):
        """The workspace's lints and the release profile hold for all."""
        members = re.search(r"(?ms)^members = \[(.*?)\]$", text("rust", "Cargo.toml")).group(1)
        self.assertEqual(sorted(re.findall(r'"crates/([^"]+)"', members)), crates())
        for crate in crates():
            with self.subTest(crate):
                toml = text("rust", "crates", crate, "Cargo.toml")
                self.assertRegex(toml, r"\[lints\]\nworkspace = true")
                self.assertRegex(toml, r'(?m)^license = "')
        release = text("rust", "Cargo.toml").split("[profile.release]")[1].split("\n[")[0]
        self.assertIn('\npanic = "abort"\n', release)   # it must not unwind into C++
        self.assertIn("\noverflow-checks = true\n", release)

    def test_a_program_has_one_rust_library(self):
        """Two do not link: each brings its own copy of the standard library's symbols. Nano's on Linux has libthimsy's
        code in it, Android's Nano has none of it, and the other programs link libthimsy's alone."""
        libraries = [c for c in crates() if "staticlib" in text("rust", "crates", c, "Cargo.toml")]
        self.assertEqual(libraries, ["nano-ffi", "nano-ffi-linux", "thimsy-ffi"])

        def uses(crate):
            return re.findall(r'path = "\.\./([^"]+)"', text("rust", "crates", crate, "Cargo.toml"))
        self.assertEqual(uses("nano-ffi-linux"), ["nano-ffi", "thimsy-ffi"])
        self.assertEqual([c for c in uses("nano-ffi") if c.startswith("thimsy-")], [])
        nano = text("nano", "CMakeLists.txt")
        self.assertIn("\nset(THIMSY_RUST_LIBRARY nano::ffi)\n", nano)
        self.assertLess(nano.index("set(THIMSY_RUST_LIBRARY"), nano.index("\nif(NOT TARGET thimsy::thimsy)"))

    def test_the_image_has_every_program(self):
        """linux/package/thimsy-rust names what Cargo makes: a crate or a program left out would be missing in the image."""
        recipe = text("linux", "package", "thimsy-rust", "thimsy-rust.mk").replace("\\\n", "")

        def listed(name):
            """With what the options add (+=)."""
            return " ".join(re.findall(r"(?m)^THIMSY_RUST_%s \+?= (.*)$" % name, recipe)).split()

        packages = listed("PACKAGES")
        named = (listed("PROGRAMS") + listed("HELPERS") + listed("SHORT_HELPERS") +
                 listed("ROOT_PROGRAMS") + listed("STATIC"))
        static = listed("STATIC")
        programs = []
        for crate in crates():
            folder = os.path.join(RUST, "crates", crate, "src")
            found = [os.path.splitext(name)[0] for name in os.listdir(os.path.join(folder, "bin"))] \
                if os.path.isdir(os.path.join(folder, "bin")) else []
            if os.path.isfile(os.path.join(folder, "main.rs")):
                found.append(crate)
            programs += found
            if found and crate not in static:
                self.assertIn(crate, packages)
        self.assertEqual(sorted(named), sorted(programs))
        self.assertEqual([p for p in packages if p not in crates()], [])
        self.assertEqual([p for p in listed("HELPER_LINKS") if p not in listed("HELPERS")], [])
        self.assertEqual([p for p in listed("SHORT_HELPERS") if not p.startswith("thimsy-")], [])
        # thimsy-net acts by its link's name, and each link is where its caller looks for it.
        names = re.findall(r'(?m)^        Some\(b"(.*)"\) => ', text("rust", "crates", "thimsy-net", "src", "main.rs"))
        self.assertEqual(sorted(names), sorted(listed("NET_LINKS")))
        session = "rust/crates/thimsy-session/src/"
        callers = {"wpa-action": ("linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net",
                                  session + "core/radio_verbs.rs"),
                   "udhcpc.script": ("linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net",
                                     "rust/crates/thimsy-net/src/net.rs"),
                   "wired-action": (session + "modules/wired.rs",)}
        self.assertEqual(sorted(callers), sorted(names))
        for name, files in callers.items():
            for caller in files:
                self.assertRegex(text(*caller.split("/")), r"/usr/share/thimsy/net/%s\b" % re.escape(name))

    def test_a_crate_that_links_a_c_library_is_checked_against_it(self):
        """What it declares by hand: rust/abi.sh knows the crate, and the image's build and tests/rust.sh run it for it. The
        image has the program only where an option says that the library is there."""
        recipe = text("linux", "package", "thimsy-rust", "thimsy-rust.mk").replace("\\\n", "")
        options = text("linux", "package", "thimsy-rust", "Config.in")
        linking = [crate for crate in crates() if any(
            "#[link(name" in text(os.path.join(folder, name))
            for folder, _, names in os.walk(os.path.join(RUST, "crates", crate, "src")) for name in names)]
        self.assertTrue(linking)
        # Both images always have zlib and libcrypto; the packages that link Nano's library bring them.
        linking.remove("nano-sys")
        for crate in linking:
            with self.subTest(crate):
                self.assertRegex(text("rust", "abi.sh"), r"(?m)^    %s\)$" % crate)
                self.assertRegex(text("tests", "rust.sh"), r"(?m)^ +links %s [a-z]" % crate)
                option = "BR2_PACKAGE_THIMSY_RUST_" + crate.removeprefix("thimsy-").upper()
                self.assertIn("\nconfig %s\n" % option, options)
                part = "\n%s\n" % recipe.split("\nifeq ($(%s),y)\n" % option)[1].split("\nendif\n")[0]
                for name in ("PACKAGES", "C_USERS"):
                    self.assertIn("\nTHIMSY_RUST_%s += %s\n" % (name, crate), part)
                self.assertIn("\nTHIMSY_RUST_DEPENDENCIES += ", part)

    def test_a_crate_that_declares_structs_is_checked_against_the_headers(self):
        """The kernel's too, which no crate links."""
        recipe = text("linux", "package", "thimsy-rust", "thimsy-rust.mk").replace("\\\n", "")
        users = " ".join(re.findall(r"(?m)^THIMSY_RUST_C_USERS \+?= (.*)$", recipe)).split()
        declaring = [crate for crate in crates() if any(
            "\nsame_in_c!(" in text(os.path.join(folder, name))
            for folder, _, names in os.walk(os.path.join(RUST, "crates", crate, "src")) for name in names)]
        self.assertIn("thimsy-swap", declaring)
        self.assertEqual(sorted(users), declaring)
        for crate in declaring:
            self.assertRegex(text("rust", "abi.sh"), r"(?m)^    %s\)$" % crate)
            self.assertRegex(text("tests", "rust.sh"), r"(?m)^( +links %s [a-z]|linked=\(.*\b%s\b)" % (crate, crate))

    def test_what_rust_has_a_copy_of(self):
        """Rules and numbers that a program in C++ has too, where one side changed alone would break the other: what
        RetroArch says and is told, the keys of a summon, the boot's marks, padd's keys, requests and list of devices, who is who,
        the display lease's descriptor, the limits of an ES-DE theme and of its pictures."""
        base, stage = "rust/crates/thimsy-base/src/", "rust/crates/thimsy-stage/src/core/"
        padd = "libthimsy/include/thimsy/padd_settings.d/"
        theme = "rust/crates/nano-core/src/esde_theme"
        for header, there, crate, here in (
                ("nano/NanoRetroArchCmd.h", r'kRaSaveOnQuit = "(.*)"', stage + "retroarch.rs", r'SAVE_ON_QUIT: &str = "(.*)"'),
                ("nano/NanoRetroArchCmd.h", r"kRaPlayingAnswers = (\d+)", stage + "retroarch.rs", r"PLAYING_ANSWERS: i32 = (\d+)"),
                ("nano/NanoRetroArchCmd.h", r'"(THIMSY_STATE \w+|GET_STATUS )"', stage + "retroarch.rs",
                 r'b"(THIMSY_STATE \w+|GET_STATUS )"'),
                ("nano/NanoLaunchGuard.h", r"kStartWatchMs = (\d+)", stage + "stage_core.rs", r"start_watch: (\d+)"),
                ("libthimsy/include/thimsy/padd_protocol.h", r'kSummonKey = "(.*?)"', stage + "stage_core.rs",
                 r'KEY_SUMMON: &str = "(.*)"'),
                ("libthimsy/include/thimsy/padd_protocol.h", r'kShowOverlayKey = "(.*?)"', stage + "stage_core.rs",
                 r'KEY_SHOW_OVERLAY: &str = "(.*)"'),
                ("libthimsy/include/thimsy/boot_marks.h", r'inline constexpr const char\* \w+ = "(.*)"', base + "boot_marks.rs",
                 r'pub const \w+: &str = "(.*)"'),
                ("libthimsy/include/thimsy/boot_marks.h", r"kDeferredGiveUpSec = (.*);", base + "boot_marks.rs",
                 r"DEFERRED_GIVE_UP_SEC: f64 = (.*);"),
                ("libthimsy/include/thimsy/padd_protocol.h", r'k(?:InputDir|PaddRequestKey|BrowserCursorVerb|PadShellVerb) = "(.*)"',
                 base + "padd.rs", r'(?:INPUT_DIR|REQUEST_KEY|BROWSER_CURSOR_VERB|PAD_SHELL_VERB): &str = "(.*)"'),
                ("libthimsy/include/thimsy/padd_protocol.h", r"kPadShellKeys = (\d+)", base + "padd.rs", r"PAD_SHELL_KEYS: u64 = (\d+)"),
                (padd + "actions.inc", r'k(?:DockIdle|NanoScreenOff|PadShell)Key, "(.*)"', base + "padd.rs",
                 r'(?:DOCK_IDLE|NANO_SCREEN_OFF|PAD_SHELL)_KEY: &str = "(.*)"'),
                (padd + "actions.inc", r'kDockWakeVerb, "(.*)"', base + "padd.rs", r'DOCK_WAKE_VERB: &str = "(.*)"'),
                (padd + "mouse.inc", r'kMouseSaidKey, "(.*)"', base + "padd.rs", r'MOUSE_SAID_KEY: &str = "(.*)"'),
                (padd + "router.inc", r'kPowerStateKey, "(.*)"', base + "padd.rs", r'POWER_STATE_KEY: &str = "(.*)"'),
                ("libthimsy/include/thimsy/input_devices.h", r'kInputDevicesFile = "(.*)"', base + "padd.rs",
                 r'INPUT_DEVICES_FILE: &str = "(.*)"'),
                ("libthimsy/include/thimsy/input_devices.h", r'kind == ("\w+"\) out\[name\] = DeviceKind::\w+)', base + "padd.rs",
                 lambda s: {'"%s") out[name] = DeviceKind::%s' % (word, kind)
                            for kind, word in re.findall(r'\(DeviceKind::(\w+), "(\w+)"\)', s)}),
                *(("nano/NanoEsdeTheme.h", r"kMaxTheme%s = (\d+)u?( << \d+)?;" % cpp, theme + name,
                   r"MAX_%s: usize = ([\d_]+)( << \d+)?;" % rust)
                  for cpp, name, rust in (("Files", "/variables.rs", "FILES"), ("Bytes", "/variables.rs", "BYTES"),
                                          ("Value", "/variables.rs", "VALUE"), ("Expanded", "/variables.rs", "EXPANDED"),
                                          ("Values", "/variables.rs", "VALUES"), ("Elements", ".rs", "ELEMENTS"))),
                *(("nano/NanoEsdeThemeDownload.h", r"%s = (\d+);" % cpp, theme + "_download.rs", r"%s: i\d\d = (\d+);" % rust)
                  for cpp, rust in (("kMinZipBytes", "MIN_ZIP_BYTES"), ("kProgressStart", "STARTED"),
                                    ("kProgressDownloaded", "DOWNLOADED"), ("kProgressExtracted", "EXTRACTED"),
                                    ("kProgressDone", "DONE"))),
                ("nano/NanoEsdeArt.h", r"kMaxBytes = (\d+)u << 20", "rust/crates/nano-core/src/esde_art.rs",
                 r"MAX_BYTES: usize = (\d+) << 20"),
                ("nano/NanoEsdeFiles.h", r"kMaxBytes = (\d+)LL << 20", "rust/crates/nano-core/src/esde_files.rs",
                 r"MAX_BYTES: u64 = (\d+) << 20"),
                *(("libthimsy/include/thimsy/users.h", r"THIMSY_%s (\d+)" % who, base + "users.rs", r"\b%s: u32 = (\d+)" % who)
                  for who in ("UID_NANO", "GID_NANO", "UID_GAME", "GID_GAME", "UID_APP", "GID_APP", "GID_LIBRARY",
                              "UID_SYNCTHING", "GID_SYNCTHING")),
                ("libthimsy/include/thimsy/kms.h", r"kLeaseFdNumber = (\d+)", base + "kms.rs", r"LEASE_FD: i32 = (\d+)"),
                ("libthimsy/include/thimsy/kms.h", r'kLeaseFdEnv\[\] = "(.*)"', base + "kms.rs", r'LEASE_FD_ENV: &str = "(.*)"')):
            with self.subTest(there):
                cpp = set(re.findall(there, text(*header.split("/"))))
                self.assertTrue(cpp)
                rust = text(*crate.split("/"))
                self.assertEqual(here(rust) if callable(here) else set(re.findall(here, rust)), cpp)

    def test_the_places_that_nano_core_has_a_copy_of(self):
        """Folders, files and limits that callers in C++ take from the header, and the module's Rust has too."""
        app, core = "nano/NanoAppFiles.h", "rust/crates/nano-core/src/"
        for header, rust, names in (
                (app, "app_files.rs", {"kBackupRoot": "BACKUPS", "kEsdeInternal": "ESDE", "kSharesDir": "SHARES",
                                       "kPpssppMemstickFile": "PPSSPP_MEMSTICK", "kFlycastPrefs": "FLYCAST_PREFS"}),
                (app, "app_files/settings.rs",
                 {"kFlycastDefHome": "FLYCAST_HOME", "kMupenDefDir": "MUPEN_FOLDER", "kArmsx2DefDir": "ARMSX2_FOLDER",
                  "kScummvmDefSaves": "SCUMMVM_SAVES", "kSeedlessUserDir": "SEEDLESS_FOLDER",
                  "kExternalStorageTree": "STORAGE_TREE"}),
                ("nano/NanoOwnedFiles.h", "owned_files.rs", {"kMaxSidecar": "MAX_SIDECAR", "kMaxFiles": "MAX_FILES"})):
            there, here = text(*header.split("/")), text(*(core + rust).split("/"))
            for cpp, name in names.items():
                with self.subTest(cpp):
                    value = re.search(r"\b%s = (.*?);" % cpp, there).group(1).replace("1u <<", "1 <<")
                    self.assertEqual(re.search(r"\b%s: [^=]* =\s*b?(.*?);" % name, here).group(1), value)

    def test_the_init_library_is_there_twice(self):
        """lib.sh, which the init scripts source, and rust/crates/thimsy-init, for those of them that are programs: the
        names and texts that a file or a reader has from both. The crate's src/tests/shell.rs runs the two on the same
        files."""
        lib = "linux/board/common/rootfs-overlay/usr/share/thimsy/init/lib.sh"
        root, values, disk = ("rust/crates/thimsy-init/src/%s.rs" % name for name in ("root", "values", "disk"))
        for there, crate, here in (
                (r"(?m)^THIMSY_CONFIG=\$R(/\S+)$", root, r'CONFIG: &str = "(.*)"'),
                (r'>> "\$R(/run/thimsy/log)/boot\.log"', root, r'LOG_DIR: &str = "(.*)"'),
                (r'"\$R/run/thimsy/log/(boot\.log)"', root, r'join\("(boot\.log)"\)'),
                (r'> "\$R(/run/thimsy/boot)/\$1"', root, r'MARKS_DIR: &str = "(.*)"'),
                (r'>> "\$R(/dev/kmsg)"', root, r'KERNEL_LOG: &str = "(.*)"'),
                (r'\{ printf \'(thimsy: )%s', root, r'"(thimsy: )\{message\}\\n"'),
                (r"\$\{(THIMSY_[A-Z]+):-\}", root, r'set\("(THIMSY_[A-Z]+)"\)'),
                (r'\$THIMSY_CONFIG(/persist\.props)', values, r'config\("(.*)"\)'),
                (r'"\$R(/run/thimsy/props/ro/)\$1"', values, r'path\("(/run/.*)"\)'),
                (r'"\$R(/usr/share/thimsy/build\.props)"', values, r'path\("(/usr/.*)"\)'),
                (r'> "\$R(/run/thimsy/bootdisk)"', disk, r'path\("(/run/.*)"\)'),
                (r"printf '(BOOT_DISK)=%s", disk, r'"(BOOT_DISK)"'),
                (r"is on \$_hits (partitions; not guessing)", disk, r"is on \{\} (.*)\"")):
            with self.subTest(there):
                shell = set(re.findall(there, text(*lib.split("/"))))
                self.assertTrue(shell)
                self.assertEqual(set(re.findall(here, text(*crate.split("/")))), shell)
        # The most that is read of nano's persist.props: the config store's own limit.
        self.assertIn('"$READFILE" --max %d "$THIMSY_CONFIG/persist.props"' % (1 << 20), text(*lib.split("/")))
        self.assertIn("MAX_PERSIST_FILE_BYTES: u64 = 1 << 20;", text("rust", "crates", "thimsy-base", "src", "config.rs"))

    @unittest.skipUnless(util.find_bash(), "needs bash")
    def test_the_manifests_sum_covers_what_the_library_is_made_from(self):
        """thimsy_rust_sha: a change to it makes scripts/build.sh refuse the earlier system image."""
        used = re.search(r'(?m)^THIMSY_RUST_ANDROID="(.*)"$', util.slurp(NAMES, text=True)).group(1).split()
        for crate in ["nano-ffi"] + re.findall(r'path = "\.\./([^"]+)"', text("rust", "crates", "nano-ffi", "Cargo.toml")):
            self.assertIn("crates/%s/Cargo.toml" % crate, used)
            self.assertIn("crates/%s/src" % crate, used)
        for name in used:
            self.assertTrue(os.path.exists(os.path.join(RUST, *name.split("/"))), name)

        def sha():
            proc = util.run([util.find_bash(), "-c", '. "$1"; thimsy_rust_sha "$2"', "sh",
                             NAMES.replace(os.sep, "/"), self.tmp.replace(os.sep, "/")])
            return self.assertOk(proc).stdout.strip()
        files = {name if "." in os.path.basename(name) else name + "/lib.rs": "1" for name in used}
        for name, content in files.items():
            self.write("rust/" + name, content)
        first = sha()
        self.assertRegex(first, r"^[0-9a-f]{64}$")
        self.write("rust/README.md", "not the library's")
        self.write("rust/crates/linux-only/src/lib.rs", "nor this")
        self.assertEqual(sha(), first)
        for name in files:
            with self.subTest(name):
                self.write("rust/" + name, "2")
                self.assertNotEqual(sha(), first)
                self.write("rust/" + name, "1")
        self.assertEqual(sha(), first)
        os.rename(self.path("rust/crates/nano-ffi/src/lib.rs"), self.path("rust/crates/nano-ffi/src/main.rs"))
        self.assertNotEqual(sha(), first)

    @unittest.skipUnless(util.find_bash(), "needs bash")
    def test_an_incomplete_rust_folder_has_no_sum(self):
        self.write("rust/Cargo.toml", "")
        proc = subprocess.run([util.find_bash(), "-c", '. "$1"; thimsy_rust_sha "$2"', "sh",
                               NAMES.replace(os.sep, "/"), self.tmp.replace(os.sep, "/")], capture_output=True, text=True)
        self.assertNotEqual(proc.returncode, 0)
        self.assertEqual(proc.stdout, "")
        self.assertIn("no complete rust/", proc.stderr)


if __name__ == "__main__":
    unittest.main()
