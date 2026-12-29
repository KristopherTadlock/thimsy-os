"""Joey64: the default Nintendo 64 emulator. M64Plus FZ stays installed as a choice; the RetroArch N64 core is gone.

Data checks (nano-systems, profiles, the removed core, the hotkey profile) and the first-run hook
(mods/joey64-first-run.hook), run under sh on a temp folder in place of /data/data, /sdcard and /storage."""
import json
import os
import re
import subprocess

from tests import util

M = util.MODS
PROFILES = os.path.join(util.ROOT, "installer/catalog/profiles")
I18N = os.path.join(util.ROOT, "installer/catalog/i18n")
HOOK = os.path.join(M, "joey64-first-run.hook")
# The writers and the guard, shared with Linux's first start (CU-JOEY64-LINUX-4); setup.sh gets this file, then HOOK.
SEED = os.path.join(M, "joey64", "seed.sh")
# The hook in one piece, without the split (since SYNC57 the player slots' one, as origin/padmerge56 has it), kept to
# prove the Android output is the same bytes.
PRE_SPLIT = os.path.join(util.ROOT, "tests", "fixtures", "joey64", "first-run-pre-split.hook")
SAMPLE = os.path.join(util.ROOT, "installer/docs/protocol-samples/resolve-rg-cube-heavy.jsonl")
PACKAGE = "com.joeysretro.joey64"
FZ = "org.mupen64plusae.v3.fzurita"
CORE = "mupen64plus_next_gles3"

# Android key codes the seed uses (KeyEvent): the buttons by position, and the F keys Thimsy's profile presses.
KEYCODES = {"BACK": 4, "DPAD_UP": 19, "DPAD_DOWN": 20, "DPAD_LEFT": 21, "DPAD_RIGHT": 22,
            "BUTTON_A": 96, "BUTTON_B": 97, "BUTTON_X": 99, "BUTTON_Y": 100, "BUTTON_L1": 102, "BUTTON_R1": 103,
            "BUTTON_L2": 104, "BUTTON_START": 108, "BUTTON_SELECT": 109,
            "F2": 132, "F4": 134, "F6": 136, "F7": 137, "F8": 138}
AXIS_Z, AXIS_RZ = 11, 14
# Joey64's HotkeyAction names (controls/ControlsModel.kt): the seed names every one, because a file that leaves an
# action out gets that action's default.
HOTKEY_ACTIONS = ["Save", "Load", "NextSlot", "PrevSlot", "VolumeUp", "VolumeDown", "Mute", "UpscaleUp", "UpscaleDown",
                  "NextShader", "ShaderToggle", "PauseMenu", "Pause", "FrameAdvance", "FastForward", "SlowMotion",
                  "Rewind", "Screenshot", "Stats", "Achievements", "UndoLoad", "UndoSave", "Turbo", "DPadSwap",
                  "GameShark", "Reset", "Quit"]
N64_BUTTONS = ["A", "B", "Z", "Start", "L", "R", "DUp", "DDown", "DLeft", "DRight", "CUp", "CDown", "CLeft", "CRight"]
ROMS_URI = "content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fn64"


def text(path):
    return util.slurp(path, text=True)


def profile_ids(name):
    return re.findall(r"^\s+- \{ id: ([\w-]+),", text(f"{PROFILES}/{name}.yaml").split("cores:")[0], re.M)


def patch_section(name):
    patch = util.thimsy_patch(text=True)
    head = f"diff --git a/frameworks/base/cmds/gammaos-nano/{name} "
    return patch.split(head, 1)[1].split("\ndiff --git ", 1)[0]


def decode_preferences(data):
    """An androidx DataStore Preferences file (PreferenceMap): {key: bool | str | set of str}."""
    def varint(buf, i):
        n = shift = 0
        while True:
            b = buf[i]
            i += 1
            n |= (b & 127) << shift
            shift += 7
            if not b & 128:
                return n, i

    def fields(buf):
        i = 0
        while i < len(buf):
            tag, i = varint(buf, i)
            if tag & 7 == 0:
                value, i = varint(buf, i)
            elif tag & 7 == 2:
                n, i = varint(buf, i)
                value = buf[i:i + n]
                assert len(value) == n, "a length runs past the end"
                i += n
            else:
                raise AssertionError(f"wire type {tag & 7}")
            yield tag >> 3, value

    out = {}
    for field, entry in fields(data):
        assert field == 1
        parts = dict(fields(entry))
        key = parts[1].decode()
        (vfield, v), = list(fields(parts[2]))
        if vfield == 1:
            out[key] = bool(v)
        elif vfield == 5:   # PreferencesProto.Value: string = 5, string_set = 6 (4 is long)
            out[key] = v.decode()
        elif vfield == 6:
            out[key] = {s.decode() for f, s in fields(v) if f == 1}
        else:
            raise AssertionError(f"value field {vfield}")
    return out


