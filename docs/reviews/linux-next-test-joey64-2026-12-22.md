# Adversarial review: `tests/unit/test_joey64.py` (663 lines)

Queue base `373eaef6`; linux-next tip `fe5b0e7a` changes the file +18/−5
(padmerge56 player-slot assertions in `test_controls_are_by_position`,
per-file used-controls expectations, `joey64_player` added to the
defined-only-in-seed list). None of the findings below are addressed there;
they stand at tip. Review only — no fixes.

Suite run from a base extract: **40 tests, 39 passed, 1 skipped**
(`test_androidx_reads_the_settings_file_as_joey64_types_it` — no AOSP
DataStore jar on this machine). Wired into CI via `tests/run.sh quick`
(unittest discover over `tests/`, host-tests workflow).

## Verdict

One of the stronger data+hook suites in the queue. The first-run hook is
actually executed under `sh` against a temp `/data`/`/sdcard`/`/storage`
with grant/card/link/FIFO/used-profile shapes, the split-vs-pre-split
golden compares trees, modes and calls across 12 card/grant/used
combinations (which indirectly pins every seeded byte — mutating
`ffSpeed`, the stick, or swapping Next/PrevSlot all go red through it),
and the DataStore file is checked against androidx's own parser when the
jar exists. The weaknesses are the shapes around that core: partial
profiles that are neither fresh nor used, grant timing/retry behaviour
the instant-answer stub cannot present, failure arms whose errors are
swallowed, and data checks that assert substrings rather than values.
15 mutation/shape probes: 8 stayed green.

## Findings

### Medium

1. **Partial profiles fall between fresh and used, and one is silently
   wrong.** The guard keys only on the DataStore file existing.
   Probe-verified shapes never presented:
   - `shared_prefs/data_folder.xml` alone (card in): the old XML is kept
     while the seeded DataStore `data_folder` points at the card — the
     two records of the data folder disagree, and `data_asked` skips the
     question that would reconcile them.
   - `shared_prefs` as a regular file: the hook exits 0 with
     `data_asked`/`data_folder` seeded and no `data_folder.xml` written
     (mkdir/printf failures are unchecked) — Joey64 keeps its data
     internally and never asks, the exact failure the XML exists to
     prevent.
   - `files/datastore` as a regular file: controls are written and both
     grants are taken, then `mkdir -p` fails and the hook returns 1 —
     a half-seeded profile whose next run re-asks grants over existing
     controls. `SeedBox.run` asserts rc 0, so this shape cannot be
     presented without harness work, which is presumably why it isn't.
2. **Grant timing and retry are unpresented.** The stub answers instantly
   and correctly. Deleting the retry (`for n in 1 2` → `for n in 1`) and
   deleting the 30 s net-generation wait both stay green
   (mutation-verified). Never presented: no answer at all (timeout —
   probe-verified behaviour is correct: warning, no DataStore, controls
   kept, but nothing pins it), a stale `ok|package` from a previous
   grant, an answer for another package, the command property being
   replaced unread (the stated reason for the retry), generation never
   rising. `sleep` is stubbed to a no-op, so the poll counts are the
   only timing the suite could pin, and it doesn't.
3. **The androidx cross-check skips exactly where it matters.** The one
   test that validates the hand-rolled protobuf against androidx's own
   `PreferencesProto` — added because review51 found hook and test
   decoder agreeing on wrong field numbers — skips without an AOSP tree,
   i.e. in CI. In CI the only DataStore oracle is this file's own
   `decode_preferences`, which is lenient in ways that mask writer bugs:
   duplicate map keys last-wins, duplicate entry fields collapse via
   `dict()`, string-set entries with field ≠ 1 are silently dropped,
   any nonzero varint is `True`. A writer regression that emits a
   duplicate or misnumbered field the decoder tolerates stays green in
   CI and only fails on a machine with `~/gammaos-src`.
4. **Ownership/SELinux arms are unobservable in the harness.** Everything
   runs as one uid, so `chown` is a no-op: deleting the DataStore
   `chown` stays green (mutation-verified), and every `chown`/`chmod`
   failure is `2>/dev/null`-swallowed in the hook, so on device a failed
   chown leaves a 0660 file the app cannot read while the hook reports
   success. `restorecon` is asserted only as "some call starting with
   restorecon" in the no-card test — paths/labels unpinned (deleting
   the `files` restorecon does go red; the `shared_prefs` one is
   unasserted).

