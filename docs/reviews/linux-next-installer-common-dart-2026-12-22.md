# Adversarial review: `installer/app/lib/widgets/common.dart` (872 lines)

Reviewed at queue base `373eaef6`. Current linux-next `b7f38abd7` adds
one line (`'preseed_exists'` in `errorTitleFor`, :517 at tip) for the
engine code added since base; it fixes none of the findings below.
PR #164 (`af0ddc04`) does not touch the file. Review only; no fixes.

Evidence: full read with callers (`home_shell`, build/install/linux-card/
unlock screens), `events.dart`/`app_state.dart` contracts, and the
engine `Code` enum traced at base; `flutter test
test/error_titles_test.dart test/log_file_test.dart` from a base
archive extract, **37/37 passed**; `formatBytes`/`logFolderOf`/
`Uri.directory` edge cases probe-verified with the installed Dart.
Deduped against the `app_state.dart` review (unbounded run log +
notify-per-event + `diagnostics()` full-log copy; space-dialog
error-before-result and non-flash labelling; clean/driver/catalog
locking), the `safety_test.dart` review (confirm-dialog stacking
never staged; instant-cancel masking), and the `fake_engine.dart`
review — cited, not re-raised.

## Architecture verdict

The shared-widgets shape is right — one `Notice`/`RunView`/
`ErrorNotice` vocabulary every screen renders, error titles keyed by
stable engine code, platform pickers behind replaceable seams. But
the file is a grab-bag whose seams are conventions, not contracts:
formatting, step labels, dialogs, native pickers, clipboard and
URL launching, the error taxonomy, and `AppState`-coupled notices
all live here, importing engine + state + provider + three platform
plugins. Error suppression, dialog identity, and picker failure are
each decided by caller discipline that nothing in the API expresses.

## Medium-high

1. **Guide links open any scheme, unvalidated, with failures
   unhandled.** `GuideList` (:153) does
   `launchUrl(Uri.parse(steps[i].link!))` on a string that comes
   from the engine plan (`GuideStep.fromJson`, `events.dart:332`,
   no validation there either; guides originate in the catalog).
   There is no scheme allow-list, so a catalog/guide entry with
   `file:`, a custom app scheme, or an intent-style URL is handed to
   the OS on one tap, with the button tooltip just "Open" and the
   destination nowhere shown. A malformed link makes `Uri.parse`
   throw `FormatException` synchronously inside `onPressed`
   (probe-verified shape), and a `launchUrl` that returns false is
   silently ignored — the tap simply does nothing. An empty-string
   link still gets a button. Today's catalog links are two https
   wiki URLs, so this is a trust-boundary gap, not a live exploit;
   the fix is https-only (or https+http) validation at parse or
   render, destination in the tooltip, and a caught failure.

2. **`RunView` suppresses two error codes unconditionally and the
   API cannot say who else handles them.** `not_enough_space` is
   always hidden (:231-233); `unsupported_host` is hidden unless
   `showUnsupportedHost`. The compensating dialogs live in
   `home_shell` driven by `AppState` fields, and `_follow`
   (`app_state.dart:1574-1592`) deliberately excludes card/storage
   runs from both — so a `not_enough_space` from those runs is
   shown nowhere (only buried in the log Details), while their
   `unsupported_host` needed the opt-in flag to be visible at all.
   The asymmetry is the tell: one code got a `show…` flag, the
   other is hard-suppressed. At base the engine only raises
   `not_enough_space` from the build space check (`job.rs:249`),
   so the card/storage hole is latent; any new emitter, or a
   caller that forgets the flag/dialog pairing, fails silently
   with a run that ends and no error shown. Suppression should be
   a required, explicit choice per call site (or the dialog state
   passed in), not a default.

