"""The microSD card's notices are translated (sdnotice52-1): every text Nano holds about the card or
internal storage has a key in all 21 ps3xmb/i18n/*.json files, a card text is one whole sentence (never
English pieces put together), and the sources' translated strings all have their keys.

Nano's own check (test/i18n_check.py, run by Soong as a host test) is run here on the tree the patch
leaves: Nano's top-level sources, the 21 translation files and the check itself, applied to the AOSP tree's
copies. Without an AOSP tree ($AOSP) the real-tree test is skipped; the checker's own tests need none.
"""
import importlib.util
import os
import re
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
# What the check reads: Nano's top-level sources, the translations, and the check itself.
WANTED = re.compile(r"^%s/(?:[^/]+\.(?:cpp|h|inc)|ps3xmb/i18n/[^/]+\.json|test/i18n_check\.py)$" % re.escape(NANO))
CARD_CHECKS = ("test_card_texts_translated", "test_card_texts_are_whole_sentences", "test_source_keys_translated",
               "test_placeholders_match", "test_no_missing_keys_across_languages")


def patch_sections(patch):
    """(path, section text) of each file section of PATCH, in order."""
    out, cur, path = [], None, None
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if cur is not None:
                out.append((path, "\n".join(cur) + "\n"))
            path = line.split(" b/", 1)[1]
            cur = [line]
        elif cur is not None:
            cur.append(line)
    if cur is not None:
        out.append((path, "\n".join(cur)))
    return out


