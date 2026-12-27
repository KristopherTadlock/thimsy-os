# Adversarial review: `nano/NanoMenuSyncthing.cpp`

Reviewed at queue base `373eaef6` (1,057 lines). Byte-identical at
current linux-next `5567085d`, and PR #164 (`af0ddc04`) doesn't touch
it, so the findings stand at tip and survive #164. Review only — no
fixes.

Deduped against prior reports: the pending-chooser bare index into a
refreshing snapshot (NanoMenu.h review M7 — cited, not re-raised; the
share-toggle and selection instances below are distinct mechanisms),
the same-uid unauthenticated property/session surface (main review —
the enabled/restart props here are another instance, cited not
re-raised), and the OSK cancel/masking findings (NanoOsk review).
Evidence: static review of the TU, `NanoSyncthing.{h,cpp}` (client
timeouts and PUT/PATCH shapes), the `SyncthingPaths` seam and both
platform path rule sets, `NanoMenu.h` state, the `stTick` call sites
and `~NanoMenu`. No build or device run; no compiled test links this
TU (only `syncthing_paths_test` and the session's `syncthing_test`
exist, neither touches the screens).

**Verdict:** the shape around the file is right — screens as ordinary
`Ps3Level` submenus every theme renders, a typed REST client in
`NanoSyncthing.cpp`, daemon placement behind the `SyncthingPaths`
seam, snapshot publication under a mutex with sequence-gated rebuilds.
Inside, it is five subsystems on the god-object (worker lifecycle,
folder editor, device editor, pending/options, web-GUI/ignores/log)
with drafts, dialog indices and share mode as bare `NanoMenu`
members. Its recurring weakness is identity and lifecycle being
half-modelled: rows and dialogs name things by position in a snapshot
that is replaced every two seconds, drafts are silently overwritten
by that snapshot, and the worker thread that feeds it is neither
stopped by the destructor nor bounded when it is joined. The file is
`[core]` in form but Android-shaped in content — `cutils/properties`,
`utils/Log`, `SystemClock`, `ro.product.model`, `/proc/net/fib_trie`
and magic dialog keys 50–59 / folder-pick target 6 / icon ids are
used directly, with Linux impersonating them through compat.

## High

