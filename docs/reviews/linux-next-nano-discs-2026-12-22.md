# Adversarial review: `nano/NanoDiscs.cpp`

Review only; no fixes. Reviewed at queue base `373eaef6` (625 lines), with
`nano/NanoDiscs.h`, the `NanoMenuXmb.cpp` callers (`discGate`,
`discLaunchFile`, `discSettle`, `discWriteIndex`) and `nano/build/sources.txt`
placement ([core], line 148). The file is byte-identical at linux-next tip
`14b93135d`, so every finding stands at tip. Evidence: full read plus a
standalone ASan+UBSan probe build of the base extract (`NanoDiscs.cpp` +
`NanoJson.cpp`, `-lz`) exercising the shapes marked probe-verified.

Deduped against the `NanoDiscs_test.cpp` review already on PR #160: caps as
self-oracles, `corePath`/`path` divergence shapes, `ldciImagePath` foreign
same-tail adoption, unbounded `ldciIndex`/record indices (incl. the
`stashPath` overflow), record oversize reset/duplicates/`.tmp` symlink/short
write/no directory fsync/concurrent writers, swap failure presentation and
thumbnail pairing, the synthetic RZIP fixture, settings-parser dialect gaps,
`readSmall` shapes, and picker-maths invalid inputs are filed there and not
repeated. What follows is new subject-level material.

## Verdict

The design intent is unusually well documented and the safety direction is
mostly right: bounded reads, unknown state disc put aside rather than
resumed, renames never deletes, relabelling a misnamed stash instead of
restoring it, and the state's own content trusted over the record. The
weaknesses are identity: three different notions of "which game/disc" —
full playlist path in the record, file stem in the `.ldci`/state/stash
names, and bare file name inside state content — are treated as
interchangeable, and several parsers accept shapes that silently change
which disc a launch, a resume point, or a record entry belongs to.

## Medium-high

### 1. `.ldci`, auto state and stash identity is the stem; the record's is the full path

`ldciPath`/`statePath` (`NanoDiscs.cpp:500-504`, `239-243`) name files by
content stem inside one save/state folder, and `stashPath` derives every
put-aside place from that name. Nano's record, by contrast, is keyed by the
full playlist path (`recordKey`, `:530-536`), and `swapState`'s belief about
the auto state comes from that per-playlist entry. Two playlists with the
same stem in different folders (a generic `Game.m3u`, or the same title
kept for two systems/cores whose saves sort into one folder) therefore
share one `.ldci`, one `.state.auto` and one set of `.nano-disc<N>`
stashes, while each keeps its own recorded disc/state-disc. Picking disc 1
of playlist B when B's record says its state is on disc 1 plans `Resume`
over playlist A's auto state; the content check does not save it, because
A's state naming A's disc file matches none of B's disc names, so
`stateFileDisc` returns unknown (-1) and the recorded belief stands
(`:418-422`). Worse, when both games use generic disc names
(`Disc 1.chd` in different folders), A's state is positively attributed to
B's disc 1. RetroArch's own stem naming is inherited, but Nano's
record/swap layer adds a per-playlist belief on top of a shared file, and
nothing detects the collision. `preselect` has the same shape: B's chooser
reads A's `.ldci` index and time.

### 2. `ldciImagePath` adopts the first tail match, not the longest (probe-verified)

The spelling-adoption loop (`:485-499`) returns on the first disc whose
`/<line>` is a suffix of the recorded `image_path`. When one disc's line is
a suffix of another's — `G.chd` and `sub/G.chd` in one playlist — a file
naming `…/PSX/sub/G.chd` (disc 2, under another folder spelling) matched
disc 1's tail first: adopting for disc 1 returned disc 2's path unchanged,
and adopting for disc 2 returned `…/PSX/sub/sub/G.chd`. Both probe-verified.
The written `.ldci` then names a disc file that does not exist (or the
wrong disc), while `image_index` says the chosen one; which of the two
RetroArch believes decides the launch. This is distinct from the filed
foreign-folder same-tail shape: here the file is this playlist's own, and
the fix is longest-match (or exact folder-prefix transformation), not
provenance checking.

### 3. A disc is committed to before it is known to exist

