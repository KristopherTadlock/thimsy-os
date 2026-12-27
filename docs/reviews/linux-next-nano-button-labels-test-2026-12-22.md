# Adversarial review: `nano/test/unit/NanoButtonLabels_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (467 lines, 11 tests). At
linux-next tip `3f3bc53d` the file is 464 lines: the two
`labelsPath(..., true)` root-translation assertions are deleted
with the subject's `rawForRoot`, so finding 6's translation half is
base-only; everything else stands at tip. All 11 tests are
name-pinned in `tests/unit/test_nano_units.py`, and the program is
in `nano/build/unit-closure.txt`.

Deduped against PR #160: the `NanoButtonLabels.cpp` review already
filed the subject defects (duplicate keys/items resurrecting or
flipping, the version guard's one spelling, FIFO hang,
spelling-deep game identity and silent key fallback, Android
paths in `[core]`, invalid UTF-8 kept, non-object labels
destroyed, BOM/blank-over-cap lock-out, `groupOf`/`clearFor`
edges, unverified fsync/chmod, stale `*out`). This review is the
suite: which of those shapes it presents (almost none), and what
else stays green when the subject changes underneath it.

Evidence: built from a base extract with the real helper TUs
(`NanoButtonMap*`, `NanoJson`, `NanoSystemsHeal`,
`NanoEsdeSystemName`, engine helpers, filejob stubs) under
ASan/UBSan: 11/11 passed. A combined run of 15 disjoint subject
mutations (below) also passed 11/11.

## Architecture verdict

The centre is exact where it names things: each game's key
(Dolphin/PSP/arcade/ROM/app, disc-token forms kept and dropped,
`keySystem` precedence, unknown/browser/none refused), label
cleaning at the 24-character boundary in Japanese and emoji,
group/alias lookup, the store round-trip at 0600 with no tmp
left, unknown root/item fields kept, newer and damaged files
byte-for-byte untouched, oversize refused, empty/blank restarted,
no file made for a no-op, row-edit clearing through `alsoRemove`,
`fileMovable`, and path selection. Weaknesses are identity and
failure shapes: the fixtures are one dialect each, several
orderings are presented with only one side populated, the write
failure path is never made to fail, and the composition the
production caller actually uses (a catalog, a store-mode path
written to) never occurs.

## Medium-high

### 1. Fifteen disjoint subject mutations stay green

One combined run, all 11 tests passing, with: `axis:` losing its
`groupOf` exemption (only `name:`/`pad:` are presented);
`lookup` checking an alias's group before the control's own group
(the two are never both populated); `statusText` for `kIoError`
and `kNoGame` replaced (only damaged/newer texts are asserted,
and `kOk`/`kMissing` emptiness likewise); the read open dropping
`O_NOFOLLOW` (no symlink is ever presented, though the subject
review cleared symlink refusal as a behaviour); the post-rename
`chmod 0600` and the folder fsync deleted (0600 is asserted only
on a fresh file, where the tmp open already made it so; a
pre-existing wider-mode file is never edited); `parseLabels` not
cleaning stored labels (every stored label arrives via
`writeEdit`, which cleans on the way in; a hand-edited dirty
label is never read back); `updated` written only when `now` is
non-zero (asserted once, on the first write; later edits in the
suite carry the default `now = 0` and their effect on
`updated`/`title`/`rom` is never read); `gameKey` ignoring the
catalog entirely (every call passes `nullptr`, so
`knownSystem` canonicalisation — the production path — is
unpresented); `clearFor` clearing aliases only on reset (the
alias case presented is a reset; a non-reset row edit over an
alias's label is not); `fileMovable` requiring version exactly 1
(version 0 and the string/null spellings are unpresented);
`labelsPath` stripping one trailing slash instead of all;
`cleanLabel` keeping C1 controls (only `\x01`/`\x7f` and U+2028
are presented); and `writeEdit` never creating the card's
`nano/` folder (no test ever writes to a `labelsPath` store-mode
path — `Path` asserts the string, `Store` writes beside the
scratch dir).

### 2. The write failure path is never presented

`kIoError` is asserted nowhere: no unwritable directory, no
tmp-path obstruction, no rename failure, no full-card shape. The
suite's atomicity evidence is success-side only (0600, no tmp
left after a good write). A write that fails after the tmp is
created — tmp left behind, original truncated, status reported
as success — is exactly the shape the header's "the file is as
it was" promises against, and nothing here would catch it.
Likewise `readLabels` on a directory, a FIFO, an unreadable
file, or a symlink: the damaged/missing distinction is presented
only for absent, blank, unparseable, wrong-shaped and oversize
regular files.

