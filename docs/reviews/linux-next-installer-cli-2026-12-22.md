# Adversarial review: `installer/engine/crates/thimsy-engine/src/cli.rs`

Queue base `373eaef6` (665 lines). At current `linux-next` tip
`fe5b0e7a` the file differs by +4/−8: the storage result gains a
`failed` list, and sdcard open errors go through `sdcard::open_failed`.
Neither changes any finding below; the storage one sharpens finding 3.
Review only; no fixes.

Evidence: full read of the file at base, the protocol contract in
`installer/docs/engine-protocol.md`, the binary's argument definitions
in `thimsy-installer/src/main.rs`, and the callees this file's contract
depends on (`detect::scan`, `job::clean`/`cleanable`,
`preseed::install_json`, `util::write_atomic`, `flash::unlock`).
Static review only: an execution-risk notice on the local checkout
limited this pass to plain-text reading via the GitHub connector and
relay git operations, so nothing was built or run and the behavioural
claims are by construction from the named code paths.

Deduped against PR #160: the subsystem report's sdcard
image-overlaps-target-via-partition-node HIGH and BL31-required-write
reports success MED are cited, not re-raised; `storage.rs` finding 2
(copies nothing, reports success), `sdcard.rs` identity findings,
`catalog.rs` (uppercase sha256, empty catalog), and `flash.rs`
(device binding) likewise. What follows is the dispatch/protocol layer
itself.

Verdict: the shape is right — one dispatch table the binary, tests and
protocol samples all share, run-log wrapping with panic capture,
identity re-checks around the sdcard write, hash agreement between
caller and catalog. The weaknesses are contract edges: success is
reported in three different currencies (exit code, `ok`, result
presence) that don't always agree, the preview commands don't preview
the same selection the real run acts on, and several hand-maintained
lists must be kept in sync by memory.

## Medium

1. **`bl31` check reports `ok:false` and exits 0.** The list arm
   (`:423-427`) emits `{"ok": bad.is_empty(), …}` and returns `Ok`,
   so `run` returns exit code 0. The protocol says exit 0 = success,
   1 = failed (see `error`), and no `error` event is emitted either.
   A caller keying on exit code — a script, CI, the app if it ever
   treats a clean exit as a pass — sees a FIT with hash problems as
   success; a caller keying on `ok` sees failure with no error code
   or hint to show. Every other failure in the file goes through
   `Err` → error event + `ok:false` result + exit 1; this arm
   invented a third channel. Pick one: hash problems are an `Err`
   (with the list in the result), or `ok` is not the field for them.

2. **Clean's preview and real run select different things.**
   `clean --dry-run` ignores `kinds` and `paths` entirely: it lists
   *everything* cleanable and `freed: 0` (`:348-354`). So
   `clean --downloads --dry-run` previews images, scratch and backups
   too, and `clean --path <bogus> --dry-run` previews fine while the
   real run refuses the path (`job::clean` validates paths against
   the cleanable list). The preview is the consent surface for a
   delete command — the app shows it, the user picks paths from it —
   so it should apply the same selection and validation as the run
   it previews, and report what *would* be freed, not 0. Related:
   kinds and paths are unioned in `job::clean`, so
   `--downloads --path X` deletes all downloads plus X, while the
   binary's help for `--path` says "Remove only these items". The
   CLI layer is where that contract is stated; nothing here enforces
   or even documents the union. And a partial failure mid-clean
   returns `Err` with no result at all, so what was already removed
   (and freed) is unreported.

3. **Storage result is `ok:true` even when files failed or were
   unplaced.** The arm (`:462-467`) hardcodes `"ok": true` and
   passes through `unplaced` (and, at tip, `failed`). `storage.rs`
   finding 2 already covers a run that copies nothing reporting
   success inside `prepare`; this is the protocol layer ratifying
   it: a run where every ROM failed to copy (full/fake card) still
   ends `result ok:true`, exit 0, with the failure only as a list
   field a caller must know to inspect. If `failed`/`unplaced` are
   meant to be soft outcomes, the result needs a status the app
   can't mistake for Done; if they're failures, `ok` should say so.

4. **`detect --watch` dies on the first transient scan error.**
   The loop (`:356-369`) propagates `detect::scan` errors with `?`.
   USB enumeration failing once — device mid-replug, driver
   rebinding (the exact flapping the T820 work diagnosed), a hub
   hiccup — ends the watch permanently, and since `Detect` is not
   in `streaming()`, JSON mode gets an `error` event and no final
   `result`; the app sees the stream end. A watch command's whole
   job is to ride out enumeration churn: transient errors should be
   retried (and repeated identical errors suppressed like identical
   device lists), with failure only after a sustained outage.
   Lesser: change detection compares the sorted-by-vidpid vec, so
   two devices sharing a vidpid (two Unisoc download-mode units)
   keep enumeration order between equals — order flips emit
   spurious "changed" events, and identical duplicates are
   indistinguishable anyway since `Seen` carries no serial.

5. **A panic breaks the protocol the file exists to keep.**
   `catch_unwind` (`:204-215`) logs the panic and resumes unwinding:
   no `error` event, no final `result` for streaming commands, no
   `log.finish(code)`, and the process exits with Rust's panic code
   (101), which the protocol doesn't define (0/1/2 only). The app,
   waiting for the last line to be a `result`, sees EOF. Logging the
   panic is good; then converting it to the documented failure
   shape (error event + `ok:false` result + exit 1) would keep the
   contract even when the engine has a bug — which is precisely
   when the app most needs a well-formed ending. As written, the
   catch exists only for the log, and the comment says so; the
   protocol cost isn't acknowledged anywhere.

