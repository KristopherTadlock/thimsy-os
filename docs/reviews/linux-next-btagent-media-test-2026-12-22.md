# Adversarial review: `linux/src/thimsy-btagent/tests/media_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (475 lines, 17 tests). The test and its
subject (`core/MediaBridge.cpp`/`.h`) are byte-identical at current
linux-next tip `3f3bc53d` (the tip's btagent delta is `Agent.h` plus
`agent_test.cpp`), so the findings stand at tip.

Deduped against the `DbusBus.cpp` review (registration/player lifetime on
the bus side, `stateNow` use in property replies, the add/remove helpers
being unit-tested here). Cited, not re-raised; what follows is this
file's own false confidence.

Run evidence: standalone ASan+UBSan build of the base extract (test +
`MediaBridge.cpp` + libthimsy `json.cpp`, stand-in gtest): **17/17
passed**, as root, so the reader test's `geteuid() == 0` arms ran here.
A combined run of twelve disjoint subject mutations (below) also passed
17/17. Ordering/parser/clock shapes probe-verified against the same
extract.

## Verdict

The centre is exact: all six method mappings and the three refusals,
status/seconds spellings, escaped metadata, nothing-loaded forwarding
nothing, buttons as exact key writes, a track's status/metadata/position
flags, the file read only on a new generation, position sent only on a
seek or a pause, unload clearing the player, the first track after a
game showing its title, `stateNow` counting on and capping at the
length, the meta reader refusing links/FIFOs/directories and capping a
large file, path links followed only when no other user can make or swap
them, an unreadable new track not showing the last track's title, and
the controller add/remove predicates. The weaknesses are identity and
composition: the Rig hands the bridge a world in which Nano's keys and
file change atomically under names both sides spell from the same
constants, the watch list that wakes the daemon is never named, and the
reader arms that model the production threat (root reading in nano's
folder) silently do not run where CI runs.

## Medium-high

### 1. Twelve subject mutations pass; several are whole behaviours