### 3. TempDir failure aims the suite at the host root

No test checks `TempDir::path()` is non-empty, and `realDir`
falls back to the empty path itself. If `mkdtemp` fails (bad
`TMPDIR`), `GameKeys`' `writeFile` creates
`/data/media/0/ROMs/...` on the build host and `Store` writes
`/nano_button_labels.json` — as root (this VM, some CI) that
succeeds and the tests pass against host state; unprivileged it
fails as a subject-looking error. The helpers compound it:
`writeFile` ignores `mkdir` and stream failure, and `slurp` of a
missing file returns `""`, so assertions of the form "the game
key is gone from the text" also pass if the file was deleted
outright.

### 4. GameKeys composition is one shape

The catalog is always `nullptr` (finding 1), `ReaderEnv` has
only `root` set, and the disc fixtures are one dialect each: a
raw Wii/GC header at offset 0 and a PBP with one SFO entry. The
fallback shapes the subject review filed — Dolphin/PSP/arcade
identity unreadable this time, keying by stem instead — are
presented only for a `.wad` with no header; a missing or corrupt
Dolphin disc, a PSP ISO/CISO, an unknown arcade set, and a
region-variant disc id sharing the key are not. The arcade card
path's file is never created, so nothing pins that the set key
does not depend on the file existing. `romStem` is exercised
only through `gameKey`; dotfiles, trailing dots and
second-extension stems are unpresented.

### 5. The filed subject defects are almost entirely unpresented

Of the `NanoButtonLabels.cpp` review's findings, the suite
presents none of: duplicate label keys, duplicate game items
with overlapping labels (the merge case presented has disjoint
labels), non-number version spellings, FIFO/device at the path,
Unicode/disc-token identity splits, invalid UTF-8 beyond one
truncated sequence, non-object `labels`, BOM, `groupOf` colon
and two-level shapes, `clearFor` removing an unshown alias-group
label, or `applyEdit` leaving `*out` stale. `ApplyEditOnText`
covers two happy shapes; `exists=false` with text, blank text
with `exists=true`, damaged/newer/no-game through `applyEdit`,
and `parseLabels`' damaged/newer/no-game statuses are absent.
The suite therefore reads as pinning the header's promises while
the shapes that break them sit outside it.

## Medium

- **Ordering presented one-sided.** Own-beats-group is pinned;
  own-beats-alias, alias-beats-group and group-beats-alias-group
  are not (finding 1's lookup mutation). `userLabelFromGroup`
  with an alias carrying the label, and `clearFor` content order
  when several sources contribute, are likewise single-shape.
- **Store assertions are substring-deep.** Title/rom/updated and
  unknown fields are `find` checks; a second copy of a field, a
  field moved to another item, or `version` stamped wrong would
  pass. The exact serialised form is never compared, so field
  order/duplication regressions are invisible.
- **CleanLabel boundary shapes.** Exactly-24 with trailing
  spaces, a space as the 24th character, NBSP, bidi/zero-width
  controls, embedded NUL, and overlong/surrogate sequences are
  unpresented; the emoji/Japanese cases assert byte size, not
  content.
- **Harness skip shape.** The name pins are complete (11/11),
  but the whole `test_button_labels` case skips when OpenSSL or
  zlib headers are absent — needed only by the helper TUs, not
  the subject — and the reduced host runs that lack them lose
  the suite silently. There is no count floor beyond the names.

## Checked and cleared

Exact centre, as in the verdict. The disc/PBP fixtures are real
header shapes read by the real readers, not stubs; the
damaged/newer byte-for-byte checks compare whole file text; the
oversize case is built from the subject's own `kMaxFileBytes`
constant (so a cap change moves both sides — noted, not filed);
`RowEditsClearWhatWouldShow` drives `clearFor` + `writeEdit` +
`lookup` composed, not each in isolation.

## Gaps

Base extract only, with the filejob log/i18n stubs and a
stand-in gtest, not Soong/CMake or a device; mutation evidence
is one combined run of 15, not each isolated; TempDir-failure
shape is by construction (not executed — this VM runs as root,
the privileged case); tip assessed by diff, suite not re-run at
tip. Extract cleaned up.
