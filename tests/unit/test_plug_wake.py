"""Wake on plug: a power source that keeps dropping out and coming back (a power bank or dock that
cuts out at a full battery's small current, a charger detected again as another type, Nano's USB-C
monitor try) wakes the screen once, not over and over (owner bug 2, 2026-11-29). Runs
GammaosPlugWakeCheck on the host, compiled from the files the Thimsy patch creates,
checks that PowerManagerService asks GammaosPlugWake before it wakes the screen for a plug change,
and that Nano's USB-C monitor try reads what it needs to leave a charger alone while the Cube is
asleep or its battery full.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

REL_JAVA = "frameworks/base/services/core/java/com/android/server/power/GammaosPlugWake.java"
REL_CHECK = "frameworks/base/cmds/gammaos-nano/test/java/GammaosPlugWakeCheck.java"
REL_PMS = "frameworks/base/services/core/java/com/android/server/power/PowerManagerService.java"
REL_TYPEC = "frameworks/base/cmds/gammaos-nano/NanoTypec.cpp"
REL_TYPEC_H = "frameworks/base/cmds/gammaos-nano/NanoTypec.h"
REL_TICK = "frameworks/base/cmds/gammaos-nano/NanoMenuMtp.cpp"
REL_POWER = "frameworks/base/cmds/gammaos-nano/platform/firmware/Power.cpp"
REL_README = "frameworks/base/cmds/gammaos-nano/test/README.md"


class PlugWake(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.sections = monaudio.sections(cls.patch)

    def test_check_passes(self):
        tools = monaudio.java_tools()
        if not tools:
            self.skipTest("javac isn't on PATH or in the AOSP tree's prebuilts")
        javac, java = tools
        work = tempfile.mkdtemp(prefix="thimsy-plugwake-")
        try:
            sources = []
            for rel in (REL_JAVA, REL_CHECK):
                text = arrangement.new_file(self.patch, rel)
                self.assertIsNotNone(text, f"the patch doesn't create {rel}")
                sources.append(os.path.join(work, os.path.basename(rel)))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes]
                                   + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes,
                                           "com.android.server.power.GammaosPlugWakeCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)

    def test_the_window_and_levels(self):
        java = arrangement.new_file(self.patch, REL_JAVA)
        self.assertIsNotNone(java)
        # The owner's choices (OWNER_DECISIONS_43.md fix-plugwake-1 and 2).
        self.assertIn("static final long WINDOW_MS = 20_000;", java)
        self.assertIn("static final long UNPLUG_WAIT_MS = 10_000;", java)
        self.assertIn("static final int FULL_LEVEL = 95;", java)
        # Pure: nothing from Android, so the check runs on the host.
        self.assertNotRegex(java, r"(?m)^import ")

    def test_power_manager_asks_before_waking(self):
        added = monaudio.added(self.sections[REL_PMS])
        removed = "\n".join(l for l in self.sections[REL_PMS] if l.startswith("-"))
        # The plug change goes through the helper, with time since boot counting deep sleep.
        self.assertIn("mGammaosPlugWake.onChange(mClock.elapsedRealtime(),", added)
        self.assertIn("if (plugWake == GammaosPlugWake.WAKE && wakeOnPlug) {", added)
        # A flip is no user activity either.
        self.assertIn("if (plugWake != GammaosPlugWake.IGNORE) {", added)
        # The wait for an unplug with the screen off: a message, the CPU held, checked once.
        self.assertIn("mHandler.sendMessageAtTime(msg, now + GammaosPlugWake.UNPLUG_WAIT_MS);", added)
        self.assertIn("case MSG_GAMMAOS_PLUG_WAKE:", added)
        self.assertIn("mGammaosPlugWake.takeLater(mClock.elapsedRealtime(), mIsPowered)", added)
        # The screen lit during the wait ends it, the message and the held CPU with it.
        self.assertRegex(added, r"if \(getGlobalWakefulnessLocked\(\) == WAKEFULNESS_AWAKE && "
                                r"mGammaosPlugWake\.screenOn\(\)\) \{\n"
                                r"\s*mHandler\.removeMessages\(MSG_GAMMAOS_PLUG_WAKE\);\n"
                                r"\s*setGammaosPlugSuspendBlockerLocked\(false\);")
        self.assertIn('createSuspendBlocker(this, "PowerManagerService.GammaosPlug")', added)
        self.assertIn('pw.println("  mGammaosPlugWake=" + mGammaosPlugWake);', added)
        # The unconditional AOSP wake is gone; Lineage's Wake on plug setting still decides first.
        self.assertIn("                if (shouldWakeUpWhenPluggedOrUnpluggedLocked(wasPowered, oldPlugType,", removed)
        self.assertIn("final boolean wakeOnPlug = shouldWakeUpWhenPluggedOrUnpluggedLocked(", added)
        # Only these hunks, the screen timeout's (tests/unit/test_screen_timeout.py) and one comment's
        # example (the freeze exclusions): the rest of PowerManagerService is GammaOS's.
        self.assertLessEqual(len([l for l in self.sections[REL_PMS] if l.startswith("@@ ")]), 11)
        self.assertNotIn("mWakeUpWhenPluggedOrUnpluggedSetting", removed)

    def test_nano_leaves_a_charger_alone_when_asleep_or_full(self):
        header = arrangement.new_file(self.patch, REL_TYPEC_H)
        typec = arrangement.new_file(self.patch, REL_TYPEC)
        self.assertIsNotNone(header)
        self.assertIsNotNone(typec)
        self.assertIn("constexpr int kFullPercent = 95;", header)
        for field in ("bool batteryFull = false;", "bool acOnline = false;", "bool asleep = false;"):
            self.assertIn(field, header)
        # The flip waits while asleep; the normal charge path (below full) is unchanged.
        self.assertRegex(typec, r"if \(v\.dpCapable && !v\.hold && !v\.batteryLow && !v\.asleep && v\.partner")
        # Only a charger typed a wall charger: a monitor's port may give only the default current
        # too (review round 1).
        self.assertIn('v.pd == "no" && v.batteryFull && v.acOnline) {', typec)
        self.assertNotIn('v.opMode == "default"', typec)
        tick = monaudio.added(self.sections[REL_TICK])
        # The charger reads are the platform's since W37-storage (nanoplat::Power::supplies): the
        # firmware's are NanoMenuMtp.cpp's lines, moved.
        self.assertIn("const nanoplat::Power::Supplies supply = nanoplat::get().power->supplies();", tick)
        self.assertIn("v.acOnline = supply.acOnline;", tick)
        self.assertIn("v.batteryFull = supply.capacity >= typec::kFullPercent;", tick)
        power = arrangement.shipped_text(self.patch, REL_POWER)
        self.assertIsNotNone(power)
        self.assertIn('v.acOnline = readSmallFile("/sys/class/power_supply/ac/online", s) && s == "1";', power)
        self.assertIn('if (readSmallFile("/sys/class/power_supply/battery/capacity", s)) {', power)
        self.assertIn("v.capacity = atoi(s.c_str());", power)
        self.assertIn('property_get("sys.gammaos.nano.screenoff", off, "0");', tick)
        self.assertIn('property_get("sys.screen.state", screen, "on");', tick)
        self.assertIn("v.asleep = off[0] == '1' || strcmp(screen, \"off\") == 0;", tick)
        # The low-battery guard stays as it was.
        self.assertIn("v.batteryLow = supply.capacity < 10;", tick)

    def test_readme_has_the_command(self):
        readme = monaudio.added(self.sections[REL_README])
        self.assertIn("com.android.server.power.GammaosPlugWakeCheck", readme)
        self.assertIn("tests/unit/test_plug_wake.py", readme)
        self.assertTrue(re.search(r"GammaosPlugWake\.java \\\n", readme))
