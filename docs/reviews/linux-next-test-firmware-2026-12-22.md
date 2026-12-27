# Adversarial review: `linux/tests/thimsy_import/test_firmware.py`

Reviewed at queue base `373eaef6` (620 lines, 40 tests). Byte-identical
at current linux-next tip `14b93135de` (the only tip delta under
`linux/tools/thimsy-import/` is a `bt-audio.conf` addition), so every
finding stands at tip. Review only — no fixes. Evidence: suite run
from a base archive extract under `~/workspace/projects/` (40/40 OK;
`test_golden.py` 5/5 OK in the same extract) plus named mutation
probes against the extract's `firmware.py`, restored after each.
Deduped against the `firmware.py` subject review (its findings are
cited as the unpresented shapes, not re-raised), `test_guards.py`
(comment-only guard change, covered there) and `test_golden.py`
(full-document equality for the fixture shape).

## Architecture verdict

A strong contract suite for the shape it presents: list search order
and read flags exact, origin merging in order, driver-vs-comment
classification both ways, pattern expansion against WHENCE with dot
names and slash confinement, patch/WHENCE interplay, downloads with
sums, fixes in ROCKNIX order with family/arch conditions, licence
recording never excluding, guard stop, list-only index. CI-wired via
`tests/run.sh linux` → `linux/tests/run.sh` unittest discovery.

The weakness is the presented dialect: one hand-written fixture
(`rocknix-mini`, shapes from one tag, later shapes pasted in as inline
line lists) and two families. Almost every failure shape the subject
review found lives in input this suite never constructs, so the suite
is green exactly where the importer is wrong. Secondary: the helpers
collapse duplicates by construction, and several assertions are
subset/presence checks that mutations pass.

## Medium

1. **The subject's known failure shapes are never presented.** No
   test constructs: an `else` branch carrying a fix (the only `else`
   in the file is the copy loop's, `:435`, which asserts no fixes —
   the else-negation bug survives); a `*)`/wildcard or duplicate
   extra-firmware case label (only exact one-line labels and an
   unknown command); a top-level dotfile or symlink in the overlay
   or extra-firmware trees (glob dot-skipping is pinned for WHENCE
   patterns, `:168`, not for the `cp -r dir/*` walks); a dangling,
   cyclic, self or duplicate WHENCE entry, or a file/directory
   clash; a patch that removes/changes a `Licence:` line, adds a
   `File:` under context licence, or touches a path with a space;
   a repeated/conditional `PKG_VERSION` assignment; a builtin `cp`
   to a renamed file or of a directory; a kernel-firmware patch in
   an arch/version/`PKG_PATCH_DIRS` subdirectory. Each is a filed
   subject finding; the test-side point is that none has a
   regression test here, so fixing any of them is unguarded and
   reintroducing any is invisible.

2. **The helpers collapse duplicates, and nothing counts.**
   `by_path` (`:27-28`) is a dict comprehension over entries: a
   duplicate path (or a wrong-`load` twin filtered out by the
   default) silently overwrites. The downloads check builds
   `{d["name"]: d}` the same way. No assertion in the file counts
   entries or downloads. Mutation-verified green in this file:
   appending a duplicate of the first entry to the document,
   appending a spurious download, dropping every `LICENCE*`
   download, and reversing builtin/file entry order.
   `test_golden.py`'s full-document equality backstops all four —
   but only for the two fixture families' exact output; a duplicate
   arising from an unpresented input shape (finding 1's cross-kind
   duplicate, say) has no count or uniqueness assertion anywhere
   in this file to catch it.

3. **Dead condition vocabulary is codified as covered.**
   `test_remove_with_kernel_config_condition` (`:347-363`) hand-builds
   `kernel_config` and `firmware_package` fixes and asserts
   `condition_holds` honours them — but `read_fixes` can never
   produce either condition (subject review, dead surface). The
   test gives the document's `when` vocabulary a covered look while
   the reader shapes that actually occur — `else` branches, nested
   device ifs, a fix under the structural `find_file_path` if —
   are unpresented. If the vocabulary is kept, the reader half
   needs a producer test; as written, deleting the dead conditions
   from `condition_holds` is the only change this test would catch,
   and that is the change that should be free.

