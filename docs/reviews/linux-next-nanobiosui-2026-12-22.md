# Adversarial review: `nano/NanoBiosUi.cpp` (1,283 lines)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`975da983` and on PR #164 (`remove/drastic-runner`, `af0ddc04`, does not touch
it), so every finding stands at tip. Review only, no fixes.

Dedupe: the NanoBiosWorker review (install completeness, force-stop/settings
phase, manifest trust), NanoMenuPS3Folder (folder-browser listing queue,
single-entry cache, symlink-following picker), NanoSdMove (move/sync
internals), NanoMenuSetupWizard (installing step's missing failure surface,
setup state reset), and NanoButtonMapArt (its palettes re-declare this file's
modal colours and have drifted) are cited where they overlap, not re-raised.
Extensions are marked.

## Architecture verdict

`[core]` (`nano/build/sources.txt:131`) and honestly shared in form — no
platform `#if`, the same TU draws the Game Settings modal and setup's BIOS
page, and the page/input model (wrapped lines, row/link/button focus,
scroll-then-repick) is more carefully thought through than most Nano dialogs.
But it is three subsystems on the `NanoMenu` god-object — the BIOS dialog
(open/input/page/draw, `:94-947`), setup's SD-card/SD-move steps
(`:1054-1281`), and the shared setup footer/frame (`:964-991`) — with all
state as bare members (`NanoMenu.h:7420-7468`), no dialog/session object, and
two borrowed state machines it does not own: the folder browser's globals
(`mGsFolderPath`, `mFolderPickTarget`, the single-entry listing cache) and
the install worker's split `busy`/`progress` flags. Recurring defect class:
a correct guard or latch applied at exactly one entry point (open, not
install-start; wait-for-earlier, not progress→report; settled-gate on the
neighbouring setup pages, not this one), and render functions that are also
the state machines (`biosDlgTick`, `setupSdMoveTick` run from draw).

## Medium-high

1. **SETUP_SDMOVE has no timeout, cancel, or skip — a hung move soft-locks
   setup.** `setupSdMoveTick` (`:1157-1225`) advances phases only when the
   file job, the deletion of internal copies, and the emulator-settings sync
   report idle/done; no phase has a deadline or a failure surface, and the
   page draws no footer until phase 4 (`:1270`). Input agrees: Back has no
   SETUP_SDMOVE case (`NanoMenuSetupWizard.cpp` `handleSetupBack`), and
   A/Start advance only at phase 4. A move wedged on a dead share, a pulled
   card mid-copy, or a sync that never clears `mEmuSyncRunning` leaves setup
   on "Moving Files..." forever with power-off as the only exit — the same
   shape as the SetupWizard review's installing-step finding, on the step
   this file owns. The tick also runs only from `renderSetupSdMove` and only
   once `mSetupTransitionAlpha >= 1.0f` (`:1158`), so anything that stops
   that page rendering (panel release, display sleep) stalls the moves
   themselves, not just their display. Phase 5 additionally waits on the
   global `mEmuSyncRunning` counter, so an unrelated sync started elsewhere
   (card adoption) holds the phase, and `mEmuSyncRestored` — reset in phase
   2, incremented by whichever sync finishes — can credit this step with
   another sync's restore in the done note (`:1208-1210`).

2. **The running-game guard misses parked/background emulators and is only
   checked at open.** `biosDialogOpen` refuses the modal when
   `sys.gammaos.nano.app_launched` is set (`:96-102`), but that prop is
   cleared when an app returns home — including a Keep Running parked game,
   whose process stays alive frozen (`sys.thimsy.launch.parked` is the
   record; nothing here reads it). From home with a parked emulator, the
   dialog opens and `biosFolderChosen` (`:144-157`) starts an install with
   no recheck of either prop: on Android the worker `am force-stop`s the
   parked app (unsaved state lost, the exact outcome the guard's banner
   promises to prevent); on Linux it rewrites the frozen emulator's ini
   under it (extension of NanoBiosWorker finding 8). The same gap applies
   in time: the modal deliberately lets power/volume/Anbernic-button
   through (`NanoMenuInput.cpp:4036-4045`), so parking or launching during
   the progress page is not excluded by anything in this file, and setup
   (`setup=true`) skips the guard entirely.

## Medium

