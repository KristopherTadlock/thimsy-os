"""Every place that starts a game or an app, and what comes after it (AL-06,
docs/android-launcher/06-stay-open.md): a launch that ended Nano itself would close the launcher when a game
starts. A new commitLaunch() has to be entered here, with what follows it. Reads the sources only."""
import collections
import os
import re
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
NANO = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(HERE))), "nano")

# What follows the launch keys a function writes:
ENDS = "the function calls afterLaunch() itself"
FADE = "the function starts the launch effect, whose end in pollInput() calls afterLaunch()"
HELPER = "called by functions marked FADE"
OVERLAY = "the menu over a game: it stays open on every platform and never ends here"
NONE = "keys set back or carried on; nothing is launched"
#   (file, function): (number of commitLaunch() calls, what follows)
SITES = {
    ("NanoMenu.cpp", "threadLoop"): (19, ENDS),
    ("NanoMenuInput.cpp", "handleSelect"): (8, FADE),
    ("NanoMenuInput.cpp", "armAppLaunchTrigger"): (1, HELPER),
    ("NanoMenuInput.cpp", "pollInput"): (1, ENDS),
    ("NanoMenuPS3Menu.cpp", "launchAndroidSettings"): (4, FADE),
    ("NanoMenuPS3Menu.cpp", "launchUrl"): (3, FADE),
    ("NanoMenuPS3Menu.cpp", "nanoWriteUrlLaunch"): (2, HELPER),
    ("NanoMenuXmb.cpp", "launchInstalledApp"): (3, FADE),
    ("NanoMenuXmb.cpp", "launchSelectedAppShortcut"): (1, HELPER),   # it goes on to launchInstalledApp()
    ("NanoMenuXmb.cpp", "launchXmbGame"): (15, FADE),
    ("NanoControlCenter.cpp", "clearLaunchedGame"): (1, NONE),
    ("NanoControlCenter.cpp", "ccLaunchBottomApp"): (2, OVERLAY),
    ("NanoMenuOverlay.cpp", "moveAppTick"): (1, OVERLAY),
    ("NanoMenuOverlay.cpp", "overlayKillAll"): (1, OVERLAY),
    ("NanoMenuOverlay.cpp", "overlayLaunchCommand"): (2, OVERLAY),
    ("NanoMenuOverlay.cpp", "overlayLaunchGame"): (1, OVERLAY),
    ("NanoMenuOverlay.cpp", "overlayLaunchPackage"): (2, OVERLAY),
    ("NanoMenuOverlay.cpp", "overlayLaunchUrl"): (1, OVERLAY),
    ("NanoMenuOverlay.cpp", "overlayQuitToHome"): (1, OVERLAY),
    ("NanoMenuPS3Menu.cpp", "ndsRestoreReturnPath"): (1, NONE),
    ("NanoMenuState.cpp", "buildMenu"): (2, NONE),
    ("platform/android/GameRunning.cpp", "resetForReturn"): (1, NONE),
}
# Every _exit() in the shared code.
EXITS = {
    ("NanoMenu.cpp", "readyToRun"): 1,
    ("NanoMenu.cpp", "threadLoop"): 3,   # the DS player takes the display, twice (the launcher has none);
                                         # Quick Resume cancelled: Nano starts afresh
    ("NanoMenuOta.cpp", "otaFlowTick"): 1,
    ("NanoMenuOverlay.cpp", "overlayLaunchGame"): 1,   # a child process
    ("NanoMenuOverlay.cpp", "overlayTermHandler"): 1,
    ("NanoOtaCheck.cpp", "otaDownloadAndStage"): 1,    # a child process, as the next two
    ("NanoOtaCheck.cpp", "runProcess"): 1,
    ("NanoSdMove.cpp", "runArgv"): 1,
}
# threadLoop's launches each end within this many lines of their trigger, but for the DS game that Quick Resume
# starts behind its own preview: it ends some frames later, with that preview's own trigger.
FAR = ['.doLaunch(""));']
NEAR = 40


def functions(text):
    """[(name, lines)] of a source file: what starts at column 0 and has a body."""
    lines = text.split("\n")
    out = []
    start = name = None
    for i, line in enumerate(lines):
        m = re.match(r"(?!namespace|struct|class|enum|#|//|\}|return)[A-Za-z_][^;=]*?\b([\w~]+)\(", line)
        if m and start is None:
            start, name = i, m.group(1)
        elif start is not None and line.startswith("}"):
            out.append((name, lines[start:i + 1]))
            start = None
    return out


def code(line):
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', line).split("//")[0]


class LaunchSites(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bodies = collections.OrderedDict()
        cls.texts = {}
        names = [n for n in sorted(os.listdir(NANO)) if n.endswith(".cpp")]
        for name in names + ["platform/android/GameRunning.cpp"]:
            with open(os.path.join(NANO, name), encoding="utf-8") as f:
                text = f.read()
            cls.texts[name] = text
            for func, lines in functions(text):
                cls.bodies.setdefault((name, func), []).extend(code(x) for x in lines)

    def having(self, pattern):
        """{(file, function): how often its code has `pattern`}"""
        found = {k: sum(len(re.findall(pattern, x)) for x in lines) for k, lines in self.bodies.items()}
        return {k: n for k, n in found.items() if n}

    def test_every_launch_is_known(self):
        found = self.having(r"\bcommitLaunch\(")
        found.pop(("NanoLaunchCommit.cpp", "commitLaunch"), None)
        self.assertEqual(found, {k: n for k, (n, _) in SITES.items()})
        # None is outside a function this test can see.
        every = sum(len(re.findall(r"\bcommitLaunch\(", code(x))) for n, t in self.texts.items()
                    if n != "NanoLaunchCommit.cpp" for x in t.split("\n"))
        self.assertEqual(sum(found.values()), every)

    def test_what_follows_a_launch(self):
        for site, (_, after) in SITES.items():
            body = "\n".join(self.bodies[site])
            with self.subTest(site=site):
                if after == ENDS:
                    self.assertIn("afterLaunch(", body)
                elif after == FADE:
                    self.assertRegex(body, r"mWaitForRelease = true|mLaunchFadeStart = (?!0)")
                elif after == HELPER:
                    self.assertNotIn("afterLaunch(", body)
                else:
                    self.assertNotIn("afterLaunch(", body)

    def test_only_after_launch_ends_the_loop(self):
        self.assertEqual(self.having(r"\bmExitRequested = true"), {("NanoMenuInput.cpp", "afterLaunch"): 1})
        self.assertEqual(self.having(r"(?<!:)\bafterLaunch\("), {
            ("NanoMenu.cpp", "threadLoop"): 5,       # Quick Resume, and the DS player from the boot
            ("NanoMenuInput.cpp", "pollInput"): 1,   # the end of the launch effect
            ("platform/android/GameRunning.cpp", "resumeGame"): 1})   # back to a game that runs

    def test_each_launch_from_the_boot_ends_near_its_trigger(self):
        body = self.bodies[("NanoMenu.cpp", "threadLoop")]
        ends = [i for i, x in enumerate(body) if "afterLaunch(" in x or "mLaunchFadeStart = uptimeMillis()" in x]
        triggers = [i for i, x in enumerate(body) if re.search(r"\.(retroarch|doLaunch)\(", x)]
        self.assertGreaterEqual(len(triggers), 6)
        far = [body[i] for i in triggers if not any(i <= e <= i + NEAR for e in ends)]
        self.assertEqual([x.strip() for x in far], FAR)

    def test_no_launch_ends_the_process(self):
        self.assertEqual(self.having(r"\b_exit\("), EXITS)


if __name__ == "__main__":
    unittest.main()
