"""mods/dolphin-replace.hook (Thimsy's Dolphin in place of one signed with another key, data kept), run under sh
on stand-in folders: /data/data, /data/media/0/Android/data, the card, and a fake pm that installs, refuses
an APK with another key and uninstalls the way Android does (uninstalling deletes both of the app's folders,
installing gives it a new user id and fresh cache folders)."""
import os
import re
import subprocess

from tests import util

HOOK = os.path.join(util.MODS, "dolphin-replace.hook")
PKG = "org.dolphinemu.dolphinemu"
APK = "/system/etc/dolphin-2609-382-a33da0457-thimsy3.apk"
OLD_UID, NEW_UID = 10089, 10123

# The old Dolphin's files: app folder and Android/data folder (relative to each), and the card.
OLD_DATA = {
    "files/GPUDrivers/Extracted/meta.json": '{"libraryName": "libvulkan_malisx2.so"}',
    "files/GPUDrivers/Extracted/libvulkan_malisx2.so": "driver",
    "files/Sys/GC/font_western.bin": "font",
    "shared_prefs/org.dolphinemu.dolphinemu_preferences.xml": "<map>sysDirectoryVersion</map>",
    "databases/a name with spaces.db": "database",
    ".hidden/of dolphin": "hidden",
    "cache/old-cache.bin": "old cache",
    "code_cache/old.prof": "old code cache",
}
OLD_EXT = {
    "files/Config/Dolphin.ini": "[Core]\nGFXBackend = Vulkan\n",
    "files/Config/GFX.ini": "[Settings]\nDriverLibName = libvulkan_malisx2.so\n",
    "files/Config/Hotkeys.ini": "[Hotkeys1]\nGeneral/Toggle Pause = `F6`\n",
    "files/GameSettings/GALE01.ini": "[Video_Settings]\n",
    "files/StateSaves/GALE01.s01": "state",
    "files/Wii/title/00000001/data.bin": "nand",
}
SAVE = "files/StateSaves/GALE01.s01"
# What comes back of the app folder: all but its caches.
KEPT_DATA = {k: v for k, v in OLD_DATA.items() if not k.startswith(("cache/", "code_cache/"))}
CARD_GC = "storage/1234-ABCD/emulator_config/dolphin/GC"

PM = r'''
# Power lost right before the Nth command that changes something (state/cut_at): the whole run is gone.
cut() {
    [ -e @ROOT@/state/cut_at ] || return 0
    echo x >>@ROOT@/state/steps
    [ "$(($(wc -l <@ROOT@/state/steps)))" -ne "$(cat @ROOT@/state/cut_at)" ] || { : >@ROOT@/state/cut; kill -9 $$; exit 1; }
}
cp() {
    cut
    case "$*" in *"$(cat @ROOT@/state/cp_fails 2>/dev/null || echo nothing)"*) return 1 ;; esac
    command cp "$@"
}
mv() { cut; command mv "$@"; }
pm() {
    [ "$1" = path ] || cut
    st=@ROOT@/state; echo "pm $*" >>@ROOT@/calls.log
    case "$1" in
    path)
        # state/reinstalled: the same APK was installed over itself, so its folder has another name.
        [ "$2" = @PKG@ ] && [ -f $st/base.apk ] || return 1
        if [ -e $st/reinstalled ]; then command cp $st/base.apk $st/again.apk; echo "package:$st/again.apk"
        else echo "package:$st/base.apk"; fi ;;
    install)
        if [ "$2" = -r ]; then
            case "$(cat $st/mode 2>/dev/null)" in
            success) command cp "$3" $st/base.apk; echo Success ;;
            downgrade) echo "Failure [INSTALL_FAILED_VERSION_DOWNGRADE]" ;;
            *) echo "Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: Existing package @PKG@ signatures do not match newer version; ignoring!]" ;;
            esac
        elif [ -e $st/install_fails ]; then
            echo "Failure [INSTALL_FAILED_INTERNAL_ERROR]"
        else
            command cp "$2" $st/base.apk; echo @NEW@ >$st/uid
            command mkdir -p @ROOT@/data/data/@PKG@/cache @ROOT@/data/data/@PKG@/code_cache
            echo new >@ROOT@/data/data/@PKG@/cache/new-cache.bin
            echo Success
        fi ;;
    uninstall)
        if [ -e $st/uninstall_fails ]; then echo "Failure [DELETE_FAILED_INTERNAL_ERROR]"; return 0; fi
        # state/uninstall_breaks: Android's system process dies after the app folder is gone; pm has no answer.
        if [ -e $st/uninstall_breaks ]; then
            command rm -rf @ROOT@/data/data/@PKG@
            echo "cmd: Failure calling service package: Broken pipe (32)"; return 224
        fi
        # state/cut_uninstall: power lost with only these paths deleted yet.
        if [ -e $st/cut_uninstall ]; then
            for d in $(cat $st/cut_uninstall); do command rm -rf "@ROOT@/$d"; done
            kill -9 $$; exit 1
        fi
        # Android deletes the data first: power can go between the folders and before the package is forgotten.
        command rm -rf @ROOT@/data/data/@PKG@; cut
        command rm -rf @ROOT@/data/media/0/Android/data/@PKG@/files/Config; cut
        command rm -rf @ROOT@/data/media/0/Android/data/@PKG@/files/StateSaves; cut
        command rm -rf @ROOT@/data/media/0/Android/data/@PKG@; cut
        command rm -rf $st/base.apk $st/uid
        echo Success ;;
    esac
}
pidof() { [ "$1" = @PKG@ ] && [ -e @ROOT@/state/running ]; }
stat() {
    if [ "$1 $2" = "-c %u" ] && [ "$3" = @ROOT@/data/data/@PKG@ ]; then cat @ROOT@/state/uid; else command stat "$@"; fi
}
chown() {
    cut
    echo "chown $*" >>@ROOT@/calls.log
    case "$*" in *shared_prefs*) [ ! -e @ROOT@/state/chown_fails ] ;; esac
}
restorecon() { cut; echo "restorecon $*" >>@ROOT@/calls.log; [ ! -e @ROOT@/state/restorecon_fails ]; }
sync() { cut; echo sync >>@ROOT@/calls.log; [ ! -e @ROOT@/state/sync_fails ]; }
# Power lost while a copy is deleted: the part of it state/cut_in_delete names is gone, the rest stays.
rm() {
    local d part
    cut
    part=$(cat @ROOT@/state/cut_in_delete 2>/dev/null)
    for d in "$@"; do
        case "$d" in
        @ROOT@/data/thimsy_replace/*) [ -z "$part" ] || [ ! -e "$d/$part" ] || { command rm -rf "$d/$part"; exit 0; } ;;
        esac
    done
    command rm "$@"
}
step() { echo "step $*" >>@ROOT@/calls.log; }
df() { printf 'Filesystem 1K-blocks Used Available Use%% Mounted on\n/dev/block/dm-5 100000000 1000 %s 1%% /data\n' \
    "$(cat @ROOT@/state/free 2>/dev/null || echo 50000000)"; }
'''


