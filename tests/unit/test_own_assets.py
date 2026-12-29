"""tools/nano-tree/own-assets: other makers' pictures, fonts and lists, kept in this repository. Each is the
file Nano's base has at that path, or `nano_tree.py fetch` would download the base's without a word."""
import hashlib
import json
import os
import re

from tests import util

OWN = os.path.join(util.ROOT, "tools/nano-tree/own-assets")


class OwnAssets(util.TestCase):
    def files(self):
        return sorted(os.path.relpath(os.path.join(folder, n), OWN).replace(os.sep, "/")
                      for folder, _, names in os.walk(OWN) for n in names if n != "README.md")

    def test_the_bases_files(self):
        with open(os.path.join(util.ROOT, "tools/nano-tree/upstream.json"), encoding="utf-8") as f:
            up = json.load(f)
        cache = os.environ.get("NANO_TREE_CACHE") or os.path.join(util.ROOT, "work", "nano-base")
        if not os.path.isdir(cache):
            self.skipTest("no base cache: tools/nano-tree/nano_tree.py fetch")
        out = util.run(["git", "-C", cache, "ls-tree", "-r", f"{up['base']}:{up['path'].strip('/')}"])
        self.assertOk(out)
        base = {path: meta.split()[2] for meta, path in (a.split("\t") for a in out.stdout.splitlines())}
        for rel in self.files():
            data = util.slurp(os.path.join(OWN, rel))
            self.assertEqual(hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest(), base.get(rel), rel)

    def test_each_has_its_maker(self):
        """Every folder is in the README's table, and its number of files is the one there."""
        rows = dict(re.findall(r"`((?:ps3xmb|nano_esde)[^`]*)`(?: \((\d+)\))?", util.slurp(f"{OWN}/README.md", text=True)))
        files = self.files()
        for start, number in rows.items():
            self.assertEqual(sum(f.startswith(start) for f in files), int(number or 1), start)
        self.assertEqual([f for f in files if not f.startswith(tuple(rows))], [])
