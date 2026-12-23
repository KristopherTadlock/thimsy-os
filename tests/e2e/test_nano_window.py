"""The Android app's window going away and coming back (docs/android-launcher/05-window-surface.md), against
nano-headless with the app's features in its jail.

The test plays the system's part through the host's control lines (nano/platform/host/Window.cpp): it takes
the window away, gives it back at the same or another size, and says that the graphics chip lost the context.
In each kind of screen:
  - Nano lets go of the window in time and draws nothing while it has none;
  - it draws again afterwards, at the new size, on the same screen as before;
  - it uses no GL object of the context that went (the GL stub counts that), or, with a real GL
    (HEADLESS_GL=system, Mesa's software renderer), the picture is the one a fresh start gives at that size.

THIMSY_NANO_WINDOW_HEADLESS names the nano-headless to test; without it everything here but the picture
comparison's own test skips. THIMSY_NANO_WINDOW_GL=system says it was linked with a real GL.
THIMSY_NANO_WINDOW_OUT keeps the pictures.
"""
from __future__ import annotations

import json
import os
import shutil
import time
import unittest

from tests import util
from tests.e2e import nano_scenario
from tests.e2e.nano_jail import Jail

BINARY = os.environ.get("THIMSY_NANO_WINDOW_HEADLESS", "")
REAL_GL = os.environ.get("THIMSY_NANO_WINDOW_GL") == "system"
OUT = os.environ.get("THIMSY_NANO_WINDOW_OUT", "")
POSIX = os.name == "posix"

FIRST, SECOND, UPRIGHT = (1280, 720), (960, 720), (720, 1280)
# The background's waves and the clock would make two pictures of one screen differ.
STILL = {"persist.gammaos.nano.ps3xmb.wave": "0", "persist.gammaos.nano.ps3xmb.wave_explicit": "1"}
XMB = dict(STILL, **{"persist.gammaos.nano.ndstheme": "0"})
GAMES = {"/storage/1234-ABCD/ROMs/snes/Test Game.sfc": "not a real ROM\n",
         "/storage/1234-ABCD/ROMs/snes/Another Game.sfc": "not a real ROM\n"}
TO_SETTINGS = ["DPAD_LEFT"] * 4
# Each kind of screen: the properties Nano starts with, and the keys that lead there.
SCREENS = {
    "home": (XMB, []),
    "game list": (XMB, ["DPAD_DOWN", "A"]),
    "game options": (XMB, ["DPAD_DOWN", "A", "Y"]),
    "settings list": (XMB, TO_SETTINGS + ["DPAD_UP", "DPAD_UP", "DPAD_UP", "A"]),
    "dialog": (XMB, TO_SETTINGS + ["DPAD_UP", "DPAD_UP", "DPAD_UP", "A"] + ["DPAD_UP"] * 4 + ["A"]),
    "keyboard": (XMB, ["DPAD_DOWN", "A", "Y", "DPAD_DOWN", "A"]),
    "music": (XMB, ["DPAD_LEFT", "DPAD_LEFT"]),
    "photos": (XMB, ["DPAD_LEFT", "DPAD_LEFT", "DPAD_LEFT"]),
    "videos": (XMB, ["DPAD_LEFT"]),
    "DSi menu": (dict(STILL, **{"persist.gammaos.nano.ndstheme": "1"}), []),
    "Minima": (dict(STILL, **{"persist.gammaos.nano.ndstheme": "2"}), []),
    "ES-DE theme": (dict(STILL, **{"persist.gammaos.nano.ndstheme": "3"}), []),
    "setup": (dict(XMB, **{"persist.gammaos.nano.setup_done": "0"}), []),
}


def read_ppm(path):
    """(width, height, the pixels' bytes) of a binary PPM."""
    with open(path, "rb") as f:
        head, size, depth, data = f.read().split(b"\n", 3)
    w, h = (int(x) for x in size.split())
    if head != b"P6" or depth != b"255" or len(data) != w * h * 3:
        raise ValueError("%s is not the picture nano-headless writes" % path)
    return w, h, data