3. **Picker/clipboard/open-folder failures are indistinguishable
   from cancel, and one feature has no fallback.**
   `pickPackFiles` (:453-470) returns `[]` on any exception, the
   same as cancelling; `pickDirectory`/`pickImageFile` return
   null; `_openFolderWithLauncher` (:612-618) swallows both
   exceptions and a false `launchUrl`; `CopyDetailsButton`
   (:756-762) awaits `Clipboard.setData` with no catch, so a
   clipboard failure is an unhandled async error and no feedback.
   Directory and image have text fields to fall back on; the
   package-file source does not (build screen offers only the
   picker), so a broken/unavailable picker on some platform makes
   "files I already downloaded" silently dead — the button does
   nothing, forever, with no message. The seams are also plain
   mutable globals (:436, :450, :475, :610): any code in the
   process can replace them, tests must save/restore by hand
   (and one suite restores to a stub, not the original —
   `flow_test.dart:511`), and there is no result type that could
   carry "unavailable" vs "cancelled".

4. **Dialogs return bare values with no identity, and nothing
   stops stacking.** `confirmStopInstall`/`confirmStopCard`/
   `showSpaceDialog`/`showNeedsWindowsDialog` (:278-433) are
   free functions over a `BuildContext`; the space/needs-Windows
   pair is guarded by `home_shell`'s `_dialogOpen`, the stop
   confirms are guarded by nothing. Stop button + OS window-close
   stacks two confirms (the safety review notes this is never
   staged; the API offers no token to prevent it), and a space
   dialog answered after a close-confirm shutdown still runs its
   `recheckSpace`/folder choice against a shutting-down state.
   The answer is also unbound: `SpaceChoice.checkAgain` carries
   no problem identity, so a stale dialog's answer acts on
   whatever `spaceProblem` is current when it lands. One dialog
   coordinator owning identity + single-flight would close the
   class.

5. **Local-error details are suppressed exactly where they are
   the only diagnostic.** `ErrorNotice` hides Details for every
   `error.local` (:709). For the parse/unexpected-failure arm of
   `process_engine.dart:379-387` the message is `'$e'` — the
   actual exception — and the title can only say exit `?`; the
   message is shown nowhere (Copy details copies run/stderr logs,
   not the error). Conversely an unknown local code falls through
   `errorMessage` (:541) to raw `e.message` as the heading,
   breaking the file's own "engine English is never the heading"
   rule. `errorEventOf` (:561-564) wraps any non-engine throw as
   `internal` with `'$error'` as message, which then *is* shown
   under Details — paths/exception text included. The local-code
   set is not tied to its producers the way engine codes are tied
   to `error.rs` by `error_titles_test.dart`.

## Medium

- **`formatBytes` rounds into the next unit and conflates zero
  with unknown** (:11-20, probe-verified): 999,500–999,999 bytes
  render `1000 KB`, 999,999,999 renders `1000 MB`; `0`, negative
  and unknown all render `—`, so "0 B free" and "free space
  unknown" are the same sentence in `spaceProblemText` (:843-853,
  whose unknown-reason arm also interpolates need/free/drive
  unchecked — `—`/`—` when the check gave no numbers). Decimal
  separator and unit names are hardcoded English in an otherwise
  fully localized app. No test touches `formatBytes`.
- **Empty strings defeat the null checks**: `needsWindowsText`
  (:40-41) uses `??`, so an empty catalog `host_message` yields
  an empty dialog body (and duplicates `DeviceInfo.
  needsWindowsMessage` in `events.dart:224` with a different,
  localized default — two sources for one sentence); guide
  `link: ''` gets a dead button (finding 1); `Notice` shows a
  whitespace-only body as a blank line (:104).
- **Space-reason strings are triplicated** (`common.dart:850-851`,
  `build_screen.dart:128`, `home_shell.dart:129`) with unknown
  reasons falling through to the ordinary space text and the
  free-up offer — a new engine reason (the `preseed_exists`
  pattern) silently mislabels instead of failing a test. No
  equivalent of `error_titles_test.dart` pins reasons or local
  error codes; that test also checks titles exist and differ
  from Unknown, not that they are the *right* titles (swapped
  titles pass).
- **Accessibility**: no `Semantics` anywhere in the app;
  `Notice` severity is colour + icon only, dynamically appearing
  error/prompt notices are not live regions, the guide-link
  button announces just "Open" with no destination, and
  `StepPage`'s title is not a header. A screen-reader user can
  miss the prompt that blocks a flash and the error that ended
  one.
