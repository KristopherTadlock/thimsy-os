"""Nano takes a Bluetooth remote's buttons wherever its music can play, not only in pollInput.

The rules are NanoMediaKeys.h's (nano/test/unit/NanoMediaKeys_test.cpp). NanoMenu itself is in no unit
test, so where its loops call them is read here: a loop that stands still before pollInput and does not
take the button leaves it in the property, and it is carried out minutes later.
"""

import os
import re
import unittest

NANO = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "nano")


def code(name):
    """The file without its // comments."""
    with open(os.path.join(NANO, name), encoding="utf-8") as f:
        return re.sub(r"//[^\n]*|/\*run=\*/", "", f.read())


def between(text, start, end):
    at = text.index(start)
    return text[at:text.index(end, at)]


class TheRemotesButtons(unittest.TestCase):
    def setUp(self):
        self.sleep = between(code("NanoMenuInput.cpp"), "bool NanoMenu::enterDrmSleep(bool alreadyAsleep) {", "\n}\n")
        self.loop = between(self.sleep, "while (asleep) {", "\n    }\n")

    def test_the_sleep_loop_takes_them_while_music_plays(self):
        kept = between(self.loop, "if (keepAudio) {\n            if (mediaKeysTick())", "\n        }")
        self.assertIn("musicHold.button(", kept)
        self.assertEqual(1, self.loop.count("mediaKeysTick("))   # nothing new without music
        self.assertNotIn("mLastInputMs", kept)
        self.assertNotIn("asleep = false", kept)

    def test_a_station_is_kept_on_as_a_song_is(self):
        """A station has no song queue: it played on in a dock's sleep, and no button reached it."""
        self.assertIn("bool keepAudio = mpLoaded() && mMusicPlayer.isPlaying();", self.sleep)

    def test_where_the_framework_puts_the_screen_off_they_work_on_after_a_pause(self):
        loop = code("NanoMenu.cpp")
        self.assertEqual(2, loop.count("if (musicKeepsAwake(screenOff)) {"))   # the overlay, the home
        self.assertLess(loop.index("        pollInput();"), loop.index("if (musicKeepsAwake(screenOff)) {"))
        self.assertIn("mMediaKeyMs = android::uptimeMillis();", code("NanoMenuInput.cpp"))

    def test_one_pressed_in_the_real_sleep_is_dropped_at_the_wake(self):
        after = self.sleep[self.sleep.index(self.loop) + len(self.loop):]
        self.assertIn("if (!keepAudio) mediaKeysTick(false);", after)

    def test_the_overlay_parked_behind_an_app_takes_them_in_every_case(self):
        parked = between(code("NanoMenu.cpp"), "if (!mOverlayShown) {", "\n            }\n")
        tick = parked.index("mediaKeysTick();")
        self.assertIn("if (mpLoaded()", parked[parked.rindex("\n", 0, tick):tick])
        self.assertLess(tick, parked.index("continue;"))   # before the Control Center's branches

    def test_one_reader(self):
        """Two would each have their own serial and take the other's button."""
        readers = [n for n in sorted(os.listdir(NANO)) if n.endswith(".cpp")
                   and '__system_property_find("sys.gammaos.nano.media")' in code(n)]
        self.assertEqual(["NanoMenuMedia.cpp"], readers)


class AFilmIsUp(unittest.TestCase):
    """What each button does while a film opens, asks or plays is NanoMediaKeys.h filmButton's to say."""

    def test_the_remote_and_start_go_through_the_one_rule(self):
        dispatch = between(code("NanoMenuMedia.cpp"), "void NanoMenu::nanoMediaDispatch(", "\n}\n")
        self.assertIn("vidMediaButton(cmd);", dispatch)
        keys = code("NanoMenuInput.cpp")
        self.assertIn('else if (ev.value == 1 && mVidActive) vidMediaButton("playpause");', keys)
        for direct in ("vidStop(", "vidTogglePlay("):
            self.assertNotIn(direct, dispatch)
            self.assertNotIn(direct, keys)

    def test_a_film_that_starts_is_never_marked_stopped(self):
        """Its picture follows mVidPlaying alone, its sound mVidStopped too."""
        video = code("NanoMenuVideo.cpp")
        for start in ("void NanoMenu::vidAdoptOpen() {", "void NanoMenu::vidResumeConfirm() {"):
            self.assertIn("mVidStopped = false; mVidPlaying = true;", between(video, start, "\n}\n"))

    def test_back_reaches_a_player_over_a_screen_of_the_esde_menu(self):
        back = between(code("NanoMenuInput.cpp"), "if (!mSetupWizardActive && !playerUp && esdeMenuInContext())", "break; }")
        self.assertIn("esdeMenuExitAll();", back)


class AStationIsOpening(unittest.TestCase):
    """Play opens a stopped station again unless it is still opening (NanoMediaKeys.h playOpensAgain), so
    that mark must go where musicTick, a part of the XMB's render, does not run."""

    def test_the_tick_takes_the_mark_away_before_it_runs_the_button(self):
        tick = between(code("NanoMenuMedia.cpp"), "bool NanoMenu::mediaKeysTick(bool run) {", "\n}\n")
        self.assertLess(tick.index("if (mMpOpening && mpOpenDone()) mMpOpening = false;"),
                        tick.index("nanoMediaDispatch("))

    def test_a_pause_or_a_stop_while_it_connects_does_too(self):
        cmd = between(code("NanoMenuMusic.cpp"), "void NanoMenu::mpAudioCmd(", "\n}\n")
        drop = cmd.index("if (mMpIsRadio && (cmd == MpAudioCmd::Pause || cmd == MpAudioCmd::Stop)) mMpOpening = false;")
        self.assertLess(drop, cmd.index("playOpensAgain(mMpIsRadio, mMpOpening, opened,"))


class TheSongsFile(unittest.TestCase):
    def test_a_failed_write_leaves_no_old_file_for_the_new_number(self):
        media = code("NanoMenuMedia.cpp")
        write = between(media, "void NanoMenu::writeMediaMetaJson(", "\n}\n")
        self.assertRegex(write, r"replaceMeta\(\[&\] \{ return atomicfile::writeFile\(path, text\); \}, "
                                r"\[&\] \{ unlink\(path\); \}\)")
        worker = between(media, "void NanoMenu::mediaMetaWriter() {", "\n}\n")
        self.assertLess(worker.index("writeMediaMetaJson("), worker.index('"sys.gammaos.nano.media.meta"'))


if __name__ == "__main__":
    unittest.main()