def load_check(path):
    spec = importlib.util.spec_from_file_location("i18n_check_under_test", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def run_checks(mod, nano_dir, names):
    mod.NANO_ARG = nano_dir
    suite = unittest.TestSuite(mod.I18nCheck(n) for n in names)
    result = unittest.TestResult()
    suite.run(result)
    return result


class PatchedTree(util.TestCase):
    def test_the_cards_texts_have_a_key_in_every_language(self):
        git = shutil.which("git")
        if not git:
            self.skipTest("git isn't on PATH")
        patch = util.thimsy_patch(text=True)
        sections = [(p, t) for p, t in patch_sections(patch) if WANTED.match(p)]
        self.assertTrue(sections, "the patch has no Nano translation or source section")
        root = self.path("tree")
        applied = []
        for rel, text in sections:
            kind = text.split("\n", 3)[1]
            if kind.startswith("new file mode"):
                applied.append((rel, text))
                continue
            base = os.path.join(util.AOSP, rel)
            if not os.path.isfile(base):
                if kind.startswith("deleted file mode"):
                    continue   # a tree already without it
                self.skipTest(f"the AOSP tree at {util.AOSP} has no {rel}: it is not the tree the patch is made against")
            applied.append((rel, text))
            os.makedirs(os.path.dirname(os.path.join(root, rel)), exist_ok=True)
            shutil.copyfile(base, os.path.join(root, rel))
        # The files the check reads that the patch does not touch come from the AOSP tree as they are.
        nano_src = os.path.join(util.AOSP, NANO)
        if not os.path.isdir(nano_src):
            self.skipTest(f"no AOSP tree at {util.AOSP}")
        deleted = {p for p, t in sections if t.split("\n", 3)[1].startswith("deleted file mode")}
        for name in os.listdir(nano_src):
            if WANTED.match(f"{NANO}/{name}") and f"{NANO}/{name}" not in deleted:
                dest = os.path.join(root, NANO, name)
                if not os.path.exists(dest):
                    os.makedirs(os.path.dirname(dest), exist_ok=True)
                    shutil.copyfile(os.path.join(nano_src, name), dest)
        i18n_src = os.path.join(nano_src, "ps3xmb", "i18n")
        for name in os.listdir(i18n_src) if os.path.isdir(i18n_src) else []:
            dest = os.path.join(root, NANO, "ps3xmb", "i18n", name)
            if name.endswith(".json") and not os.path.exists(dest):
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                shutil.copyfile(os.path.join(i18n_src, name), dest)
        sub = self.path("sections.patch")
        with open(sub, "w", encoding="utf-8", newline="\n") as f:
            f.write("".join(t if t.endswith("\n") else t + "\n" for _, t in applied))
        proc = subprocess.run([git, "apply", "-p1", sub], cwd=root, capture_output=True, text=True)
        if proc.returncode != 0:
            self.skipTest("the patch's Nano sections do not apply to the AOSP tree at "
                          f"{util.AOSP} (not the tree it is made against):\n{proc.stderr[:400]}")
        nano_dir = os.path.join(root, NANO)
        mod = load_check(os.path.join(nano_dir, "test", "i18n_check.py"))
        # The card checks only: test_source_keys_translated also judges every other string,
        # whose keys the AOSP base may carry (the AOSP base's own strings).
        card = tuple(n for n in CARD_CHECKS if n != "test_source_keys_translated")
        result = run_checks(mod, nano_dir, card)
        problems = [text for _, text in result.failures + result.errors]
        self.assertFalse(problems, "\n".join(problems))
        self.assertEqual(result.testsRun, len(card))
        self.assertFalse(result.skipped, result.skipped)


class NanoTree(util.TestCase):
    """The card checks on this repo's nano/ tree itself (SYNC54 slice 7): the 21 language
    files Linux packages are the ones checked, without an AOSP tree."""

    def test_the_cards_texts_in_the_nano_tree(self):
        nano_dir = os.path.join(util.ROOT, "nano")
        langs = [n for n in os.listdir(os.path.join(nano_dir, "ps3xmb", "i18n"))
                 if n.endswith(".json")]
        self.assertEqual(len(langs), 21, langs)
        mod = load_check(os.path.join(nano_dir, "test", "i18n_check.py"))
        # The card checks only: test_source_keys_translated also judges every other string,
        # whose keys the AOSP base may carry (PatchedTree above). The settings rows' texts too.
        card = tuple(n for n in CARD_CHECKS if n != "test_source_keys_translated") + ("test_settings_texts_translated",)
        result = run_checks(mod, nano_dir, card)
        problems = [text for _, text in result.failures + result.errors]
        self.assertFalse(problems, "\n".join(problems))
        self.assertEqual(result.testsRun, len(card))


class Checker(util.TestCase):
    """The checker on small trees of its own: what it holds a card text to, and what it lets be."""

    def checker(self):
        text = arrangement.new_file(util.thimsy_patch(text=True), f"{NANO}/test/i18n_check.py")
        self.assertIsNotNone(text, "the patch does not create Nano's i18n_check.py")
        return load_check(self.write("i18n_check.py", text))

    made = 0

    def tree(self, source, tables):
        """A new Nano folder with one source file and translation files {lang: {key: text}} (a folder of
        its own each time: the checker keeps the sources it has read by path)."""
        import json
        self.made += 1
        name = f"nano{self.made}"
        self.write(f"{name}/NanoI18n.cpp", "")
        self.write(f"{name}/NanoSample.cpp", source)
        for lang, table in tables.items():
            self.write(f"{name}/ps3xmb/i18n/{lang}.json", json.dumps(table, ensure_ascii=False))
        return self.path(name)

    def failures(self, mod, nano, name):
        result = run_checks(mod, nano, [name])
        return [text for _, text in result.failures + result.errors]

    def test_a_card_text_outside_any_call_needs_its_key(self):
        mod = self.checker()
        source = ('void f() {\n'
                  '  mBody = "Moves the games to the microSD card. Nothing on it is overwritten.";\n'
                  '  ALOGW("sdmove: the card is not in the slot at all");\n'
                  '  const char* p = "/storage/microSD card/x y z";\n'
                  '}\n')
        both = {"de": {"Moves the games to the microSD card. Nothing on it is overwritten.": "x"},
                "fr": {"Moves the games to the microSD card. Nothing on it is overwritten.": "y"}}
        self.assertEqual(self.failures(mod, self.tree(source, both), "test_card_texts_translated"), [])
        one = {"de": both["de"], "fr": {"Something else": "y"}}
        out = self.failures(mod, self.tree(source, one), "test_card_texts_translated")
        self.assertEqual(len(out), 1)
        self.assertIn("Moves the games to the microSD card.", out[0])
        self.assertIn("missing in fr", out[0])
        self.assertNotIn("sdmove:", out[0])   # a log line is not shown text

    def test_a_card_text_put_together_from_pieces_fails(self):
        mod = self.checker()
        source = 'void f() { show(trDyn("Move the files to " + where + " on the microSD card.")); }\n'
        out = self.failures(mod, self.tree(source, {"de": {}}), "test_card_texts_are_whole_sentences")
        self.assertEqual(len(out), 1)
        self.assertIn("NanoSample.cpp:1", out[0])
        whole = 'void f() { show(trDyn("Move the files to the microSD card.")); }\n'
        self.assertEqual(self.failures(mod, self.tree(whole, {"de": {}}), "test_card_texts_are_whole_sentences"), [])

    def test_compared_and_nested_literals_are_not_text_to_translate(self):
        mod = self.checker()
        self.assertEqual(mod.literal_groups(mod.without_other_strings('refusalMessage("busy")')), [])
        self.assertEqual(mod.literal_groups(mod.without_other_strings('now() == "panel" ? "Built-in" : "Monitor"')),
                         ["Built-in", "Monitor"])
        self.assertEqual(mod.literal_groups(mod.without_other_strings('on ? "On" : "Off"')), ["On", "Off"])
        self.assertEqual(mod.literal_groups(mod.without_other_strings('"The card (the one in)" "is out."')),
                         ["The card (the one in)is out."])


if __name__ == "__main__":
    unittest.main()
