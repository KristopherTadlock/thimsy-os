# Adversarial review: `nano/shade/ShadeCompile.h`

Reviewed at queue base `373eaef6` (1,054 lines). Current linux-next
`b9d9665c` changes it +161/−63, extracting the override-file helpers
(`overridePath`/`writeUserFile`/`loadSavedValues`/`migrateOverrides` and
siblings) out of the launcher for the menu's use; the launcher, lookup,
publish and driver logic below is unchanged in substance, and the extracted
`writeValues` still ignores its writes' results. PR #164 (`af0ddc04`) does
not touch the file. Review only; no fixes.

Evidence: static review plus a host probe program including the shipped
header (ASan+UBSan, fake `ShadeIo`), verifying findings 1–4 and the
meta-missing migration case. Callers traced: `NanoShadeCompile.cpp`'s
500 ms driver thread, Linux `SessionShadeIo`/`FileShadeIo`, and
thimsy-session's ShaderCompile module.

Deduped against prior PR #160 reviews, cited not re-raised: ShadeCompile_test
(ordering/failure-injection unassertable in the fake, id-0 and duplicate-line
parser acceptance, deletable behaviours), ShadeBundle (lookup never parses
the manifest or checks `source`/pass files, so a damaged bundle latches;
deps miss environment/negative dependencies and have no line cap),
GlobalShaderModel (override format/locale underneath), and the main
review's same-uid critical (the Linux job file's writer is not
distinguishable from a game).

## Verdict

The shared-core shape is right: one header-only policy — lookup, moments,
one-compile-at-a-time, result interpretation, the Linux job contract —
behind a `ShadeIo` seam, with the session fixing cache/meta/status/limits
itself (`linuxJob`, `:519-533`) so a job cannot lift them. At base only
Linux runs it in production (firmware's `io()` is `nullptr`, Android is
phase SA1), so the "every build that can compile" claim is ahead of the
tree. The weaknesses are transactional: the policy publishes as if its
writes, reads and the cache were atomic and infallible, and none of the
three is.

## Medium-high

1. **Write failures are ignored and the bundle publishes anyway
   (probe-verified).** `reuse()` (`:782-801`), `ended()` (`:688-697`),
   `writeValues()` (`:807-810`) and `applyOverrides()` (`:837-874`) discard
   every `writeFile` result; `removeFile`/`setProperty`/`makeDir` return
   `void` in the seam (`:115-147`), so they cannot report failure at all.
   With all four user-file writes failing, a reuse still publishes
   `composition:<key>` and `compile=ok`, leaving the *previous* preset's
   `.shader_param_meta`, `.shader_target` and `.shader_params` paired with
   the new bundle — the exact mispairing the values-before-publish ordering
   (`:684-686, 793-794`) exists to prevent, defeated by not checking that
   the values landed. A full card, a read-only GammaShader, or a folder
   where a file belongs all reach this. `writeError` failing likewise
   leaves a stale error file under a fresh status.
