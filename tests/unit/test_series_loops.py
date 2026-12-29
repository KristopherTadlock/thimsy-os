# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The emulator builds' loops over their patch lists (patches/series), each run as it stands in its script with
stand-ins for git and the patches."""
import os
import re
import unittest

from tests import util

BASH = util.find_bash()
LOOP = re.compile(r'(?ms)^ *while read -r file .*?^ *done < "\$HERE/patches/series"$')
BUILDS = {"tools/hakux/build.sh": 2, "tools/dolphin/build.sh": 1, "tools/yabasanshiro2/build.sh": 1}
MK = "linux/package/yabasanshiro2/yabasanshiro2.mk"


@unittest.skipUnless(BASH, "needs bash (on Windows, Git's)")
class SeriesLoops(util.TestCase):
    def scripts(self):
        """{where: (the loop as a script that prints what it took, its patches' ending)}."""
        out = {}
        for name, count in BUILDS.items():
            loops = LOOP.findall(util.slurp(os.path.join(util.ROOT, name), text=True))
            self.assertEqual(len(loops), count, name)
            for i, loop in enumerate(loops):
                out[f"{name} {i}"] = ('git() { :; }\nSRC=src\npatches=()\n' + loop +
                                      '\n[[ ${#patches[@]} == 0 ]] || printf "took %s\\n" "${patches[@]}"\n', ".patch")
        # The Linux package's, as make hands it to the shell.
        recipe = re.search(r"(?ms)^\twhile read -r file .*?/patches/series$",
                           util.slurp(os.path.join(util.ROOT, MK), text=True)).group(0)
        recipe = recipe.replace("$(@D)/thimsy-tools", '"$HERE"').replace("$(@D)", "tree").replace("$$", "$")
        out[MK] = ('bash() { echo "took ${1##*/}"; }\n' + recipe + "\n", ".sh")
        return out

    def test_a_last_line_without_a_line_break_counts(self):
        """An editor that ends the file at its last letter left that patch out, and the manifest listed it."""
        for where, (script, ending) in self.scripts().items():
            names = ["0001-first" + ending, "0002-last" + ending]
            for name in names:
                self.write("here/patches/" + name, "")
            for text, want in (("# list\n%s  why\n%s  why\n", names), ("%s  why\n%s  why", names), ("%s\n%s", names),
                               ("%s  why\n# not %s", names[:1])):
                with self.subTest(where, text=text):
                    self.write("here/patches/series", text % tuple(names))
                    proc = self.assertOk(util.run([BASH, "-c", "set -euo pipefail\n" + script],
                                                  env={"HERE": self.path("here").replace(os.sep, "/")}))
                    took = [l.split()[1] for l in proc.stdout.splitlines() if l.startswith(("took ", "applied "))]
                    self.assertEqual(list(dict.fromkeys(took)), want, proc.stdout)
