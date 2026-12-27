# Adversarial review: `installer/app/lib/screens/device_screen.dart`

Queue base `373eaef6` (551 lines). Byte-identical at
current `linux-next` tip `3f3bc53d`, so every finding
stands at tip. Review only; no fixes.

Evidence: full read of the file at base, plus
`state/device_search.dart`, the device-selection half of
`state/app_state.dart` (`visibleDevices`, `selectDevice`,
`deviceNext`, `loadCatalog`, `busy`), `DeviceInfo` in
`engine/events.dart`, the shell's step switching in
`home_shell.dart`, the installer catalog device files
(32 devices; names currently unique; 31 `candidate`, 1
`testing`), and `test/device_screen_test.dart`'s test
list. Static review only: relay resources were red
(image build running, tiny jobs only) and the local
checkout tripped an execution-risk notice, so the suite
was not run here and no widget behaviour was observed;
`DropdownMenu` text-update behaviour is from the Flutter
SDK source in `~/workspace/tools/flutter`. Deduped
against PR #160: the app-state review (selection/reset
semantics upstream of this screen), the flow-test review
(small-window layout coverage), and the common-dart
review (`needsWindowsText` empty-string handling); none
of those are re-raised.

Verdict: the shape is right. Three pickers (search box,
dropdown, card grid) share one matcher
(`deviceMatches`) and one visible set, so they mostly
cannot disagree about what a query means; the dropdown
entries are cached on catalog identity + the works-here
flag instead of rebuilt per frame; picking in the
dropdown clears a hiding search and scrolls the card
into view; the empty states distinguish "search matched
nothing" from "nothing works here" and offer the
matching recovery; notes/blocks for the selection are
pinned below the list on tall windows; the badge
distinguishes automated/guided/untested/needs-other-host
and special-cases Linux boot-card devices. The
weaknesses are identity and state honesty: the selection
can become invisible on every surface while still being
the selection, the dropdown's displayed text is only
loosely bound to `deviceId`, and several states
(blocked, hidden, stale) are presented as if they were
ordinary.

## Medium-high

1. **The selection can be hidden everywhere and still
   drive Next, with its notes/blocks shown
   unattributed.** Pick a device that does not work here
   (e.g. a Windows-only device on Linux), then turn on
   "Only devices this computer can install"
   (`device_screen.dart:137-146`): the card leaves the
   grid, `_updateEntries` rebuilds the dropdown without
   it, the generation bump recreates the `DropdownMenu`
   with `initialSelection: s.deviceId` naming an entry
   that is not in `_entries` (`:232,237`) — the field
   renders blank — yet `s.deviceId` is unchanged,
   `_details` still shows that device's notes/blocks
   below a list it is not in, with no device name on
   them (`:380-400`), and Next still acts on it
   (`deviceNext` → needs-Windows/export). The same
   unattributed-details shape occurs when a search hides
   the selected card. Nothing on screen says "selected
   but hidden", and there is no clear-selection
   affordance; a user who toggles the filter to check
   what works here, then presses Next, is acting on a
   device they can no longer see. Returning to the step
   later reproduces it exactly, since `worksHereOnly`
   and `deviceId` persist in `AppState` while the
   screen state does not.

2. **The dropdown's text is bound to `deviceId` only at
   recreation, and recreation is keyed to the wrong
   events.** `_dropdownGeneration` bumps on card pick,
   works-here toggle and show-all (`:73-76,141-145,
   368-371`), but not when the catalog object is
   replaced. A language change reloads the catalog
   (`_reloadTranslated` → `loadCatalog`): `_updateEntries`
   rebuilds `_entries`/`_byId` for the new catalog
   (`:58-70`), but the `DropdownMenu` keeps its
   controller text; per the SDK, `didUpdateWidget`
   updates the text only when the new `initialSelection`
   is found in the entries, and an entries change alone
   never touches the text. So a renamed/removed device
   leaves the old label displayed over a selection that
   no longer matches it (or no longer exists —
   `loadCatalog` never clears a `deviceId` absent from
   the new catalog, and this screen never checks).
   Symmetrically, finding 1's blank field is the same
   mechanism from the other side. The screen treats
   `initialSelection` as a controlled value; it is not
   one, and the generation counter papers over only the
   three transitions the author enumerated.

