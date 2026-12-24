# Adversarial review: `installer/app/lib/screens/linux_card_screen.dart`

Queue base `373eaef6` (550 lines). At current
`linux-next` tip `3f3bc53d` the file is 552 lines
(+40/−38): the storage report gains a `failed` list with
an incomplete (not green) notice and a "+N more" line
under each truncated path list, and the preseed replace
checkbox is offered only for `preseed_exists` instead of
any `bad_input`. Those three base shapes are fixed at
tip and are not re-raised below; every other finding
stands at tip. Review only; no fixes.

Evidence: full read of the file at base and the tip
diff, the Linux-card half of `state/app_state.dart`
(approvals, busy, job starters), `widgets/common.dart`
(`StepPage`, `Notice`, `RunView`, pickers,
`confirmStopCard`, `formatBytes`), `home_shell.dart`
step switching, the English strings, and
`test/linux_card_test.dart`. The suite was run from a
base extract of `installer/app`: **14/14 passed**.
Deduped against PR #160: the app-state review
(approval binding, cross-invalidation of Linux
approvals, catalog-swap invalidation, shutdown), the
sdcard/storage engine reviews (identity, adoption,
`failed[]` reporting), and the common-dart review
(picker failure indistinguishable from cancel, dialog
stacking, `formatBytes` rounding); those are cited
where they interact, not re-raised.

Verdict: the shape is right. Three alternative jobs
(write a fresh card, prepare storage on an existing
card, save the profile choice) are separated and
labelled as alternatives, not steps; the erase tick is
only reachable after a passed check for the exact
inputs shown, with the swap warning directly above it;
BL31 and adopted-library warnings appear before the
erase, not only after; Prepare only repeats a preview
the user has seen, with the no-root-identity warning
beside it; replacing a preseed choice is offered only
after a refusal; text controllers are kept in step with
`AppState` and disposed; everything disables while any
job is busy, and `unsupported_host` is shown inline
where the needs-Windows dialog would name the wrong
computer. The weaknesses are state honesty at the
edges: a profile choice that nothing saves, sections
that stay runnable with no (or a non-Linux) device, and
disabled controls that never say why.

## Medium-high

1. **The profile choice at the top of the screen is
   saved by nothing except the preseed job at the
   bottom, and the screen never says so.** Selecting a
   profile (`:151-167`) only sets
   `s.linuxProfileId`; the card write does not carry it
   (`_startCard` passes device/image/drive/size/serial/
   hash, no profile) and neither does Prepare storage.
   The only writer is "Save profile choice" on a mounted
   data folder (`:487-546`), which the preseed help
   itself says a fresh card cannot provide. So the
   natural flow the layout suggests — pick `medium`,
   write the card, Next (enabled by `linuxJobDone`),
   Done — silently discards the choice, under a heading
   whose help text calls it "the profile choice saved
   for the first start". The same applies after Prepare
   storage alone. Nothing on the write/storage sections
   or at Next warns that the selection is unsaved, and
   the preseed-done notice is the only place the saved
   profile is ever named back.

2. **No section is gated on there being a Linux device
   at all.** The screen renders every job for
   `device == null`, a non-Linux device, or a device
   with no profiles: the profile radio group is simply
   empty (`:158`), the card check is silently disabled
   (`cardInputsReady` requires `device?.linux`), but
   Preview/Prepare storage are enabled on a non-empty
   root alone (`:410-421`, and `startStorage` checks no
   device), so storage can be prepared — files copied —
   with no device selected or the wrong kind selected.
   The preseed button is enabled whenever a root and a
   (possibly stale, per the app-state catalog-swap
   finding) profile id exist (`:513-520`); with
   `deviceId == null` it is enabled and does nothing at
   all (`runPreseed` returns silently). The device's
   name appears nowhere except inside the candidate
   notice, so in these states the screen gives no hint
   which device, if any, the three jobs belong to.

## Medium

