# Adversarial review: `nano/NanoMenuPS3Folder.cpp` (linux-next queue)

Reviewed at queue base `373eaef6` (1,320 lines). Byte-identical at current
linux-next `975da983` (verified via relay `ls-remote` + diff; no commits in
`373eaef6..975da983` touch the file), so every finding stands at tip.
PR #164 (`remove/drastic-runner`, `af0ddc04`) touches it +5/−45: deletes the
DraStic data/cheats folder pickers (`drasticDataFolderSelect`,
`drasticCheatsFolderSelect`, `drasticFolderSelect`, picker targets 5/8).
Findings inside that code are moot if #164 merges; the rest carry over
verbatim. Review only — no fixes, no merges.

## Architecture verdict

Despite the name, five subsystems glued onto the `NanoMenu` god-object, all
state in `NanoMenu.h` members: (1) custom-system add/remove + confirm
dialogs + Y-prompt rendering (`:81–287`), (2) scan-folders screen +
default-folder enable/disable (`:289–466`), (3) the generic raw-path folder
browser + listing worker, reused by ~14 pickers via magic-int
`mFolderPickTarget` (`:469–786`), (4) DraStic/ES-DE folder settings via
Android properties (`:788–863,1297–1318`), (5) the generic file-copy/move
job front-end (detached thread, RetroArch stop/ESC dance) plus RetroArch
config watch/heal/rewrite/finish (`:865–1295`).

The pure logic underneath is well extracted (`nanora`, `nanofilejob`,
`nanosys`, `platform/seams/Apps|EmulatorPaths`); what remains here is
precisely the untyped state machines — dialog theme keys 23/45/60/61,
file-job kinds 1/3/4/5, folder targets 0–13 — with parameters passed
through member globals (`mGsEditIdx`, `mGsAddFolderPath`,
`mPendingEsdeMediaDir`, `mFileJobFrom/To/StopPkgs`) rather than values.
Classified `[core]` (`nano/build/sources.txt:55`), compiled on every
platform with no `#ifdef`s, but Android layout is assumed throughout
(`/storage/emulated/0`, `/mnt/media_rw`, `/data/system/nano_user_icons`,
`com.retroarch.aarch64`, `persist.gammaos.*`, `restorecon`); Linux works
because the rootfs recreates that layout and properties are compat-shimmed
— safety by configuration, not construction (same verdict as the Xmb
review; not re-filed). Recurring defect classes: identity by bare index,
one-way latches set before success, and a correct mechanism (async
listing, canonicalisation, identity pinning) applied to exactly one of the
paths that needs it.

## Findings (new / materially extended; deduped items cited below)

### Medium-high