4. **Subset assertions where exactness is cheap; mutations pass.**
   `test_device_dat_replaces_package_lists` asserts the first list
   and `any.dat`'s absence, not the full list set (a surviving
   package `aarch64.dat` entry passes). Extra-firmware asserts
   `packages[0]["files"] == 1` and one entry's fields, not the
   package set or entry set. Downloads assert a subset by name
   (finding 2). `purpose` is pinned only for wifi/bluetooth:
   mutation-verified, forcing every `qcom/` path to `"other"`
   stays green. Dropping `kind`/`package` from the collect
   seen-key (cross-kind duplicates collapse to first) stays green.
   Removing origin dedupe (`if o not in …` → always append) stays
   green: no list repeats a pattern, so duplicate origins are
   unpresented.

## Medium-low

5. **Weak failure assertions.** `test_unknown_builtin_line_stops`
   asserts generic `Exception`, so any refactor accident
   (`TypeError`, `AttributeError`) passes as the intended stop;
   the sibling unknown-line tests assert `ImportError_` and message
   text. `main_quiet` discards stdout/stderr and the list-only
   `--check` is presented only in the no-difference case — a
   `--check` that always returns 0 passes this file (the differing
   case lives, if anywhere, in another suite). The without-WHENCE
   test asserts pattern presence/absence, not the entry set,
   licences or downloads of the unexpanded document.

6. **One fixture dialect, hand-maintained.** `rocknix-mini`'s
   package.mk states it follows one tag's shapes; two later shapes
   (one-line case branches, the real copy loop) are inline line
   lists in the test, so the fixture and the inline shapes can
   drift from each other and from ROCKNIX with only the guard hash
   — presented here for `makeinstall_target` only — to notice.
   Cleanup-script placement is presented at 3 of the
   `find_file_path` places the same file enumerates for `.dat`
   files. Extra-firmware is one flat file in one family folder:
   nested directories, a second family, and a missing-vs-empty
   folder distinction are unpresented.

7. **No count floor.** Deleting a test method (or a class) leaves
   the file green; discovery counts nothing. Same class as other
   queue suites; noted once.

## Checked / cleared

List order/read flags, origin order, driver classification boundary
cases, glob dot/slash rules, pattern-missing stop (exit 2 + message),
overlay replace/not-installed, patch with/without WHENCE entry,
binary/delete/rename patch stops, extra-firmware sums/URLs/unexpanded
record, fixes order and family/arch application, licence-follows-files
and shell-unescape WHENCE shapes, guard stop (exit 3), list-only index
contents and second-run stability. Builtin-scope mutation
(`scope: "pack"` for builtin entries) goes red, as does dropping
`purpose == "other"` entries.

## Refactors, in leverage order

1. Present the subject review's failure shapes as tests (else-fix,
   wildcard/duplicate case label, overlay/extra dotfile+symlink,
   dangling/cyclic/duplicate WHENCE, patch licence change, repeated
   `PKG_VERSION`, builtin cp rename/dir, patch subdirectory) —
   failing first where the subject is wrong, so the fixes land
   guarded.
2. Assert uniqueness and counts in this file: no duplicate
   `(path, load)` entries, no duplicate download names, exact
   entry/download sets for the fixture families — not relying on
   golden equality alone.
3. Either give `kernel_config`/`firmware_package` a reader producer
   test or delete the dead vocabulary and its test together.
4. Tighten subset assertions to exact sets (device-dat lists,
   packages, downloads, purpose table) and `assertRaises` to
   `ImportError_` with message; present `--check` differing.

## Gaps

Base-extract run, not `tests/run.sh linux` in-tree; mutations named,
not exhaustive; golden/guards/fwinstall suites read for dedupe, not
reviewed here; no real ROCKNIX tree beyond the fixture, so which
unpresented shapes occur upstream is taken from the subject review.