def text(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def tree(top):
    """{relative path: contents, or ("link", target) for a link} under TOP, links not followed."""
    out = {}
    for dirpath, dirs, files in os.walk(top):
        for name in files + [d for d in dirs if os.path.islink(os.path.join(dirpath, d))]:
            p = os.path.join(dirpath, name)
            rel = os.path.relpath(p, top)
            out[rel] = ("link", os.readlink(p)) if os.path.islink(p) else text(p)
    return out


class Box:
    def __init__(self, case, name="box"):
        self.case = case
        self.root = case.path(name)
        self.data = f"{self.root}/data/data/{PKG}"
        self.ext = f"{self.root}/data/media/0/Android/data/{PKG}"
        self.stash = f"{self.root}/data/thimsy_replace/{PKG}"
        self.state = f"{self.root}/state"
        self.log = f"{self.root}/calls.log"
        os.makedirs(self.state)
        os.makedirs(f"{self.root}/system/etc")
        with open(f"{self.root}{APK}", "w") as f:
            f.write("thimsy-apk")
        os.makedirs(f"{self.root}/data/media/0/Android/data")

    def put(self, top, files):
        for rel, body in files.items():
            p = os.path.join(top, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w") as f:
                f.write(body)

    def flag(self, name, value=""):
        with open(f"{self.state}/{name}", "w") as f:
            f.write(value)

    def unflag(self, name):
        if os.path.exists(f"{self.state}/{name}"):
            os.remove(f"{self.state}/{name}")

    def old_dolphin(self, apk="upstream-apk"):
        """Upstream's Dolphin, used: its two folders, and Move Emulator Files' link to the card."""
        self.put(self.data, OLD_DATA)
        self.put(self.ext, OLD_EXT)
        self.put(f"{self.root}/{CARD_GC}", {"USA/Card A/MemoryCardA.USA.raw": "card"})
        os.symlink(f"/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC", f"{self.ext}/files/GC")
        with open(f"{self.state}/base.apk", "w") as f:
            f.write(apk)
        self.flag("uid", str(OLD_UID))
        return self

    def script(self):
        body = text(HOOK).replace("DOLPHIN_REPLACE_APK=@APK@", f"DOLPHIN_REPLACE_APK={APK}")
        # The hook's absolute paths are all in its DOLPHIN_REPLACE_* settings.
        for old in ("=/data/", "=/system/etc/"):
            body = body.replace(old, f"={self.root}{old[1:]}")
        stubs = PM.replace("@ROOT@", self.root).replace("@PKG@", PKG).replace("@NEW@", str(NEW_UID))
        return stubs + body + "\ndolphin_replace\n"

    def run(self):
        proc = subprocess.run(["sh", "-c", self.script()], capture_output=True, text=True)
        self.case.assertEqual(proc.returncode, 0, proc.stderr)
        return proc

    def run_cut(self, at):
        """A run that loses power right before its command number AT; False when it ended before that."""
        self.flag("cut_at", str(at))
        for name in ("steps", "cut"):
            self.unflag(name)
        subprocess.run(["sh", "-c", self.script()], capture_output=True, text=True)
        self.unflag("cut_at")
        return os.path.exists(f"{self.state}/cut")

    def cut_uninstall(self, *gone):
        """A run that loses power in pm uninstall, with only the paths GONE (under the root) deleted yet."""
        self.flag("cut_uninstall", " ".join(gone))
        subprocess.run(["sh", "-c", self.script()], capture_output=True, text=True)
        self.unflag("cut_uninstall")
        self.case.assertTrue(os.path.exists(f"{self.stash}/uninstalling"))

    def play(self, body):
        """Dolphin writes every save it had under its old name (new files where they are gone), and a state of
        another game."""
        self.put(self.ext, {SAVE: body, "files/Wii/title/00000001/data.bin": body, "files/StateSaves/GZLE01.s01": body})

    def aside(self, kind):
        """The folders kept aside under KIND (kept: the data from before; new: what was saved since)."""
        top = f"{self.root}/data/thimsy_replace"
        names = sorted(os.listdir(top)) if os.path.isdir(top) else []
        return [f"{top}/{n}" for n in names if n.startswith(f"{PKG}.{kind}-")]

    def calls(self):
        return text(self.log).splitlines() if os.path.exists(self.log) else []

    def pm(self):
        return [c.replace(self.root, "") for c in self.calls() if c.startswith("pm ") and not c.startswith("pm path")]

    def steps(self):
        return [c[len("step "):] for c in self.calls() if c.startswith("step ")]

    def flag_uninstalling(self):
        """The marker a run writes before pm uninstall: the path of the APK being uninstalled."""
        with open(f"{self.stash}/uninstalling", "w") as f:
            f.write(f"{self.state}/base.apk\n")

    def installed(self):
        p = f"{self.state}/base.apk"
        return text(p) if os.path.exists(p) else None


class DolphinReplace(util.TestCase):
    def assertReplaced(self, box, said=True):
        """The image's Dolphin installed, with every file of the old one back but its caches, the link to
        the card still a link, owned by the new user id, labels restored, and the copy gone."""
        self.assertEqual(box.installed(), "thimsy-apk")
        self.assertEqual(tree(box.data), dict(KEPT_DATA, **{"cache/new-cache.bin": "new\n"}))
        ext = dict(OLD_EXT)
        ext["files/GC"] = ("link", "/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC")
        self.assertEqual(tree(box.ext), ext)
        self.assertEqual(tree(f"{box.root}/{CARD_GC}"), {"USA/Card A/MemoryCardA.USA.raw": "card"})
        self.assertEqual(oct(os.stat(box.ext).st_mode & 0o7777), "0o2770")
        calls = [c.replace(box.root, "") for c in box.calls()]
        for entry in ("files", "shared_prefs"):
            self.assertIn(f"chown -R -h {NEW_UID}:{NEW_UID} ./{entry}.thimsy", calls)
        self.assertIn(f"chown -R -h {NEW_UID}:ext_data_rw ./files.thimsy", calls)
        self.assertIn(f"chown {NEW_UID}:ext_data_rw /data/media/0/Android/data/{PKG}", calls)
        # /data/data needs -D, or restorecon labels the folder itself and none of what is inside it
        # (libselinux skips app data folders' children without SELINUX_ANDROID_RESTORECON_DATADATA).
        self.assertIn(f"restorecon -RFD /data/data/{PKG}", calls)
        self.assertIn(f"restorecon -R /data/media/0/Android/data/{PKG}", calls)
        self.assertEqual({c for c in calls if c.startswith("restorecon")},      # a run finishing a cut one repeats them
                         {f"restorecon -RFD /data/data/{PKG}", f"restorecon -R /data/media/0/Android/data/{PKG}"})
        self.assertFalse(any("cache" in c and c.startswith("chown") for c in calls), calls)
        self.assertFalse(os.path.exists(f"{box.root}/data/thimsy_replace"))
        self.assertEqual([n for n in os.listdir(box.data) if n.endswith(".thimsy")], [])
        if said:
            self.assertIn("Dolphin replaced with Thimsy's build; its settings, saves and states are kept.", box.steps())

    def test_another_key_is_replaced_with_its_data_kept(self):
        box = Box(self).old_dolphin()
        box.run()
        self.assertEqual(box.pm(), [f"pm install -r {APK}", f"pm uninstall {PKG}", f"pm install {APK}"])
        self.assertReplaced(box)
        self.assertIn("Replacing Dolphin with Thimsy's build (signed with another key); its data is kept.", box.steps())
        # A second setup run (a Nano/Android switch) does nothing: the installed APK is the image's.
        os.remove(box.log)
        box.run()
        self.assertEqual(box.pm(), [])
        self.assertEqual(box.installed(), "thimsy-apk")

    def test_nothing_on_a_fresh_install_or_the_same_build(self):
        box = Box(self)
        box.run()                                        # no Dolphin: setup's own install step installs it
        self.assertEqual(box.pm(), [])
        box.old_dolphin(apk="thimsy-apk")               # the image's own file installed
        box.run()
        self.assertEqual(box.pm(), [])
        self.assertEqual(tree(box.data), OLD_DATA)

    def test_same_key_is_updated_in_place(self):
        box = Box(self).old_dolphin(apk="thimsy-build-2")
        box.flag("mode", "success")
        box.run()
        self.assertEqual(box.pm(), [f"pm install -r {APK}"])
        self.assertEqual(box.installed(), "thimsy-apk")
        self.assertEqual(tree(box.data), OLD_DATA)
        self.assertIn("Dolphin updated to the image's build.", box.steps())
        self.assertFalse(os.path.exists(f"{box.root}/data/thimsy_replace"))

    def test_a_newer_dolphin_is_left_alone(self):
        box = Box(self).old_dolphin()
        box.flag("mode", "downgrade")
        box.run()
        self.assertEqual(box.pm(), [f"pm install -r {APK}"])
        self.assertEqual(box.installed(), "upstream-apk")
        self.assertEqual(tree(box.data), OLD_DATA)
        self.assertTrue(any("INSTALL_FAILED_VERSION_DOWNGRADE" in s for s in box.steps()), box.steps())

    def test_not_while_dolphin_runs(self):
        box = Box(self).old_dolphin()
        box.flag("running")
        box.run()
        self.assertEqual(box.pm(), [])
        self.assertEqual(box.installed(), "upstream-apk")
        self.assertIn("Dolphin is running: it is updated at the next setup run.", box.steps())
        box.unflag("running")
        box.run()
        self.assertReplaced(box)

    def test_not_without_room_for_the_copy(self):
        box = Box(self).old_dolphin()
        box.flag("free", "1000")                        # KiB: less than the data and the 256 MB margin
        box.run()
        self.assertEqual(box.pm(), [f"pm install -r {APK}"])
        self.assertEqual(box.installed(), "upstream-apk")
        self.assertEqual(tree(box.data), OLD_DATA)
        self.assertFalse(os.path.exists(box.stash))
        self.assertTrue(any(re.search(r"needs \d+ MB free on internal storage, 0 MB are", s) for s in box.steps()),
                        box.steps())
        self.assertIn("warning: Dolphin's data could not be copied; Dolphin is left as it is.", box.steps())

    def test_uninstall_refused(self):
        box = Box(self).old_dolphin()
        box.flag("uninstall_fails")
        box.run()
        self.assertEqual(box.installed(), "upstream-apk")
        self.assertEqual(tree(box.data), OLD_DATA)
        self.assertFalse(os.path.exists(box.stash))
        self.assertTrue(any(s.startswith("warning: Dolphin could not be uninstalled") for s in box.steps()))

    def test_an_uninstall_that_breaks_off_half_way_keeps_the_copy(self):
        box = Box(self).old_dolphin()
        box.flag("uninstall_breaks")
        box.run()
        self.assertEqual(tree(f"{box.stash}/data"), OLD_DATA)
        self.assertTrue(any("the next setup run tries again" in s for s in box.steps()), box.steps())
        box.unflag("uninstall_breaks")
        box.run()
        self.assertReplaced(box)

    def test_install_failing_keeps_the_copy_for_the_next_run(self):
        """The old Dolphin is gone and the new one did not install: the data waits in the copy, and the next
        setup run (whose own install step may install Dolphin first, or not) puts it back."""
        box = Box(self).old_dolphin()
        box.flag("install_fails")
        box.run()
        self.assertIsNone(box.installed())
        self.assertEqual(tree(f"{box.stash}/data"), OLD_DATA)
        self.assertTrue(os.path.exists(f"{box.stash}/stashed"))
        self.assertEqual(text(f"{box.stash}/stashed"), f"{OLD_UID}\n")
        self.assertTrue(any("did not install" in s and "comes back at the next setup run" in s for s in box.steps()))
        box.unflag("install_fails")
        os.remove(box.log)
        box.run()
        self.assertEqual(box.pm(), [f"pm install {APK}"])
        self.assertReplaced(box)

    def test_setup_installs_the_new_dolphin_before_the_hook(self):
        """1.4.4: install_apps installs the image's Dolphin (none installed) before the hook; the hook then
        only puts the data back."""
        box = Box(self).old_dolphin()
        box.flag("install_fails")
        box.run()                                       # cut short: copy kept, no Dolphin
        box.unflag("install_fails")
        subprocess.run(["sh", "-c", box.script().replace("\ndolphin_replace\n", f"\npm install {box.root}{APK} >/dev/null\n")],
                       check=True)
        os.remove(box.log)
        box.run()
        self.assertEqual(box.pm(), [])
        self.assertReplaced(box)

    def test_cut_off_while_putting_back(self):
        """A run cut off in the middle of putting the data back: a half copy beside an entry, an entry not
        yet back. The next run finishes from the kept copy."""
        box = Box(self).old_dolphin()
        box.flag("install_fails")
        box.run()
        box.unflag("install_fails")
        subprocess.run(["sh", "-c", box.script().replace("\ndolphin_replace\n", f"\npm install {box.root}{APK} >/dev/null\n")],
                       check=True)
        os.makedirs(f"{box.data}/files.thimsy/GPUDrivers")      # a copy cut short
        os.makedirs(f"{box.data}/shared_prefs")                  # what Nano's sync or a first start made
        with open(f"{box.data}/shared_prefs/org.dolphinemu.dolphinemu_preferences.xml", "w") as f:
            f.write("<map>fresh</map>")
        box.run()
        self.assertReplaced(box)

    def test_cut_off_while_the_copy_is_deleted(self):
        """Everything is back and the copy is being deleted when power goes: what is left of the copy is never
        put back over the whole data. The next run deletes the rest."""
        for part in ("data/files", "ext/files"):
            with self.subTest(part):
                box = Box(self, part.replace("/", "-")).old_dolphin()
                box.flag("cut_in_delete", part)
                box.run()
                self.assertEqual(box.installed(), "thimsy-apk")
                self.assertEqual(len(os.listdir(f"{box.root}/data/thimsy_replace")), 1)   # cut short
                box.unflag("cut_in_delete")
                data, ext = tree(box.data), tree(box.ext)
                self.assertEqual(data["files/Sys/GC/font_western.bin"], "font")
                self.assertEqual(ext["files/StateSaves/GALE01.s01"], "state")
                box.run()
                self.assertEqual((tree(box.data), tree(box.ext)), (data, ext))
                self.assertEqual(os.listdir(f"{box.root}/data/thimsy_replace"), [])

    def test_cut_off_while_a_refused_uninstalls_copy_is_deleted(self):
        """Android refuses the uninstall, the copy goes, and power is lost meanwhile: the next run copies the
        whole data again, and does not take the rest of the old copy for the only one."""
        box = Box(self).old_dolphin()
        box.flag("uninstall_fails")
        box.flag("cut_in_delete", "data/files")
        box.run()
        self.assertEqual(tree(box.data), OLD_DATA)
        box.unflag("cut_in_delete")
        box.unflag("uninstall_fails")
        box.run()
        self.assertReplaced(box)

    def test_a_copy_that_cannot_be_flushed_uninstalls_nothing(self):
        """Dolphin stays, and is played: the next run copies its data anew instead of putting the old copy back."""
        box = Box(self).old_dolphin()
        box.flag("sync_fails")
        box.run()
        self.assertNotIn(f"pm uninstall {PKG}", box.calls())
        self.assertEqual(tree(box.data), OLD_DATA)
        self.assertFalse(os.path.exists(f"{box.root}/data/thimsy_replace/{PKG}"))

    def test_flushed_before_the_uninstall_and_before_the_copy_goes(self):
        """Android writes the uninstall to storage at once; the copy made just before it may still be in memory
        only. So the copy and its marker are flushed first, and what was put back before the copy is deleted."""
        box = Box(self).old_dolphin()
        box.run()
        calls = [c.replace(box.root, "") for c in box.calls()]
        # The copy, then the marker that calls it whole: a marker on storage before the copy would have a part of
        # a copy put back as the whole after a cut.
        before = calls.index(f"pm uninstall {PKG}")
        self.assertEqual(calls[before - 2:before], ["sync", "sync"])
        self.assertIn('dolphin_replace_marks set; } && sync \\\n'
                      '                && { [ -n "$resume" ] || echo "$cur" >"$r/uninstalling"; } && sync; }', text(HOOK))
        self.assertGreater(len(calls) - calls[::-1].index("sync"),
                           calls.index(f"restorecon -R /data/media/0/Android/data/{PKG}"))

    def test_cut_off_before_the_uninstall(self):
        """A copy left by a run cut off before the uninstall is older than Dolphin's data if Dolphin was used
        since: it is made again, so the newer data is what comes back."""
        box = Box(self).old_dolphin()
        os.makedirs(box.stash)
        box.put(f"{box.stash}/data", {"shared_prefs/org.dolphinemu.dolphinemu_preferences.xml": "<map>stale</map>"})
        with open(f"{box.stash}/stashed", "w") as f:
            f.write(f"{OLD_UID}\n")
        box.run()
        self.assertReplaced(box)

    def test_cut_off_during_the_uninstall(self):
        """Power lost while Android uninstalled the old Dolphin: it deletes the app's data before the package,
        so the old Dolphin is still listed with part of its data gone. The copy (made before the uninstall
        started) is the whole data: it is not made again from what is left, and it is what comes back."""
        box = Box(self).old_dolphin()
        os.makedirs(box.stash)
        box.put(f"{box.stash}/data", OLD_DATA)
        box.put(f"{box.stash}/ext", OLD_EXT)
        os.symlink(f"/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC", f"{box.stash}/ext/files/GC")
        with open(f"{box.stash}/stashed", "w") as f:
            f.write(f"{OLD_UID}\n")
        box.flag_uninstalling()
        subprocess.run(["rm", "-rf", f"{box.ext}/files/Config", f"{box.ext}/files/StateSaves"], check=True)
        box.run()
        self.assertEqual(box.pm(), [f"pm install -r {APK}", f"pm uninstall {PKG}", f"pm install {APK}"])
        self.assertReplaced(box)

    def test_cut_off_after_the_uninstall_then_installed_by_hand_keeps_both(self):
        """The uninstall went through but power went before its marker; the user then installed upstream's
        Dolphin by hand (another user id) and played: its data is its own, the copy is kept aside."""
        box = Box(self).old_dolphin()
        os.makedirs(box.stash)
        box.put(f"{box.stash}/data", OLD_DATA)
        with open(f"{box.stash}/stashed", "w") as f:
            f.write(f"{OLD_UID}\n")
        box.flag_uninstalling()
        box.flag("uid", str(OLD_UID + 1))
        box.put(box.data, {"shared_prefs/org.dolphinemu.dolphinemu_preferences.xml": "<map>by hand</map>"})
        box.run()
        kept = [n for n in os.listdir(f"{box.root}/data/thimsy_replace") if n.startswith(f"{PKG}.kept-")]
        self.assertEqual(len(kept), 1)
        self.assertEqual(tree(f"{box.root}/data/thimsy_replace/{kept[0]}/data"), OLD_DATA)
        self.assertEqual(box.installed(), "thimsy-apk")
        self.assertEqual(text(f"{box.data}/shared_prefs/org.dolphinemu.dolphinemu_preferences.xml"), "<map>by hand</map>")

    def test_a_hand_install_that_got_the_same_user_id_back_keeps_both(self):
        """After a reboot Android can hand the freed user id out again: the marker's APK path (a new
        install gets a new folder) tells the hand-installed Dolphin from the half-uninstalled one."""
        box = Box(self).old_dolphin()
        os.makedirs(box.stash)
        box.put(f"{box.stash}/data", OLD_DATA)
        with open(f"{box.stash}/stashed", "w") as f:
            f.write(f"{OLD_UID}\n")
        with open(f"{box.stash}/uninstalling", "w") as f:
            f.write("/data/app/~~old==/org.dolphinemu.dolphinemu-old==/base.apk\n")
        box.put(box.data, {"shared_prefs/org.dolphinemu.dolphinemu_preferences.xml": "<map>by hand</map>"})
        box.run()
        kept = [n for n in os.listdir(f"{box.root}/data/thimsy_replace") if n.startswith(f"{PKG}.kept-")]
        self.assertEqual(len(kept), 1)
        self.assertEqual(text(f"{box.data}/shared_prefs/org.dolphinemu.dolphinemu_preferences.xml"), "<map>by hand</map>")

    def test_cut_off_during_the_uninstall_and_refused_again_keeps_the_copy(self):
        box = Box(self).old_dolphin()
        os.makedirs(box.stash)
        box.put(f"{box.stash}/data", OLD_DATA)
        box.put(f"{box.stash}/ext", OLD_EXT)
        os.symlink(f"/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC", f"{box.stash}/ext/files/GC")
        with open(f"{box.stash}/stashed", "w") as f:
            f.write(f"{OLD_UID}\n")
        box.flag_uninstalling()
        box.flag("uninstall_fails")
        box.run()
        self.assertEqual(tree(f"{box.stash}/data"), OLD_DATA)
        self.assertTrue(any("next setup run tries again" in s for s in box.steps()))

    def test_a_dolphin_installed_by_hand_meanwhile_keeps_the_copy_aside(self):
        """The old Dolphin was uninstalled, then (before setup ran again) another Dolphin with another key was
        installed by hand: the copy of the first is never deleted, it is moved aside and named in the log."""
        box = Box(self).old_dolphin()
        box.flag("install_fails")
        box.run()
        box.unflag("install_fails")
        # By hand: upstream's Dolphin again, a little used.
        box.put(box.data, {"shared_prefs/org.dolphinemu.dolphinemu_preferences.xml": "<map>by hand</map>"})
        with open(f"{box.state}/base.apk", "w") as f:
            f.write("upstream-apk")
        box.flag("uid", str(OLD_UID + 1))
        box.run()
        kept = [n for n in os.listdir(f"{box.root}/data/thimsy_replace") if n.startswith(f"{PKG}.kept-")]
        self.assertEqual(len(kept), 1)
        self.assertEqual(tree(f"{box.root}/data/thimsy_replace/{kept[0]}/data"), OLD_DATA)
        self.assertTrue(any("installed by hand" in s for s in box.steps()))
        self.assertEqual(box.installed(), "thimsy-apk")
        self.assertEqual(text(f"{box.data}/shared_prefs/org.dolphinemu.dolphinemu_preferences.xml"), "<map>by hand</map>")

    def test_a_failed_put_back_never_overwrites_newer_data_later(self):
        """Putting the data back fails (an error, not a run cut off): Dolphin is installed with part of its
        data and gets used. The copy is moved aside and named in the log, half copies go, and a later setup
        run (the next Nano/Android switch) never puts the old copy over what Dolphin wrote since."""
        # Some entries go back and shared_prefs fails; or all do, with labels Dolphin cannot use.
        for fails in ("chown_fails", "restorecon_fails"):
            with self.subTest(fails):
                box = Box(self, fails).old_dolphin()
                box.flag(fails)
                box.run()
                self.assertEqual(box.installed(), "thimsy-apk")
                self.assertFalse(os.path.exists(box.stash))
                kept = [n for n in os.listdir(f"{box.root}/data/thimsy_replace") if n.startswith(f"{PKG}.kept-")]
                self.assertEqual(len(kept), 1)
                self.assertEqual(tree(f"{box.root}/data/thimsy_replace/{kept[0]}/data"), OLD_DATA)
                self.assertTrue(any("not all put back" in s and f"{PKG}.kept-" in s and "not put back by itself" in s
                                    for s in box.steps()), box.steps())
                self.assertEqual([n for n in os.listdir(box.data) if n.endswith(".thimsy")], [])
                # Dolphin is played: newer settings, saves and states.
                box.unflag(fails)
                newer = {"files/GPUDrivers/Extracted/meta.json": '{"libraryName": "newer"}',
                         "shared_prefs/org.dolphinemu.dolphinemu_preferences.xml": "<map>newer</map>"}
                box.put(box.data, newer)
                box.put(box.ext, {"files/StateSaves/GALE01.s01": "newer state"})
                os.remove(box.log)
                box.run()
                self.assertEqual(box.pm(), [])
                for rel, body in newer.items():
                    self.assertEqual(text(f"{box.data}/{rel}"), body)
                self.assertEqual(text(f"{box.ext}/files/StateSaves/GALE01.s01"), "newer state")
                self.assertEqual(os.listdir(f"{box.root}/data/thimsy_replace"), kept)

    def test_cut_off_anywhere_then_finished(self):
        """Power lost before each command that changes something, and during the uninstall: the next run brings
        everything back."""
        at = 1
        while True:
            with self.subTest(at=at):
                box = Box(self, f"cut-{at}").old_dolphin()
                if not box.run_cut(at):
                    break
                box.run()
                top = f"{box.root}/data/thimsy_replace"
                last = os.path.isdir(top) and not os.listdir(top)
                if last:
                    os.rmdir(top)                       # cut in the last delete: the empty folder stays, and no log line
                self.assertReplaced(box, said=not last)
            at += 1
        self.assertGreater(at, 20)

    def test_cut_off_anywhere_then_played_loses_no_save(self):
        """Power lost at each step, then Dolphin (whichever is installed) is played until setup runs again, as at
        a Nano/Android switch weeks later. A Dolphin that still had everything goes on with the newer saves; else
        everything from before comes back, however many of the old names were made again, and the newer saves are
        kept aside."""
        at = 1
        while True:
            with self.subTest(at=at):
                box = Box(self, f"cut-{at}").old_dolphin()
                if not box.run_cut(at):
                    break
                at += 1
                if box.installed() is None:
                    continue
                whole = (all(os.path.exists(f"{box.ext}/{f}") for f in OLD_EXT)
                         and all(os.path.exists(f"{box.data}/{f}") for f in KEPT_DATA))
                os.makedirs(box.data, exist_ok=True)    # Android makes a missing app folder again at boot
                box.play("newer")
                box.run()
                self.assertEqual(box.installed(), "thimsy-apk")
                live, new = tree(box.ext), [tree(d) for d in box.aside("new")]
                saves = {SAVE: "newer", "files/Wii/title/00000001/data.bin": "newer", "files/StateSaves/GZLE01.s01": "newer"}
                gc = {"files/GC": ("link", "/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC")}
                if whole:
                    self.assertEqual(live, {**OLD_EXT, **gc, **saves})
                    self.assertEqual(new, [])
                else:
                    self.assertEqual(live, {**OLD_EXT, **gc})
                    self.assertEqual(len(new), 1)
                    self.assertEqual({k: new[0].get(k) for k in saves}, saves)
                self.assertEqual({k: v for k, v in tree(box.data).items() if "cache/" not in k}, KEPT_DATA)
                box.play("newest")
                box.run()                               # and nothing comes back over it at the run after
                self.assertEqual(tree(box.ext), dict(live, **dict.fromkeys(saves, "newest")))
        self.assertGreater(at, 20)

    def test_old_names_made_again_do_not_pass_for_the_old_files(self):
        """Power lost in the uninstall with a part deleted, whichever part went first; Dolphin then makes every
        missing file again under its old name. All of the old data comes back, the new files are kept aside."""
        app, ext = f"data/data/{PKG}", f"data/media/0/Android/data/{PKG}"
        for name, gone in (("all", (app, ext)), ("app", (app,)), ("card", (app, f"{ext}/files/GC")),
                           ("saves", (f"{ext}/files/StateSaves",)), ("settings", (app, f"{ext}/files/Config"))):
            with self.subTest(name):
                box = Box(self, name).old_dolphin()
                os.remove(f"{box.ext}/files/GC")        # memory cards in the internal storage
                old = dict(OLD_EXT, **{"files/GC/USA/Card A/MemoryCardA.USA.raw": "card"})
                box.put(box.ext, old)
                box.cut_uninstall(*gone)
                for top, files in ((box.data, OLD_DATA), (box.ext, old)):
                    box.put(top, {k: "fresh" for k in files if not os.path.exists(f"{top}/{k}")})
                fresh = [k for k in old if text(f"{box.ext}/{k}") == "fresh"]
                box.run()
                self.assertEqual(tree(box.ext), old)
                self.assertEqual(tree(box.data), dict(KEPT_DATA, **{"cache/new-cache.bin": "new\n"}))
                self.assertEqual([[t[k] for k in fresh] for t in map(tree, box.aside("new"))],
                                 [["fresh"] * len(fresh)] if fresh else [])

    def test_changed_settings_are_not_lost_either(self):
        """The run was cut off and only settings changed since, no save."""
        newer = {"files/Config/Dolphin.ini": "[Core]\nGFXBackend = OGL\n", "files/GameSettings/GZLE01.ini": "[Core]\n"}
        prefs = {"shared_prefs/org.dolphinemu.dolphinemu_preferences.xml": "<map>newer</map>"}
        with self.subTest("nothing was deleted yet: Dolphin goes on with them"):
            box = Box(self, "whole").old_dolphin()
            box.put(box.ext, {"files/Cache/old.bin": "x"})
            box.cut_uninstall()
            os.remove(f"{box.ext}/files/Cache/old.bin")  # a cache Dolphin emptied: no sign of an uninstall
            box.put(box.ext, newer)
            box.put(box.data, prefs)
            box.run()
            live = tree(box.ext)
            del live["files/GC"]
            self.assertEqual(live, {**OLD_EXT, **newer})
            self.assertEqual({k: v for k, v in tree(box.data).items() if "cache/" not in k}, {**KEPT_DATA, **prefs})
            self.assertEqual([tree(f"{d}/data") for d in box.aside("kept")], [OLD_DATA])
        with self.subTest("the app folder was deleted: the data from before comes back, theirs is kept aside"):
            box = Box(self, "part").old_dolphin()
            box.cut_uninstall(f"data/data/{PKG}")
            os.makedirs(box.data)
            box.put(box.ext, newer)
            box.run()
            self.assertOldDataLive(box)
            self.assertEqual([{k: tree(d).get(k) for k in newer} for d in box.aside("new")], [newer])

    def assertOldDataLive(self, box):
        live = tree(box.ext)
        del live["files/GC"]
        self.assertEqual(live, OLD_EXT)
        self.assertEqual({k: v for k, v in tree(box.data).items() if "cache/" not in k}, KEPT_DATA)

    def test_what_is_back_is_known_by_the_install_not_by_its_apk_path(self):
        """Cut off with everything back but the copy not yet deleted. Setup on the 1.2 base installs the same APK
        again before the hook, which gives it another path: what was saved since stays. A Dolphin that was
        uninstalled and installed anew has none of the data, so all of it comes back."""
        def cut_when_back(name):
            box = Box(self, name).old_dolphin()
            script = box.script().replace("restorecon() { cut;", 'restorecon() { [ "$1" != -R ] || kill -9 $$; cut;')
            subprocess.run(["sh", "-c", script], capture_output=True, text=True)
            self.assertEqual((box.installed(), text(f"{box.ext}/{SAVE}")), ("thimsy-apk", "state"))
            self.assertTrue(os.path.exists(f"{box.stash}/stashed"))
            return box
        box = cut_when_back("same")
        box.flag("reinstalled")
        box.play("newer")
        box.run()
        self.assertEqual(text(f"{box.ext}/{SAVE}"), "newer")
        self.assertEqual((box.aside("new"), box.aside("kept")), ([], []))
        self.assertNotIn(".thimsy_replace", tree(box.data))
        box = cut_when_back("anew")
        subprocess.run(["rm", "-rf", box.data, box.ext], check=True)
        os.makedirs(box.data)
        box.play("newer")
        box.run()
        self.assertOldDataLive(box)
        self.assertEqual([tree(d)[SAVE] for d in box.aside("new")], ["newer"])

    def test_saves_moved_to_the_card_come_back_as_the_link(self):
        """Move Emulator Files put the saves on the card. A Dolphin that starts before its links are back makes
        folders of its own: the links come back, and what it saved meanwhile is kept aside."""
        box = Box(self).old_dolphin()
        box.flag("install_fails")
        box.run()
        box.unflag("install_fails")
        subprocess.run(["sh", "-c", box.script().replace("\ndolphin_replace\n", f"\npm install {box.root}{APK} >/dev/null\n")],
                       check=True)
        box.put(box.ext, {"files/GC/USA/Card A/new.gci": "new save"})
        box.run()
        self.assertEqual(tree(box.ext)["files/GC"], ("link", "/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC"))
        self.assertEqual([tree(d) for d in box.aside("new")], [{"files/GC/USA/Card A/new.gci": "new save"}])

    def test_a_copy_that_cannot_be_made_leaves_dolphin_as_it_is(self):
        for name, flag, value in (("the second folder fails", "cp_fails", "ext.part"), ("free space unknown", "free", "-")):
            with self.subTest(name):
                box = Box(self, flag).old_dolphin()
                box.flag(flag, value)
                box.run()
                self.assertEqual(box.pm(), [f"pm install -r {APK}"])
                self.assertEqual((box.installed(), tree(box.data)), ("upstream-apk", OLD_DATA))
                self.assertFalse(os.path.exists(box.stash))

    def test_not_put_back_while_dolphin_runs(self):
        box = Box(self).old_dolphin()
        box.flag("install_fails")
        box.run()
        box.unflag("install_fails")
        subprocess.run(["sh", "-c", box.script().replace("\ndolphin_replace\n", f"\npm install {box.root}{APK} >/dev/null\n")],
                       check=True)
        box.flag("running")
        box.run()
        self.assertEqual(tree(f"{box.stash}/data"), OLD_DATA)
        self.assertFalse(os.path.exists(box.ext))
        box.unflag("running")
        box.run()
        self.assertReplaced(box)

    def test_a_copy_that_cannot_be_moved_aside_is_not_deleted(self):
        """Storage full: the copy of a Dolphin uninstalled before is the only one of its saves."""
        box = Box(self).old_dolphin()
        box.flag("install_fails")
        box.run()
        box.unflag("install_fails")
        box.put(box.data, {"files/x": "by hand"})
        with open(f"{box.state}/base.apk", "w") as f:
            f.write("upstream-apk")
        box.flag("uid", str(OLD_UID + 1))
        script = box.script().replace("mv() { cut;", 'mv() { case "$2" in *.kept-*) return 1 ;; esac;')
        self.assertEqual(subprocess.run(["sh", "-c", script], capture_output=True).returncode, 0)
        self.assertEqual(tree(f"{box.stash}/data"), OLD_DATA)
        self.assertEqual(box.installed(), "upstream-apk")


class DolphinReplaceText(util.TestCase):
    def test_hook_is_plain_sh(self):
        self.assertOk(util.run(["sh", "-n", HOOK]))

    def test_app_folder_labels_with_its_categories(self):
        """toybox restorecon needs -D to label inside /data/data (cp -a does not copy labels, so without it the
        put-back files keep the root setup service's app_data_file:s0 with no categories)."""
        hook = text(HOOK)
        self.assertIn("restorecon -RFD $data", hook)
        self.assertNotRegex(hook, r"restorecon -R \$data\b")

    def test_the_mod_names_the_apk_and_chains_the_hook(self):
        mod = text(os.path.join(util.MODS, "45-replace-dolphin.sh"))
        self.assertIn('sed "s#^DOLPHIN_REPLACE_APK=@APK@\\$#DOLPHIN_REPLACE_APK=$apk#"', mod)
        self.assertIn("DOLPHIN_REPLACE_APK=@APK@\n", text(HOOK))
        # It runs after 45-dolphin-malisx2.sh (mods run in name order), whose hook it calls after its own.
        mods = sorted(n for n in os.listdir(util.MODS) if n.endswith(".sh"))
        self.assertLess(mods.index("45-dolphin-malisx2.sh"), mods.index("45-replace-dolphin.sh"))
        self.assertIn('apps_list "$SYSTEM" hook "$PKG" post_dolphin_replace', mod)
