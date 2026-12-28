"""Settings > EQ on Android (REFACTORING-429): AudioFlinger's half, from the Thimsy patch.

ThimsyEqDsp.h is nano/GammaEqDsp.h byte for byte, the chain Linux's thimsy-eq compiles too; what it does to
a sound is tested there. ThimsyEq.h decides when it runs and converts the mixer's samples (host-tested here
with g++). Threads.cpp and FastMixer.cpp call it where the older chain was.
"""
import os
import shutil
import tempfile

from tests import util
from tests.unit import test_audioflinger_frozen as frozen
from tests.unit import test_nano_app_control as appcontrol
from tests.unit import test_nano_units as nano
from tests.unit import test_screen_arrangement as arrangement

AF = frozen.AF
FIXTURES = os.path.join(util.TESTS, "fixtures", "audioflinger")
THREADS = AF + "Threads.cpp"
FAST = AF + "fastpath/FastMixer.cpp"
# What the older chain was made of, in both files.
OLD = ("struct SpeakerPEQ {", "struct LowBandProtector {", "struct MidProtector {", "struct CrystalizerLite {",
       "struct StereoWidenerHB {", "getGlobalPreampLin() {", "getGlobalPostampLin() {")


class AudioFlingerEq(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def test_the_sound_is_nanos_file(self):
        with open(os.path.join(util.ROOT, "nano", "GammaEqDsp.h"), "rb") as f:
            want = f.read()
        got = arrangement.new_file(self.patch, AF + "ThimsyEqDsp.h")
        self.assertIsNotNone(got, "the patch doesn't create ThimsyEqDsp.h")
        self.assertTrue(got.encode("utf-8") == want,
                        "copy nano/GammaEqDsp.h to AudioFlinger's ThimsyEqDsp.h in 0001-frameworks-av.patch")

    def test_host_test(self):
        """The gate, each sample format, the fades, when settings are read, a sink that takes a part."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        work = tempfile.mkdtemp(prefix="thimsy-eq-")
        try:
            for name in ("ThimsyEq.h", "ThimsyEqDsp.h"):
                with open(os.path.join(work, name), "w", encoding="utf-8", newline="") as f:
                    f.write(arrangement.new_file(self.patch, AF + name))
            exe = os.path.join(work, "eq")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pthread",
                                    "-I", nano.GTEST, "-I", work, "-I", os.path.join(FIXTURES, "include"),
                                    os.path.join(FIXTURES, "ThimsyEq_test.cpp"), "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe]))
        finally:
            util.rmtree(work)
        self.assertRegex(proc.stdout, r"\n12 tests, 0 failed\n$")

    def test_the_older_chain_is_gone(self):
        for path in (THREADS, FAST):
            gone = frozen.removed(self.patch, path)
            for name in OLD:
                self.assertEqual(gone.count(name), 1, (path, name))

    def test_a_sound_passes_the_eq_once(self):
        """threadLoop_write has it where the thread writes to the HAL itself, not where a fast mixer
        follows; the fast mixer has it for every sound of its output."""
        new = appcontrol.added(self.patch, THREADS)
        self.assertEqual(new.count("thimsy::eqOfThisThread().process("), 2)
        self.assertIn("if (mNormalSink.get() == mOutputSink.get()) {\n"
                      "            thimsy::eqOfThisThread().process(",
                      arrangement.section_post(self.patch, THREADS))
        self.assertEqual(new.count("thimsy::eqOfThisThread().wrote(mBytesRemaining, bytesWritten);"), 1)
        fast = appcontrol.added(self.patch, FAST)
        self.assertEqual(fast.count("thimsy::eqOfThisThread().process("), 1)

    def test_a_silent_fast_buffer_is_cleared_again(self):
        """The fast mixer keeps a zeroed buffer for the next silent cycle. The EQ writes to it in place,
        so without this its tail came back as input each cycle and could swell to a hum."""
        self.assertIn("&& mMixerBufferState == ZEROED) {\n            mMixerBufferState = UNDEFINED;",
                      appcontrol.added(self.patch, FAST))
