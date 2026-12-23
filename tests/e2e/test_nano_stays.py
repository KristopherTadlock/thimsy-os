"""Nano stays open behind a game it started (docs/android-launcher/06-stay-open.md), against nano-headless with
the app's features in its jail.

The test plays the system's and the game's part: the control lines "app away", "window lost", "window back" and
"app front" are what Android does when a game comes in front of the launcher and goes again, and the fake
launcher (nano/platform/host/FakeLauncher.h) says whether the game started and whether it still runs.

The environment is test_nano_window.py's, whose window, picture and counting helpers these tests use.
"""
from __future__ import annotations

import os
import shutil
import time
import unittest

from tests import util
from tests.e2e import nano_scenario
from tests.e2e import test_nano_window as window

RECENT = nano_scenario.APP_DIR + "/files/nano_xmb_recent.list"
SNES = "/storage/1234-ABCD/ROMs/snes/"
PLAYED = {RECENT: "#nano-recent v2\n%sTest Game.sfc\tsnes9x_libretro_android.so\t\t\tTest Game\tSNES\tsnes\n" % SNES}
# Without the sanitizers, which keep freed memory: only then does the size of the process say something.
PLAIN = os.environ.get("THIMSY_NANO_WINDOW_PLAIN") == "1"
EMULATORS = {"cores": ["snes9x_libretro_android.so"]}
TO_SECOND_GAME = ["DPAD_DOWN", "A", "DPAD_DOWN"]   # the home's Game column, its system, the second game
# Each theme: its properties, the keys to a game, and what starts it.
THEMES = {
    "home": (window.XMB, TO_SECOND_GAME, "A"),
    "DSi menu": (window.SCREENS["DSi menu"][0], ["A", "DPAD_RIGHT", "A", "DPAD_RIGHT"], "tap"),
    "Minima": (window.SCREENS["Minima"][0], ["A", "DPAD_DOWN", "A", "DPAD_DOWN"], "A"),
    "ES-DE theme": (window.ESDE, ["A"], "A"),
}
TOUCH = {"node": "event1", "name": "Touchscreen", "bus": 24, "keys": ["BTN_TOUCH"], "props": [1], "abs": [
    {"code": "MT_SLOT", "min": 0, "max": 9}, {"code": "MT_POSITION_X", "min": 0, "max": 1279},
    {"code": "MT_POSITION_Y", "min": 0, "max": 719}, {"code": "MT_TRACKING_ID", "min": 0, "max": 65535}]}


