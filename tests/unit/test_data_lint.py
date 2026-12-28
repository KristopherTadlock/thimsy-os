"""The data the build reads: mods/*.txt, the lock, hotkeys, the boot animation."""
import glob
import json
import os
import re
import zipfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

br = util.load_script("bundled_roms")
esde = util.load_script("esde_config")
ns = util.load_script("nano_systems")
M = util.MODS
# What a line of added-apps.txt prepared before its build carries until it is filled in.
PLACEHOLDER = "TO-FILL-AFTER-BUILD"
SHA = re.compile(r"\A[0-9a-f]{64}\Z")   # assertRegex searches: without the anchors 65 digits passed
HTTPS = re.compile(r"\Ahttps://\S+\Z")
CATALOG = os.path.join(util.AOSP, "frameworks/base/cmds/gammaos-nano/ps3xmb/daijishou")


def added_apps():
    """[(line number, kind, file, fields)] of added-apps.txt, split the way 40-added-apps.sh does."""
    out = []
    for n, line in enumerate(util.slurp(f"{M}/added-apps.txt", text=True).splitlines(), 1):
        if not line.replace(" ", "") or line.startswith("#"):
            continue
        kind, file, *pairs = re.split(r" {2,}", line)
        out.append((n, kind, file, dict(p.split("=", 1) for p in pairs)))
    return out


def hotkey_words():
    """(actions, drivers, modifiers, key names) an Android hotkey profile may use: the first three are the cases of
    ThimsyHotkeyController.java in the patch, the names thimsy-padd's table of Android's key names."""
    java = arrangement.new_file(util.thimsy_patch(text=True), "frameworks/base/services/core/java/com/android/server/"
                                "policy/ThimsyHotkeyController.java")

    def cases(method):
        return set(re.findall(r'case "(\w+)":', re.search(method + r"\(.*?\n    }\n", java, re.S).group(0)))

    actions = set(re.findall(r'^    static final String [A-Z_]+ = "(\w+)";', java, re.M))
    router = util.slurp(f"{util.ROOT}/linux/src/thimsy-padd/src/core/HotkeyRouter.cpp", text=True)
    keys = re.search(r"kKeyNames\[\] = \{(.*?)\n\};", router, re.S).group(1)
    return (actions, cases("private void run"), cases("private static int metaState"),
            set(re.findall(r'\{"(\w+)", KEY_\w+\}', keys)))


def dolphin_commit(file, fields):
    """The Dolphin commit an added-apps.txt line installs: upstream's APK names it in its source
    (github.com/dolphin-emu/dolphin/tree/<commit>); tools/dolphin's build names its first 9
    characters in the file name, and tools/dolphin/build.sh pins it in full."""
    m = re.fullmatch(r"https://github\.com/dolphin-emu/dolphin/tree/([0-9a-f]{40})", fields["source"])
    if m:
        return m.group(1)
    pinned = re.search(r"^DOLPHIN_COMMIT=([0-9a-f]{40})$",
                       util.slurp(os.path.join(util.ROOT, "tools", "dolphin", "build.sh"), text=True), re.M).group(1)
    m = re.fullmatch(r"dolphin-[\d-]+-([0-9a-f]{9})-thimsy\d+\.apk", file)
    assert m and pinned.startswith(m.group(1)), (file, pinned)
    return pinned


def wanted_cores_awk(path):
    proc = util.run(["bash", "-c", 'source "$1"; wanted_cores "$2"', "-", f"{util.SCRIPTS}/modlib.sh", path])
    if proc.returncode:
        raise AssertionError(proc.stderr)
    return proc.stdout.splitlines()


def hotkey_profiles():
    """{path: profile} of the Android hotkey profiles."""
    return {p: json.loads(util.slurp(p, text=True)) for p in sorted(glob.glob(f"{M}/hotkeys/*.json"))}


