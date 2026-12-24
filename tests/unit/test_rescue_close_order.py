"""The rescue's Close watches for the overlay's recovery from the heartbeat taken before the kill
(Thimsy Linux's DECISIONS.md CU-W40-A5-2; the owner's answer of 2026-12-11 to open it for nano-144).
Killing the game frees its GPU context, so the overlay can draw again before terminate() returns; a
snapshot taken after the kill could count that frame, which then never reads as the recovery, and
the overlay is restarted 5 s later for nothing. RescueE2E.ADisplayStuckInABufferCallStillTakesTheClose
failed about one run in two on linux-next before the change.

The source is what patches/thimsy/0001-thimsy.patch leaves in NanoRescueCore.cpp.
"""
from tests import util
from tests.unit import test_screen_arrangement as arrangement

REL_CORE = "frameworks/base/cmds/gammaos-nano/NanoRescueCore.cpp"


class RescueCloseOrder(util.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(arrangement.PATCH, encoding="utf-8") as f:
            cls.post = arrangement.section_post(f.read(), REL_CORE)

    def do_close(self):
        return arrangement.block(self.post, "void Core::doClose() {", "mShown = false;")

    def test_the_heartbeat_is_taken_before_the_kill(self):
        body = self.do_close()
        snap = body.index("const nanorescue::Snapshot hb = mEnv.heartbeat();")
        self.assertLess(snap, body.index("mActions.terminate(f, mNativePid);"))
        self.assertLess(snap, body.index("mActions.killDirect(f, mNativePid)"))
        self.assertEqual(body.count("mEnv.heartbeat()"), 1)

    def test_the_recovery_starts_from_that_heartbeat(self):
        body = self.do_close()
        self.assertLess(body.index("mActions.terminate(f, mNativePid);"), body.index("mRecoverFrame = hb.frameSeq;"))
        for line in ("mRecoverProgress = hb.progressSeq;", "mRecoverPid = hb.pid;"):
            self.assertIn(line, body)
