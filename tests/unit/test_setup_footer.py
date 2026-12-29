"""Setup's Continue prompts are the setup footer (setupui-1 to setupui-4 in OWNER_DECISIONS_45.md).

Before: the microSD step's Continue was a third row in its list, the BIOS step's report had a
Continue button (a rounded pill used only there), the moves' end and the installing step's end showed
a Start Continue hint, and the Date and Time step had a Continue row. Now every one is a hint in the
setup footer (drawSetupFooter, NanoBiosUi.cpp): the footer line under the bottom divider, in the slots
the Wi-Fi wizard, the language list and the globe use, with the Button Prompts glyphs (A, B, Start as
printed on the Cube, or the PlayStation ones; the OK/Cancel swap) and a touch zone that presses its
button. A continues on every one of them (Start too); on the pages with options Left/Right or a tap
change the selected one. The buttons do what the footer shows: no hidden row takes a d-pad press, and
the pages with options take no press while they fade in.

Read from the Thimsy patch: NanoBiosUi.cpp as it creates it, and what it leaves in
the files it changes (NanoMenuSetupWizard.cpp, NanoMenuXmb.cpp, NanoMenuPS3Menu.cpp, NanoMenu.h).
Nothing is built or drawn here: the patch's text only.
"""
import re

from tests import util
from tests.unit import test_screen_arrangement as arrangement
from tests.unit import test_text_fit as textfit

NANO = "frameworks/base/cmds/gammaos-nano"
# The labels the setup footers show: strings Nano translates already.
LABELS = ("Continue", "Back", "Skip", "Try Again", "Cancel")


def shipped_or_section(patch, rel):
    """REL as the release ships it when the patch creates it (or an AOSP tree has exactly it), else
    the lines the patch's section leaves in it (context and added), hunk after hunk."""
    text = arrangement.shipped_text(patch, f"{NANO}/{rel}")
    if text is not None:
        return text
    out, inside, hunk = [], False, False
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if inside:
                break
            inside = line == f"diff --git a/{NANO}/{rel} b/{NANO}/{rel}"
        elif inside and line.startswith("@@ "):
            hunk = True
        elif inside and hunk and line[:1] in (" ", "+"):
            out.append(line[1:])
    return "\n".join(out)


def body(text, signature):
    """The function whose definition starts with SIGNATURE, up to its closing brace."""
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


def code_lines(text):
    """TEXT's lines without // comments."""
    return [line.split("//", 1)[0] for line in text.split("\n")]


