# Adversarial review: `installer/app/test/final_review_test.dart`

Queue base `373eaef6` (649 lines, 20 tests). Byte-identical at linux-next
tip `fe5b0e7a`, so all findings stand at tip. Run from a base extract with
the local Flutter toolchain: **20/20 passed**; 3 of 5 mutation probes
stayed green. Deduped against the `flow_test.dart`, `events.dart` and
`common.dart` reviews (presence-vs-exactness, decoder defaults and dialog
binding already filed there) — new, file-specific findings only.
Review only; no fixes.

## Verdict

A well-aimed regression suite for one review round: each C-group pins a
user-visible promise end to end through the real widget tree against
`FakeEngine` (update-mode refusal → switch to full needs a fresh
confirmation; translated error title with the English message behind
Details; failed driver install/clean shown, not swallowed; download-mode
steps again on `device_not_found`; Linux rule vs macOS silence; picked
files reach the space check; free-up-space before a build never offers
backups or the current image; backup deletion only for listed, ticked
folders; partitions row follows mode; Copy details carries both logs).
Several assertions are exact where it matters: the flash call sequence,
the sorted `--import` list, the single `clean --path` for the chosen
backup, `canRunAgain == false` after switching to full. Weaknesses are
the unpresented second shapes around each promise: one journey, one
device, one locale pair, success-only retries, and amounts/headers
asserted by presence rather than value.

## Findings

### Medium

- **Free-up-space amounts and non-scratch kinds are presence-only.**
  C-7 ticks nothing: scratch is pre-chosen, downloads/image are asserted
  unchecked and never selected, so a free-up run that only ever cleans
  scratch stays green (mutation-verified), and `freedBytes` forced to 0
  stays green — `free-up-freed` presence is asserted, never the amount,
  and the button's size label is never read. The "Check again" path is
  likewise only presented when the clean freed enough; still-not-enough
  (dialog again, build still blocked) and cancelling the free-up dialog
  are unpresented, because `FakeEngine.clean` always frees the full
  listed bytes into `freeBytes`.
- **Backup deletion failure and multi-select are unpresented.** C-8
  deletes one of two backups, cancels once, and pins the unlisted-path
  guard (removing it goes red). Never presented: both backups ticked
  (two `--path` args, order), `cleanFailure` during `deleteBackups`
  (dialog behaviour, error surfacing, items still listed), deleting
  after a failed attempt, or a backup list that changes between
  `loadCleanItems` and confirm — identity is the path string captured
  earlier, and the dialog indexes rows `backup-0/1` by list position.
- **Copy details is `contains`-only.** C-11 asserts the clipboard text
  contains the panic line and one run-log stage line, and that the
  "copied" notice appears. Dropping the whole diagnostics header
  (device/profile/host/language/log-file lines) stays green
  (mutation-verified); order of the two logs, truncation of a long
  stderr log, clipboard failure (mock always succeeds), and what else
  rides along (workspace paths, serials in engine output) are unpinned.
- **Retries are success-only and single-shape.** Driver install fails
  once then succeeds on the same tap target; clean fails once with no
  retry presented; `device_not_found` Run again is presented only for a
  full install on the first-time journey — update-mode Run again
  repeating `flash update` (the mode-preservation half of the C-1/C-4
  contract), a second consecutive `device_not_found`, and Run again
  after a dry run are unpresented here. Double-tap/concurrent starts
  are invisible: every helper `pumpAndSettle`s, `FakeEngine` steps are
  `Duration.zero`, so busy states are never observed mid-flight.
- **Mode guards are sampled, not bounded.** C-1 asserts
  `allowedModes` *contains* update+full (order and exactness unpinned),
  default full, and reset on journey re-pick. Unpresented:
  `setFlashMode(update)` on a journey that doesn't allow it, mode
  reset on device/profile change (not just journey), a journey whose
  modes list is update-only or empty (the `defaultMode` fallback), and
  unknown mode strings in the plan being dropped silently by
  `allowedModes`.
- **Error-title coverage is one code, one locale.** C-2 drives
  `wrong_device` in German and the unknown-code fallback in English
  only. A hint-less error (body fallback), an error whose hint equals
  the message, `local: true` errors with args (the C-11 crash shape
  through the title path), and the unknown-code title in a non-English
  locale are unpresented; the rest of the code table rests on
  `error_titles_test.dart`.

### Medium-low

- **One device, one profile, one window.** Every test is the RG Cube,
  `medium` profile, `/ws` workspace, 1600×1400 viewport. The partitions
  row, confirm body and backup labels are pinned to that fixture's
  strings; a second device/profile shape, small-window overflow of the
  dialogs, and RTL/long-translation layout are unpresented. The
  download-mode guide assertion hardcodes the English text
  `'Enter download mode'` from the fake plan, so guide localisation
  regressions are invisible here.
- **Legacy-plan shape is one dialect.** C-9's legacy case sends only
  `partitions`; per-mode fields present-but-empty, `partitionsUpdate`
  without `partitionsFull`, and an erases list on update are
  unpresented — `partitionsText`'s `—` empty case is never asserted.
- **Picked-files identity is string-join deep.** C-6 pins sorting and
  the exact call string, but duplicate picks, a path with spaces (the
  call-string oracle can't distinguish one path from two), picking then
  unpicking to empty, and a picker that throws are unpresented;
  `pickPackFiles` is a mutable global the test swaps and restores.
- **No count floor; numbering gap.** Deleting a whole C-group stays
  green (nothing pins the 20), and the groups run C-1…C-9, C-11 — no
  C-10 exists in the file, so whatever that case was, it has no test
  here and nothing notices.

## Cleared

- `full_install_needed` suppressing Run again and requiring a fresh
  full-install confirmation (mutation: removing the `!needsFull` gate
  goes red); flash call sequences exact in C-1/C-4.
- `deleteBackups` ignoring unlisted paths and `setCleanChoice('backup')`
  being refused (mutation: accepting any path goes red).
- English engine message hidden until Details is opened; hint as body.
- macOS making no `drivers` call at all; Linux rule install clearing
  the notice; FAT32 offering no free-up path.
- Picked files sorted into both space checks and dropped when switching
  back to download.
- Backup dialog: none pre-ticked, confirm disabled until a choice,
  cancel deletes nothing, the unchosen backup remains listed.

## Gaps

Run from a base extract (`flutter pub get --offline`, local toolchain),
not CI; `FakeEngine` is the oracle for engine behaviour, so real-engine
protocol drift rests on `protocol_samples_test.dart`/engine tests.
Mutation probes were five named edits, restored after each. No device,
driver, or real filesystem deletion was exercised.