`parsePlaylist` accepts any non-comment line as a disc: no existence, type
or shape check. Probe: an `https://…/G (Disc 1).chd` line becomes a local
disc at `<playlist folder>/https:/example.com/G (Disc 1).chd` (corePath
keeps `https://…`), and a directory or a missing file counts the same. Two
such lines are enough for `discGate` to open the chooser, and on the
RetroArch path `discLaunchFile` writes the record, writes the `.ldci` and
runs `swapState` (moving the resume point aside or restoring a stash)
before any existence check — the `romLaunchExists` check sits after the
`raM3u` block and only guards the standalone-disc path. A playlist whose
chosen disc was deleted/renamed, or whose lines are URLs, thus still
reorders the resume point and the record for a launch that then fails
inside RetroArch. The subject offers no validation seam (existence is
neither checked nor reported per disc), so the caller cannot cheaply
present "disc missing" in the chooser either.

## Medium

- **State attribution is any filename mention, and it overrides the
  record.** `stateContentDisc` (`:335-366`) returns a disc if any text run
  in the scanned content ends in `/<disc file name>`; probe: content
  holding only a "recent" path string naming disc 2 is attributed to disc
  2. `swapState` then replaces the recorded state disc with that reading
  (`:420-421`), and the relabel/move-out logic acts on it. The design's
  safe fallback is unknown; a stray mention (recent-path lists, core
  options, a second content path a core keeps) is the unsafe direction —
  a wrong attribution can resume, stash or relabel a state as another
  disc's, where unknown would have put it aside. Nothing requires the
  mention to be the current-disc path rather than any path the core
  remembers.
- **Disc-time identity is second-granular and future-trusting.**
  `stateDiscOf` (`:258-264`) recognises a RetroArch rewrite only when the
  `.ldci` mtime second is strictly later than the recorded one; probe: a
  same-second rewrite to disc 2 still reports the recorded disc 1 (the
  after-close path has nanoseconds, the next-launch path does not, and
  for cores whose states name no disc the record's word then decides the
  swap). Symmetrically, `preselect` (`:615-621`) trusts a future `.ldci`
  mtime absolutely: probe with `ldciTime` far in the future, the `.ldci`
  disc wins over a newer recorded launch, and keeps winning until wall
  time passes the file's date — a card written by a device with a wrong
  clock pins the chooser.
- **`recordKey` identity is lexical and case-sensitive.** Probe:
  `/storage/1234-ABCD/…` and `/storage/1234-abcd/…` key differently, as do
  `/storage/self/primary/…` versus the folded internal-storage spellings,
  and any symlinked or case-variant spelling on case-insensitive storage.
  The same playlist reached two ways gets two record entries with
  independent disc/state-disc beliefs, while both share the one stem-named
  state (finding 1). The Android spelling table also sits in [core]
  (`namespace android::nanodiscs`, `/sdcard`, `/mnt/media_rw` folding), so
  on Linux a real `/mnt/media_rw/<vol>` path is folded onto
  `/storage/<vol>` whether or not they are the same place there; path
  canonicalisation is platform policy and belongs behind the seam the
  rest of Nano uses.
- **Swap destinations are "free" when they are not regular files
  (probe-verified).** `fileExists` (`:374-377`) is regular-file-only, so a
  destination occupied by a directory or a broken symlink counts as free.
  Probe: stashing onto a `.nano-prev` directory fails the whole swap with
  the state left in place; `freePrevPath` (`:394-404`) picks a
  `.nano-prev2` directory and the move-out aborts (`ok=false`) even though
  `.nano-prev3` is free — the numbered-place search never retries past a
  failed rename. A broken-symlink destination is silently replaced by the
  rename, destroying the link. One stray directory (a user tidying saves,
  a sync tool) permanently blocks disc swaps for that game with only a
  log line.
- **Silent clamp-to-disc-1 defaults instead of failing closed.**
  `swapState` with `chosen < 0` or an empty `autoPath` returns the default
  `StateSwap` — `ok=true`, `step=None`, `stateUsed=-1` (probe) — which the
  caller reads as "settled, launch". `preselect` returns 0 for zero discs.
  `withDisc`/`ldciText` record a negative index as disc 0 (probe). Each
  caller currently bounds-checks, but the API's failure mode for an
  out-of-contract call is a confident wrong answer, in a file whose other
  paths are careful to say unknown.