- **`PromptEvent.image` is parsed and never rendered**
  (`events.dart:93-103`; `RunView` :214-225 shows title/body
  only). Protocol sample has it null today; if the engine starts
  sending the physical-step image the protocol implies, the app
  silently drops it.
- **`logFolderOf` lexical edges** (:601-608, probe-verified):
  `C:a.log` (drive-relative) and `''` both yield `.`, so Open
  log folder opens the process cwd; `\\server\a.log` yields
  `\\server` rather than a share; a trailing-separator path
  yields its parent. Engine log paths are absolute today, so
  these are contract edges, and `log_file_test.dart` pins only
  the four happy shapes. `LogFileLine`'s marker split (:633-638)
  also leaves a second U+FFFC visible if a translation ever
  contains one, and appends the path after the full sentence if
  the placeholder is missing.
- **Dead/duplicated surface**: `describeError` (:567-572) has no
  production caller (one test); `DriverNotice`/`DetectErrorNotice`
  take the whole `AppState` and read fields directly (:767-841),
  so they only rebuild because callers `watch` — used under a
  non-watching ancestor they would go stale silently, and
  `DriverNotice` treats every non-Linux host as Windows
  (:807-822), correct only because both call sites gate it.
- **`StepPage` builds all children eagerly** in a `ListView`
  (:58-72) and `GuideList` builds every card; fine at today's
  sizes, but the run log inside is the unbounded join already
  cited from the app_state review.

## Checked / cleared

- `errorTitleFor` covers every engine `Code` at base (21/21,
  machine-checked by `error_titles_test.dart` against `error.rs`
  in every locale; tip adds `preseed_exists` with its engine
  code). Unknown engine codes degrade to a translated Unknown
  title with the English message under Details, never as heading.
- Progress fraction is clamped at the event (`events.dart:76-77`),
  so `LinearProgressIndicator` cannot receive an out-of-range
  value from the engine; percent text matches the bar.
- Stop/space dialogs are `barrierDismissible: false` and a
  dismissed route resolves to the safe answer (`false`/`cancel`),
  never to stop/check-again. The destructive Stop action is the
  plain `TextButton`, Keep is the filled default.
- `LogFileLine` keeps the path LTR and copy-exact in RTL locales
  (pinned by `log_file_test.dart`, incl. Hebrew); `logFolderOf`
  handles `/x.log` → `/` and `C:\x.log` → `C:\`.
- Picker extension groups include an All-files escape, so the
  001–099 part filter cannot lock out a `.tar.100` part.
- `CopyDetailsButton` captures the messenger before the await;
  diagnostics content itself was covered by the app_state review.

## Refactors, in leverage order

1. Validate guide links (https allow-list, non-empty) at
   `GuideStep.fromJson` or render; show destination; catch
   launch failure with a notice. Same treatment for
   `openFolder`'s ignored false.
2. Make `RunView` error suppression explicit per call site
   (required `handledElsewhere` set), so a new code/emitter
   cannot be silently swallowed; add the missing
   `showSpace`-equivalent or drop the special case.
3. Picker results as a sealed type (`picked`/`cancelled`/
   `unavailable`) injected rather than mutable globals; surface
   unavailable for the package picker, which has no text-field
   fallback. Catch clipboard failure in `CopyDetailsButton`.
4. One dialog coordinator: single-flight across all four
   dialogs, answers bound to the problem/run identity they were
   asked about.
5. Show local-error message under Details (suppress only when
   it duplicates the title); tie local codes + space reasons to
   their producers with an `error_titles_test`-style pin, and
   assert title identity, not just presence.
6. `formatBytes`: promote on rounding, distinguish 0 from
   unknown, localize separator/units; treat empty
   `host_message`/link as absent and delete the duplicated
   needs-Windows default.

## Gaps

No device/desktop run: picker, launcher, clipboard and dialog
behaviour on Windows/macOS/Linux are from code and Dart probes,
not the running app. `flutter analyze` and the full suite were
not run (only the two directly relevant test files, 37/37).
Catalog trust for guide content is as cited from prior reviews;
whether a future catalog is fetched rather than bundled was not
re-traced here.
