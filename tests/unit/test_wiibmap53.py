"""Per-game Button Map labels and the Wii games' in-game actions (wiibmap53, owner requests 2026-12-16).

"the wii button map should also show what motion controls are bound and what the controls do in the
game" and "I want to add configuration per game ... the button map control labels to be overriden with
more descriptive ones. This can be reassigned in the game menu. The default values for arcade and wii
will be what we already support (filled in)".

The pure parts are host-tested in C++ (test_nano_units: NanoButtonLabels_test, NanoButtonLabelEdit_test,
the readers' ButtonMapLabels.* cases, NanoSdAdopt_test) and the Wii data by test_dolphin_wii
(test_actions_lint). NanoMenu is not built on the host, so this file pins Nano's wiring: where the map and
its edit mode open from, the keyboard over the map, Back held 3 s and the overlay hiding closing all of it,
the labels file moving with ES-DE to the card, and no labels I/O per frame.
Linux: TODO.md has the matching item (OA-4).
"""
import json
import re

from tests import util
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
REL_BMAP = NANO + "NanoMenuButtonMap.cpp"
REL_HEADER = NANO + "NanoMenu.h"
REL_PS3 = NANO + "NanoMenuPS3Menu.cpp"
REL_RENDER = NANO + "NanoMenuRender.cpp"
REL_INPUT = NANO + "NanoMenuInput.cpp"
REL_SDMOVE = NANO + "NanoSdMove.cpp"
REL_ESDE = NANO + "NanoEsdeStore.cpp"
REL_BP = NANO + "Android.bp"
NEW_STRINGS = ("Edit labels", "Button labels", "In game", "For this game only", "Label for %s", "Reset all",
               "Reset all labels for this game?", "Default: %s", "Default: none",
               "Game not known: labels can't be set here", "Put in the microSD card with your games to change labels",
               "Your labels file could not be read; nothing was changed",
               "Labels file is from a newer Thimsy; not changed", "The labels could not be saved",
               "In-game actions are for Thimsy's layout for this game", "Macro", "Analog control", "Extra button",
               "Button Labels", "Name what each button does in this game. Shown in the Button Map.",
               "Nothing to map here", "Swing forward", "Swing back", "Tilt left", "Nunchuk swing forward")