class Defaults(util.TestCase):
    def test_default_n64_emulator_is_joey64(self):
        nano = [l for l in text(f"{M}/nano-systems.txt").splitlines() if l.startswith("n64 ")]
        self.assertEqual(len(nano), 1)
        self.assertIn(f"package={PACKAGE}", nano[0])
        self.assertIn(f"-n {PACKAGE}/{PACKAGE}.MainActivity -a android.intent.action.VIEW -d {{file.uri}}", nano[0])
        self.assertNotIn(FZ, nano[0])
        exts = re.search(r"exts=(\S+)", nano[0]).group(1).split(",")
        for ext in (".n64", ".v64", ".z64", ".ndd", ".d64"):
            self.assertIn(ext, exts)

    def test_es_de_table_names_m64plus_fz_and_says_why(self):
        """ES-DE has no Joey64 entry, so its table (read only by the 1.2 base's ES-DE app) keeps M64Plus FZ."""
        for system in ("n64", "n64dd"):
            line = [l for l in text(f"{M}/esde-emulators.txt").splitlines() if l.startswith(system + " ")]
            self.assertEqual(len(line), 1, system)
            self.assertIn("M64Plus FZ (Standalone)", line[0])
        self.assertIn("ES-DE has no Joey64 entry", text(f"{M}/esde-emulators.txt"))

    def test_profiles_list_it_before_m64plus_fz(self):
        for name in ("medium", "heavy"):
            ids = profile_ids(name)
            self.assertIn("joey64", ids, name)
            self.assertEqual(ids.index("joey64") + 1, ids.index("m64plus-fz"), name)
        self.assertNotIn("joey64", profile_ids("light"))
        self.assertNotIn("m64plus-fz", profile_ids("light"))

    def test_every_translation_file_names_it(self):
        files = [f for f in os.listdir(I18N) if f.endswith(".yaml")]
        self.assertGreaterEqual(len(files), 22)
        for f in files:
            self.assertIn('"Joey64": "Joey64"', text(f"{I18N}/{f}").splitlines(), f)

    def test_apk_line_is_pinned_and_from_the_official_release(self):
        lines = [l for l in text(f"{M}/added-apps.txt").splitlines() if l.startswith("apk") and PACKAGE in l]
        self.assertEqual(len(lines), 1)
        f = dict(re.findall(r"(\w+)=(\S+)", lines[0]))
        self.assertEqual(f["package"], PACKAGE)
        self.assertRegex(f["sha256"], r"^[0-9a-f]{64}$")
        self.assertTrue(f["url"].startswith("https://github.com/JoeysRetroHandhelds/Joey64/releases/download/"))
        self.assertTrue(f["source"].startswith("https://github.com/JoeysRetroHandhelds/Joey64"))
        self.assertIn(os.path.basename(f["url"]), lines[0].split()[1])
        self.assertNotIn("stays the default", text(f"{M}/added-apps.txt"))

    def test_nano_catalog_leads_with_joey64(self):
        """The N64 list has Joey64 first (the default is nano-systems.txt's line; the order is what the chooser
        shows). The 64DD list has Joey64 first and no RetroArch player."""
        n64 = patch_section("ps3xmb/daijishou/Nintendo64.json")
        after = n64.split('"playerList": [', 1)[1]
        first = re.search(r'"uniqueId": "([^"]+)"', after).group(1)
        self.assertEqual(first, f"n64.{PACKAGE}")
        dd = patch_section("ps3xmb/daijishou/Nintendo64DD.json")
        added = "\n".join(l[1:] for l in dd.splitlines() if l.startswith("+") and not l.startswith("+++"))
        players = json.loads(added)["playerList"]
        ids = [p["uniqueId"] for p in players]
        self.assertEqual(ids[0], f"n64dd.{PACKAGE}")
        self.assertEqual(ids[1], f"n64dd.{FZ}")
        self.assertFalse([i for i in ids if ".ra" in i or "mupen64plus_next" in i or "parallel_n64" in i], ids)
        p = players[0]
        self.assertIn(f"-n {PACKAGE}/{PACKAGE}.MainActivity", p["amStartArguments"])
        self.assertIn("android.intent.action.VIEW", p["amStartArguments"])
        self.assertIn("-d {file.uri}", p["amStartArguments"])
        self.assertTrue(re.search(p["acceptedFilenameRegex"], "game.ndd"))

    def test_nano_knows_joey64_as_an_n64_emulator(self):
        patch = util.thimsy_patch(text=True)
        self.assertIn('{"joey64", "n64"}', patch)          # NanoButtonMap.cpp defaultSystemFor
        # The first-launch fallback table's N64 row (NanoMenuXmb.cpp) is Joey64's too.
        self.assertIn(f'"-n {PACKAGE}/{PACKAGE}.MainActivity -a android.intent.action.VIEW -d {{file.uri}}",', patch)
        # Its small settings files are kept on the card with the other emulators' (NanoEmuSync.cpp).
        for rel in ("shared_prefs", "files/controls"):
            self.assertIn(f'{{"joey64", "{PACKAGE}", false, "{rel}", {{}}}},', patch)

    def test_m64plus_fz_is_still_installed_and_a_choice(self):
        patch = util.thimsy_patch(text=True)
        self.assertIn(f"n64.{FZ}", patch)
        self.assertIn(FZ, text(f"{M}/hotkeys/mupen64plus-fz.json"))
        self.assertIn("m64plus-fz", profile_ids("heavy"))
        self.assertIn("m64plus-fz", profile_ids("medium"))


class RetroArchCoreGone(util.TestCase):
    def test_core_is_gone_from_the_lists(self):
        for path in (f"{M}/retroarch-cores.lock", f"{M}/esde-emulators.txt", f"{M}/nano-systems.txt", SAMPLE,
                     *[f"{PROFILES}/{n}.yaml" for n in ("light", "medium", "heavy")]):
            self.assertNotIn(CORE, text(path), path)
        for line in text(f"{M}/retroarch-cores.txt").splitlines():
            self.assertNotIn(CORE, line.split("#")[0], line)
        sample = json.loads(text(SAMPLE).splitlines()[0])
        self.assertFalse([c for c in sample["cores"] if "Nintendo 64" in c["system"]])

    def test_no_n64_core_of_any_kind_is_shipped(self):
        wanted = [l.split("#")[0].split() for l in text(f"{M}/retroarch-cores.txt").splitlines()]
        names = {w[-1] for w in wanted if w}
        self.assertFalse({n for n in names if "n64" in n or "mupen64" in n or "gopher64" in n}, names)

    def test_no_translation_names_the_core(self):
        for f in os.listdir(I18N):
            if f.endswith(".yaml"):
                self.assertNotIn("Nintendo 64 (RetroArch)", text(f"{I18N}/{f}"), f)

    def test_button_map_catalogue_has_no_entry_for_it(self):
        section = patch_section("ps3xmb/buttonmap/retropad.json")
        self.assertIn('"mednafen_vb": {', section)          # the file is there, with its other cores
        self.assertNotIn(CORE, section)

    def test_the_limit_on_updated_cubes_is_documented(self):
        self.assertIn("joey64def-2", text(f"{util.ROOT}/OWNER_DECISIONS_45.md"))


