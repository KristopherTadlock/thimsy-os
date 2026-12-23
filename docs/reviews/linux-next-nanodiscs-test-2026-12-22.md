# Adversarial review: `nano/test/unit/NanoDiscs_test.cpp`

Review only; no fixes. Reviewed at base `373eaef6` (769 lines, 31 tests).
The test, `nano/NanoDiscs.cpp` and `nano/NanoDiscs.h` are byte-identical at
linux-next tip `b7f38abd` and on PR #164 (`af0ddc04`), so every finding stands
at tip and survives #164. Evidence: full read of the test, the subject, its
header, the `NanoMenuXmb.cpp` callers (`discGate`, `discLaunchFile`,
`discWriteIndex`, `discSettle`) and the CI wiring; a standalone ASan+UBSan
build of the closure, **31/31 passed**; nineteen subject mutations, the
control red and **eighteen stayed green**; probes for unpresented shapes. The
suite does run in CI: `check-unit` includes it (closure needs `zlib.h`,
`nano/build/unit-closure.txt:26`), the workflow installs `zlib1g-dev` and runs
`tests/run.sh cxx`, and `tests/unit/test_nano_units.py::test_discs` also
builds it and checks test names — 30 of the 31 (see Medium).

## Verdict

Strong where it looks: exact playlist paths/labels/core paths for the shapes
presented, exact record contents and ordering, the preselect and state-plan
tables, and swap/relabel/move-out scenarios asserted by file contents, not
existence. False confidence is at the boundaries the fixtures never present:
the caps and constants are self-oracles or unpresented, playlist and
disc-index identity are one dialect deep, record persistence failure shapes
are sampled once, swap failure semantics and thumbnail pairing are barely
presented, and the RZIP fixture is the test's own writer.

## Medium-high

### 1. Caps and constants are self-oracles or never presented (mutation-verified)

No test presents a playlist of 100 discs, a playlist file past 256 KB, an
`.ldci`/record past 1 MB, or a state path near the 5 MB scan boundary.
Mutations that stayed green: `kMaxDiscs` 99→1000, `kMaxPlaylist`
256 KB→1 MB, `kMaxSmallFile` 1 MB→16 MB (`NanoDiscs.cpp:39-41`),
`kMaxRecords` 500→600 and `kStateScanBytes` 5 MB→6 MB (the tests loop/assert
in terms of the constants themselves, `NanoDiscs_test.cpp:287-296,427-437`;
the cap test's `G504` pins 500 from below only), and `kStateScanMillis`
400→400000 (the deadline is never asserted). Probe: 150 playlist lines parse
to exactly 99 discs, silently — the chooser, the recorded index and
`swapState`'s disc numbering all live inside that truncation, and nothing
pins where it falls. The one boundary that is presented (state content
truncated to `kStateScanBytes`) would pass at any value of the constant.

### 2. "ParsesEveryKindOfLine" is one dialect; `corePath` and `path` diverge unpresented

The presented lines (`NanoDiscs_test.cpp:106-132`) are BOM, CRLF, comments,
`./`, one backslash folder, `../`, and one absolute line; `corePath` is
asserted for three of the five. Probe-verified unpresented shapes where the
two paths disagree about what the disc is: `discs\G (Disc 1).chd` keeps the
backslash in `corePath` while `path` folds it; `\abs\G (Disc 2).chd` is
absolute in `path` (`/abs/...`) but joined under the playlist folder in
`corePath`; `C:\Games\G (Disc 3).chd` becomes a folder named `C:` under the
playlist. A playlist path with no folder (`G.m3u`) yields core/path
`/G (Disc 1).chd` — rooted, not relative. Lines `.` and `..` are kept as
discs labelled with the folder's name (`/a`, label `a`), `sub/` is a disc,
and `.chd` is a disc labelled `.chd`; deleting the empty-label skip
(`NanoDiscs.cpp:167`) stayed green. Duplicate lines, a NUL byte in a line
(the path then truncates at every C-string consumer), quoted paths and
`file://` lines are never presented. The caller hands `corePath` to
RetroArch's disc index file and `path` to standalone launches
(`NanoMenuXmb.cpp` `discLaunchFile`), so the divergence is the launch
identity, not a display detail. Folding `..` above the root and
`recordKey`'s folding are likewise unpresented (both mutations green;
`recordKey("/sdcard")`, `recordKey("/storage/emulated/0")` and
`recordKey("/mnt/media_rw/1234-ABCD")` keep their bare-prefix spellings,
so the same folder keyed with and without a trailing component differs).

### 3. Disc-index identity is a suffix match, and its index is unbounded

