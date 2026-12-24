# Adversarial review: `libthimsy/tests/config_test.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (674 lines, 29 tests). At current
linux-next `fe5b0e7a` the file changed (+40/−31 across the three config
files): the `PkgList` test was removed with the DraStic removal, and a
run-key size cap (`kMaxKeyFileBytes`) was added with its own test. The
uncapped run-key read was already filed in the subsystem report and is
fixed at tip; it is not re-filed. Everything else below stands at tip.

Deduped against the subsystem report's HIGH on ConfigStore itself
(runtime/ro writes race cache vs file, observers out of order, ro
write-once check-then-write, `config.cpp:515-550`) and the
gtest-standin review (skip counting, no count floors in the harness).
Those subject races are cited where this suite's shape leaves them
unpresented; they are not re-filed as new subject findings. This
review is the suite's own false confidence.

Evidence: full read of the test, `include/thimsy/config.h`,
`src/config.cpp`, `include/thimsy/pkg_list.h`, `tests/test_util.h`,
the libthimsy Makefile and CI wiring (`tests/run.sh` suite libthimsy →
`make -C libthimsy check`, sanitized). Suite built from a base extract
with ASan/UBSan and run: **29/29 passed** (including the root-only
sticky-folder lock test; this VM is root with
`fs.protected_regular=2`, so it ran rather than skipped — in CI it
skips). A probe program exercised hand-edited persist files and
classification edges. 24 subject mutations were run against the suite:
**8 stayed green**.

## Verdict

One of the stronger suites in the queue: Android value/key rules,
ro set-once + seal across processes, runtime/persist/ro modes under
hostile umasks, sorted escaped persist round-trip, FIFO/link/oversize
refusals for persist file, lock and run keys, killed-writer atomicity
with temp cleanup, two-process different-key writes, serials,
read-through without watching, observer ordering/throwing/removal,
FakeWatcher and real inotify delivery, defaults never replacing and
all-or-nothing, secret redaction, escaping round-trips. CI-wired and
sanitized. The gaps are at the dialects and failure arms around that
core: hand-edited persist files are only ever opened, never written
back; several constants are read back from the header instead of
pinned; classification edges (`persist`, `Persist.x`, `ro`) and
same-key/defaults races are never presented; and whole API surface
(`toString`, `roots()`, open failure arms, watcher start/stop failure
arms) is untested.

## Medium

### 1. Hand-edited persist files: opened, never written back; duplicate/CRLF dialect unpinned

`PersistFileToleratesHandEdits` opens a file with a comment, a
no-equals line, a non-persist key, a bad key and an empty value, and
asserts only the one good key survives the read. It never writes
afterwards. Probe-verified at base: the next `set()` rewrites the
file from the parsed map, so comments and every unparsed line are
silently deleted. That may be the intended "use thimsy-prop" contract
(the rewritten header says so), but no test pins it — a regression
that preserved or, worse, resurrected dropped lines would be
invisible either way.

Two parser dialects are likewise unpresented, both probe-verified:
duplicate keys are **last-wins** (`persist.dup=first` then `=second`
reads `second`; flipping to first-wins stayed green), and a CRLF
line's value keeps its `\r` (`persist.crlf=val\r\n` reads `val\r`,
then rewrites escaped as `val\r`); stripping `\r` also stayed green.
A hand edit from a Windows editor — plausible for a file whose whole
point is surviving hand edits — gives every value a trailing CR that
comparisons against `"1"`/`"true"` will miss, and the suite cannot
see it. Also unpresented: no trailing newline (works), value
containing `=` (works), spaces around `=`, over-91-byte values in the
file, unknown escape sequences (`\x` unescapes to `x`; changing that
stayed green).

### 2. Constants read back from the header, not pinned

