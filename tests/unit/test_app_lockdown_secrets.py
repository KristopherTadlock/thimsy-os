"""The stored passwords are files that only system and root can open (OWNER_DECISIONS_45 lockdown58-5).

NanoSecrets.cpp (frameworks/base/cmds/gammaos-sharefs) is built with g++ from the patch and runs its own
AOSP test on real files; its Java twin (ThimsySecrets) runs the same cases with javac. That every user of
a password goes through them, and that the folder is made first, is read from the patch and an AOSP tree.
"""
import os
import re
import subprocess
import unittest

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

SHAREFS = "frameworks/base/cmds/gammaos-sharefs"
NANO = "frameworks/base/cmds/gammaos-nano"
JAVA = "frameworks/base/core/java/com/android/internal/gammaos"
PASSWORDS = r"persist\.gammaos\.(?:share\.[^\s\"]*\.pass|scraper\.(?:sspass|tgdbkey|ssdevpw))\b"


def cpp_names(text):
    body = text[text.index("kNames = {"):]
    return re.findall(r'"([^"]+)"', body[:body.index("};")])


class Stores(util.TestCase):
    def test_the_native_stores_own_cases_pass(self):
        patch = guard.patch_text()
        for rel in ("NanoSecrets.h", "NanoSecrets.cpp"):
            guard.extract(patch, f"{SHAREFS}/{rel}", self.tmp)
        text = guard.extract(patch, f"{SHAREFS}/test/nano_secrets_test.cpp", self.tmp)
        out = guard.run_gtest(self, [self.path("NanoSecrets.cpp"), self.path("nano_secrets_test.cpp")],
                              [self.tmp], "secrets")
        cases = re.findall(r"^TEST_F\((\w+), (\w+)\)", text, re.M)
        self.assertGreater(len(cases), 12)
        for suite, case in cases:
            self.assertIn(f"[       OK ] {suite}.{case}\n", out)

    def test_java_does_the_same(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac")
        patch = guard.patch_text()
        guard.extract(patch, f"{JAVA}/ThimsySecrets.java", self.tmp)
        built = subprocess.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", self.path("classes"),
                                os.path.join(util.TESTS, "fixtures/thimsy_secrets/SecretsCheck.java"),
                                self.path("ThimsySecrets.java")], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        os.mkdir(self.path("run"))
        ran = subprocess.run([java, "-cp", self.path("classes"), "com.android.internal.gammaos.SecretsCheck",
                              self.path("run")], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("all passed", ran.stdout)
        self.assertEqual(re.findall(r"^name (\S+)$", ran.stdout, re.M),
                         cpp_names(arrangement.new_file(patch, f"{SHAREFS}/NanoSecrets.cpp")))


class Users(unittest.TestCase):
    """Read from the changed files as the patch leaves them."""

    def text(self, rel):
        text = arrangement.new_file(guard.patch_text(), rel)
        if text is None:
            path = os.path.join(util.AOSP, rel)
            if not os.path.isfile(path):
                pad.missing_prerequisite(self, f"the shipped {rel}")
            text = util.slurp(path, text=True)
        return text

    def test_no_password_goes_to_a_property(self):
        native = self.text(f"{SHAREFS}/share_config.cpp")
        self.assertNotIn('"pass"', native)
        self.assertEqual(native.count("encryptSecret("), 1)   # its definition: only the tests call it
        java = self.text(f"{JAVA}/GammaShareConfig.java")
        self.assertNotIn('"pass"', java)
        self.assertEqual(java.count("encryptSecret("), 1)
        for rel in ("NanoScrapeQueue.cpp", "NanoMenuPS3Menu.cpp"):
            lines = [l for l in self.text(f"{NANO}/{rel}").splitlines() if re.search(PASSWORDS, l)]
            self.assertTrue(lines, rel)
            for line in lines:
                self.assertRegex(line, r"readSecret\(|SettingSource::kSecret", rel)

    def test_a_share_is_saved_only_with_its_password(self):
        native = self.text(f"{SHAREFS}/share_config.cpp")
        save = native[native.index("bool saveShare("):]
        self.assertLess(save.index("if (!writeSecret("), save.index("setShareProp("))
        java = self.text(f"{JAVA}/GammaShareConfig.java")
        save = java[java.index("public static void save(Share s)"):]
        self.assertLess(save.index("if (!SECRETS.write("), save.index("setProp("))
        for text, start, call in ((native, "void deleteShare(", 'writeSecret(passwordName(slot), "")'),
                                  (java, "public static void delete(", 'SECRETS.write(passwordName(slot), "")')):
            delete = text[text.index(start):]
            self.assertIn(call, delete[:900])

    def test_nanos_home_moves_an_earlier_builds_once_and_off_its_main_thread(self):
        code = self.text(f"{NANO}/NanoMenu.cpp")
        self.assertEqual(code.count("moveSecrets()"), 1)
        self.assertIn("std::thread([]() { gammaos::sharefs::moveSecrets(); }).detach();", code)

    def test_init_makes_the_folder_for_system_alone_before_a_share_starts(self):
        rc = self.text(f"{NANO}/gammaos-nano.rc")
        block = rc[rc.index("on post-fs-data\n    # The one order"):]
        self.assertIn("    mkdir /data/system/thimsy_secrets 0700 system system\n", block[:block.index("\n\n") + 1])
        shares = self.text(f"{SHAREFS}/gammaos-sharefs.rc")
        # Never started by its class: only by its share's switch, a property trigger.
        self.assertEqual(shares.count("\nservice gammaos-sharefs-") - shares.count("\nservice gammaos-sharefs-clean"), 4)
        self.assertGreaterEqual(shares.count("    disabled\n"), 4)
        for start in re.finditer(r"^    start gammaos-sharefs-[1-4]$", shares, re.M):
            trigger = shares[:start.start()].rstrip("\n").rsplit("\n", 1)[-1]
            self.assertRegex(trigger, r"^on property:persist\.gammaos\.share\.[1-4]\.enabled=1$")


if __name__ == "__main__":
    unittest.main()