3. **Progress→report ignores a still-busy worker; the page state is two
   unsynchronised flags plus a 3 s heuristic.** `biosDlgTick` (`:183-192`)
   moves to REPORT as soon as `progress.done` (or 3 s without `running`),
   without consulting `mBiosBusy`. When a queued manifest reinstall takes
   over from the user's install (busy stays true, progress is the finished
   install's), the report invites Continue/close while the reinstall is
   still copying and force-stopping; `mBiosWaitEarlier` — the mechanism
   built for exactly this — is only chosen in `biosDialogOpen` (`:105-108`),
   never on the progress→report transition. Launch gating on
   `biosWorkerBusy()` bounds the damage, but setup can advance to finish
   over a running reinstall. The 3 s arm also fabricates a report:
   `mBiosReport.done` is forced true (`:189`) over zeroed counts, so an
   install that never started (or whose progress was reset) reports
   "Installed: 0 / Already installed: 0 / ..." as a result rather than an
   error. Conversely `mBiosCancelAsked` is reset by every
   `biosDlgSetMode`, so reopening the dialog over a cancelling install
   re-arms an enabled Cancel button and loses the "Cancelling..." state.

4. **The picker borrows the Game Settings folder browser's globals and
   leaves them pointing at the BIOS folder.** `biosBuildPick` (`:110-116`)
   restores `mFolderPickTarget` but `buildFolderBrowser` also writes
   `mGsFolderPath` and the single-entry listing cache
   (`NanoMenuPS3Folder.cpp:540-543,703+`); the pick page's "where" label
   reads `mGsFolderPath` (`:874`, `:1019`), not state the dialog owns, and
   `fbTick` adoption rebuilds whichever screen matches that path — including
   a Game Settings browser level sitting behind the modal. After the dialog
   closes, the GS browser's path and cache describe the BIOS pick, so its
   next listing adoption rebuilds from the wrong folder (PS3Folder review's
   cache findings, new producer). The loading test is also convention-only:
   last item `kind == PS3_DATA_LEAF` (`:162`) doubles as "still loading",
   so any future leaf entry in this browser reads as a perpetual load.

5. **The wrapped-page cache is single-slot and keyed on geometry, not
   content.** `biosBuildLines` (`:465-467`) caches on `(fs, maxW, mode)`
   only; rows, report, pick items, alternates row, setup-vs-modal, and
   language are all outside the key, correctness resting on every mutator
   remembering `mBiosLinesDirty`/`biosDlgSetMode`. On dual-panel devices the
   two panels alternate geometry through the one slot, so the whole page —
   including `biosAllFiles()` catalogue construction and wrapping every
   line (`:558-577`) — rebuilds per panel per frame, and `mBiosVisible` /
   `mBiosScroll` are shared: the smaller panel's draw clamps scroll
   (`:641-643`) for the larger, and nav between frames uses whichever
   panel drew last. Touch zones are registered only on panel 0 against
   line indices the panel-1 pass may have just replaced.