Each applied together in one rebuilt run, all green at 17/17:
`mediakeys::kWatched` drops `kPos` (duplicating `kDur`) — the list
`main.cpp` registers observers on is never asserted, so losing the seek
wake, or `kMeta`/`kKind`, is invisible because the Rig calls
`keysChanged()` by hand; `kState` renamed to
`sys.gammaos.nano.media.stat` — the Rig writes keys through the same
constants the bridge reads, so only `kCommand` (asserted as a literal
write) and `kMetaPath` (asserted as a literal read) are pinned to
Nano's spellings, while state/kind/pos/dur/meta can drift from
`NanoMenuMedia.cpp`'s strings together; `kSeekToleranceMs` 2000 → 500
(the seek presented is 50 s, the pacing presented is exact, so the
tolerance's value and its boundary — probe: exactly 2000 ms off sends
nothing, 3000 ms sends — are unpinned); `parseMeta` failure clears
artist and album (only title's preservation is asserted);
`secondsUs` refusing more than 6 digits (no valid value over 200 is
presented, so the 9-digit cap and its boundary are unpinned);
`kMaxLinks` 8 → 2 (every path presented follows at most one trusted
link before a refusal); `additionOffersPlayer` with no known adapter
requiring an `hci` path (the unknown-adapter arm is presented only on
the controller's own path and on `""`, never on a device object, where
the header's "only ever a controller's" assumption is the whole
argument); `method()` not forwarding while loaded-but-Stopped (buttons
are presented only while Playing and while nothing is loaded);
`stateNow()` not counting on when the length is unknown (radio/stream
length 0 is never presented); the metadata flag ignoring a length-only
change (every length change presented also changes the title, though a
stream's duration arriving late is exactly length-only); no position
flag on unload (the unload test asserts status/title/length, never the
flags or the position sent); and `stream` not counting as loaded (kinds
presented: music, radio, video, none — never `stream`, and never an
empty or unknown kind, which the subject treats as loaded).

### 2. The Rig's Nano is atomic; Nano is not

`Rig::play` writes the file, then state/kind/pos/dur, then the
generation, and calls `keysChanged()` once. Nano publishes
state/kind/pos/dur synchronously once a frame
(`nanoPublishMediaState`) and bumps `.meta` later, from a writer thread,
after the file rename. The intermediate state is therefore the normal
one and is never presented: probe-verified, a next track whose keys
land before the generation bump sends a metadata change carrying the
*old* title at the *new* length, then a second metadata change when
the generation arrives. The same gap at the first track (generation
still empty, equal to the bridge's forgotten one) reads nothing and
shows no title until the bump — also unpresented, as is a generation
bump whose file rename has not landed, two track changes coalesced in
Nano's single pending slot (the intermediate generation never exists),
and a kind/state change with no title change (music → radio under one
generation: nothing is sent, and buttons keep forwarding). Whether the
transient old-title/new-length pairing is acceptable on a remote is a
design question; the suite cannot see it either way.

### 3. The reader's production-threat arms do not run in CI, and say so nowhere

`TheMetaFileReaderFollowsNoLinkAnotherUserCanMake` models the daemon
(root) reading in nano's folder, but the two arms that are that threat —
another user's link in a sticky folder, and a link in a folder another
user owns — sit under `if (geteuid() == 0)`. CI runs unprivileged, so
both are silently skipped: no `GTEST_SKIP`, same test count, same
green. What CI does run has the reader owning every link and folder,
where `trustedOwner` accepts by `uid == geteuid()` — the arm production
never takes. (Here the suite ran as root and the arms passed; that is
this VM, not CI.) The mode arms are likewise one dialect: a
world-writable non-sticky folder is refused and a sticky one followed,
but group-writable non-sticky (0775, the shape a shared group folder
actually has), a trusted link in a group-writable sticky folder, and
the link-count cap (finding 1) are unpresented. A regression that
followed nano's link to a file of the meta name anywhere — the
CU-REVIEW-47 shape the test is named for — passes CI.

### 4. Position and clock edges are one shape

Position is presented pacing exactly, seeking far, pausing, and seeking
back while paused. Never presented: Nano's `.pos` running consistently
inside the tolerance (the remote stays ahead/behind by that much
forever, since `positionAt_` only moves on a send); `.pos` stopping
while still Playing (a wedged Nano: the counted position drifts past
the tolerance and the stale `.pos` is sent as a seek, repeatedly on
each later key change); `.pos` beyond the duration (probe: sent as
500 s on a 90 s track in `state_`, capped only in `stateNow`); a clock
step backwards (probe: `keysChanged` sends a position change, where
`stateNow` guards `since > 0` and `keysChanged` does not); and a
status change to Stopped while still loaded (title retained, position
sent, buttons still forwarding — the loaded-but-Stopped state finding
1's mutation hides in). `stateNow` is presented only Playing-with-length,
Paused, and nothing-loaded.

### 5. Metadata parsing is one dialect, and the file/key split is untested

`parseMeta` is presented with one well-formed file (quote/backslash
escapes) and three failures (empty, array, truncated). Probe-verified
shapes never presented: non-string title/artist (accepted, read as
empty — a file of `{"title":42}` is a successful read showing no
title, and no log line), an empty object (same), duplicate keys and
trailing garbage (both refused by the JSON parser, so the bridge logs
and blanks), `\u` escapes and raw control characters (Nano's escaper
passes control characters other than `\n\r\t` through raw, which is
not valid JSON — a title carrying one blanks the track), and missing
fields. The Rig always writes the same duration into the file and the
`.dur` key, so which one the bridge believes is unpinned (it is the
key; the file's `kind`/`dur` are ignored), as is a file whose kind
disagrees with the `.kind` key. Failure preservation is asserted for
title only (finding 1).

## Medium

- **Reader fixtures are partial where they assert.** The large file is
  checked by size only, not content (a reader returning the right
  number of wrong bytes passes); exactly-at-cap and one-over are not
  distinguished from far-over; an unreadable regular file, a file
  shrinking or growing mid-read, a read error, a socket/device at the
  name, and a hard link at the name are unpresented. Relative paths,
  a trailing slash, and `/` alone are unpresented (`//`, `.`, `..`,
  and `""` are). Both reader tests hardcode `/tmp` (ignoring `TMPDIR`,
  so a full or absent `/tmp` fails rather than skips), clean up by
  hand with unchecked `unlink`/`rmdir`, and leak the tree on any
  `ASSERT` failure — there is no RAII scratch dir here, unlike the
  compat tests.
- **Change flags are asserted in part.** Unload flags (finding 1),
  artist-only/album-only changes, a status change with no position
  movement, and repeated identical `keysChanged()` while Playing
  (idempotence is presented only idle and paused) are unchecked. The
  log is asserted once by substring (missing file) and once by count
  (unreadable track); the ignored-button log, a second unreadable
  generation logging again, and an empty-but-parseable file logging
  nothing (finding 5) are unpresented.
- **Construction contract unpresented.** Null `readFile`/`log` are
  guarded in the subject and never presented; a null clock is not
  guarded and also never presented. `FakeBus` records and returns; a
  bus that calls `stateNow()` from inside `playerChanged` (the D-Bus
  side answering a Get during the change) or a `Keys::set` that
  reenters `keysChanged` (the command key is not watched, but nothing
  here says so) are outside the Rig's world. `MapKeys::set` always
  succeeds and records; Nano clearing the command key, and a repeated
  identical command while the previous one is still set, are
  unpresented.
- **No count or name floor.** Deleting a test, or filtering through an
  inherited `GTEST_FILTER`, is green; the Makefile totals whatever ran
  and fails only on a failing or missing summary line. The
  root-only arms (finding 3) are the same mechanism inside one test.

## Checked and cleared

Method mapping/refusals exact; status spellings for the three Nano
states and empty; seconds for valid/empty/negative/fractional/
over-long; escaped title round-trip; nothing-loaded and stale-state
forwarding nothing; exact command writes in order; first track flags
and fields, second track metadata-only; generation-gated reads;
pacing/seek/pause/seek-back position behaviour; unload clearing
title/length and re-reading under a repeated generation; generation
reuse across Nano processes; `stateNow` counting, half-second
interpolation, pause standing, length cap, idle zero; reader refusing
final-component link, FIFO with and without a writer, and directory,
and capping a large file; trusted absolute/relative/`//`/`.` path
links followed, world-writable and via-trusted untrusted links refused,
sticky followed, file-as-folder/loop/`..`/empty refused, and (as root
here) other-owned link and folder refused; unreadable/gone file
blanking the new track and recovering on the next; controller removal
and addition predicates on the shapes presented; missing file keeping
Playing with a log line naming the path.

## Gaps

Base extract only, built standalone with the stand-in gtest (not the
btagent Makefile/CMake or CI); the suite ran as root here, so the
reader's other-owner arms were observed passing in the one environment
CI is not. Mutation evidence is one combined run of twelve, not each
isolated. No BlueZ/bluetoothd, D-Bus, Nano, or device run: Nano's
publish order and escaper were read from `NanoMenuMedia.cpp` at base,
not observed, and whether the transient title/length pairing reaches a
remote depends on the D-Bus side's property sends. Tip assessed by
diff (byte-identical), suite not re-run at tip. Extract cleaned up.