def difference(a, b, cell=16):
    """How much of two pictures of one size differs: the share of cells whose mean colour is more than 24 of
    255 apart. Cells, not pixels: a glyph drawn half a pixel off is the same picture."""
    if a[:2] != b[:2]:
        raise ValueError("pictures of %dx%d and %dx%d" % (a[0], a[1], b[0], b[1]))
    w, h = a[:2]
    bad = cells = 0
    for y in range(0, h - cell + 1, cell):
        for x in range(0, w - cell + 1, cell):
            cells += 1
            for c in range(3):
                sums = [0, 0]
                for i, data in enumerate((a[2], b[2])):
                    for row in range(y, y + cell, 4):
                        at = (row * w + x) * 3 + c
                        sums[i] += sum(data[at:at + cell * 3:3])
                if abs(sums[0] - sums[1]) > 24 * cell * (cell // 4):
                    bad += 1
                    break
    return bad / cells


class Pictures(util.TestCase):
    """The comparison itself."""

    @staticmethod
    def of(colour, square=None):
        data = bytearray(bytes(colour) * (64 * 64))
        if square:
            for y in range(16):
                data[(y * 64) * 3:(y * 64 + 16) * 3] = bytes(square) * 16
        return 64, 64, bytes(data)

    def test_difference(self):
        self.assertEqual(difference(self.of((10, 20, 30)), self.of((10, 20, 30))), 0)
        self.assertEqual(difference(self.of((10, 20, 30)), self.of((30, 20, 30))), 0)
        self.assertEqual(difference(self.of((10, 20, 30)), self.of((10, 20, 200))), 1)
        self.assertEqual(difference(self.of((0, 0, 0)), self.of((0, 0, 0), (255, 255, 255))), 1 / 16)
        with self.assertRaises(ValueError):
            difference((8, 8, b""), (16, 8, b""))


@util.slow
@unittest.skipUnless(POSIX and BINARY, "THIMSY_NANO_WINDOW_HEADLESS names no nano-headless")
class NanoWindow(util.TestCase):
    def setUp(self):
        super().setUp()
        self.assertTrue(os.path.isfile(BINARY), BINARY)
        self.assertTrue(Jail.available(), "unprivileged user namespaces are not available")

    # -- one run of Nano

    def begin(self, name, props, size=FIRST):
        boot = {"boot": {"props": props, "files": GAMES,
                         "display": {"width": size[0], "height": size[1], "refresh_hz": 60}}}
        env = {"EGL_PLATFORM": "surfaceless", "LIBGL_ALWAYS_SOFTWARE": "1",
               "MESA_SHADER_CACHE_DISABLE": "true"} if REAL_GL else {}
        run = nano_scenario.HeadlessRun(BINARY, nano_scenario.parse(json.dumps(boot), name), self.path(name),
                                        assets=os.environ.get("THIMSY_NANO_ASSETS") or None,
                                        fonts=os.environ.get("THIMSY_NANO_FONTS") or None, env=env, app=True)
        run.prepare()
        run.start()
        run.wait_for(lambda: run.presents() >= 5, 120000, name + ": the first frames")
        time.sleep(3)   # the storage is found, the games are listed
        return run

    def frames(self, run, n=10, seconds=1.0):
        """Waits until the screen has settled: `n` more frames, and `seconds`."""
        target = run.presents() + n
        run.wait_for(lambda: run.presents() >= target, 60000, "%d more frames" % n)
        time.sleep(seconds)

    def keys(self, run, keys):
        for key in keys:
            run.press(nano_scenario.key_code(key), 120, None)
            self.frames(run, 4, 0.3)
        self.frames(run)

    def windows(self, run, op):
        run.events.poll()
        return [e for e in run.events.since_start() if e.get("ev") == "window" and e.get("op") == op]

    def answer(self, run, line, op, ms=60000):
        """Sends a control line and waits for the next "window" event `op`."""
        before = len(self.windows(run, op))
        run.fifos.control(line)
        run.wait_for(lambda: len(self.windows(run, op)) > before, ms, "%s after \"%s\"" % (op, line))
        return self.windows(run, op)[-1]

    def lose(self, run):
        """Takes the window away: Nano lets go of it in time and shows nothing more."""
        lost = self.answer(run, "window lost", "lost")
        self.assertTrue(lost["let_go"], lost)
        self.assertLess(lost["ms"], 3000, "the app's main thread waits this long at most")
        run.events.poll()
        shown = run.presents()
        time.sleep(0.5)
        run.events.poll()
        self.assertEqual(run.presents(), shown, "frames were drawn with no window")

    def give(self, run, size):
        opened = self.answer(run, "window back %d %d" % size, "open")
        self.assertEqual((opened["w"], opened["h"]), size)
        self.frames(run)
        last = [e for e in run.events.since_start() if e.get("ev") == "present"][-1]
        self.assertEqual((last["w"], last["h"]), size)

    def count(self, run):
        n = self.answer(run, "window count", "count")
        self.assertEqual(n["stale"], 0, "objects of a context that is gone were used (glstub's lines in the log)")
        return n

    def picture(self, run, name):
        if not REAL_GL:
            return None
        file = "%s.ppm" % name.replace(" ", "-")
        before = len([e for e in run.events.since_start() if e.get("ev") == "capture"])
        run.fifos.control("capture %s/%s" % (nano_scenario.HEADLESS_DIR, file))
        run.wait_for(lambda: len([e for e in run.events.since_start() if e.get("ev") == "capture"]) > before,
                     60000, "the picture " + name)
        path = run.layout.path(nano_scenario.HEADLESS_DIR + "/" + file)
        if OUT:
            os.makedirs(OUT, exist_ok=True)
            shutil.copy(path, os.path.join(OUT, file))
        return read_ppm(path)

    def same(self, a, b, what):
        """Two pictures of one screen: the same but for a clock's minute or a moving highlight."""
        if a is None:
            return
        share = difference(a, b)
        print("  %-44s %.2f %% of the picture differs" % (what, share * 100), flush=True)
        self.assertGreater(len(set(b[2])), 8, what + ": an empty picture")
        self.assertLess(share, 0.04, what)

    def end(self, run):
        try:
            run.stop()
            run.check_exits()
            run.check_outside()
        except nano_scenario.ScenarioFailure as e:
            raise AssertionError("%s\n%s" % (e, run.context()))

    def playing(self, run, steps):
        """Runs `steps`; a failure says what Nano did last."""
        try:
            steps()
            self.end(run)
        except (nano_scenario.ScenarioFailure, AssertionError) as e:
            raise AssertionError("%s\n%s" % (e, run.context()))
        finally:
            run.stop()

    # -- the tests

    def test_the_first_window(self):
        """Nano starts on the window it was given, says the boot is over at its first frame, and ends well."""
        run = self.begin("start", XMB)

        def steps():
            self.assertEqual([(e["w"], e["h"]) for e in self.windows(run, "open")], [FIRST])
            run.wait_for(lambda: run.prop_now("sys.boot_completed") == "1", 5000, "sys.boot_completed")
            self.assertEqual(run.prop_now("sys.gammaos.nano.drm_active") or "0", "0")
            self.count(run)
        self.playing(run, steps)

    def test_loss_and_return_in_each_kind_of_screen(self):
        for screen, (props, keys) in SCREENS.items():
            with self.subTest(screen=screen):
                name = screen.replace(" ", "-")
                run = self.begin(name, props)
                pictures = {}

                def steps():
                    self.keys(run, keys)
                    before = self.picture(run, name + " 1 before")
                    self.lose(run)
                    self.give(run, FIRST)
                    self.same(before, self.picture(run, name + " 2 same size"), screen + ": back at the same size")
                    self.answer(run, "context lost", "open")
                    self.frames(run)
                    self.same(before, self.picture(run, name + " 3 context lost"), screen + ": the context lost")
                    self.count(run)
                    self.lose(run)
                    self.give(run, SECOND)
                    pictures[SECOND] = self.picture(run, name + " 4 960x720")
                    self.count(run)
                    self.give(run, UPRIGHT)   # turned without going away
                    pictures[UPRIGHT] = self.picture(run, name + " 6 720x1280")
                    self.lose(run)
                    self.give(run, FIRST)
                    self.same(before, self.picture(run, name + " 8 first size"), screen + ": back at the first size")
                    self.count(run)
                self.playing(run, steps)
                if not REAL_GL:
                    continue
                for n, size in ((5, SECOND), (7, UPRIGHT)):
                    fresh = self.begin("%s-%dx%d" % (name, size[0], size[1]), props, size)

                    def compare():
                        self.keys(fresh, keys)
                        self.same(pictures[size], self.picture(fresh, "%s %d fresh %dx%d" % (name, n, *size)),
                                  "%s: at %dx%d as from a fresh start" % (screen, *size))
                    self.playing(fresh, compare)

    def test_two_screens_are_not_the_same_picture(self):
        """The comparison above can tell screens apart: the home and a settings list."""
        if not REAL_GL:
            self.skipTest("the GL stub draws nothing")
        run = self.begin("two", XMB)

        def steps():
            home = self.picture(run, "two home")
            self.keys(run, SCREENS["settings list"][1])
            share = difference(home, self.picture(run, "two settings"))
            print("  %-44s %.2f %% of the picture differs" % ("two screens", share * 100), flush=True)
            self.assertGreater(share, 0.04)
        self.playing(run, steps)

    def test_the_window_goes_twice_and_the_context_with_it(self):
        """What a phone does when it is locked in another app: the context goes while there is no window."""
        run = self.begin("both", XMB)

        def steps():
            self.lose(run)
            run.fifos.control("context lost")
            time.sleep(0.2)
            self.give(run, SECOND)
            self.count(run)
            for size in (FIRST, SECOND, FIRST):   # sizes in a row, faster than Nano takes them
                run.fifos.control("window back %d %d" % size)
            self.frames(run, 20)
            last = [e for e in run.events.since_start() if e.get("ev") == "present"][-1]
            self.assertEqual((last["w"], last["h"]), FIRST)
            self.count(run)
        self.playing(run, steps)

    def test_quit_without_a_window(self):
        """The app is closed while Nano has no window: it ends, and does not wait for one."""
        run = self.begin("quit", XMB)

        def steps():
            self.lose(run)
            run.quit_sent = True
            run.fifos.control("quit")
            run.wait_for(lambda: not run.running(), 20000, "the end")
        self.playing(run, steps)

    def test_a_hundred_context_losses(self):
        """The objects and the memory after 100 losses are those after 20."""
        if REAL_GL:
            self.skipTest("counted with the GL stub")
        run = self.begin("hundred", XMB)

        def steps():
            self.keys(run, SCREENS["game list"][1])
            at = {}
            for i in range(1, 101):
                self.answer(run, "context lost", "open")
                self.frames(run, 3, 0)
                if i in (1, 20, 60, 100):
                    self.frames(run, 10, 2)
                    at[i] = self.count(run)
                    print("  after %3d context losses: %d GL objects, %d KiB allocated"
                          % (i, at[i]["objects"], at[i]["heap"] // 1024), flush=True)
            self.assertGreater(at[20]["objects"], 20)
            self.assertLessEqual(abs(at[100]["objects"] - at[20]["objects"]), 4)
            self.assertLess(at[100]["heap"] - at[20]["heap"], 1 << 20)
        self.playing(run, steps)


if __name__ == "__main__":
    unittest.main()
