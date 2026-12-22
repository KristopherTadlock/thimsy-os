"""An APK opened from a file manager or a download goes to the package installer alone (owner 2026-12-18:
"apks should always install with the package manager. The prompt offers hakux for some reason").

hakuX's main activity takes ACTION_VIEW for any file or content URI of any type (`*/*`), so Android's chooser
offered it beside the installer for an APK. ComputerEngine.queryIntentActivitiesInternal now keeps only the
required installer's activities for an implicit intent typed as an APK when the installer is among the answers
(thimsyApkToInstallerOnly, on the answers the caller may see), so there is one answer and no chooser. Other types, explicit intents and a list
without the installer are unchanged.
"""
import os

from tests import util
from tests.unit.test_nano_app_control import added

ENGINE = "frameworks/base/services/core/java/com/android/server/pm/ComputerEngine.java"


class ApkGoesToTheInstaller(util.TestCase):
    @classmethod
    def setUpClass(cls):
        # The logical patch (the series, CU-SYNC54-18), as test_nano_app_control reads it.
        cls.text = added(util.thimsy_patch(text=True), ENGINE)

    def test_only_the_installer_for_an_apk(self):
        t = self.text
        helper = t[t.index("private List<ResolveInfo> thimsyApkToInstallerOnly("):]
        # Only an APK's type, only with two answers or more, only the required installer's activities.
        self.assertIn('"application/vnd.android.package-archive".equals(resolvedType)', helper)
        self.assertIn("list.size() < 2", helper)
        self.assertIn("mService.mRequiredInstallerPackage", helper)
        self.assertIn("installer.equals(ri.activityInfo.packageName)", helper)
        # No installer among them (or none known yet, early in boot): the answers as they were.
        self.assertIn("if (installer == null) return list;", helper)
        self.assertIn("return only != null ? only : list;", helper)

    def test_applied_after_the_visibility_filter(self):
        src = os.path.join(util.AOSP, ENGINE)
        if not os.path.isfile(src):
            self.skipTest("no AOSP tree")
        s = util.slurp(src, text=True)
        body = s[s.index("public final @NonNull List<ResolveInfo> queryIntentActivitiesInternal(Intent intent,"):]
        body = body[:body.index("private List<ResolveInfo> thimsyApkToInstallerOnly(")]
        # On the final answers (a caller that cannot see the installer keeps what it sees), not on the
        # skip-post-resolution answer, and once.
        self.assertIn("return skipPostResolution ? list : thimsyApkToInstallerOnly(applyPostResolutionFilter(", body)
        self.assertIn("resolveForStart, userId, intent), resolvedType);", body)
        self.assertEqual(body.count("thimsyApkToInstallerOnly("), 1)
