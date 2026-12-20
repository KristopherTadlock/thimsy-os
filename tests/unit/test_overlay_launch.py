# Parity item 4 wiring: shared sequence calls the seam; Linux never am-starts from the worker.
import pathlib, unittest
ROOT = pathlib.Path(__file__).resolve().parents[2]
def read(p): return (ROOT/p).read_text()
class OverlayLaunch(unittest.TestCase):
    def test_shared_calls_seam(self):
        s=read('nano/NanoMenuOverlay.cpp')
        self.assertIn('nanoseam::overlaylaunch::closeForSwitch',s)
        self.assertIn('nanoseam::overlaylaunch::start(pkg, finalCmd',s)
        self.assertIn('nanoseam::overlaylaunch::giveUp(pkg)',s)
        self.assertNotIn('system(finalCmd.c_str())',s)
        self.assertIn('overlaySwitchRefused(game)',s)
        self.assertIn('It is still running.',s)
    def test_firmware_unchanged(self):
        s=read('nano/platform/firmware/OverlayLaunch.cpp')
        self.assertIn('Closed::Shared',s); self.assertIn('system(amCmd.c_str())',s)
        self.assertIn('apps::forceStop(pkg)',s)
    def test_linux_seam(self):
        s=read('nano/platform/linux/OverlayLaunch.cpp')
        self.assertIn('"close keep"',s); self.assertIn('state=between',s)
        self.assertIn('switchFromHandshake',s); self.assertIn('"close now"',s)
        self.assertNotIn('am start',s)
    def test_stage_session_padd(self):
        self.assertIn('GameState::Between',read('linux/src/thimsy-stage/src/core/StageCore.h'))
        self.assertIn('kExitSwitchFailed = 4',read('linux/src/thimsy-stage/src/core/StageCore.h'))
        s=read('linux/src/thimsy-session/src/modules/Launch.cpp')
        self.assertIn('d.verb("next")',s); self.assertIn('launch_failed',s)
        self.assertIn('"stage " + stagePid + " game " + gamePid',read('linux/src/thimsy-padd/src/core/Router.cpp'))
    def test_banner(self):
        self.assertIn('"launch_failed"',read('nano/NanoMenuPrompt.cpp'))
if __name__=='__main__': unittest.main()
