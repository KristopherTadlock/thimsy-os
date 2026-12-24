# Adversarial review: `nano/platform/linux/Updater.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (443 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file is
byte-identical there, so every finding stands at tip. Review only; no
fixes.

Evidence: read the file in full, `UpdaterLinux.h`, the seam
(`platform/seams/Updater.h`), the shared caller (`NanoMenuOta.cpp`'s
prepare/stage/result sites), the session's Update module and
`controlkeys.d/ota.inc`, thimsy-update's own manifest reader
(`linux/src/thimsy-update/src/UpdateFile.cpp`) and `mkupdate.py`,
`linux/docs/update.md`, S00base's `/storage` and `/run/thimsy` trees,
and `nano/platform/linux/tests/updater_test.cpp` (215 lines, 6 tests).
No device or session run.

Dedupe: the `NanoMenuOta.cpp` review already filed the confirm not
being bound to the installed bytes (path replaced between confirm and
install), the stale peek worker deleting a newer prepared package,
`updateStage` ignoring `property_set` failures, Linux prepare
checking cancellation only on entry, browser name+size dedupe and
symlink listing, `peekOtaManifest` accepting a partition-less
manifest, and Preparing having no deadline once past `queued`. The
session-request critical (same-uid update verb) is likewise already
filed. Those are cited where this file's joins depend on them, not
re-raised; the new material is this file's own parser divergence,
file/dir identity, and stage/result state shapes.

## Verdict

The shape is right: Linux's half of System Update behind the seam —
scan the card and drives, read only the manifest (nothing copied),
check format/device/family before the confirm, write the confirm's
`manifest.json` plus a `source` path, stage through Android's
prestage key into the session's Update module, map the session's
state/progress/reason keys onto the Preparing screen, and show the
post-restart result once per boot. The header checksum is verified,
the manifest is size-capped, an empty device id refuses, the confirm
JSON is escaped, a too-long path falls back to the `source` file, and
`queued` has a 20 s deadline. Weaknesses are identity and dialect at
the joins: this file's manifest reader is a third dialect that
accepts files thimsy-update refuses (and hides partitions the confirm
should show), nothing it opens is checked to be a regular file or the
folder it expects, staging carries no generation, and several
"running"/"held" answers are given without anything behind them.

## Medium-high

1. **Prepare accepts manifests thimsy-update refuses, and the
   confirm can omit partitions that will be written.** This reader
   and `UpdateFile.cpp`'s are hand copies (I5 explains why, not the
   divergence): duplicate keys are last-wins here and refused there,
   so a manifest with two `version=` (or `device=`) lines confirms
   showing the second and then fails `failed:format` after Install;
   `signature` is never read here, so a file carrying an unknown
   scheme reaches the confirm and only then gets "needs a newer
   system"; `image.*.sha256` presence/format and image sizes are
   unchecked — `prepare` requires only non-empty `image.boot.file`/
   `image.root.file`, and `confirmJson` silently drops any image
   whose size is not all digits, so a boot/root size of `0`, `-1` or
   `12x` confirms with that partition missing from the list (the
   partition-less confirm the NanoMenuOta review filed is produced
   here), and a partial `uboot` triple (file without size/sha256, or
   sha256 alone) is omitted from the confirm while the installer
   refuses the file for it. Two identity checks are one-sided: an
   empty `family` on both sides passes (`device` empty is guarded,
   `family` is not), and the ustar prefix field is ignored, so a
   first member whose real name is `<prefix>/manifest` is accepted
   here and refused there as "the first member is not the manifest".
   The confirm is the user's only gate; today it can present a
   smaller, different update than the one that will be attempted.

2. **Nothing opened is checked to be a regular file, and two of the
   opens are on the render thread.** `readManifest` opens the chosen
   path `O_RDONLY` with no `fstat`: a FIFO named `*.update.tar` in a
   scanned folder blocks the prepare worker in `open` until a writer
   appears, with cancellation checked only before the call (filed
   against the caller; the blocking open is here), and a device or
   symlink target anywhere on the system is read as happily as a
   card file. `firstLine` has the same shape in worse places:
   `preparedSource` is called from `updateStage` (render thread,
   "does not block" per the seam) and `resultNoticed` from the
   result poll, and both `fopen` whatever `source`/`noticed` is — a
   FIFO planted in `/run/thimsy/update` (nano-owned, same uid as
   every game) hangs the menu. The session's side of this exact
   folder already refuses links and FIFOs without waiting
   (`readRegularIn`, O_NONBLOCK); Nano's side of its own folder does
   neither.

3. **The prepared folder's identity is never verified, and writes
   follow links.** `prepare` accepts `mkdir` failing with `EEXIST`
   for any existing shape — symlink, other owner's folder, mode
   0755 — and `clearDir`/`writeFileAtomic` then unlink, truncate and
   rename through it. `writeFileAtomic` uses a fixed `<path>.tmp`
   name opened with plain `fopen("we")`: a pre-planted
   `manifest.json.tmp` symlink is truncated through to its target,
   and the renamed result's mode is whatever the umask gives, not
   the 0700 S00base made the folder with. `/run/thimsy` is sticky
   (1775) but `update` is nano-owned, so the same-uid writers the
   session's `RunPaths.h` is written against can rename the whole
   folder away and leave a link in its place between boots of the
   flow; the session will refuse the `source` it finds there
   (`failed:nofile`), but Nano will already have written its
   confirm manifest through the link and shown it. `markResultNoticed`
   writes through the same unchecked folder.

