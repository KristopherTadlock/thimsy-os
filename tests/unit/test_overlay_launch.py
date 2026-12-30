"""Parity item 4 (docs/linux/design/parity-04-overlay-launch.md): a launch from the Quick Menu over a
game, on Linux as on Android.

The sequence stays in Nano's shared code (NanoMenuOverlay.cpp); the old game's close, the new one's
start, the give-up and the start watch's two facts are the platform's (platform/seams/OverlayLaunch.h).
These source pins hold the wiring no host run reaches: Android's side is the code it replaced,
unchanged; Linux's never runs a shell command for the start; a refused switch takes the menu's hold
back; and the stage, the session and padd keep their halves. The behaviour itself is tested by
nano/platform/linux/tests/overlay_launch_test.cpp, the stage's and the session's tests, and the
headless scenario nano/test/host/scenarios/overlay_launch_switch.jsonl.
"""
import os
import re

from tests import util


def read(*parts):
    return util.slurp(os.path.join(util.ROOT, *parts), text=True)


def body(text, signature):
    """A function's body: from its signature to the first closing brace at column 0."""
    at = text.index(signature)
    return text[at:text.index("\n}\n", at) + 3]


class SharedSequence(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.overlay = read("nano", "NanoMenuOverlay.cpp")
        cls.worker = body(cls.overlay, "void NanoMenu::overlayLaunchCommand(")

    def test_the_close_and_the_start_are_the_platforms(self):
        w = self.worker
        close = w.index("switch (nanoseam::overlaylaunch::closeForSwitch(&closeWhy)) {")
        shared = w.index("case nanoseam::overlaylaunch::Closed::Shared:\n"
                         "                    overlayCloseRunningApp(old, pkg, oldFromProps, held);\n", close)
        start = w.index("if (!nanoseam::overlaylaunch::start(pkg, finalCmd, &startWhy, parkOld)) {")
        self.assertLess(close, shared)
        self.assertLess(shared, start)
        # The shared steps between them keep Android's order: the disc settle, the remap, the sync.
        self.assertLess(shared, w.index("discSettle(discIndex, true)"))
        self.assertLess(w.index("discSettle(discIndex, true)"),
                        w.index("if (!arcadeCore.empty()) nanohotkeys::arcadeRemap(arcadeCore, arcadeRom);"))
        self.assertLess(w.index("emuSettingsSyncLaunch(pkg);"), start)
        self.assertNotIn("system(finalCmd.c_str())", self.overlay)

    def test_a_launch_waits_for_a_close_of_the_same_app_still_under_way(self):
        """Close Game shows the home before the close is through: a RetroArch game picked there meanwhile
        starts after it, or the late force-stop ends it. Back held during the wait still gives the launch up.
        The wait itself: ClosesUnderWay in nano/test/unit/NanoOverlayPause_test.cpp."""
        w = self.worker
        wait = w.index("if (startsApp) nanoplat::get().pause->waitClosed(pkg, overlaypause::kCloseBeforeLaunchMs);")
        self.assertLess(w.index("std::thread([this, old, oldFromProps"), wait)   # never on the render thread
        self.assertLess(wait, w.index("if (mGoHomeCount.load() != goHomeAtStart) {"))
        self.assertLess(wait, w.index("nanoseam::overlaylaunch::start(pkg, finalCmd"))
        pause = read("nano", "platform", "firmware", "GamePause.cpp")
        close = pause[pause.index("    void closeGame("):pause.index("    bool waitClosed(")]
        self.assertLess(close.index("closing_.begin(package);"), close.index("postAndWait("))
        self.assertLess(close.index("terminate(package, madeNs);"), close.index("closing_.end(package);"))
        self.assertNotIn("return", close[close.index("closing_.begin(package);"):])   # every begin has its end

    def test_a_launch_waits_for_a_quit_to_the_launcher_too(self):
        """Home held over a game shows the launcher at once and closes on a thread: the next game of the same
        app starts after a PPSSPP's force-stop, or after RetroArch has saved and gone."""
        quit_ = body(self.overlay, "void NanoMenu::overlayQuitToHome(bool keepApp) {")
        begins = quit_.index("nanoplat::get().pause->closeBegins(p);")
        thread = quit_.index("std::thread([this, p, isGame, held, heldTarget, launchGen]() {")
        ends = quit_.index("~CloseEnds() { nanoplat::get().pause->closeEnds(pkg); }")
        self.assertLess(begins, thread)   # on the menu's thread: no launch can come before it
        self.assertLess(thread, ends)
        self.assertNotIn("return", quit_[thread:ends])   # every way out ends it
        self.assertLess(ends, quit_.index("nanoseam::apps::forceStop(p);"))
        # RetroArch's save is waited out though a launch has begun; that launch gets no ESC and no force-stop.
        esc = quit_[quit_.index("for (int i = 0; i < nanolaunchguard::kEscWaitMs / 100"):]
        self.assertIn("overlayAnyAlive(pids); i++) {", esc[:esc.index("\n")])
        self.assertIn("if ((i == 15 || i == 35) && mLaunchGen.load() == launchGen)", esc)
        self.assertLess(esc.index("if (mLaunchGen.load() != launchGen) return;"),
                        esc.index("nanoseam::apps::forceStop(p);"))
        # The launch waits longer than the quit can take over that save.
        ms = lambda text, name: int(re.search(r"constexpr int %s = (\d+);" % name, text).group(1))
        self.assertGreater(ms(read("nano", "NanoOverlayPause.h"), "kCloseBeforeLaunchMs"),
                           ms(read("nano", "NanoLaunchGuard.h"), "kEscWaitMs"))
        pause = read("nano", "platform", "firmware", "GamePause.cpp")
        self.assertIn("void closeBegins(const std::string& package) override { closing_.begin(package); }", pause)
        self.assertIn("void closeEnds(const std::string& package) override { closing_.end(package); }", pause)

    def test_a_launch_that_is_over_clears_one_set_of_signals(self):
        """clearLaunchSignals is the one list; every way a launch ends with nothing running uses it."""
        clear = body(self.overlay, "static void clearLaunchSignals() {")
        for key in ("service.bootanim.nano_retroarch", "sys.gammaos.nano.launch_intent",
                    "sys.gammaos.nano.launch_core", "sys.gammaos.nano.app_launched",
                    "sys.gammaos.nano.launch_app", "sys.gammaos.nano.launch_start_ms",
                    "sys.gammaos.nano.win_drawn_pkg"):
            self.assertIn(f'property_set("{key}"', clear)
        self.assertIn('commitLaunch(LaunchTuple().romPath(""));', clear)
        self.assertEqual(self.worker.count("clearLaunchSignals();"), 4)   # Ended, two give-ups, a failed start
        failed = body(self.overlay, "void NanoMenu::overlayLaunchFailed(")
        self.assertEqual(failed.count("clearLaunchSignals();"), 1)
        self.assertLess(failed.index("launchIsGame("), failed.index("clearLaunchSignals();"))   # it reads the record
        for text in (self.worker, failed):
            self.assertNotIn('property_set("sys.gammaos.nano.launch_start_ms", "")', text)

    def test_a_game_picked_over_another_takes_the_whole_record(self):
        """launch_rom and launch_core too: over a game the home started they still hold that game's."""
        w = self.worker
        game = w[w.index("keys.record == LaunchKeys::Record::Game"):]
        game = re.sub(r"\s+", "", game[:game.index("    }\n")])
        self.assertIn('commitLaunch(LaunchTuple().romPath("").core("").game(keys.system,keys.rom,keys.core));', game)
        # What a failed start is called reads the whole path (a long one is in setLaunchGame's file).
        failed = body(self.overlay, "void NanoMenu::overlayLaunchFailed(")
        self.assertIn("launchIsGame(pkg, overlayLaunchedRomPath())", failed)

    def test_the_new_games_prime_is_written_as_it_starts(self):
        """Not at the pick: a wait, a refusal or a give-up leaves the old game's Quick Resume prime."""
        w = self.worker
        prime = w.index("overlayPrimeResume(keys);")
        self.assertLess(w.rindex("if (mGoHomeCount.load() != goHomeAtStart) {"), prime)
        self.assertLess(prime, w.index("nanoseam::overlaylaunch::start("))
        game = body(self.overlay, "void NanoMenu::overlayLaunchGame(")
        for text in (game, w[:prime]):
            self.assertNotIn("setQrRomPath(", text)
            self.assertNotIn('"persist.gammaos.nano.qr_core"', text)
        # The record of what runs is written once the launch goes ahead (after the waits), and put back when refused.
        self.assertNotIn("commitLaunch(", game)
        self.assertLess(w.index("if (overlayLaunchWaits(pkg, game)) {"), w.index("launchRecordNow()"))
        refused = w[w.index("case nanoseam::overlaylaunch::Closed::Refused:"):
                    w.index("case nanoseam::overlaylaunch::Closed::Ended:")]
        self.assertIn("restoreLaunchRecord(oldRecord);", refused)
        self.assertNotIn("clearLaunchSignals", refused)

    def test_an_app_drops_the_games_prime_as_it_starts(self):
        """An app started over a game leaves nothing to resume, but its launch can still wait or be refused:
        the pick writes nothing in the overlay (launchInstalledApp), the worker clears it."""
        pick = body(read("nano", "NanoMenuXmb.cpp"), "void NanoMenu::launchInstalledApp(")
        self.assertLess(pick.index("if (mOverlayMode && !toMonitor) { overlayLaunchPackage(pkg); return; }"),
                        pick.index('property_set("persist.gammaos.nano.qr_prepared", "0");'))
        for fn in ("bool NanoMenu::overlayLaunchPackage(", "bool NanoMenu::overlayLaunchUrl("):
            self.assertIn("keys.prime = LaunchKeys::Prime::Clear;", body(self.overlay, fn), fn)

    def test_a_summon_on_the_raised_layer_holds_the_game_once(self):
        """The menu's hold is taken where the summon opened something, once: a swallowed one takes none."""
        poll = self.overlay[self.overlay.index("// One overlay at a time over a game (single53)"):]
        poll = poll[:poll.index("    } else if (!want && mOverlayShown && !mOverlayLaunchPending &&")]
        call = "overlayMenuRaised(overlaypause::raiseKindForSummon(summon));"
        self.assertEqual(poll.count(call), 1)
        self.assertLess(poll.index("} else {"), poll.index(call))

    def test_gone_clears_the_pause_and_ended_starts_nothing(self):
        w = self.worker
        gone = w[w.index("case nanoseam::overlaylaunch::Closed::Gone:"):
                 w.index("case nanoseam::overlaylaunch::Closed::Refused:")]
        self.assertIn("overlayPauseRelease(overlaypause::releaseCall(held, false, false, true));", gone)
        ended = w[w.index("case nanoseam::overlaylaunch::Closed::Ended:"):]
        ended = ended[:ended.index("return;") + 7]
        self.assertIn('property_set("sys.gammaos.nano.killing", "0");', ended)
        self.assertIn("if (mLaunchGen.load() == launchGen) {", ended)

    def test_a_refused_switch_keeps_the_game_held_under_the_menu(self):
        w = self.worker
        refused = w[w.index("case nanoseam::overlaylaunch::Closed::Refused:"):
                    w.index("case nanoseam::overlaylaunch::Closed::Ended:")]
        self.assertIn("overlaySwitchRefused(game, held, old);", refused)
        self.assertIn("return;", refused)
        post = body(self.overlay, "void NanoMenu::overlaySwitchRefused(bool game, bool held, const std::string& old, "
                                  "const std::string& why) {")
        # The flag goes last: the poll that sees it sees the rest.
        self.assertLess(post.index("mSwitchRefusedHeld = held;"), post.index("mSwitchRefused = true;"))
        self.assertLess(post.index("mSwitchRefusedOld = old;"), post.index("mSwitchRefused = true;"))
        self.assertLess(post.index("mSwitchRefusedWhy = why;"), post.index("mSwitchRefused = true;"))
        poll = self.overlay[self.overlay.index("    if (mSwitchRefused.exchange(false)) {"):]
        poll = poll[:poll.index("\n    }\n")]
        # The app under the overlay and the menu's hold again, so Close Game and the menu's close work.
        self.assertIn("if (mOverlayPausedPkg.empty()) mOverlayPausedPkg = mSwitchRefusedOld;", poll)
        self.assertIn("if (mSwitchRefusedHeld.exchange(false)) overlayGameHold(overlaypause::kReasonMenu, true);", poll)
        self.assertLess(poll.index("overlayGameHold("), poll.index("showXmbMessage("))
        self.assertIn('trDyn("It is still running.")', poll)

    def test_the_start_watch_reads_the_platforms_facts(self):
        o = self.overlay
        self.assertIn("if (watching) drawn = nanoseam::overlaylaunch::startedDrawn(mOverlayLaunchTarget);", o)
        self.assertIn("nanoseam::overlaylaunch::startedInFront(mOverlayLaunchTarget, overlayResolveForegroundPkg())", o)
        # The worker's wait for the new app in front, before it lets go of killing, too.
        self.assertIn("if (pkg.empty() || nanoseam::overlaylaunch::startedInFront(pkg, overlayResolveForegroundPkg())) break;",
                      self.worker)
        self.assertIn("nanoseam::overlaylaunch::giveUp(pkg);", body(o, "void NanoMenu::overlayLaunchFailed("))

    def test_the_banner_names_the_failed_switch(self):
        self.assertIn('if (b.key == "launch_failed") return trDyn(b.arg == "app" ? "The app did not start" : '
                      '"The game did not start");', read("nano", "NanoMenuPrompt.cpp"))


class Platforms(util.TestCase):
    def test_android_keeps_its_code(self):
        s = read("nano", "platform", "firmware", "OverlayLaunch.cpp")
        self.assertIn("Closed closeForSwitch(std::string* /*why*/) { return Closed::Shared; }", s)
        self.assertIn("    system(amCmd.c_str());\n    return true;\n", s)
        self.assertIn("        std::thread([pkg]() { nanoseam::apps::forceStop(pkg); }).detach();\n", s)
        self.assertIn("bool startedDrawn(const std::string& pkg) { return nanoseam::launchwatch::drawn() == pkg; }", s)
        self.assertIn("    return resolvedForeground == pkg;\n", s)

    def test_linux_closes_through_the_stage_and_opens_the_gate_after_it_took_the_close(self):
        s = read("nano", "platform", "linux", "OverlayLaunch.cpp")
        close = body(s, "Closed closeForSwitch(std::string* why) {")
        keep = close.index('requestStageVerb(path, "close keep", kStageAnswerMs, &reply, &late) && !late)')
        refused = close.index('if (reply.compare(0, 5, "error") == 0) {')
        stopping = close.index("if (!late) nanoplat::get().pause->stopping();")
        self.assertLess(keep, refused)
        self.assertLess(refused, stopping)   # a refused switch leaves the gate closed
        self.assertLess(stopping, close.index('requestStageVerb(path, "status", kStageAnswerMs, &status, &slow)'))
        self.assertNotIn("socket(", s)   # GamePause.cpp has the one client of stage.sock
        self.assertIn('"state=between"', close)
        self.assertIn('"state=gone"', close)
        # Given up on a silent stage: a plain `close` would end it with status 0, and the home would say nothing.
        self.assertNotIn('"close"', close)

    def test_linux_never_starts_through_a_shell(self):
        s = read("nano", "platform", "linux", "OverlayLaunch.cpp")
        self.assertIn("nanolinux::launcher::switchFromHandshake(why, parkOld)", body(s, "bool start("))
        self.assertIn('"close now"', body(s, "void giveUp("))
        for shell in ("am start", "system(", "popen(", "cmd package"):
            self.assertNotIn(shell, s)

    def test_linux_watches_the_stage_and_session_keys(self):
        s = read("nano", "platform", "linux", "OverlayLaunch.cpp")
        drawn = body(s, "bool startedDrawn(")
        self.assertIn("kGamePidKey", drawn)
        self.assertIn("nanoseam::launchwatch::drawn() == def", drawn)
        front = body(s, "bool startedInFront(")
        self.assertIn("startedDefinition()", front)
        self.assertIn("kGamePidKey", front)


class LinuxServices(util.TestCase):
    def test_the_stage_keeps_the_overlay_between_games(self):
        core = read("rust", "crates", "thimsy-stage", "src", "core", "stage_core.rs")
        self.assertRegex(core, r"enum GameState \{\s+Starting,\s+Running,\s+Ending,\s+Between,\s+Gone,\s+\}")
        self.assertIn("pub const EXIT_SWITCH_FAILED: i32 = 4;", core)
        stage = read("rust", "crates", "thimsy-stage", "src", "stage.rs")
        on_next = body(stage, "fn on_next(&mut self) {")
        # A `next` outside Between touches nothing of the running game.
        self.assertLess(on_next.index("if self.core.between() {"), on_next.index("read_launch("))
        self.assertIn("let goes = self.core.between() && ", on_next)
        self.assertLess(on_next.index("if goes {"), on_next.index("self.reset_game_pipes();"))

    def test_the_session_takes_next_and_writes_the_notice(self):
        modules = ("rust", "crates", "thimsy-session", "src", "modules")
        s = read(*modules, "launch.rs")
        self.assertIn('.verb("next")', s)
        notice = body(s, "fn launch_failed_notice(ctx: &Context, kind: &[u8]) {")
        # A program that is not on the card, or damaged, is said by name (core/programs.rs, is_trouble); a game is "".
        self.assertIn('let arg = if kind == b"app" || is_trouble(kind) { kind } else { b"" };', notice)
        self.assertIn('write_notice(ctx, "launch_failed", arg, ', notice)
        # The notice says which of the two did not start. After a failed switch that is the kind the Launcher
        # wrote (NanoLaunchGuard.h), or with none written (Nano went before it could) the launch's own; a
        # program that ended by itself is the launch's own kind, whatever the key says.
        named = body(s, "fn failed_kind(ctx: &Context, kind: &[u8]) -> Vec<u8> {")
        self.assertIn("get(ctx, LAUNCH_NEXT_KIND_KEY)", named)
        self.assertIn("if named.is_empty() { kind.into() } else { named }", named)
        self.assertRegex(read(*modules, "launch", "end.rs"),
                         r"if ended\.switch_failed \{\s*launch_failed_notice\(ctx, &failed_kind\(ctx, &ended\.spec\.kind\)\);"
                         r"\s*\} else if ended\.end\.did_not_start\(\) \{\s*launch_failed_notice\(ctx, &ended\.spec\.kind\);")

    def test_padd_reads_the_profiles_once_per_game(self):
        s = read("linux", "src", "thimsy-padd", "src", "core", "Router.cpp")
        follow = body(s, "void Router::followGame() {")
        # The launch stays the stage's; the profiles are read again for a switch's next game.
        self.assertIn('const std::string launch = !stagePid.empty() ? "stage " + stagePid', follow)
        self.assertIn("gamePid != profilesGame_", follow)