`APersistFileOverItsLimitIsNotRead` sizes its fixture from
`thimsy::kMaxPersistFileBytes` itself, so doubling the cap to 2 MiB
stayed green — the 1 MiB bound the header justifies ("thousands of
keys", root reads nano's file) can drift without a red test. Same
shape in `PkgList.BaseAndContinuations`: the always-answers getter is
asserted to return `kPkgListMaxParts + 1` parts, reading the cap back
(64 → anything passes; moot at tip, where the test was removed).
Contrast `AndroidValueLimit`, which pins 91/92 as literals and
correctly went red when the limit moved to 92, and `KeyNames` pinning
255/256. The persist cap deserves the literal treatment.

### 3. Classification edges never presented

The suite only ever uses well-formed `persist.*` / `ro.*` / `sys.*`
keys. Probe-verified at base, none pinned: bare `persist` (no dot)
is a **runtime** key — `set("persist","x")` succeeds and creates
`<runDir>/persist`; bare `ro` returns `IoError` (it is not `ro.*`, so
it takes the runtime path and unlink/write of a name that collides
with the `ro/` directory fails); `Persist.x` and `RO.x` are ordinary
runtime keys (case-sensitive prefixes). `trySetDefaults` with a bare
`persist` key, `list("sys")` matching `sysx.a` (probe: yes, literal
prefix — making `list` boundary-aware stayed green), and an observer
pattern `sys.obs` without trailing dot/star matching only the exact
key (probe: yes) are likewise unpresented. These are the seams where
a future "helpful" normalisation (case-folding, boundary-aware
prefixes) silently changes which file a key lands in — for `ro.*`
that is the difference between sealed and writable.

### 4. Concurrency: different keys only; the filed races stay unpresented

`TwoProcessesWritingDifferentKeys` is the only multi-process write
test, and it is exactly the case the flock makes safe. Never
presented: two processes setting the **same** runtime key (cache vs
file race, already filed HIGH against the subject), two processes
racing `ro.*` set-once (check-then-write, filed), `trySetDefaults`
racing a user's `set` of the same key (the OA-35 "default never
replaces a chosen value" guarantee under the race it exists for),
defaults racing defaults, and observer ordering under concurrent
sets from multiple threads (filed). `SerialsAndWaitChange` uses one
writer thread; `waitChange` with a negative timeout (wait forever),
serial behaviour for persist keys across processes, and serial on
removal are untested. The suite therefore cannot regress-detect any
of the subject's known race findings if they are fixed.

### 5. Failure arms of open/watch/seal never presented

- `open`: only empty roots refused. One empty root, `persistFile`
  with no file name (`/`), persist parent or runDir existing as a
  regular file, unwritable dirs — the `err` strings and nullptr
  returns are untested. `roots()` is never called.
- Watcher: `startWatching(nullptr)` → false, double-start (returns
  true, second watcher discarded), stop-without-start, restart after
  stop, destructor while watching (both watcher tests stop
  explicitly), `addDir` failure. None presented.
- Seal: `sealReadOnly` failure (ro dir unwritable, `.sealed` a
  FIFO/link), seal idempotence, `.sealed` file mode (0444 → 0644
  stayed green). Seal visibility to a store opened *before* sealing
  works (probe-verified) but is unpinned — the test only opens the
  second store after sealing.
- Lock: link-under-name and mode preservation are pinned well;
  a directory or FIFO under the lock name, and flock contention
  behaviour (there is none — it blocks), are unpresented.
- `toString(SetResult)`: never called; changing a string stayed
  green. It has no in-tree caller at base, so this is dead-surface
  rather than user-facing, but the suite is where it would be pinned.

### 6. Secret-key dialect is a self-oracle list

`KeysThatLookSecretAreRedacted` enumerates examples of exactly the
eight substrings the implementation checks (`pw`, `pass`, `token`,
`secret`, `ssdev`, `psk`, `apikey`, `credential`) — deleting
`credential` or `psk` correctly went red, so the list is pinned as
written. But nothing tests the boundary the header claims ("errs on
the side of redacting"): `sys.compass` **is** secret (contains
`pass`, probe-verified), while `auth`, `pin` are not. Whether those
are the right calls is a subject question; the test gap is that
neither direction is pinned, so a future word-list edit can flip
either silently. `runKeyMode` is only asserted for `wifi.psk` and
`token`; the other six substrings' runtime modes (0640 vs 0660) ride
on `isSecretKey` alone. A secret run file planted at 0777 is repaired
to 0640 by the next set (probe-verified) but unpinned; persist-file
mode repair on rewrite is likewise untested (only creation under
umask 0 is).

## Low-medium

- `DefaultRootsFollowTheEnvironment` never sets
  `THIMSY_PERSIST_FILE` (ignoring it stayed green — and other suites
  depend on that override), never tests empty-string env values, and
  does not restore the environment it inherited, so it is
  order-dependent against any test that sets these variables.
- `EmptyValueIsUnset` does not cover `ro.*` empty-set before sealing,
  `has()` after removal, or the persist file's state when its last
  key is removed.
- `WriterKilledBeforeRenameLeavesTheOldFile` kills only before
  rename (the hook point); stray-temp cleanup is asserted for persist
  temps only, not run-key temps; the killed writer's flock release is
  implicit.
- Observer surface: removing an unknown id, add/remove from inside a
  callback, recursive `set` from an observer, `*` alone as pattern,
  persist/ro observers under watching, and a throwing observer on
  the watcher thread are unpresented. The header's "must not call
  stopWatching()" is untested (and would deadlock by construction).
- `ListIsSortedAndFiltered` asserts size and first key only; full
  ordering, list-while-watching staleness, and planted invalid
  filenames in the run dir (skipped by scan) are unpresented.
- No count floor: deleting a whole TEST_F shrinks the suite green
  (29 tests; the Makefile totals whatever ran). Noted, consistent
  with the gtest-standin review; not re-filed as a harness finding.
- The root-only sticky-folder test skips in CI (non-root), so the
  protected_regular behaviour it exists for is only ever verified on
  a root dev machine; the skip is silent in the totals.

## Cleared / pinned well

Value limit 91/92 and ro exemption, key charset and 255/256 length,
ro set-once and seal refusal (including empty-set after seal),
modes under umask 022/0, persist sorting/escaping round-trip,
FIFO/link/oversize persist refusal with no write-over, lock
link/mode/identity, killed-writer old-file preservation, observer
after-store visibility and throw-swallowing, unchanged-set observer
suppression, FakeWatcher temp/unknown-dir ignoring and overflow
rescan, defaults added-order and all-or-nothing validation,
secret-substring list as written, pkg-list gap termination (at base).

## Gaps in this review

Built and ran the suite from a base extract with a minimal link of
the same sources (config/atomic_file/watch/json), not the full
`make -C libthimsy check`; CI wiring verified by reading. 24 named
mutations, not exhaustive. No device run; ownership/group behaviour
(root:nano 2770 run dir, keepOwner on persist rewrite) read, not
exercised — the suite runs as one user throughout, so cross-user
mode/owner semantics are unpresented there too. Subject races cited
from the subsystem report, not re-derived.