`ldciImagePath` (`NanoDiscs.cpp:485-499`) adopts the folder spelling of any
`image_path` that merely ends in `/` + a disc's line. Probe: a file naming
`/elsewhere/sub/G (Disc 1).chd` — another game's folder with the same tail —
makes the written path `/elsewhere/sub/G (Disc 2).chd`. The file's
`image_index` is never consulted: a file whose index says disc 2 and whose
path names disc 1 still donates its spelling (probe). The test's
foreign-folder case uses a different tail (`/elsewhere/Other.chd`,
`NanoDiscs_test.cpp:254`), so the same-tail shape is unpresented; deleting
the exact-match early return stayed green. Separately, `ldciIndex` accepts
fractional and huge numbers: probe `1.9` → 1 and `1e20` → `INT_MAX`
(`NanoDiscs.cpp:501-507`, via `NanoJson`'s `asInt`). `preselect` bounds the
index, but `stateDiscOf` and the `discSettle` after-close path pass it on as
`stateDisc`, and `swapState` then forms `stashPath(autoPath, INT_MAX)`,
whose `disc + 1` (`NanoDiscs.cpp:255`) is signed overflow. The same shape
arrives through a record entry's `sd`. The test presents only `-3`, a
string, and a missing key (`NanoDiscs_test.cpp:220-223`).

### 4. Record persistence: oversize reset, duplicates, and unpinned atomicity

Probe: a valid record past the 1 MB read cap reads as no record, and the
next `writeRecord` replaces it with a one-entry record — every playlist's
disc, state disc and times gone (`NanoDiscs.cpp:598-613`; the cap test's
500 short paths never approach the size where the cap and the read limit
interact). Duplicate entries for one playlist resolve first-wins in
`recordedEntry` and keep the first entry's `sd`/`lt` on update (probe);
neither shape is presented. Unknown root fields survive `withDisc` today,
but dropping them stayed green, so a future field has no pin. The file
test (`NanoDiscs_test.cpp:298-314`) asserts no `.tmp` is left and a missing
folder fails; unpresented: a symlinked `.tmp` (deleting `O_NOFOLLOW` stayed
green), a short/interrupted `write` (single call, no loop), `fsync`
(deleting it stayed green; the directory is never fsynced, so the rename's
durability is unpinned), an existing record with different permissions, and
two writers racing the same fixed `.tmp` name and read-modify-write cycle
(the overlay settle worker and a home launch both write this file). A
damaged record starting again is presented; a record that is a directory,
a symlink, or unreadable is not.

### 5. Swap failure semantics and thumbnail pairing are barely presented

The success and relabel paths are asserted by exact contents, which is the
suite's strength. The failure contract the caller depends on —
`ok`/`step`/`stashedAs`/`errno` deciding whether a launch may proceed over
the resume point (`NanoMenuXmb.cpp` `discSettle`) — is presented almost
nowhere. Probe: stashing onto a destination occupied by a directory returns
`ok=false, step=StashThenFresh, stashedAs=-2` with the current state left
in place; no test presents it, nor a restore that fails after the stash
succeeded, a relabel move that fails, `freePrevPath` exhaustion
(`prev2`..`prev99`, `NanoDiscs.cpp:394-404`), or a stash/auto path that is
a directory, a broken symlink, or a symlink to a state elsewhere
(`fileExists` follows links; `rename` moves the link). Thumbnail pairing:
probe-verified, stashing a newer disc-1 state with no thumbnail over an
older stash that has one leaves the old thumbnail paired with the new state
(`moveState`, `NanoDiscs.cpp:386-390`, only renames a thumbnail that
exists; its rename result is ignored, so a failed thumbnail move still
reports `ok`). The "never deletes" claim is asserted for states, not for
the thumbnails that preview them.

### 6. The RZIP fixture is the test's own writer; corrupt/cut assertions are weak

`rzip()` (`NanoDiscs_test.cpp:42-60`) is a synthetic writer sharing the
reader's assumptions; no real RetroArch state (or a byte fixture of one)
pins the framing. The reader ignores the header's chunk-size and total-size
fields, so a writer/reader disagreement there is invisible. Corrupt and cut
cases assert only size bounds (`NanoDiscs_test.cpp:411-437`): a reader
returning empty, or the wrong prefix, passes; the exact inflated prefix is
never asserted. Unpresented: a chunk length that truncates the zlib stream
mid-chunk, trailing bytes after the last chunk, a zero-length chunk, a
version byte other than 1, a disc path that lands across the scan cap or in
a later chunk than the first, and the 400 ms deadline under many small
chunks. Identity in the content is filename-only by design, but its shapes
are one dialect: probe-verified unknown (`-1`, the safe fallback) for a
backslash path, a quoted path, and a UTF-16LE path, while a lower-case
filename does match — and making the match case-sensitive stayed green, so
that behaviour is unpinned either way. `fakeState`'s strings sit at fixed
small offsets in 600 KB; the owner's real path sits ~4.4 MB into an 11.5 MB
state (header comment), a shape no fixture presents.

## Medium

- Settings parsing is one dialect: quoted exact keys with `"true"`/`"false"`.
  Making the boolean permissive (`value != "false"`) stayed green; duplicate
  keys, inline comments, CRLF, unquoted values, `TRUE`/`1`, and a value
  containing `=` are unpresented (`NanoDiscs.cpp:181-241`). `saveFolder`
  edges unpresented: content at the root, a library name containing `/`,
  an empty or relative `defaultDir`, `savefileDirectory` of `/`.
- `readSmall`'s regular-file check is deletable green (a directory read
  fails anyway); FIFO, symlink, unreadable, exactly-at-cap and growing
  files are unpresented for playlist, `.ldci` and record alike.
  `readLdci` sets the mtime from a `stat` after the read, so index and time
  can come from different versions of the file; the corrupt-file-with-mtime
  shape is unpresented.
