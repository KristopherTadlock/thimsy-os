"""Who gets the card's groups (owner decision rr1-16, "Only installed shipped apps"): ProcessList gives
sdcard_rw and external_storage, which open a card's own mount (sdcard_speed_findings.md), only to an
emulator Thimsy ships and setup installs, and only when the installed app is signed like the APK
Thimsy ships for it. A package name alone is not enough, and DraStic, which Thimsy no longer ships,
gets nothing.

Runs NanoCardGroupsCheck against NanoCardGroups as patches/thimsy/0001-thimsy.patch creates them, checks
that the list names only emulators the build ships, and reads the wiring from the patch's sections.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
GAMMAOS = "frameworks/base/services/core/java/com/android/server/gammaos"
REL_GROUPS = f"{GAMMAOS}/NanoCardGroups.java"
REL_BRIDGE = f"{GAMMAOS}/NanoPermGrantBridge.java"
REL_CHECK = "frameworks/base/cmds/gammaos-nano/test/java/NanoCardGroupsCheck.java"
REL_PROCLIST = "frameworks/base/services/core/java/com/android/server/am/ProcessList.java"
REL_DENYLIST = ("packages/providers/MediaProvider/src/com/android/providers/media/util/"
                "ThimsyStorageDenylist.java")
REL_TEST_README = "frameworks/base/cmds/gammaos-nano/test/README.md"
M = os.path.join(util.ROOT, "mods")


def string_list(text, start):
    """The quoted strings from START up to the next ';' (a Java list or array of strings)."""
    at = text.index(start)
    return re.findall(r'"([^"]+)"', text[at:text.index(";", at)])


class CardGroups(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
        cls.sections = monaudio.sections(cls.patch)

    def new(self, rel):
        text = arrangement.new_file(self.patch, rel)
        self.assertIsNotNone(text, f"the patch doesn't create {rel}")
        return text

    def added(self, rel):
        return monaudio.added(self.sections[rel])

    def test_check_passes(self):
        tools = monaudio.java_tools()
        if not tools:
            self.skipTest("javac isn't on PATH or in the AOSP tree's prebuilts")
        javac, java = tools
        work = tempfile.mkdtemp(prefix="thimsy-cardgroups-")
        try:
            sources = []
            for rel in (REL_GROUPS, REL_CHECK):
                sources.append(os.path.join(work, os.path.basename(rel)))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(self.new(rel))
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", classes] + sources,
                                   timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.server.gammaos.NanoCardGroupsCheck"]))
            self.assertIn("NanoCardGroupsCheck: all passed", proc.stdout)
            self.assertNotIn("FAIL", proc.stdout)
        finally:
            util.rmtree(work)

    def shipped_packages(self):
        """The packages the build installs: the base's apps.list as the patch leaves it, and
        added-apps.txt's apps."""
        apps_list = arrangement.section_post(self.patch, "gammaos/apps.list")
        self.assertIsNotNone(apps_list)
        out = set()
        for line in apps_list.splitlines():
            fields = line.split("|")
            if not line.startswith("#") and len(fields) >= 3:
                out.add(fields[1])
        for line in util.slurp(f"{M}/added-apps.txt", text=True).splitlines():
            m = re.match(r"apk  \S+  .*\bpackage=(\S+)", line)
            if m:
                out.add(m.group(1))
        return out

    def test_only_emulators_the_build_ships(self):
        groups = string_list(self.new(REL_GROUPS), "CARD_EMULATORS = List.of(")
        self.assertEqual(len(groups), len(set(groups)))
        shipped = self.shipped_packages()
        self.assertIn("org.dolphinemu.dolphinemu", shipped)
        self.assertIn("com.retroarch.aarch64", shipped)
        self.assertNotIn("com.dsemu.drastic", shipped, "build 43 removed DraStic from apps.list")
        self.assertEqual(sorted(set(groups) - shipped), [], "a card emulator the build does not ship")
        self.assertNotIn("com.dsemu.drastic", groups)
        # Two that setup installs and the list missed (lockdown58-6), with the lines the check's
        # apps.list has for them.
        check = self.new(REL_CHECK)
        added = util.slurp(f"{M}/added-apps.txt", text=True)
        for pkg in ("com.seedlessds.app", "com.joeysretro.joey64"):
            self.assertIn(pkg, groups)
            apk, name = re.search(r"(?m)^apk  (\S+)  name=(.*?)  package=%s  " % re.escape(pkg), added).groups()
            self.assertIn(f'"{name}|{pkg}|/system/etc/{apk}||",', check)
        # Every card emulator also has All files access; a new shipped emulator goes on both lists.
        # DraStic stays on the All files list only (the user may install it; rr1-16 is about the
        # card's groups).
        pack_in = string_list(self.post(REL_BRIDGE), "private static final String[] PACK_IN_EMULATORS = {")
        self.assertEqual(sorted(set(pack_in) - set(groups)), ["com.dsemu.drastic"])
        self.assertEqual(sorted(set(groups) - set(pack_in)), [])
        # MediaProvider's copy of PACK_IN_EMULATORS.
        denylist = string_list(self.post(REL_DENYLIST), "private static final String[] PACK_IN_EMULATORS = {")
        self.assertEqual(sorted(denylist), sorted(pack_in))

    def post(self, rel):
        text = arrangement.section_post(self.patch, rel) or arrangement.new_file(self.patch, rel)
        self.assertIsNotNone(text, f"the patch has no section for {rel}")
        return text

    def test_process_list_asks_the_signer_check(self):
        added = self.added(REL_PROCLIST)
        self.assertIn("if (com.android.server.gammaos.NanoPermGrantBridge.getsCardGroups(\n"
                      "                        mService.mPackageManagerInt, app.info)) {", added)
        self.assertNotIn("isPackInEmulator", added)
        # The groups are still exactly sdcard_rw and external_storage, never media_rw.
        self.assertIn("gids = ArrayUtils.appendInt(gids, Process.SDCARD_RW_GID);", added)
        self.assertIn("gids = ArrayUtils.appendInt(gids, Process.EXTERNAL_STORAGE_GID);", added)
        self.assertNotIn("MEDIA_RW_GID", added)

    def test_the_bridge_matches_the_shipped_apks_signer(self):
        added = self.added(REL_BRIDGE)
        self.assertNotIn("isPackInEmulator", self.post(REL_BRIDGE))
        for expected in (
                "public static boolean getsCardGroups(PackageManagerInternal pmi, ApplicationInfo info) {",
                "!NanoCardGroups.CARD_EMULATORS.contains(info.packageName)",
                'info.sourceDir + "|" + info.longVersionCode',
                "final AndroidPackage installed = pmi.getPackage(pkg);",
                "return mine != null && mine.hasAncestorOrSelf(shippedSigners(apk));",
                "ApkSignatureVerifier.unsafeGetCertsWithoutVerification(",
                "input, apk, SigningDetails.SignatureSchemeVersion.JAR);",
                '"GammaOS: card groups for "'):
            self.assertIn(expected, added)
        groups = self.new(REL_GROUPS)
        self.assertIn('APPS_LIST = "/system/etc/gammaos/apps.list";', groups)
        self.assertNotRegex(groups, r"import android\.", "NanoCardGroups has no Android types")

    def test_nano_reads_the_published_decision(self):
        """review44 round 2 (rr2-2): the bridge publishes each card emulator's decision, and Nano links
        Dolphin's and hakuX's folders by it, under the same property name."""
        bridge = self.post(REL_BRIDGE)
        self.assertIn('private static final String CARD_GROUPS_PROP = "sys.gammaos.card_groups.";', bridge)
        self.assertIn('SystemProperties.set(CARD_GROUPS_PROP + info.packageName, d.grants() ? "1" : "0");', bridge)
        self.assertIn("publishCardGroups(pi);", bridge)
        emusync = self.post("frameworks/base/cmds/gammaos-nano/NanoEmuSync.h")
        self.assertIn('inline constexpr const char* kCardGroupsProp = "sys.gammaos.card_groups.";', emusync)
        sdmove = self.post("frameworks/base/cmds/gammaos-nano/NanoSdMove.cpp")
        self.assertIn("p.linkTo = sdLinkTarget(to, groupPkg(group));", sdmove)
        self.assertNotRegex(sdmove, r"emuCardLinks\(id, sdLinkTarget\)")

    def test_docs(self):
        readme = self.post(REL_TEST_README)
        self.assertIn("com.android.server.gammaos.NanoCardGroupsCheck", readme)
        self.assertIn("tests/unit/test_card_groups.py", readme)
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_44.md"), text=True)
        self.assertIn('### rr1-16: who gets sdcard_rw from ProcessList (owner: "Only installed shipped apps")',
                      decisions)
        self.assertNotIn("### rr1-16 (decide)", decisions)
        root_readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertNotRegex(root_readme, r"emulators Nano knows by package name,\s+DraStic included")