1. **Scan Folders screen stats/realpaths user folders synchronously on the
   render thread — the exact dead-share hang the folder-browser worker
   exists to avoid.** `buildScanFoldersScreen` (`:325–356`) calls
   `realpath()` on every scan source and active path and
   `stat()`+`realpath()` on every `buildScanCandidates` result; candidates
   include user scan sources (`NanoMenuXmb.cpp:2250`), which may be
   `/mnt/shares/<name>/…`. The same file refuses to stat share mount points
   because "any stat of a mount point whose server has gone away can block
   until FUSE times out" (`:462–468`) and moved browser listing off-thread
   because inline stat "is what let the watchdog abort nano" (`:620–628`)
   — then this screen, opened from the editor and rebuilt after every
   folder change (`:416–466,763–786`), does it inline. Trigger: scan
   folder on a NAS, server dies, open Scan Folders → render thread blocks,
   watchdog kills nano, Back doesn't work. Smaller instances:
   `esdeMediaFolderSelect` stats + `opendir`s inline (`:818–836`),
   `drasticFolderSelect` stats/accesses/mkdirs inline (`:1305–1311`,
   moot under #164). Also quadratic here: `activePaths × roms` counting
   (`:343–351`) and candidate×shown dedupe. Fix: reuse the
   `fbRequestListing`-style worker, or skip stat for `/mnt/shares` paths
   and show them unverified, as `mountedShareNames` does.

2. **Folder picker follows symlinks out of storage, unlabelled, into every
   picker target.** Roots list adds every `/storage/*` and
   `/mnt/media_rw/*` entry with no `stat`/type check (`:570–589`); the
   listing worker `stat()`s children (follows links) and presents a
   symlink-to-directory as an ordinary folder row (`:662–676`). Title and
   payload stay lexical — the target is never shown or canonicalised, and
   no select handler re-checks containment (dispatch
   `NanoMenuPS3Menu.cpp:7054–7076`). Trigger: symlink-capable card/share
   (ext4/f2fs card, NAS) containing e.g. `Games -> /data/system` or
   `-> /storage/emulated/0/Android/data/<app>`; the user browses/selects
   it innocuously. Consequence by target: scan source (root scanner parses
   a private tree; matches become launchable/deletable "games"), Syncthing
   folder (contents synced off-device), boxart/extract destination (root
   writes outside storage), ES-DE media copy destination, music/photo/
   video roots; icon-pick likewise copies a symlinked `.png` in
   (`:632–638`). Related breadth gap: a storage root itself is selectable
   and `gsFolderSelect` (`:742–761`) defaults to "Include Subfolders" —
   the internal-storage root as a scan source walks `Android/data`, DCIM,
   etc., with no too-broad guard on this path. Distinct from the filed XMB
   bulk-add symlinked source and Video scan traversal (scan-side; this is
   the picker presenting the link as a plain folder to all targets). Fix:
   `lstat` in the worker, mark/refuse links (or show the resolved target
   and confirm), canonicalise + containment-check at select.

### Medium

3. **Stale `mGsAddMode`: backing out of Add System makes the next emulator
   edit create a new system instead.** `gsAddSystem` sets
   `mGsAddMode=true` (`:84`); it is cleared only in `gsAddBlankSystem`
   (`:150`) and `applyEmulatorChoice` (`NanoMenuPS3EmuCatalog.cpp:654`).
   Backing out of the picker clears nothing, and `gsOpenEmulatorPicker`
   (the edit path) doesn't reset it. Trigger: Game Systems → Add System →
   Back → open an existing system → Emulator → pick one:
   `applyEmulatorChoice` sees `adding=true` and creates a brand-new system
   (the edited system untouched); "Custom…" creates a blank system instead
   of opening the manual core/package OSK (`NanoMenuPS3Menu.cpp:7020`).
   The picker also mislabels the row "Custom System…" and suppresses the
   current-emulator marker. Fix: clear in `gsOpenEmulatorPicker`, or carry
   add/edit in the `Ps3Level` instead of a global bool.

4. **Destructive confirms capture bare indices; card adoption can replace
   the list under an open dialog.** Remove-system confirm stores only
   `mGsEditIdx` and its body is empty — the system is never named, unlike
   remove-folder, which shows the path (`:205–217`). Remove-scan-source
   stores `(mGsEditIdx, mGsRemoveSrcIdx)`; add-folder stores the path but
   the system by index (`:220–235,742–779`). Commit re-reads whatever now
   sits at those indices (`NanoMenuPS3Menu.cpp:13428–13476`). The
   external-reload path is dialog-gated (`NanoMenu.cpp:6148–6179`), but
   ES-DE store ticking is not: `scraperDrainResults()` runs every frame →
   `esdeStoreTick` → `esdeStoreAdoptSystems()` replaces/reorders
   `mXmbSystems` with no dialog check. Trigger: card swap, or
   `nano/systems.json` edited over MTP/PC, while a confirm is open.
   Consequence: confirming deletes a different system (plus its cache/icon
   via `gsRemoveSystem:162–171`), removes a different scan source than the
   path shown, or adds the folder to the wrong system. Fix: pin id/path
   identity at open, verify at commit, name the system in the dialog.

5. **Folder listing is unbounded, the queue never sheds stale work, and
   teardown joins it.** The worker collects every entry of a directory
   (no count cap), `stat` per entry, sorts; `buildFolderBrowser` copies
   all into `Ps3Item`s (`:624–701`) — a card/share folder with millions of
   entries is unbounded allocation + CPU in the privileged UI, twice over
   (entries + items). Queue dedupe is per-path only: navigating through
   several share folders queues all of them, the single worker blocks in
   `stat`/`opendir` with no timeout, and on recovery drains every stale
   listing, each overwriting the single-entry cache (`:712–716`) — so one
   dead share at the head means no listing completes again, including
   purely local folders, for the life of the process; back/forward
   navigation re-lists constantly. `fbStopWorker` (`:733–740`) then
   `join()`s that worker in `~NanoMenu`, so the same dead share hangs
   teardown/hand-off indefinitely — exactly the case the worker was built
   for. The cache is also stale by construction: `mFbCacheValid` is never
   cleared on the folder-browser path (only File Explorer ops clear it),
   so despite the comment at `:712–714`, leaving and returning does not
   retry a failed/empty listing, and a folder whose contents were replaced
   (incl. by a symlink) keeps showing the old listing until a different
   folder is listed. Fix: latest-wins queue (drop superseded paths),
   entry cap, generation-tagged cache, bounded/detached join like the
   `NanoWorkerExit` workers.

6. **Destructive/mutating side effects run before persistence is known to
   have succeeded.** `gsRemoveSystem` unlinks cache + icon and erases in
   memory, then calls `saveSystemsConfig()` (`:157–203`), which can refuse
   (the `mEsdeSystemsAdopted` window after card adoption) or fail on
   write — return is `void`, callers proceed as success. Result: the system
   resurrects on reload without its icon/cache, after a banner said "try
   again". Same shape: add-blank/add-folder/remove-source mutate + rescan
   + rebuild UI, then a refused save silently drops the change at next
   reload (`:143–155,415–439,763–779`). Durability footnote:
   `writeSystemsConfig` fsyncs the temp file and renames but never fsyncs
   the directory, so a power cut can revert the rename despite the atomic
   pattern. Fix: save first / check the result and roll back or report
   honestly; fsync the directory.

7. **Compiled everywhere, tested essentially nowhere.** `[core]` in
   `sources.txt:55`, in `gammaos-nano` (`Android.bp:80`), `nano_core` →
   `thimsy-nano`/`nano-headless`, so CI compiles it (CMake + headless) —
   but there is no Soong/AOSP CI job, so the Android compile (flags, LTO,
   real `libcutils`/`liblog`) is never verified, and `sources.txt:27–29`
   itself warns "Compiling decides nothing." Direct coverage: not in
   `[test-unit]`, no `*Folder*`/`*PS3*` test file, symbol grep over
   `nano/test/`, `tests/`, `nano/platform/linux/tests/`, `.github/` is
   zero hits for every entry point except `fileCopyStart`/
   `retroarchConfigFile` as strings asserted about other files. The single
   textual touch, `test_nano_units.py:2201-2230`, counts occurrences of a
   progress-assignment string in the **patch's** added lines — it passes
   if the assignments are dead, misordered, or the tree diverges from the
   patch. None of the 24 headless scenarios drives the folder picker,
   scan-folders screen, add/remove system, ES-DE media folder, RetroArch
   folder, or a file copy; picker dispatch for targets 0–13 is never
   exercised. Helpers are tested (`NanoRaConfig_test`, the
   `nanofilejob::run` e2e) — the orchestration layer that decides paths,
   props and success banners is not, and lends itself their confidence.
   Semantics also differ by platform (property shims, FakeVolumes,
   `--wrap=system,popen,exec*` on host), so real `/storage/<UUID>` +
   `/mnt/media_rw` roots, SMB mounts, FAT behaviour, `restorecon`,
   `forceStop("com.retroarch.aarch64")` and Android permission failures
   are all unexercised.

### Medium-low

8. **"Default folder" rows that Y-remove cannot actually remove (facade).**
   The screen dedupes candidates only against `scanSources` (`:339–340`),
   but `buildScanCandidates` also returns `deviceSources` (OA-56
   device-own folders, `NanoMenuXmb.cpp:2255–2260`) and the
   `persist.gammaos.nano.xmb.<id>.path` override (prepended
   unconditionally, `:2334`). Both render as "Default" rows whose Y action
   stores the last path component in `disabledDefaultFolders`
   (`:363–367,443–451`) — which neither source consults. Trigger: card
   system showing this device's own folders → Scan Folders → Y on that
   folder → row reappears on rebuild, plus a spurious
   "ROMs/<alias> — Removed" row; games keep scanning. Fix: tag candidate
   provenance in `buildScanCandidates`, or exclude non-alias candidates
   from the removable list / label them by source.

9. **Same folder offered under two spellings; duplicate guard is
   exact-string.** Roots offer both `/storage/<vol>` and
   `/mnt/media_rw/<vol>` for the same volume (`:571–585`);
   `gsFolderSelect`'s duplicate check is `src.value == path` (`:744`), and
   `norm()` folds emulated/data/sdcard but not `media_rw`↔`storage`
   (`:325–331`), even though `sdCanon` (already included, used at `:874`)
   canonicalises exactly this. Trigger: add `SD: XXXX/ROMs/psx`, later add
   `Removable: XXXX/ROMs/psx` → two scan sources, folder scanned twice;
   default rows likewise duplicated with split counts. Extends the Xmb
   review's "duplicate mount spellings re-walked" to the UI that creates
   them. Fix: canonicalise at selection (`sdCanon`) and in `norm()`.

10. **RetroArch heal latches "healed" on give-up and never revalidates its
    snapshot.** `raHealNow` sets `sys.gammaos.retroarch.healed=1` (`:1189`)
    *before* the storage-not-up return (`:1190`) and the RA-still-running
    return (`:1193`); `retroarchHealStart(false)` then early-returns for
    the rest of the boot unless heal-pending is set (`:1224–1226`).
    Trigger: RA folder on card, card inserted / storage unlocked >120 s
    after Nano start, or RA still closing after 5 s — the normal game-exit
    case, since heal runs at home start after every game — configs never
    re-pointed this boot; a subsequent RA session that can't read its
    config saves internal defaults over the folder settings, the failure
    heal exists to prevent. `busy.exchange` (`:1250`) also silently drops
    a `force=true` heal if a boot heal is mid-flight on the old directory,
    and `dir` is read before up to ~125 s of waits and never re-read
    (contrast `retroarchConfigFile:1055–1068`) — a folder move completing
    during the wait can have both configs rewritten back to the old folder
    by the heal thread. Fix: set `healed` only after a completed pass;
    re-arm on mount (the config watcher already polls mounts); re-read the
    dir after the waits.

11. **Folder paths >91 chars silently don't persist — new sinks for the
    filed 91-char class.** `property_set` return ignored at all three
    folder sinks (`:850–858` ES-DE media, `:1277–1295` RetroArch finish,
    `:1297–1319` DraStic, the last moot under #164). A deep SD/share path
    (>91 bytes, easy under `/mnt/shares/<name>/…`) fails outright: banners
    still say "set", and ES-DE media is copied to the new folder before the
    switch that never persists — media appears to vanish on reboot, saves
    keep going to the default. Extends PS3Menu medium-high 3 and Photos #9;
    `NanoSdMove.cpp:3790` already checks the return for the same props.
    Fix: validate length at pick time, check the return, banner honestly.

### Low

12. **ES-DE media select creates directories pre-confirm and accepts
    read-only destinations** (`:798–858`). `nanoMkdirs(to)` runs before the
    copy confirm and before any writability check — cancelling still
    leaves created dirs (following symlinked prefixes as root), including
    inside the current media folder when `to` is under `from` (the copy is
    then refused by `fileCopyStart`, but the dirs remain and get scanned as
    media). Destination writability only gates the copy prompt (`:829`): a
    read-only share folder skips the prompt and is applied anyway, so
    existing media apparently disappears and scraper writes fail thereafter.
    `access()` checks here and in `drasticFolderSelect:1307` are also
    near-meaningless as root (0555 passes; the consuming app still can't
    write).

13. **`fileCopyStart` overlap check is per-pair only; already-there moves
    report failure** (`:865–907`). Canon/overlap validation (`sdCanon`
    resolves the deepest existing ancestor — sound) is only within each
    pair; cross-pair overlap (one pair's dst inside another's move src) is
    unchecked. Current callers construct disjoint pairs, so this is a
    latent trap for the next caller, not a live bug. A move whose pairs are
    all already-there drops them all, still starts a job, `committed`
    never fires, and `sdMoveFinish` reports "Nothing was changed" for what
    is actually the desired end state. Relatedly, the detached copy thread
    (`:904`) is the only long worker not registered with `NanoWorkerExit`
    and not joined/cancelled in `~NanoMenu`; it captures `this` and writes
    `mScrape*`/`mFileJob*` — safe only because process exit follows
    destruction.

14. **`nano_makeUniqueSystem` dedupes against visible systems only, not
    held ones.** `exists` checks `mXmbSystems` id/storedId (`:117–120`)
    but not `mXmbHeld` (contrast `otherIconRefs`, `:136–141`, which does).
    Trigger: device-own `ps2` held behind a card system with a different
    id; Add System → PS2 platform creates a second `ps2`; when the card
    leaves, both surface with the same id/romDir/cache. Narrow, but
    identity is the load-bearing invariant here.

## Already filed — cited, not re-raised

- Background ROM scan reading `mXmbSystems` while this TU's add/remove
  mutates it; unbounded card `systems.json` parse; card adoption persists
  unsanitized `scanSources`/`disabledDefaultFolders`/`order` (incl.
  `order=INT_MAX` → `maxOrd+1` overflow, another instance at `:122–123`);
  card `builtin=true` undeletable (trust in `s.builtin` at `:160,207`);
  duplicate mount-spelling rescans — Xmb review.
- `mFolderPickTarget` magic-int dispatch, dead target 11, undocumented 12,
  unreset targets — NanoMenu.h review. Dialog construction hand-reset with
  divergent field coverage (4 sites here; only ES-DE resets
  `Binding/AppInfo/RomInfo/Closing`) — PS3Menu review.
- Shared `mScrape*` flags formally racy (written under mutex, read unlocked
  at `:866`) — Scraper review. RA stop path's `overlay_esc`/`drop_input`
  properties dead on Linux (`:944–961`) — adversarial review, medium-high
  shutdown-ESC. File-job/File Explorer absence from e2e coverage, incl.
  hooks `restorecon/rawPath/committed` at `:965–970` — NanoFileJob e2e
  review.
- Move source confinement, symlink-following sync — SdMove H1–H3. ES-DE
  media/art sources trusted by spelling — SdMove H1 (overlaps
  `esdeMediaFolderSelect/Apply` trust). Boxart picker consumer-side issues
  (targets 7/12) — Scraper review.

## Checked and cleared

- Icon/cache unlink traversal is not card-reachable: adoption enforces
  `plainName(id/romDir)` and an icon allowlist (`builtin:` digits /
  `retroarch:` plain name), replacing anything else
  (`NanoMenuXmb.cpp:1437–1494`). Caveat: `gsRemoveSystem:168` accepts any
  `file:/data/system/nano_user_icons/…` suffix incl. `../` — only a trusted
  local writer of `/data/system/nano_systems.json` can plant that;
  defense-in-depth, not a finding. Held/device-only icon preservation via
  `otherIconRefs` + `iconFileUsed` is correct.
- Y-prompt truthfulness: `menuYAction` (`:241–260`) is gated by
  `ndsInModal()`, covering every higher-precedence BTN_WEST branch; glyph
  role 2 = Y/Square. Per-frame cost trivial.
- Bounds/identity guards at entry points (`mGsEditIdx`/indices revalidated;
  built-ins cannot be removed `:160,207`; remove resets `mGsEditIdx` and
  pops the editor). Confirm dialogs default to Cancel.
- `mountedShareNames` mountinfo parsing incl. octal unescape (decoded-`/`
  escape not reachable; 1024-byte line truncation can at worst drop/mangle
  a share name); roots listing stats nothing (readdir only, shares skipped
  by name).
- `slugify:57–68` charset-safe ids, dedupe incl. `storedId`; `restorecon`
  shell path properly `shellQuote`d (`:968`); translated format strings
  gated by `i18nFormatSafe`, so `folderFmt:50–54` is safe;
  `raProcessRunning` exact package-prefix match; `retroarchConfigFile`
  mutex + stale-publish re-check (`:1053–1068`) correct;
  `writeSystemsConfig` tmp+fsync+rename+`O_NOFOLLOW` (dir-fsync aside,
  finding 6).
- `fbTick` sel clamping, failed-listing caching (no re-request loop),
  pending dedupe; file-job reciprocal exclusion with the scraper,
  `fileJobTick` consume-once, cancelled/failed copy doesn't switch the
  ES-DE folder (`:1014–1021`).

## Refactors, in leverage order

1. One typed picker/job parameter value instead of member globals + magic
   ints (folder target, dialog theme key, file-job kind, `mGsEditIdx`
   identity) — pin identity (system id, source path) at dialog open and
   verify at commit; carry add/edit in the level.
2. Listing service with latest-wins queue, entry cap, generation-tagged
   cache and bounded teardown; route Scan Folders (and the select
   handlers' stat/opendir) through it instead of the render thread.
3. Containment at the picker boundary: `lstat`, show/refuse symlinks,
   canonicalise (`sdCanon`) at select, too-broad guard for storage roots.
4. Persistence honesty: check `saveSystemsConfig`/`property_set` results,
   fsync directories, validate prop-length at pick time; heal latches only
   on completed passes and re-arms on mount.
5. Extract the pure decisions (candidate provenance/dedupe, heal state
   machine, add-mode) behind host tests; one headless scenario driving the
   picker + scan-folders + a file copy.

## Gaps

Static review only: no device/host run, no code executed, no crafted
card/share/symlink PoC. Dedupe by prior report text (84 reports; only two
name this file). Android-side behaviour (property limits, FUSE timeouts,
watchdog) from source and prior reports, not measured.
