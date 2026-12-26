# Adversarial review: `nano/NanoMenuState.cpp`

Queue base `373eaef6` (712 lines). Byte-identical at current
`linux-next` tip `b7f38abd` (no delta). Review only; no fixes.

Dedupe: the `NanoMenu.cpp`/`NanoMenu.h` reviews covered the menu
object and its state fields; the `NanoControlCenter.cpp` review
already filed the `mAppsLoaded` latch on an `fstat` size rejection
(empty list until the generation prop moves); the
`NanoMenuMinima.cpp` review filed uncapped app-label length reaching
the text-width cache; the `NanoMenuShaders.cpp` review filed the
unguarded `kEffectNames[mCurrentEffect]` this file's footer reads
(`:211`); the PS3-menu review filed the Linux-dead
activities/information/uninstall rows. Below cites those and adds
what is specific to this file: `buildMenu`'s side effects, the
hand-rolled playlist JSON extractor, and the framework-cache loaders'
shared failure shape.

Evidence: full read of the file; callers in `NanoMenu.cpp`,
`NanoMenuInput.cpp`, `NanoMenuSettingsTree.cpp`,
`NanoMenuPS3Menu.cpp`; `NanoMenu.h` entry structs;
`platform/{firmware,linux,host}/Emulators.cpp` for the
`applications()` seam; writers of the return/generation props by
grep at base. The JSON extractor was extracted verbatim into a host
harness and run (results in finding 2). No device run; the framework
writers of the `/data/system/nano_*.txt` caches are not in this tree,
so their sanitisation is unverified.

Verdict: the loaders are individually careful — 64 MiB caps,
`MAX_RECENT`, installer-marker logic with the reasoning written
down, a nonce on the app-info reply, the overlay `launch_app` guard
with its boot race explained. But `buildMenu` is a state reset with
launch-handshake side effects that its non-launch callers also
trigger, the playlist parser does not implement JSON string escapes
(so real RetroArch entries display and launch wrong), and every
cache loader latches "loaded" before it knows whether it loaded
anything, with the generation recorded before the read — a boot race
empties a picker for the session.

## Medium

1. **`buildMenu()` consumes the return flags in the overlay process
   too, and on a locale change.** The comment at `:79-84` guards
   only the `launch_app` write with `!mOverlayMode`, because the
   resident overlay also calls `buildMenu()` at boot_completed. The
   return-flag handling below it (`:101-129`) is unguarded: whichever
   process runs `buildMenu()` first clears
   `sys.gammaos.nano.return_recent` / `return_apps` and takes the
   submenu state for itself. If the overlay wins that race after a
   game/app exit, the home nano then builds the main menu and the
   return-to-Recently-Played/Applications behaviour is silently
   lost — the same class of boot race the `launch_app` guard exists
   for, one screen later. The other caller makes it worse:
   `settingsCycleListValue` calls `buildMenu()` on a locale change
   (`NanoMenuSettingsTree.cpp:1269`), which resets selection and
   menu state to the main menu, re-points `launch_app` at
   RetroArch, and consumes any pending return flag, all as a side
   effect of changing language inside Settings. If both flags are
   somehow set, both are consumed and Applications silently wins
   (`:118-129` overwrites the Recent state). Fix direction: split
   "rebuild the item labels" from "consume return flags / reset
   launch state", and gate the latter on the home process, once.

2. **The playlist JSON extractor does not implement JSON strings.**
   `extractJsonString` (`:51-66`) returns the raw bytes between
   quotes: no unescaping. Verified by running the function verbatim
   on the host: label `Game \"Special\" Edition` comes back with
   the backslashes in it, path `/roms/a\\b.zip` keeps both
   backslashes, and `Pok\u00e9mon` stays literal `\u00e9`. The
   label case is cosmetic; the path/core_path case is not — the
   entry is launched as-is (`NanoMenuInput.cpp:425-437`), so a ROM
   whose filename contains a quote or backslash, or a playlist
   written with `\uXXXX` escapes, launches a path that does not
   exist. The quote scan also treats `\"` as escaped by looking at
   one preceding byte, so a value ending in an escaped backslash
   (`"...\\"`) never terminates at its real closing quote and
   swallows the rest of the object; the array/object matchers
   (`:260-287`) use the same one-byte test and desync the same way.
   An unterminated value returns the text plus the closing `}`
   (verified), and duplicate keys are first-wins because the search
   is a bare `find` for `"key"` with no check that the match is a
   key of this object rather than text inside an earlier value or a
   nested object. RetroArch writes this file, but it is also
   user-editable on shared storage, and `core_path` from it is fed
   to the launch handshake. A real JSON parser (or at minimum
   unescape + proper escape-state scanning) is the fix; the
   8-entry cap does not bound the scan, since invalid objects are
   skipped without counting toward `MAX_RECENT` and each of the
   five `extractJsonString` calls searches unboundedly from the
   object start (the bound is checked after `find` returns), so a
   64 MiB playlist of tiny keyless objects is quadratic on the
   input thread.