class Lists(util.TestCase):
    def assertOnce(self, names, what):
        self.assertTrue(names, what)
        self.assertEqual(sorted({n for n in names if names.count(n) > 1}), [], f"{what}: named twice")

    def test_every_list_has_a_parser(self):
        # A new list needs a check here too.
        self.assertEqual(sorted(os.path.basename(p) for p in glob.glob(f"{M}/*.txt")),
                         ["added-apps.txt", "bundled-roms.txt", "esde-emulators.txt", "nano-systems.txt",
                          "pack-in-media.txt", "retroarch-cores.txt"])

    def test_nothing_is_named_twice(self):
        """A new version's line added without taking the old one out: the readers keep one of the two and say
        nothing (two emulators for an ES-DE system, two pictures for a game, two hotkey profiles for an app)."""
        apps = added_apps()
        self.assertOnce([file for _, _, file, _ in apps], "added-apps.txt's files")
        self.assertOnce([f["package"] for _, kind, _, f in apps if kind == "apk"], "added-apps.txt's packages")
        roms = br.parse(f"{M}/bundled-roms.txt")
        for base in ("nano", "1.2"):
            self.assertOnce([t.rstrip("/") for _, t, f in roms if f.get("base", base) == base],
                            f"bundled-roms.txt for {base}")
        section, names = "", []
        for line in util.slurp(f"{M}/pack-in-media.txt", text=True).splitlines():
            if line.startswith("["):
                section = line.strip()
                names.append(section)
            elif line.strip() and not line.startswith("#"):
                names.append(f"{section} {line.partition('=')[0].strip()}")
        self.assertOnce(names, "pack-in-media.txt")
        lines = [line.split("#")[0].split() for line in util.slurp(f"{M}/esde-emulators.txt", text=True).splitlines()]
        self.assertOnce([words[0] for words in lines if words], "esde-emulators.txt")
        self.assertOnce([p for profile in hotkey_profiles().values() for p in profile["packages"]],
                        "the hotkey profiles' packages")

    def test_bundled_roms(self):
        entries = br.parse(f"{M}/bundled-roms.txt")
        self.assertTrue(entries)
        br.check_names([target.rstrip("/") for _, target, _ in entries])
        for kind, target, fields in entries:
            if kind == "folder":
                continue
            br.license_for(target.rstrip("/"), f"{M}/rom-licenses", kind == "tree")
            self.assertIn(fields.get("base", "nano"), ("nano", "1.2"), target)
            if kind == "local":
                self.assertTrue(os.path.isfile(f"{M}/rom-files/{target}"), target)
            if "sha256" in fields:
                self.assertRegex(fields["sha256"], SHA, target)
            if "url" in fields:
                self.assertRegex(fields["url"], HTTPS, target)

    def test_pack_in_media(self):
        games = {t for k, t, _ in br.parse(f"{M}/bundled-roms.txt") if k != "folder"}
        media = br.parse_media(f"{M}/pack-in-media.txt", games)
        self.assertTrue(media)
        for game, info in media.items():
            for kind in br.MEDIA_DIRS:
                image = info.get(kind)
                if not image:
                    continue
                if "file" in image:
                    path = f"{M}/pack-in-art/{image['file']}"
                    self.assertTrue(os.path.isfile(path), path)
                    br.image_ext(path, util.slurp(path)[:8])
                else:
                    self.assertRegex(image["sha256"], SHA, game)
            released = info.get("released", "")
            self.assertRegex(released, r"^(\d{4}(-\d{2}-\d{2})?)?$", game)

    def test_added_apps(self):
        apps = added_apps()
        self.assertTrue(apps)
        for n, kind, file, f in apps:
            where = f"added-apps.txt:{n}"
            self.assertIn(kind, ("apk", "file"), where)
            if PLACEHOLDER not in f.get("sha256", ""):
                # A line prepared before its build fails its own test until filled (test_dolphin).
                self.assertRegex(f.get("sha256", ""), SHA, where)
            self.assertRegex(f.get("url", ""), HTTPS, where)
            self.assertIn("source", f, where)
            self.assertNotIn("/", file, where)
            if kind == "apk":
                self.assertTrue({"name", "package"} <= f.keys(), where)
                self.assertTrue(file.endswith(".apk"), where)
                # One space before game=1 made it part of the package: a game missing from Android Games.
                self.assertRegex(f["package"], r"\A\w+(\.\w+)+\Z", where)
            else:
                self.assertIn("dest", f, where)
            if f.get("game") == "1":
                self.assertEqual(kind, "apk", f"{where}: game=1 is only for apps")
        # 50-nano.sh finds the games with this pattern.
        games = [f["package"] for _, kind, _, f in apps if f.get("game") == "1"]
        pattern = [m for m in util.slurp(f"{M}/added-apps.txt", text=True).splitlines()
                   if re.match(r"^apk .*  game=1( |$)", m)]
        self.assertEqual(len(pattern), len(games))

    def test_the_installer_lists_every_added_emulator(self):
        """The installer's Heavy profile says what the full build holds: SeedlessDS was missing from it."""
        heavy = util.slurp(f"{util.ROOT}/installer/catalog/profiles/heavy.yaml", text=True)
        shown = re.findall(r"^  - \{ id: [^,]+, name: ([^,]+), systems:", heavy, re.M)
        for n, kind, _, f in added_apps():
            if kind == "apk" and f.get("game") != "1":
                self.assertTrue(any(f["name"].startswith(s) for s in shown), f"added-apps.txt:{n}: {f['name']}")

    def test_the_license_texts_nano_ships_are_here(self):
        """50-nano.sh installs Nano's notices and license texts from the repository, the GPL's among them."""
        mod = util.slurp(f"{M}/50-nano.sh", text=True)
        pairs = dict(re.findall(r'"(\S+) (\S+)"', mod.split('lic_dir="$ETC/thimsy-licenses"', 1)[1].split("; do", 1)[0]))
        self.assertEqual({"NOTICE", "ATTRIBUTION.md", "nano/NOTICE", "nano/LICENSE", "nano/liba52/COPYING"} |
                         {"mods/licenses/" + f for f in os.listdir(f"{M}/licenses")}, set(pairs))
        for path in pairs:
            self.assertTrue(os.path.isfile(os.path.join(util.ROOT, path)), path)

    # Azahar 2127.1.1's vanilla APK (azahar53): the release's own sha256 (GitHub's asset digest), checked
    # with the download; signed with the certificate 2126.2 was (APK v2 signer SHA-256 5ba2563e...0af1).
    AZAHAR = ("2127.1.1", "c344402fd9e512fd2100676cfc758198d9391b418f49020d7ba2c74e64d74c83")
    # Azahar 2127's hotkey settings ([Controls] of config.ini, InputMappingSetting.kt / default_ini.h).
    AZAHAR_HOTKEYS = {"hotkey_close", "hotkey_cycle_layout", "hotkey_enable", "hotkey_pause_resume", "hotkey_quickload",
                      "hotkey_quicksave", "hotkey_swap", "hotkey_turbo_toggle", "hotkey_turbo_hold", "hotkey_combo_button"}

    def test_azahar_pin(self):
        """The Azahar line: the vanilla APK of one release tag, named after it, its source at that tag, the
        sha256 checked, and the README's table naming the same version (licence GPL-3.0+ since 2127.0)."""
        ((file, f),) = [(file, f) for _, kind, file, f in added_apps() if f.get("package") == "org.azahar_emu.azahar"]
        m = re.fullmatch(r"https://github\.com/azahar-emu/azahar/releases/download/([^/]+)/azahar-android-vanilla-\1\.apk",
                         f["url"])
        self.assertTrue(m, f["url"])
        tag = m.group(1)
        self.assertEqual((tag, f["sha256"]), self.AZAHAR)
        self.assertEqual(file, f"azahar-{tag}.apk")
        self.assertEqual(f["source"], f"https://github.com/azahar-emu/azahar/tree/{tag}")
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn(f"| Azahar | Nintendo 3DS | {tag} | GPL-3.0+ | {f['source']} |", readme)

    def test_azahar_hotkeys_in_its_config(self):
        """Azahar 2127 reads its binds only from config/config.ini in its user folder (it moves 2126's
        preference binds there once, and not Thimsy's InputMapping_HostAxis sets): every provision rule of
        the Azahar profile writes that file's [Controls], with its own hotkey names and gamepad keycodes, and
        only while empty (mode add), so an owner's own hotkey stays."""
        with open(f"{M}/hotkeys/azahar.json", encoding="utf-8") as fh:
            profile = json.load(fh)
        rules = profile.get("provision", [])
        self.assertTrue(rules)
        for rule in rules:
            self.assertEqual(rule["file"], "${azahar}/config/config.ini")
            self.assertEqual((rule.get("format"), rule.get("section"), rule.get("mode", "add")), ("ini", "Controls", "add"))
            self.assertLessEqual(set(rule["values"]), self.AZAHAR_HOTKEYS)
            for value in rule["values"].values():
                self.assertRegex(value, r"^engine:gamepad,code:\d+$")
        # The profile's keys are the ones bound: F2 save, F4 load, F6 fast forward, F8 quit; and
        # (dslayout53-8, not a universal hotkey) L3 Swap Screens and R3 Cycle Layout, in a rule of
        # their own that follows the hotkey combo and leaves a button in use alone.
        sticks = [r for r in rules if r.get("stickClicks")]
        self.assertEqual(len(sticks), 1)
        self.assertEqual((sticks[0].get("always"), sticks[0].get("freeKey")), (True, True))
        self.assertEqual({k: int(v.rsplit(":", 1)[1]) for k, v in sticks[0]["values"].items()},
                         {"hotkey_swap": 106, "hotkey_cycle_layout": 107})
        bound = {k: int(v.rsplit(":", 1)[1]) for r in rules if not r.get("stickClicks") for k, v in r["values"].items()}
        self.assertEqual(bound, {"hotkey_quicksave": 132, "hotkey_quickload": 134, "hotkey_turbo_toggle": 136,
                                 "hotkey_close": 138})
        self.assertEqual([profile["actions"][a]["key"] for a in ("save_state", "load_state", "fast_forward", "quit")],
                         ["F2", "F4", "F6", "F8"])

    def test_malisx2_driver_id(self):
        """45-armsx2-malisx2.sh pre-installs MaliSX2 under the folder name ARMSX2 gives the release it
        downloads (CustomDriver.makeId: "armsx2libmali-" + tag + "-" + asset name less ".zip",
        lower case, anything but [A-Za-z0-9._-] as "_"), so ARMSX2 sees it as that release."""
        mod = util.slurp(f"{M}/45-armsx2-malisx2.sh", text=True)
        zip_name = re.search(r'^DRIVER_ZIP="([^"]+)"$', mod, re.M).group(1)
        driver_id = re.search(r'^DRIVER_ID="([^"]+)"$', mod, re.M).group(1)
        (entry,) = [f for _, kind, file, f in added_apps() if file == zip_name]
        m = re.fullmatch(r"https://github\.com/bmdhacks/malisx2/releases/download/([^/]+)/([^/]+)\.zip", entry["url"])
        self.assertTrue(m, entry["url"])
        tag, asset = m.groups()
        self.assertEqual(driver_id, re.sub(r"[^A-Za-z0-9._-]", "_", f"armsx2libmali-{tag}-{asset}").lower())
        self.assertEqual(entry["source"], f"https://github.com/bmdhacks/malisx2/tree/{tag}")

    def test_malisx2_earlier_releases(self):
        """Owner 2026-12-16 (malisx2up53): Nano moves the MaliSX2 an earlier build unpacked to the image's release
        (NanoMaliSx2Upgrade.cpp). Its table of earlier releases has the ones Thimsy shipped before (0.4.0 and
        0.6.1), each with the zip name, packageVersion and ARMSX2 folder that build used (makeId, as above), and
        never the release added-apps.txt ships now (that would move a driver onto itself). When the MaliSX2 line
        of added-apps.txt changes, the release it replaces goes into that table."""
        src = arrangement.new_file(util.thimsy_patch(text=True),
                                   "frameworks/base/cmds/gammaos-nano/NanoMaliSx2Upgrade.cpp")
        self.assertIsNotNone(src)
        rows = re.findall(r'\{"([0-9.]+)\+([0-9a-f]{10})", "(malisx2-[0-9.]+\.zip)", "([^"]+)", 0x([0-9a-f]{8})u,\s*'
                          r'0x([0-9a-f]{8})u\}', src)
        self.assertEqual([r[0] for r in rows], ["0.4.0", "0.6.1"])
        for version, commit, zip_name, armsx2_id, _, _ in rows:
            self.assertEqual(zip_name, f"malisx2-{version}.zip")
            tag, asset = f"v{version}", f"malisx2-{version}-{commit}"
            self.assertEqual(armsx2_id, re.sub(r"[^A-Za-z0-9._-]", "_", f"armsx2libmali-{tag}-{asset}").lower())
        (shipped,) = [file for _, kind, file, f in added_apps() if file.startswith("malisx2-")]
        self.assertNotIn(shipped, [r[2] for r in rows])
        self.assertEqual(shipped, "malisx2-0.7.1.zip")

    def test_dolphin_malisx2_mod(self):
        """45-dolphin-malisx2.sh selects the MaliSX2 zip 45-armsx2-malisx2.sh does, finds Dolphin by the file
        added-apps.txt installs, and writes the setting names of the Dolphin checked for them (DriverLibName in
        GFX.ini [Settings], GFXBackend in Dolphin.ini [Core], the driver in files/GPUDrivers/Extracted)."""
        mod = util.slurp(f"{M}/45-dolphin-malisx2.sh", text=True)
        armsx2 = util.slurp(f"{M}/45-armsx2-malisx2.sh", text=True)
        zip_of = lambda text: re.search(r'^DRIVER_ZIP="([^"]+)"$', text, re.M).group(1)
        self.assertEqual(zip_of(mod), zip_of(armsx2))
        (entry,) = [(file, f) for _, kind, file, f in added_apps() if f.get("package") == "org.dolphinemu.dolphinemu"]
        self.assertRegex(entry[0], r"^dolphin-.*\.apk$")
        self.assertIn(dolphin_commit(entry[0], entry[1]), self.DOLPHIN_MALI_DRIVERS)
        for text in ('drv="/$app/files/GPUDrivers/Extracted"', "dolphin_ini_add $cfg/GFX.ini Settings DriverLibName $lib",
                     "dolphin_ini_add $cfg/Dolphin.ini Core GFXBackend Vulkan",
                     'cfg="/sdcard/Android/data/$PKG/files/Config"'):
            self.assertIn(text, mod)

    # Dolphin builds checked to contain upstream a8fc326a6 ("Vulkan: Allow custom drivers on Mali
    # devices", 2026-10-28): SupportsCustomDriver() is true with /dev/mali0 as well as kgsl.
    # 2609-197 is 69 commits after it. The stable 2609a and 2609b releases don't have it. Each build here
    # is also checked for the driver folder and settings 45-dolphin-malisx2.sh writes.
    # 2609-382 (a33da0457, tools/dolphin's build, checked 2026-12-16) also has 847ac88a9f ("Android:
    # Allow custom drivers regardless of GPU vendor": SupportsCustomDriver() is API 28+ on arm64), the
    # driver folder files/GPUDrivers/Extracted (DirectoryInitialization.kt), GFX.ini [Settings]
    # DriverLibName (GraphicsSettings.cpp) and Dolphin.ini [Core] GFXBackend (MainSettings.cpp).
    DOLPHIN_MALI_DRIVERS = {"41799046d68b2e5ea7cfde91f122320a472b7a61": "2609-197",
                            "a33da0457293a4eafff6f7f2aabd86c739f4b58c": "2609-382"}

    def test_dolphin_loads_custom_drivers_on_mali(self):
        """The README says Dolphin can load MaliSX2 and PanVK from /sdcard/GPU Drivers. That holds only
        for a Dolphin with a8fc326a6; a new Dolphin pin must be checked and added above. No doc or mod
        comment may say Dolphin loads custom drivers on Adreno only."""
        ((file, entry),) = [(file, f) for _, kind, file, f in added_apps() if f.get("package") == "org.dolphinemu.dolphinemu"]
        commit = dolphin_commit(file, entry)
        self.assertIn(commit, self.DOLPHIN_MALI_DRIVERS,
                      "a new Dolphin: check that it has upstream a8fc326a6 (custom drivers on Mali), "
                      "else fix the README's GPU driver text")
        version = self.DOLPHIN_MALI_DRIVERS[commit]
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertRegex(readme, rf"\n\| Dolphin \| GameCube, Wii \| {re.escape(version)} \(development build\)[^|\n]*\|")
        self.assertIn("a8fc326a6", readme)
        self.assertRegex(readme, rf"The {re.escape(version)}\s+build Thimsy ships has it")
        stale = re.compile(r"Dolphin only loads\s+custom\s+drivers|can't use (it|MaliSX2) on (the RG Cube|this device)")
        paths = (glob.glob(os.path.join(util.ROOT, "*.md")) + glob.glob(f"{M}/*.sh") + glob.glob(f"{M}/*.txt"))
        for path in paths:
            self.assertNotRegex(util.slurp(path, text=True), stale, path)

    def test_notice_names_the_shipped_panvk(self):
        """NOTICE names the PanVK zip added-apps.txt downloads, as installed, and the modified source
        it is built from (review44 round 2: it still named the stock, unchanged 26.3.1 zip)."""
        ((zip_name, entry),) = [(name, f) for _, _, name, f in added_apps() if name.startswith("Mesa-PanVK-")]
        notice = re.sub(r"\s+", " ", util.slurp(os.path.join(util.ROOT, "NOTICE"), text=True))
        self.assertIn(f"/system/etc/{zip_name}", notice)
        self.assertIn(entry["source"], notice)
        self.assertNotRegex(notice, r"unchanged, as /system/etc/Mesa-PanVK")
        for other in re.findall(r"/system/etc/(Mesa-PanVK-[\w.-]+\.zip)", notice):
            self.assertEqual(zip_name, other)

    def test_retroarch_cores(self):
        path = f"{M}/retroarch-cores.txt"
        py_esde, py_nano = esde.read_cores(path), ns.read_cores(path)
        awk = wanted_cores_awk(path)
        self.assertTrue(awk)
        self.assertEqual(py_esde, py_nano)
        self.assertEqual(sorted(c + "_libretro_android.so" for c in py_esde), sorted(awk))
        self.assertEqual(len(awk), len(set(awk)), "a core is listed twice")
        for core in awk:
            self.assertRegex(core, r"^[A-Za-z0-9_\-]+_libretro_android\.so$")

    def test_core_parsers_agree_on_edge_cases(self):
        p = self.write("cores.txt", "# c\n\n  mgba   # x\nD - sameboy # y\nD -   snes9x\n\t fceumm\n# D - gone\n")
        awk = wanted_cores_awk(p)
        self.assertEqual(sorted(awk), sorted(c + "_libretro_android.so" for c in esde.read_cores(p)))
        self.assertEqual(esde.read_cores(p), ns.read_cores(p))
        self.assertEqual(sorted(awk), ["fceumm_libretro_android.so", "mgba_libretro_android.so",
                                       "sameboy_libretro_android.so", "snes9x_libretro_android.so"])

    def test_cores_lock(self):
        lock = f"{M}/retroarch-cores.lock"
        if not os.path.exists(lock):
            self.skipTest("no retroarch-cores.lock (scripts/refresh_cores.sh writes it)")
        rows = [line.split() for line in util.slurp(lock, text=True).splitlines() if line and not line.startswith("#")]
        names = [r[0] for r in rows]
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual(sorted(n for n in names if n.endswith(".so.zip")),
                         sorted(c + ".zip" for c in wanted_cores_awk(f"{M}/retroarch-cores.txt")),
                         "retroarch-cores.txt changed since the lock: run scripts/refresh_cores.sh")
        self.assertIn("info.zip", names)
        self.assertIn("PPSSPP.zip", names)
        for row in rows:
            if row[1] == "bundled":
                self.assertEqual(len(row), 2, row)
            else:
                self.assertRegex(row[1], SHA, row[0])
                self.assertEqual(len(row), 3, row)
                self.assertRegex(row[2], r"^https://buildbot\.libretro\.com/.*/" + re.escape(row[0]) + "$")
        self.assertRegex(util.slurp(lock, text=True), r"(?m)^# nightlies of \d{4}-\d{2}-\d{2}$")

    def test_esde_emulators(self):
        emulators = esde.read_emulators(f"{M}/esde-emulators.txt")
        self.assertTrue(emulators)
        for system, label in emulators.items():
            self.assertRegex(system, r"^[a-z0-9-]+$")
            self.assertTrue(label.strip())

    def test_nano_systems(self):
        systems = list(ns.parse(f"{M}/nano-systems.txt"))
        self.assertTrue(systems)
        dirs = [d for _, d, _ in systems]
        self.assertEqual(len(dirs), len(set(dirs)))
        for n, _, f in systems:
            where = f"nano-systems.txt:{n}"
            self.assertTrue({"name", "short", "icon"} <= f.keys(), where)
            self.assertRegex(f["icon"], r"^(builtin|retroarch):\S+$", where)
            if "player" not in f:
                self.assertTrue({"package", "intent", "exts"} <= f.keys(), where)
                self.assertTrue(all(e.startswith(".") for e in f["exts"].split(",")), where)

    def test_nano_players_in_catalog(self):
        if not os.path.isdir(CATALOG):
            self.skipTest(f"no Nano catalog at {CATALOG}")
        catalog = ns.read_catalog(CATALOG)
        for n, _, f in ns.parse(f"{M}/nano-systems.txt"):
            if "player" not in f:
                continue
            self.assertIn(f["player"], catalog, f"nano-systems.txt:{n}")
            player, platform_regex = catalog[f["player"]]
            exts = (ns.exts_from_regex(player.get("acceptedFilenameRegex", ""), platform_regex)
                    or ns.exts_from_regex(platform_regex))
            self.assertTrue(any(exts.split(",")), f"nano-systems.txt:{n}: no file extensions")


