"""A wrong Wi-Fi password is said so, and Wireless Debugging says it needs a network (owner reports
2026-12-08, item wifipw; OWNER_DECISIONS_45.md wifipw-1..8).

The decision logic (the reason Android gives, the verdict, the words) is NanoWifiResult.h with its host
test in test_nano_units.py. These pins read the wiring from the sources the Thimsy patch
creates: the connect functions publish an outcome instead of discarding it, the Wi-Fi list and the
wizard's Save page show it, the switch checks the network, and every new string is translated.
"""
import json
import os
import re

from tests import util
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement

NANO = units.NANO
I18N = f"{NANO}/ps3xmb/i18n"
NEW_KEYS = (
    "Wrong password. The network was not saved.",
    "The password must be 8 to 63 characters",
    "Network not found",
    "The network refused the connection",
    "The network gave no address",
    "Connection timed out",
    "Press OK to enter the password again.",
    "Press OK to try again.",
    "Please connect to a Wi-Fi network",
)
LANGS = ("ar", "da", "de", "el", "es", "fi", "fr", "he", "it", "ja", "ko", "nb", "nl", "pl", "pt", "ru", "sv",
         "th", "tr", "zh-cn", "zh-tw")


def body(text, signature):
    """The function that starts at SIGNATURE, to its closing brace at column 0."""
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