- Picker maths is pinned at literal values for valid shapes, but invalid
  ones are unpresented: zero/negative dimensions return the 44 px floor,
  `pickerFirstRow` with `sel` out of range clamps silently, and
  `pickerVisibleRows` with a NaN or huge room/pitch ratio casts to `int`
  unchecked (`NanoDiscs.h` picker helpers).
- Harness: `readFile` returns `""` for both missing and empty
  (`NanoDiscs_test.cpp:30-38`), so content assertions cannot tell them
  apart; most tests do not assert the `TempDir` was created (an empty path
  would write at `/FF7.state.auto`); `fakeState` writes strings without a
  bounds check and `rzip` ignores `compress2`'s result. `check-unit` has no
  test-count floor, and `test_nano_units.py::test_discs` names 30 of the 31
  tests — `SwapStateMovesAStateOfAnotherDiscOutOfThePlaceItTakes` is
  missing, so deleting it is green in both harnesses.
- The caller seam is source-text only: `discGate`/`discLaunchFile`/
  `discSettle` ordering, the config lock, the after-close nanosecond
  rewrite check, raw/app-visible path conversion and the default-dir/library
  seam are asserted as substrings and call order in `test_nano_units.py`,
  never executed. This suite cannot see a settle that records the wrong
  disc after a failed swap.

## Cleared

- Exact paths, labels and core paths for the presented playlist shapes;
  playlist prefix spellings (`/sdcard`, `/data/media/0`, `/storage/<vol>`,
  `/mnt/media_rw/<vol>`); empty/one-disc playlists; reading through a
  resolve-as path; missing/non-playlist/directory playlist files.
- Save/state folder redirection for the shipped cfg, sorting by content and
  by core, empty/relative directories, in-content-dir precedence; `.ldci`
  round-trip with quoting, integer spelling, and folder-spelling adoption
  for the presented shapes.
- Record key unification for the presented spellings, replace-not-append,
  most-recent-last, cap eviction order, times, state-disc/`lt` kept across
  disc-only writes, damaged record restart, preselect tie/newer/older/
  out-of-range table, `stateDiscOf` never guessing from file age.
- RZIP round-trip exact at two chunk sizes, non-RZIP passthrough, bounded
  output; filename identity with playlist-path-only, two-discs-named and
  duplicate-name shapes returning unknown; the full `planState` table.
- Swap success paths by exact contents: stash/resume/restore round trips,
  trusting state content over the record, relabelling a misnamed stash,
  never overwriting a relabelled or put-aside state, moving a wrong-disc
  state out of the place being taken (including to `prev2`).
- Picker row pitch at literal values and the visible-window property over
  all small valid shapes. The suite runs in CI (`check-unit` with zlib
  installed; also built by `test_nano_units.py::test_discs`).

## Refactors, in leverage order

1. Pin the caps literally with boundary shapes (99/100 discs, 256 KB±1
   playlist, 1 MB±1 record/`.ldci`, scan-cap straddle, deadline), and make
   an oversize record fail loudly or read in full instead of resetting.
2. Bound disc indices where they are parsed (`ldciIndex`, record `disc`/`sd`)
   so no caller can form a stash path from an unbounded index.
3. Present the playlist dialect as a table asserting `line`, `path`,
   `corePath` and `label` for every row, including Windows-absolute, drive,
   dot, duplicate and NUL shapes; decide which of `path`/`corePath` is the
   identity and pin it.
4. Make `ldciImagePath` adopt a spelling only for a known prefix
   transformation of this playlist's folder, and present the same-tail
   foreign folder.
5. Present record persistence failures: symlinked `.tmp`, short write,
   concurrent writers, duplicate entries, unknown-field preservation.
6. Present the swap failure matrix the caller branches on (destination
   shapes, restore-after-stash failure, relabel failure, `prev` exhaustion)
   and thumbnail pairing when the newer state has none.
7. Pin RZIP framing with a real RetroArch state fixture; assert exact
   inflated prefixes for corrupt/cut chunks; present backslash/quoted/
   UTF-16 and near-cap path shapes.
8. Add the missing test name to `test_nano_units.py::test_discs` (or a count
   floor), and execute one caller-level settle scenario instead of
   source-text order assertions.

## Gaps

No device or RetroArch run; states are synthetic, so core-specific path
storage (which cores store the disc path, in what encoding, at what offset)
is assessed from the header's owner-state notes, not from samples. Caller
behaviour read, not executed. Tip/#164 by blob identity (identical).