3. **Every cache loader latches "loaded" before loading, and the
   generation is recorded before the read.** `loadInstalledBrowsers`,
   `loadInstalledActivities` and `loadPackageActivities` set
   `m*Loaded = true` unconditionally at entry (`:533,587,639`), and
   their `ensure*` wrappers record the generation before calling
   them (`:573-580,625-632,675-682`). If the framework has not
   written the file yet, or it is momentarily empty/oversize during
   a rewrite, the loader produces an empty list, marks it loaded,
   and no retry happens until the framework bumps the generation
   again — which, for a file that simply was not there at first
   ask, may be never in that session. The browser picker then says
   "No browser is installed" (`NanoMenuPS3Menu.cpp:6674`) with
   browsers installed. `loadRecentPlaylist` and `loadInstalledApps`
   have the same shape in weaker form: `mRecentLoaded`/`mAppsLoaded`
   are set true as soon as `open` succeeds (`:240,370`), before the
   `fstat` size gate and the read, so an oversize or unreadable
   playlist/packages.list presents as "loaded, empty" rather than
   "not ready" (the apps half is the ControlCenter review's latch
   finding; the recent/browser/activity halves are this file's).
   Fix direction: loaded means a parse happened; record the
   generation only after a successful read, and treat
   missing/empty as retryable.

4. **One `read()` is trusted to fill the file, in all seven
   loaders.** Each loader `fstat`s, allocates `st_size`, issues a
   single `read`, and resizes to whatever came back (`:248-252`,
   `:378-382`, `:490-494`, `:540-544`, `:594-598`, `:646-650`,
   `:701-705`). A short read — file truncated or rewritten between
   `fstat` and `read`, which is exactly what a framework cache
   rewrite or a RetroArch playlist save does — silently parses a
   prefix: trailing apps/browsers/activities vanish, the last
   playlist object is dropped, and `readNanoAppInfo` can accept a
   body cut mid-write as long as the nonce line survived. Nothing
   loops, nothing compares bytes read to `st_size`, and the
   64 MiB cap is checked against the size at `fstat` time, so a
   file that grows after the check is still only prefix-read
   (safe, but silently stale). These run on the input/render
   thread, so the 64 MiB allocation plus parse is also a frame
   hitch with no entry-count cap behind it (browsers/activities
   accept as many rows as 64 MiB holds). A shared
   read-whole-file helper with a loop, a size recheck, and entry
   caps replaces seven copies of this pattern.

## Medium-low

5. **Pipe-delimited cache rows break on a `|` in the label, and the
   label is app-controlled.** Browsers/activities/package-activities
   parse `pkg|Label|component` by the first two pipes
   (`:552-562,604-614,656-666`), so a label containing `|` shifts
   the component to `rest|of|label|pkg/Activity` — a component that
   resolves to nothing, or worse, to a different activity if the
   label tail happens to form one. The label cache has the mirror
   problem: `pkg|label` per line with first-match wins
   (`:496-508`), so a label containing a newline followed by
   `other.pkg|Fake Name` writes a spoofed label line for another
   package, and whether it wins depends on file order. App labels
   come from the apps themselves; whether the framework writer
   sanitises `|`/newlines cannot be checked from this tree (the
   writer is not in it), and the reader does not defend itself.
   Parsing the component from the right (`rfind('|')`, since
   package and component cannot contain `|`) and rejecting
   control characters in labels closes the reader side regardless.

6. **`loadInstalledApps`' default mode trusts the last field and
   does not dedupe.** The installer marker is taken as whatever
   follows the last space (`:428-437`); a `packages.list` line
   from a format variant without that field (or with trailing
   fields added) makes the marker `true`/a gid list, which is
   neither `@system` nor `@product`, so preinstalled apps leak
   into the default grid past the prefix filters (which only cover
   four prefixes). Duplicate package lines — which show-all mode
   dedupes (`:336-346`) — produce duplicate tiles here, and the
   label cache then only labels the first. The extra-apps
   force-include has a related slip: any force-included package
   (including a vendor extra app, with DocumentsUI absent)
   triggers the `pm enable com.android.documentsui/...` shell-out
   (`:401-410`), and the static latch is set before the backgrounded
   command runs, so a failed enable is never retried in that
   process and Files stays unlaunchable with no log. The
   `system()` call itself is a shell in shared menu code for what
   is a platform operation.

7. **Architecture: the Android loaders live in shared code behind
   one seam that only covers the happy path.** `applications()`
   (W40-D10) lets Linux list its own apps, but everything after the
   early return — `packages.list`, `/data/system/nano_*.txt`,
   `pm enable`, `persist.gammaos.nano.apps.showall` — is Android
   framework detail compiled into the shared `NanoMenuState.cpp`
   (in both `nano/build/sources.txt` and `nano/Android.bp`). On
   Linux it is dead only as long as `applications()` returns a
   value; the host fake's default is `nullopt` ("the firmware's
   answer"), so host/headless runs exercise the Android paths
   against whatever `/data/system` happens to contain. Browsers
   are the deliberate exception (Linux writes `nano_browsers.txt`
   itself, CU-BROWSER); activities/package-activities have no
   Linux writer at all, which is the PS3 review's dead-rows
   finding from the reader side. The seam wants to be "the
   platform lists apps/browsers/activities" with the firmware
   parsers behind it, not "the platform may pre-empt one of four
   Android file formats".

## Low

- `rebuildDisplayItems` hard-codes the "Recently Played" title
  (`:135`) while the Applications title goes through `tr()`; the
  recent subtitle/footer are translated, so this one string stays
  English in every locale. Extension stripping (`:143-145`) also
  eats a label's last dotted segment even when the label came from
  RetroArch rather than a filename ("Dr. Mario" loses nothing,
  "Game v1.2" becomes "Game v1").
- Quadratic label/show-all joins: label cache application is
  O(apps × label lines) with a `substr` per line (`:496-508`),
  show-all dedupe is O(n²) (`:336-346`), and the extra-apps check
  is a linear scan per `packages.list` line (`:395-396`). Fine at
  hundreds of apps, a hitch at the 64 MiB cap the code allows.
- `browserLabelForPkg` returns "System default" both for "no
  choice stored" and for "stored browser uninstalled" (`:685-690`)
  — the comment acknowledges the conflation, but the settings row
  then misreports a stale choice as a deliberate default.
- `readNanoAppInfo` accepts an empty body and does not clear
  `bodyOut` on failure (`:695-710`); the sole caller checks the
  bool, so this is a trap for the next caller, not a live bug.
  `O_CLOEXEC` is used by the browser/activity/app-info opens but
  not by the playlist/packages.list/label opens.
- No test in the tree references `buildMenu`, `loadRecentPlaylist`,
  `loadInstalledApps`, `ensureBrowserList` or `readNanoAppInfo`
  (grep at base), so none of the above is pinned; the extractor
  and the pipe parsers are pure functions that host tests could
  cover without a device.

## Checked and cleared

- The overlay `launch_app` guard itself (`:86-88`) is correct and
  its boot-race reasoning is written down; finding 1 is the
  unguarded remainder, not this.
- Installer-marker logic (`@system`/`@product` excluded, `@null`
  and store installers shown) matches the `packages.list` format
  as documented in the comment, including the independent
  FLAG_SYSTEM/PRIVATE_FLAG_PRODUCT point; finding 6 is about
  format drift and duplicates, not the marker rule.
- Size caps are present on every file read (64 MiB), `MAX_RECENT`
  bounds displayed recents, show-all dedupes by package, and the
  app-info nonce comparison is exact-match on the first line, so a
  stale reply is rejected as intended.
- Linux `applications()` returning a list (possibly empty) means
  the Android app loader is not reached on Linux today; the
  browser file format is a deliberate shared contract (CU-BROWSER)
  with a Linux writer, not an accident.
- Selection indices are not a hazard here: input handling bounds
  `mRecentSelectedIndex`/`mAppSelectedIndex` against the entry
  counts before indexing (`NanoMenuInput.cpp:413,476`).

## Refactors, in leverage order

1. Split `buildMenu` into label rebuild vs launch/return-state
   consumption; gate the latter on the home process and run it
   once, not on locale change.
2. Replace the playlist extractor with a real JSON string/object
   parse (unescape, escape-state scanning, key identity), and
   bound total objects scanned, not just entries kept.
3. One read-whole-file helper (looped read, size recheck, entry
   caps) for all seven loaders; "loaded" only after a successful
   parse, generation recorded after the read.
4. Parse pipe rows from the right and reject control characters in
   labels; dedupe default-mode apps by package; move the
   DocumentsUI enable behind the platform seam with its result
   checked.
5. Widen the W40-D10 seam to browsers/activities so the firmware
   cache parsers live in `platform/firmware/`, and add host tests
   for the parsers.

## Gaps

- No device run and no build: findings are from code reading plus
  the host extractor harness; the overlay/home `buildMenu` race
  (finding 1) is by construction from the guard's own comment, not
  observed on hardware.
- The framework writers of `nano_browsers.txt`,
  `nano_activities.txt`, `nano_pkg_activities.txt`,
  `nano_app_labels.txt` and `nano_app_info.txt` are not in this
  tree, so label sanitisation, write atomicity and generation-bump
  ordering are unverified; findings 3–5 are stated for the reader
  as written.
- Whether RetroArch's playlist writer emits `\uXXXX` escapes or
  raw UTF-8 for non-ASCII names was not verified against a device
  playlist; the quote/backslash cases stand regardless.