class Assets(util.TestCase):
    def test_hotkeys(self):
        ids = set()
        profiles = hotkey_profiles()
        self.assertTrue(profiles)
        known_actions, drivers, modifiers, key_names = hotkey_words()
        self.assertIn("disc_next", known_actions)
        self.assertIn("exit", drivers)
        for path, profile in profiles.items():
            self.assertIsInstance(profile, dict, path)
            self.assertIn("id", profile, path)
            self.assertNotIn(profile["id"], ids, path)
            ids.add(profile["id"])
            # Every action ThimsyHotkeyController runs, each with a driver, keys and modifiers it knows (HOTKEYS.md,
            # Drivers): a wrong name sends nothing, or the key without its modifier, and only the log says so.
            actions = profile.get("actions", {})
            self.assertEqual(set(actions) | {"menu"}, known_actions, path)
            # L1 + R1 + Start + Select: the key that opens the app's own menu, or why Thimsy sends none
            # (HOTKEYS.md). An app is not left out by oversight; the fallback's apps are not known.
            menu = [k for k in ("no_menu", "menu_elsewhere") if k in profile] + ["menu"] * ("menu" in actions)
            self.assertEqual(len(menu), 0 if profile["packages"] == ["*"] else 1, path)
            for why in set(menu) - {"menu"}:
                self.assertTrue(isinstance(profile[why], str) and profile[why].strip(), path)
            if "menu" in actions:
                self.assertEqual(actions["menu"].get("driver"), "key", path)
            for name, spec in actions.items():
                where = f"{path} {name}"
                self.assertIn(spec.get("driver"), drivers, where)
                if spec["driver"] in ("key", "key_toggle", "key_hold"):
                    self.assertIn(spec.get("key"), key_names, where)
                self.assertLessEqual(set(spec.get("mods", [])), modifiers, where)
                # The button that opens the app's menu by itself: L1 + R1 + Start + Select then sends the key only
                # where that button stayed from the app (HOTKEYS.md).
                if "own_button" in spec:
                    self.assertEqual(name, "menu", where)
                    self.assertIn(spec["own_button"], ("BUTTON_START", "BUTTON_SELECT"), where)
                # The key-down's repeat count (m64hk53): the key driver's only.
                if "repeat" in spec:
                    self.assertEqual(spec["driver"], "key", where)
                    self.assertIsInstance(spec["repeat"], int, where)
                    self.assertGreaterEqual(spec["repeat"], 0, where)
                if spec["driver"] == "key_sequence":
                    keys = spec.get("keys")
                    self.assertTrue(isinstance(keys, list) and keys, where)
                    for key in keys:
                        self.assertIn(key, key_names, where)
                    self.assertIsInstance(spec.get("gap_ms", 150), int, where)
                if "then" in spec:
                    # It gets no fields of its own, so a driver that needs a key would send nothing.
                    self.assertIn(spec["then"], ("exit", "force_stop"), where)

    def test_flycasts_select_opens_its_menu_by_itself(self):
        """Flycast's Select opens and closes its menu (EMU_BTN_MENU), so the menu's key after it would close it:
        both profiles say so."""
        profiles = {os.path.basename(p): v for p, v in hotkey_profiles().items()}
        linux = json.loads(util.slurp(os.path.join(util.ROOT, "mods", "hotkeys", "linux", "flycast.json"), text=True))
        for profile in (profiles["flycast.json"], linux):
            self.assertEqual(profile["actions"]["menu"]["own_button"], "BUTTON_SELECT")
        self.assertEqual({p for p, v in profiles.items() if "own_button" in v.get("actions", {}).get("menu", {})},
                         {"flycast.json"})

    def test_button_map_emulators_have_profiles(self):
        """The button map finds the emulator in front by these profiles' packages (NanoButtonMap.cpp
        emulatorForPackage): an emulator with a reader but no profile never gets a map."""
        readers = util.slurp(os.path.join(util.ROOT, "nano", "NanoButtonMapReaders.cpp"), text=True)
        fn = re.search(r"ReadResult readEmulator\(.*?\n}\n", readers, re.S)
        self.assertIsNotNone(fn)
        emulators = set(re.findall(r'if \(e == "([a-z0-9-]+)"\)', fn.group(0)))
        self.assertIn("retroarch", emulators)
        emulators.remove("portmaster")   # Linux only, known by its system (NanoButtonMap.cpp), not by a package
        packages = {profile["id"]: profile.get("packages", []) for profile in hotkey_profiles().values()}
        for e in sorted(emulators):
            self.assertTrue(packages.get(e), e)

    def test_button_map_covers_every_nano_system(self):
        """Each Nano system has a drawing in controllers.json, and its player leads to a reader: a
        RetroArch core whose retropad.json entry plays the system, or an app with a hotkey profile. GitHub has no
        AOSP tree and skips this and test_nano_players_in_catalog; NanoButtonMap_test's EveryShippedSystemHasAMap
        checks both there, with Nano's own code."""
        nano = os.path.join(util.AOSP, "frameworks/base/cmds/gammaos-nano")
        if not os.path.isdir(CATALOG):
            self.skipTest(f"no Nano catalog at {CATALOG}")
        art = json.loads(util.slurp(f"{nano}/ps3xmb/controllers/controllers.json", text=True))
        cores = json.loads(util.slurp(f"{nano}/ps3xmb/buttonmap/retropad.json", text=True))["cores"]
        profiles = {}
        for path in glob.glob(f"{M}/hotkeys/*.json"):
            with open(path) as f:
                profile = json.load(f)
            for package in profile.get("packages", []):
                profiles[package] = profile["id"]
        catalog = ns.read_catalog(CATALOG)
        for n, rom_dir, f in ns.parse(f"{M}/nano-systems.txt"):
            where = f"nano-systems.txt:{n} {rom_dir}"
            if rom_dir == "androidgames":   # the Android games have no map
                continue
            self.assertIn(art["systems"].get(rom_dir, {}).get("drawing"), art["drawings"], where)
            package = f.get("package")
            if "player" in f:
                args = " ".join(catalog[f["player"]][0]["amStartArguments"].split())
                core = ns.CORE_RE.search(args)
                if "com.retroarch.aarch64/" in args and core:
                    self.assertIn(core.group(1), cores, where)
                    self.assertIn(rom_dir, cores[core.group(1)]["systems"], where)
                    continue
                package = re.search(r"-n (\S+?)/", args).group(1)
            self.assertIn(package, profiles, where)

    def test_bootanimation(self):
        with zipfile.ZipFile(f"{M}/bootanimation/bootanimation.zip") as z:
            infos = z.infolist()
            # Android maps the frames straight out of the zip: they must be stored, not deflated.
            self.assertEqual([i.filename for i in infos if i.compress_type != zipfile.ZIP_STORED], [])
            desc = z.read("desc.txt").decode().splitlines()
            names = {i.filename for i in infos}
        width, height, fps = map(int, desc[0].split()[:3])
        self.assertTrue(width > 0 and height > 0 and fps > 0)
        parts = [line.split() for line in desc[1:] if line.strip()]
        self.assertTrue(parts)
        for p in parts:
            self.assertIn(p[0], ("p", "c"), p)
            self.assertTrue(p[1].isdigit() and p[2].isdigit(), p)
            self.assertTrue(any(n.startswith(p[3] + "/") and n.endswith(".png") for n in names), p)
            if len(p) > 4:
                self.assertRegex(p[4], r"^#[0-9a-fA-F]{6}$")

    def test_files_the_mods_install(self):
        for rel in ("keylayout/Vendor_484b_Product_1101.kl", "idc/Vendor_484b_Product_1101.idc",
                    "retroarch-shaders/rg_cube_4_3_cropped.slang", "retroarch-shaders/rg_cube_4_3_cropped.slangp",
                    "retroarch-shaders/rg_cube_8_7_cropped.slang", "retroarch-shaders/rg_cube_8_7_cropped.slangp"):
            self.assertTrue(os.path.isfile(f"{M}/{rel}"), rel)

    def test_mod_scripts(self):
        for path in sorted(glob.glob(f"{M}/*.sh")) + sorted(glob.glob(f"{util.SCRIPTS}/*.sh")):
            self.assertOk(util.run(["bash", "-n", path]))
            if not path.endswith("/modlib.sh"):   # sourced, not run
                self.assertIn("\nset -euo pipefail\n", util.slurp(path, text=True), path)
