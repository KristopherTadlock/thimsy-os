# Adversarial review: `installer/engine/crates/thimsy-engine/src/preseed.rs`

Queue base `373eaef6` (402 lines), review #438. At linux-next tip
`128b5ee5c` the file is +44/−7: the header no longer claims the wizard
reads the preseed yet, a conflicting existing file gets its own
`preseed_exists` code instead of `bad_input` (so `--force` is offered
only for the refusal it overrides), and tests pin both codes plus the
older-installer no-op. Those base shapes are fixed at tip and are not
re-raised; every finding below stands at tip (the tip diff touches
none of the paths involved; `catalog.rs` and `thimsy-prop.cpp` are
unchanged base→tip, `util.rs` only gains `strip_pid_tmp`). Review
only; no fixes.

Evidence: full read of the file, its callers (`cli.rs` `Preseed`
dispatch, `catalog.rs` `linux.profiles` validation,
`thimsy-installer/src/main.rs`), `util::read_small_regular`, the
consumer (`libthimsy/tools/thimsy-prop.cpp` `installSource` /
`addUnique`, `libthimsy/src/json.cpp` member handling), and
`installer/docs/engine-protocol.md`'s preseed section. Ran from a
base extract (`installer/engine` + `installer/catalog`, cargo
1.100.1): the module's own 7 tests pass, plus probe tests for
duplicate keys, non-UTF-8 existing files, marker shapes, BOM,
temporary-name exhaustion, root shapes, and concurrent writers
(extract deleted after). Deduped against PR #160: no target identity
/ arbitrary roots (probe confirms `.` and `/tmp` are accepted as
"mounted data partitions"), no consumer of
`ro.thimsy.install.profile` yet, and thimsy-prop accepting any keys
vs this file's strict three are the initial adversarial review's
preseed item; the third copy of the atomic-write pattern is the
storage review finding 11; the app offering `--force` for any
`bad_input` is the linux-card-screen review (fixed at tip by
`preseed_exists`). Cited, not re-raised. What follows is this file:
how it reads an existing preseed back, and what its success means.

## Verdict

The write path is careful: the profile is gated by both the global
list and the device's catalog offer, keys are the bare shape the
consumer prefixes, a `device.json` naming another device (or naming
none) refuses even an identical file and even with `--force`, links
and FIFOs at the marker/install file are refused in the open itself
(`read_small_regular`), a symlinked `thimsy/` is refused and
re-checked after `create_dir_all`, the temporary is exclusive-create
with stale-name retries, the file is `sync_all`ed before the rename
and the directory after it (Unix), a different existing file is kept
without `--force`, and the same device+profile from an older
installer is a no-op rather than a conflict. The weaknesses are in
the read-back: it parses JSON with last-key-wins semantics the
consumer does not share, treats one flavour of "different contents"
as unreplaceable, and its keep-existing guarantee is check-then-
rename with nothing holding the file still in between.

## Medium-low

### 1. Duplicate JSON keys: the installer and thimsy-prop read different preseeds

`check_install_json` (`:64-86`) deserialises into a `BTreeMap`, so a
repeated key keeps the **last** value; the marker check (`:126-140`)
does the same via `serde_json::Value`. The consumer preserves every
member (`libthimsy/src/json.cpp` object members are a vector) and
`installSource` feeds them to `addUnique`, where the **first** value
wins; `json::Value::find`, which other `device.json` readers use, is
also first-wins. Probe-verified: an existing
`{"device":"anbernic-rg-arc-d","profile":"medium","profile":"small"}`
makes `write_preseed(..., "small", false)` return `Ok` and keep the
file untouched — the same-device-and-profile no-op — while
thimsy-prop would seal `ro.thimsy.install.profile=medium`. The user
asked for small, the engine reported success (the CLI result even
names the requested profile), and the card still says medium to the
only reader that matters. The marker sibling: `{"id":"…-arc-s",
"id":"…-arc-d"}` passes this file's wrong-card check for the ARC-D
while first-wins readers see an ARC-S card. No installer writes
duplicates, so this needs a hand-edited or damaged file — exactly
the "someone else wrote it" case `check_install_json` exists for.
Reject duplicate keys in both parses (a visitor that errors on a
repeat), rather than picking a winner the consumer disagrees with.

### 2. A non-UTF-8 `install.json` can never be replaced, even with `--force`, and reports `internal`