6. **No compiled test links this TU.** Coverage is patch-text Python:
   `tests/unit/test_setup_footer.py` (its docstring: "Nothing is built or
   drawn here: the patch's text only") pins footer slots/glyphs by substring,
   and `test_nano_units.py` counts `esdeSetupAfterMove()` occurrences in
   `setupSdMoveTick`. No unit or headless-scenario test opens the dialog,
   drives nav/repick/scroll, starts/cancels an install, picks a folder, or
   runs the SD-move phases — findings 1–3 are all in that blind spot, and
   the footer test's substring pins would pass with the touch zones wired
   to the wrong buttons.

## Medium-low / low

- **Focus order asymmetry:** Down from Select Folder scrolls instead of
  reaching Skip (`:214-217`), Up from Skip jumps to the link past Select
  Folder (`:210-211`); Skip is reachable only via Right/tap despite the
  comment's row→link→Select→Skip sequence (`:196-197`). Left/Right from any
  row also discard the row focus for a button (`:228-234`).
- **No settled-gate on the BIOS setup page:** neighbouring pages refuse
  presses while fading in (`setupPageSettled()`, SD-card/datetime), but
  `biosDlgKey`/select and the page's touch zones act during fade-in, so a
  second Continue press meant for the SD-move done page can land on the
  BIOS list (row 0's Alternates, or Skip if focus was left there).
- **Overflow instead of shrink:** dialog buttons are sized from labels with
  no cap against page width (`:778-784`) — long translations on a narrow
  panel push them off-panel, touch zones included; the Alternates link
  width can make the row width negative (`:534`, clamped only to a 40 px
  wrap that then overflows). SD-card intro/explanation and the SD-move
  done note grow `y` with no bound except one break in the explanation
  (`:1135`), silently clipping under the footer/divider on long
  translations or font boost. The modal title is the only text that
  shrinks to fit (`:866`).
- **Translated format strings into fixed buffers:** `snprintf` with
  `trDyn(...)` formats into 600/300/400/200/160-byte buffers
  (`:491-494,525-527,560,593-600,898-902`) truncates mid-UTF-8 on long
  translations, and a translation whose `%` specifiers drift from the
  English is UB at the call site; nothing here validates either.
- **`biosShownPath` mislabels:** prefix match without a boundary
  (`:76-84`) turns `/storage/emulated/01/...` into "Internal storage1/...",
  and every other `/storage/<vol>` — USB, bind-mounted share — is labelled
  "microSD card", the exact misnomer `buildFolderBrowser` avoids for shares.
- **Palette copies and ink choice:** the modal palettes (`:824-858`) are
  re-declared positionally for setup (`:1005`, `kBtnInk` hardcoded 0.08),
  and focused-button ink is picked by Rec.601 luma > 0.6 (`:860-861`): a
  saturated green Minima/DSi accent (luma 0.587) gets white ink at
  ~1.4:1 contrast on the focused button. Dedupe: NanoButtonMapArt finding
  5 (its copies of these palettes have already drifted).
- **Setup frame/footer API:** `BIOS_SETUP_FRAME` is a macro that mutates
  global `ps3::` layout state and declares locals (`:955-962`);
  `drawSetupFooter` silently drops hints past two and encodes buttons as
  magic glyph ints (`:970-980`), with the touch mapping
  `glyph==0?A:1?B:Start` re-derived here rather than shared with the other
  footers it claims to match.
- **Touch zones capture bare indices:** row/link/button lambdas capture
  `rI`/`focus`/`mode` and check only shown+mode (`:664-675,704-709,
  792-797`); a listing or rows replacement between registration and
  dispatch acts on whatever now sits at that index (same class as the
  Minima/PS3Folder touch findings).
- **Small:** install folder path logged verbatim (`:155`); picker label and
  progress-current truncation re-measure the whole string per code point
  dropped (`:586-590,918-921,1059` — bounded by filename length, but the
  SD-move status line is not); `biosDialogClose` leaves mode/setup/sel/rows
  stale for the next open to overwrite; report lines from the worker are
  drawn untranslated by design (`:601`) while every other line goes through
  `trDyn`, so a partial-translation report mixes languages silently.

## Checked / cleared

- Modal key capture: caller swallows every key except power/volume/
  Anbernic/touch/d-pad while `mBiosDlgActive` (`NanoMenuInput.cpp:4039-4045`);
  setup routing consumes non-d-pad keys while transitioning and routes the
  rest through `biosDlgKey` with a setup-switch fallback that cannot advance
  past BIOS except via report/Skip.
- Nav bounds: row/link/button focus arithmetic, tall-row scroll-through,
  repick-to-visible, ensure-visible heading/top-row handling, picker clamp,
  and page-key scrolling all stay in range on the paths traced; `selRow`
  and row-tap loops guard against stale `mBiosRowFirst` sizes.
- Link sentence: `%s` substitution, per-line link span recovery, RTL
  segment ordering, and underline/focus framing are coherent when
  `wrapTextToWidth` preserves substrings (the assumption is unguarded —
  a wrap that normalises whitespace drops the link span silently, leaving
  an invisible-but-focusable link; noted, not counted above).
- Folder choice: `@default`/empty refused, busy install reported not
  started, picker opens at the card's bios folder with Select This Folder
  pre-focused, Back from picker/report/alts/all returns focus to the
  documented row/button.
- Setup SD-card page: defaults On only when the card already has the
  folders, tap/Left-Right toggle is settled-gated, footer Continue is the
  only advance, explanation text matches the selected row's option.
- Outline-mode save/restore in all three setup renders has no early return
  between set and restore; progress fraction is clamped; scrollbar thumb
  math is bounded; `biosDropFirst/LastCp` never split a UTF-8 sequence on
  valid input.
- Classification: `[core]` in sources.txt and Android.bp, consistent with
  the shared modal+setup use; Android-only surface is limited to
  `property_get_bool` and log/clock headers behind existing shims.

## Refactors, leverage order

1. **One dialog session object** owning mode/focus/scroll/lines-cache key
   (content generation + geometry + panel), picker state (own path, not
   `mGsFolderPath`), and install-page state derived from a single
   worker-state snapshot (busy/progress/cancel together). Kills findings
   3–5 and the touch-index class.
2. **SD-move as a job with a deadline and a failure page**: phase timeouts,
   a Cancel/Skip footer while moving, tick driven from the wizard update
   rather than render, sync wait scoped to the sync this step started.
3. **Guard at install-start, not just open**: refuse/warn when
   `app_launched` or a parked launch exists, rechecked in
   `biosFolderChosen`; setup path included.
4. **Shared setup chrome**: `SetupFrame`/`drawSetupFooter` extracted with
   the other setup pages (typed glyph enum, no hint truncation), one
   palette source for modal+setup+ButtonMapArt with contrast-checked ink.
5. **A headless scenario** that opens the dialog, navigates, picks a
   folder, cancels, and runs SD-move phases against fakes — replacing
   substring pins as the only coverage.

## Gaps

Static review only: no build, device, or host run; no crafted card/share/
translation PoC. Parked-launch reachability and dual-panel render order are
traced from caller code at base, not observed on hardware. Dedupe by prior
report text.