- **Save-folder components are unvalidated, and a cfg comment disables
  the folder.** `saveFolder` appends `library` as a path component
  verbatim; probe: `library = "../../etc"` yields `/saves/../../etc`, and
  the `.ldci` write and state renames then happen there. The library name
  comes from the button-map table today, but nothing in the subject
  enforces the single-component contract its header implies. Separately,
  the cfg parser (`:181-241`, duplicated for save/state) does not strip
  inline comments: probe `savefile_directory = "/saves" # mine` keeps the
  quotes and comment in the value, `saveFolder` returns "", and the
  `.ldci`/state machinery silently switches off for that launch — disc 2
  then resumes disc 1's state, the exact failure m3u-8 exists to prevent,
  with no log. A boolean spelled `"1"` likewise reads as false, flipping
  sort-by-core off and pointing the state lookup at the wrong folder.
- **`writeRecord` inherits a pre-existing `.tmp`'s permissions
  (probe-verified).** The `0600` applies only on creation; a leftover or
  planted `nano_discs.json.tmp` at `0666` is truncated, written and
  renamed over the record, leaving the record world-writable. The record
  lives in `/data/system` today, which bounds the exposure, but the
  subject's contract ("written whole, temporary renamed over it") does
  not include the mode it actually guarantees.

## Cleared

- Bounded, non-blocking, regular-file-only small reads; playlist cap and
  99-disc cap; BOM/CRLF/comment/blank handling; `..` folding that never
  climbs above the root; backslash lines folded for `path`.
- Record write is temp-file + `fsync` + rename with `O_NOFOLLOW` on the
  temp; eviction keeps most-recent-last at `kMaxRecords`; `kKeep`
  preserves `sd`/`lt` across disc-only writes.
- Swap design: renames only, misnamed stash relabelled to its real disc or
  the unknown place, move-out before taking a place, never onto the place
  the current state is about to occupy; `planState` table is total.
- State scan is bounded in bytes read, bytes inflated and milliseconds;
  duplicate disc basenames and two-discs-named both yield unknown;
  `preselect` bounds both indices against the disc count.
- `extsAccept` is case-insensitive and dot-tolerant for the comma form its
  callers pass (the pipe form RetroArch core info files use is converted
  by the Linux seam before it arrives; probe confirms pipe form itself is
  not accepted here).

## Refactors, in leverage order

1. Give the stem-named files a collision check: when the record key for a
   playlist differs from the key that last wrote the shared
   `.ldci`/state, treat the state disc as unknown (put aside, never
   resume) instead of trusting the per-playlist belief.
2. Longest-tail match in `ldciImagePath`, or adopt a spelling only as a
   known prefix transformation of this playlist's folder.
3. Validate discs at parse/read time (exists, regular file, not a URL)
   and report per-disc validity so the chooser can show a missing disc
   and `discLaunchFile` can refuse before record/`.ldci`/swap commit.
4. Require stronger evidence for state attribution than any filename
   mention (e.g. the mention must be the only disc-shaped path and not
   part of a list), or demote a lone mention to a hint that cannot
   override a contrary record.
5. Carry `.ldci` mtime in nanoseconds through `readLdci`/`stateDiscOf`
   (as the after-close path already does) and distrust future mtimes in
   `preselect`.
6. Move path canonicalisation (`recordKey` spellings, case folding) behind
   the platform seam; keep [core] free of Android storage spellings.
7. Make destination-free checks `lstat`-based (any entry occupies the
   place) and let `freePrevPath` skip places whose rename fails.
8. Fail closed on out-of-contract indices/paths (`ok=false`, -1), and
   validate `library`/sort components as single path components; strip
   cfg inline comments or log when the save folder cannot be known.
9. Split the file: pure parsing/planning, the RZIP scan, and the
   filesystem effects (`swapState`, `writeRecord`) — the header's "pure
   helpers" claim currently covers renames and record writes; the
   save/state cfg parsers are one table-driven parser, not two copies.

## Gaps

No device or RetroArch run; caller behaviour read at base, not executed.
Whether real cores keep stray disc-path mentions in state memory (finding:
attribution) is assessed from the header's owner-state notes, not from
samples. Same-stem collision requires two same-stem playlists sharing a
save/state folder; frequency on real cards not measured. Tip identity by
blob diff (identical).
