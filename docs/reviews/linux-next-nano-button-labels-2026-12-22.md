# Adversarial review: `nano/NanoButtonLabels.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (487 lines). At current linux-next
tip `3f3bc53d` the file is 482 lines: `labelsPath`'s `rawForRoot`
storage translation is deleted there (header and test likewise), so
finding 6's path-translation half is base-only; everything else is
unchanged and stands at tip. Deduped against PR #160: the
NanoMenuButtonMap review already filed this file's 4 MiB DOM
amplification / quadratic `clearFor`+`alsoRemove`, `writeEdit`
succeeding past its own read cap and bricking the file, and the
fixed-`.tmp` concurrency/hardlink/mode shapes — cited, not
re-raised. The NanoButtonMap.h review filed the surrounding label
plumbing. Below is this TU: key identity, the file dialect it
accepts, and the failure shapes at its edges.

Evidence: probe-compiled from a base extract (the TU plus real
`NanoJson.cpp`, stub reader/arcade headers) and run: duplicate-key,
duplicate-item, version-shape, disc-token, Unicode-stem,
invalid-UTF-8 and `clearFor` shapes below are probe-verified where
marked; the FIFO shape was run against `readLabels` with a 2 s
timeout. The suite itself was not re-run; its 11 tests are all
name-pinned in `tests/unit/test_nano_units.py`.

## Architecture verdict

The centre is right and the rules are stated where they are
implemented: one pure-ish `[core]` TU owning label cleaning, group
folding, per-game keys and the one JSON file; damaged/newer files
never overwritten; bounded, `O_NOFOLLOW`, regular-file-only reads;
tmp + fsync + rename + folder fsync at 0600; empty file is no file;
a no-change edit writes nothing; duplicate game items merged in one
pass. Weaknesses are identity and dialect: the same game, control
or file content keys differently depending on spelling, copy order
or which reader asks, and several hand-edited shapes the header
promises to preserve or refuse are silently rewritten, resurrected
or accepted as version 1.

## Medium-high

### 1. Duplicate keys resurrect: an edit can report success and not take

`njson` keeps duplicate object keys in order, and this file never
dedupes within an object. Probe-verified: editing `a` in
`{"labels":{"a":"old1","a":"old2"}}` writes
`{"a":"new","a":"old2"}` (`labels.set` replaces the first), and
`parseLabels` — which assigns in order, last wins — reads back
`old2`. The save returns `kOk`, the rebuild shows the old label,
and re-editing repeats it forever. The same shape defeats removal:
`alsoRemove` erases only the first `a`, leaving `"a":"2"` to show
again (probe), so a reset that `clearFor` computed correctly does
not clear. Duplicate top-level keys split the readers the same
way: `{"version":1,"version":2,"items":[…],"items":[…]}` parses
as version 1 over the first `items` (probe), an edit rewrites the
first pair and preserves the second verbatim, so any other reader
taking the last occurrence (the common JSON convention, and
`parseLabels`' own rule for label keys) sees a different version
and a different label set than this TU wrote.

### 2. Duplicate game items: read and edit disagree about which copy wins

`parseLabels` iterates every item for the game and assigns, so the
**last** copy's label is what shows (probe: `first`/`second` reads
`second`). `applyEdit`'s merge keeps the **first** copy's labels
and drops the rest of the later items. So any unrelated edit to
that game silently flips the shown label from `second` to `first`
(probe), and the later copies' unknown fields, `title`, `rom` and
`updated` are discarded — against the header's "unknown fields of
the file and its items are kept", which the test pins only for a
single item. The merge comment frames duplicates as a hand edit;
the two halves of this file treat that hand edit oppositely.

### 3. The version guard accepts every non-number spelling of "newer"

`parseRoot` reads `version` with `getInt("version", 1)`, so only a
JSON number counts. Probe-verified: `"version":"2"`, `null` and
`true` all parse as version 1, are writable, and are `fileMovable`
— a newer Thimsy (or a hand edit) writing the version as a string
loses the never-write guard entirely, and `applyEdit` then stamps
`1` over it. Fractional and non-positive numbers are likewise
accepted as this version (`1.9`, `0`, `-5` all writable; `2.9`
reads newer only by truncation). The guard the header describes —
"version > 1: read, never written" — holds for exactly one
spelling of the field.