1. **The refresh worker is never stopped by `~NanoMenu`, and stopping
   it joins unboundedly on the render thread.** `stWorkerStart`
   (`:107-149`) spawns a joinable `std::thread` capturing `this`;
   the only stop is `stTick` noticing the top stack level is no
   longer a Syncthing screen (`:159-164`). `~NanoMenu`
   (`NanoMenu.cpp:341-441`) detaches or joins a dozen sibling workers
   precisely because a still-joinable member thread is
   `std::terminate` — its own comment recounts that crash — but
   never touches `mStWorker`. Destroying the menu with a Syncthing
   screen open (app hand-off, overlay teardown) therefore aborts,
   and until member destruction the worker keeps writing
   `mStSnap`/`mStMutex` through the captured `this`. The graceful
   path is not bounded either: `stWorkerStop` (`:151-155`) joins
   from the render thread, and the worker may be inside
   `fetchSnapshot`, which issues 7 + folders + devices sequential
   REST calls each with a 4 s per-read timeout
   (`NanoSyncthing.cpp:244-348`; `readAll` has no total deadline, so
   a trickling daemon stretches it further). A daemon that accepts
   and stalls turns "leave the Syncthing screen" — or merely opening
   the folder-path browser, whose `GS_FOLDERBROWSE` level makes
   `stScreenOpen` false (`:99-104`) — into a render-thread stall of
   tens of seconds to minutes, past the ~8 s watchdog the destructor
   comment describes. The same unboundedness applies inline:
   mutations run on the input/render thread (`:20-21` claims "tens
   of milliseconds"), but every client call carries the 4 s timeout,
   `putFolder`/`putDevice` may first GET defaults, a 403 retries the
   whole request, and `setOptions` is two PATCHes — a wedged daemon
   freezes the UI for 8–16 s per tap. Worst is the log screen:
   `buildStLog` (`:721-733`) does a synchronous `fetchLog` inside a
   builder, and builders re-run on every snapshot sequence bump, so
   with Logs open the render thread makes a blocking REST call every
   ~2 s. `NanoSyncthing.h:14-15` states the opposite contract
   ("calls these from a worker thread so the render thread never
   waits on a socket").

2. **A pending folder's remote-supplied label becomes a path
   component unsanitised.** `stAddFolder` (`:396-405`) builds the
   default path as `defaultFolderRoot() + "/" + presetLabel`, and
   the pending-accept path (`:794-796`) passes the offering device's
   label straight in. A label of `../../<rom folder>` (or with
   embedded slashes generally) escapes the Syncthing root into any
   sibling tree; neither platform's `isSupportedFolderPath` resolves
   `..` — both are prefix tests (`SyncthingPathsRules.h`,
   firmware `SyncthingPaths.cpp`) — so Save (`:888-903`) accepts it,
   `prepareFolderDir` creates the missing tail, and the daemon then
   syncs that existing folder with the offering device, which can
   write and delete inside it. The editor does show the path row,
   but `stFitValue` truncates it to 26 chars and the row description
   is fixed text, so the traversal is not visible where the user
   confirms. The same upsert shape has no duplicate guard: Save
   PUTs by id, so a new folder whose typed/preset id already exists
   silently overwrites that folder's path/type/sharing, and
   accepting a pending device that is already added PUTs a fresh
   draft over it, resetting introducer/auto-accept/addresses to
   defaults (`:937-944`; the typed-ID path checks duplicates at
   `:531-532`, the pending path does not).

3. **Turning the Web Interface off does not rebind the listener.**
   The On path sets `sys.gammaos.syncthing.restart` after the GUI
   PATCH because "the GUI listener rebinds only on restart"
   (`:823-825`); the Off path (`:811-815`) PATCHes the address back
   to loopback and never asks for the restart. The row state is read
   from the config address in the snapshot (`:344`), so the UI
   reports Off while the daemon keeps serving the GUI on
   `0.0.0.0:8384` until its next restart for any other reason. The
   On path itself binds all interfaces with whatever `useTLS` the
   config already had (false on a fresh config — nothing here turns
   it on or warns), a password floor of 4 characters (`:820`), and
   a default username, so the common case is plain-HTTP basic auth
   with a weak password on the LAN; the row description says only
   "sign-in required" (`:345-346`). `property_set` for the restart
   is unchecked, so even the On path can silently not rebind.

## Medium-high

4. **Drafts are overwritten by every snapshot, and commits are
   whole-object writes from stale state.** `buildStFolder` /
   `buildStDevice` (`:411`, `:541`) replace the draft with the
   snapshot's copy on every rebuild (~2 s) for existing objects.
   Three consequences. (a) A commit's local mutation is reverted in
   the UI by the immediately following `stRefreshStackLevels`
   against the pre-commit snapshot (toggles appear not to take
   until the next fetch; a failed commit's dialog is followed by
   the row silently reverting). (b) If another client (web GUI,
   phone) edits the folder/device/options between snapshot and tap,
   the commit PUTs/PATCHes the whole stale object — `putFolder`
   overlays menu fields onto the stale `raw`, `setOptions` sends
   every option field — clobbering the concurrent edit; the
   two-second refresh narrows but does not close the window, and
   the options screen's draft is the snapshot itself. (c) If the
   folder/device is removed by another client while its editor is
   open, the draft is simply never overwritten again and every row
   stays live: the next edit PUTs the object back into existence.
   Related identity hole at open: `stOpenFolder`/`stOpenDevice`
   (`:390-394`, `:509-512`) leave the previous draft (and
   `mStFolderIsNew`/`mStDeviceIsNew`) in place when the id is not
   found, so a stale row opens the previous folder's editor and
   edits/removes that instead.

5. **Selection and share toggles are positional in a list that is
   rebuilt under the user.** `stRefreshStackLevels` (`:174-194`)
   preserves `lvl.sel` as an index while conditional rows come and
   go (folder State/Out-of-Sync/Failed-Items rows `:447-453`,
   device Connection rows `:560-570`, root rows appearing when the
   API comes up `:327-350`): the highlight silently moves to a
   different action — Rescan becomes Override/Revert/Remove — and
   the next A press acts on it. Share rows carry only the index
   (`it.b`, `:599-619`) resolved against the current snapshot in
   `stShareToggle` (`:621-643`), so a device/folder list change
   between render and press shares the folder with the wrong
   device (or unshares the right one). Folder/device list rows
   already carry the id in `payloadStr`; share rows and selection
   restoration do not use identity at all. (Pending chooser: prior
   M7, cited not re-raised.)

6. **The first-run rename fights the user forever.** The worker
   renames the device whenever its name equals the factory name
   (`:131-139`) — "once" per the comment, but there is no once
   marker, only name equality. A user who deliberately names the
   device `localhost` (firmware) or the image hostname (Linux) in
   the web GUI has it renamed back to `ro.product.model` within
   two seconds of opening any Syncthing screen, every time. Each
   attempt is a full `setOptions` (all option fields from the
   snapshot plus the name PATCH), so it also replays finding 4(b)
   against concurrent option edits, and a failing rename retries
   every fetch with no backoff or log.

7. **Unknown enum values are misrepresented and destructively
   preselected.** Choosers default `cur` to a concrete choice when
   the current value is not in the menu's list: folder type
   `receiveencrypted` (which `folderTypeLabel` knows) preselects
   Send & Receive (`:918-921`), versioning `external` displays as
   "None" (`:431-435`) and preselects None (`:924-927`), a custom
   rescan interval displays "Custom" but preselects 1 hour
   (`:939-942`), unknown compression preselects Metadata Only
   (`:959-962`). Opening the chooser and confirming the highlighted
   row — the natural gesture — silently converts the folder/device
   to the preselected value. Values the daemon or a newer web GUI
   can set are exactly the ones this menu cannot represent, and
   nothing marks them as such.

## Medium

- **Every snapshot rebuilds everything, changed or not.** The
  worker publishes a new `seq` every fetch including identical and
  error snapshots (`:141-143`), `stTick` deep-copies the snapshot
  (including every folder/device `raw` JSON) under the mutex and
  rebuilds every open level (`:165-171`); fetch duration is not
  subtracted from the 2 s cadence (`lastMs` is stamped at fetch
  start, `:118-120`), so a slow daemon means back-to-back fetches
  and rebuilds. With Syncthing off the root still rebuilds every
  2 s. The log screen's per-rebuild REST call is finding 1.
- **Failure states hide the tools to fix them.** When enabled but
  the API does not answer, the root shows only the toggle and a
  "Starting..." status (`:305-325`, `:327`): no Logs, no Restart,
  no Web Interface row to turn a LAN GUI off. When not installed
  the toggle itself disappears (`:300-303`), so an enabled-but-
  pack-removed install cannot be switched off from here.
  `property_set` results for enable/restart are unchecked
  (`:862`, `:825`); a failed enable write leaves the row to be
  corrected only by the next rebuild.
- **Ignore-pattern edits are optimistic with no identity.**
  `mStIgnores` is a bare working copy not tied to a folder id;
  add/edit/remove mutate it before `stSaveIgnores` (`:739-743`,
  `:835-845`, `:1033-1037`), and on save failure the dialog shows
  but the list keeps displaying the unsaved state as fact until the
  screen is reopened. Editing a pattern to empty deletes it,
  undocumented. Patterns are unbounded and unvalidated (daemon
  rejects the whole set on one bad line, with the raw error).
- **Numeric and list text entry is unvalidated.** Options numbers
  go through `atoi` (`:1021`; overflow is UB, no upper bound on
  bandwidth/concurrency — a huge concurrency is a daemon memory
  setting), versioning param is digits-only with empty meaning
  "omit" and 0 passed through (`:933-937`), address/listen lists
  split on space/comma with no syntax check (`:954`, `:1000`), so
  a typo is a daemon-side rejection of the whole PATCH with a raw
  error string. Folder ID entry strips disallowed characters
  silently and accepts `.`/`..` (`:908-913`), which then goes into
  the PUT URL path unescaped by the client.
- **Presentation can assert things the data does not.**
  `stDeviceStateText` (`:267-278`) shows "Up to Date" from a
  completion value that defaults to 100 when the completion call
  fails (`NanoSyncthing.cpp:319-321`); listener failure counting
  substring-matches `": ok"` anywhere in the line (`:320-321`);
  only the first discovery error is shown (`:322`); the Web
  Interface row hardcodes port 8384 and a `fib_trie` first-match
  IPv4 (`:345`, `:354-368`) that can be a VPN/virtual interface,
  and classifies LAN exposure by address prefix (`:344`).
- **`stFmt` substitutes into its own arguments** (`:52-57`): the
  `{2}` replacement runs after `{1}` is inserted, so a device
  name, folder label or version string containing `{2}` has it
  replaced by the second argument (usually empty). `stRow`
  (`:215-225`) runs `trDyn` over labels, values and descriptions
  alike, so remote-supplied names/paths/errors that happen to
  equal a translation key are translated as if they were UI text.
- **No compiled test links this TU**, and the seams that would make
  it testable (snapshot in, rows out; dialog result in, client
  calls out) do not exist: builders read `mStShown` and drafts
  directly, dispatch constructs a real `nanost::Client` inline.
  The path rules and session module are tested; every behaviour
  above is not.

## Checked / cleared

Snapshot publication is mutex-guarded and the render thread copies
before rebuilding; worker start/stop flags are atomic and refresh
requests during a fetch are not lost (`mStRefreshNow` is re-checked
in the sleep loop). Folder/device list rows carry ids in
`payloadStr`. Chooser/confirm results bounds-check `sel` and the
pending/ignore indices before use. New-folder Save canonicalises,
checks supported/removable path rules, forces `ignorePerms` and a
bounded rescan on removable media, and prepares the directory
before PUT (`:888-903`). Device-ID entry normalises and rejects
duplicates and the device's own id (`:528-534`). Remove confirms
default to Cancel (`:711`). The enabled toggle clears the shown
snapshot so stale rows do not linger (`:865`). Log tail is capped
at 60 lines and newest-last selection is set on build.

## Refactors, leverage order

1. Own the worker: stop/join (bounded, watchdog-exempt) in
   `~NanoMenu`, join off the render thread or with a fetch
   deadline, and give `fetchSnapshot` a total budget; move log
   fetch and mutations onto the worker (or an async job) so the
   client header's contract holds.
2. Identity everywhere: capture ids in share rows, selection
   restoration, chooser/confirm subjects; resolve by id at answer
   time and refuse if gone (the pending fix from M7, applied
   uniformly).
3. Make drafts explicit: stop overwriting them from snapshots;
   merge daemon state for display, detect removed-under-editor,
   and send field-level PATCHes (or re-read-then-PUT) so concurrent
   web-GUI edits are not clobbered; optimistic shown-state update
   on commit.
4. Sanitise preset labels to a single path component (and reject
   `..` in the path rules), duplicate-id checks on both Save
   paths, restart on Web-GUI off as well as on, TLS-or-warning and
   a real password floor for LAN exposure.
5. Represent unknown enum values as themselves in rows/choosers
   (no preselected conversion), once-marker for the factory
   rename, and a row-model seam so builders/dispatch get unit
   tests with a fake client.

## Gaps

Static review only: no build, device, daemon or web-GUI run;
watchdog interaction and join stalls are by timeout arithmetic
against the client code, not measured; Syncthing daemon semantics
(listener rebind, PUT upsert, versioning params) taken from the
code's own comments and the session module docs; dedupe by prior
report text.
