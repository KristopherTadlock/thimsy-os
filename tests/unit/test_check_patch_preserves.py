"""scripts/check_patch_preserves.py: the guard that a regenerated patches/thimsy/0001-thimsy.patch (and mods/)
still carries what nano-144 added since the work parted from it. The logic on small synthetic patches: a
line the other branch added that the work lacks is reported, one the work has passes, one that the work
rewrote itself since the merge base is counted but not failed, and a removal that came undone is reported."""
from tests import util

preserves = util.load_script("check_patch_preserves")


def patch(*sections):
    """A patch of (path, [added lines], [removed lines])."""
    out = []
    for path, added, removed in sections:
        out.append("diff --git a/%s b/%s\n--- a/%s\n+++ b/%s\n@@ -1,1 +1,1 @@" % ((path,) * 4))
        out += ["-" + l for l in removed] + ["+" + l for l in added]
    return ("\n".join(out) + "\n").encode()


F = "frameworks/base/cmds/gammaos-nano/NanoButtonMap.h"


class ComparePatches(util.TestCase):
    base = patch((F, ["int a;"], []))
    ref = patch((F, ["int a;", "constexpr size_t kMax = 16u << 20;"], []))

    def test_a_line_the_other_branch_added_is_kept(self):
        cur = patch((F, ["int a;", "int mine;", "constexpr size_t kMax = 16u << 20;"], []))
        problems, changed, edited = preserves.compare_patches(self.base, self.ref, cur)
        self.assertEqual((problems, changed, edited), ([], 1, 0))

    def test_a_regenerated_section_that_lost_the_line_is_reported(self):
        cur = patch((F, ["int a;", "int mine;"], []))
        problems, changed, _ = preserves.compare_patches(self.base, self.ref, cur)
        self.assertEqual(problems, [(F, "missing", b"constexpr size_t kMax = 16u << 20;")])
        self.assertEqual(changed, 1)

    def test_a_file_whose_section_vanished_is_reported(self):
        problems, _, _ = preserves.compare_patches(self.base, self.ref, b"")
        self.assertEqual([p[1] for p in problems], ["missing"])

    def test_a_section_the_other_branch_did_not_change_is_not_judged(self):
        problems, changed, _ = preserves.compare_patches(self.base, self.base, b"")
        self.assertEqual((problems, changed), ([], 0))

    def test_a_line_the_work_rewrote_itself_is_counted_not_failed(self):
        # BASE is older than the merge base: the merge base's patch already held the line, the work rewrote it.
        merge = self.ref
        cur = patch((F, ["int a;", "constexpr size_t kMax = 32u << 20;"], []))
        problems, _, edited = preserves.compare_patches(self.base, self.ref, cur, merge)
        self.assertEqual((problems, edited), ([], 1))
        # ... but a line the merge base never had, missing now, is a loss.
        problems, _, edited = preserves.compare_patches(self.base, self.ref, cur, self.base)
        self.assertEqual(len(problems), 1)
        self.assertEqual(edited, 0)

    def test_a_removal_that_came_undone_is_reported(self):
        base = patch((F, [], []))
        ref = patch((F, [], ["old line"]))
        cur = patch((F, [], []))
        problems, _, _ = preserves.compare_patches(base, ref, cur)
        self.assertEqual(problems, [(F, "removal lost", b"old line")])


class CompareFiles(util.TestCase):
    def test_lines_added_and_kept(self):
        self.assertEqual(preserves.compare_files("mods/x", b"a\n", b"a\nb\n", b"a\nb\nc\n"), ([], 0))

    def test_a_missing_line_a_deleted_file_and_a_removed_line_back(self):
        found, _ = preserves.compare_files("mods/x", b"a\n", b"a\nb\n", b"a\n")
        self.assertEqual(found, [("mods/x", "missing", b"b")])
        found, _ = preserves.compare_files("mods/x", b"a\n", b"a\nb\n", None)
        self.assertEqual(found, [("mods/x", "file lost", b"")])
        found, _ = preserves.compare_files("mods/x", b"a\nold\n", b"a\n", b"a\nold\n")
        self.assertEqual(found, [("mods/x", "came back", b"old")])

    def test_an_unchanged_file_is_not_judged(self):
        self.assertEqual(preserves.compare_files("mods/x", b"a\n", b"a\n", None), ([], 0))


if __name__ == "__main__":
    import unittest
    unittest.main()