class HotkeyProfile(util.TestCase):
    def profile(self):
        return json.loads(text(f"{M}/hotkeys/joey64.json"))

    def test_hotkey_profile(self):
        d = self.profile()
        self.assertEqual(d["packages"], [PACKAGE])
        a = d["actions"]
        self.assertEqual(a["save_state"], {"driver": "key", "key": "F2"})
        self.assertEqual(a["load_state"], {"driver": "key", "key": "F4"})
        self.assertEqual(a["fast_forward"], {"driver": "key_toggle", "key": "F6"})
        self.assertEqual(a["rewind"], {"driver": "none"})
        # 10 s, both builds (CU-JOEY64-LINUX-3): a quit save on a card was measured at 8 s on a Thor.
        self.assertEqual(a["quit"], {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000})
        self.assertEqual(a["disc_next"], {"driver": "none"})

    def test_profile_keys_are_the_keys_the_seed_binds(self):
        box = SeedBox(self)
        box.start()
        box.run()
        hk = json.loads(text(f"{box.files}/controls/hotkeys.json"))
        a = self.profile()["actions"]
        for action, joey in (("save_state", "Save"), ("load_state", "Load"), ("fast_forward", "FastForward"),
                             ("quit", "Quit")):
            self.assertEqual(hk["keys"][joey], KEYCODES[a[action]["key"]], action)
            self.assertIn(joey, hk["alone"], action)


class SeedBox:
    """A temp /data, /sdcard and /storage, and the hook's text run on them under sh."""

    def __init__(self, case, name="box", parts=None):
        self.case = case
        # What setup.sh holds, in order: seed.sh, then the hook (49-joey64-first-run.sh's cat).
        self.parts = parts or [SEED, HOOK]
        self.root = case.path(name)
        self.app = f"{self.root}/data/data/{PACKAGE}"
        self.files = f"{self.app}/files"
        self.log = f"{self.root}/calls.log"
        self.grant = "ok"

    def start(self):
        util.rmtree(self.root)
        os.makedirs(self.app)
        os.makedirs(f"{self.root}/sdcard")
        os.makedirs(f"{self.root}/storage/emulated")
        os.makedirs(f"{self.root}/data/system")
        return self

    def add_card(self, name="1234-ABCD", usb=False):
        """A volume: its /storage folder, its raw mount, and the block device that mount is on, which sits under
        an MMC host for the microSD slot's card and under a USB host for a drive."""
        os.makedirs(f"{self.root}/storage/{name}")
        raw = f"{self.root}/mnt/media_rw/{name}"
        os.makedirs(raw)
        # Each volume is its own device (the test folders share one): a number the stat stub in run() answers with.
        os.makedirs(f"{self.root}/dev", exist_ok=True)
        dev = os.makedev(250, 16 * (len(os.listdir(f"{self.root}/dev")) + 1))
        with open(f"{self.root}/dev/{name}", "w") as f:
            f.write(str(dev))
        disk = f"{self.root}/sys/devices/platform/{'usb1/1-1/host0' if usb else 'soc/mmc_host/mmc1'}/block/sd_{name}"
        os.makedirs(disk)
        os.makedirs(f"{self.root}/sys/dev/block", exist_ok=True)
        os.symlink(disk, f"{self.root}/sys/dev/block/{os.major(dev)}:{os.minor(dev)}")

    def script(self, stubs):
        body = "".join(text(part) for part in self.parts)
        for old in ("/data/data/", "/data/system/", "/sdcard/", "/storage/", "/mnt/media_rw/", "/sys/dev/block/"):
            body = body.replace(old, f"{self.root}{old}")
        return stubs + body + "\npost_joey64\n"

    def stubs(self):
        """The device's commands: the bridge that answers a grant, the volumes' devices."""
        return (f'stat() {{ if [ "$2" = %d ]; then cat "{self.root}/dev/${{3##*/}}"; else command stat "$@"; fi; }}\n'
                f'step() {{ echo "step $*" >>"{self.log}"; }}\n'
                f'restorecon() {{ echo "restorecon $*" >>"{self.log}"; }}\n'
                f'setprop() {{ echo "setprop $*" >>"{self.log}"; case "$2" in *"|uri_grant|"*) '
                f'a=${{2#*|uri_grant|}}; case $a in *"|@"*) '
                f'a=$(cat "{self.root}/data/system/nano_uri_grant_${{a##*@}}.txt");; esac; '
                f'echo "grant $a" >>"{self.log}";; esac; }}\n'
                'sleep() { :; }\nfsync() { :; }\n'
                'getprop() { case "$1" in sys.gammaos.nano.net_generation) echo 1;; '
                f'sys.gammaos.nano.uri_grant) echo "{self.grant}|{PACKAGE}";; esac; }}\n')

    def run(self, stubs=None, extra="", rc=0):
        """STUBS stand in for the device's commands (stubs() by default); EXTRA is put after them."""
        if stubs is None:
            stubs = self.stubs()
        proc = subprocess.run(["sh", "-c", self.script(stubs + extra)], capture_output=True, text=True)
        self.case.assertEqual(proc.returncode, rc, proc.stderr)
        return proc

    def calls(self):
        return text(self.log).splitlines() if os.path.exists(self.log) else []

    def grants(self):
        """The volume and folder of each grant asked, read from the command or, when the command names a file
        (a long card id), from that file."""
        return [c.split("|", 1)[1] for c in self.calls() if c.startswith("grant ")]

    def commands(self):
        return [c for c in self.calls() if c.startswith("setprop sys.gammaos.nano.net_cmd")]

    def tree(self):
        out = {}
        for top, _dirs, names in os.walk(self.root):
            for n in names:
                p = os.path.join(top, n)
                if p != self.log:
                    out[p] = util.slurp(p)
        return out

    def settings(self):
        return decode_preferences(util.slurp(f"{self.files}/datastore/launcher_settings.preferences_pb"))