### 4. A FIFO (or device) at the labels path hangs the reader forever

`readBounded` opens `O_RDONLY | O_CLOEXEC | O_NOFOLLOW` with no
`O_NONBLOCK`, and only fstats for regular-file-ness after the open
returns. Opening a FIFO for reading blocks until a writer appears:
probe-verified, `readLabels` on a FIFO did not return within 2 s
(and by construction never returns). The path is on the card in
store mode (`<ES-DE>/nano/button_labels.json`), the read happens
on the UI thread at map open and again per edit, and the same hang
gates `writeEdit` before it can report anything. The regular-file
check exists; it is simply on the wrong side of a blocking open.
A character device that blocks on read is the same shape one step
later.

### 5. Game identity is spelling-deep, and falls back to a different key

The stem rule lower-cases ASCII only and collapses spaces, so one
game keys apart on spellings a library plausibly holds both of:
probe-verified `POKÉMON` vs `Pokémon` (`É` never folds; composed
vs decomposed forms likewise), and disc tokens outside the one
dialect — `(Disc 01)`, `(Disc 1 of 02)` (a leading zero in either
number keeps the whole token), `[Disc 1]`, `- Disc 1`, `(Disc1)`,
double spaces — each disc then keeps its own labels, against the
header's "any disc of a game keeps its labels". Underscore/hyphen
vs space and a second extension (`Game.tar.gz` → `game.tar`) split
the same way. Worse, the strong identities fall back silently:
a Dolphin/PSP/arcade game whose disc id or set cannot be read
*this* time keys by stem instead of `dolphin:`/`psp:`/`arcade:`,
so labels set under one key are invisible under the other and the
editor happily creates a second item for the same game; nothing
ever merges them. The system half has the same split: with a
catalog, `knownSystem` canonicalises folder aliases; without one
(the Dolphin reader passes `nullptr`) the raw folder is
lower-cased, so an alias-spelled system keys differently by which
path built the map.

### 6. Android paths and facts in `[core]`, no seam (base; partly tip-fixed)

The TU is `[core]` — compiled for Linux — in `namespace android`,
with `kInternalPath = /data/system/nano_button_labels.json`,
`/storage` → `/mnt/media_rw` / `/data/media/0` translation for
drastic-nano-as-root, and English `statusText` the menu shows
untranslated. The Linux caller passes an ES-DE dir only in store
mode and `""` otherwise, so off-card Linux reads and writes the
Android internal path by construction; there is no StorePaths-style
seam for the internal location as there is for the readers' paths.
At base the translation also misses its own edges (probe):
`/storage/emulated/0` with no trailing slash becomes
`/mnt/media_rw/emulated/0/…`, and `/storage/self/primary/…` is
excluded from translation and handed to root as-is. Tip deletes
`rawForRoot` and its caller, closing the translation half; the
internal path, namespace and status text stand at tip.

## Medium

- **`cleanLabel` keeps invalid UTF-8 it claims to drop.** `seqLen`
  checks lead-byte ranges and continuation bytes only, so
  surrogate (`ED A0 80`), overlong (`E0 80 AF`, `F0 80 80 AF`) and
  past-U+10FFFF (`F4 90 80 80`) sequences pass through verbatim and
  count as characters (probe) — the header promises broken
  sequences are dropped and the cut never splits a character, and
  these bytes then reach the text renderer and the JSON file
  (where `njson` re-emits them raw). Bidi controls (U+202A–202E,
  U+2066–2069) and zero-width characters are likewise kept in a
  24-character label; NBSP is neither space nor trimmed.
- **Non-object `labels` and non-string values are destroyed, not
  refused.** An item whose `labels` is a string/array reads as no
  labels and an edit replaces it with an object, discarding the
  content (probe); label values that are not strings read as
  absent, and if they are all the item has, an edit removes the
  whole item including its unknown fields (probe). The
  damaged-file rule protects unparseable files, not parseable
  files in a dialect this TU does not speak.
