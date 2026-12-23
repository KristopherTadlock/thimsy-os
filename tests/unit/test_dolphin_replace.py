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
CARD_GC = "storage/1234-ABCD/emulator_config/dolphin/GC"

PM = r'''
pm() {
    st=@ROOT@/state; echo "pm $*" >>@ROOT@/calls.log
    case "$1" in
    path)
        [ -f $st/base.apk ] && echo "package:$st/base.apk" ;;
    install)
        if [ "$2" = -r ]; then
            case "$(cat $st/mode 2>/dev/null)" in
            success) cp "$3" $st/base.apk; echo Success ;;
            downgrade) echo "Failure [INSTALL_FAILED_VERSION_DOWNGRADE]" ;;
            *) echo "Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: Existing package @PKG@ signatures do not match newer version; ignoring!]" ;;
            esac
        elif [ -e $st/install_fails ]; then
            echo "Failure [INSTALL_FAILED_INTERNAL_ERROR]"
        else
            cp "$2" $st/base.apk; echo @NEW@ >$st/uid
            mkdir -p @ROOT@/data/data/@PKG@/cache @ROOT@/data/data/@PKG@/code_cache
            echo new >@ROOT@/data/data/@PKG@/cache/new-cache.bin
            echo Success
        fi ;;
    uninstall)
        if [ -e $st/uninstall_fails ]; then echo "Failure [DELETE_FAILED_INTERNAL_ERROR]"; return 0; fi
        rm -rf @ROOT@/data/data/@PKG@ @ROOT@/data/media/0/Android/data/@PKG@ $st/base.apk $st/uid
        echo Success ;;
    esac
}
pidof() { [ -e @ROOT@/state/running ]; }
stat() {
    if [ "$1 $2" = "-c %u" ] && [ "$3" = @ROOT@/data/data/@PKG@ ]; then cat @ROOT@/state/uid; else command stat "$@"; fi
}
chown() {
    echo "chown $*" >>@ROOT@/calls.log
    case "$*" in *shared_prefs*) [ ! -e @ROOT@/state/chown_fails ] ;; esac
}
restorecon() { echo "restorecon $*" >>@ROOT@/calls.log; }
sync() { echo sync >>@ROOT@/calls.log; [ ! -e @ROOT@/state/sync_fails ]; }
# Power lost while a copy is deleted: the part of it state/cut_in_delete names is gone, the rest stays.
rm() {
    local d part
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
    def assertReplaced(self, box):
        """The image's Dolphin installed, with every file of the old one back but its caches, the link to
        the card still a link, owned by the new user id, labels restored, and the copy gone."""
        self.assertEqual(box.installed(), "thimsy-apk")
        want = {k: v for k, v in OLD_DATA.items() if not k.startswith(("cache/", "code_cache/"))}
        want["cache/new-cache.bin"] = "new\n"
        self.assertEqual(tree(box.data), want)
        ext = dict(OLD_EXT)
        ext["files/GC"] = ("link", "/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC")
        self.assertEqual(tree(box.ext), ext)
        self.assertEqual(tree(f"{box.root}/{CARD_GC}"), {"USA/Card A/MemoryCardA.USA.raw": "card"})
        self.assertEqual(oct(os.stat(box.ext).st_mode & 0o7777), "0o2770")
        calls = [c.replace(box.root, "") for c in box.calls()]
        for entry in ("files", "shared_prefs"):
            self.assertIn(f"chown -R -h {NEW_UID}:{NEW_UID} /data/data/{PKG}/{entry}", calls)
        self.assertIn(f"chown -R -h {NEW_UID}:ext_data_rw /data/media/0/Android/data/{PKG}/files", calls)
        self.assertIn(f"chown {NEW_UID}:ext_data_rw /data/media/0/Android/data/{PKG}", calls)
        # /data/data needs -D, or restorecon labels the folder itself and none of what is inside it
        # (libselinux skips app data folders' children without SELINUX_ANDROID_RESTORECON_DATADATA).
        self.assertIn(f"restorecon -RFD /data/data/{PKG}", calls)
        self.assertIn(f"restorecon -R /data/media/0/Android/data/{PKG}", calls)
        self.assertEqual(len([c for c in calls if c.startswith("restorecon")]), 2, calls)
        self.assertFalse(any("cache" in c and c.startswith("chown") for c in calls), calls)
        self.assertFalse(os.path.exists(f"{box.root}/data/thimsy_replace"))
        self.assertEqual([n for n in os.listdir(box.data) if n.endswith(".thimsy")], [])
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
        self.assertEqual(calls[calls.index(f"pm uninstall {PKG}") - 1], "sync")
        self.assertEqual(calls.count("sync"), 2)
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
        box = Box(self).old_dolphin()
        box.flag("chown_fails")                          # files go back, shared_prefs fails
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
        box.unflag("chown_fails")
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