@util.slow
@unittest.skipUnless(window.POSIX and window.BINARY, "THIMSY_NANO_WINDOW_HEADLESS names no nano-headless")
class NanoStays(window.NanoRuns):

    def begin(self, name, props=window.XMB, size=window.FIRST, env=None, files=None, extra=None):
        return super().begin("stays-" + name, props, size, env, files, dict({"emulators": EMULATORS}, **(extra or {})))

    def of(self, run, kind):
        run.events.poll()
        return [e for e in run.events.since_start() if e.get("ev") == kind]

    def tap(self, run):
        """A finger on the card in the middle: the DSi menu starts games by touch only."""
        for down in ([["ABS", "MT_SLOT", 0], ["ABS", "MT_TRACKING_ID", 1], ["ABS", "MT_POSITION_X", 640],
                      ["ABS", "MT_POSITION_Y", 440], ["KEY", "BTN_TOUCH", 1], ["SYN", "REPORT", 0]],
                     [["ABS", "MT_TRACKING_ID", -1], ["KEY", "BTN_TOUCH", 0], ["SYN", "REPORT", 0]]):
            run.fifos.write("event1", nano_scenario.raw_events(nano_scenario.event_items(down)))
            time.sleep(0.2)

    def start_game(self, run, launches=True, how="A"):
        """The chosen game is started, and Nano has let the window go."""
        before = len(self.of(run, "launch"))
        if how == "tap":
            self.tap(run)
        else:
            run.press(nano_scenario.key_code("A"), 80, None)
        if launches:
            run.wait_for(lambda: len(self.of(run, "launch")) > before, 20000, "the launch")
            self.stands_still(run)

    def stands_still(self, run):
        """Nano stops drawing by itself, before the system takes the window."""
        end = time.monotonic() + 15
        while time.monotonic() < end:
            run.events.poll()
            shown = run.presents()
            time.sleep(1)
            run.events.poll()
            if run.presents() == shown and run.prop_now("sys.gammaos.nano.menu_active") == "0":
                return
        self.fail("Nano still draws with a game started")

    def away(self, run):
        self.answer_app(run, "away")
        self.lose(run)

    def answer_app(self, run, op):
        before = len(self.of(run, "app"))
        run.fifos.control("app " + op)
        run.wait_for(lambda: len(self.of(run, "app")) > before, 5000, "app " + op)

    def back(self, run, size=window.FIRST):
        run.fifos.control("window back %d %d" % size)
        self.answer_app(run, "front")
        run.wait_for(lambda: run.prop_now("sys.gammaos.nano.menu_active") == "1", 20000, "the menu to be back")
        self.frames(run, 10, 1.5)
        self.assertTrue(run.running())

    def played(self, run):
        """The names of the games in Recently Played, as they are on disk."""
        with open(run.layout.resolve(RECENT), encoding="utf-8") as f:
            return [os.path.basename(x.split("\t")[0]) for x in f.read().splitlines()[1:]]

    def rom(self, run):
        return os.path.basename(self.of(run, "launch")[-1]["rom"])

    # -- the tests

    def test_launch_and_return_in_each_theme(self):
        """The menu comes back at its place, with the same game chosen: A starts it again."""
        for theme, (props, keys, how) in THEMES.items():
            with self.subTest(theme=theme):
                name = theme.replace(" ", "-")
                # The home shows Recently Played beside the list once a game was played: here from the start.
                run = self.begin(name, props, files=PLAYED if theme == "home" else None,
                                 extra={"devices": [nano_scenario.DEFAULT_PAD, TOUCH]})

                def steps():
                    self.keys(run, keys)
                    before = self.picture(run, "stays " + name + " 1 before")
                    self.start_game(run, how=how)
                    first = self.rom(run)
                    self.away(run)
                    self.back(run)
                    self.same(before, self.picture(run, "stays " + name + " 2 back"), theme + ": back from a game")
                    self.count(run)
                    time.sleep(3)   # the launcher takes the same launch within 3 s for one
                    self.start_game(run, how=how)
                    self.assertEqual(self.rom(run), first)
                    self.away(run)
                    self.back(run)
                self.playing(run, steps)
                self.compared()

    def test_recently_played_after_the_return(self):
        """The launch changed the list on disk; the menu shows that list, with the game still chosen."""
        recent = "#nano-recent v2\n" + "".join("%s%s Game.sfc\tsnes9x_libretro_android.so\t\t\t%s Game\tSNES\tsnes\n"
                                               % (SNES, n, n) for n in ("Test", "Another"))
        run = self.begin("recent", files={RECENT: recent})

        def steps():
            self.keys(run, ["A", "DPAD_DOWN"])
            self.start_game(run)
            self.assertEqual(self.rom(run), "Another Game.sfc")
            self.assertEqual(self.played(run), ["Another Game.sfc", "Test Game.sfc"])
            self.away(run)
            self.back(run)
            self.start_game(run)   # the game played is first now, and the cursor went with it
            self.assertEqual(self.rom(run), "Another Game.sfc")
            self.away(run)
            self.back(run)
            self.keys(run, ["DPAD_DOWN"])
            self.start_game(run)
            self.assertEqual(self.rom(run), "Test Game.sfc")
            self.away(run)
            self.back(run)
        self.playing(run, steps)

    def test_a_launch_that_fails(self):
        """Nano stays where it is, says why, and starts the next one."""
        run = self.begin("fails")

        def steps():
            self.keys(run, TO_SECOND_GAME)
            before = self.picture(run, "stays fails 1 before")
            run.layout.write_props({"sys.thimsy.host.launch_error": "The emulator is not installed."})
            self.start_game(run, launches=False)
            wrote = {"key": "service.bootanim.nano_retroarch", "value": "1"}
            run.wait_for(lambda: any(wrote.items() <= e.items() for e in self.of(run, "prop")), 20000, "the start")
            run.wait_for(lambda: run.prop_now("sys.gammaos.nano.drop_input") == "0", 5000, "its end")
            self.frames(run, 5, 0.2)
            said = self.picture(run, "stays fails 2 the message")
            if before is not None:
                self.assertGreater(window.difference(before, said), 0.002, "no message is shown")
            self.assertEqual(self.of(run, "launch"), [])
            self.assertEqual(run.prop_now("sys.gammaos.nano.menu_active"), "1")
            self.frames(run, 190)   # the message goes by itself, after 180 frames (showXmbMessage)
            self.same(before, self.picture(run, "stays fails 3 after"), "home: after the message")
            run.layout.write_props({"sys.thimsy.host.launch_error": ""})
            self.start_game(run)
            self.away(run)
            self.back(run)
        self.playing(run, steps)
        self.compared()

    def test_nothing_comes_in_front(self):
        """The start was accepted, but no game ever showed: after ten seconds the menu is back."""
        run = self.begin("nothing")

        def steps():
            self.keys(run, TO_SECOND_GAME)
            self.start_game(run)
            run.wait_for(lambda: run.prop_now("sys.gammaos.nano.menu_active") == "1", 20000, "the menu to be back")
            self.frames(run)
            self.start_game(run)
            self.away(run)
            self.back(run)
        self.playing(run, steps)

    def test_resume(self):
        """While the game may still run, the Quick Menu's first row leads back to it, and then is gone."""
        run = self.begin("resume")

        def steps():
            to_quick_menu = ["DPAD_LEFT"] * 5
            self.keys(run, to_quick_menu)
            without = self.picture(run, "stays resume 1 no game")
            self.keys(run, ["DPAD_RIGHT"] * 5 + TO_SECOND_GAME)
            run.layout.write_props({"sys.thimsy.host.game_runs": "1"})
            self.start_game(run)
            self.away(run)
            self.back(run)
            self.assertEqual(self.of(run, "launch_resume"), [])
            self.keys(run, ["B"] + to_quick_menu + ["DPAD_UP"])   # the new row is above the one chosen
            with_row = self.picture(run, "stays resume 2 the row")
            if without is not None:
                self.assertGreater(window.difference(without, with_row), 0.001)
            launches = len(self.of(run, "launch"))
            run.press(nano_scenario.key_code("A"), 80, None)
            run.wait_for(lambda: self.of(run, "launch_resume"), 10000, "the game to come to the front")
            self.assertEqual(len(self.of(run, "launch")), launches, "the game was started again, not resumed")
            self.stands_still(run)
            self.away(run)
            run.layout.write_props({"sys.thimsy.host.game_runs": "0"})
            self.back(run)
            run.press(nano_scenario.key_code("A"), 80, None)   # the row is gone: A is another row's
            time.sleep(1)
            self.assertEqual(len(self.of(run, "launch_resume")), 1)
        self.playing(run, steps)

    def test_low_memory_while_away(self):
        """Every picture is given back at once and made again on the return."""
        run = self.begin("memory", files=PLAYED)

        def steps():
            self.keys(run, TO_SECOND_GAME)
            before = self.picture(run, "stays memory 1 before")
            full = self.count(run)
            self.start_game(run)
            self.away(run)
            for _ in range(2):   # said twice: nothing is given back twice
                self.answer_app(run, "low_memory")
                time.sleep(2)
            low = self.count(run)
            if not window.REAL_GL:
                self.assertGreater(full["objects"], 20)
                self.assertLess(low["objects"], full["objects"] / 10)
            self.back(run)
            self.same(before, self.picture(run, "stays memory 2 back"), "home: back after low memory")
            if not window.REAL_GL:
                self.assertGreater(self.count(run)["objects"], full["objects"] / 2)
            self.start_game(run)
            self.away(run)
            self.back(run, window.SECOND)   # and at another size
            self.count(run)
        self.playing(run, steps)
        self.compared()

    def test_card_removed_while_away(self):
        """Its games are gone when the game ends: the menu is still there, and they do not start."""
        run = self.begin("card")

        def steps():
            self.keys(run, TO_SECOND_GAME)
            self.start_game(run)
            self.away(run)
            shutil.rmtree(run.layout.resolve("/storage/1234-ABCD"))
            self.back(run)
            time.sleep(3)
            launches = len(self.of(run, "launch"))
            run.press(nano_scenario.key_code("A"), 80, None)
            time.sleep(3)
            self.assertEqual(len(self.of(run, "launch")), launches, "a game that is not there was started")
            self.frames(run)
            run.before = nano_scenario.writable_files(run.layout.root)   # the test took the card, not Nano
        self.playing(run, steps)

    def test_language_changed_while_away(self):
        run = self.begin("language")

        def steps():
            self.picture(run, "stays language 1 English")
            self.keys(run, TO_SECOND_GAME)
            self.start_game(run)
            self.away(run)
            run.layout.write_props({"persist.sys.locale": "de-DE"})
            self.back(run)
            self.keys(run, ["B", "DPAD_UP"])
            self.picture(run, "stays language 2 German")
        self.playing(run, steps)
        if not window.REAL_GL:
            return
        fresh = self.begin("language-fresh", dict(window.XMB, **{"persist.sys.locale": "de-DE"}))

        def compare():
            self.keys(fresh, TO_SECOND_GAME)
            self.start_game(fresh)
            self.away(fresh)
            self.back(fresh)
            self.keys(fresh, ["B", "DPAD_UP"])
            after = window.read_ppm(os.path.join(run.layout.path(nano_scenario.HEADLESS_DIR),
                                                 "stays-language-2-German.ppm"))
            self.same(after, self.picture(fresh, "stays language 3 German from the start"), "home: another language")
        self.playing(fresh, compare)
        self.compared()

    def test_quit_while_away(self):
        """The system ends the app while the game runs."""
        run = self.begin("quit")

        def steps():
            self.keys(run, TO_SECOND_GAME)
            self.start_game(run)
            self.away(run)
            run.quit_sent = True
            run.fifos.control("quit")
            run.wait_for(lambda: not run.running(), 20000, "the end")
        self.playing(run, steps)

    def test_a_hundred_games(self):
        """After 100 launches and returns the picture, the open files, the threads and the memory are what they
        were after the first."""
        run = self.begin("hundred", env={"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1:handle_abort=1:"
                                                         "quarantine_size_mb=1:thread_local_quarantine_size_kb=64"})
        rounds = 100

        def measure(i):
            self.frames(run, 10, 3)
            pid = run.jail.descendants(run.proc.pid)[-1]
            with open("/proc/%d/status" % pid, encoding="utf-8") as f:
                status = dict(line.split(":", 1) for line in f if ":" in line)
            files = sorted(os.readlink("/proc/%d/fd/%s" % (pid, n)) for n in os.listdir("/proc/%d/fd" % pid)
                           if os.path.islink("/proc/%d/fd/%s" % (pid, n)))
            m = dict(self.count(run), files=files, threads=int(status["Threads"]),
                     resident=int(status["VmRSS"].split()[0]))
            print("  after %3d games: %d files, %d threads, %d GL objects, %d bytes allocated, %d KiB resident"
                  % (i, len(files), m["threads"], m["objects"], m["heap"], m["resident"]), flush=True)
            return m

        def steps():
            self.keys(run, TO_SECOND_GAME)
            at, pictures = {}, {}
            for i in range(1, rounds + 1):
                self.start_quickly(run)
                if i in (1, 10, 50, rounds):
                    at[i] = measure(i)
                    pictures[i] = self.picture(run, "stays hundred %03d" % i)
            for i in (10, 50, rounds):
                self.same(pictures[1], pictures[i], "home: after %d games" % i)
            last, first = at[rounds], at[10]
            grown = []
            for what, limit in (("threads", 1), ("objects", 4), ("heap", 64 << 10 if not window.REAL_GL else 1 << 20),
                                ("resident", 1 << 10 if PLAIN else 1 << 30)):
                if last[what] - first[what] > limit:
                    grown.append("%s: %d, then %d" % (what, first[what], last[what]))
            if len(last["files"]) > len(at[1]["files"]):
                grown.append("files: %s, then %s" % (at[1]["files"], last["files"]))
            self.assertEqual(grown, [])
            self.assertEqual(len(self.of(run, "launch")), rounds)
        self.playing(run, steps)
        self.compared()

    def start_quickly(self, run):
        """One game, without the waits that only a reader of pictures needs."""
        launches = len(self.of(run, "launch"))
        for _ in range(3):   # the launcher takes the same launch within 3 s for one: then once more
            run.press(nano_scenario.key_code("A"), 80, None)
            run.wait_for(lambda: run.prop_now("sys.gammaos.nano.menu_active") == "0", 20000, "the game")
            self.answer_app(run, "away")
            self.answer(run, "window lost", "lost")
            run.fifos.control("window back %d %d" % window.FIRST)
            self.answer_app(run, "front")
            run.wait_for(lambda: run.prop_now("sys.gammaos.nano.menu_active") == "1", 20000, "the menu")
            self.frames(run, 5, 0)
            if len(self.of(run, "launch")) > launches:
                return
            time.sleep(3)
        self.fail("no launch in three tries")


if __name__ == "__main__":
    unittest.main()
