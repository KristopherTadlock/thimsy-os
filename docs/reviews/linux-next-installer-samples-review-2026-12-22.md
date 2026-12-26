# Adversarial review: `installer/engine/crates/thimsy-engine/src/tests/samples.rs`

Queue base `373eaef6` (469 lines). The file is byte-identical at
linux-next tip `3f3bc53d`, so every finding below stands at tip.
Review only — no fixes.

## Verdict

Centre exact: three tests drive the real `cli::run` for 18 named cases
and compare every non-log line against
`installer/docs/protocol-samples/*.jsonl` field by field, key sets
included, with exit codes asserted per case, temporary paths and times
masked, only final progress kept, and a documented regeneration mode
(`THIMSY_UPDATE_SAMPLES=1 cargo test samples`). The case selection is
well chosen — catalog/resolve/space (both FAT32 arms), detect, a
declined Windows driver install, build, dry-run/full flash, prepare,
three flash errors, busy workspace, clean dry-run, and the Linux-card
storage/preseed/refused-write trio. Weaknesses are at the joins: what
is masked or dropped before comparison, which commands and hosts never
appear, and the update mode's failure shapes. Deduped against the
cli.rs review (protocol/sample framing), the fake-engine review
(fake-vs-samples drift, cited not re-raised) and the tools-test review
(thread-local reset, cited in finding 6).

## Findings

### Medium-high: log lines are not "kept but not compared" — they are invisible

The header says log lines are "kept but not compared", but `sample()`
filters `type == "log"` out of both the file and the captured output
before counting (:188-194). Deleting every log event from a command,
duplicating them, reordering them around the result, or changing
their level all stay green; a sample file can also gain or lose log
lines freely. The `log_file` line is compared, so the protocol still
promises a log exists — just nothing about whether anything was
written to it. 96 of the 192 sample lines are log lines, so half the
published protocol surface is asserted only by being present in the
file, which nothing checks.

### Medium-high: progress normalisation drops more than timing

`normalise` drops every progress event with `done < total` and every
`total == 0` event (:135-142), then dedupes only consecutive identical
finals (:152-157). So indeterminate progress (`total == 0`, the shape
`TextSink` renders as a bare count) is entirely unpinned; a label
that regresses, stalls below total, or finishes, restarts and
finishes again non-consecutively is either invisible or compared as
two finals, neither of which is the header's "only each progress
label's final event kept". A progress line missing `done`/`total`, or
with non-integer values, panics on `unwrap()` (:136) instead of
failing as a sample diff, so the first sign of a protocol change in
that shape is a harness crash with no stale-file message.

### Medium-high: whole commands, hosts and languages never sampled

12 of the 14 `Command` variants appear; `Unlock` and `Bl31` have no
sample at all, although both are streaming commands whose stage/result
shapes the app parses. Within covered commands the arms are one each:
detect is `watch: false` only, drivers is the declined-install failure
only (no status/check success), clean/storage/sdcard-write are dry-run
or refused only, flash update appears only as the mismatch error,
build has no imports/settings/delete-downloads. Every case runs
`lang: "en"`; hosts are linux everywhere except the one windows
drivers case, so macOS/Android `host_message` shapes are unsampled.
And the whole module is `#![cfg(unix)]` (:7): the Windows CI leg runs
`cargo test --workspace` with these tests compiled out, so the one
Windows-shaped sample (drivers-failed) is generated and checked only
on Unix, with `host` overridden by hand — real Windows path
separators, drive letters and log locations never reach a sample.

### Medium-high: masking is substring-deep and can hide identity