The existing-file match (`:147-190`) is built on
`read_small_regular`, which reads with `read_to_string`. A file that
is readable bytes but not valid UTF-8 — truncated mid-character, a
UTF-16 save from a Windows editor, binary junk — fails that read, so
both `force` values return the context error "exists but cannot be
read; keeping it" (probe-verified; `code_of` gives `Internal`, since
no `EngineError` is in the chain). That contradicts the file's own
precedents: a too-large file is explicitly "different contents: kept
without force, replaced with it", and a parse-failing text file is
likewise replaced under `--force`; the protocol doc says the same
("an existing different file is kept unless `--force`"). Encoding is
the one difference `--force` cannot override, and the app cannot
even offer the override, because the code is `internal`, not
`preseed_exists`. The only remedy is deleting the file by hand —
on the mounted card the user may not know to look at. Read bytes
and treat invalid UTF-8 as different contents (the bytes were read
fine; this is not the deliberate keep-an-unreadable-file case), or
at minimum give it the conflict code. The same `Internal` leak
covers the marker's too-large / not-regular / non-UTF-8 refusals
(`:119-125`, probe-verified) where an unparseable marker correctly
gets `bad_input`, and every I/O failure in the write itself
(`create_dir_all`, temporary create/write/rename, `:192-245`): a
full or read-only card reports `internal` instead of `write_failed`
/ `not_enough_space`.

### 3. The keep-existing guarantee is check-then-rename: concurrent writers both "succeed"

Nothing serialises `write_preseed` against another writer of the
same root, and the rename at `:232` replaces whatever is at
`install.json` when it lands, not what was checked at `:147-190`.
Probe-verified: two threads preseeding `small` and `medium` on a
fresh root, neither with `force`, both returned `Ok` in 52 of 60
trials — last rename wins, the other choice is silently lost, and
both CLI results claim their profile was saved. The same window
lets a file swapped in after the check (by the user editing the
card, a sync tool, a second installer) be overwritten without
`--force`, and a `device.json` swapped after `:119-145` voids the
wrong-card check. The comment at `:193-196` acknowledges the
`thimsy/` link-swap race and names the missing `openat` handle;
the content race beside it is not mentioned. The app serialises its
own jobs, so this is the CLI/direct-caller and card-edited-while-
mounted surface, but "an existing different file is kept unless
force" is stated unconditionally in the doc comment and protocol.
A no-replace rename when `!force` (and re-checking identity after
it), or a lock beside `install.json`, closes the common case.

## Low

- **`check_install_json` is laxer than its doc and than the
  consumer.** It accepts any subset of the three keys, including
  `{}` and empty values (probe-verified), and device/installer
  values with spaces, `=`, or leading/trailing blanks — only length
  and control characters are checked (`:77-79`). Empty values are
  dropped by the consumer's `addUnique`, so a same-device+profile
  file with `"installer":""` (or junk like `" x "`) is kept as-is
  even under `--force`, sealing a meaningless
  `ro.thimsy.install.installer`. And `install_json` never runs its
  own output through the checker: `device.id` is trusted, while
  catalog validation checks ids only for duplicates, not charset or
  the 91-byte property limit — a future catalog id that breaks
  either produces a file this module's own checker would refuse.
  (The bundled catalog's ids are all clean today.)
- **Temporary-name exhaustion wedges with `internal`, and stale
  temporaries are never cleaned.** Sixteen planted or stale
  `install.json.tmp.<pid>[-n]` names make the write fail with "no
  free temporary name" as `Internal` (probe-verified). Predicting
  the pid makes planting unlikely, but a cut run's temporary is
  left in `thimsy/` forever — the retry logic steps around its own
  pid's names and nothing ever removes another pid's — so the data
  partition accumulates `install.json.tmp.*` litter across crashed
  runs. A BOM'd `device.json` is the same flavour of wedge:
  `serde_json` rejects the BOM, so a marker a Windows editor
  re-saved refuses as "does not name a device" even with `--force`
  (probe-verified), while a BOM'd `install.json` at least yields to
  `--force`.

## Cleared

Profile gating (global list + per-device catalog offer, unknown vs
unoffered distinguished); Android-only device refused; bare-key
shape and 91-byte/control-character value limits matching the
consumer; foreign/full-property keys refused; wrong-card marker
refused before the identical-file no-op and under `--force`;
unparseable/no-id marker refused under `--force`; missing marker
allowed (documented blank-root flow); symlinked `thimsy/` refused
and re-checked after creation; marker/install links and FIFOs
refused in the open, never followed or blocked on; oversized
existing file kept without force, replaced with it; older-installer
same choice is a no-op; exclusive temporary (planted link at the
temporary name never followed), stale temporary stepped around;
file `sync_all` before rename, directory `sync_all` after (Unix);
temporary removed on write failure; sorted keys, trailing newline;
run-logging and result shape in the caller.

## Gaps

Base extract only: module tests plus probes, not the full workspace
suite or CI; Linux only — Windows reparse-point handling, rename-
over-existing, and FAT/exFAT card behaviour are reasoned from
`read_small_regular` and `std::fs::rename`, not run; no real card,
mounted ext4/FAT data partition, or first-boot consumer run (the
duplicate-key disagreement is shown against `thimsy-prop`'s source
semantics, not a booted device); the concurrency probe is threads
in one process (distinct pids in the real CLI only widen the
window); crash durability of the rename on FAT not power-cut
tested; tip delta checked by diff, tip tests not re-run.
