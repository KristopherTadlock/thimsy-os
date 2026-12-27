"""The on-screen keyboard's tables (nano/NanoOskLayouts.h, NanoOskLayoutsExtra.h): nothing generates them any
more, so what the compiler can't see is checked here. A key types its code but shows its label, a row's key
count is a number beside the array, and a popup is named by its place in a list."""

import pathlib
import re
import unittest

NANO = pathlib.Path(__file__).resolve().parents[2] / "nano"

KEY = re.compile(r'\{\s*([-\w]+)\s*,\s*((?:"(?:[^"\\]|\\.)*"\s*)+),\s*(GLYPH_\w+)\s*,\s*(-?[\d.]+)f,\s*([\d.]+)f,'
                 r'\s*(true|false)\s*,\s*(true|false)\s*,\s*(-?\d+),\s*(true|false)\s*\}')


def read(name):
    return (NANO / name).read_text(encoding="utf-8")


def text_of(literals):
    """The text of adjacent C string literals."""
    out = b""
    for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', literals):
        out += re.sub(rb"\\(x[0-9a-fA-F]{1,2}|.)",
                      lambda m: bytes([int(m[1][1:], 16)]) if m[1][:1] == b"x" and len(m[1]) > 1 else m[1],
                      lit.encode("utf-8"))
    return out.decode("utf-8")


class Key:
    def __init__(self, m):
        self.code = int(m[1])
        self.label = text_of(m[2])
        self.glyph = m[3]
        self.fx, self.fw = float(m[4]), float(m[5])
        self.popup, self.fold = int(m[8]), m[9] == "true"

    @property
    def plain(self):
        return self.glyph == "GLYPH_NONE" and self.code > 0


class Tables:
    def __init__(self):
        text = read("NanoOskLayouts.h") + read("NanoOskLayoutsExtra.h")
        self.keys = {}
        for name, body in re.findall(r"static const OskKey (\w+)\[\] = \{\n(.*?)\n\};", text, re.S):
            lines = [ln for ln in body.split("\n") if ln.strip()]
            found = [KEY.search(ln) for ln in lines]
            if not all(found):
                raise AssertionError(f"{name}: a line that is no key: {lines[found.index(None)]}")
            self.keys[name] = [Key(m) for m in found]
        self.rows = {}
        for name, body in re.findall(r"static const OskRow (\w+)\[\] = \{\n(.*?)\n\};", text, re.S):
            self.rows[name] = [(float(fy), float(fh), k, int(n)) for fy, fh, k, n in
                               re.findall(r"\{\s*([\d.]+)f,\s*([\d.]+)f,\s*\w+\s*,\s*\w+\s*,\s*(\w+),\s*(\d+)\s*\}", body)]
        body = re.search(r"kOskPopups\[\] = \{\n(.*?)\n\};", text, re.S)[1]
        self.popups = [(k, int(n), int(i), what) for k, n, i, what in
                       re.findall(r"\{\s*(\w+),\s*(\d+)\s*\}, // \[(\d+)\] (\w+)", body)]
        self.popup_lines = body.count("{")
        body = re.search(r"kOskKb\[\] = \{\n(.*?)\n\};", text, re.S)[1]
        self.boards = [(r, int(n), enum) for r, n, enum in re.findall(r"\{ (\w+), (\d+) \}, // (\w+)", body)]
        self.extra = {n: (r, int(c)) for n, r, c in
                      re.findall(r"static const OskKeyboard (kKb_\w+) = \{ (\w+), (\d+) \};", text)}
        self.shift = {int(a, 16): int(b, 16) for a, b in re.findall(r"\{0x(\w{4}), 0x(\w{4})\}", text)}
        body = re.search(r"kOskThaiNumberRow\[10\] = \{(.*?)\};", text, re.S)[1]
        self.thai_digits = {ord("0") + i: int(c, 16) for i, c in enumerate(re.findall(r"0x(\w{4})", body))}

    def board_keys(self, rows):
        return [k for _, _, name, _ in self.rows[rows] for k in self.keys[name]]

    def typed(self, rows, hold=True):
        """Every character the keyboard of these rows can type; without HOLD, by a tap with or without Shift."""
        shift = {**self.shift, **(self.thai_digits if rows == self.extra["kKb_thai"][0] else {})}
        out = set()
        for k in self.board_keys(rows):
            cells = [k] + (self.keys[self.popups[k.popup][0]] if hold and k.popup >= 0 else [])
            for c in cells:
                if not c.plain:
                    continue
                out.add(chr(c.code))
                if c.fold:
                    out.add(chr(c.code).upper())
            if k.code in shift:
                out.add(chr(shift[k.code]))
        return out


class OskLayoutsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.t = Tables()

    def missing(self, board, letters):
        rows = self.t.extra[board][0]
        return "".join(sorted(set(letters) - self.t.typed(rows)))

    def test_the_tables_were_read(self):
        self.assertGreater(len(self.t.keys), 100)
        self.assertEqual(len(self.t.boards), 21)
        self.assertEqual(sorted(self.t.extra), ["kKb_" + n for n in ("arabic", "greek", "hebrew", "korean", "russian", "thai")])

    def test_a_key_shows_what_it_types(self):
        for name, keys in self.t.keys.items():
            for k in keys:
                if k.plain:
                    self.assertEqual(k.label, chr(k.code), f"{name}: code {k.code}")

    def test_the_counts_are_the_arrays(self):
        for name, rows in self.t.rows.items():
            for _, _, keys, n in rows:
                self.assertEqual(n, len(self.t.keys[keys]), f"{name}: {keys}")
        for rows, n, what in self.t.boards + [(r, c, b) for b, (r, c) in self.t.extra.items()]:
            self.assertEqual(n, len(self.t.rows[rows]), what)
        self.assertEqual(self.t.popup_lines, len(self.t.popups))
        for i, (keys, n, index, what) in enumerate(self.t.popups):
            self.assertEqual((index, "kPopupKeys_" + what), (i, keys))
            self.assertEqual(n, len(self.t.keys[keys]), what)

    def test_the_boards_are_in_the_enums_order(self):
        enum = re.search(r"enum OskKbId[^{]*\{(.*?)OSK_KB_COUNT", read("NanoOskTypes.h"), re.S)[1]
        enum = re.findall(r"\bOSK_KB_\w+", re.sub(r"//.*", "", enum))
        self.assertEqual([b[2] for b in self.t.boards], enum)
        self.assertEqual(["OSK_KB_" + b[0].removeprefix("kRows_").upper() for b in self.t.boards], enum)

    def test_the_popups_exist_and_fit(self):
        pitch = 0.093458
        for name, keys in self.t.keys.items():
            for k in keys:
                self.assertTrue(-1 <= k.popup < len(self.t.popups), f"{name}: popup {k.popup}")
        for keys, n, _, what in self.t.popups:
            self.assertLessEqual(n * pitch, 1.03, what)

    def test_the_keys_are_inside_the_keyboard_and_apart(self):
        for name, rows in self.t.rows.items():
            below = 0.0
            for fy, fh, keys, _ in rows:
                self.assertGreaterEqual(fy, below - 1e-5, name)
                below = fy + fh
                right = 0.0
                for k in self.t.keys[keys]:
                    self.assertGreaterEqual(k.fx, right - 1e-5, f"{keys}: {k.label}")
                    right = k.fx + k.fw
                self.assertLessEqual(right, 1.0 + 1e-4, keys)
            self.assertLessEqual(below, 1.0 + 1e-4, name)

    def test_only_letters_with_one_capital_fold(self):
        for name, keys in self.t.keys.items():
            for k in keys:
                if k.fold and k.plain and k.label != "ß":   # ß stays ß (toUpperCp)
                    self.assertTrue(len(k.label.upper()) == 1 and k.label.upper() != k.label, f"{name}: {k.label}")

    def test_every_letter_of_the_other_scripts(self):
        self.assertEqual(self.missing("kKb_greek", "αβγδεζηθικλμνξοπρσςτυφχψωάέήίόύώϊϋΐΰ"
                                                   "ΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩΆΈΉΊΌΎΏΪΫ"), "")
        self.assertEqual(self.missing("kKb_russian", "абвгдеёжзийклмнопрстуфхцчшщъыьэюя"
                                                     "АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ"), "")
        self.assertEqual(self.missing("kKb_hebrew", "אבגדהוזחטיךכלםמןנסעףפץצקרשת"), "")
        self.assertEqual(self.missing("kKb_arabic", "ءآأؤإئابةتثجحخدذرزسشصضطظعغفقكلمنهوىي"), "")
        self.assertEqual(self.missing("kKb_korean", "ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎㅏㅐㅑㅒㅓㅔㅕㅖㅗㅛㅜㅠㅡㅣ"), "")
        # Thai without the two obsolete consonants (ฃ ฅ).
        thai = [chr(c) for c in range(0x0E01, 0x0E2F) if c not in (0x0E03, 0x0E05)]
        marks = [chr(c) for c in (*range(0x0E2F, 0x0E3B), 0x0E3F, *range(0x0E40, 0x0E4E), *range(0x0E50, 0x0E5A))]
        self.assertEqual(self.missing("kKb_thai", thai + marks), "")

    def test_the_thai_letters_need_no_hold(self):
        # All but the obsolete consonants and lakkhangyao, the Thai digits and the baht sign.
        letters = [chr(c) for c in (*range(0x0E01, 0x0E3B), *range(0x0E40, 0x0E4E)) if c not in (0x0E03, 0x0E05, 0x0E45)]
        self.assertEqual(sorted(set(letters) - self.t.typed(self.t.extra["kKb_thai"][0], hold=False)), [])

    def test_a_thai_digit_shows_what_shift_types_on_it(self):
        # The cap's small letter is the first of the key's popup (NanoOsk.cpp).
        self.assertEqual(len(self.t.thai_digits), 10)
        digits = [k for k in self.t.board_keys(self.t.extra["kKb_thai"][0]) if k.label.isdigit()]
        self.assertEqual(len(digits), 10)
        for k in digits:
            held = self.t.keys[self.t.popups[k.popup][0]]
            self.assertEqual(held[0].code, self.t.thai_digits[k.code], k.label)
            self.assertEqual(held[-1].code, 0x0E50 + int(k.label))   # and last the Thai digit

    def test_ordinary_words(self):
        for board, words in (("kKb_thai", "ข้าว ชาติ โทรศัพท์ ผู้เล่น ถึง ต่อ จบ"),
                             ("kKb_greek", "καλημέρα ευχαριστώ Άγιος προϊόν"),
                             ("kKb_arabic", "أنا إلى رأس إسلام القرآن رئيس سؤال")):
            self.assertEqual(self.missing(board, words.replace(" ", "")), "", board)

    def test_the_code_types_what_the_cap_shows(self):
        osk = read("NanoOsk.cpp")
        press = osk[osk.index("void NanoMenu::oskActivateKey("):osk.index("void NanoMenu::oskAPress(")]
        cap = osk[osk.index("auto drawKeyCap = "):]
        self.assertIn("cp = oskShiftedCp(oskCurrentKb(), cp);", press)
        self.assertIn("shifted = oskShiftedCp(kb, (uint32_t)key.code);", cap)

    def test_a_key_held_on_the_second_screen_opens_its_popup(self):
        # As A does: the press is latched, oskTick opens the popup, the lift types the letter.
        osk = read("NanoOsk.cpp")
        frame = osk[osk.index("void NanoMenu::oskTouchFrame("):osk.index("void NanoMenu::oskTouchAt(")]
        at = osk[osk.index("void NanoMenu::oskTouchAt("):osk.index("// Navigation: geometric")]
        self.assertIn("else if (mTouchWasDown) oskARelease();", frame)
        self.assertIn("if (tap) oskAPress();", at)
        self.assertNotIn("oskActivateKey(", at)

    def test_every_letter_of_the_menus_latin_languages(self):
        # The board oskPickLayout gives each of Nano's languages; Romanian is typed on the same one.
        for board, letters in (("qwerty_es_eu", "áéíñóúü"), ("azerty", "àâæçéèêëîïôœùûüÿ"), ("qwertz", "äöüß"),
                               ("qwerty_eu", "àèéìíîòóùú" "ãáàâçéêíõóôú" "áéëíïóöúü" "çğıöşüâîû" "ąćęłńóśźż" "ăâîșț"),
                               ("qwerty_da", "æøåé"), ("qwerty_fi", "äöåšž"), ("qwerty_sv", "åäöé"),
                               ("qwerty_nb", "æøåéòô")):
            typed = self.t.typed("kRows_" + board)
            capitals = {c.upper() for c in letters if len(c.upper()) == 1}
            self.assertEqual(sorted((set(letters) | capitals) - typed), [], board)
        self.assertIn("İ", self.t.typed("kRows_qwerty_eu"))   # Turkish

    def test_shift_types_something_else_once(self):
        self.assertEqual(len(self.t.shift), 44)
        self.assertEqual(len(set(self.t.shift.values())), 44)
        typed = {k.code for rows, _ in self.t.extra.values() for k in self.t.board_keys(rows)}
        self.assertEqual(set(self.t.shift) - typed, set())

    def test_the_help_line_keeps_its_paste_part_in_every_language(self):
        # NanoOsk.cpp cuts "  Y:..." out of it where there is no clipboard.
        import json
        key = "A:Key  X:Back  Y:Paste  L:Shift  R:Sym  Start:Enter  B:Cancel"
        files = [p for p in NANO.rglob("*.json") if key in p.read_text(encoding="utf-8", errors="replace")]
        self.assertTrue(files)
        for p in files:
            found = json.loads(p.read_text(encoding="utf-8")).get(key)
            for line in (found.values() if isinstance(found, dict) else [found]):
                self.assertRegex(line, r"\S  Y:.*\S  L:", p.name)

    def test_renaming_a_file_tells_the_keyboard_so(self):
        # The Japanese keyboard types "." there and not 。 (NanoOskInput_test); opening clears the mark.
        fe = read("NanoMenuFileExplorer.cpp")
        rename = fe[fe.index('if (act == "ferename") {'):fe.index('if (act == "fedelete") {')]
        self.assertGreater(rename.index("mOsk.fileName = true;"), rename.index("openOskForPassword("))
        osk = read("NanoOsk.cpp")
        self.assertEqual(osk.count("OskBuffer buf{"), osk.count("&mOsk.caret, mOsk.fileName }"))


if __name__ == "__main__":
    unittest.main()