6. **Failed `drivers` re-runs `setup` from scratch to report
   status.** On error (`:223-231`) it reloads the catalog from
   `--catalog` (or bundled), re-activates the language (a global),
   re-parses the host, and computes status from that fresh state.
   If the catalog directory changed between dispatch and error —
   or the original failure *was* in setup, e.g. a bad language
   code — the status is computed against a different catalog than
   the one that failed, or silently omitted. The dispatch already
   had `(cat, host)`; threading them (or the device) through to the
   error path would make the reported status describe the run that
   actually happened. It also means a failed drivers run does the
   catalog load twice, with `set_language` side effects twice.

## Medium-low / low

- **`streaming()` is a hand-maintained list that defaults new
  commands to non-streaming.** `matches!` (`:129-143`) has no
  exhaustiveness check; adding a `Command` variant compiles fine
  and silently gets no final `result` on error. The same
  per-command classification is hand-duplicated in `runlog.rs`
  (which commands log) and the protocol doc. One exhaustive match
  returning a per-command descriptor (streaming, logged, result
  shape) would make the compiler keep them in sync.
- **Result shapes are hand-built `json!` per arm**, untyped, with
  the app parsing by convention. The tip's storage `failed` field
  landing without any version bump shows the drift: old app + new
  engine silently ignores it. Typed result structs (the file
  already serializes `plan`/`sc`/`items` wholesale elsewhere)
  would at least make the engine side checkable.
- **`mode` and `profile` are bare strings in the library API.**
  Clap restricts `--mode` to full/update in the binary, but
  `Command::Flash { mode: String }` parses inside dispatch
  (`:377`) — after `runlog::start` has already created a log for
  the run. A library caller (tests, future app embedding) with a
  bad mode gets a logged, streaming failure for what the protocol
  calls a command-line error (exit 2, no JSON). Same shape for
  `Preseed.profile`, though `preseed` validates it properly.
- **`setup` mutates global language state before validating the
  host** (`:161-173`): catalog load, `set_language`, then
  `Host::parse` can fail — leaving the process language switched
  for a command that never ran. In the one-shot binary that's
  invisible; in tests/library use it's action at a distance.
  Validate everything, then activate.
- **Bl31 `--out` guard is check-then-write with a parent-only
  confinement test.** `out_inside` canonicalizes the out parent;
  if the parent doesn't exist yet it returns false (fail-open into
  `write_atomic`, which then fails creating its temp — safe but a
  confusing error), and a parent directory swapped for a symlink
  into the source extract between check and write redirects the
  write into the source tree. `write_atomic`'s rename means a
  symlinked `--out` itself is replaced, not followed, which covers
  the common case; the residual is the parent-swap race. Also
  `(Some, None)`/`(None, Some)` still read the whole FIT before
  refusing the unpaired flags (`:393-432`).
- **Sdcard dry-run is not read-only-cheap and mislabels errors.**
  It hashes the whole image, then opens the drive and probes the
  library (`:545-597`); a probe read error is reported as
  `DriveProtected` whatever its cause. And `games_bytes` computes
  `(games_last - first + 1) * SECTOR` unchecked — bounded today by
  `probe_library`, but the arithmetic here trusts it completely.
  (Image-on-target-disk overlap beyond the partition-node case
  already filed: an image file stored on a mounted partition of
  the target card passes both same-file checks and is destroyed
  mid-read; the checks compare files, not disks.)
- **Catalog output mixes translated and raw fields** (`:251-276`):
  `blocks`/`notes`/profile name+summary go through `tr`, device
  `name`/`maker`/`display` don't, and `host_message` is only
  present when support is `None` — a `Partial` device gets no
  explanation field. Probably intended, but it's an undocumented
  asymmetry the app must mirror.
- **`build` result recomputes the job dir** from `rec.device`/
  `rec.profile` (`:304`) rather than reporting where `job::build`
  actually wrote; if the record ever disagrees with the options
  (renamed device, migrated job), the reported `job` path points
  somewhere the image isn't.

## Checked / cleared

- Caller/catalog sha256 agreement for sdcard-write, checked before
  the target is touched (`:487-500`); confirm-size and
  confirm-serial both re-checked, serial again after open via a
  second `check_target` (`:501-633`).
- `out_inside` handles the bare-filename parent correctly and
  canonicalizes both sides, so `..` and symlinked parents are
  caught in the non-race case.
- Error path emits `error` before the final `result`, and the
  result is also written to the run log via the wrapped `out`.
- Preseed profile is validated against the device's offered Linux
  profiles inside `preseed::install_json`, not trusted from CLI.
- `detect` non-watch emits exactly one `devices` line; watch
  suppresses unchanged lists.

## Refactors, in leverage order

1. One exhaustive per-command descriptor (streaming / logged /
   result type) replacing `streaming()` + `runlog`'s parallel
   match; typed result structs instead of per-arm `json!`.
2. A single failure shape: every `Err` and every caught panic ends
   streaming JSON runs with `error` + `result ok:false` + exit 1;
   `bl31` hash problems and storage `failed`/`unplaced` folded
   into it (or into an explicit non-ok status).
3. Clean preview = clean selection: dry-run applies kinds/paths,
   validates paths, reports would-free bytes; document or fix the
   kinds∪paths union.
4. `detect --watch` retries transient scan errors with suppression;
   thread `(cat, host)` into the drivers error path instead of
   re-running `setup`.

## Gaps

Static review only (see Evidence): no build, no test run, no app
run against the protocol. Whether the app keys on exit code, `ok`,
or result presence for `bl31`/storage/clean was read from the
protocol doc, not verified in the Dart code. Windows-specific
behaviour (drive identity without the Unix handle checks) is by
construction. `job::build`/`flash`/`storage` internals were read
only at the seams this file calls.