2. **Reuse/publish is three unsynchronised reads with no retry
   (probe-verified).** `lookup()` stats the manifest (and reads it only
   when a compiler line is configured), `reuse()` reads `param_meta` and
   the manifest, then `publishKey()` reads the manifest again
   (`:239-297, 782-801, 860-873`). Eviction or corruption between lookup
   and reuse turns a reusable bundle into `compile_fail` ("the cached
   bundle has no target") with no compile attempted — the one recovery
   that would fix it. The `.shader_target` file and the published
   effective target can come from different manifest generations.
   `republish()` (`:877-883`) is the same shape with worse reporting: if
   the manifest is gone, Apply To silently leaves the old
   `<target>:<key>` published and `compile=ok`, forever, with no
   re-lookup.
3. **`target_now` is never cleared, and is published non-atomically.**
   `clearPublished()` (`:739-742`) and every failure path clear the
   bundle and compile keys but not `kTargetNowKey`; probe: after
   TypeDisabled, bundle/compile are `""` and `target_now` still reads
   `composition`. The menu reads that key for the resolved target
   (defaulting to `surface` only when absent), so a stale composition
   outlives the shader it described. `publishKey()` also sets the bundle
   key before `target_now` (`:870-871`), so a reader between the two
   pairs the new bundle with the old target — the pairing the single
   `<target>:<key>` value was designed to prevent, reintroduced by the
   second key.
4. **Lookup freshness has holes beyond the cited ones.** The deps file
   need not name the preset itself: probe-verified reuse with deps
   listing only an include, so a deps file that omits the preset (writer
   bug, partial rewrite) reuses across preset edits indefinitely
   (`:277-296`; extension of ShadeBundle finding 9). A dep whose mtime
   is in the future is `unproven` on every lookup (`:288-291`) — a
   preset copied from a card with a future timestamp recompiles at every
   boot/type-enable and never reuses, since the rerun's deps rewrite
   cannot move the dep's mtime back; at `mtime_ns` near `LLONG_MAX` the
   `+ kCoarseNs` is signed overflow. Stats are taken dep by dep with no
   recheck before publish, so an edit landing after its stat is
   published over.
5. **The launcher has no liveness bound of its own.** `running_` clears
   only in `ended()` (`:672-707`); `kTimeoutMs` is a job field the
   spawner is trusted to enforce, and the seam contract never says
   `pollEnd` must eventually answer (Linux's io happens to give up at
   timeout+30 s; the header does not require it). While a compile is
   "running", TypeDisabled does not clear the published bundle
   (`:631-635`) — a wedged spawner leaves a custom shader published
   while off, and every later moment collapses into the single
   `pending_` bool, whose type is lost: a PresetPicked and a
   TypeEnabled while running are indistinguishable at `ended()`, and the
   finished compile's outcome — including its failure — is discarded
   wholesale when `pending_` is set (`:680-684`). TargetChanged while
   running republishes the *old* preset's bundle under the new target
   immediately (`:636-639`).

## Medium

- **Migration can publish values it could not judge (probe-verified).**
  In `applyOverrides()`, a missing `.shader_param_meta` returns leaving
  `.shader_params` untouched (`:866`), and an unwritable override text
  does the same (`:871`) — but both callers then publish the bundle, so
  the runner adopts whatever values were there. With no owner file
  (pre-override era) those may be another preset's. The fail-safe
  ordering comment covers the owner name, not this path.
- **`jobParse` mutates before it validates, and paths may carry control
  characters.** A job refused on line 3 has already overwritten
  `j->preset` and `*id` (probe-verified; roots alone are staged
  locally). `cleanPath_` (`:425-428`) refuses newline/NUL but accepts
  `\r`, tab and other controls, and `jobText` happily emits them, while
  a CRLF job file is refused whole as "bad id" — the writer and reader
  disagree about the format's alphabet. Duplicate roots are accepted;
  panel up to 16384×16384 is passed through to shaderc.
- **The session contract trusts the job's paths.** `linuxJob` fixes
  cache/meta/status/limits, but preset, roots and builtin-dir are any
  absolute paths the job file names (`:467-533`); there is no confinement
  to the browser roots the design describes. (Who may write the job
  file is the cited same-uid critical; this is the contract surface it
  reaches.) `start()` silently drops roots past the 16 cap (`:750-754`)
  where `jobParse` refuses them — the same limit, two behaviours.
- **`interpret` writes an error file for success and drops status on
  death.** `ok` with trailing status lines puts those lines in
  `.shader_error` (`:374-377` + `ended`'s unconditional `writeError`);
  a timed-out/crashed compile ignores its status file entirely, losing
  the parse error it may have already reported (`:386-392`).
  `capText_` keeps the head, so the stderr tail the dead-process path
  carefully preserved is cut from the end that matters.
- **Seam defaults contradict their comments.** `ShadeIo::exists()`
  defaults to `statFile`, which the comment above it says returns false
  for a folder — an implementation that does not override it breaks
  `applyOverrides`' folder-held-override detection; `makeDir` defaults
  to a no-op while `applyOverrides` depends on it before writing the
  override file. Linux overrides both; nothing in the header says an
  implementer must.
- **No config validation.** Empty `cacheDir`/`userDir` make `joinPath_`
  produce relative paths (`index/...`, `.shader_error` in the cwd);
  a one-dimension panel and a relative `builtinDir` are silently
  dropped by `shadercArgs`/`jobText` rather than refused where they are
  set. `shadercArgs` passes `memoryMb` through unchecked (`--max-mem 0`
  or negative from a misbuilt job).
- **Driver edges.** `picked()` while custom is off is consumed and lost
  (`:1003-1012` clears `picked_` unconditionally), so a pick that races
  the enable key's propagation never looks the preset up. `moment()`
  takes `customOn` from the driver's key reading while `ended()`
  re-reads enable/type from properties (`:712-715`) — two sources of
  truth for the same fact within one compile.
- **`overrideMigrateText` scales with the meta file.** Entries are
  unbounded (the io read cap is Linux's, not the header's), the count
  is cast to `int`, and the second `gs_override_format` return is
  ignored (`:585-611`).

## Checked / cleared

`jobId` wraparound and same-millisecond handling; roots canonicalised,
deduped and capped per compile (not cached from Nano start); compiler-line
invalidation with the unknown-compiler exemption; the racy-deps unproven
window design; values-before-owner-name ordering intent; preset-changed-
while-running re-lookup; result-id tying on the Linux contract;
`manifestTarget` refusing menu origin; exit/status agreement in
`interpret`; Apply To compiling nothing; off clearing the bundle (but
see finding 3 for `target_now`).

## Refactors, leverage order

1. Make publish a transaction: check every user-file write, publish only
   on success (else compile_fail with the write error), clear
   `target_now` with the bundle, and read the manifest once per
   reuse/publish. Eviction between lookup and reuse should fall back to
   compiling, and a failed `republish` should re-look-up rather than
   leave a stale key.
2. Give the seam fallible `removeFile`/`setProperty`/`makeDir`, or state
   in the contract that implementations must override `exists`/`makeDir`
   and that writes are durable; validate `ShadeConfig` at construction.
3. Launcher liveness: a deadline in the launcher itself, TypeDisabled
   clearing published state even while running, and a pending moment
   that remembers its type (or a queue of one per type).
4. Lookup: require the preset in deps (or stat it directly), treat
   future mtimes as proven-once-recompiled rather than forever
   unproven, and saturate the coarse-window addition.
5. `jobParse` all-or-nothing (stage into locals, assign on success) and
   one path alphabet shared by `jobText`/`jobParse` (refuse control
   characters, or accept CRLF).

## Gaps

Static review + host probes of the shipped header; no device, session or
real shaderc run; Android spawner does not exist at base to check the
contract against; tip delta assessed from the diff, findings not
re-verified at tip; dedupe by prior report text.
