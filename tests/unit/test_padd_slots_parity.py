"""thimsy-padd's copy of gammapad's slot rules (player_slots_plan.md 19; docs/linux/DECISIONS.md OA-85).

linux/src/thimsy-padd/src/core/PadSlots.h is gammapad's PadSlots.h, copied word for word below its line that
says so, without the pieces only gammapad needs. gammapad's is in the patch series, which padd's build does not
read, so this holds the two together: change one and this fails until the other is changed too."""
import os
import re
import unittest

from tests import util
from tests.unit.test_screen_arrangement import new_file

GAMMAPAD = "frameworks/native/services/gammapad/PadSlots.h"
PADD = os.path.join(util.ROOT, "linux", "src", "thimsy-padd", "src", "core", "PadSlots.h")
MARK = "copied word for word from gammapad's PadSlots.h (see above)"


class PaddSlotsParity(unittest.TestCase):
    def setUp(self):
        self.theirs = new_file(util.thimsy_patch(text=True), GAMMAPAD).splitlines()
        with open(PADD, encoding="utf-8") as f:
            text = f.read()
        head, mark, body = text.partition(MARK)
        self.assertTrue(mark, "the line that starts the copied part is gone")
        self.ours = body.splitlines()[1:]

    def test_every_copied_line_is_gammapads_in_its_order(self):
        at = 0
        for n, line in enumerate(self.ours):
            if not line.strip():
                continue
            try:
                at = self.theirs.index(line, at) + 1
            except ValueError:
                self.fail("padd's PadSlots.h, line %d after the mark, is not gammapad's: %r" % (n + 1, line))

    def test_no_copied_piece_has_a_hole(self):
        """A line gammapad has inside a piece padd took: everything left out is a whole piece of its own."""
        def pieces(lines):
            """{a function's, struct's or class's first line: its lines to the brace that closes it}"""
            out, first = {}, None
            for line in lines:
                if first is None:
                    if re.match(r"(inline|class|struct|enum)\b", line) and not line.rstrip().endswith((";", "}")):
                        first, body = line, []
                if first is not None:
                    body.append(line)
                    if line.startswith("}"):
                        out[first], first = [l for l in body if l.strip()], None
            return out
        theirs, ours = pieces(self.theirs), pieces(self.ours)
        self.assertGreater(len(ours), 30)
        for first, body in ours.items():
            self.assertEqual(body, theirs.get(first), first)


if __name__ == "__main__":
    unittest.main()