- **Blank is only blank under the cap, and BOM is damaged.** A
  whitespace-only file over 4 MiB fails `readBounded` before the
  blank check, so it is `kDamaged` and locks editing instead of
  "no file" (probe); a UTF-8 BOM — the common hand-edit artefact —
  makes the whole file damaged and never overwritten (probe),
  with the same lock-out and no recovery path in the UI.
- **`groupOf` folds any colon id, and only one level.** Any
  control with a colon outside `name:`/`pad:`/`axis:` groups to
  its prefix (`button:1` → `button`, probe), so a label stored
  for the prefix names every such control and `clearFor` on the
  prefix removes them all, whether or not the reader meant an
  anchor direction. Conversely `A/Up/Up` groups to `A/Up` only,
  and `lookup` never recurses, so a label on `A` does not reach it
  (probe); `/up` lower-case never groups.
- **`clearFor` reset removes a group label that was not shown.**
  When both the control's group and an alias's group are labelled,
  `lookup` shows the control's, but reset adds both groups
  (probe), so the alias group's other rows lose their label to a
  reset of a row that never displayed it.
- **Durability and mode are reported, not verified.** The folder
  fsync and the post-rename `chmod 0600` results are ignored, as
  is `close(fd)` after fsync, so `writeEdit` returns `kOk` where
  the rename may not be lasting or the file may keep a wider mode
  (the pre-existing-tmp half is already filed). A freshly made
  `nano/` folder is never fsynced in its parent. A path with no
  `/` makes `dir` the whole path, so the folder fsync silently
  targets the file itself and is skipped.
- **`applyEdit` leaves `*out` stale on error** (probe: untouched
  on `kNoGame`, likewise damaged/newer), where `parseLabels`
  clears first; a caller that reads `out` without checking the
  status writes the previous edit's text. `exists=false` ignores
  `text` entirely, and `exists=true` with blank text is damaged
  here but "no file" in `writeEdit` — the two entry points
  disagree on the same input. An edit with an empty control and
  non-empty text against an existing item updates
  title/rom/updated and writes, changing no label.
- **Identity fields are unvalidated.** Game keys, control ids,
  title and rom are stored verbatim (control characters, NUL via
  `\u0000`, unbounded length — the size consequence is already
  filed); `updated` is a double, so a far-future `now` loses
  integer precision and a negative one is written as-is.

## Checked and cleared

Exact centre, pinned by the suite (all 11 tests name-pinned in
`test_nano_units.py`, no count-floor gap there): game keys for
Dolphin/PSP/arcade/ROM/app including disc forms and `keySystem`
precedence; label cleaning at the 24-character boundary in
Japanese and emoji; group/alias lookup order; store round-trip at
0600 with no tmp left; unknown root/item fields kept on a normal
edit; newer and damaged files byte-for-byte untouched; oversize
file refused; empty/blank file restarted; no file made for a
no-op; row-edit clearing through `alsoRemove`; `fileMovable`
refusing version 2 and non-array items; path selection for
internal, card, and (base) root translation. Read side: bounded
whole-file read with the cap re-checked while reading, symlink
final component refused as damaged rather than followed, missing
vs damaged distinguished by errno, labels cleaned and
empty-dropped on parse, duplicate game items merged in one pass
(the quadratic shape was already fixed in-tree).

## Gaps

Probe extract only: stub reader/arcade headers, so `dolphinDisc` /
`pspDiscId` / arcade table behaviour and `knownSystem`'s alias
table are assessed from call sites, not run; no device, card,
drastic-nano or Linux run, so whether `/data/system` exists or is
writable in the Linux layout, and how the renderer handles the
invalid UTF-8 `cleanLabel` passes, are by construction. Suite not
re-run here (11 tests read, harness pins read). Tip assessed by
diff (`labelsPath` translation deleted; rest byte-identical in
substance), not re-probed at tip. Extract cleaned up.
