"""mods/brave-first-run.hook: what Brave's first launch is told before it happens, and that only a
Brave that has never run gets it. The hook's text runs under sh on a temp folder in place of
/data/data, with pm and restorecon stubbed to a log."""
import json
import os
import re
import subprocess
import xml.etree.ElementTree as ET

from tests import util

HOOK = os.path.join(util.MODS, "brave-first-run.hook")
FAR = 4102444800000  # 2100-01-01 in ms: the promos' dates are pushed out, not tied to a clock


class BraveFirstRun(util.TestCase):
    def setUp(self):
        super().setUp()
        self.data = self.path("data")
        self.app = f"{self.data}/data/com.brave.browser"
        self.log = self.path("calls.log")

    def make_app(self):
        os.makedirs(self.app)

    def run_hook(self, call="post_brave"):
        """Runs the hook with /data/data pointing into the temp folder; returns the stub calls."""
        text = util.slurp(HOOK, text=True).replace("/data/data/", f"{self.data}/data/")
        script = (f'pm() {{ echo "pm $*" >>"{self.log}"; }}\n'
                  f'restorecon() {{ echo "restorecon $*" >>"{self.log}"; }}\n') + text + f"\n{call}\n"
        proc = subprocess.run(["sh", "-c", script], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        return util.slurp(self.log, text=True).splitlines() if os.path.exists(self.log) else []

    def prefs_path(self):
        return f"{self.app}/shared_prefs/com.brave.browser_preferences.xml"

    def prefs(self):
        out = {}
        for e in ET.parse(self.prefs_path()).getroot():
            out[e.get("name")] = e.get("value")
        return out

    def test_seed_answers_every_first_run_prompt(self):
        self.make_app()
        calls = self.run_hook()
        p = self.prefs()
        for key in ("first_run_flow", "onboarding", "onboarding_v2", "p3a_onboarding",
                    "p3a_crash_reporting_message_shown", "one_time_notification",
                    "dormant_users_notification", "displayed_data_reduction_infobar_promo", "rate"):
            self.assertEqual(p[key], "true", key)
        for key in ("brave_stats_notification", "should_show_search_widget_promo",
                    "Chrome.Privacy.UsageAndCrashReportingPermittedByUser"):
            self.assertEqual(p[key], "false", key)
        for key in ("next_rate_date", "next_rewards_onboarding_modal_date", "rewards_onboarding_icon_timing"):
            self.assertEqual(p[key], str(FAR), key)
        self.assertEqual(len(p), 15)
        self.assertTrue(any(c.startswith("restorecon") for c in calls))

    def test_seed_is_only_what_it_says(self):
        """No personal or security keys, and no consent file; the long values are in ms of the year 2100."""
        text = util.slurp(HOOK, text=True)
        for word in ("safebrowsing", "https_first", "shields", "Consent To Send Stats", "sync", "account"):
            self.assertNotIn(word, text.replace("Shields are not touched", ""), word)
        self.make_app()
        self.run_hook()
        self.assertFalse(os.path.exists(f"{self.app}/app_chrome/Consent To Send Stats"))
        self.assertFalse(os.path.exists(f"{self.app}/app_chrome/Local State"))

    def test_site_defaults_block_four_permissions(self):
        self.make_app()
        self.run_hook()
        data = json.loads(util.slurp(f"{self.app}/app_chrome/Default/Preferences", text=True))
        self.assertEqual(data, {"profile": {"default_content_setting_values": {
            "geolocation": 2, "media_stream_camera": 2, "media_stream_mic": 2, "notifications": 2}}})

    def test_notification_permission_denied_and_fixed(self):
        self.make_app()
        calls = self.run_hook()
        self.assertIn("pm revoke com.brave.browser android.permission.POST_NOTIFICATIONS", calls)
        self.assertIn("pm set-permission-flags com.brave.browser android.permission.POST_NOTIFICATIONS user-fixed", calls)
        self.assertLess(calls.index("pm revoke com.brave.browser android.permission.POST_NOTIFICATIONS"),
                        [i for i, c in enumerate(calls) if "set-permission-flags" in c][0])

    def test_modes(self):
        self.make_app()
        self.run_hook()
        mode = lambda p: os.stat(p).st_mode & 0o777
        self.assertEqual(mode(f"{self.app}/shared_prefs"), 0o771)
        self.assertEqual(mode(self.prefs_path()), 0o660)
        self.assertEqual(mode(f"{self.app}/app_chrome"), 0o700)
        self.assertEqual(mode(f"{self.app}/app_chrome/Default/Preferences"), 0o600)

    def test_used_profile_untouched(self):
        """A profile with Brave's settings, or its Local State, is left alone, with no pm calls."""
        for existing in (("shared_prefs", "com.brave.browser_preferences.xml"), ("app_chrome", "Local State")):
            self.make_app()
            os.makedirs(f"{self.app}/{existing[0]}")
            mine = f"{self.app}/{existing[0]}/{existing[1]}"
            with open(mine, "w") as f:
                f.write("mine")
            self.assertEqual(self.run_hook(), [])
            self.assertEqual(util.slurp(mine, text=True), "mine")
            self.assertEqual(sorted(os.listdir(self.app)), [existing[0]])
            util.rmtree(self.data)

    def test_second_run_after_first_launch_changes_nothing(self):
        self.make_app()
        self.run_hook()
        # Brave rewrote its settings (the user allowed notifications and ticked something).
        with open(self.prefs_path(), "w") as f:
            f.write("<map><boolean name=\"mine\" value=\"true\" /></map>")
        os.remove(self.log)
        self.assertEqual(self.run_hook(), [])
        self.assertIn("mine", util.slurp(self.prefs_path(), text=True))

    def test_no_app_folder_does_nothing(self):
        self.assertEqual(self.run_hook(), [])
        self.assertFalse(os.path.exists(self.data))

    def test_existing_preferences_json_kept(self):
        self.make_app()
        os.makedirs(f"{self.app}/app_chrome/Default")
        with open(f"{self.app}/app_chrome/Default/Preferences", "w") as f:
            f.write("{}")
        self.run_hook()
        self.assertEqual(util.slurp(f"{self.app}/app_chrome/Default/Preferences", text=True), "{}")
        self.assertTrue(os.path.exists(self.prefs_path()))

    def test_existing_profile_folders_keep_their_owner(self):
        """A half-made app_chrome (no prefs files yet) is not re-owned or re-moded by the hook."""
        self.make_app()
        os.makedirs(f"{self.app}/app_chrome/Default")
        os.chmod(f"{self.app}/app_chrome", 0o755)
        text = util.slurp(HOOK, text=True).replace("/data/data/", f"{self.data}/data/")
        script = (f'pm() {{ :; }}\nrestorecon() {{ :; }}\nchown() {{ echo "chown $*" >>"{self.log}"; }}\n'
                  + text + "\npost_brave\n")
        proc = subprocess.run(["sh", "-c", script], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        calls = util.slurp(self.log, text=True)
        self.assertNotIn("app_chrome ", calls)
        self.assertEqual(os.stat(f"{self.app}/app_chrome").st_mode & 0o777, 0o755)

    def test_hook_text_parses(self):
        self.assertEqual(subprocess.run(["sh", "-n", HOOK]).returncode, 0)
        self.assertRegex(util.slurp(HOOK, text=True), re.compile(r"^post_brave\(\) \{", re.M))