class Wiring(dual.Sections):
    def test_quick_menu_row_only_over_a_game(self):
        ps3 = self.left(REL_PS3)
        items = dual.function(ps3, "void NanoMenu::buildQuickMenuItems(std::vector<Ps3Item>& out) {")
        power = items.index('out.push_back(quickActionItem("Power", QA_POWER_SUBMENU, 54));')
        row = items.index('if (bmapQuickRowShown()) out.push_back(quickActionItem("Button Map", QA_BUTTON_MAP, 5));')
        # After Power (wiibmap53 review): the landing row (D11's row after Close: Kiosk Mode or Power) is
        # as it was until the owner answers wiibmap53-8.
        self.assertLess(power, row)
        self.assertLess(items.index("QA_CLOSE_APP, 83));"), items.index('quickLeafItem(out, "Kiosk Mode (ON)"'))
        self.assertLess(items.index('quickLeafItem(out, "Kiosk Mode (ON)"'), power)
        self.assertEqual(items.count("QA_BUTTON_MAP"), 1)
        self.assertIn("case QA_BUTTON_MAP:   bmapOpenFromQuickMenu();", ps3)
        landing = dual.function(ps3, "int NanoMenu::quickMenuLandingRow() const {")
        self.assertIn("return nanoclose::landingRow(closeFirst, (int)items.size());", landing)
        # Only where Close shows, and only over a game, an emulator or a browser (bmap::quickMenuMapRow,
        # host-tested in ButtonMapContext.QuickMenuMapRow): not over YouTube or a file manager.
        bmap = self.left(REL_BMAP)
        shown = dual.function(bmap, "bool NanoMenu::bmapQuickRowShown() {")
        self.assertIn("if (!quickCloseRowShown()) return false;", shown)
        self.assertIn("bmap::quickMenuMapRow(mRaiseFocus.game(), mRaiseFocus.pkg,", shown)
        # One overlay at a time over a game (single53, armsnd53; owner: "If in a quick menu, you have to exit
        # the quick menu to load the button map"): the chord over the Quick Menu opens nothing (the gate in
        # the chord's body), and the row closes the Quick Menu and opens the map over the game alone, as the
        # chord over the game does (bmapOpenOverApp, the pad that pressed the row), then gives it the map's
        # raise (Dual Screen: the pad is the map's, the game is not paused). The map is built before the
        # Quick Menu goes: with nothing to map the Quick Menu stays.
        chord = dual.function(bmap, "bool NanoMenu::bmapChordKey(int fd, int code, int value) {")
        # The press only waits: the map opens as the button is let go (bmapChordRun).
        self.assertIn("hkcombo::kButtonMap", chord)
        self.assertNotIn("bmapOpenForChord(", chord)
        run = dual.function(bmap, "void NanoMenu::bmapChordRun(int fd) {")
        self.assertIn("else bmapOpenForChord(fd, 0, deviceOfFd(fd), mBmapChordPair);", run)
        here = dual.function(bmap, "bool NanoMenu::bmapOpenHere(")
        self.assertIn("if (overGame && overlayGate(nanogate::Chord::ButtonMap) != nanogate::Verdict::Open) return true;", here)
        self.assertNotIn("mBmapOverTouchOnly", bmap)
        fromQm = dual.function(bmap, "void NanoMenu::bmapOpenFromQuickMenu() {")
        self.assertIn("bmapOpenHere(mLastKeyDownFd, dev, false, false)", fromQm)   # no game behind the layer: in place
        opened = fromQm.index("bmapOpenOverApp(&dev);")
        nothing = fromQm.index("if (!bmapActive()) {", opened)
        self.assertLess(nothing, fromQm.index("mQsReturn = QsReturn();"))
        self.assertLess(fromQm.index("mQsReturn = QsReturn();"),
                        fromQm.index("overlayMenuRaised(overlaypause::RaiseKind::ButtonMap);"))
        # A direction held on the Quick Menu stops repeating once the map is up over the game (merge review):
        # the menu's repeat would move the hidden Quick Menu, and its release goes to the map. Only after
        # the map opened (with nothing to map the Quick Menu keeps its held direction), before the raise.
        release = fromQm.index("navRelease(NavDir::None);", opened)
        self.assertLess(nothing, release)
        self.assertLess(release, fromQm.index("overlayMenuRaised(overlaypause::RaiseKind::ButtonMap);"))
        self.assertLess(fromQm.index("return;", nothing), release)
        # The action's comment says what the row does now (merge review): not "as the chord over the Quick
        # Menu opens it", which opens nothing since single53.
        qa_decl = next(l for l in ps3.splitlines() if l.strip().startswith("QA_BUTTON_MAP,"))
        self.assertIn("closes the Quick Menu", qa_decl)
        self.assertNotIn("as the chord over the Quick Menu opens it", qa_decl)
        over = dual.function(bmap, "void NanoMenu::bmapOpenOverApp(const bmap::DeviceId* rowDev) {")
        self.assertIn("if (rowDev) dev = *rowDev;", over)
        self.assertIn("ui->overApp = true;", over)   # drawn alone over the game: closing it resumes the game

    def test_rows_draw_the_pad_that_pressed_them(self):
        """The Quick Menu and Game Options rows draw the map for the pad that pressed the row (the last
        pad key's device), not sys.gammaos.nano.bmap_dev, which only the chord over a game sets and which
        can name another pad, even one gone (wiibmap53 review)."""
        bmap = self.left(REL_BMAP)
        for fn in ("void NanoMenu::bmapOpenFromQuickMenu() {",
                   "void NanoMenu::bmapOpenGameLabels(int sysIdx, const std::string& romPath) {"):
            body = dual.function(bmap, fn)
            self.assertIn("bmapRowDevice(mLastKeyDownFd)", body, fn)
            self.assertNotIn("bmap_dev", body, fn)
        self.assertIn("return lastKeyFd >= 0 ? deviceOfFd(lastKeyFd) : bmap::DeviceId();", bmap)
        inp = self.left(REL_INPUT)
        rec = inp.index("mLastKeyDownCode = ev.code;")
        block = inp[rec:inp.index("}", rec)]
        # A pad's buttons only: a mouse, a touch or the console's own Volume key names no pad.
        self.assertIn("if (ev.code >= BTN_MISC && overlaypause::isPadEvent(ev.type, ev.code)) mLastKeyDownFd = fd;",
                      block)

    def test_game_options_row(self):
        ps3 = self.left(REL_PS3)
        opts = dual.function(ps3, "void NanoMenu::buildGameOptions(Ps3Level& out) {")
        self.assertIn('add("Button Labels", "buttonlabels", 5, "", "Name what each button does in this game. '
                      'Shown in the Button Map.");', opts)
        self.assertIn('} else if (act == "buttonlabels") {\n'
                      '                        bmapOpenGameLabels(mGameOptSys, mGameOptPath);', ps3)
        bmap = self.left(REL_BMAP)
        games = dual.function(bmap, "void NanoMenu::bmapOpenGameLabels(int sysIdx, const std::string& romPath) {")
        self.assertIn("bmapEditBegin();\n    ui->editClosesMap = true;", games)

    def test_the_map_yields_to_its_keyboard(self):
        bmap = self.left(REL_BMAP)
        key = dual.function(bmap, "bool NanoMenu::bmapKey(int fd, int type, int code, int value) {")
        yields = key.index("if (ui->editOsk && mOskActive) {")
        self.assertLess(key.index("if (isTouchCode(type, code)) return false;"), yields)
        self.assertLess(yields, key.index("if (type == EV_KEY && value == 0) {\n        ui->swallowUp.erase(code);"))
        branch = key[yields:key.index("if (type == EV_KEY && value == 0) {\n        ui->swallowUp.erase(code);")]
        self.assertIn("if (type == EV_KEY && value == 0 && ui->swallowUp.erase(code)) return true;", branch)
        # The function button stays the map's while the keyboard is up (its release must not raise the
        # Quick Menu under them), and its chords do nothing but the Button Map chord, which closes it all
        # (wiibmap53 review).
        self.assertIn("if (type == EV_KEY && (code == KEY_F10 || code == BTN_MODE)) return true;", branch)
        self.assertIn("if (type == EV_KEY && value != 0 && mAnbernicHeld && fdHotkeys(fd) && anbernicPhysicallyDown()) {", branch)
        # As its button is let go, once (hotkeys run on release).
        self.assertIn("mChordWaits.add({code, fd, hkcombo::kButtonMap, -1});", branch)
        self.assertNotIn("bmapClose(", branch)
        run = dual.function(bmap, "void NanoMenu::bmapChordRun(int fd) {")
        self.assertIn('if (bmapActive()) bmapClose(true, "the chord again");', run)
        self.assertTrue(branch.rstrip().endswith("return false;\n    }"), branch)
        # Touch goes to the keyboard while it is up.
        self.assertIn("else if (bmapActive() && !bmapEditKeyboardOpen()) bmapTouchFrame();", self.left(REL_INPUT))
        # Edit mode reads its keys by position through the pad that sent them.
        self.assertIn("const bmap::NavConfig nc = bmap::navConfigFor(pad);", key)
        self.assertIn("if (p == nc.back) k = K::Back;", key)
        self.assertIn("else if (p == nc.ok) k = K::Ok;", key)
        self.assertIn("else if (p == nc.edit) k = K::North;", key)
        # North opens edit mode, not with the function button held (its chords).
        self.assertIn("if (down && p == nc.edit && !(mAnbernicHeld && fdHotkeys(fd) && anbernicPhysicallyDown())) {\n            bmapEditBegin();", key)

    def test_touch_only_menus_leave_the_pad_to_the_game(self):
        # Review54: opened from Nano's touch-only menus over a game in Dual Screen (Game Options > Button
        # Labels), the map and its editor leave pad events to the pad gate, before the keyboard's branch
        # and every key it acts on; a chord with the Anbernic button held and the map over the game alone
        # (overApp) keep them. What a chord left held is let go there.
        bmap = self.left(REL_BMAP)
        key = dual.function(bmap, "bool NanoMenu::bmapKey(int fd, int type, int code, int value) {")
        gate = key.index("if (mDualTouchOnly && !ui->overApp && !mKeyReplayTouch && overlaypause::isPadEvent(type, code)\n"
                         "        && !(mAnbernicHeld && fdHotkeys(fd))) {")
        self.assertLess(key.index("if (isTouchCode(type, code)) return false;"), gate)
        self.assertLess(gate, key.index("if (ui->editOsk && mOskActive) {"))
        branch = key[gate:key.index("if (ui->editOsk && mOskActive) {")]
        self.assertIn("ui->input = bmap::NavInput(bmap::NavConfig());", branch)
        self.assertIn("return false;", branch)
        # The pad gate that then drops the event comes after the map's call.
        loop = self.left(REL_INPUT)
        self.assertLess(loop.index("if (mBmap && bmapKey(fd, ev.type, ev.code, ev.value)) continue;"),
                        loop.index("if (mDualTouchOnly && !mKeyReplayTouch && !touchEv && overlaypause::isPadEvent(ev.type, ev.code))"))

    def test_touch_leaves_edit_mode(self):
        # Review54: with the pad the game's, touch must find the way out of edit mode: a tap on the footer
        # (its keys' row) or outside the panel is Back.
        bmap = self.left(REL_BMAP)
        touch = dual.function(bmap, "void NanoMenu::bmapTouchFrame() {")
        edit = touch[touch.index("if (ui->editing) {"):touch.index("if (a == bmap::NavAction::kClose) {\n            bmapClose(true, \"touch\");")]
        self.assertIn("if (a == bmap::NavAction::kClose && !ui->editor.confirmOpen()) {\n"
                      "                bmapEditCommand((int)ui->editor.key(K::Back));", edit)
        self.assertIn("} else if (in(L.footer)) {\n                    bmapEditCommand((int)ui->editor.key(K::Back));", edit)

    def test_keyboard_drawn_over_the_map_alone(self):
        render = self.left(REL_RENDER)
        branch = render.index("} else if (bmapOverAppOnly()) {")
        nxt = render.index("} else if", branch + 10)
        body = render[branch:nxt]
        self.assertLess(body.index("renderButtonMap();"), body.index("if (!oskOnSecondary) renderOsk();"))

    def test_close_ends_edit_mode_and_its_keyboard(self):
        bmap = self.left(REL_BMAP)
        close = dual.function(bmap, "void NanoMenu::bmapClose(bool resumeApp, const char* why) {")
        osk = close.index("if (ui->editOsk && mOskActive) bmapEditKeyboardDrop();")
        self.assertLess(osk, close.index("ui->editing = false;"))
        # At once, not by closeOsk's fade (wiibmap53 review): nothing renders with the overlay hidden, and
        # closeOsk with the accent popup open only closes the popup.
        self.assertNotIn("closeOsk()", close)
        drop = dual.function(bmap, "void NanoMenu::bmapEditKeyboardDrop() {")
        for part in ("mOsk.miniOpen = false;", "mOskActive = false; mOsk.closing = false; mOsk.anim = 0.0f;",
                     "mOskPasswordMode = false; mOskPlaintext = false;",
                     "mOskPasswordPrompt.clear(); mOskPasswordCallback = nullptr;",
                     "nanoosk::wipe(mOskQuery); mOsk.caret = 0;"):
            self.assertIn(part, drop)
        self.assertLess(close.index("ui->editing = false;"), close.index("ui->open = false;"))
        # Back held 3 s and the overlay hiding close the map (and so all of this).
        ov = self.left(NANO + "NanoMenuOverlay.cpp")
        self.assertIn('bmapClose(false, "Back held 3 s");', ov)
        self.assertIn('bmapClose(false, "the overlay hiding");', ov)

    def test_no_pause_and_no_labels_io_per_frame(self):
        bmap = self.left(REL_BMAP)
        render = dual.function(bmap, "void NanoMenu::renderButtonMap() {")
        tick = dual.function(bmap, "void NanoMenu::bmapTick() {")
        for body in (render, tick):
            for io in ("readLabels", "writeEdit", "labelsFor", "bmapBuild(", "bmapEditRebuild"):
                self.assertNotIn(io, body)
        for fn in ("void NanoMenu::bmapEditBegin() {", "void NanoMenu::bmapEditCommand(int c) {",
                   "void NanoMenu::bmapEditSubmit(const std::string& typed) {", "void NanoMenu::bmapEditRebuild() {"):
            body = dual.function(bmap, fn)
            self.assertNotIn("overlayPauseApp", body, fn)
            self.assertNotIn("Suspend", body, fn)
        # The labels file is read when the map is built, once.
        build = dual.function(bmap, "static bool bmapBuild(")
        self.assertRegex(build, r"env\.labelsFor = \[path(, rom)?\]\(const std::string& key\) \{")
        self.assertIn('ALOGI("buttonmap: ready in %lld ms"', build)

    def test_saves_note_the_write_for_the_esde_sweep(self):
        bmap = self.left(REL_BMAP)
        for fn in ("void NanoMenu::bmapEditCommand(int c) {", "void NanoMenu::bmapEditSubmit(const std::string& typed) {"):
            self.assertIn("if (esdeStoreMode()) esdeNoteWrite(ui->labelsPath);", dual.function(bmap, fn), fn)
        store = dual.function(bmap, "static BmapLabelStore bmapLabelStore(")
        self.assertIn('st.whyNot = "Put in the microSD card with your games to change labels";', store)

    def test_moves_with_esde_to_the_card(self):
        sd = self.left(REL_SDMOVE)
        self.assertIn("staged = stageItems(bmap::labels::kEsdeRel, labels, \"game\", bmap::labels::itemKey) && staged;", sd)
        self.assertLess(sd.index("stageItems(bmap::labels::kEsdeRel"), sd.index("if (!staged) {"))
        self.assertIn("unlink(bmap::labels::kInternalPath);", sd)
        # A newer Thimsy's file is neither moved nor removed (bmap::labels::fileMovable, ButtonLabels.FileMovable).
        self.assertEqual(sd.count("bmap::labels::fileMovable(labels)"), 2)
        # Its own sweep kind (wiibmap53 review): a change made elsewhere reloads nothing; the map reads it at
        # every open.
        esde = self.left(REL_ESDE)
        self.assertIn('add(dir + "/nano/button_labels.json", kSwLabels);', esde)
        sweep = dual.function(esde, "void NanoMenu::esdeStoreSweep() {")
        self.assertLess(sweep.index("if (it.kind == kSwLabels) continue;"), sweep.index("kinds |= it.kind;"))
        self.assertIn("kSwLabels = 64", self.left(REL_HEADER))

    def test_edit_mode_says_why_at_once(self):
        """A labels file that won't read (or is a newer Thimsy's) is said as edit mode opens, not after a label
        is typed; the view's notes ("In-game actions are for Thimsy's layout for this game") stay in edit
        mode; the title is the one the lists show (wiibmap53 review)."""
        bmap = self.left(REL_BMAP)
        begin = dual.function(bmap, "void NanoMenu::bmapEditBegin() {")
        self.assertIn("if (st == bmap::labels::Status::kDamaged || st == bmap::labels::Status::kNewer)\n"
                      "            ui->editHint = bmap::labels::statusText(st);", begin)
        self.assertLess(begin.index("ui->editHint = bmap::labels::statusText(st);"), begin.index("bmapEditScene(ui);"))
        scene = dual.function(bmap, "static void bmapEditScene(NanoBmapUi* ui) {")
        self.assertNotIn("s.notes.clear();", scene)
        self.assertIn("bmapGameTitle(", begin)
        title = dual.function(bmap, "std::string NanoMenu::bmapGameTitle(const std::string& romPath) {")
        self.assertIn("romNameOverrideFor(romPath)", title)
        self.assertIn("sys.displayNames[i]", title)

    def test_row_edits_clear_what_would_show(self):
        """North (Reset) and the keyboard's text act on what the row shows: a folded row's directions, the
        group its label came from, its aliases (bmap::labels::clearFor, ButtonLabels.RowEditsClearWhatWouldShow).
        Thimsy's text typed back clears the user's label, unless a group label would then show; the
        keyboard starts with the label as the table shows it (an arcade name translated)."""
        bmap = self.left(REL_BMAP)
        cmd = dual.function(bmap, "void NanoMenu::bmapEditCommand(int c) {")
        self.assertIn("e.alsoRemove = bmap::labels::clearFor(userLabels(), r.control, r.aliases, true);", cmd)
        self.assertIn("ui->editGroupLabel = bmap::labels::userLabelFromGroup(userLabels(), r.control, r.aliases);", cmd)
        self.assertIn("const std::string cur = !r.labelUser && r.labelTranslatable ? ui->editDefaultShown : r.label;", cmd)
        sub = dual.function(bmap, "void NanoMenu::bmapEditSubmit(const std::string& typed) {")
        self.assertIn("if (!ui->editGroupLabel && (text == ui->editDefault || text == ui->editDefaultShown)) text.clear();", sub)
        self.assertIn("e.alsoRemove = bmap::labels::clearFor(user, ui->editControl, ui->editAliases, text.empty());", sub)

    def test_built_everywhere_the_map_is(self):
        bp = self.left(REL_BP)
        self.assertEqual(bp.count('"NanoButtonLabels.cpp"'), 4)   # Nano, unit, layout tests, tool
        self.assertEqual(bp.count('"NanoButtonLabelEdit.cpp"'), 2)   # Nano and the unit tests

    def test_every_language_has_the_new_strings(self):
        langs = [rel for rel in self.sections if rel.startswith(dual.REL_I18N) and rel.endswith(".json")]
        self.assertEqual(len(langs), 21)
        for rel in langs:
            added = self.added(rel)
            for key in NEW_STRINGS:
                m = re.search(r'(?:^|\n) %s: ("(?:[^"\\]|\\.)*"),?(?:\n|$)' % re.escape(json.dumps(key, ensure_ascii=False)), added)
                self.assertIsNotNone(m, (rel, key))
                value = json.loads(m.group(1))
                self.assertTrue(value.strip(), (rel, key))
                self.assertEqual(re.findall(r"%s", key), re.findall(r"%s", value), (rel, key))