class SetupFooter(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.bios = shipped_or_section(cls.patch, "NanoBiosUi.cpp")
        cls.wizard = shipped_or_section(cls.patch, "NanoMenuSetupWizard.cpp")
        cls.xmb = shipped_or_section(cls.patch, "NanoMenuXmb.cpp")
        cls.ps3 = shipped_or_section(cls.patch, "NanoMenuPS3Menu.cpp")
        cls.header = shipped_or_section(cls.patch, "NanoMenu.h")

    def test_the_footer_uses_the_other_pages_slots_glyphs_and_touch(self):
        """One hint centred, two at the Wi-Fi wizard's (and the globe's) Enter / Cancel slots, on
        the footer line Y 909, so A and B sit where they do on those pages. ps3DlgHintRow draws
        them, and moves them only when they do not fit (CU-HELP-ROW;
        the Button Prompts theme and the OK/Cancel swap), and a tap presses the hint's button:
        Confirm A, Cancel B, Start."""
        f = body(self.bios, "void NanoMenu::drawSetupFooter(")
        self.assertIn("static const float kSlots[2][2] = {{0.5f, 0.0f}, {0.401f, 0.629f}};", f)
        self.assertIn("const int n = std::min((int)hints.size(), 2);", f)
        self.assertIn("const float y = S * 909.0f + offY;", f)
        self.assertIn("foot[i] = {S * ps3::XCF(ps3::VW * kSlots[n - 1][i]) + offX, h.glyph, h.label, {}};", f)
        self.assertIn("ps3DlgHintRow(foot, n, S * ps3::XCF(ps3::VW * 0.5f) + offX, y, S, alpha);", f)
        self.assertIn("const bool touch = mRenderingPanel == 0 && !mSetupTransitioning;", f)
        self.assertIn("touchButtonZone(foot[i].glyph == 0 ? BTN_SOUTH : foot[i].glyph == 1 ? BTN_EAST : BTN_START, "
                      "foot[i].r);", f)
        # The slots are the other setup pages' (the Wi-Fi wizard, the language list, the globe).
        self.assertIn("float enterCX = XC(VW * 0.401f), cancelCX = XC(VW * 0.629f);", self.ps3)
        self.assertIn('FooterHint foot[2] = {{XC(VW * 0.401f), 0, "Enter", {}}, {XC(VW * 0.629f), 1, "Cancel", {}}};',
                      self.ps3)
        self.assertIn("struct SetupFooterHint { int glyph; const char* label; };", self.header)

    def test_every_continue_is_a_footer_hint(self):
        """No Continue row and no Continue button: each Continue in the setup pages is in a
        drawSetupFooter call, and ps3DlgHint is called nowhere else in NanoBiosUi.cpp."""
        for name, text in (("NanoBiosUi.cpp", self.bios), ("NanoMenuSetupWizard.cpp", self.wizard)):
            for line in code_lines(text):
                if '"Continue"' in line:
                    self.assertIn("drawSetupFooter(", line, name)
        bios = "\n".join(code_lines(self.bios))
        self.assertEqual(bios.count("ps3DlgHint"), 1)   # drawSetupFooter's ps3DlgHintG
        self.assertNotIn('ps3DlgText("Continue"', self.wizard)
        # The BIOS dialog's report: OK in Game Settings, no button in setup (its footer instead).
        buttons = body(self.bios, "void NanoMenu::biosDrawButtons(")
        self.assertIn('else if (mode == BIOS_REPORT && !mBiosDlgSetup) btns.push_back(trDyn("OK"));', buttons)
        self.assertNotIn('"Continue"', buttons)

    def test_each_setup_page_has_its_footer(self):
        wiz = "\n".join(code_lines(self.wizard))
        sd = body(self.bios, "void NanoMenu::renderSetupSdCard()")
        self.assertIn('drawSetupFooter({{0, "Continue"}}, fr.S, fr.offX, fr.offY, alpha);', sd)
        # The two options, no third row; on Linux ES-DE's alone (the emulators' files are on the card already).
        self.assertIn("const int rows = nanoplat::get().has(nanoplat::Cap::EmulatorFilesMove) ? 2 : 1;", sd)
        self.assertIn("for (int i = 0; i < rows; i++) {", sd)
        move = body(self.bios, "void NanoMenu::renderSetupSdMove()")
        self.assertIn('drawSetupFooter({{0, "Continue"}}, fr.S, fr.offX, fr.offY, alpha);', move)
        bios = body(self.bios, "void NanoMenu::renderSetupBios()")
        self.assertIn('if (report) drawSetupFooter({{0, "Continue"}, {1, "Back"}}, fr.S, fr.offX, fr.offY, alpha);',
                      bios)
        self.assertIn("const float bottom = report ? fr.Y(kSetupInnerBot) - pad : btnCy - bh * 0.5f - pad;", bios)
        # Date and Time: three rows, A continues, B back; while it looks, Start skips.
        self.assertIn('drawSetupFooter({{0, "Continue"}, {1, "Back"}}, S, offX, offY, alpha);', wiz)
        self.assertIn('if (sel) v = "< " + v + " >";', wiz)   # every row, the zone too, shows Left/Right
        self.assertIn('drawSetupFooter({{2, "Skip"}}, S, offX, offY, alpha);', wiz)
        self.assertIn("    for (int i = 0; i < 3; i++) {\n        const float by = rowTop + i * rowStep;\n", wiz)
        # The installing step's end.
        self.assertIn('        drawSetupFooter({{0, "Continue"}}, S, offX, offY, alpha);\n', wiz)
        self.assertNotRegex(wiz, r'ps3DlgHintG?\([^;]*"(Continue|OK)"')
        # Start is never in the A / B row: a Start hint is a footer's only hint.
        calls = re.findall(r"drawSetupFooter\(\{(.*?)\}, (?:fr\.)?S,", "\n".join(code_lines(self.bios)) + wiz)
        self.assertGreaterEqual(len(calls), 6)
        for call in calls:
            hints = re.findall(r'\{(\d), "[^"]+"\}', call)
            self.assertLessEqual(len(hints), 2, call)
            if "2" in hints:
                self.assertEqual(hints, ["2"], call)
    def test_the_buttons_do_what_the_footer_shows(self):
        """The d-pad stops at the last option (no hidden row); A continues on every page, the ones
        with options too, where Left/Right or a tap change the selected option (the zone row opens
        the globe), so A never loops back to the globe nor flips an option unseen; the pages with
        options take no A, Start, Left/Right or tap while they fade in; Start still continues
        everywhere it did; B on setup's BIOS report goes back to the list (on Select Folder), Game
        Settings' OK still closes."""
        wiz = "\n".join(code_lines(self.wizard))
        self.assertIn("        if (mSetupSdSel < 1 && nanoplat::get().has(nanoplat::Cap::EmulatorFilesMove)) mSetupSdSel++;\n",
                      wiz)
        self.assertIn("        if (mSetupDtSel < 2) mSetupDtSel++;\n", wiz)
        self.assertNotIn("mSetupDtSel < 3", wiz)
        self.assertNotIn("mSetupSdSel < 2", wiz)
        self.assertNotIn("mSetupSdSel < 2", self.xmb)
        self.assertIn("            mSetupDtSel = 0;\n            tzAutoDetectAsync();\n", wiz)
        self.assertIn("int mSetupDtSel = 0;", self.header)
        self.assertNotIn("setupDateTimeSelect", self.wizard + self.header)
        cycle = body(self.wizard, "void NanoMenu::setupDateTimeCycle(int dir)")
        self.assertIn("if (!mSetupDtApplied || !setupPageSettled()) return;", cycle)
        self.assertIn("    if (mSetupDtSel == 0) {\n        mSetupTzFromDt = true;\n        setupGoTo(SETUP_TIMEZONE);", cycle)
        self.assertNotIn("advanceSetupStep", cycle)
        sdsel = body(self.bios, "void NanoMenu::setupSdCardSelect()")
        self.assertIn("if (!setupPageSettled()) return;", sdsel)
        self.assertNotIn("advanceSetupStep", sdsel)
        self.assertIn("bool setupPageSettled() const { return !mSetupTransitioning && mSetupTransitionAlpha >= 1.0f; }",
                      self.header)
        # handleSetupSelect: A continues on both pages with options.
        self.assertIn("    case SETUP_DATETIME:\n"
                      "        // A continues (the footer's A Continue); while still looking it does nothing. Not while the\n"
                      "        // page fades in: a second press meant for the page before would skip this one.\n"
                      "        if (mSetupDtApplied && setupPageSettled()) advanceSetupStep();\n", self.wizard)
        self.assertIn("    case SETUP_SDCARD:\n"
                      "        // A continues with the options as they are (Left/Right or a tap change them). Not while the\n"
                      "        // page fades in: a second press meant for the installing step's end would skip the choice.\n"
                      "        if (setupPageSettled()) advanceSetupStep();\n", self.wizard)
        self.assertNotIn("setupSdCardSelect", self.wizard)
        self.assertIn("    case SETUP_INSTALLING:\n"
                      "        // Can't skip, wait for completion; once done, A continues (the footer's Continue). It also\n"
                      "        // does after a failure, or when nothing has happened for a long time.\n"
                      "        setupInstallContinue();\n", self.wizard)
        # B only after a failure, where the footer shows Try Again.
        self.assertIn('drawSetupFooter({{0, "Continue"}, {1, "Try Again"}}, S, offX, offY, alpha);', self.wizard)
        self.assertIn("        if (setuprules::mayRetry(setupInstallPage())) startSetupScript();\n", self.wizard)
        # Start: as before, but not while the page fades in.
        self.assertIn("    case SETUP_SDCARD:\n        if (setupPageSettled()) advanceSetupStep();   // with the options as they are\n",
                      self.wizard)
        self.assertIn("        if (!setupPageSettled()) break;\n        if (mSetupDtApplied) advanceSetupStep();\n",
                      self.wizard)
        self.assertIn("    case SETUP_SDMOVE:\n        if (mSetupMovePhase == 4) advanceSetupStep();\n", self.wizard)
        back = body(self.bios, "void NanoMenu::biosDlgBack()")
        report = back[back.index("case BIOS_REPORT:"):back.index("case BIOS_PROGRESS:")]
        self.assertIn("if (mBiosDlgSetup) {", report)
        self.assertIn("biosDlgSetMode(BIOS_LIST);", report)
        self.assertIn("mBiosSel = (int)mBiosRows.size() + 1;", report)
        self.assertIn("biosDlgActivate(0);   // Game Settings: OK closes", report)
        key = body(self.bios, "bool NanoMenu::biosDlgKey(uint16_t code)")
        self.assertIn("case BTN_START:\n        if (mBiosDlgMode == BIOS_REPORT) biosDlgSelect();", key)

    def test_the_labels_are_translated(self):
        """The footer's labels are strings Nano has in every language."""
        for label in LABELS:
            missing = [lang for lang, text in textfit.translations(label).items() if not text]
            self.assertEqual(missing, [], label)
        # The footers use only these.
        used = set(re.findall(r'\{\d, "([^"]+)"\}', self.bios + self.wizard))
        self.assertLessEqual(used, set(LABELS))