4. **Staging has no generation, and the queued clock is
   process-local.** `updateStage` treats any package string that is
   not exactly `kPackageDir` as a file path, stages an empty
   `preparedSource` without complaint (the session then answers
   `failed:nofile` for a confirm the user just approved), and for a
   path over 91 bytes leaves the package key empty so the session
   re-reads `source` at request time — a second, later read of a
   replaceable file, distinct from the confirm-binding gap already
   filed. The trigger is a change: if `sys.gammaos.ota.prestage` is
   already `1` (a previous stage whose control-key reset never ran,
   session down), writing `1` again fires nothing and only the 20 s
   timeout reports it. `gQueuedAtMs` is a bare process static:
   `updateStageState` in a process that never staged reads
   `waited = 0` and `queued` never times out, and a second
   `updateStage` resets the clock while the first apply is still
   writing, so the state/progress keys — read as two separate
   property gets, with no generation — are attributed to whichever
   stage the user last confirmed. The session refuses a second apply
   and keeps the first's state; this side cannot tell.

5. **`scanDirs` identifies drives by an exclusion list that the
   image's own tree already outgrows.** Every non-dot directory
   under `/storage` except `emulated`/`self` is a "drive", but
   S00base also makes `/storage/thimsy` and `/storage/ports` there,
   so both are scanned for update files and presented as drives; any
   future system folder joins them silently, and a symlink to a
   directory anywhere is followed by the `stat` and scanned under
   its link name (the same drive twice under two names, deduped
   downstream only by name+size). The test fixture builds exactly
   the exclusion list (`.config`, `emulated`, `self`, two drive ids)
   and neither `thimsy` nor `ports`, so the shipped tree's shape is
   the one shape never presented.

## Medium

6. **`stageState` calls every unknown state Running, forever.**
   Only `ready`, `failed:*` and stale `queued`/empty are terminal;
   `checking`/`writing`/`verifying` are intended, but a garbage,
   misspelt or future state (including `failed` without the colon)
   is Running with percent 0 and no deadline — the Preparing screen
   the NanoMenuOta review filed as deadline-less also has no
   unknown-state exit. `percent` is left untouched on Ready/Failed
   (the one caller initialises it, the seam does not say to), the
   progress dialect is digits-only (`+42`, `42.0`, ` 42` all read
   0), and `reasonText("crashed")` — a reason the session writes —
   falls through to the generic sentence, which the test asserts as
   intended rather than pinning a sentence of its own.

7. **Prepare's progress/cancel and the wakelock are claims, not
   facts.** `updatePrepare` polls `cancelled` once, reports 0 then
   100, and returns `Ok`/`Invalid`/`Failed` with no `NoSpace` shape;
   a slow or hung drive makes the Copying dialog's Cancel a
   publication suppressor only. `updateHoldAwake` returns `true`
   unconditionally: the seam's contract is "false when the hold
   could not be taken", and while the session dozes during the
   write, nothing here holds anything during browse/prepare — the
   shared flow's sleep refusal is what actually covers it, and this
   side reports success regardless.

8. **The result notice's identity is the raw key value, re-read at
   mark time.** `updateResultShown` re-reads `sys.thimsy.update.result`
   instead of marking the value that was shown, so a value that
   changes between dialog and mark is recorded as noticed unseen;
   `markResultNoticed` failing (folder gone, link, full tmpfs) is a
   log line whose `errno` is read after `writeFileAtomic`'s own
   `unlink`, and the notice simply repeats at the next Nano start.
   `parseResult` drops any version with a space or over 32 chars —
   the manifest's `version` has no such limit on this side, so a
   version the confirm happily showed can come back nameless in the
   installed/rolled-back sentence. `clearDir`/`updateDropStale`
   remove only `manifest.json` and `source`, leaving `*.tmp`
   residue and `noticed` (the latter deliberately, but nothing says
   so), and `prepare` clears the previous package before validating
   the new file, so an invalid second selection destroys a good
   first prepare (the stale-worker half of this is filed against the
   caller).

9. **Dialect edges in the small readers.** `octal` accepts any bytes
   after the first space/NUL terminator (`"644 \xff"` parses), the
   ustar magic's version bytes are unchecked, a manifest line
   ` =x` stores an empty key, and values may carry NUL/control bytes
   that `confirmJson` escapes into the confirm while `device`/
   `family` comparison and the installer's reader see different
   strings. `readManifest` dereferences `kv` unconditionally while
   guarding `err`. The property keys, image table and reason list
   are hand copies of the session's, thimsy-update's and the docs'
   respectively — three places to drift, and finding 1 is that drift
   already realised in the parser.

## Cleared

Header checksum verified before the name is trusted; manifest capped
at 64 KiB and read with a checked `pread` loop; empty device id
refuses; format must be exactly `1`; confirm JSON escapes quotes,
backslashes and control characters; image sizes emitted only when
all-digits (no JSON injection through size); the >91-byte path
fallback to `source` matches the session's reading order; `queued`
timeout boundary is exact in the test; result versions are
printable-checked before reaching a dialog; writes are
rename-atomic in shape; scan order is deterministic (emulated first,
drives sorted) and dot-folders are excluded.

## Gaps

Static review; no device, session or thimsy-update run, so FIFO
hangs, prestage-already-1, folder replacement and state attribution
are assessed from the call contracts and the session/control-key
code, not observed. Whether `/storage/ports` holding an update file
is ever intended is assessed from S00base and the header comment,
not a product decision. The suite was read, not run; tip assessed by
diff (empty).
