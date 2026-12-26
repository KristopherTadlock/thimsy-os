# Adversarial review: `installer/app/test/linux_card_test.dart`

Queue base `373eaef6` (382 lines, 14 tests, review #461). At
linux-next tip `37b9da6ac` the file is +58/−1: the preseed refusal
becomes `preseed_exists`, and two tests are added (replace offered
only for an existing choice and one tick covers one run; storage
`failed` files are a warning, not the green notice). Those close
the base preseed-force-offer and ignored-`failed` shapes; neither
new test touches the paths below, so every finding stands at tip.
Subjects at tip: `linux_card_screen.dart` (failed list,
`preseed_exists` gate), `app_state.dart` (preseed force consumed
before the await), `fake_engine.dart` (`storageFailed`);
`done_screen.dart` unchanged. Review only; no fixes.

Evidence: full read of the file, `linux_card_screen.dart`,
the Linux-card half of `state/app_state.dart`, `fake_engine.dart`
card/storage/preseed, `done_screen.dart`, English strings, and
sibling suites (`process_engine_test.dart` argv,
`protocol_samples_test.dart` linux-card sample). Extracted
`installer/app` at base, `flutter pub get --offline`,
`flutter test test/linux_card_test.dart`: **14/14 passed**. Six
subject mutations were then run against this file; **all six
survived** (each noted below). Extracts cleaned up after landing.

Deduped against PR #160, cited not re-raised: linux-card-screen
(profile saved by nothing, ungated sections, candidate strings,
erase-confirmation surface, disabled-without-reason, picker/stop
in-flight identity, report parsing, layout), app-state
(cross-invalidation of Linux approvals, busy-lock matrix,
stop/close zero coverage, catalog-swap), fake-engine (fixed
report, `games_adopted` always false, subjects ignored),
protocol-samples (sample drift), final-review (presence-vs-
exactness pattern). This file is where several of those subjects
are exercised; the findings are what it fails to pin.

## Verdict

The centre is genuinely strong and safety-shaped: erase is
unreachable before a passed check and a tick, the write repeats
the checked serial and image hash, a same-size swap and an image
swap are refused, a check with no hash approves nothing, failed
re-check/re-preview spend their approvals, Prepare only repeats
a preview and repeats its root identity, no-serial/no-root-id
warnings appear, BL31 is warned before the erase and Done does
not celebrate, preseed passes the exact device/profile/root, and
ARC-S offers only `small`. The weaknesses are around that centre:
the exact identity of what is sent to the engine is never
asserted, the no-identity flows are never completed, invalidation
is tested in one cell of the matrix, and Next/Done gating is
assumed rather than pinned. 6/6 mutations survived.

## Medium-high

1. **The exact call identity is never asserted for card or
   storage.** Assertions are `calls.last contains …` (`:97-114,
   189-198`): dry-run-ness, `confirm-serial=`, a 16-hex-char
   prefix of the 64-char `expect-sha256=`, `roms=`,
   `confirm-root-id=`. Device, image, drive and exact size in
   the card call, and root in the storage call, are never read;
   call count and sequence are never read (an extra or repeated
   call before the last is invisible); the check/preview calls
   are not asserted to carry no bindings. Only preseed is exact
   (`:273`). `process_engine_test.dart` pins argv for hand-passed
   values, not that `AppState` passes the values shown.
   Mutation M1: `_startCard` sending drive `/dev/sdz` and
   `confirmSize + 1`, and `startStorage` sending root
   `/media/other` — 14/14 passed. The erase confirmation could
   name one drive while the engine is told another, green.
   Related absence: `storage-packins` and `storage-bios` are
   never entered in any test, so dropping either field in
   `startStorage` is invisible by construction; trimming of
   image/drive/root and leading-zero sizes likewise.

2. **The no-identity flows are never completed, so the empty
   binding is unpinned.** The no-serial test (`:299-315`) stops
   at the warning; it never ticks and writes, so
   `confirm-serial=` (empty, the binding that makes the engine
   refuse a card that gained a serial) is never asserted. The
   no-root-id test (`:349-361`) likewise never prepares, so
   `confirm-root-id=` empty is never asserted. Mutation M2:
   both `?? ''` fallbacks dropped, passing `null` (binding
   omitted entirely) — 14/14 passed; the fake treats `null` as
   unbound and succeeds, so the regression is silent end to end
   in this suite. Empty-string shapes are also unpresented:
   serial `''`, root-id `''`, and image hash `''` (only `null`
   hash is tested, `:317-347`), so removing any `isEmpty` guard
   in `checkedCardSerialReported` /
   `previewedStorageRootIdReported` / the no-hash refusal
   survives by construction.

## Medium

3. **Invalidation is tested in one cell.** Only changing the
   drive after the check (`:135-152`) is presented. Changing
   image or exact size after check+tick, changing any storage
   field (root/packins/roms/bios) after preview, and changing
   preseed root or profile after a refusal/success are not.
   Mutation M3: `setCardImage`, `setCardConfirmSize` and
   `setStorageRoms` no longer invalidating — 14/14 passed, i.e.
   a checked approval silently following a swapped image file
   path or size is green. Mutation M6 (part): profile change
   keeping `preseedResult`/`preseedForce`/`preseedError` —
   passed, so a stale "saved" notice and a live replace tick
   can follow the user to another profile. Approval spending
   on success is likewise unasserted: after a successful write
   or Prepare, nothing checks the tick/preview is spent or a
   second run is disabled; a successful re-check requiring a
   fresh tick is unpresented (only failed re-check is); and
   the swap test (`:218-256`) asserts approval state after the
   card swap but not after the image swap (`cardChecked`, tick)
   or the storage swap (`storagePreviewed`, `canPrepareStorage`),
   so restoring an approval after a refused real run is only
   half-guarded. Cross-job invalidation is the app-state
   review's finding, not re-raised.

4. **Next/Done gating is assumed, not pinned.** No test asserts
   Next is disabled before a job finishes, or that a dry
   check/preview leaves it disabled (`linuxJobDone` false is
   asserted, the button and `furthest` are not). Mutation M4:
   `canProceed(WizardStep.linuxCard)` returning `true`
   unconditionally — 14/14 passed; the wizard could offer Done
   with nothing done. Done itself is presented in one branch
   only (card written, BL31 required, `:116-123`): storage-only
   and preseed-only Done ("no card written" title) are never
   navigated to, and the no-BL31 card branch is inexpressible
   with the fake (both Linux devices set `linux_bl31_swap`).
   Back/rail behaviour beyond two absent rail keys (`:85-87`:
   journey/build/backup/unlock/connect/review/firstBoot rails,
   returning to device, switching ARC-D→ARC-S or to a non-Linux
   device with inputs/approvals in place) is unpresented.

5. **Failure surfaces are sampled at check/preview, not at the
   real run.** `cardFailure` is injected only before checks
   (protected drive, failed re-check); a write-stage failure
   (after tick, non-swap) — error shown, no `card-written`,
   `linuxJobDone` false, approval spent, retry needs a fresh
   check — is never presented. Storage failure is presented at
   re-preview and as a swap at Prepare, never as a plain
   Prepare-stage failure. Preseed refusal asserts only that the
   force checkbox appears (`:278-287`): error title/message,
   log path, `linuxJobDone` revocation after the earlier
   success, and force being spent by a failed forced retry
   (the tip test covers the tick-spent shape for a second
   refusal, not the error surface) are unasserted. Host shapes:
   macOS card check fails inline (`:165-175`), but storage and
   preseed working on a non-Linux host — the stated reason the
   step is reachable there — are never run, and no Windows-host
   shape is presented at all.

6. **Payloads are presence-only.** Mutation M5, all surviving
   together: erase-confirmation title naming "some drive"
   instead of the drive (exact size likewise unread), storage
   report kept-changed/unplaced counts swapped, and preseed-done
   profile/path blanked. The last is masked by construction:
   `find.textContaining('medium')` (`:270`) matches the profile
   radio label whether or not the notice names it, and the
   saved path is never asserted. Same shape elsewhere: report
   counts and headings, the copied list (`ROMs/gb/game.gb`,
   `bios/scph1001.bin` never asserted; only kept/unplaced paths
   are), preview-vs-real report wording beyond the preview
   title, candidate notice device name (`untested` via
   `findsWidgets`), BL31 notice text, minimum-card-size line,
   games-drive size in checked/written notices, and the adopted-library
   notices (inexpressible: fake `games_adopted` is
   always false — fake-engine review's point). Error messages
   behind titles (protected-drive message, details, log line)
   are likewise unread.

## Low

7. **Input gating and parsing are one happy path.** Every test
   types the same valid image/drive/size and roots. Check-button
   disabled state before inputs are complete, preview/preseed
   disabled with empty root/profile, and invalid sizes
   (non-numeric, comma-grouped, zero, negative, overflow,
   whitespace) are never presented. Mutation M6 (part):
   `cardConfirmBytes` accepting comma-grouped text as `1` —
   14/14 passed. The catalog test (`:53-64`) pins profiles for
   three devices but not `linux` for ARC-S, status, BL31 flag or
   minimum bytes, and duplicates the protocol-samples check.
   One viewport (1600×2200), English only, pickers never tapped
   (typed paths only, controller sync after external state
   change unpresented); busy/stop/cancel mid-flight shapes are
   the app-state/safety reviews' zero-coverage finding — every
   helper `pumpAndSettle`s at `Duration.zero`, so no running
   state is ever observed here either. No count floor: deleting
   a whole test stays green (app-state review's point).

## Mutation summary (all survived, 14/14 each)

M1 wrong drive/size/storage-root sent to engine; M2 empty
serial/root-id bindings dropped to `null`; M3 image/size/roms
changes not invalidating approvals; M4 Next from linuxCard
ungated; M5 erase title wrong + report counts swapped +
preseed-done blank; M6 profile change keeping preseed
result/force + comma size accepted. 6/6 survived.

## Cleared

Erase unreachable before check+tick; write repeats checked
serial and hash; same-size card swap, image swap and storage
swap refused with the right codes; no-hash check approves
nothing and says why; failed re-check/re-preview spend
approvals; Prepare only after preview, repeating root identity;
no-serial/no-root-id warnings beside the approval; BL31 warned
before erase and after write; Done refuses to celebrate a
not-ready card; preseed exact call and force only after refusal
(at tip, only for `preseed_exists`, one tick one run); storage
`failed` warning at tip; ARC-S small-only; protected drive and
unsupported host shown inline without the Windows dialog.

## Gaps

Base extract on this VM, not CI or a device; `FakeEngine` is the
oracle, so real-engine refusal behaviour rests on engine and
protocol-sample tests. Mutations were run at base; tip's two new
tests were read, not re-run, and no mutation was re-run at tip.
No picker, busy/cancel, locale, narrow-window or real-filesystem
shape was exercised.
