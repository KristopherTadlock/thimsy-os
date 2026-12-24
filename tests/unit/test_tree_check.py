"""ThimsyTreeCheck: whether a document is in a document tree, for ExternalStorageProvider (item dolfix).

The owner's report (test 44 log): a GameCube game started from the launcher on a fresh install was
refused by Android's storage provider ("Document ...:ROMs/gamecube/F-Zero GX (USA).rvz is not a
descendant of ...:ROMs/gamecube"), and Dolphin showed "is an invalid GCM/ISO file". The card spells
the folders "Roms/GameCube"; the volumes ignore case, and a canonical path can spell a folder as the
kernel last looked it up, so the parent and the game could come back spelled differently (inferred
from the log, not seen). The provider now compares the folders as files when the paths differ as
text, and logs those checks and the ids it can't resolve ("Thimsy tree check").

Runs tests/fixtures/tree_check/TreeCheckCheck.java against ThimsyTreeCheck.java as
patches/thimsy/0001-thimsy.patch creates it, and reads the provider's use of it from the patch.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
ESP = "frameworks/base/packages/ExternalStorageProvider"
REL_CHECK = f"{ESP}/src/com/android/externalstorage/ThimsyTreeCheck.java"
REL_PROVIDER = f"{ESP}/src/com/android/externalstorage/ExternalStorageProvider.java"
FIXTURE = os.path.join(util.TESTS, "fixtures", "tree_check", "TreeCheckCheck.java")


def method(text, signature):
    """The body of the method that starts with SIGNATURE, up to its closing brace at 4 spaces."""
    at = text.index(signature)
    return text[at:text.index("\n    }\n", at)]


class TreeCheck(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)

    def test_check_passes(self):
        tools = monaudio.java_tools()
        if not tools:
            self.skipTest("javac isn't on PATH or in the AOSP tree's prebuilts")
        javac, java = tools
        text = arrangement.new_file(self.patch, REL_CHECK)
        self.assertIsNotNone(text, f"the patch doesn't create {REL_CHECK}")
        work = tempfile.mkdtemp(prefix="thimsy-treecheck-")
        try:
            source = os.path.join(work, "ThimsyTreeCheck.java")
            with open(source, "w", encoding="utf-8") as f:
                f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", classes,
                                    source, FIXTURE], timeout=300))
            scratch = os.path.join(work, "scratch")
            os.makedirs(scratch)
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.externalstorage.TreeCheckCheck",
                                           scratch]))
            self.assertIn("TreeCheckCheck: all passed", proc.stdout)
            self.assertNotIn("FAIL", proc.stdout)
        finally:
            util.rmtree(work)

    def test_no_android_types(self):
        """Plain Java, so the host can run it: java.* imports only."""
        text = arrangement.new_file(self.patch, REL_CHECK)
        self.assertIsNotNone(text)
        imports = re.findall(r"^import (\S+);", text, re.M)
        self.assertTrue(imports)
        self.assertEqual([i for i in imports if not i.startswith("java.")], [])

    def test_the_provider_uses_it(self):
        """isChildDocument (DocumentsProvider.enforceTree's check, which refused the game) and the
        storage denylist's tree grant check both go through ThimsyTreeCheck.contains on the files the
        ids resolve to, with the provider's log; neither compares the paths as text alone any more."""
        provider = arrangement.section_post(self.patch, REL_PROVIDER)
        self.assertIsNotNone(provider)
        child = method(provider, "    public boolean isChildDocument(String parentDocId, String docId) {")
        self.assertIn("final File parent = getFileForDocId(parentDocId, false, false);", child)
        self.assertIn("final File doc = getFileForDocId(docId, false, false);", child)
        self.assertIn("return ThimsyTreeCheck.contains(parent, doc, THIMSY_TREE_LOG);", child)
        self.assertNotIn("FileUtils.contains", child)
        in_tree = method(provider, "    private boolean isThimsyInTree(Uri uri, String docId) {")
        self.assertIn("return ThimsyTreeCheck.contains(tree, doc, THIMSY_TREE_LOG);", in_tree)
        self.assertNotIn("FileUtils.contains", in_tree)

    def test_the_provider_logs_why(self):
        """Review of dolfix: DocumentsProvider's "is not a descendant" line carries only the ids, so
        the provider logs the two other ways the check can go (a slow Log.w, never ProtoLog): an id
        that can't be resolved, with the exception, and each check whose paths differ as text, with
        both paths, whether the folder's identity was read and the answer. The grep in TODO.md's
        device checks ("Thimsy tree check") finds both."""
        provider = arrangement.section_post(self.patch, REL_PROVIDER)
        child = method(provider, "    public boolean isChildDocument(String parentDocId, String docId) {")
        catch = child[child.index("} catch (FileNotFoundException | RuntimeException e) {"):]
        self.assertIn('Log.w(TAG, "Thimsy tree check: " + docId + " in " + parentDocId', catch)
        self.assertIn('" could not be resolved: " + e);', catch)
        at = provider.index("private static final ThimsyTreeCheck.Report THIMSY_TREE_LOG =")
        log = provider[at:provider.index(";\n", at)]
        for part in ('Log.w(TAG, "Thimsy tree check: "', "filePath", "dirPath", "dirKeyRead", "contained"):
            self.assertIn(part, log)
        self.assertNotIn("ProtoLog", provider)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("Thimsy tree check", todo)

    def test_built_with_the_provider(self):
        """ExternalStorageProvider's Android.bp builds every file under src/, so the new class needs
        no build change."""
        bp = arrangement.section_post(self.patch, f"{ESP}/Android.bp")
        self.assertIsNotNone(bp)
        self.assertIn('"src/**/*.java",', bp)
        self.assertTrue(REL_CHECK.startswith(f"{ESP}/src/"))
