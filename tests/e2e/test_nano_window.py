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
# A small ES-DE theme of the parts themes are made of: a colour, a drawing, a text, a list of systems and of games.
THEME = "/data/user/0/org.thimsy.launcher/files/nano_esde_themes/window-es-de/"
FILES = dict(GAMES, **{
    THEME + "capabilities.xml": "<themeCapabilities><themeName>Window</themeName></themeCapabilities>",
    THEME + "logo.svg": '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50"><rect width="100" height="50" '
                        'fill="#2080c0"/><circle cx="50" cy="25" r="20" fill="#ffcc00"/></svg>',
    THEME + "theme.xml": """<theme>
 <view name="system, gamelist">
  <image name="back"><path>./logo.svg</path><pos>0 0</pos><size>1 1</size><color>306040FF</color><zIndex>0</zIndex></image>
  <image name="logo"><path>./logo.svg</path><pos>0.1 0.1</pos><size>0.3 0.3</size><zIndex>10</zIndex></image>
  <text name="title"><text>A theme on a window</text><pos>0.5 0.1</pos><size>0.4 0.1</size><fontSize>0.06</fontSize>
   <color>FFFFFFFF</color><zIndex>20</zIndex></text>
 </view>
 <view name="system"><carousel name="systems"><pos>0 0.5</pos><size>1 0.3</size><color>202020FF</color>
  <textColor>FFFFFFFF</textColor><fontSize>0.08</fontSize><zIndex>30</zIndex></carousel></view>
 <view name="gamelist"><textlist name="games"><pos>0.1 0.45</pos><size>0.8 0.5</size><primaryColor>FFFFFFFF</primaryColor>
  <selectedColor>FFCC00FF</selectedColor><fontSize>0.05</fontSize><zIndex>30</zIndex></textlist></view>
</theme>""",
})
ESDE = dict(STILL, **{"persist.gammaos.nano.ndstheme": "3", "persist.gammaos.nano.esde.themeset": "window-es-de"})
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
    "ES-DE theme": (ESDE, []),
    "ES-DE games": (ESDE, ["A"]),
    "setup": (dict(XMB, **{"persist.gammaos.nano.setup_done": "0"}), []),
}
# Its background never stands still, so its pictures are only kept to be looked at.
MOVING = {"setup"}


def read_ppm(path):
    """(width, height, the pixels' bytes) of a binary PPM."""
    with open(path, "rb") as f:
        head, size, depth, data = f.read().split(b"\n", 3)
    w, h = (int(x) for x in size.split())
    if head != b"P6" or depth != b"255" or len(data) != w * h * 3:
        raise ValueError("%s is not the picture nano-headless writes" % path)
    return w, h, data


def difference(a, b, cell=8):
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
                    for row in range(y, y + cell, 2):
                        at = (row * w + x) * 3 + c
                        sums[i] += sum(data[at:at + cell * 3:3])
                if abs(sums[0] - sums[1]) > 24 * cell * (cell // 2):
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


class NanoRuns(util.TestCase):
    """What the tests of a running Nano share (test_nano_stays.py's too)."""

    def setUp(self):
        super().setUp()
        self.assertTrue(os.path.isfile(BINARY), BINARY)
        self.assertTrue(Jail.available(), "unprivileged user namespaces are not available")
        self.differ = []

    # -- one run of Nano

    def compared(self):
        """Fails with every picture that was not the same, not only the first."""
        differ, self.differ = self.differ, []
        self.assertEqual(differ, [])

    def begin(self, name, props, size=FIRST, env=None, files=None, extra=None):
        """`files` and `extra`: more files, and more of the boot step."""
        boot = {"boot": dict({"props": props, "files": dict(FILES, **(files or {})),
                              "display": {"width": size[0], "height": size[1], "refresh_hz": 60}}, **(extra or {}))}
        gl = {"EGL_PLATFORM": "surfaceless", "LIBGL_ALWAYS_SOFTWARE": "1",
              "MESA_SHADER_CACHE_DISABLE": "true"} if REAL_GL else {}
        env = dict(env or {}, **gl)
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
        """Two pictures of one screen: the same but for a digit of the clock (a line of text is over 0.5 %)."""
        if a is None:
            return
        share = difference(a, b)
        print("  %-44s %.2f %% of the picture differs" % (what, share * 100), flush=True)
        self.assertGreater(len(set(b[2])), 8, what + ": an empty picture")
        if what.split(":")[0] not in MOVING:
            self.differ += [] if share < 0.001 else ["%s: %.2f %%" % (what, share * 100)]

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


@util.slow
@unittest.skipUnless(POSIX and BINARY, "THIMSY_NANO_WINDOW_HEADLESS names no nano-headless")
class NanoWindow(NanoRuns):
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
                for n, size in ((5, SECOND), (7, UPRIGHT)) if REAL_GL else ():
                    fresh = self.begin("%s-%dx%d" % (name, size[0], size[1]), props, size)

                    def compare():
                        self.keys(fresh, keys)
                        self.same(pictures[size], self.picture(fresh, "%s %d fresh %dx%d" % (name, n, *size)),
                                  "%s: at %dx%d as from a fresh start" % (screen, *size))
                    self.playing(fresh, compare)
                self.compared()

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
            self.assertGreater(share, 0.02)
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
        # The sanitizer keeps what is freed for a while; with less of that the size of the process says more.
        run = self.begin("hundred", XMB, env={"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1:handle_abort=1:"
                                                              "quarantine_size_mb=1:thread_local_quarantine_size_kb=64"})

        def resident():
            with open("/proc/%d/status" % run.jail.descendants(run.proc.pid)[-1], encoding="utf-8") as f:
                return int(next(line for line in f if line.startswith("VmRSS:")).split()[1])

        def steps():
            self.keys(run, SCREENS["game list"][1])
            at = {}
            for i in range(1, 101):
                self.answer(run, "context lost", "open")
                self.frames(run, 3, 0)
                if i in (1, 20, 60, 100):
                    self.frames(run, 10, 2)
                    at[i] = dict(self.count(run), resident=resident())
                    print("  after %3d context losses: %d GL objects, %d bytes allocated, %d KiB resident"
                          % (i, at[i]["objects"], at[i]["heap"], at[i]["resident"]), flush=True)
            self.assertGreater(at[20]["objects"], 20)
            self.assertLessEqual(abs(at[100]["objects"] - at[20]["objects"]), 4)
            self.assertLess(at[100]["heap"] - at[20]["heap"], 1 << 20)
            self.assertLess(at[100]["resident"] - at[20]["resident"], 8 << 10)
        self.playing(run, steps)


if __name__ == "__main__":
    unittest.main()