### Medium-low

5. **Card selection dialects.** One MMC card, one USB drive, or both.
   Never presented: two MMC volumes (probe: first in glob order wins,
   unpinned), a raw mount whose `stat` fails, `emulated`/`self` entries
   as symlinks, a volume name with glob characters. The major/minor
   decode is only exercised at the fixture's invented 250:16/32 —
   simplifying `min` to `dev & 255` stays green (mutation-verified), so
   the high-minor bits real mmcblk devices use are unpinned. The
   `*/mmc*` substring match would also accept a USB path containing an
   `mmc` component.
6. **Data checks assert substrings, not values.** Probe/mutation-verified
   green: APK `sha256` replaced with 64 zeros (format only — the pin's
   value, and its agreement with the URL version, are unchecked);
   an extra unknown action in `mods/hotkeys/joey64.json`; `--bogus`
   appended to the ES-DE n64 line (only the display name is asserted,
   not package/command); an extra field on the nano-systems n64 line.
   Patch assertions (`{"joey64", "n64"}`, `n64.<FZ>`, the NanoEmuSync
   rows) match anywhere in the concatenated patch, including context
   or removed lines — `n64.<FZ>` in fact currently matches a context
   line. `profile_ids` regex only sees unquoted `id:` at line start
   before the first `cores:`.
7. **Guard coverage is two of nine paths.** Link and FIFO are presented
   only at `controls/` and `controls/all.json`. Dropping
   `$app/shared_prefs` from the guard list stays green
   (mutation-verified); the other seven guarded paths are unpresented
   as links/FIFOs. Paths the hook writes that the guard does not cover
   at all — `/sdcard/ROMs/n64`, the card's `emulator_config/joey64`,
   the `/data/system/nano_uri_grant_<token>.txt` argument file
   (predictable name, written with `>` as root) — are never presented
   as planted links. (Shared-storage ones are user-writable by design;
   the argument file is the interesting one.)
8. **Host shell ≠ device shell, unremarked.** The hook runs under the
   host's `sh` with GNU `stat -c`, `readlink -f`, `find -maxdepth`,
   `seq`; on device it's Android's mksh/toybox. `SeedBox.script`
   rewrites six path prefixes by string replacement — a future absolute
   path not in that list would silently run against the host's real
   filesystem (and likely fail confusingly rather than loudly).
   `run()` ignores stderr on success, so new warnings from the hook
   are invisible unless they land in `calls.log`.
9. **No count floor.** 40 tests, discover-based; deleting a test class
   or method is green in CI. The i18n floor (≥22) currently equals the
   exact file count, so it does pin today's set — worth noting it will
   silently stop doing so at 23 files.

## Cleared / pinned well

- Golden split equivalence (12 combinations, trees+modes+calls) — the
  strongest single check here; it pins seeded bytes the direct
  assertions never mention.
- Used profile untouched (tree and calls identical), second run a
  no-op, refused grant leaves questions to Joey64 and retries cleanly,
  card-grant-fails keeps the data question, USB drive is not the card
  in either listing order, long UUID card id goes through the argument
  file within the 91-char property limit and the file is cleaned up.
- Controls by position and hotkey uniqueness/Start-freeing are exact;
  profile↔seed key agreement is cross-checked for the four F-key
  actions. RetroArch N64 core absence is checked across lock, lists,
  profiles, sample and button-map catalogue (a core line with the name
  not last does go red — the last-token check is backed by the
  substring checks elsewhere).

## Gaps / evidence limits

Base extract run, not in-tree `tests/run.sh quick`; androidx test
skipped (no jar) as it would be in CI. Mutation probes are named, not
exhaustive. No device run: grant-as-persisted-permission, mksh/toybox
behaviour, SELinux labels and app-uid ownership are as documented in
the hook header, not observed. Linux's half of the shared seed is
`linux/tests/test_joey64_first_run.py`, not reviewed here. Deduped
against the emulator-defs and emulators-test reviews (catalogue/tiers
coverage of joey64) — no overlap filed.