3. **Dropdown identity is the display name, which the
   catalog does not guarantee unique.** Entries are
   `DropdownMenuEntry(value: d.id, label: d.name)`
   (`:67-69`) with no maker/SoC/display qualifier, and
   `searchCallback`'s exact-match arm returns the first
   entry whose label normalizes to the query
   (`:242-254`). Two revisions of one model — the
   pattern already present in the Linux catalog
   (`magicx-xu10-a`/`-b`, both "MagicX XU10") — would be
   indistinguishable in the dropdown, and typing the
   exact name would highlight the first revision
   regardless of which the user owns; filtering by SoC
   (supported, `:238-241`) shows name-only rows that do
   not confirm why they matched. The cards at least show
   SoC/display (`:502-508`), but when those are equal or
   empty the grid is equally ambiguous, and nothing in
   the screen falls back to showing the id. The engine
   validates duplicate ids (`catalog.rs`: "duplicate
   device"), not duplicate names, so this is reachable
   by catalog growth alone. (Current installer catalog:
   32 unique names, so this is latent, not live.)

## Medium

4. **Dropdown scroll-to-card silently does nothing in
   the short-window layout.** `_pickFromDropdown`
   scrolls via `_cardKeys[id]?.currentContext`
   (`:79-94`), which exists only if the card is built.
   In the tall layout the grid is a
   `SingleChildScrollView`+`Wrap`, so every card is
   built; below 560 px height the whole page is a
   `ListView` (`:153-162`), which builds children
   lazily around the viewport — a device picked from the
   dropdown whose card is far down the list has no
   context, `ensureVisible` is skipped, and the user is
   left wherever they were with the selection changed
   off-screen (and, per finding 1, possibly its notes
   pinned nowhere, since the short layout puts details
   after the list). The comment promises "make sure its
   card is shown and in view"; the short layout is
   exactly where that matters most. `device_screen_test`
   has a small-window test but it only checks stacked
   controls/search, not dropdown scroll.

5. **A catalog reload failure replaces a working list,
   and retry is unguarded.** `build` checks
   `catalogError` before `catalog` (`:101-118`), so a
   failed reload (language change, retry after a
   transient engine error) discards the on-screen list
   and selection context for a bare error page even
   though a usable catalog is still in `AppState`. The
   retry button is `onPressed: s.loadCatalog` with no
   in-flight disable; `loadCatalog` has no generation
   guard, so a double-tap (or retry racing a language
   reload) runs two catalog fetches whose completion
   order decides the final catalog/error state. The
   loading arm is a bare spinner with no title, cancel
   or timeout: if the engine hangs, the step is a
   spinner forever with Next acting on no selection.

6. **Blocks are displayed but never gate anything on
   this screen.** A device with `blocks` (fake catalog:
   "Firmware 1.0.0.5 cannot be unlocked yet") is
   selectable by card, dropdown and Enter exactly like
   any other, its block renders as one red `Notice`
   among the notes (`:392-397`), and Next proceeds;
   nothing in `deviceNext` consults `blocks` either.
   If blocks are meant to be hard stops, the stop is
   entirely downstream and undiscoverable from here; if
   they are warnings, they are styled identically to a
   hard error while notes are plain bullets, so the
   distinction the user needs — "can I proceed with
   this device at all" — is the one thing the
   presentation does not state. Combined with finding
   1, a blocked device hidden by the filter still shows
   its block, unattributed, over other devices.

7. **Badge/filter semantics disagree for Linux and
   unknown routes.** The works-here filter uses
   `worksOn` (Linux boot-card devices count as working
   on every non-Android host), while the card badge
   uses `installableOn` and renders an error-red
   "Needs Linux to write its card" whenever the install
   route is `none` (`:423-446`) — so the filter labelled
   "Only devices this computer can install" can keep a
   card whose badge says this computer cannot finish
   the job, with no hint that prepare/preseed still work
   here (the distinction `deviceNext` is built on).
   Separately, any unrecognized install string (typo,
   future route) is `installableOn == true` (only
   `none` is false) and badges as "Untested on {host}",
   so a catalog typo silently becomes an installable
   device rather than a refused one; the screen's
   switch has no arm that distinguishes "untested" from
   "unknown". Status is the same shape: only
   `testing`/`candidate` render, everything else is
   blank (`:447-451`), and with 31 of 32 catalog devices
   `candidate` ("not yet supported") the status line
   currently says the same thing on nearly every card
   while the badge carries the real per-host answer.

8. **Enter-to-pick and pick side effects fire even when
   the pick is a no-op.** `selectDevice` returns early
   when busy or when the id is already selected, but
   `_pickFromList` bumps the dropdown generation
   unconditionally (`:73-76`) — re-tapping the selected
   card (or Enter on its unique search hit) recreates
   the dropdown, discarding any half-typed dropdown
   filter and focus, for no state change.
   `_pickFromDropdown` likewise clears the search and
   scrolls before knowing whether the selection took.
   Enter itself is silent in every non-unique case
   (`:213-221`): multiple hits, zero hits and
   punctuation-only queries (which match everything,
   since `deviceMatches` treats an empty normalized
   query as match-all) all do nothing with no feedback,
   so the keyboard path's success condition — exactly
   one hit in the works-here-filtered set, which the
   user may not realize is filtering — is undiscoverable
   from the screen.

## Medium-low

9. **Layout edges assume a desktop-sized window.**
   `width = box.maxWidth - pad.horizontal` (`:128-129`)
   goes negative under 64 px and `cardWidth` follows
   (`:283-286`), handing `SizedBox` a negative width;
   the tall layout's `Column` puts header + controls +
   switch above an `Expanded` list (`:165-190`), so at
   large text scales just above the 560 px threshold
   the fixed header can overflow instead of scrolling
   (the short-window escape is height-only, not
   text-scale-aware). Cards are fixed-width in a `Wrap`
   with no height constraint, so a long device name or
   badge in a narrow column makes one card much taller
   than its row neighbours. No window minimum size was
   found in the shell to rule these out.

10. **Rebuild cost and retained keys.** Every keystroke
    `setState`s the whole screen (`:56`), recomputing
    `shown` by normalizing every visible device's
    name/maker/SoC (`deviceMatches` allocates field
    strings and a split `RegExp` per call), re-sorting
    and regrouping (`groupByMaker`), and rebuilding all
    cards (the grid is not lazy in either layout). At
    32 devices this is fine; it is the dropdown entries
    that were cached (`:37-41`) while the equally
    catalog-sized grid work was not, so the optimization
    is on the smaller half. `_cardKeys` is never pruned
    (`:31,314`): keys for devices removed by a catalog
    reload are retained for the screen's life, and a
    reappearing id reuses its old `GlobalKey` — harmless
    today, but it is also what makes finding 4's
    `currentContext` check load-bearing rather than
    incidental.

11. **Accessibility of selection and headings.** The
    selected state is colour + a check icon with no
    semantics (`:455-494`); the card `InkWell` announces
    as a button with the device name but not "selected",
    maker headings are plain `Text` with no header
    semantics (`:200-207`), and the status text is
    present-but-empty for most statuses, adding a blank
    line to the card's semantics. The dropdown and
    search fields are labelled, so the gap is specifically
    the grid — the surface a screen-reader user is most
    likely to browse linearly.

## Gaps

Static review only (see Evidence): no widget test run,
no device/engine run, `material_ui`'s `DropdownMenu`
assumed to match the Flutter SDK source read here,
catalog-growth shapes (duplicate names, unknown install
routes, removed devices) assessed from the validation
code and current catalog contents, not presented to a
running app. `device_screen_test.dart` (347 lines) is
still in the queue and was read only for its test list;
its coverage of these shapes is that review's surface.
