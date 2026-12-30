"""Nano has no DS player of its own and no handling of DraStic (docs/linux/DECISIONS.md,
CU-DRASTIC-REMOVE): a copy the user installs is an app like any other. The product's sources, data,
scripts and tests do not name it, but for the places listed here, each with its reason. The words of
that player's own menus are gone from the translations too.
"""
import json
import os
import re
import unittest

from tests import util

NAME = re.compile(r"dra(?:s|S)tic|dsemu", re.I)

# Folders of the product. The dated plans, audits and decisions (*.md) are history and not read.
PRODUCT = ("nano", "rust", "linux", "mods", "libthimsy", "tools", "tests", "installer", "scripts")
SKIP_DIRS = {".git", "work", "out", "node_modules", "__pycache__", "target"}

# file -> (how many lines may name it, why)
ALLOWED = {
    "mods/15-update-apps.sh": (None, "takes it out of the base image"),
    "tests/e2e/test_cache_mods.py": (None, "tests that"),
    "mods/added-apps.txt": (1, "where SeedlessDS's core comes from"),
    "nano/ps3xmb/daijishou/NintendoDS.json": (None, "Daijishou's player list, as published"),
    "nano/ps3xmb/daijishou/NintendoDSi.json": (None, "Daijishou's player list, as published"),
    "rust/crates/nano-core/src/esde_system/emulators.rs": (None, "ES-DE's emulator list, as published"),
    "tools/pixel_grid/native_resolutions.csv": (1, "a table of what emulators draw"),
    # An older image's state, cleared once at the home's start.
    "nano/NanoMenu.cpp": (1, "the parked performance mode's key"),
    "nano/test/host/scenarios/older_image_state.jsonl": (None, "tests that"),
    "tools/nano-tree/props.txt": (1, "that key"),
    "tools/nano-tree/prefs.json": (1, "that key"),
    "tests/unit/test_no_drastic.py": (None, "this test"),
}


def product_files():
    for top in PRODUCT:
        for folder, dirs, names in os.walk(os.path.join(util.ROOT, top)):
            dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
            for name in names:
                if not name.endswith(".md"):
                    path = os.path.join(folder, name)
                    yield os.path.relpath(path, util.ROOT).replace(os.sep, "/"), path


def naming_lines(path):
    with open(path, "rb") as f:
        data = f.read()
    if b"\0" in data[:8192]:
        return []
    text = data.decode("utf-8", "replace")
    # Not the decision's own name, nor "dsEmu" across two words ("needsEmu").
    text = text.replace("CU-DRASTIC-REMOVE", "")
    return [line.strip() for line in text.splitlines()
            if any(m.group(0) != "dsEmu" for m in NAME.finditer(line))]


# Words only that player's menus and messages had a reason for: a translated text with one of them must
# still be a text of the sources.
PLAYER_WORDS = re.compile(r"\bDS\b|\bGBA\b|\bPiP\b|\bRA\b|\b3D\b|RetroAchievements|[Hh]ardcore|[Aa]chievement|"
                          r"[Cc]heat|[Ll]eaderboard|[Oo]verride|[Qq]uick (?:[Ss]ave|[Ll]oad)|Run-Ahead|Stylus|Slot-2")


class NoDrastic(util.TestCase):
    def test_no_translation_of_its_menus_is_left(self):
        nano = os.path.join(util.ROOT, "nano")
        texts = []
        for folder, dirs, names in os.walk(nano):
            dirs[:] = [d for d in dirs if d not in ("i18n", "test", "tests")]
            for name in names:
                if name.endswith((".cpp", ".h", ".inc", ".json", ".txt")):
                    with open(os.path.join(folder, name), "rb") as f:
                        texts.append(f.read().decode("utf-8", "replace"))
        source = re.sub(r'"\s*\n\s*"', "", "\n".join(texts))   # a literal over several lines is one text
        i18n = os.path.join(nano, "ps3xmb", "i18n")
        languages = sorted(n for n in os.listdir(i18n) if n.endswith(".json"))
        self.assertEqual(len(languages), 21)
        for name in languages:
            with open(os.path.join(i18n, name), encoding="utf-8") as f:
                keys = [k for k in json.load(f) if PLAYER_WORDS.search(k)]
            left = [k for k in keys if json.dumps(k, ensure_ascii=False)[1:-1] not in source]
            self.assertEqual(left, [], name)

    def test_the_product_does_not_name_it(self):
        found, seen = [], set()
        for rel, path in product_files():
            self.assertIsNone(re.search(r"drastic", rel.replace("test_no_drastic", ""), re.I), rel)
            lines = naming_lines(path)
            if not lines:
                continue
            seen.add(rel)
            limit = ALLOWED.get(rel, (0, ""))[0]
            if limit is not None and len(lines) > limit:
                found += [f"{rel}: {line[:160]}" for line in lines]
        self.assertEqual(found, [])
        self.assertEqual(sorted(set(ALLOWED) - seen), [], "allowed, but no longer needed")

    def test_the_patch_adds_nothing_for_it(self):
        """Outside Nano's part: no added line names it, and the upstream player and its host are not
        built (their build files are deleted)."""
        patch = util.thimsy_patch(text=True)
        section, added = "", []
        for line in patch.splitlines():
            if line.startswith("diff --git "):
                section = line.split(" b/", 1)[1]
            elif (line.startswith("+") and not line.startswith("+++")
                  and "cmds/gammaos-nano/" not in section and NAME.search(line)):
                added.append(f"{section}: {line[:160]}")
        self.assertEqual(added, [])
        for rel in ("frameworks/base/cmds/drastic-nano/Android.bp",
                    "frameworks/base/cmds/drastic-nano/drastic-nano.rc",
                    "packages/apps/DrasticSf/Android.bp"):
            start = patch.index(f"diff --git a/{rel} b/{rel}\n")
            self.assertIn("deleted file mode", patch[start:start + 400], rel)


if __name__ == "__main__":
    unittest.main()
