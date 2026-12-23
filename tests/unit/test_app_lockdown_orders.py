"""An order to the system is a file that only system and root can write (OWNER_DECISIONS_45 lockdown58-4).

NanoOrder.cpp and the setup's gate (frameworks/base/cmds/gammaos-nano/order) are built with g++ from the
patch and run against their own AOSP tests, with real files; the Java side (NanoOrderCodec) runs on the
same lines. That every giver writes an order and every receiver takes one is read from the patch
and from an AOSP tree.
"""
import os
import re
import subprocess
import unittest
from xml.etree import ElementTree

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
ORDER = NANO + "/order"
JAVA = "frameworks/base/core/java/com/android/internal/gammaos"
OTA = "frameworks/base/cmds/gammaos-ota"
UPDATER = "packages/apps/Updater/app/src/main/java/org/lineageos/updater"
SERVER = "frameworks/base/services/java/com/android/server/SystemServer.java"
FIX = os.path.join(util.TESTS, "fixtures", "nano_order")


class OrdersInCpp(util.TestCase):
    def test_their_own_cases_pass(self):
        patch = guard.patch_text()
        for rel in ("NanoOrder.h", "NanoOrder.cpp", "NanoSetupGate.h", "test/nano_orders.txt"):
            guard.extract(patch, f"{ORDER}/{rel}", self.tmp)
        os.environ["NANO_ORDER_FIXTURES"] = self.path("nano_orders.txt")
        self.addCleanup(os.environ.pop, "NANO_ORDER_FIXTURES")
        for name in ("NanoOrder_test.cpp", "NanoSetupGate_test.cpp"):
            text = guard.extract(patch, f"{ORDER}/test/{name}", self.tmp)
            out = guard.run_gtest(self, [self.path("NanoOrder.cpp"), self.path(name)], [self.tmp], name[:-4])
            cases = re.findall(r"^TEST(?:_F)?\((\w+), (\w+)\)", text, re.M)
            self.assertGreaterEqual(len(cases), 3)
            for suite, case in cases:
                self.assertIn(f"[       OK ] {suite}.{case}\n", out)