class FirstRun(util.TestCase):
    def box(self, card=None):
        b = SeedBox(self).start()
        if card:
            b.add_card(card)
        return b

    def test_a_grant_never_outnumbers_nanos_next_command(self):
        """The bridge takes a command only when its number is above the last one's, and Nano counts in milliseconds
        since the boot: a grant numbered by the clock made it drop Nano's Wi-Fi, Bluetooth and folder commands
        until the next restart."""
        for last, first in (("", 1), ("123456|wifi_connect|home|1", 123457), ("3000123456|bt_scan", 3000123457)):
            with self.subTest(last=last):
                box = self.box()
                prop = f"{box.root}/net_cmd"
                with open(prop, "w") as f:
                    f.write(last)
                # No answer, as Nano sends one of its own while the first try waits; the second is above that too.
                box.run(extra=(
                    f'getprop() {{ case "$1" in sys.gammaos.nano.net_generation) echo 1;; '
                    f'sys.gammaos.nano.net_cmd) cat "{prop}";; esac; }}\n'
                    f'setprop() {{ [ "$1" != sys.gammaos.nano.net_cmd ] || {{ echo "setprop $*" >>"{box.log}"; '
                    f'echo "${{2%%|*}}0|wifi_scan" >"{prop}"; }}; }}\n'))
                self.assertEqual([int(c.split()[2].split("|")[0]) for c in box.commands()], [first, first * 10 + 1])

    def test_controls_are_by_position(self):
        box = self.box()
        box.run()
        all_json = json.loads(text(f"{box.files}/controls/all.json"))
        self.assertEqual(all_json["version"], 1)
        p = all_json["players"][0]
        # padmerge56: players are the Thimsy Player slot devices, by position.
        self.assertEqual(p["device"], {"kind": "pad", "descriptor": "13295b2d080291d8e751f037f844c0226cd17f35",
                                       "name": "Thimsy Player 1"})
        self.assertEqual(sorted(p["buttons"]), sorted(N64_BUTTONS))
        b = p["buttons"]
        self.assertEqual(b["A"], f"k{KEYCODES['BUTTON_A']}")      # N64 A on the bottom button (BUTTON_A)
        self.assertEqual(b["B"], f"k{KEYCODES['BUTTON_X']}")      # N64 B on the left button (BUTTON_X)
        self.assertEqual(b["Z"], f"k{KEYCODES['BUTTON_L2']}")
        self.assertEqual(b["Start"], f"k{KEYCODES['BUTTON_START']}")
        self.assertEqual(b["L"], f"k{KEYCODES['BUTTON_L1']}")
        self.assertEqual(b["R"], f"k{KEYCODES['BUTTON_R1']}")
        for d in ("UP", "DOWN", "LEFT", "RIGHT"):
            self.assertEqual(b["D" + d.title()], f"k{KEYCODES['DPAD_' + d]}")
        self.assertEqual((b["CUp"], b["CDown"]), (f"a{AXIS_RZ}-", f"a{AXIS_RZ}+"))      # the right stick
        self.assertEqual((b["CLeft"], b["CRight"]), (f"a{AXIS_Z}-", f"a{AXIS_Z}+"))
        self.assertEqual(len(all_json["players"]), 4)
        for i, player in enumerate(all_json["players"]):
            self.assertEqual(player["device"]["descriptor"],
                             ["13295b2d080291d8e751f037f844c0226cd17f35", "63a73400230e9f5a500c46059b938258c80a3140", "ebaf89b91a42c95a85e2ae083dfe15080a16ed49", "70f9eb3877ee4ad33378289473a93ebe27780933"][i])
            self.assertEqual(player["device"]["name"], f"Thimsy Player {i + 1}")
            self.assertEqual(sorted(player["buttons"]), sorted(N64_BUTTONS))

    def test_toggle_face_marker_is_written(self):
        box = self.box()
        box.run()
        self.assertEqual(text(f"{box.files}/controls/toggleface.done"), "1")

    def test_hotkeys(self):
        box = self.box()
        box.run()
        hk = json.loads(text(f"{box.files}/controls/hotkeys.json"))
        self.assertEqual(hk["version"], 5)
        self.assertEqual(hk["button"], KEYCODES["BUTTON_SELECT"])
        self.assertEqual(sorted(hk["keys"]), sorted(HOTKEY_ACTIONS))
        self.assertEqual(hk["quitTo"], "Exit")
        self.assertEqual(hk["ffMode"], "Toggle")
        self.assertFalse(hk["rewindOn"])
        # Thimsy's Quit chord is Start + Select: Joey64's own Select + Start quit is gone.
        self.assertNotIn(KEYCODES["BUTTON_START"], hk["keys"].values())
        # No two actions on the same press.
        presses = [(k in hk["alone"], v) for k, v in hk["keys"].items() if v >= 0]
        self.assertEqual(len(presses), len(set(presses)))
        self.assertEqual(hk["keys"]["PauseMenu"], KEYCODES["BACK"])
        self.assertIn("PauseMenu", hk["alone"])
        for a in hk["alone"]:
            self.assertIn(a, HOTKEY_ACTIONS)

    def test_data_files_belong_to_the_app_and_have_app_modes(self):
        box = self.box()
        box.run()
        mine = os.stat(box.app)
        for name in ("all.json", "hotkeys.json", "toggleface.done"):
            st = os.stat(f"{box.files}/controls/{name}")
            self.assertEqual((st.st_uid, st.st_gid), (mine.st_uid, mine.st_gid), name)
            self.assertEqual(st.st_mode & 0o777, 0o660, name)
        self.assertEqual(os.stat(f"{box.files}/controls").st_mode & 0o777, 0o771)
        self.assertEqual(os.stat(box.files).st_mode & 0o777, 0o771)
        self.assertTrue(any(c.startswith("restorecon") for c in box.calls()))

    def test_without_a_card_it_answers_the_roms_folder_only(self):
        box = self.box()
        box.run()
        self.assertEqual(box.grants(), ["primary|ROMs/n64"])
        s = box.settings()
        self.assertEqual(s["rom_folders"], {ROMS_URI})
        self.assertTrue(s["import_asked"])
        self.assertEqual(set(s), {"rom_folders", "import_asked"})   # Joey64 still asks where to keep saves
        self.assertFalse(os.path.exists(f"{box.app}/shared_prefs/data_folder.xml"))   # its own storage until it asks
        self.assertTrue(os.path.isdir(f"{box.root}/sdcard/ROMs/n64"))
        self.assertEqual(os.stat(f"{box.files}/datastore/launcher_settings.preferences_pb").st_mode & 0o777, 0o660)

    def test_androidx_reads_the_settings_file_as_joey64_types_it(self):
        """The file parsed by androidx DataStore's own PreferencesProto (the prebuilt jar Joey64's version is
        built against): rom_folders a string set, data_folder a string, the answers booleans. The decoder above
        is only this test's reading; review51 found the hook and it agreeing on the wrong field numbers."""
        jar = os.path.join(util.AOSP, "prebuilts/sdk/current/androidx/m2repository/androidx/datastore/"
                           "datastore-preferences-core-jvm/1.1.0-beta01/datastore-preferences-core-jvm-1.1.0-beta01.jar")
        if not os.path.isfile(jar):
            self.skipTest(f"no {jar} (set AOSP to the GammaOS tree)")
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        box = self.box("1234-ABCD")
        box.run()
        work = self.path("pbcheck")
        os.makedirs(work, exist_ok=True)
        with open(f"{work}/PbCheck.java", "w") as f:
            f.write("""import androidx.datastore.preferences.PreferencesProto.*;
import java.io.FileInputStream;
import java.util.Map;
import java.util.TreeMap;
public class PbCheck {
    public static void main(String[] a) throws Exception {
        PreferenceMap m = PreferenceMap.parseFrom(new FileInputStream(a[0]));
        for (Map.Entry<String, Value> e : new TreeMap<>(m.getPreferencesMap()).entrySet())
            System.out.println(e.getKey() + " " + e.getValue().getValueCase() + " " +
                (e.getValue().getValueCase() == Value.ValueCase.STRING_SET
                    ? e.getValue().getStringSet().getStringsList().toString() : ""));
    }
}
""")
        self.assertOk(util.run([javac, "-nowarn", "-cp", jar, "-d", work, f"{work}/PbCheck.java"], timeout=300))
        proc = self.assertOk(util.run([java, "-cp", f"{work}:{jar}", "PbCheck",
                                       f"{box.files}/datastore/launcher_settings.preferences_pb"]))
        kinds = {l.split(" ")[0]: l.split(" ")[1] for l in proc.stdout.splitlines()}
        self.assertEqual(kinds, {"data_asked": "BOOLEAN", "data_folder": "STRING", "import_asked": "BOOLEAN",
                                 "rom_folders": "STRING_SET"})
        self.assertIn("primary%3AROMs%2Fn64]", proc.stdout)

    def test_with_a_card_the_data_folder_is_on_the_card(self):
        for card in ("1234-ABCD", "00000000-0000-0000-0000-000000000003"):   # the long form needs a 2-byte length
            with self.subTest(card=card):
                box = self.box(card)
                box.run()
                self.assertEqual(box.grants(), ["primary|ROMs/n64", f"{card}|emulator_config/joey64"])
                s = box.settings()
                self.assertEqual(s["data_folder"],
                                 f"content://com.android.externalstorage.documents/tree/{card}%3Aemulator_config%2Fjoey64")
                self.assertTrue(s["data_asked"])
                self.assertTrue(s["import_asked"])
                self.assertNotIn("setup_done", s)          # the RetroAchievements sign-in is still offered
                self.assertTrue(os.path.isdir(f"{box.root}/storage/{card}/emulator_config/joey64"))

    def test_with_a_card_joey64_really_uses_the_cards_folder(self):
        """Joey64 0.2.14 keeps its data where shared_prefs/data_folder.xml's "tree" says (DataFolders.treeUri); the
        DataStore's data_folder is only its copy, and data_asked skips the question that sets it (review51)."""
        card = "1234-ABCD"
        box = self.box(card)
        box.run()
        xml = text(f"{box.app}/shared_prefs/data_folder.xml")
        uri = f"content://com.android.externalstorage.documents/tree/{card}%3Aemulator_config%2Fjoey64"
        self.assertIn(f'<string name="tree">{uri}</string>', xml)
        self.assertTrue(xml.startswith("<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>"))
        self.assertEqual(box.settings()["data_folder"], uri)
        st, mine = os.stat(f"{box.app}/shared_prefs/data_folder.xml"), os.stat(box.app)
        self.assertEqual((st.st_uid, st.st_gid), (mine.st_uid, mine.st_gid))
        self.assertEqual(st.st_mode & 0o777, 0o660)
        self.assertEqual(os.stat(f"{box.app}/shared_prefs").st_mode & 0o777, 0o771)

    def test_a_card_whose_grant_fails_writes_no_data_folder_file(self):
        box = self.box("1234-ABCD")
        box.grant = "fail"
        box.run()
        self.assertFalse(os.path.exists(f"{box.app}/shared_prefs/data_folder.xml"))

    def test_a_link_in_the_apps_folders_is_never_written_through(self):
        """Root never writes through a link Joey64's folder holds (review51): the first run is left to Joey64."""
        box = self.box()
        os.makedirs(f"{box.files}")
        outside = self.path("outside")
        os.makedirs(outside)
        os.symlink(outside, f"{box.files}/controls")
        box.run()
        self.assertEqual(os.listdir(outside), [])
        self.assertFalse(os.path.exists(f"{box.files}/datastore"))
        self.assertTrue(any("is a link" in c for c in box.calls()))

    def test_a_long_card_id_goes_in_an_argument_file(self):
        """The command property holds 91 characters: the Cube's UUID card makes the argument too long, so the command
        names a file in /data/system (NanoUriGrant.argFile) and the file is gone after the answer."""
        card = "00000000-0000-0000-0000-000000000003"
        box = self.box(card)
        box.run()
        commands = box.commands()
        self.assertEqual(len(commands), 2)
        self.assertNotIn("@", commands[0])                      # the ROMs folder fits in the property
        self.assertRegex(commands[1], rf"\|uri_grant\|{PACKAGE}\|@[0-9]{{1,24}}$")
        self.assertTrue(all(len(c.split(" ", 2)[2]) <= 91 for c in commands), commands)
        self.assertEqual(box.grants()[1], f"{card}|emulator_config/joey64")
        self.assertEqual(os.listdir(f"{box.root}/data/system"), [])

    def test_a_usb_drive_is_not_the_card(self):
        box = self.box()
        box.add_card("AAAA-0001", usb=True)
        box.run()
        self.assertEqual(box.grants(), ["primary|ROMs/n64"])
        self.assertEqual(set(box.settings()), {"rom_folders", "import_asked"})
        self.assertFalse(os.path.exists(f"{box.root}/storage/AAAA-0001/emulator_config"))
        # With the slot's card in as well, the card is the one used, whichever is listed first.
        box = self.box()
        box.add_card("AAAA-0001", usb=True)
        box.add_card("BBBB-0002")
        box.run()
        self.assertEqual(box.grants(), ["primary|ROMs/n64", "BBBB-0002|emulator_config/joey64"])

    def test_system_server_accepts_joey64_folders(self):
        """NanoUriGrant.APPS lists the apps whose folders it grants: without Joey64 in it every grant is refused."""
        patch = util.thimsy_patch(text=True)
        m = re.search(r"final class NanoUriGrant \{.*?APPS = \{(.*?)\};", patch, re.S)
        self.assertIsNotNone(m)
        self.assertIn(f'"{PACKAGE}"', m.group(1))

    def test_a_refused_grant_leaves_the_questions_to_joey64(self):
        box = self.box()
        box.grant = "fail"
        box.run()
        self.assertTrue(os.path.exists(f"{box.files}/controls/all.json"))     # controls need no grant
        self.assertFalse(os.path.exists(f"{box.files}/datastore/launcher_settings.preferences_pb"))
        self.assertTrue([c for c in box.calls() if c.startswith("step warning")])
        # The next run (setup again) tries the grant, and the controls it made stay as they are.
        before = util.slurp(f"{box.files}/controls/all.json")
        box.grant = "ok"
        box.run()
        self.assertEqual(util.slurp(f"{box.files}/controls/all.json"), before)
        self.assertEqual(box.settings()["rom_folders"], {ROMS_URI})

    def test_a_card_whose_grant_fails_keeps_the_data_question(self):
        box = self.box("1234-ABCD")
        # The ROMs grant answers ok, the card's does not: only the ROMs folder is set.
        stubs = (f'stat() {{ if [ "$2" = %d ]; then cat "{box.root}/dev/${{3##*/}}"; else command stat "$@"; fi; }}\n'
                 f'step() {{ echo "step $*" >>"{box.log}"; }}\nrestorecon() {{ :; }}\nsleep() {{ :; }}\nfsync() {{ :; }}\n'
                 f'setprop() {{ case "$2" in *"|1234-ABCD|"*) echo fail >"{box.root}/answer";; '
                 f'*) echo ok >"{box.root}/answer";; esac; }}\n'
                 'getprop() { case "$1" in sys.gammaos.nano.net_generation) echo 1;; sys.gammaos.nano.uri_grant) '
                 f'echo "$(cat "{box.root}/answer" 2>/dev/null)|{PACKAGE}";; esac; }}\n')
        box.run(stubs)
        self.assertEqual(set(box.settings()), {"rom_folders", "import_asked"})

    def test_a_used_profile_is_never_touched(self):
        box = self.box("1234-ABCD")
        os.makedirs(f"{box.files}/datastore")
        with open(f"{box.files}/datastore/launcher_settings.preferences_pb", "wb") as f:
            f.write(b"\x0a\x00")
        os.makedirs(f"{box.files}/controls")
        with open(f"{box.files}/controls/hotkeys.json", "w") as f:
            f.write('{"version": 5}')
        before = box.tree()
        box.run()
        self.assertEqual(box.tree(), before)
        self.assertEqual(box.calls(), [])

    def test_used_hotkeys_or_controls_alone_are_not_overwritten(self):
        for existing in ("all.json", "hotkeys.json"):
            with self.subTest(existing=existing):
                box = self.box()
                os.makedirs(f"{box.files}/controls")
                with open(f"{box.files}/controls/{existing}", "w") as f:
                    f.write("{}")
                box.run()
                self.assertEqual(text(f"{box.files}/controls/{existing}"), "{}")
                # padmerge56 M6: per-file - the other files are still made;
                # toggleface.done only when the hook itself wrote all.json.
                want = {"all.json", "hotkeys.json", "connecting.json"}
                if existing != "all.json":
                    want.add("toggleface.done")
                self.assertEqual(set(os.listdir(f"{box.files}/controls")), want)

    def test_second_run_changes_nothing(self):
        box = self.box("1234-ABCD")
        box.run()
        before = box.tree()
        calls = len(box.calls())
        box.run()
        self.assertEqual(box.tree(), before)
        self.assertEqual(len(box.calls()), calls)

    def test_no_app_folder_does_nothing(self):
        box = self.box()
        util.rmtree(box.app)
        box.run()
        self.assertEqual(box.calls(), [])
        self.assertFalse(os.path.exists(f"{box.root}/sdcard/ROMs"))

    def test_roms_folder_is_the_one_nano_gives_the_n64_system(self):
        lines = [l for l in text(f"{M}/nano-systems.txt").splitlines() if f"package={PACKAGE}" in l]
        self.assertEqual([l.split()[0] for l in lines], ["n64"])
        self.assertIn("\nJOEY64_ROMS=n64\n", text(HOOK))

    def test_hook_text_parses_and_holds_no_personal_data(self):
        for path in (SEED, HOOK):
            proc = subprocess.run(["sh", "-n", path], capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0, (path, proc.stderr))
            body = text(path).lower()
            for word in ("krist", "password", "apikey", "/home/", "gmail"):
                self.assertNotIn(word, body, (path, word))

    def test_the_writers_and_the_guard_are_defined_only_in_seed_sh(self):
        """One copy of the writers for both builds (CU-JOEY64-LINUX-4): the hook calls them, Linux's joey64-run too."""
        for fn in ("joey64_byte", "joey64_vlen", "joey64_varint", "joey64_pb_put", "joey64_write", "joey64_player",
                   "joey64_controls", "joey64_seed_guard"):
            with self.subTest(fn=fn):
                self.assertRegex(text(SEED), rf"(?m)^{fn}\(\) \{{")
                self.assertNotRegex(text(HOOK), rf"(?m)^{fn}\(\)")
        for fn in ("joey64_uri_grant", "joey64_card", "joey64_first_run", "post_joey64"):
            with self.subTest(fn=fn):
                self.assertRegex(text(HOOK), rf"(?m)^{fn}\(\) \{{")
                self.assertNotRegex(text(SEED), rf"(?m)^{fn}\(\)")
        # The guard reports through its caller's function, never Android's step itself.
        self.assertNotIn("step ", text(SEED))
        self.assertIn('joey64_seed_guard "$ds" step ', text(HOOK))
        self.assertIn("SPDX-License-Identifier: Apache-2.0", text(SEED))

    def test_the_split_hook_writes_the_bytes_the_whole_one_did(self):
        """Golden: seed.sh plus the hook give every file, mode and call the pre-split hook gave (review: the split
        must not change Android's first run), with and without a card, a refused grant and a used profile."""
        def outcome(parts, card, grant, used):
            box = SeedBox(self, "golden-" + ("new" if len(parts) == 2 else "old"), parts).start()
            if card:
                box.add_card(card)
            box.grant = grant
            if used:
                os.makedirs(f"{box.files}/datastore")
                with open(f"{box.files}/datastore/launcher_settings.preferences_pb", "wb") as f:
                    f.write(b"\x0a\x00")
            box.run()
            def norm(s):
                # The run's own numbers: the root, the command's sequence (changed on purpose since the split:
                # test_a_grant_never_outnumbers_nanos_next_command), and a long card id's file token
                # ("$(date +%s)$$$n", in the file's name and in the command's "<package>|@<token>").
                s = s.replace(box.root, "<root>")
                s = re.sub(r"net_cmd [0-9]+\|", "net_cmd N|", s)
                s = re.sub(r"nano_uri_grant_[0-9]+", "nano_uri_grant_N", s)
                return re.sub(r"\|@[0-9]+", "|@N", s)
            tree = {norm(p): data for p, data in box.tree().items()}
            modes = {}
            for top, dirs, names in os.walk(box.root):
                for n in dirs + names:
                    p = os.path.join(top, n)
                    if p != box.log:
                        modes[norm(p)] = os.lstat(p).st_mode
            # The one call changed on purpose since the split: -D, or an app's data folder keeps its old labels
            # (REFACTORING-436).
            calls = [re.sub(r"^restorecon -R ", "restorecon -RD ", norm(c)) for c in box.calls()]
            return tree, modes, calls
        for card in (None, "1234-ABCD", "00000000-0000-0000-0000-000000000003"):
            for grant in ("ok", "fail"):
                for used in (False, True):
                    with self.subTest(card=card, grant=grant, used=used):
                        self.assertEqual(outcome([SEED, HOOK], card, grant, used),
                                         outcome([PRE_SPLIT], card, grant, used))

    def test_a_fifo_in_the_apps_folders_is_never_written_through(self):
        """The shared guard also refuses a name that is neither a file nor a folder (a FIFO would block the seed)."""
        box = self.box()
        os.makedirs(f"{box.files}/controls")
        os.mkfifo(f"{box.files}/controls/all.json")
        box.run()
        self.assertFalse(os.path.exists(f"{box.files}/controls/hotkeys.json"))
        self.assertFalse(os.path.exists(f"{box.files}/datastore"))
        self.assertTrue(any("not a file or a folder" in c for c in box.calls()))

    def test_a_setup_cut_short_is_made_whole_by_the_next_one(self):
        """The power goes at any rename, owner or label step: no file is there half written, the settings file (which
        marks the profile as used, for good) is not there yet, and the next setup ends as one that was never cut."""
        box = self.box("1234-ABCD")
        box.run()
        whole = box.tree()
        self.assertEqual(len(box.settings()), 4)
        count = self.path("count")
        for command, least in (("mv", 7), ("chown", 6), ("restorecon", 2)):
            for n in range(1, 30):
                with self.subTest(command=command, n=n):
                    box = self.box("1234-ABCD")
                    if os.path.exists(count):
                        os.unlink(count)
                    # The Nth COMMAND ends the whole shell instead of running.
                    cut = (f'{command}() {{ echo x >>"{count}"; if [ "$(wc -l <"{count}")" -ge {n} ]; then '
                           f'kill -9 $$; exit 1; fi; command {command} "$@"; }}\n')
                    if command == "restorecon":
                        cut = cut.replace("command restorecon", ": ")
                    proc = subprocess.run(["sh", "-c", box.script(box.stubs() + cut)], capture_output=True, text=True)
                    if proc.returncode == 0:
                        break
                    left = {p: data for p, data in box.tree().items() if not p.endswith((".thimsy-seed", ".answers"))}
                    self.assertEqual(left, {p: whole.get(p) for p in left})
                    self.assertFalse(os.path.exists(f"{box.files}/datastore/launcher_settings.preferences_pb"))
                    box.run()
                    self.assertEqual(box.tree(), whole)
            self.assertGreater(n, least, command)

    def test_everything_is_stored_and_joey64s_own_before_the_settings_file_is_there(self):
        """Each file is on the storage before it gets its name, and every folder and file, also a folder a setup cut
        short left root's, has Joey64's owner and label before the file that keeps the next setup away."""
        box = self.box("1234-ABCD")
        for d in ("files/controls", "files/datastore", "shared_prefs"):
            os.makedirs(f"{box.app}/{d}")
        box.run(extra="".join(f'{c}() {{ echo "{c} $*" >>"{box.log}"; {then}; }}\n' for c, then in (
            ("fsync", ":"), ("mv", 'command mv "$@"'), ("chown", ":"))))
        calls = box.calls()
        moves = [(i, c.split(" ")[2]) for i, c in enumerate(calls) if c.startswith("mv ")]
        self.assertEqual(len(moves), 7)
        for i, source in moves[:-1]:
            self.assertIn(f"fsync {source}", calls[:i])
        last, source = moves[-1]
        settings = f"{box.files}/datastore/launcher_settings.preferences_pb"
        self.assertEqual(source, f"{settings}.answers")
        mine = os.stat(box.app)
        owner = f"{mine.st_uid}:{mine.st_gid}"
        for p in (box.files, f"{box.files}/datastore", f"{settings}.answers", f"{box.app}/shared_prefs",
                  f"{box.app}/shared_prefs/data_folder.xml"):
            self.assertIn(f"chown {owner} {p}", calls[:last])
        self.assertIn(f"chown -hR {owner} {box.files}/controls", calls[:last])
        for p in (box.files, f"{box.app}/shared_prefs"):
            self.assertIn(f"restorecon -RD {p}", calls[:last])

    def test_a_data_folder_that_is_already_set_is_kept(self):
        """Nano may have brought data_folder.xml back from a card before setup answers the questions. The player's own
        folder stays and Joey64 asks about it; the folder setup would give is simply answered."""
        tree = "content://com.android.externalstorage.documents/tree/1234-ABCD%3A"
        for folder, asked in (("My%20saves", False), ("emulator_config%2Fjoey64", True)):
            with self.subTest(folder=folder):
                box = self.box("1234-ABCD")
                os.makedirs(f"{box.app}/shared_prefs")
                xml = f'<map>\n    <string name="tree">{tree}{folder}</string>\n</map>\n'.encode()
                with open(f"{box.app}/shared_prefs/data_folder.xml", "wb") as f:
                    f.write(xml)
                box.run()
                self.assertEqual(util.slurp(f"{box.app}/shared_prefs/data_folder.xml"), xml)
                self.assertEqual("data_asked" in box.settings(), asked)
                self.assertEqual("data_folder" in box.settings(), asked)
                self.assertEqual(len(box.grants()), 2 if asked else 1)

    def test_a_file_that_cannot_be_written_is_not_answered_for(self):
        """A failing disk. Without data_folder.xml the data folder's question stays open (answered, Joey64 would keep
        the saves inside and never ask), and without the controls or the settings file the next setup tries again."""
        for name, keys in (("data_folder.xml", {"rom_folders", "import_asked"}), ("hotkeys.json", None),
                           ("launcher_settings.preferences_pb.answers", None)):
            with self.subTest(name=name):
                box = self.box("1234-ABCD")
                full = f'fsync() {{ case $1 in */{name}.thimsy-seed) return 1;; esac; }}\n'
                box.run(extra=full, rc=0 if keys else 1)
                self.assertFalse([p for p in box.tree() if p.endswith((name, ".thimsy-seed"))])
                self.assertTrue(os.path.isfile(f"{box.files}/controls/all.json"))
                if keys:
                    self.assertEqual(set(box.settings()), keys)
                    continue
                self.assertTrue(any("could not all be written" in c for c in box.calls()))
                box.run()
                self.assertEqual(len(box.settings()), 4)
                self.assertTrue(os.path.isfile(f"{box.files}/controls/hotkeys.json"))

    def test_the_mod_script_hooks_joey64_on_the_nano_base_only(self):
        script = text(f"{M}/49-joey64-first-run.sh")
        self.assertIn('cat "$MODS/joey64/seed.sh" "$MODS/joey64-first-run.hook" >"$steps"', script)
        self.assertIn('apps_list "$SYSTEM" hook "$PKG" post_joey64', script)
        self.assertIn("is_nano_base", script)