class WifiPassword(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def src(self, rel):
        """What the patch leaves of REL: the whole file for one it creates, else the lines its hunks
        show (context and added), which holds each function this item rewrote in full."""
        text = arrangement.new_file(self.patch, f"{NANO}/{rel}")
        if text is None:
            text = units.section_new_side(self.patch, f"{NANO}/{rel}")
        self.assertTrue(text, f"the patch has no section for {rel}")
        return text

    def test_the_header_is_pure(self):
        header = self.src("NanoWifiResult.h")
        self.assertNotRegex(header, r'#include ["<](android|cutils|utils|log|Nano)')

    def test_the_connect_output_is_read_not_discarded(self):
        # W39-SYNC035B: linux-next runs Android's commands behind the platform seam (OA-4), so the shared
        # code asks Network::joinWifi whether the start was refused, and the firmware platform reads
        # connect-network's output.
        settings = self.src("NanoMenuSettings.cpp")
        add = body(settings, "void NanoMenu::addAndConnectWifi(")
        self.assertIn("const bool cmdFailed = nanoplat::get().net->joinWifi(ssid, security, password, force);", add)
        self.assertIn("wifiAwaitOutcome(gen, ssid, security, cmdFailed, retry ? &retry : nullptr, false, wasSaved);", add)
        self.assertNotIn("runCmd(", add)
        net = body(self.src("platform/firmware/Network.cpp"), "    bool joinWifi(")
        self.assertNotIn("(void)runCmd(cmdline", net)
        self.assertIn("std::string out = runCmd(cmdline, 30);", net)
        self.assertIn('return out.find("Connection failed") != std::string::npos;', net)
        # The key is never logged (the command line carries it).
        self.assertNotRegex(net, r"ALOG\w\([^;]*cmdline")

    def test_a_refused_key_is_caught_before_the_try(self):
        settings = self.src("NanoMenuSettings.cpp")
        add = body(settings, "void NanoMenu::addAndConnectWifi(")
        self.assertLess(add.index("wifiAttemptBegin(ssid, security, wizard)"),
                        add.index("net->wifiRefusesKey(security, password)"))
        # review50: on Android both paths quote the key: the shared rule, then a 64-digit raw key and
        # a length in characters (not UTF-8 bytes) are refused too (Network::wifiRefusesKey since W39-SYNC035B).
        refuse = body(self.src("platform/firmware/Network.cpp"), "    bool wifiRefusesKey(")
        self.assertIn("if (nanowifi::passwordRefused(security, pw)) return true;", refuse)
        self.assertIn("chars > 63", refuse)
        self.assertIn("wifiAttemptPublish(gen, false, nanowifi::Fail::BadPassword, false);", add)
        self.assertLess(add.index("wifiRefusesKey"), add.index("net->joinWifi("))
        wiz = body(settings, "void NanoMenu::connectWithWizardSettings(")
        self.assertIn("net->wifiRefusesKey(security, key)", wiz)

    def test_every_connect_path_ends_in_an_outcome(self):
        settings = self.src("NanoMenuSettings.cpp")
        saved = body(settings, "void NanoMenu::connectToSavedWifi(")
        self.assertIn("wifiAttemptBegin(std::string(), nanowifi::kSecWpa2, wizard)", saved)
        self.assertIn("wifiAttemptPublish(gen, true, nanowifi::Fail::None, false);", saved)
        self.assertIn("wifiAwaitOutcome(gen, ssid, security, true, nullptr, true, /*keepProfile=*/true);", saved)
        self.assertIn("wifiAttemptBegin(ssid, security, true)", settings)   # the wizard's connect (W39-SYNC035B)
        self.assertIn("wifiAwaitOutcome(gen, ssid, security, false, nullptr, true, wasSaved);", settings)
        # The old watch and its loose matcher are gone.
        for gone in ("wifiConnectWatch", "wifiDumpWrongPassword"):
            for rel in ("NanoMenuSettings.cpp", "NanoMenu.h", "NanoMenuInput.cpp", "NanoMenuPS3Menu.cpp"):
                self.assertNotIn(gone, self.src(rel), f"{gone} in {rel}")

    def test_the_watch_reads_only_the_networks_own_entry_and_ends(self):
        settings = self.src("NanoMenuSettings.cpp")
        wait = body(settings, "void NanoMenu::wifiAwaitOutcome(")
        # review50: only WifiConfigManager's list, filtered on the device, without the shared lock
        # (the firmware's Network::wifiNetState since W39-SYNC035B).
        self.assertIn("o.block = nanoplat::get().net->wifiNetState(ssid);", wait)
        state = body(self.src("platform/firmware/Network.cpp"), "    nanowifi::NetBlock wifiNetState(")
        self.assertIn("runCmdUnlocked(\"dumpsys wifi 2>/dev/null | sed -n '/Configured networks Begin/,/Configured networks End/p'\", 8)", state)
        self.assertIn("nanowifi::parseDump(", state)
        # A network saved before the attempt is never forgotten (Android resets "ever connected" with a new key).
        self.assertIn("if (!keepProfile && o.block.found && nanowifi::shouldForget(v.fail, o.block.everConnected))", wait)
        self.assertIn("[this, gen] { return mWifiAttemptGen.load() == gen; }", wait)   # a newer attempt took over
        self.assertIn("if (mWifiAttemptGen.load() != gen) return;   // a newer attempt took over: nothing to say", wait)
        self.assertIn("nanowifi::classify(o)", wait)
        self.assertIn("nanowifi::shouldForget(v.fail, o.block.everConnected)", wait)
        self.assertIn("nanoplat::get().net->forgetFailedJoin(", wait)
        self.assertIn("wifiAttemptPublish(gen, true, Fail::None, false);", wait)
        self.assertIn("wifiAttemptPublish(gen, false, v.fail, forgotten);", wait)
        self.assertIn("net->wifiLists().scanned", wait)                           # not found = not in the scan
        # Every look ends in a verdict or sleeps: the loop has no other way round.
        self.assertEqual(wait.count("usleep("), 1)
        publish = body(settings, "void NanoMenu::wifiAttemptPublish(")
        self.assertIn("if (mWifiAttemptGen.load() != gen) return;", publish)

    def test_the_wifi_list_takes_the_outcome_on_the_input_thread(self):
        settings = self.src("NanoMenuSettings.cpp")
        apply_ = body(settings, "void NanoMenu::wifiAttemptApply() {")
        self.assertIn("if (wizard) return;", apply_)                  # the Save page draws its own
        self.assertIn("nanowifi::shouldReprompt(fail) && mMenuState == MENU_WIFI", apply_)
        self.assertIn("trDyn(nanowifi::messageFor(fail, forgotten))", apply_)
        inp = self.src("NanoMenuInput.cpp")
        self.assertLess(inp.index("    wifiAttemptApply();\n"), inp.index("mWifiRepromptPending.load(std::memory_order_relaxed)"))
        # Nothing but the input thread arms the prompt now.
        self.assertEqual(len(re.findall(r"mWifiRepromptPending\.store\(true\)", settings)), 1)

    def test_an_attempt_clears_what_the_last_one_left(self):
        settings = self.src("NanoMenuSettings.cpp")
        begin = body(settings, "int NanoMenu::wifiAttemptBegin(")
        for line in ("mWifiAttemptState.store(WAS_PENDING);", "mWifiAttemptFresh.store(false);",
                     "mWifiRepromptPending.store(false);", "mWifiAttemptGen.store(gen);"):
            self.assertIn(line, begin)

    def test_the_save_page_shows_the_real_outcome(self):
        ps3 = self.src("NanoMenuPS3Menu.cpp")
        page = body(ps3, "NanoMenu::WizSavePage NanoMenu::wizSavePage() {")
        self.assertIn("nanowifi::pageExpired(", page)                              # never waits for ever
        self.assertIn("mPs3WizBootDeferred == WS_SAVE", page)
        self.assertIn("nanowifi::nextStepFor(fail)", page)
        # "Save completed" is only said for a joined network (or a wired save): all three themes ask the page.
        self.assertEqual(ps3.count("const WizSavePage sp = wizSavePage();"), 4)   # 3 themes + wizConfirm
        self.assertEqual(ps3.count('body = "Internet connection settings have been completed.'), 0)
        confirm = body(ps3, "void NanoMenu::wizConfirm() {")
        self.assertIn("if (sp.phase == 0) return;", confirm)
        self.assertIn("if (sp.phase == 2) { wizSaveRetry(sp.fail); return; }", confirm)
        retry = body(ps3, "void NanoMenu::wizSaveRetry(")
        self.assertIn("mPs3WizChangePwOnly = true;", retry)
        self.assertIn("mPs3WizStack.pop_back();", retry)                           # Back must not resend the wrong key
        self.assertIn("wizEnter(WS_SAVE, 0);", retry)
        start = body(ps3, "void NanoMenu::wizStartNetWork(")
        self.assertIn("addAndConnectWifi(mPs3WizSsid, mPs3WizSecTok, mPs3WizKey, mPs3WizChangePwOnly, true);", start)
        self.assertIn("connectToSavedWifi(mPs3WizSavedNetId, true);", start)
        self.assertIn("if (id == WS_SAVE) wifiAttemptBegin(mPs3WizSsid, mPs3WizSecTok, true);", ps3)

    def test_a_scan_or_a_join_in_the_wizard_turns_wifi_on(self):
        """RG ARC-D, first start (2026-12-26): the setup scanned with Wi-Fi off. The setup and the Quick Menu
        turn the radio on in one place, and what the radio reports meanwhile goes through the hold."""
        ps3 = self.src("NanoMenuPS3Menu.cpp")
        start = body(ps3, "void NanoMenu::wizStartNetWork(")
        self.assertIn("if (id == WS_SCANNING) mPs3WizScanTurnedOn = wizNeedWifi(true);", start)
        self.assertLess(start.index("wizNeedWifi(false);"), start.index("connectToSavedWifi("))
        self.assertIn("if (!radioOn) toggleWifiRadio(true, scan);", body(ps3, "bool NanoMenu::wizNeedWifi("))
        self.assertNotIn("toggleWifiRadio", body(ps3, "void NanoMenu::startWifiScanWizard() {"))
        self.assertIn("nanowifi::scanPageDone(", ps3)
        self.assertIn("mWifiRadioOn = wifiRadioShown(wifiLevel != kWifiLevel_Off);", self.src("NanoMenuNet.cpp"))
        settings = self.src("NanoMenuSettings.cpp")
        self.assertIn("mWifiRadioOn = shownOn;", body(settings, "bool NanoMenu::refreshWifiList() {"))
        self.assertIn("plan.next(radioOn, wifiRadioAwaited(), wifiRealApCount())",
                      body(settings, "void NanoMenu::wifiScanThreadFunc(int run) {"))
        # Each connect's worker waits for the radio before it reads or joins anything.
        for name in ("connectToSavedWifi(", "addAndConnectWifi(", "connectWithWizardSettings("):
            worker = body(settings, "void NanoMenu::" + name)
            worker = worker[worker.index("std::thread("):]
            self.assertLess(worker.index("if (!wifiConnectReady(gen)) return;"), worker.index("nanoplat::get()")
                            if "nanoplat::get()" in worker else worker.index("joinWifiWithConfig("), name)

    def test_back_and_cancel_stay_while_it_connects(self):
        ps3 = self.src("NanoMenuPS3Menu.cpp")
        footer = body(ps3, "void NanoMenu::renderNetWizard() {").split("// ---- footer hints ----")[1]
        waiting = footer.split("(mPs3WizId == WS_SAVE && wizSavePending())) {")[1].split("} else if")[0]   # connecting: Back only
        self.assertIn('false, "Cancel", hintY', waiting)
        self.assertNotIn("BTN_SOUTH", waiting)
        self.assertIn('(d.kind == WK_PROGRESS || (id == WS_SAVE && wizSavePending())) ? nullptr : "OK"', ps3)
        self.assertIn("okPill = d.kind != WK_PROGRESS && !(id == WS_SAVE && wizSavePending())", ps3)
        self.assertIn('if (okPill) legend(0, "OK"', ps3)
        # Back skips a Save page that ended joined, so Manage > Connect then Back from the
        # connection-test prompt does not connect again.
        self.assertIn("const bool joinedSave = prev == WS_SAVE && mPs3WizId != WS_SAVE", ps3)
        self.assertIn("&& wifiAttemptView(nullptr, nullptr, nullptr) == WAS_CONNECTED;", ps3)
        self.assertIn("pd.kind != WK_PROGRESS && pd.kind != WK_TEST && !joinedSave", ps3)

    def test_the_watch_waits_a_grace_period_and_rechecks_before_side_effects(self):
        settings = self.src("NanoMenuSettings.cpp")
        watch = body(settings, "void NanoMenu::wifiAwaitOutcome(")
        # One look after the helper still waits ~10 s for a join or a reason before a timeout verdict.
        self.assertIn("wifiSteadyMs() - lookStartMs >= 10000", watch)
        # A stale worker never forgets a newer attempt's profile or re-adds an old key over it.
        # review50: the generation is checked inside the platform's forget, under the lock its joins take
        # (firmware: netHelperMutex; Linux: the join lock), so the check and the forget are one step.
        forget = watch.index("nanoplat::get().net->forgetFailedJoin(")
        self.assertIn("e.savedNetId, [this, gen] { return mWifiAttemptGen.load() == gen; });", watch[forget:forget + 200])
        fw = body(self.src("platform/firmware/Network.cpp"), "    bool forgetFailedJoin(")
        self.assertIn("std::lock_guard<std::mutex> lk(netHelperMutex());", fw)
        self.assertLess(fw.index("if (!stillCurrent()) return false;"), fw.index("runCmdUnlocked(cmd, 3);"))
        retry = watch.index("(*retry)();")
        self.assertIn("if (mWifiAttemptGen.load() != gen) return;", watch[:retry][-200:])

    def test_manage_connect_goes_through_the_save_page(self):
        ps3 = self.src("NanoMenuPS3Menu.cpp")
        confirm = body(ps3, "void NanoMenu::wizConfirm() {")
        self.assertIn("mPs3WizSavedNetId = netId;\n                wizEnter(WS_SAVE, 1);", confirm)
        self.assertNotIn("if (netId >= 0) connectToSavedWifi(netId);", confirm)

    def test_wireless_debugging_checks_the_network(self):
        settings = self.src("NanoMenuSettings.cpp")
        refused = body(settings, "bool NanoMenu::adbWifiRefused(")
        self.assertIn('strcmp(key, "adb_wifi_enabled") != 0 || val != "1"', refused)
        self.assertIn("nanowifi::adbWifiToggleAllowed(true, wifiConnectedNow())", refused)
        self.assertIn('showXmbMessage(trDyn("Please connect to a Wi-Fi network")', refused)
        tree = self.src("NanoMenuSettingsTree.cpp")
        self.assertLess(tree.index("adbWifiRefused(n.key.c_str(), newVal)"), tree.index("saveSetting(n.source, n.key, newVal)"))
        ps3 = self.src("NanoMenuPS3Menu.cpp")
        self.assertIn("adbWifiRefused(b->key, opts[mPs3DlgSel].value)", ps3)
        self.assertLess(ps3.index("adbWifiRefused(b->key, opts[mPs3DlgSel].value)"),
                        ps3.index("return !saveSetting(b->source, b->key, v);"))
        # Only the check writes nothing: it never calls writeSettingValue itself.
        self.assertNotIn("writeSettingValue", refused)

    def test_every_new_string_is_translated_in_every_language(self):
        for lang in LANGS:
            # The lines the patch adds to the language's file (a file it only changes).
            added = units.SdAdoptWiring.added(self.patch, f"ps3xmb/i18n/{lang}.json")
            data = {}
            for line in added.splitlines():
                line = line.strip().rstrip(",")
                if line.startswith('"') and '": "' in line:
                    data.update(json.loads("{" + line + "}"))
            for key in NEW_KEYS:
                self.assertIn(key, data, f"{lang}: {key}")
                self.assertTrue(data[key].strip(), f"{lang}: {key}")
                self.assertNotEqual(data[key], key, f"{lang}: {key} is not translated")


    def test_the_decisions_and_checks_are_written_down(self):
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        for n in range(1, 9):
            self.assertIn(f"### wifipw-{n}:", decisions)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("### Wi-Fi connect results and Wireless Debugging without a network", todo)
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn("A wrong Wi-Fi password is now said so.", readme)