class OrdersInJava(util.TestCase):
    def test_java_agrees_on_every_line(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac")
        patch = guard.patch_text()
        guard.extract(patch, f"{JAVA}/NanoOrderCodec.java", self.tmp)
        guard.extract(patch, f"{ORDER}/test/nano_orders.txt", self.tmp)
        built = subprocess.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", self.path("classes"),
                                os.path.join(FIX, "NanoOrderCheck.java"), self.path("NanoOrderCodec.java")],
                               capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([java, "-cp", self.path("classes"), "NanoOrderCheck", self.path("nano_orders.txt")],
                             capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("all passed", ran.stdout)


class Wiring(unittest.TestCase):
    def post(self, rel):
        """A file as the patch leaves it: from the patch when it creates it, else from an AOSP tree."""
        text = arrangement.new_file(guard.patch_text(), rel)
        if text is None:
            path = os.path.join(util.AOSP, rel)
            if not os.path.isfile(path):
                pad.missing_prerequisite(self, f"the shipped {rel}")
            text = util.slurp(path, text=True)
        return text

    def test_nano_writes_an_order_for_each_property(self):
        code = self.post(f"{NANO}/NanoMenuPS3Menu.cpp")
        for prop in ("app_uninstall", "app_action"):
            values = re.findall(r'property_set\("sys\.gammaos\.nano\.%s",\s*([^;]*)\);' % prop, code)
            self.assertEqual(values, ["sent.c_str()"], prop)
        for op in ('it.b ? "revoke" : "grant"', '"clearcache"', '"cleardata"'):
            self.assertIn(f"orderAppAction(mPs3AppInfoPkg, {op}, ", code)

    def test_system_server_acts_only_on_the_order(self):
        code = self.post(SERVER)
        for name, verb in (("doNanoUninstall", "UNINSTALL"), ("doNanoAppAction", "APP_ACTION")):
            body = code[code.index(f"private void {name}(String value)"):]
            self.assertRegex(body[:700], r"NanoOrder\.take\(\s*value, com\.android\.internal\.gammaos\."
                             r"NanoOrderCodec\.%s\);\s*if \(order == null" % verb)
            self.assertEqual(len(re.findall(r"\bvalue\b", body[:body.index("finally")])), 2, name)

    def test_the_flasher_takes_its_order_first_and_nothing_from_properties(self):
        code = self.post(f"{OTA}/main.cpp")
        main = code[code.index("int main("):]
        self.assertLess(main.index("nanoorder::take("), main.index("stageToTmpfs("))
        self.assertLess(main.index("return 1;"), main.index("stageToTmpfs("))
        self.assertEqual(main.count("sys.gammaos.ota.package"), 3)   # the comment, the token, its removal
        for name in ("main.cpp", "OtaMenu.cpp", "OtaFlasher.cpp"):
            self.assertNotIn("ota.autoinstall", self.post(f"{OTA}/{name}"), name)
        self.assertNotIn('GetProperty("sys.gammaos.ota.package"', self.post(f"{OTA}/OtaMenu.cpp"))

    def test_every_giver_of_an_update_writes_an_order(self):
        nano = self.post(f"{NANO}/NanoMenuOta.cpp")
        self.assertRegex(nano, r'property_set\("sys\.gammaos\.ota\.package", sent\.c_str\(\)\);')
        for rel, calls in (("UpdatesActivity.java", 1), ("controller/GammaOtaInstaller.java", 2)):
            text = self.post(f"{UPDATER}/{rel}")
            self.assertEqual(len(re.findall(r"PROP_GAMMAOS_OTA_PACKAGE,\s*[\w.]*NanoOrder\.send\(\s*[\w.]*"
                                            r"NanoOrderCodec\.OTA_INSTALL,", text)), calls, rel)
            self.assertNotIn("AUTOINSTALL", text)

    def test_the_order_for_an_update_is_not_kept_waiting(self):
        # It is good for a minute: sync(), which can take longer on a slow card, comes before it.
        nano = self.post(f"{NANO}/NanoMenuOta.cpp")
        body = nano[nano.index("void NanoMenu::otaStartFlash(const char* pkg) {"):]
        body = body[:body.index("\n}\n")]
        self.assertEqual(body.count("    sync();\n"), 1)
        self.assertLess(body.index("    sync();\n"), body.index("nanoorder::send(order)"))
        self.assertLess(body.index("nanoorder::send(order)"), body.index('"sys.gammaos.ota.prestage", "1"'))

    def test_nano_says_so_when_an_update_does_not_start(self):
        nano = self.post(f"{NANO}/NanoMenuOta.cpp")
        body = nano[nano.index("if (mOtaStage == OTA_PREPARING)"):]
        self.assertIn('!strncmp(ended, "failed:", 7)', body[:body.index("sys.gammaos.ota.stageprog")])

    def test_both_that_start_another_setup_leave_its_order_first(self):
        nano = self.post(f"{NANO}/NanoMenuSetupWizard.cpp")
        self.assertLess(nano.index("nanoorder::sendKept(nanoorder::kSetupRerun, kept)"),
                        nano.index('property_set("persist.gammaos.setupwizard_run", "1")'))
        wizard = self.post("packages/apps/SetupWizard/src/org/lineageos/setupwizard/LineageSettingsActivity.java")
        self.assertLess(wizard.index("NanoOrder.keepSetupRerun();"), wizard.index('set(PROP_RUN, "1")'))

    def test_no_app_can_open_a_page_of_the_setup(self):
        # LineageSettingsActivity gives the order as it opens; the others pass their caller's next page on.
        android = "{http://schemas.android.com/apk/res/android}"
        app = ElementTree.fromstring(self.post("packages/apps/SetupWizard/AndroidManifest.xml")).find("application")
        pages = {a.get(android + "name"): a.get(android + "exported") for a in app.findall("activity")}
        self.assertEqual(pages.pop(".SetupWizardActivity"), "true")   # the home of a first boot
        self.assertIn(".LineageSettingsActivity", pages)
        self.assertGreater(len(pages), 12)
        self.assertEqual({name for name, exported in pages.items() if exported != "false"}, set())
        # Each other component is one that Android has to reach.
        self.assertEqual([r.get(android + "name") for r in app.findall("receiver")], [".PartnerReceiver"])
        self.assertEqual(app.findall("service") + app.findall("provider") + app.findall("activity-alias"), [])

    def test_init_runs_the_setup_through_the_gate(self):
        rc = self.post("system/core/rootdir/init.rc")
        self.assertIn("service gammaossetupwizard /system/bin/nano-setup /system/bin/setup.sh\n", rc)
        code = self.post(f"{ORDER}/nano_setup.cpp")
        # Refused, it still answers whoever waits for the setup's end.
        refused = code[code.index("run == nanosetup::Run::kNo"):code.index("posix_spawn")]
        self.assertIn("ended(1);", refused)
        self.assertLess(code.index("waitpid("), code.index("removeKept("))
        self.assertIn('"nano-setup",', self.post(f"{NANO}/Android.bp"))

    def test_init_makes_the_folders_for_system_alone(self):
        rc = self.post(f"{NANO}/gammaos-nano.rc")
        early = rc[rc.index("on early-init"):]
        self.assertIn("    mkdir /dev/nano_orders 0700 system system\n", early[:early.index("\non ")])
        self.assertIn("    mkdir /data/system/nano_orders 0700 system system\n", rc)

    def test_nothing_of_ours_erases_the_device(self):
        for rel in (f"{NANO}/NanoMenuSettingsTree.cpp", f"{NANO}/NanoMenuPS3Menu.cpp", SERVER):
            self.assertNotIn("nano.factory_reset", self.post(rel), rel)
        menu = self.post(f"{NANO}/NanoMenuPS3Menu.cpp")
        confirm = menu[menu.index("void NanoMenu::openFactoryResetConfirm()"):]
        confirm = confirm[:confirm.index("\n}\n")]
        self.assertLess(confirm.index('push_back("Cancel")'), confirm.index('push_back("Factory Reset")'))
        self.assertIn("mPs3DlgSel = 0;", confirm)
        self.assertRegex(menu, r"case kDlgFactoryReset: \{[^\n]*\n\s+if \(sel == 1\) launchAndroidSettings\(true\);")
        self.assertIn('kReset[] = "com.android.settings.action.FACTORY_RESET"', menu)
        header = self.post(f"{NANO}/NanoMenu.h")
        keys = re.findall(r"static constexpr int kDlg\w+ = (\d+);", header)
        self.assertEqual(len(keys), len(set(keys)))
        self.assertNotRegex(menu, r"case 81:")

    def test_scripted_buttons_ask_the_switch(self):
        code = self.post(f"{NANO}/NanoMenuInput.cpp")
        hook = code[code.index('property_get("sys.gammaos.nano.nav", navbuf'):]
        self.assertLess(hook.index("nanoorder::navAllowed(navbuf, ordersMode)"), hook.index("handleLeft()"))
        self.assertIn("if      (!navOk) ", hook)
        self.assertIn('"persist.thimsy.app_orders", ordersMode', hook)
        # The one that is not a test: the power key's menu.
        self.assertIn('else if (!strcmp(navbuf, "powermenu"))', hook)


class PrivateFiles(unittest.TestCase):
    """The folder's policy label, for a device that enforces; elsewhere the modes hold."""

    def setUp(self):
        if not all(os.path.isdir(os.path.join(util.AOSP, d)) for d in guard.POLICY_DIRS):
            pad.missing_prerequisite(self, "the label's check needs the sepolicy sources")

    def test_only_our_own_programs_may_open_them(self):
        givers = set()
        for folder in guard.POLICY_DIRS:
            root = os.path.join(util.AOSP, folder)
            for name in sorted(os.listdir(root)):
                if name.endswith(".te"):
                    text = util.slurp(os.path.join(root, name), text=True)
                    givers.update(re.findall(r"^allow (\S+) thimsy_private_file:", text, re.M))
        self.assertEqual(givers, {"bootanim", "system_server", "system_app", "updater_app", "gammaosota",
                                  "gammaossetupwizard", "gammaos_sharefs"})
        contexts = util.slurp(os.path.join(util.AOSP, guard.POLICY, "file_contexts"), text=True)
        for path in ("/dev/nano_orders", "/data/system/nano_orders", "/data/system/thimsy_secrets"):
            self.assertRegex(contexts, r"(?m)^%s\(/\.\*\)\?\s+u:object_r:thimsy_private_file:s0$" % re.escape(path))
        self.assertRegex(contexts, r"(?m)^/system/bin/nano-setup\s+u:object_r:gammaossetupwizard_exec:s0$")


if __name__ == "__main__":
    unittest.main()