3. **Candidate-ness is hardcoded in the strings while
   the notice is gated on status, and profiles are raw
   ids.** The subtitle ("For a candidate Linux
   device"), profile help ("on this candidate device")
   and preseed-done text say candidate/untested
   unconditionally; only the candidate `Notice` checks
   `device.status == 'candidate'` (`:124-135`). When a
   Linux device graduates to `testing`/supported, the
   notice disappears and the rest of the screen still
   calls it an untested candidate. Separately, profile
   radios show the bare catalog ids (`small`, `medium`)
   with no localized name, summary, or consequence
   (RAM, what changes), in every language; duplicate
   ids would collide on `ValueKey('linux-profile-…')`
   and an empty-string id would render pre-selected
   against the `?? ''` group value while
   `linuxProfileId` is null and preseed stays disabled.

4. **The erase confirmation names less than it
   approves.** The checkbox title is drive + exact size
   only (`:308-317`); the image path, device, adopted-
   library state and BL31 consequence are notices
   elsewhere on a long scrolling page (BL31 at the top
   of the section, `:174-183`, far above the tick after
   three fields and the check row). A user who scrolls
   straight to the tick and the generic "Erase and
   write card" button confirms an erase whose image and
   not-ready-to-boot outcome are off-screen. The
   binding underneath is exact (app-state review,
   cleared), so this is purely what the confirmation
   surface itself states at the moment of consent.

5. **Disabled controls never say why, and one enabled
   path is doomed.** Check/Prepare/preseed disable
   silently for empty fields, a non-numeric or
   comma-grouped size (`cardConfirmBytes` accepts
   digits only, no error text on the field), a missing
   profile, or an unpreviewed storage root; the
   minimum card size is displayed (`:184-187`, rounded
   by `formatBytes`) but never compared with the typed
   exact size in the UI, so a too-small card is only
   refused by the engine after the check. On a
   non-Linux host the notice says writing needs Linux,
   yet the whole card section stays enabled and the
   check is left to fail inline (codified by
   `linux_card_test`) — the user fills in image, drive
   and exact size before learning what the notice
   already knew. The drive field likewise accepts a
   partition path with only the helper text to say
   whole-drive-only.

6. **Picker and stop completions have no in-flight
   identity.** `_pickFolder` and the image picker await
   and then set unconditionally (`:60-63, 208-214`):
   nothing disables the button while a picker is open,
   so two pickers for one field can complete out of
   order and the slower first choice overwrites the
   second; a picker that returns after a job has
   started is silently dropped by the busy guard in
   the setter, with the field unchanged and no message.
   The stop buttons are the same shape: after confirming
   a card stop, the button stays live during
   `cancelCard()` and a second tap opens a second
   confirmation for a write already being cancelled
   (`:245-259`; dialog stacking itself is the
   common-dart finding, this is the call site offering
   it). Storage Stop has no confirmation and no
   in-flight disable either (`:422-428`).

7. **The storage report is parsed as "missing means
   zero", and preview lists say "Copied".**
   `_reportList` returns `[]` for a missing or non-list
   value and stringifies non-string entries (`:103-106`),
   so a result missing `copied`/`unplaced`/
   `kept_changed` renders a green report of zeros
   rather than a malformed result; counts are list
   lengths, and `folders_made`/`kept_identical` are
   counted but never listed, so the preview the user
   approves names neither the folders that will be made
   nor the root they belong to. In a preview, the list
   heading is still "Copied:" (`:466-473`) under a
   "nothing was written" notice. (Base's ignored
   `failed` list and silent 50-path truncation are
   fixed at tip; the storage engine review's report-
   contract finding is the producer side of this.)

## Medium-low

8. **Button rows do not wrap.** Check+Stop (`:240-263`)
   and Preview+Prepare+Stop (`:407-429`) are fixed
   `Row`s inside a page padded 32 px each side, with no
   minimum window size in the runners; at narrow
   widths, large text scale, or longer translations
   the storage row (three labelled buttons once Stop
   appears) overflows instead of wrapping. The path
   rows squeeze the field against an unshrinking picker
   button the same way (`:76-94`). Layout by
   construction; the suite runs at 1600×2200 only.

9. **Rebuild and controller-sync costs.**
   `_reportList` is recomputed for every list on every
   build (copied twice), and up to 150 path `Text`
   widgets are rebuilt on every `AppState` notification
   — including per-progress-event notifications during
   a run, when the report is not even shown yet.
   `_sync` assigns `controller.text` for any field
   whose state value differs (`:29-45`), which resets
   that field's selection/composing region; today the
   setters store verbatim so typing never triggers it,
   but any future normalization in a setter would fight
   the user's cursor on every keystroke.

10. **Accessibility and direction details.** Section
    titles are plain `Text` with no header semantics;
    the preseed progress indicator has no label; success
    notices hardcode `Colors.green` rather than a theme
    colour; report paths are forced LTR (`:472` etc.)
    but the path/drive/image fields are not, so in RTL
    locales the typed paths render in locale direction
    while the report of the same paths does not.

## Gaps

No device, real engine, native picker, or desktop run:
picker modality/completion order, dialog behaviour and
overflow widths are by construction from the widget
code and runner defaults, not observed. The suite run
was the base extract on this VM (14/14); tip behaviour
is assessed from the diff, not re-run. Whether a
graduated (non-candidate) Linux device is expected to
reuse this screen unchanged is a product question the
strings currently answer by accident. `linux_card_test`
coverage of the shapes above is that file's own queue
surface, not assessed here beyond its test list.
