"""Programs both images ship in the same version: Android takes a file, Linux builds it (owner's rule 1:
both share what they can)."""
import os
import re

from tests import util


class SharedVersions(util.TestCase):
    def find(self, path, pattern):
        found = re.findall(pattern, util.slurp(os.path.join(util.ROOT, path), text=True), re.M)
        self.assertEqual(len(found), 1, path)
        return found[0]

    def test_syncthing(self):
        self.assertEqual(self.find("mods/17-syncthing.sh", r"^VERSION=(\S+)$"),
                         self.find("linux/package/syncthing/syncthing.mk", r"^SYNCTHING_VERSION = (\S+)$"))