Path masking is `str::replace` of the fixture/workspace spelling
anywhere in any string value (:98-108), keys are never normalised,
and `root_id`/`drive_serial` are replaced whatever string they hold,
including empty or malformed (:112-117) — so the identity tokens the
storage/sdcard confirm flow depends on are asserted only to be
strings, and their relationship between preview and write is never
presented (both sampled cases stop before confirming). `mask_times`
checks only some digit positions of the ISO shape (year and minutes;
month/day/hour/second separators are trusted, :61-66) and eats any
`-<digits>` suffix after a run stamp (:77-82), so a changed timestamp
format can be silently masked into the old placeholder, while a
format with fractional seconds or a numeric offset is not masked at
all and would flake or be baked in. Conversely, only the paths each
case lists are masked: a new absolute path in an error message (home
folder, catalog folder, tool folder) either flakes by machine or gets
regenerated into the sample as the author's machine's path, and
`canonicalize` failure is silently ignored (:128-133), which is
exactly the symlinked-tempdir case the second spelling exists for.

### Medium-high: update mode rewrites on any value, non-atomically, and never prunes

`THIMSY_UPDATE_SAMPLES` is checked with `var_os(...).is_some()`
(:171), so `=0`, `=false` or an empty value — the natural way to turn
it off in a shell profile or CI env — rewrites the samples instead of
checking them, and the run passes. Each file is truncated and written
in place with no fsync or rename (:172-177); a panic or assertion
partway through a test (the cases run sequentially, samples written as
they go) leaves a half-regenerated set that then passes as current
for the files already written. Nothing ties the directory inventory
to the case list: a renamed or removed case leaves its `.jsonl`
behind forever, still consumed by the app-side protocol test, and an
extra stale file is never flagged. Regeneration also bakes in
whatever the run produced beyond the asserted exit code and the few
spot checks (`l[0]["ok"]`, last-line status), so the diff review the
stale message asks for is the only guard.

### Medium: comparison is value-deep, not line-deep

Sample files are parsed with `serde_json::from_str(...).unwrap()`
(:190-192): duplicate keys in a sample line collapse last-wins before
comparison, blank lines or trailing commas panic with a bare unwrap
instead of the stale-file guidance, and key order is ignored (sorted
before comparing, :198-205). That is defensible for JSON consumers,
but the samples are also the human protocol reference, and the
harness cannot distinguish the file as written from the file as
parsed. Numbers compare as `Value`, so `1` vs `1.0` is a diff while
`1e2` vs `100` is not — the opposite of what a byte-level protocol
reader would see.

### Medium: hook cleanup is end-of-test, not RAII

`no_hooks()` runs only on the success path at the end of each test
(:302, :398, :468); any assertion failure or panic leaves the
thread-local detect/disk/runlog/tools hooks set on a harness thread
that will run other tests, turning one sample failure into
order-dependent failures elsewhere (the tools-test review filed the
mirror shape for a test that never resets; here the reset exists but
is unreachable exactly when it matters). `ELEVATED_EXIT` is reset
inline before its assertion (:295) but is not part of `no_hooks()`,
so a panic inside that `run` leaks it too. The capture itself is not
the binary's stdout: events are serialised with `to_value` and output
values pushed through a closure (:21-46), so argument parsing,
`--json` printing, flushing and broken-pipe behaviour in `main.rs`
are outside what the samples pin, despite the header's "what the
binary prints".

## Cleared

Exit codes asserted for every case; key-set comparison catches added
or removed fields; longest-path-first substitution ordering is
correct; the sdcard refused-write case is deliberately chosen to hold
with and without test-hooks; space FAT32 arm asserts the `ok` flip
before sampling; fixture catalog is written to real files and passed
via `--catalog` rather than injected.

## Gaps

Static review only: the local checkout tripped an execution-risk
notice and relay resources were amber with an image build running
(tiny jobs only), so the file, `cli.rs` command enum, `events.rs`,
CI matrix and sample inventory were read as plain text through the
relay and the suite was not run at base or tip. Whether the app-side
Dart protocol test would catch orphaned sample files, and whether
any current command emits `total == 0` progress or fractional-second
timestamps, are assessed from the code and sample contents, not
observed. Extract: none created.
