"""The mods that need no downloads, on both bases: each alone, then all in build.sh's order on one tree,
twice (the second run changes nothing), and the first boot of the image they make. A mod that refuses
leaves the tree as it was."""
import io
import json
import os
import re
import subprocess
import tarfile
import zipfile

from tests import util
from tests.e2e.modrun import ModCase
from tests.fixtures import setup_sandbox, systree

# These need the build's downloads (test_cache_mods.py). Every other mod runs in test_all_in_build_order.
DOWNLOADS = {"10-update-emulators.sh", "15-update-apps.sh", "17-syncthing.sh", "30-bundled-roms.sh",
             "40-added-apps.sh", "48-panvk.sh", "50-nano.sh", "57-boot-sound.sh"}


class OfflineMods(ModCase):
    setup = None   # the 1.4.4 base's setup.sh, when not systree's

    def build(self, nano):
        top = self.path("nano" if nano else "v12")
        util.rmtree(top)
        self.system = systree.build(os.path.join(top, "system"), nano, self.setup)
        return self.system

    def setup_sh(self):
        return util.slurp(f"{self.system}/bin/setup.sh", text=True)

    def will_boot(self):
        """The trees built after this have the setup.sh the sandbox tests run: GammaOS's where an AOSP tree is."""
        self.setup = setup_sandbox.first_boot_script()

    def boot_script(self, mali_checks):
        """The image's setup.sh for a sandbox, whose /dev is the build machine's: each of its MALI_CHECKS checks
        for a Mali GPU looks for a file the test can make."""
        text = self.setup_sh()
        self.assertEqual(text.count("[ -e /dev/mali0 ]"), mali_checks)
        return text.replace("[ -e /dev/mali0 ]", "[ -e /state/mali0 ]")

    # --- what each mod does

    def test_05_version(self):
        for nano in (True, False):
            self.build(nano)
            self.assertOk(self.run_mod("05", env={"THIMSY_BUILD_VERSION": "Thimsy_OS_v9.9", "THIMSY_VERSION": "9.9"}))
            prop = util.slurp(f"{self.system}/build.prop", text=True)
            self.assertIn("\nro.lineage.version=Thimsy_OS_v9.9\nro.lineage.display.version=Thimsy_OS_v9.9\n", prop)
            self.assertIn("ro.build.user=gammaos\nro.build.host=localhost\n", prop)
            self.assertTrue(prop.endswith("ro.thimsy.version=9.9\n"))
            self.assertIn("ro.product.system.model=RG Cube", prop)
        # A model or product name that says GammaOS (Windows shows the model for the MTP device).
        self.build(True)
        with open(f"{self.system}/build.prop", "a") as f:
            f.write("ro.product.model=GammaOS Next\nro.product.vendor.name=gammaos_cube\nro.product.brand=GammaOS\n")
        self.assertOk(self.run_mod("05"))
        self.assertIn("\nro.product.model=Thimsy\nro.product.vendor.name=Thimsy\nro.product.brand=GammaOS\n",
                      util.slurp(f"{self.system}/build.prop", text=True))
        # THIMSY_RELEASE names the build after the version; without it there is no release line.
        env = {"THIMSY_BUILD_VERSION": "Thimsy_OS_v1.0a", "THIMSY_VERSION": "1.0a"}
        self.build(True)
        proc = self.assertOk(self.run_mod("05", env={**env, "THIMSY_RELEASE": "test 40",
                                                      "THIMSY_COMMIT": "373a8f8-dirty"}))
        self.assertIn("ro.thimsy.release=test 40, ro.thimsy.commit=373a8f8-dirty", proc.stdout)
        prop = util.slurp(f"{self.system}/build.prop", text=True)
        self.assertTrue(prop.endswith("ro.thimsy.version=1.0a\nro.thimsy.release=test 40\n"
                                      "ro.thimsy.commit=373a8f8-dirty\n"))
        self.build(True)
        self.assertOk(self.run_mod("05", env=env))
        prop = util.slurp(f"{self.system}/build.prop", text=True)
        self.assertNotIn("ro.thimsy.release", prop)
        self.assertNotIn("ro.thimsy.commit", prop)
        for var, bad in [("THIMSY_RELEASE", b) for b in ("test\n40", "test  40", " test", "test$(id)", "x" * 41)] + \
                        [("THIMSY_COMMIT", b) for b in ("373a8f", "373A8F8", "373a8f8-wip", "373a8f8\nx", "g73a8f8")]:
            self.build(True)
            proc = self.run_mod("05", env={**env, var: bad})
            self.assertNotEqual(proc.returncode, 0, bad)
            self.assertIn(f"{var} must be", proc.stderr)

    def test_05_device_name_at_first_boot(self):
        """A name an older install left (GammaOS) becomes Thimsy; a name the user chose stays."""
        self.will_boot()
        self.build(True)
        self.assertOk(self.run_mod("05"))
        for name, renamed in (("GammaOS Next", True), ("My console", False), ("", False)):
            with self.subTest(name):
                box = setup_sandbox.Sandbox(self.path("name-" + name.replace(" ", "-")), self.setup_sh())
                box.apps([])
                box._write("state/setting_device_name", name + "\n")
                result = box.run()
                self.assertEqual(result.returncode, 0, result.output + result.log)
                self.assertIn("settings get global device_name", result.calls)
                self.assertEqual("settings put global device_name Thimsy" in result.calls, renamed)

    def test_12_overlays(self):
        self.build(True)
        proc = self.assertOk(self.run_mod("12"))
        self.assertIn("removed 4 style overlays; 2 left", proc.stdout)
        self.assertEqual(sorted(os.listdir(f"{self.system}/product/overlay")),
                         ["NavigationBarModeGestural", "ThemedIconsOverlay"])
        util.rmtree(f"{self.system}/product/overlay")
        before = util.manifest(self.system)
        self.assertIn("no product overlays; skipping", self.assertOk(self.run_mod("12")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_25_usb_mtp(self):
        for nano, anchor in ((True, "mkdir -p /data/setupcompleted"),
                             (False, 'echo "Granting permissions to applications."')):
            self.build(nano)
            before = self.setup_sh()
            self.assertOk(self.run_mod("25"))
            after = self.setup_sh()
            steps = ('if [ "${FRESH_SETUP:-1}" = 1 ]; then\n'
                     '    nsenter -t 1 -m -- svc usb setScreenUnlockedFunctions mtp\nfi\n\n')
            marker = re.search(r"^# thimsy: 25-usb-mtp\.sh [0-9a-f]{16}$", after, re.M)
            self.assertTrue(marker, after)
            self.assertEqual(after, before.replace(anchor + "\n", marker.group(0) + "\n" + steps + anchor + "\n"))

    FLYCAST = "sdcard/Android/data/com.flycast.emulator/files/emu.cfg"
    FLYCAST_PREFS = "data/data/com.flycast.emulator/shared_prefs/com.flycast.emulator_preferences.xml"
    PSP = "sdcard/PSP/SYSTEM"

    def test_26_emulator_settings(self):
        """GammaOS's archives become ours, whole: nothing of theirs stays."""
        self.build(False)
        before = util.manifest(self.system)
        self.assertIn("only on the 1.4.4 base", self.assertOk(self.run_mod("26")).stdout)
        self.assertEqual(util.manifest(self.system), before)
        self.build(True)
        self.assertOk(self.run_mod("26"))
        first = util.manifest(self.system)
        ours = f"{util.MODS}/emulator-settings"
        flycast = systree.read_payload(f"{self.system}/etc/flycast.tar.zst")
        self.assertEqual({n: d for n, d in flycast.items() if d is not None}, {
            self.FLYCAST: util.slurp(f"{ours}/flycast/emu.cfg"),
            self.FLYCAST_PREFS: util.slurp(f"{ours}/flycast/com.flycast.emulator_preferences.xml")})
        psp = systree.read_payload(f"{self.system}/etc/ppsspp.tar.zst")
        self.assertEqual({n: d for n, d in psp.items() if d}, {
            f"{self.PSP}/{f}": util.slurp(f"{ours}/ppsspp/{f}") for f in ("controls.ini", "ppsspp.ini")})
        # setup's hooks take the last file as the sign that all of it is there.
        self.assertEqual((list(flycast)[-1], list(psp)[-1]), (self.FLYCAST_PREFS, f"{self.PSP}/ppsspp.ini"))
        hooks = self.hooks()
        self.assertEqual((hooks["com.flycast.emulator"], hooks["org.ppsspp.ppsspp"]),
                         ("settings_flycast", "settings_ppsspp"))
        proc = self.assertOk(self.run_mod("26"))
        self.assertIn("flycast already has our settings", proc.stdout)
        self.assertEqual(util.manifest(self.system), first)
        # PPSSPP's controls are by position already: 27 leaves them.
        self.assertIn("PPSSPP's controls are already by position", self.assertOk(self.run_mod("27")).stdout)

    def test_26_a_second_setup_keeps_the_users_settings(self):
        self.will_boot()
        self.build(True)
        self.assertOk(self.run_mod("26"))
        box = setup_sandbox.Sandbox(self.path("box"), self.setup_sh())
        box.apps([a for a in util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True).splitlines()
                  if a.split("|")[-1].startswith("settings_")])
        for name in ("flycast.tar.zst", "ppsspp.tar.zst"):
            box.etc(name, util.slurp(f"{self.system}/etc/{name}"))
        made = [self.FLYCAST, self.FLYCAST_PREFS, f"{self.PSP}/controls.ini", f"{self.PSP}/ppsspp.ini"]
        allow = "appops set --uid org.ppsspp.ppsspp MANAGE_EXTERNAL_STORAGE allow"
        result = box.run()
        self.assertEqual(result.returncode, 0, result.output + result.log)
        self.assertEqual([f for f in made if not os.path.isfile(os.path.join(box.root, f))], [], result.log)
        self.assertIn(allow, result.calls)
        for f in made:
            box._write(f, "mine\n")
        result = box.run()
        self.assertEqual({f: util.slurp(os.path.join(box.root, f), text=True) for f in made}, dict.fromkeys(made, "mine\n"))
        self.assertIn(allow, result.calls)
        # Moved to the card: what is gone from the console's own storage does not come back.
        for f in (self.FLYCAST, f"{self.PSP}/controls.ini", f"{self.PSP}/ppsspp.ini"):
            os.remove(os.path.join(box.root, f))
        box._write("data/data/org.ppsspp.ppsspp/files/memstick_dir.txt", "/storage/1234-5678/emulator_config/ppsspp\n")
        box.run()
        self.assertEqual([f for f in made if os.path.exists(os.path.join(box.root, f))], [self.FLYCAST_PREFS])

    def test_27_controller_layout(self):
        for nano in (True, False):
            self.build(nano)
            self.assertOk(self.run_mod("27"))
            kl = f"{self.system}/product/usr/keylayout/Vendor_484b_Product_1101.kl"
            self.assertEqual(util.slurp(kl), util.slurp(f"{util.MODS}/keylayout/Vendor_484b_Product_1101.kl"))
            self.assertEqual(os.stat(kl).st_mode & 0o777, 0o644)
            self.assertIn(f"setfattr -n security.selinux -v u:object_r:system_file:s0 {kl}", self.shim_calls("setfattr"))
            # The keys carry no display: in dual screen mode they reach the main screen's game.
            idc = f"{self.system}/product/usr/idc/Vendor_484b_Product_1101.idc"
            self.assertEqual(util.slurp(idc), util.slurp(f"{util.MODS}/idc/Vendor_484b_Product_1101.idc"))
            self.assertEqual(os.stat(idc).st_mode & 0o777, 0o644)
            self.assertIn(f"setfattr -n security.selinux -v u:object_r:system_file:s0 {idc}", self.shim_calls("setfattr"))
            pack = f"{self.system}/etc/" + ("ppsspp.tar.zst" if nano else "ppsspp.tar.xz")
            files = systree.read_payload(pack)
            controls = files["sdcard/PSP/SYSTEM/controls.ini"].decode()
            self.assertIn("Circle = 10-97\nCross = 10-96\nSquare = 10-99\nTriangle = 10-100\n", controls)
            self.assertIn("Up = 10-19\n", controls)
            # The triggers are axes only: the trigger keys' tokens go (the axes are there already).
            self.assertIn("Fast-forward = 10-4036,1-62\nPause = 10-4034\n", controls)
            self.assertEqual(files["sdcard/PSP/SYSTEM/ppsspp.ini"], b"[General]\n")
            self.assertEqual(set(files), {"sdcard/PSP", "sdcard/PSP/SYSTEM", "sdcard/PSP/SYSTEM/controls.ini",
                                          "sdcard/PSP/SYSTEM/ppsspp.ini", "data/data/org.ppsspp.ppsspp"})

    def test_27_unexpected_binds(self):
        self.build(True)
        pack = f"{self.system}/etc/ppsspp.tar.zst"
        files = systree.read_payload(pack)
        files["sdcard/PSP/SYSTEM/controls.ini"] = systree.CONTROLS_INI.replace("Cross = 10-97", "Cross = 10-23").encode()
        systree.payload(pack, files)
        before = util.manifest(self.system)
        self.assertFails(self.run_mod("27"), "controls.ini: unexpected face-button binds")
        self.assertEqual(util.manifest(self.system), before)

    def test_37_esde_skipped_without_apk(self):
        for nano in (True, False):
            self.build(nano)
            before = util.manifest(self.system)
            self.assertIn("ESDE_APK isn't set; skipping", self.assertOk(self.run_mod("37")).stdout)
            self.assertEqual(util.manifest(self.system), before)

    def test_37_esde_errors(self):
        apk = self.write("ES-DE.apk", b"PK")
        self.build(True)
        before = util.manifest(self.system)
        self.assertFails(self.run_mod("37", env={"ESDE_APK": apk}), "ESDE_APK only works with the 1.2 base")
        self.assertEqual(util.manifest(self.system), before)
        # On 1.2 it needs ES-DE's systems file: with no network, it stops at the download.
        self.build(False)
        before = util.manifest(self.system)
        self.assertFails(self.run_mod("37", env={"ESDE_APK": apk}), "download failed: https://gitlab.com/")
        self.assertTrue(self.shim_calls("curl"))
        self.assertEqual(util.manifest(self.system), before)

    def test_download_mods_skip_the_12_base(self):
        """Only the 1.4.4 base gets PanVK, Nano's home and its startup sound: a 1.2 build needs none of their
        tools and downloads."""
        self.build(False)
        before = util.manifest(self.system)
        for mod, said in (("50", "no GammaOS Nano in this base; skipping"),
                          ("57", "no GammaOS Nano audio folder in this base; skipping")):
            self.assertIn(said, self.assertOk(self.run_mod(mod, env={"ANDROID_JAR": ""})).stdout)
        self.assertEqual(util.manifest(self.system), before)
        self.assertIn("only on the 1.4.4 base", self.assertOk(self.run_mod("48", env={"ANDROID_JAR": ""})).stdout)
        # Only the license texts: 40-added-apps.sh installs the driver package on this base too.
        after = util.manifest(self.system)
        self.assertEqual(sorted(set(after) - set(before)), ["etc/Mesa-PanVK-licenses"] + sorted(
            f"etc/Mesa-PanVK-licenses/{n}" for n in os.listdir(f"{util.ROOT}/tools/panvk-driver/licenses")))
        self.assertEqual({k: v for k, v in after.items() if k in before}, before)
        self.assertEqual(self.shim_calls("curl"), [])

    def check_armsx2_pack(self):
        """MaliSX2 as ARMSX2 lists a driver, and the two preferences ARMSX2 2.9.2 takes into its settings at its
        first start; nothing for /data or /data/data, whose owner and mode it would reset."""
        app = "data/data/com.armsx2"
        driver_id = "armsx2libmali-v0.7.1-malisx2-0.7.1-11f03ca291"
        driver = f"{app}/files/drivers/{driver_id}"
        with tarfile.open(f"{self.system}/etc/armsx2-malisx2.tar.gz") as t:
            members = {m.name: m for m in t}
            prefs = t.extractfile(f"{app}/shared_prefs/ARMSX2.xml").read().decode()
        self.assertEqual(sorted(members), sorted([
            f"{app}/files", f"{app}/files/drivers", driver, f"{driver}/cache", f"{driver}/libvulkan_malisx2.so",
            f"{driver}/meta.json", f"{app}/shared_prefs", f"{app}/shared_prefs/ARMSX2.xml"]))
        for name, m in members.items():
            self.assertEqual((m.uid, m.gid, m.mode), (0, 0, 0o771 if m.isdir() else 0o660), name)
        self.assertEqual(re.findall(r"<string .*", prefs), [f'<string name="customDriverId">{driver_id}</string>',
                                                            '<string name="renderer">vulkan</string>'])

    def test_45_malisx2_nano(self):
        self.build(True)
        self.assertOk(self.run_mod("45-armsx2"))
        self.check_armsx2_pack()
        setup = self.setup_sh()
        hook = setup.index("post_armsx2() {")
        self.assertRegex(setup[:hook], r"# thimsy: 45-armsx2-malisx2\.sh [0-9a-f]{16}\n$")
        self.assertLess(hook, setup.index('step "Starting configuration of the Thimsy system..."'))
        self.assertIn("ARMSX2 PS2 emulator|com.armsx2|/system/etc/ARMSX2-2.9.2.apk||post_armsx2",
                      util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))

    def test_45_malisx2_12(self):
        self.build(False)
        self.assertOk(self.run_mod("45-armsx2"))
        setup = self.setup_sh()
        self.assertRegex(setup, r"pm install /system/etc/ARMSX2-2\.9\.2\.apk\n\n# thimsy: 45-armsx2-malisx2\.sh "
                                r"[0-9a-f]{16}\nif \[ ! -e /data/data/com\.armsx2/shared_prefs/ARMSX2\.xml \]; then\n"
                                r"echo \"Setting up the MaliSX2 driver in ARMSX2\.\"\n")
        self.check_armsx2_pack()

    def test_45_skips_without_armsx2(self):
        self.build(True)
        os.remove(f"{self.system}/etc/malisx2-0.7.1.zip")
        before = util.manifest(self.system)
        for mod in ("45-armsx2", "45-dolphin"):
            self.assertIn("skipping", self.assertOk(self.run_mod(mod)).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_45_armsx2_hook_in_first_boot_setup(self):
        """A fresh ARMSX2 gets MaliSX2 and Vulkan; a setup re-run keeps the user's ARMSX2.xml (all its settings)."""
        self.will_boot()
        self.build(True)
        self.assertOk(self.run_mod("45-armsx2"))
        text = self.boot_script(0)
        pack = util.slurp(f"{self.system}/etc/armsx2-malisx2.tar.gz")
        prefs = "data/data/com.armsx2/shared_prefs/ARMSX2.xml"
        driver = "data/data/com.armsx2/files/drivers/armsx2libmali-v0.7.1-malisx2-0.7.1-11f03ca291/meta.json"
        for rerun in (False, True):
            with self.subTest(rerun=rerun):
                box = setup_sandbox.Sandbox(self.path(f"armsx2-{rerun}"), text)
                box.apps(["ARMSX2 PS2 emulator|com.armsx2|/system/etc/ARMSX2-2.9.2.apk||post_armsx2"])
                box.etc("armsx2-malisx2.tar.gz", pack)
                if rerun:
                    box.completed()
                    box.installed("com.armsx2")
                    box._write(prefs, "<map>mine</map>\n")
                result = box.run()
                self.assertEqual(result.returncode, 0, result.output + result.log)
                got = util.slurp(os.path.join(box.root, prefs), text=True)
                if rerun:
                    self.assertEqual(got, "<map>mine</map>\n")
                    self.assertFalse(os.path.exists(os.path.join(box.root, driver)))
                    self.assertNotIn("Setting up the MaliSX2 driver in ARMSX2.", result.log)
                else:
                    self.assertIn('<string name="customDriverId">', got)
                    self.assertTrue(os.path.isfile(os.path.join(box.root, driver)))
                    self.assertIn("chown -R root:root /data/data/com.armsx2", result.calls)

    def test_54_shaders(self):
        """The border shader and sharp-bilinear-simple (glsl and slang presets) in /system/etc/nano_shaders, as in the
        repo (owner54-6, CU-BORDER-DEFAULT)."""
        self.build(True)
        proc = self.assertOk(self.run_mod("54-shaders"))
        self.assertIn("installed the emulators' shaders in /system/etc/nano_shaders", proc.stdout)
        src = os.path.join(util.ROOT, "mods", "shaders", "thimsy")
        for rel in ("sharp-bilinear-simple.glslp", "sharp-bilinear-simple.slangp", "shaders/sharp-bilinear-simple.glsl",
                    "shaders/sharp-bilinear-simple.slang", "thimsy-border.glslp", "thimsy-border.slangp",
                    "shaders/thimsy-border.glsl", "shaders/thimsy-border.slang"):
            got = f"{self.system}/etc/nano_shaders/thimsy/{rel}"
            self.assertEqual(util.slurp(got), util.slurp(os.path.join(src, rel)), rel)
            self.assertEqual(os.stat(got).st_mode & 0o777, 0o644, rel)
        # The presets name their shader relative to themselves, so the copy in GammaShader works.
        self.assertIn("shader0 = shaders/sharp-bilinear-simple.glsl", util.slurp(os.path.join(src, "sharp-bilinear-simple.glslp"), text=True))
        self.assertIn('shader0 = "shaders/sharp-bilinear-simple.slang"', util.slurp(os.path.join(src, "sharp-bilinear-simple.slangp"), text=True))
        self.assertIn('shader0 = "shaders/thimsy-border.glsl"', util.slurp(os.path.join(src, "thimsy-border.glslp"), text=True))
        self.assertIn('shader0 = "shaders/thimsy-border.slang"', util.slurp(os.path.join(src, "thimsy-border.slangp"), text=True))
        for rel in ("shaders/sharp-bilinear-simple.glsl", "shaders/sharp-bilinear-simple.slang"):
            self.assertIn("License: Public domain", util.slurp(os.path.join(src, rel), text=True))
        self.build(False)
        before = util.manifest(self.system)
        self.assertIn("skipping", self.assertOk(self.run_mod("54-shaders")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    AZAHAR = "data/data/org.azahar_emu.azahar"
    AZAHAR_LINE = "Azahar 3DS emulator|org.azahar_emu.azahar|/system/etc/azahar-2127.1.1.apk||"

    def list_app(self, line):
        """Adds an app to apps.list, as 40-added-apps.sh does."""
        with open(f"{self.system}/etc/gammaos/apps.list", "a") as f:
            f.write(line + "\n")

    def azahar_system(self):
        self.build(True)
        self.list_app(self.AZAHAR_LINE)

    def test_45_azahar_malisx2(self):
        """Azahar's driver in use, as its GPU driver screen unpacks it, and a post-install hook that puts it there
        (owner 2026-12-18: "azahar should default to the malisx2 driver")."""
        self.azahar_system()
        proc = self.assertOk(self.run_mod("45-azahar"))
        self.assertIn("Azahar will start with MaliSX2 (malisx2-0.7.1.zip) on a Mali GPU", proc.stdout)
        driver = f"{self.AZAHAR}/files/gpu_driver"
        with tarfile.open(f"{self.system}/etc/azahar-malisx2.tar.gz") as t:
            members = {m.name: m for m in t}
            meta = t.extractfile(f"{driver}/meta.json").read()
            package = t.extractfile(f"{driver}/.thimsy_package").read()
        # Every entry of the zip (Azahar's unzipToInternalStorage), and setup's own note of the zip.
        self.assertEqual(sorted(members), [f"{self.AZAHAR}/files", driver, f"{driver}/.thimsy_package",
                                           f"{driver}/README.md", f"{driver}/libvulkan_malisx2.so",
                                           f"{driver}/meta.json"])
        self.assertEqual(json.loads(meta), systree.MALISX2_META)
        self.assertEqual(package, b"malisx2-0.7.1.zip")
        for name, m in members.items():
            self.assertEqual((m.uid, m.gid, m.mode), (0, 0, 0o771 if m.isdir() else 0o660), name)
        setup = self.setup_sh()
        hook = setup[setup.index("post_azahar() {"):]
        self.assertLess(setup.index("post_azahar() {"), setup.index('step "Starting configuration of the Thimsy system..."'))
        self.assertIn("    [ -e /dev/mali0 ] || return 0\n", hook)
        self.assertIn(self.AZAHAR_LINE + "post_azahar", util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))
        # A second run changes nothing.
        before = util.manifest(self.system)
        self.assertIn("left as it is", self.assertOk(self.run_mod("45-azahar")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_45_azahar_skips(self):
        """No Azahar in the list, or no MaliSX2 zip, or the 1.2 base: nothing changes."""
        for case in ("no azahar", "no zip", "1.2"):
            with self.subTest(case):
                if case == "1.2":
                    self.build(False)
                elif case == "no zip":
                    self.azahar_system()
                    os.remove(f"{self.system}/etc/malisx2-0.7.1.zip")
                else:
                    self.build(True)
                before = util.manifest(self.system)
                self.assertIn("skipping", self.assertOk(self.run_mod("45-azahar")).stdout)
                self.assertEqual(util.manifest(self.system), before)

    def test_45_azahar_hook_in_first_boot_setup(self):
        """First boot: a new Azahar, or one still on the system driver, gets MaliSX2; a driver the
        user picked, setup's mark, and a device without a Mali GPU stay as they are."""
        self.will_boot()
        self.azahar_system()
        self.assertOk(self.run_mod("45-azahar"))
        text = self.boot_script(1)
        pack = util.slurp(f"{self.system}/etc/azahar-malisx2.tar.gz")
        driver = f"{self.AZAHAR}/files/gpu_driver"
        mark = f"{self.AZAHAR}/files/.thimsy_gpu_driver"
        listed = "sdcard/azahar/gpu_drivers/malisx2-0.7.1.zip"
        cases = {
            # name: (files before, Mali GPU, MaliSX2 set up)
            "fresh": ({}, True, True),
            "system driver": ({f"{self.AZAHAR}/files/config.txt": "x"}, True, True),
            "user folder": ({"sdcard/azahar/config/config.ini": "[Renderer]\n"}, True, True),
            "own driver": ({f"{driver}/meta.json": '{"name": "Turnip"}'}, True, False),
            "marked": ({mark: "malisx2-0.7.1.zip\n"}, True, False),
            "setup's unfinished": ({f"{driver}/.thimsy_package": "malisx2-0.7.1.zip"}, True, True),
            "no mali": ({}, False, False),
        }
        for name, (before, mali, set_up) in cases.items():
            with self.subTest(name):
                box = setup_sandbox.Sandbox(self.path("azahar-" + name.replace(" ", "-").replace("'", "")), text)
                box.apps([self.AZAHAR_LINE + "post_azahar"])
                box.etc("azahar-malisx2.tar.gz", pack)
                box.etc("malisx2-0.7.1.zip", util.slurp(f"{self.system}/etc/malisx2-0.7.1.zip"))
                if mali:
                    box._write("state/mali0", "")
                if before:
                    box.completed()
                    box.installed("org.azahar_emu.azahar")
                for rel, data in before.items():
                    box._write(rel, data)
                result = box.run(umask=0o077)
                self.assertEqual(result.returncode, 0, result.output + result.log)
                got = os.path.join(box.root, driver)
                if set_up:
                    self.assertIn("Setting up the MaliSX2 driver in Azahar.", result.log)
                    self.assertTrue(os.path.isfile(os.path.join(got, "libvulkan_malisx2.so")))
                    self.assertEqual(util.slurp(os.path.join(box.root, mark), text=True), "malisx2-0.7.1.zip\n")
                    self.assertIn("restorecon -RD /data/data/org.azahar_emu.azahar/files", result.calls)
                    self.assertTrue(os.path.isfile(os.path.join(box.root, listed)))
                else:
                    self.assertNotIn("Setting up the MaliSX2 driver in Azahar.", result.log)
                    self.assertFalse(os.path.exists(os.path.join(got, "libvulkan_malisx2.so")))
                    self.assertFalse(os.path.exists(os.path.join(box.root, listed)))
                for rel, data in before.items():
                    if name != "setup's unfinished":
                        self.assertEqual(util.slurp(os.path.join(box.root, rel), text=True), data, rel)

    DOLPHIN = "data/data/org.dolphinemu.dolphinemu"
    DOLPHIN_DRIVER = f"{DOLPHIN}/files/GPUDrivers/Extracted"
    DOLPHIN_CONFIG = "sdcard/Android/data/org.dolphinemu.dolphinemu/files/Config"

    def test_45_dolphin_nano(self):
        """Dolphin's one custom driver, as its own import unpacks it, and a post-install hook that selects it."""
        self.build(True)
        proc = self.assertOk(self.run_mod("45-dolphin"))
        self.assertIn("Dolphin will start with MaliSX2 (libvulkan_malisx2.so) and the Vulkan video backend", proc.stdout)
        with tarfile.open(f"{self.system}/etc/dolphin-malisx2.tar.gz") as t:
            members = {m.name: m for m in t}
            meta = t.extractfile(f"{self.DOLPHIN_DRIVER}/meta.json").read()
        self.assertEqual(sorted(members), [f"{self.DOLPHIN}/files", f"{self.DOLPHIN}/files/GPUDrivers",
                                           self.DOLPHIN_DRIVER, f"{self.DOLPHIN_DRIVER}/libvulkan_malisx2.so",
                                           f"{self.DOLPHIN_DRIVER}/meta.json"])
        self.assertEqual(json.loads(meta), systree.MALISX2_META)
        for name, m in members.items():
            self.assertEqual((m.uid, m.gid, m.mode), (0, 0, 0o771 if m.isdir() else 0o660), name)
        setup = self.setup_sh()
        start = setup.index("# Whether Dolphin's INI file FILE sets KEY")
        self.assertRegex(setup[:start], r"# thimsy: 45-dolphin-malisx2\.sh [0-9a-f]{16}\n$")
        hook = setup[setup.index("post_dolphin() {"):]
        self.assertLess(setup.index("post_dolphin() {"), setup.index('step "Starting configuration of the Thimsy system..."'))
        self.assertIn("tar -xzf /system/etc/dolphin-malisx2.tar.gz -C / && own_app_data org.dolphinemu.dolphinemu && "
                      "restorecon -RD /data/data/org.dolphinemu.dolphinemu/files && \\\n                dolphin_ini_add "
                      f"/{self.DOLPHIN_CONFIG}/GFX.ini Settings DriverLibName libvulkan_malisx2.so; }}; then\n", hook)
        # A run that fails or is cut off is tried again: setup's own MaliSX2 left unpicked counts as no driver.
        self.assertIn('grep -q "\\"libraryName\\"[[:space:]]*:[[:space:]]*\\"libvulkan_malisx2.so\\"" '
                      f"/{self.DOLPHIN_DRIVER}/meta.json; }}; then\n", hook)
        self.assertIn(f"dolphin_ini_add /{self.DOLPHIN_CONFIG}/Dolphin.ini Core GFXBackend Vulkan\n", hook)
        self.assertIn("    [ -e /dev/mali0 ] || return 0\n", hook)
        self.assertIn("Dolphin GameCube and Wii emulator|org.dolphinemu.dolphinemu|/system/etc/dolphin-master-2609-197.apk"
                      "||post_dolphin", util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))

    def test_45_dolphin_12(self):
        self.build(False)
        self.assertOk(self.run_mod("45-dolphin"))
        setup = self.setup_sh()
        self.assertRegex(setup, r"pm install /system/etc/dolphin-master-2609-197\.apk\n\n# thimsy: 45-dolphin-malisx2\.sh "
                                r"[0-9a-f]{16}\n# Whether Dolphin's INI file FILE sets KEY")
        body = setup[setup.index("dolphin_malisx2() {"):setup.index("pm install /system/etc/ARMSX2")]
        self.assertIn("echo \"Setting up the MaliSX2 driver in Dolphin.\"\n", body)
        self.assertIn("-C / && chown -R $u:$g /data/data/org.dolphinemu.dolphinemu/files && restorecon", body)
        self.assertTrue(body.endswith("}\ndolphin_malisx2\n\n"), body)
        self.assertTrue(os.path.isfile(f"{self.system}/etc/dolphin-malisx2.tar.gz"))

    def test_45_dolphin_skips_without_dolphin(self):
        for nano in (True, False):
            self.build(nano)
            if nano:
                apps = f"{self.system}/etc/gammaos/apps.list"
                lines = util.slurp(apps, text=True).splitlines(True)
                with open(apps, "w") as f:
                    f.writelines(a for a in lines if "|org.dolphinemu.dolphinemu|" not in a)
            else:
                setup = util.slurp(f"{self.system}/bin/setup.sh", text=True)
                with open(f"{self.system}/bin/setup.sh", "w") as f:
                    f.write(setup.replace("pm install /system/etc/dolphin-master-2609-197.apk\n", ""))
            before = util.manifest(self.system)
            self.assertIn("Dolphin or malisx2-0.7.1.zip isn't in added-apps.txt; skipping",
                          self.assertOk(self.run_mod("45-dolphin")).stdout)
            self.assertEqual(util.manifest(self.system), before)

    def test_45_replace_dolphin_nano(self):
        """Dolphin's post-install hook becomes the replace step, then the hook that was there (MaliSX2), with
        Dolphin's owner read again in between (a replaced Dolphin has a new user id). A second run changes
        nothing; without MaliSX2's hook the replace step is the whole hook."""
        apk = "/system/etc/dolphin-master-2609-197.apk"
        self.build(True)
        self.assertOk(self.run_mod("45-dolphin"))
        proc = self.assertOk(self.run_mod("45-replace"))
        self.assertIn(f"Setup replaces a Dolphin signed with another key by {apk}, keeping its data", proc.stdout)
        self.assertIn(f"Dolphin GameCube and Wii emulator|org.dolphinemu.dolphinemu|{apk}||post_dolphin_replace",
                      util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))
        setup = self.setup_sh()
        self.assertIn(f"\nDOLPHIN_REPLACE_APK={apk}\n", setup)
        self.assertIn("\npost_dolphin_replace() {\n    dolphin_replace\n"
                      "    APP_U=$(stat -c %U /data/data/org.dolphinemu.dolphinemu 2>/dev/null)\n"
                      "    APP_G=$(stat -c %G /data/data/org.dolphinemu.dolphinemu 2>/dev/null)\n"
                      "    post_dolphin\n}\n", setup)
        self.assertLess(setup.index("post_dolphin_replace() {"),
                        setup.index('step "Starting configuration of the Thimsy system..."'))
        before = util.manifest(self.system)
        self.assertIn("already post_dolphin_replace", self.assertOk(self.run_mod("45-replace")).stdout)
        self.assertOk(self.run_mod("45-dolphin"))
        self.assertEqual(util.manifest(self.system), before)
        # No MaliSX2 hook before it.
        self.build(True)
        self.assertOk(self.run_mod("45-replace"))
        self.assertIn("    APP_G=$(stat -c %G /data/data/org.dolphinemu.dolphinemu 2>/dev/null)\n}\n", self.setup_sh())
        self.assertIn(f"|{apk}||post_dolphin_replace", util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))

    def test_45_replace_dolphin_hook_in_first_boot_setup(self):
        """First boot with both of Dolphin's hooks: install_apps installs Dolphin, then the replace
        step runs (the sandbox's pm takes any APK, so it updates in place) and MaliSX2's hook after it."""
        self.will_boot()
        self.build(True)
        self.assertOk(self.run_mod("45-dolphin"))
        self.assertOk(self.run_mod("45-replace"))
        text = self.boot_script(1)
        self.assertLess(text.index("post_dolphin() {"), text.index("post_dolphin_replace() {"))
        box = setup_sandbox.Sandbox(self.path("dolphin-replace"), text)
        apk = "/system/etc/dolphin-master-2609-197.apk"
        box.apps([f"Dolphin GameCube and Wii emulator|org.dolphinemu.dolphinemu|{apk}||post_dolphin_replace"])
        box.etc("dolphin-malisx2.tar.gz", util.slurp(f"{self.system}/etc/dolphin-malisx2.tar.gz"))
        box._write("state/mali0", "")
        result = box.run()
        self.assertEqual(result.returncode, 0, result.output + result.log)
        self.assertNotIn("unknown post-install hook", result.log)
        self.assertNotIn("not found", result.output + result.log)
        self.assertEqual(result.installs(), [apk, apk])           # install_apps, then the replace step's -r
        self.assertIn("Dolphin updated to the image's build.", result.log)
        config = os.path.join(box.root, self.DOLPHIN_CONFIG)
        self.assertEqual(util.slurp(f"{config}/Dolphin.ini", text=True), "[Core]\nGFXBackend = Vulkan\n")
        self.assertEqual(util.slurp(f"{config}/GFX.ini", text=True), "[Settings]\nDriverLibName = libvulkan_malisx2.so\n")

    def test_45_replace_dolphin_12(self):
        """1.2: the replace lines go right after Dolphin's install line, before MaliSX2's."""
        self.build(False)
        self.assertOk(self.run_mod("45-dolphin"))
        self.assertOk(self.run_mod("45-replace"))
        setup = self.setup_sh()
        self.assertRegex(setup, r"pm install /system/etc/dolphin-master-2609-197\.apk\n\n# thimsy: 45-replace-dolphin\.sh "
                                r"[0-9a-f]{16}\n# Thimsy's own Dolphin in place of one signed with another key")
        self.assertLess(setup.index("\ndolphin_replace\n"), setup.index("# thimsy: 45-dolphin-malisx2.sh"))
        self.assertIn("\nDOLPHIN_REPLACE_APK=/system/etc/dolphin-master-2609-197.apk\n", setup)
        before = util.manifest(self.system)
        self.assertIn("left as it is", self.assertOk(self.run_mod("45-replace")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_45_replace_dolphin_skips_without_dolphin(self):
        for nano in (True, False):
            self.build(nano)
            if nano:
                apps = f"{self.system}/etc/gammaos/apps.list"
                lines = util.slurp(apps, text=True).splitlines(True)
                with open(apps, "w") as f:
                    f.writelines(a for a in lines if "|org.dolphinemu.dolphinemu|" not in a)
            else:
                setup = util.slurp(f"{self.system}/bin/setup.sh", text=True)
                with open(f"{self.system}/bin/setup.sh", "w") as f:
                    f.write(setup.replace("pm install /system/etc/dolphin-master-2609-197.apk\n", ""))
            before = util.manifest(self.system)
            self.assertIn("Dolphin isn't installed by setup (added-apps.txt); skipping",
                          self.assertOk(self.run_mod("45-replace")).stdout)
            self.assertEqual(util.manifest(self.system), before)

    def test_45_dolphin_refuses_a_driver_dolphin_would_not_take(self):
        """Dolphin's import refuses a meta.json that is not schema 1 with exactly its fields; so does the build."""
        bad = [{k: v for k, v in systree.MALISX2_META.items() if k != "schemaVersion"},
               {**systree.MALISX2_META, "schemaVersion": 2},
               {**systree.MALISX2_META, "extra": "x"},
               {**systree.MALISX2_META, "minApi": 35},
               {**systree.MALISX2_META, "libraryName": "../libvulkan.so"}]
        for meta in bad:
            with self.subTest(meta=meta):
                self.build(True)
                systree.malisx2_zip(f"{self.system}/etc/malisx2-0.7.1.zip", meta)
                before = util.manifest(self.system)
                proc = self.run_mod("45-dolphin")
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn("meta.json", proc.stderr)
                self.assertEqual(util.manifest(self.system), before)
        # A library meta.json names but the zip lacks.
        self.build(True)
        systree.malisx2_zip(f"{self.system}/etc/malisx2-0.7.1.zip", {**systree.MALISX2_META, "libraryName": "libx.so"})
        before = util.manifest(self.system)
        self.assertNotEqual(self.run_mod("45-dolphin").returncode, 0)
        self.assertEqual(util.manifest(self.system), before)

    def dolphin_box(self, name, text, pack, mali=True):
        """A sandbox with Dolphin listed with post_dolphin, its payload, and a Mali GPU unless MALI is false."""
        box = setup_sandbox.Sandbox(self.path(name), text)
        box.apps(["Dolphin GameCube and Wii emulator|org.dolphinemu.dolphinemu|"
                  "/system/etc/dolphin-master-2609-197.apk||post_dolphin"])
        box.etc("dolphin-malisx2.tar.gz", pack)
        if mali:
            box._write("state/mali0", "")
        return box

    def test_45_dolphin_hook_in_first_boot_setup(self):
        """First boot: a new Dolphin, or one still on its defaults, gets MaliSX2 and Vulkan; the
        driver or backend a user picked, a driver a user installed, a Config folder on a card and a device
        without a Mali GPU stay as they are."""
        self.will_boot()
        self.build(True)
        self.assertOk(self.run_mod("45-dolphin"))
        text = self.boot_script(1)
        pack = util.slurp(f"{self.system}/etc/dolphin-malisx2.tar.gz")
        gfx, ini = f"{self.DOLPHIN_CONFIG}/GFX.ini", f"{self.DOLPHIN_CONFIG}/Dolphin.ini"
        meta = f"{self.DOLPHIN_DRIVER}/meta.json"
        malisx2 = "[Settings]\nDriverLibName = libvulkan_malisx2.so\n"
        vulkan = "[Core]\nGFXBackend = Vulkan\n"
        cases = {
            # name: (files before, files after; None: no such file)
            "fresh": ({}, {gfx: malisx2, ini: vulkan}),
            # An install updated from an earlier build, never switched: the keys go in their sections.
            "untouched": ({gfx: "[Settings]\nShowFPS = True", ini: "[General]\nISOPaths = 1\n[Core]\nCPUCore = 4\n"},
                          {gfx: "[Settings]\nDriverLibName = libvulkan_malisx2.so\nShowFPS = True\n",
                           ini: "[General]\nISOPaths = 1\n[Core]\nGFXBackend = Vulkan\nCPUCore = 4\n"}),
            "other sections": ({gfx: "[Enhancements]\nMaxAnisotropy = 2\n"},
                               {gfx: "[Enhancements]\nMaxAnisotropy = 2\n" + malisx2, ini: vulkan}),
            # The system driver picked (Dolphin writes the key empty) and OpenGL picked.
            "picked": ({gfx: "[Settings]\nDriverLibName = \n", ini: "[Core]\nGFXBackend = OGL\n"},
                       {gfx: "[Settings]\nDriverLibName = \n", ini: "[Core]\nGFXBackend = OGL\n", meta: None}),
            # A driver the user installed: only the backend, still on its default, changes.
            "own driver": ({meta: '{"name": "Turnip"}', gfx: "[Settings]\ndriverlibname = libvulkan_freedreno.so\n"},
                           {meta: '{"name": "Turnip"}', gfx: "[Settings]\ndriverlibname = libvulkan_freedreno.so\n",
                            ini: vulkan}),
            # Another driver installed and not (yet) picked: left as it is.
            "own driver unpicked": ({meta: '{"name": "Turnip", "libraryName": "libvulkan_freedreno.so"}'},
                                    {meta: '{"name": "Turnip", "libraryName": "libvulkan_freedreno.so"}', gfx: None,
                                     ini: vulkan}),
            # Setup's own MaliSX2 that a cut-off run left unpicked: set up again.
            "setup's unfinished": ({meta: json.dumps(systree.MALISX2_META), ini: "[Core]\nGFXBackend = OGL\n"},
                                   {gfx: malisx2, ini: "[Core]\nGFXBackend = OGL\n"}),
        }
        sd = "sdcard/Android/data/org.dolphinemu.dolphinemu"
        for name, (before, after) in cases.items():
            with self.subTest(name):
                box = self.dolphin_box(name.replace(" ", "-").replace("'", ""), text, pack)
                if before:
                    box.completed()
                    box.installed("org.dolphinemu.dolphinemu")
                for rel, data in before.items():
                    box._write(rel, data)
                result = box.run(umask=0o077)
                self.assertEqual(result.returncode, 0, result.output + result.log)
                for rel, want in after.items():
                    path = os.path.join(box.root, rel)
                    got = util.slurp(path, text=True) if os.path.exists(path) else None
                    self.assertEqual(got, want, rel)
                driver = os.path.join(box.root, self.DOLPHIN_DRIVER)
                if "DriverLibName = libvulkan_malisx2.so" in (after.get(gfx) or ""):
                    self.assertEqual(sorted(os.listdir(driver)), ["libvulkan_malisx2.so", "meta.json"])
                    self.assertIn("Setting up the MaliSX2 driver in Dolphin.", result.log)
                    self.assertIn("chown -R root:root /data/data/org.dolphinemu.dolphinemu", result.calls)
                    self.assertIn("restorecon -RD /data/data/org.dolphinemu.dolphinemu/files", result.calls)
                else:
                    self.assertNotIn("Setting up the MaliSX2 driver in Dolphin.", result.log)
                self.assertFalse(os.path.exists(os.path.join(box.root, f"{gfx}.thimsy")))
                self.assertIn(f"chown root:ext_data_rw /sdcard/Android/data/org.dolphinemu.dolphinemu "
                              f"/sdcard/Android/data/org.dolphinemu.dolphinemu/files /{self.DOLPHIN_CONFIG} "
                              f"/{self.DOLPHIN_CONFIG}/Dolphin.ini /{self.DOLPHIN_CONFIG}/GFX.ini", result.calls)
                # Under init's umask 077, the folders and INI files get vold's mode, not 0700 and 0600.
                for rel in (sd, f"{sd}/files", self.DOLPHIN_CONFIG):
                    self.assertEqual(os.stat(os.path.join(box.root, rel)).st_mode & 0o7777, 0o2770, rel)
                for rel in (gfx, ini):
                    if os.path.exists(os.path.join(box.root, rel)):
                        self.assertEqual(os.stat(os.path.join(box.root, rel)).st_mode & 0o777, 0o660, rel)
        # A step that fails (here restorecon) leaves nothing Dolphin would list; the next setup run sets it up.
        box = self.dolphin_box("failed", text, pack)
        restorecon = util.slurp(os.path.join(box.root, "fake/restorecon"), text=True)
        box._write("fake/restorecon", restorecon + "exit 1\n", 0o755)
        result = box.run(umask=0o077)
        self.assertEqual(result.returncode, 0, result.output + result.log)
        self.assertIn("warning: MaliSX2 was not set up in Dolphin; the next setup run tries again.", result.log)
        self.assertFalse(os.path.exists(os.path.join(box.root, f"{self.DOLPHIN}/files")))
        self.assertFalse(os.path.exists(os.path.join(box.root, gfx)))
        self.assertEqual(util.slurp(os.path.join(box.root, ini), text=True), vulkan)
        box._write("fake/restorecon", restorecon, 0o755)
        box.completed()
        result = box.run(umask=0o077)
        self.assertEqual(result.returncode, 0, result.output + result.log)
        self.assertIn("Setting up the MaliSX2 driver in Dolphin.", result.log)
        self.assertEqual(util.slurp(os.path.join(box.root, gfx), text=True), malisx2)
        self.assertEqual(sorted(os.listdir(os.path.join(box.root, self.DOLPHIN_DRIVER))),
                         ["libvulkan_malisx2.so", "meta.json"])
        # Storage full while an INI file is written: the user's file stays, whole.
        full = text.replace("\n", "\nprintf() { return 1; }\n", 1)
        box = self.dolphin_box("full", full, pack)
        box.completed()
        box.installed("org.dolphinemu.dolphinemu")
        mine = {gfx: "[Settings]\nShowFPS = True\n", ini: "[General]\nISOPaths = 1\n[Core]\nCPUCore = 4\n"}
        for rel, data in mine.items():
            box._write(rel, data)
        result = box.run(umask=0o077)
        self.assertEqual(result.returncode, 0, result.output + result.log)
        self.assertIn("warning: MaliSX2 was not set up in Dolphin", result.log)
        self.assertEqual({rel: util.slurp(os.path.join(box.root, rel), text=True) for rel in mine}, mine)
        # No Mali GPU: Dolphin keeps its own defaults.
        box = self.dolphin_box("no-mali", text, pack, mali=False)
        result = box.run()
        self.assertEqual(result.returncode, 0, result.output + result.log)
        self.assertFalse(os.path.exists(os.path.join(box.root, "sdcard/Android/data/org.dolphinemu.dolphinemu")))
        self.assertFalse(os.path.exists(os.path.join(box.root, f"{self.DOLPHIN}/files")))
        # Config moved to a microSD card that is out: nothing is written, through the link or beside it.
        box = self.dolphin_box("moved", text, pack)
        box.completed()
        box.installed("org.dolphinemu.dolphinemu")
        os.makedirs(os.path.join(box.root, os.path.dirname(self.DOLPHIN_CONFIG)))
        os.symlink("/storage/1234-ABCD/emulator_config/dolphin/Config", os.path.join(box.root, self.DOLPHIN_CONFIG))
        result = box.run()
        self.assertEqual(result.returncode, 0, result.output + result.log)
        self.assertFalse(os.path.exists(os.path.join(box.root, f"{self.DOLPHIN}/files")))
        self.assertFalse(os.path.exists(os.path.join(box.root, "storage")))
        self.assertFalse([c for c in result.calls if "dolphin" in c and c.startswith(("chown", "restorecon"))])

    SCUMMVM_APP = "ScummVM|org.scummvm.scummvm|/system/etc/scummvm-2026.3.0.apk||"
    BASS = "sdcard/ROMs/scummvm/Beneath a Steel Sky"
    SCUMMVM_INI = ("[scummvm]\nversioninfo=2026.3.0\n\n[sky]\ndescription=Beneath a Steel Sky (CD/DOS/English)\n"
                   "engineid=sky\ngameid=sky\nextra=CD\nlanguage=en\nplatform=pc\n"
                   "path=/storage/emulated/0/ROMs/scummvm/Beneath a Steel Sky\n")

    def scummvm_nano(self, game=True):
        """The 1.4.4 base as 46-scummvm-game.sh finds it: ScummVM listed, BASS in the ROM pack."""
        self.build(True)
        self.list_app(self.SCUMMVM_APP)
        self.rom_pack(game)

    def rom_pack(self, game=True):
        files = {"sdcard/ROMs": None, "sdcard/ROMs/scummvm": None}
        if game:
            files.update({self.BASS: None, f"{self.BASS}/sky.dsk": b"dsk", f"{self.BASS}/sky.dnr": b"dnr",
                          f"{self.BASS}.scummvm": b"sky\n"})
        systree.payload(f"{self.system}/etc/roms.tar.zst", files)

    def test_51_buttonmap_arcade(self):
        """The arcade tables go into nano_xmb/buttonmap/arcade on Nano's base, labelled like /system; a
        table made for another core build than the lock's fails the build unless ALLOW_STALE=1; the 1.2
        base has no Nano and is left alone."""
        self.build(True)
        proc = self.assertOk(self.run_mod("51"))
        self.assertIn("installed 3 arcade tables and 1 licence", proc.stdout)
        dest = f"{self.system}/etc/nano_xmb/buttonmap/arcade"
        self.assertEqual(sorted(os.listdir(dest)), ["LICENSE.fbneo.txt", "fbneo.tsv", "mame.tsv", "mame2003_plus.tsv"])
        for name in os.listdir(dest):
            self.assertEqual(util.slurp(f"{dest}/{name}"), util.slurp(f"{util.MODS}/buttonmap-arcade/{name}"))
            self.assertIn(f"setfattr -n security.selinux -v u:object_r:system_file:s0 {dest}/{name}",
                          self.shim_calls("setfattr"))
        # Another lock for MAME: refused, nothing installed.
        self.build(True)
        mods = self.path("mods")
        os.makedirs(f"{mods}/buttonmap-arcade")
        os.makedirs(self.path("scripts"))
        for rel in ("mods/51-buttonmap-arcade.sh", "mods/buttonmap-arcade/mame.tsv", "mods/buttonmap-arcade/mame2003_plus.tsv",
                    "mods/buttonmap-arcade/fbneo.tsv", "mods/buttonmap-arcade/LICENSE.fbneo.txt", "scripts/modlib.sh"):
            self.write(rel, util.slurp(os.path.join(util.ROOT, rel)))
        text = util.slurp(f"{util.MODS}/retroarch-cores.lock", text=True)
        pinned = re.search(r"^mamearcade_libretro_android\.so\.zip  ([0-9a-f]{64}) ", text, re.M).group(1)
        text = text.replace(pinned, "0" * 64, 1)
        self.write("mods/retroarch-cores.lock", text)
        cmd = ["bash", f"{mods}/51-buttonmap-arcade.sh", self.system, self.cache]
        env = {"PATH": self.shims + os.pathsep + os.environ["PATH"], "SHIM_LOG": self.log}
        proc = util.run(["unshare", "-Ur"] + cmd, env=env)
        self.assertFails(proc, "mame.tsv was made for mamearcade", "rerun tools/arcade-inputs")
        self.assertFalse(os.path.exists(f"{self.system}/etc/nano_xmb/buttonmap/arcade"))
        proc = util.run(["unshare", "-Ur"] + cmd, env=dict(env, ALLOW_STALE="1"))
        self.assertOk(proc)
        self.assertIn("installed anyway (ALLOW_STALE=1)", proc.stderr)
        # FinalBurn Neo's table without its licence beside it (D4): refused.
        os.remove(f"{mods}/buttonmap-arcade/LICENSE.fbneo.txt")
        self.assertFails(util.run(["unshare", "-Ur"] + cmd, env=dict(env, ALLOW_STALE="1")),
                         "fbneo.tsv without LICENSE.fbneo.txt")
        self.build(False)
        before = util.manifest(self.system)
        self.assertIn("skipping", self.assertOk(self.run_mod("51")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_46_scummvm_nano(self):
        """ScummVM's entry points at the ROM pack's copy, which RetroArch's core reads too."""
        self.scummvm_nano()
        self.assertOk(self.run_mod("46"))
        app = "data/data/org.scummvm.scummvm"
        out = systree.read_payload(f"{self.system}/etc/scummvm.tar.zst")
        self.assertEqual(sorted(out), [f"{app}/files", f"{app}/files/scummvm.ini"])
        self.assertEqual(out[f"{app}/files/scummvm.ini"].decode(), self.SCUMMVM_INI)
        self.assertFalse(os.path.exists(f"{self.system}/etc/scummvm-bass.tar.xz"))
        setup = self.setup_sh()
        hook = setup.index("post_scummvm() {")
        self.assertRegex(setup[:hook], r"# thimsy: 46-scummvm-game\.sh [0-9a-f]{16}\n$")
        self.assertLess(hook, setup.index('step "Starting configuration of the Thimsy system..."'))
        self.assertIn(f"[ -e /{app}/files/scummvm.ini ] && return 0", setup)
        self.assertIn("extract_archive /system/etc/scummvm.tar.zst && own_app_data org.scummvm.scummvm", setup)
        self.assertIn(self.SCUMMVM_APP + "post_scummvm",
                      util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))
        self.assertEqual(self.shim_calls("curl"), [])
        before = util.manifest(self.system)
        self.assertIn("left as it is", self.assertOk(self.run_mod("46")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_46_scummvm_payload_modes(self):
        self.scummvm_nano()
        self.assertOk(self.run_mod("46"))
        raw = subprocess.run(["zstd", "-q", "-dc", f"{self.system}/etc/scummvm.tar.zst"],
                             capture_output=True, check=True).stdout
        with tarfile.open(fileobj=io.BytesIO(raw)) as t:
            members = {m.name: m for m in t}
        ini = members["data/data/org.scummvm.scummvm/files/scummvm.ini"]
        folder = members["data/data/org.scummvm.scummvm/files"]
        self.assertEqual((ini.mode, ini.uid, ini.gid), (0o660, 0, 0))
        self.assertEqual((folder.mode, folder.uid), (0o771, 0))

    def test_46_scummvm_nano_without_game(self):
        self.scummvm_nano(game=False)
        before = util.manifest(self.system)
        self.assertIn("ScummVM is left to set itself up", self.assertOk(self.run_mod("46")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_46_skips_without_scummvm(self):
        for nano in (True, False):
            self.build(nano)
            if not nano:
                text = self.setup_sh().replace("pm install /system/etc/scummvm-2026.3.0.apk\n", "")
                systree.write(f"{self.system}/bin/setup.sh", text, 0o755)
            before = util.manifest(self.system)
            self.assertIn("ScummVM isn't in added-apps.txt; skipping", self.assertOk(self.run_mod("46")).stdout)
            self.assertEqual(util.manifest(self.system), before)

    def test_46_hook_in_first_boot_setup(self):
        """First boot: the hook writes the settings on a fresh install, then never again."""
        self.will_boot()
        self.scummvm_nano()
        self.assertOk(self.run_mod("46"))
        text = self.boot_script(0)
        pack = util.slurp(f"{self.system}/etc/scummvm.tar.zst")
        ini = "data/data/org.scummvm.scummvm/files/scummvm.ini"
        for name, rerun in (("fresh", False), ("rerun", True)):
            with self.subTest(name):
                box = setup_sandbox.Sandbox(self.path(name), text)
                box.apps([self.SCUMMVM_APP + "post_scummvm"])
                box.etc("scummvm.tar.zst", pack)
                if rerun:
                    box.completed()
                    box.installed("org.scummvm.scummvm")
                    os.makedirs(os.path.join(box.root, os.path.dirname(ini)))
                    with open(os.path.join(box.root, ini), "w") as f:
                        f.write("[scummvm]\nmine=1\n")
                result = box.run()
                self.assertEqual(result.returncode, 0, result.output + result.log)
                got = util.slurp(os.path.join(box.root, ini), text=True)
                if rerun:
                    self.assertEqual(got, "[scummvm]\nmine=1\n")
                    self.assertNotIn("Adding Beneath a Steel Sky to ScummVM.", result.log)
                else:
                    self.assertEqual(got, self.SCUMMVM_INI)
                    self.assertIn("Adding Beneath a Steel Sky to ScummVM.", result.log)
                    self.assertIn("chown -R root:root /data/data/org.scummvm.scummvm", result.calls)
                    self.assertIn("restorecon -RD /data/data/org.scummvm.scummvm/files", result.calls)
                    self.assertNotIn("scummvm.tar.zst", result.log)   # no missing-payload or extract warning
                    self.assertNotIn("no owner captured", result.log)

    HAKUX_APP = "hakuX Xbox emulator|com.rfandango.haku_x|/system/etc/hakuX-1.3.0-a7cdb5a-thimsy1.apk||"
    HAKUX_URI = "content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fxbox"
    HAKUX_PREFS = ("<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                   f"    <string name=\"gamesFolders\">{HAKUX_URI}</string>\n"
                   f"    <string name=\"gamesFolderUri\">{HAKUX_URI}</string>\n"
                   "    <boolean name=\"setup_complete\" value=\"true\" />\n"
                   f"    <string name=\"thimsy_folders\">{HAKUX_URI}</string>\n</map>\n")

    def hakux_nano(self):
        """The 1.4.4 base as 47-hakux-folder.sh finds it: hakuX listed."""
        self.build(True)
        self.list_app(self.HAKUX_APP)

    def test_47_hakux_nano(self):
        """hakuX's settings name the Xbox system's folder, and setup gives hakuX that folder first."""
        self.hakux_nano()
        self.assertOk(self.run_mod("47"))
        app = "data/data/com.rfandango.haku_x"
        out = systree.read_payload(f"{self.system}/etc/hakux.tar.zst")
        self.assertEqual(sorted(out), [f"{app}/shared_prefs", f"{app}/shared_prefs/x1box_prefs.xml"])
        self.assertEqual(out[f"{app}/shared_prefs/x1box_prefs.xml"].decode(), self.HAKUX_PREFS)
        raw = subprocess.run(["zstd", "-q", "-dc", f"{self.system}/etc/hakux.tar.zst"],
                             capture_output=True, check=True).stdout
        with tarfile.open(fileobj=io.BytesIO(raw)) as t:
            members = {m.name: m for m in t}
        prefs, folder = members[f"{app}/shared_prefs/x1box_prefs.xml"], members[f"{app}/shared_prefs"]
        self.assertEqual((prefs.mode, prefs.uid, prefs.gid), (0o660, 0, 0))
        self.assertEqual((folder.mode, folder.uid), (0o771, 0))
        setup = self.setup_sh()
        hook = setup.index("hakux_uri_grant() {")
        self.assertRegex(setup[:hook], r"# thimsy: 47-hakux-folder\.sh [0-9a-f]{16}\n# Gives hakuX a folder")
        self.assertLess(setup.index("post_hakux() {"), setup.index('step "Starting configuration of the Thimsy system..."'))
        self.assertIn(f"[ -e /{app}/shared_prefs/x1box_prefs.xml ] && return 0", setup)
        self.assertIn("mkdir -p /sdcard/ROMs/xbox && hakux_uri_grant primary ROMs/xbox && \\\n"
                      "        extract_archive /system/etc/hakux.tar.zst && own_app_data com.rfandango.haku_x", setup)
        self.assertIn(self.HAKUX_APP + "post_hakux", util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))
        before = util.manifest(self.system)
        self.assertIn("left as it is", self.assertOk(self.run_mod("47")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_47_skips(self):
        for nano, hakux, why in ((True, False, "isn't in added-apps.txt"), (False, False, "isn't in added-apps.txt"),
                                 (False, True, "only on the 1.4.4 base, and PanVK only with its package")):
            # Without hakuX on either base, or the 1.2 base with hakuX but without PanVK's package.
            if hakux:
                self.hakux_12(panvk=False)
            else:
                self.build(nano)
            before = util.manifest(self.system)
            self.assertIn(why, self.assertOk(self.run_mod("47")).stdout)
            self.assertEqual(util.manifest(self.system), before)

    def test_47_hook_in_first_boot_setup(self):
        """First boot: the grant, then the settings, on a fresh install only."""
        self.will_boot()
        self.hakux_nano()
        self.assertOk(self.run_mod("47"))
        text = self.boot_script(0)
        pack = util.slurp(f"{self.system}/etc/hakux.tar.zst")
        prefs = "data/data/com.rfandango.haku_x/shared_prefs/x1box_prefs.xml"
        for name, answer, rerun in (("fresh", "ok", False), ("refused", "fail", False), ("rerun", "ok", True)):
            with self.subTest(name):
                box = setup_sandbox.Sandbox(self.path(name), text)
                box.apps([self.HAKUX_APP + "post_hakux"])
                box.etc("hakux.tar.zst", pack)
                box.bridge(answer)
                # The wizard's Wi-Fi command, from before the installs; "refused" is a boot without one.
                last = 0 if name == "refused" else 3000123456
                if last:
                    box._write("state/prop_sys_gammaos_nano_net_cmd", f"{last}|wifi_connect|home|1\n")
                if rerun:
                    box.completed()
                    box.installed("com.rfandango.haku_x")
                    os.makedirs(os.path.join(box.root, os.path.dirname(prefs)))
                    with open(os.path.join(box.root, prefs), "w") as f:
                        f.write("<map>mine</map>\n")
                result = box.run()
                self.assertEqual(result.returncode, 0, result.output + result.log)
                got = util.slurp(os.path.join(box.root, prefs), text=True) if os.path.exists(
                    os.path.join(box.root, prefs)) else None
                grants = [c for c in result.calls if c.startswith("setprop sys.gammaos.nano.net_cmd ")]
                if rerun:
                    self.assertEqual(got, "<map>mine</map>\n")
                    self.assertEqual(grants, [])
                    continue
                self.assertTrue(os.path.isdir(os.path.join(box.root, "sdcard/ROMs/xbox")))
                # Just above it: Nano's next command is above this one, or the bridge would drop it.
                self.assertEqual(grants[0], f"setprop sys.gammaos.nano.net_cmd {last + 1}|uri_grant|"
                                            "com.rfandango.haku_x|primary|ROMs/xbox")
                if answer == "ok":
                    self.assertEqual(len(grants), 1)
                    self.assertEqual(got, self.HAKUX_PREFS)
                    self.assertIn("chown -R root:root /data/data/com.rfandango.haku_x", result.calls)
                    self.assertIn("restorecon -RD /data/data/com.rfandango.haku_x/shared_prefs", result.calls)
                    self.assertNotIn("hakux.tar.zst", result.log)   # no missing-payload or extract warning
                    self.assertNotIn("not given", result.log)
                    self.assertNotIn("no owner captured", result.log)
                else:
                    self.assertIsNone(got)   # Nano gives the folder and writes them later
                    self.assertIn("warning: hakuX was not given ROMs/xbox", result.log)

    PANVK_ZIP = "Mesa-PanVK-26.3.1-thimsy8.zip"
    PANVK_FILES = {"meta.json": b'{"name": "Mesa-PanVK-26.3.1-thimsy8", "libraryName": "libvulkan_panfrost.so"}',
                   "libvulkan_panfrost.so": b"\x7fELF fake panvk",
                   "SHA256SUMS.txt": b"0000  libvulkan_panfrost.so\n"}
    HAKUX_12 = "pm install /system/etc/hakuX-1.3.0-a7cdb5a-thimsy1.apk\n"

    def panvk_zip(self, file=PANVK_ZIP):
        with zipfile.ZipFile(f"{self.system}/etc/{file}", "w") as z:
            for name, data in self.PANVK_FILES.items():
                z.writestr(name, data)

    def hakux_panvk(self, malisx2=True):
        """hakux_nano with PanVK's driver package in /system/etc (40-added-apps.sh puts it there)."""
        self.hakux_nano()
        self.panvk_zip()
        if not malisx2:
            os.remove(f"{self.system}/etc/malisx2-0.7.1.zip")

    def hakux_12(self, panvk=True):
        """The 1.2 base as 47-hakux-folder.sh finds it: hakuX installed by setup.sh, with PanVK's package."""
        self.build(False)
        setup = util.slurp(f"{self.system}/bin/setup.sh", text=True)
        anchor = "pm install /system/etc/ARMSX2-2.9.2.apk\n"
        with open(f"{self.system}/bin/setup.sh", "w") as f:
            f.write(setup.replace(anchor, anchor + self.HAKUX_12))
        if panvk:
            self.panvk_zip()

    def check_panvk_pack(self):
        """The driver pack: hakuX's files/gpu_driver as GpuDriverHelper.useDriver leaves it, and not setup's mark."""
        files = "data/data/com.rfandango.haku_x/files"
        drv = f"{files}/gpu_driver"
        with tarfile.open(f"{self.system}/etc/hakux-panvk.tar.gz") as t:
            members = {m.name: m for m in t}
            data = {m.name: t.extractfile(m).read() for m in t if m.isfile()}
        self.assertEqual(sorted(members), sorted([files, drv, f"{drv}/.hakux_package"]
                                                 + [f"{drv}/{n}" for n in self.PANVK_FILES]))
        for name, content in self.PANVK_FILES.items():
            self.assertEqual(data[f"{drv}/{name}"], content)
        # GpuDriverHelper.isInUse compares the file's whole text with the stored zip's name.
        self.assertEqual(data[f"{drv}/.hakux_package"], self.PANVK_ZIP.encode())
        for m in members.values():
            self.assertEqual((m.mode, m.uid, m.gid), (0o771 if m.isdir() else 0o660, 0, 0), m.name)

    def test_47_hakux_panvk(self):
        """hakuX's driver in use is PanVK, unpacked as its GPU driver screen does; both zips are in its list."""
        self.hakux_panvk()
        self.assertIn("hakuX will start with PanVK", self.assertOk(self.run_mod("47")).stdout)
        self.check_panvk_pack()
        # The settings payload is unchanged: shared_prefs only.
        self.assertEqual(sorted(systree.read_payload(f"{self.system}/etc/hakux.tar.zst")),
                         ["data/data/com.rfandango.haku_x/shared_prefs",
                          "data/data/com.rfandango.haku_x/shared_prefs/x1box_prefs.xml"])
        setup = self.setup_sh()
        post = setup[setup.index("post_hakux() {"):]
        self.assertTrue(post.startswith("post_hakux() {\n    hakux_gpu_driver\n"), post[:80])
        self.assertLess(setup.index("hakux_gpu_driver() {"), setup.index("post_hakux() {"))
        self.assertIn("[ -e /dev/mali0 ] || return 0", setup)
        self.assertIn("tar -xzf /system/etc/hakux-panvk.tar.gz -C / && own_app_data com.rfandango.haku_x && ", setup)
        self.assertIn(f"cp /system/etc/{self.PANVK_ZIP} /system/etc/malisx2-0.7.1.zip $store/", setup)
        # The mark goes in last, after every other step.
        self.assertIn(f"echo {self.PANVK_ZIP} >$mark && chown \"$u:$g\" $mark && chmod 660 $mark && "
                      "restorecon $mark; then\n", setup)
        before = util.manifest(self.system)
        self.assertIn("left as it is", self.assertOk(self.run_mod("47")).stdout)
        self.assertEqual(util.manifest(self.system), before)
        # Without MaliSX2's zip only PanVK's is listed; without PanVK's, no driver step at all (test_47_hakux_nano).
        self.hakux_panvk(malisx2=False)
        self.assertOk(self.run_mod("47"))
        self.assertIn(f"cp /system/etc/{self.PANVK_ZIP} $store/", self.setup_sh())
        self.assertIn(f"chmod 660 $store/{self.PANVK_ZIP} && \\\n", self.setup_sh())

    def test_47_hakux_panvk_12(self):
        """The 1.2 base: no games folder (no bridge), but the same PanVK step right after hakuX's install."""
        self.hakux_12()
        proc = self.assertOk(self.run_mod("47"))
        self.assertIn("hakuX will start with PanVK", proc.stdout)
        self.assertNotIn("games folder", proc.stdout)
        self.check_panvk_pack()
        self.assertFalse(os.path.exists(f"{self.system}/etc/hakux.tar.zst"))
        setup = self.setup_sh()
        self.assertRegex(setup, r"pm install /system/etc/hakuX-1\.3\.0-a7cdb5a-thimsy1\.apk\n\n# thimsy: 47-hakux-folder\.sh "
                                r"[0-9a-f]{16}\n# PanVK as hakuX's Vulkan driver")
        body = setup[setup.index("hakux_gpu_driver() {"):setup.index("pm install /system/etc/scummvm")]
        self.assertIn('echo "Setting up the PanVK driver in hakuX."\n', body)
        self.assertIn("-C / && chown -R $u:$g /data/data/com.rfandango.haku_x/files && restorecon", body)
        self.assertTrue(body.endswith("}\nhakux_gpu_driver\n\n"), body)
        self.assertNotIn("uri_grant", setup)
        before = util.manifest(self.system)
        self.assertIn("left as it is", self.assertOk(self.run_mod("47")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def panvk_cases(self, text, nano, etc):
        """Runs the PanVK step in sandboxes with setup.sh TEXT (the image's, or the 1.2 lines alone)."""
        app = "data/data/com.rfandango.haku_x"
        drv, mark = f"{app}/files/gpu_driver", f"{app}/files/.thimsy_gpu_driver"
        sd = "sdcard/Android/data/com.rfandango.haku_x"
        store = f"{sd}/files/gpu_drivers"
        prefs = f"{app}/shared_prefs/x1box_prefs.xml"
        unfinished = {f"{drv}/{n}": d.decode() for n, d in self.PANVK_FILES.items()}
        unfinished[f"{drv}/.hakux_package"] = self.PANVK_ZIP

        def box_for(name, mali, rerun):
            box = setup_sandbox.Sandbox(self.path(f"{nano}-" + re.sub(r"[^A-Za-z0-9]+", "_", name)), text)
            if nano:
                box.apps([self.HAKUX_APP + "post_hakux"])
                box.bridge()
            for n, data in etc.items():
                box.etc(n, data)
            if mali:
                box._write("state/mali0", "")
            if rerun or not nano:   # 1.2: setup.sh is only these lines, after hakuX's install
                box.completed()
                box.installed("com.rfandango.haku_x")
            if rerun and nano:
                box._write(prefs, "<map>mine</map>\n")
            return box

        def log(result):
            return result.log if nano else result.output

        def check_set_up(box, result):
            got = sorted(os.listdir(os.path.join(box.root, drv)))
            self.assertIn("Setting up the PanVK driver in hakuX.", log(result))
            self.assertNotIn("PanVK was not set up", log(result))
            self.assertEqual(got, sorted([".hakux_package"] + list(self.PANVK_FILES)))
            self.assertEqual(util.slurp(os.path.join(box.root, drv, ".hakux_package")), self.PANVK_ZIP.encode())
            self.assertEqual(util.slurp(os.path.join(box.root, mark), text=True), self.PANVK_ZIP + "\n")
            self.assertEqual(sorted(os.listdir(os.path.join(box.root, store))), sorted([self.PANVK_ZIP, "malisx2-0.7.1.zip"]))
            self.assertEqual(util.slurp(os.path.join(box.root, store, self.PANVK_ZIP)), etc[self.PANVK_ZIP])
            self.assertIn("chown -R root:root /data/data/com.rfandango.haku_x" + ("" if nano else "/files"), result.calls)
            self.assertIn("restorecon -RD /data/data/com.rfandango.haku_x/files", result.calls)
            self.assertIn("chown -R root:ext_data_rw /sdcard/Android/data/com.rfandango.haku_x", result.calls)
            self.assertIn(f"chown root:root /{mark}", result.calls)
            self.assertIn(f"restorecon /{mark}", result.calls)
            # Under init's umask 077, vold's modes for the Android/data folders and zips, not 0700 and 0600.
            for rel in (sd, f"{sd}/files", store):
                self.assertEqual(os.stat(os.path.join(box.root, rel)).st_mode & 0o7777, 0o2770, rel)
            for rel in (f"{store}/{self.PANVK_ZIP}", f"{store}/malisx2-0.7.1.zip", mark):
                self.assertEqual(os.stat(os.path.join(box.root, rel)).st_mode & 0o777, 0o660, rel)
            self.assertNotIn("no owner captured", log(result))

        # name: (Mali GPU, setup ran before, what hakuX has, PanVK set up)
        cases = {
            "fresh": (True, False, {}, True),
            "no Mali GPU": (False, False, {}, False),
            "untouched, updated": (True, True, {f"{drv}/": ""}, True),
            "setup's PanVK left unfinished": (True, True, unfinished, True),
            "a driver in use": (True, True, {f"{drv}/meta.json": "{}", f"{drv}/libvulkan_x.so": "x"}, False),
            "the system driver, a package kept": (True, True, {f"{drv}/": "", f"{store}/mine.zip": "PK"}, False),
            "the system driver after setup's PanVK": (True, True, {f"{drv}/": "", mark: "x"}, False),
        }
        for name, (mali, rerun, has, panvk) in cases.items():
            with self.subTest(name, nano=nano):
                box = box_for(name, mali, rerun)
                before = {}
                for rel, content in has.items():
                    if rel.endswith("/"):
                        os.makedirs(os.path.join(box.root, rel), exist_ok=True)
                    else:
                        before[rel] = box._write(rel, content)
                result = box.run(umask=0o077)
                self.assertEqual(result.returncode, 0, result.output + result.log)
                if panvk:
                    check_set_up(box, result)
                else:
                    got = os.listdir(os.path.join(box.root, drv)) if os.path.isdir(os.path.join(box.root, drv)) else []
                    listed = os.listdir(os.path.join(box.root, store)) if os.path.isdir(os.path.join(box.root, store)) else []
                    self.assertNotIn("PanVK", log(result))
                    self.assertFalse(os.path.exists(os.path.join(box.root, mark)) and mark not in has)
                    self.assertNotIn(self.PANVK_ZIP, listed)
                    self.assertNotIn(".hakux_package", got)
                    for rel, path in before.items():
                        self.assertEqual(util.slurp(path, text=True), has[rel], rel)
                if nano:
                    # The games folder is the folder step's, as before: the user's settings stay on a re-run.
                    self.assertEqual(util.slurp(os.path.join(box.root, prefs), text=True),
                                     "<map>mine</map>\n" if rerun else self.HAKUX_PREFS)
        # The last step failing (the mark's restorecon) undoes the rest: no folder of root's in hakuX's data
        # or Android/data, no zip in the list, no mark. The next setup run sets PanVK up.
        with self.subTest("failed, then the next run", nano=nano):
            box = box_for("failed", True, False)
            restorecon = util.slurp(os.path.join(box.root, "fake/restorecon"), text=True)
            box._write("fake/restorecon", restorecon + '[ "$1" = -RD ]\n', 0o755)
            result = box.run(umask=0o077)
            self.assertEqual(result.returncode, 0, result.output + result.log)
            self.assertIn("warning: PanVK was not set up in hakuX; the next setup run tries again.", log(result))
            self.assertIn(f"restorecon /{mark}", result.calls)
            self.assertFalse(os.path.exists(os.path.join(box.root, f"{app}/files")))
            self.assertFalse(os.path.exists(os.path.join(box.root, sd)))
            box._write("fake/restorecon", restorecon, 0o755)
            box.completed()
            result = box.run(umask=0o077)
            self.assertEqual(result.returncode, 0, result.output + result.log)
            check_set_up(box, result)

    def test_47_panvk_hook_in_first_boot_setup(self):
        """First boot: PanVK on a fresh or untouched hakuX with a Mali GPU; any choice of the user stays."""
        self.will_boot()
        self.hakux_panvk()
        self.assertOk(self.run_mod("47"))
        text = self.boot_script(1)
        etc = {n: util.slurp(f"{self.system}/etc/{n}")
               for n in ("hakux.tar.zst", "hakux-panvk.tar.gz", self.PANVK_ZIP, "malisx2-0.7.1.zip")}
        self.panvk_cases(text, True, etc)

    def test_47_panvk_steps_12(self):
        """The 1.2 base's lines alone, run as setup.sh: the same cases as the 1.4.4 hook."""
        self.hakux_12()
        self.assertOk(self.run_mod("47"))
        setup = self.setup_sh()
        start = setup.index("# thimsy: 47-hakux-folder.sh")
        lines = setup[start:setup.index("hakux_gpu_driver\n\n", start) + len("hakux_gpu_driver\n\n")]
        self.assertEqual(lines.count("[ -e /dev/mali0 ]"), 1)
        lines = lines.replace("[ -e /dev/mali0 ]", "[ -e /state/mali0 ]")
        etc = {n: util.slurp(f"{self.system}/etc/{n}")
               for n in ("hakux-panvk.tar.gz", self.PANVK_ZIP, "malisx2-0.7.1.zip")}
        # The 1.2 setup.sh goes on after them: a failed step does not end it.
        self.panvk_cases(f"#!/system/bin/sh\n{lines}echo \"Granting permissions to applications.\"\n", False, etc)

    def test_52_monitor_4k(self):
        """4K monitor modes and 4K60 as YCbCr 4:2:0, only with a SurfaceFlinger that has the NV12 output."""
        self.build(True)
        on = {"THIMSY_MONITOR_4K": "1"}   # build.sh: the driver has Y420 and the composer CT4K
        sf = f"{self.system}/bin/surfaceflinger"
        # A system compiled from an older patch: refused, and nothing is written.
        with open(sf, "wb") as f:
            f.write(b"\x7fELF\0persist.gammaos.display.audio\0")
        before = util.manifest(self.system)
        self.assertFails(self.run_mod("52", env=on), "has no 4:2:0 output (ro.gammaos.display.y420)")
        self.assertEqual(util.manifest(self.system), before)
        # The patch's SurfaceFlinger reads ro.gammaos.display.y420 (gammaYuv420Mode).
        with open(sf, "wb") as f:
            f.write(b"\x7fELF\0ro.gammaos.display.y420\0persist.gammaos.y420.present\0")
        with open(f"{self.system}/build.prop", "a") as f:
            f.write("ro.gammaos.display.uhd=false\n")   # set before: replaced, not doubled
        # A build whose driver or composer has no 4K60 4:2:0: nothing changes.
        before = util.manifest(self.system)
        for env in ({}, {"THIMSY_MONITOR_4K": "0"}):
            self.assertIn("has no 4K60 4:2:0 (THIMSY_MONITOR_4K", self.assertOk(self.run_mod("52", env=env)).stdout)
            self.assertEqual(util.manifest(self.system), before)
        self.assertOk(self.run_mod("52", env=on))
        prop = util.slurp(f"{self.system}/build.prop", text=True)
        self.assertTrue(prop.endswith("\nro.gammaos.display.uhd=true\nro.gammaos.display.y420=true\n"), prop)
        self.assertEqual(re.findall(r"(?m)^ro\.gammaos\.display\.(?:uhd|y420)=.*$", prop),
                         ["ro.gammaos.display.uhd=true", "ro.gammaos.display.y420=true"])
        self.assertIn("ro.product.system.model=RG Cube\n", prop)
        # A second run changes nothing.
        first = util.manifest(self.system)
        self.assertOk(self.run_mod("52", env=on))
        self.assertEqual(util.manifest(self.system), first)
        # The 1.2 base has neither the framework's 4K modes nor the 4:2:0 output.
        self.build(False)
        before = util.manifest(self.system)
        self.assertIn("only with the 1.4.4 base; skipping", self.assertOk(self.run_mod("52", env=on)).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_55_hotkeys(self):
        self.build(True)
        self.assertOk(self.run_mod("55"))
        dest = f"{self.system}/etc/gammaos/hotkeys"
        want = sorted(n for n in os.listdir(f"{util.MODS}/hotkeys") if n.endswith(".json"))
        self.assertEqual(sorted(os.listdir(dest)), want)
        for name in want:
            self.assertEqual(util.slurp(f"{dest}/{name}"), util.slurp(f"{util.MODS}/hotkeys/{name}"))
        self.assertEqual(util.slurp(f"{self.system}/etc/gammaos/device_keys.json"),
                         util.slurp(f"{util.MODS}/device-keys.json"))
        self.build(False)
        before = util.manifest(self.system)
        self.assertIn("skipping", self.assertOk(self.run_mod("55")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_58_bootanimation(self):
        new = util.slurp(f"{util.MODS}/bootanimation/bootanimation.zip")
        for nano, media in ((True, "product/media"), (False, "media")):
            self.build(nano)
            self.assertOk(self.run_mod("58"))
            self.assertEqual(util.slurp(f"{self.system}/{media}/bootanimation.zip"), new)
            # The dark one is a link to it, and stays one.
            self.assertEqual(os.readlink(f"{self.system}/{media}/bootanimation-dark.zip"), "bootanimation.zip")
        self.build(True)
        util.rmtree(f"{self.system}/product/media")
        self.assertFails(self.run_mod("58"), "no bootanimation.zip in the 1.4.4 system")
        self.build(False)
        util.rmtree(f"{self.system}/media")
        before = util.manifest(self.system)
        self.assertIn("skipping", self.assertOk(self.run_mod("58")).stdout)
        self.assertEqual(util.manifest(self.system), before)

    def test_write_through_refuses_links(self):
        """L10: a link in the image would make write_through write the build machine's own file."""
        self.build(True)
        prop = util.slurp(f"{self.system}/build.prop")
        outside = self.write("outside.prop", prop)
        os.remove(f"{self.system}/build.prop")
        os.symlink(outside, f"{self.system}/build.prop")
        self.assertFails(self.run_mod("05"), "build.prop is a symbolic link")
        self.assertEqual(util.slurp(outside), prop)

    # --- 16: Brave's first launch

    def with_brave(self, nano):
        """A tree as 15-update-apps.sh leaves it: Brave listed (1.4.4) or installed by setup.sh (1.2)."""
        self.build(nano)
        self.add_brave(nano)

    def add_brave(self, nano):
        if nano:
            self.list_app("Brave|com.brave.browser|/system/etc/Brave_1.99.55_arm64.apk|minmem:1300000|")
        else:
            path = f"{self.system}/bin/setup.sh"
            text = util.slurp(path, text=True).replace(
                'echo "Installing Aurora Store."',
                'echo "Installing Brave."\npm install /system/etc/Brave_1.99.55_arm64.apk\n\n'
                'echo "Installing Aurora Store."', 1)
            with open(path, "w") as f:
                f.write(text)

    def test_16_brave_first_run_nano(self):
        self.with_brave(True)
        self.assertOk(self.run_mod("16"))
        self.assertIn("|com.brave.browser|/system/etc/Brave_1.99.55_arm64.apk|minmem:1300000|post_brave",
                      util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))
        setup = self.setup_sh()
        self.assertIn(util.slurp(f"{util.MODS}/brave-first-run.hook", text=True), setup)
        # The functions come before the configuration step, where apps.list's hooks are looked up.
        self.assertLess(setup.index("post_brave() {"), setup.index('step "Starting configuration'))
        before = util.manifest(self.system)
        self.assertOk(self.run_mod("16"))
        self.assertEqual(util.manifest(self.system), before)
        self.assertEqual(setup.count("post_brave() {"), 1)

    def test_16_brave_first_run_12(self):
        self.with_brave(False)
        self.assertOk(self.run_mod("16"))
        setup = self.setup_sh()
        self.assertEqual(setup.count("brave_first_run() {"), 1)
        # After Brave's install, before permissions are granted.
        self.assertLess(setup.index("pm install /system/etc/Brave_1.99.55_arm64.apk"),
                        setup.index("brave_first_run() {"))
        self.assertLess(setup.index("\nbrave_first_run\n"), setup.index('echo "Granting permissions to applications."'))
        before = util.manifest(self.system)
        self.assertOk(self.run_mod("16"))
        self.assertEqual(util.manifest(self.system), before)

    def test_16_needs_brave(self):
        for nano in (True, False):
            self.build(nano)
            before = util.manifest(self.system)
            self.assertFails(self.run_mod("16"), "run 15-update-apps.sh first")
            self.assertEqual(util.manifest(self.system), before)

    # --- 49: Joey64's first launch

    JOEY64_APP = "Joey64 N64 emulator|com.joeysretro.joey64|/system/etc/Joey64-0.2.14.apk||"

    def test_49_joey64_first_run_nano(self):
        self.build(True)
        self.list_app(self.JOEY64_APP)
        self.assertOk(self.run_mod("49"))
        self.assertIn(self.JOEY64_APP + "post_joey64", util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True))
        setup = self.setup_sh()
        self.assertIn(util.slurp(f"{util.MODS}/joey64-first-run.hook", text=True), setup)
        self.assertLess(setup.index("post_joey64() {"), setup.index('step "Starting configuration'))
        before = util.manifest(self.system)
        self.assertOk(self.run_mod("49"))
        self.assertEqual(util.manifest(self.system), before)
        self.assertEqual(setup.count("post_joey64() {"), 1)

    def test_49_joey64_needs_the_app_and_the_nano_base(self):
        self.build(True)
        before = util.manifest(self.system)
        self.assertFails(self.run_mod("49"), "run 40-added-apps.sh first")
        self.assertEqual(util.manifest(self.system), before)
        self.build(False)
        before = util.manifest(self.system)
        self.assertOk(self.run_mod("49"))
        self.assertEqual(util.manifest(self.system), before)

    # --- all of them, as build.sh runs them

    ON = {"THIMSY_MONITOR_4K": "1"}   # build.sh sets it for the driver it ships

    def build_for_all(self, nano):
        """The base as the mods that need downloads leave it: every app of added-apps.txt installed by setup,
        under its real file name, with the driver zips; Brave; the ROM pack; a current SurfaceFlinger."""
        self.build(nano)
        self.add_brave(nano)
        etc = f"{self.system}/etc"
        apps = systree.added_apps()
        for app in apps:
            if app["file"].startswith("malisx2-"):
                systree.malisx2_zip(f"{etc}/{app['file']}")
            elif app["file"].startswith("Mesa-PanVK-"):
                self.panvk_zip(app["file"])
            else:
                systree.write(f"{etc}/{app['file']}", app["file"])
        apks = [app for app in apps if app["kind"] == "apk"]
        if nano:
            # systree lists some of them under older names.
            packages = {app["package"] for app in apks}
            lines = util.slurp(f"{etc}/gammaos/apps.list", text=True).splitlines(True)
            with open(f"{etc}/gammaos/apps.list", "w") as f:
                f.writelines(a for a in lines if a.startswith("#") or a.split("|")[1] not in packages)
            for app in apks:
                self.list_app(f"{app['name']}|{app['package']}|/system/etc/{app['file']}||")
            self.rom_pack()
            systree.write(f"{self.system}/bin/surfaceflinger", b"\x7fELF\0ro.gammaos.display.y420\0", 0o755)
        else:
            # Without ScummVM: 46 downloads its game for this base (test_cache_mods.py).
            setup = self.setup_sh()
            start = setup.index('echo "Installing added apps."\n')
            end = setup.index('echo "Granting read/write permissions to RetroArch."\n')
            installs = "".join(f'echo "Installing {app["name"]}."\npm install /system/etc/{app["file"]}\n\n'
                               for app in apks if app["package"] != "org.scummvm.scummvm")
            systree.write(f"{self.system}/bin/setup.sh", setup[:start] + installs + setup[end:], 0o755)

    def offline_mods(self):
        """The mods in build.sh's order (its glob), without those that need downloads."""
        mods = sorted(n for n in os.listdir(util.MODS) if n.endswith(".sh"))
        self.assertLessEqual(DOWNLOADS, set(mods))
        return [m for m in mods if m not in DOWNLOADS]

    def hooks(self):
        """{package: post-install hook} of apps.list."""
        lines = util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True).splitlines()
        return {a.split("|")[1]: a.split("|")[4] for a in lines if not a.startswith("#")}

    def test_all_in_build_order(self):
        """Every mod on the tree the ones before it left, as in a build, then every mod again on the finished
        tree: nothing changes. None skips an app added-apps.txt has (its pattern no longer fitting the file's
        name would leave the app without its setup, and the build would not say so)."""
        for nano in (True, False):
            with self.subTest(base="1.4.4" if nano else "1.2"):
                self.build_for_all(nano)
                before = util.manifest(self.system)
                for mod in self.offline_mods():
                    self.assertOk(self.run_mod(mod, env=self.ON))
                first = util.manifest(self.system)
                setup = self.setup_sh()
                self.assertOk(util.run(["bash", "-n", f"{self.system}/bin/setup.sh"]))
                # One shell runs all of them: a second function of the same name would replace the first.
                functions = re.findall(r"(?m)^(\w+) *\(\)", setup)
                self.assertEqual(sorted(functions), sorted(set(functions)))
                if nano:
                    self.assertEqual({p: h for p, h in self.hooks().items() if h}, {
                        "com.retroarch.aarch64": "post_retroarch", "org.ppsspp.ppsspp": "settings_ppsspp",
                        "com.flycast.emulator": "settings_flycast",
                        "com.brave.browser": "post_brave", "org.dolphinemu.dolphinemu": "post_dolphin_replace",
                        "com.armsx2": "post_armsx2", "org.azahar_emu.azahar": "post_azahar",
                        "com.joeysretro.joey64": "post_joey64", "com.rfandango.haku_x": "post_hakux",
                        "org.scummvm.scummvm": "post_scummvm"})
                    self.assertLessEqual({"post_dolphin", "hakux_gpu_driver"}, set(functions))
                else:
                    for call in ("brave_first_run", "dolphin_replace", "dolphin_malisx2", "hakux_gpu_driver"):
                        self.assertEqual(len(re.findall(rf"(?m)^{call}$", setup)), 1, call)
                    self.assertIn("/data/data/com.armsx2/shared_prefs/ARMSX2.xml", setup)
                keys = [a.split("=")[0] for a in util.slurp(f"{self.system}/build.prop", text=True).splitlines()
                        if "=" in a]
                self.assertEqual(sorted(keys), sorted(set(keys)))
                # A file or folder new in the image has no SELinux label but the one the mod gives it.
                labelled = {c.split()[-1] for c in self.shim_calls("setfattr")}
                self.assertEqual([p for p in sorted(set(first) - set(before))
                                  if f"{self.system}/{p}" not in labelled], [])
                for mod in self.offline_mods():
                    proc = self.run_mod(mod, env=self.ON)
                    if mod == "05-version.sh":   # its version line is not GammaOS's any more
                        self.assertFails(proc, "build.prop has no GammaOS Next ro.lineage.version")
                    else:
                        self.assertOk(proc)
                    second = util.manifest(self.system)
                    self.assertEqual(second, first, f"{mod}:\n{util.manifest_diff(first, second)}")
        self.assertEqual(self.shim_calls("curl"), [])

    def test_first_boot_with_every_hook(self):
        """The first boot of the image all the mods make: every app installed (a hook that reads its standard
        input would take the rest of apps.list away), each one set up, and no hook broken by another. Then
        setup runs again, as at a switch between Nano and Android: what the user changed since stays."""
        self.will_boot()
        self.build_for_all(True)
        gammaos = {p for p, h in self.hooks().items() if h}   # RetroArch, PPSSPP, Flycast: GammaOS's apps
        for mod in self.offline_mods():
            self.assertOk(self.run_mod(mod, env=self.ON))
        box = setup_sandbox.Sandbox(self.path("box"), self.boot_script(3))   # Dolphin, Azahar, hakuX
        lines = [a for a in util.slurp(f"{self.system}/etc/gammaos/apps.list", text=True).splitlines()
                 if not a.startswith("#") and a.split("|")[1] not in gammaos]
        box.apps(lines)
        for name in os.listdir(f"{self.system}/etc"):
            if name.endswith((".tar.gz", ".tar.zst", ".zip")) and not name.startswith(("ppsspp.", "roms.")):
                box.etc(name, util.slurp(f"{self.system}/etc/{name}"))
        box._write("state/mali0", "")
        box.bridge()
        usb = "svc usb setScreenUnlockedFunctions mtp"

        def boot():
            calls = os.path.join(box.root, "state/calls")
            if os.path.exists(calls):
                os.remove(calls)
            result = box.run(umask=0o077)
            self.assertEqual(result.returncode, 0, result.output + result.log)
            self.assertIn("All settings have been applied successfully.", result.log)
            self.assertNotRegex(result.output + result.log, "not found|syntax error|unknown post-install hook")
            self.assertEqual([a for a in result.log.splitlines() if "warning:" in a and "roms.tar.zst" not in a], [])
            return result

        result = boot()
        apks = [a.split("|")[2] for a in lines]
        dolphin = next(a for a in apks if "/dolphin-" in a)
        # Dolphin's replace step installs the image's build once more (the fake pm's copy is no such file).
        want = [a for apk in apks for a in ([apk, apk] if apk == dolphin else [apk])]
        self.assertEqual(result.installs(), want)
        self.assertIn(usb, result.calls)
        gfx, ini = f"{self.DOLPHIN_CONFIG}/GFX.ini", f"{self.DOLPHIN_CONFIG}/Dolphin.ini"
        joey64, hakux = "data/data/com.joeysretro.joey64/files", "data/data/com.rfandango.haku_x"
        made = [gfx, ini, "data/data/com.brave.browser/shared_prefs/com.brave.browser_preferences.xml",
                "data/data/com.armsx2/shared_prefs/ARMSX2.xml", f"{self.AZAHAR}/files/gpu_driver/libvulkan_malisx2.so",
                "data/data/org.scummvm.scummvm/files/scummvm.ini", f"{hakux}/shared_prefs/x1box_prefs.xml",
                f"{hakux}/files/gpu_driver/libvulkan_panfrost.so", f"{joey64}/controls/all.json",
                f"{joey64}/datastore/launcher_settings.preferences_pb"]
        self.assertEqual([rel for rel in made if not os.path.isfile(os.path.join(box.root, rel))], [])
        # The user's own: in Dolphin the system driver (an empty key) and OpenGL.
        mine = {rel: "mine\n" for rel in made}
        mine.update({gfx: "[Settings]\nDriverLibName = \n", ini: "[Core]\nGFXBackend = OGL\n"})
        for rel, data in mine.items():
            box._write(rel, data)
        result = boot()
        self.assertEqual({rel: util.slurp(os.path.join(box.root, rel), text=True) for rel in mine}, mine)
        self.assertNotIn(usb, result.calls)
        self.assertEqual(result.installs(), [dolphin])
