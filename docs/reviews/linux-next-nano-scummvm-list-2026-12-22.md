# Adversarial review: `nano/NanoScummvmList.cpp`

Date: 2026-12-27 · Review #493 · Review only, no fixes
Reviewed at queue base `373eaef6` (361 lines). Byte-identical at
linux-next tip `0d1b6b608` (re-verified 2026-12-27: empty diff for
the `.cpp`, its header and its unit test), so every finding stands
at tip. Queue pick: entries above it are patches, docs and data
(the later phase), so this was the next code/build entry.

Evidence: full read of the file and `NanoScummvmList.h`; consumers
`NanoMenuXmb.cpp` (`scummvmListed`, `buildScanCandidates`,
`romSeedCandidates`, `syncScummvmList`, `gameDeleteOffer`),
`NanoScraper.cpp` (`mirrorGameId`), the EmulatorPaths seam
(`nano/platform/seams/EmulatorPaths.h`, firmware/host/linux
implementations), `nano/build/sources.txt` (`[core]`, `[scrape]`,
`[test-unit]`), `nano/test/unit/NanoScummvmList_test.cpp` (19
tests), `docs/linux/DECISIONS.md` CU-EMU-DEFS-5 and
`docs/linux/FEATURE-GAPS.md` E-24. Verified with a probe compiled
in the VM against a hash-verified exact-base copy (blob
`e8ecb90a…`): empty/invalid gameid, malformed headers, own
sections, truncated-ini completeness, the 10,000-game cap,
Unicode-case file names, package traversal strings,
`mirrorGameId` scope, a blocked write during `syncDir`, partial
sync duplicates, and mirror deletion from a truncated ini. The
relay compile job for the same probe was held on memory and
cancelled; the VM run needs nothing from the laptop.

Deduped against PR #160: the `NanoMenuXmb.cpp` review already
filed `romSeedCandidates` bypassing the ScummVM seam (it calls
this file's `listsGames` instead of `scummvmListed`); the
linux/firmware EmulatorPaths reviews filed listing from a
definition that cannot run and `scummvmGone`'s error handling;
the `NanoEmuSync.cpp` review covers the merge side. Those are
cited where they interact, not re-raised. What follows is new.

## Verdict

A careful pure core with over-trusting deletion paths. The parse
is capped (200k lines, 10k games), targets are validated to the
charset ScummVM's command line takes, file names are FAT-safe,
UTF-8-aware at the cut, unique ignoring ASCII case, and stable
across variant additions; reads are `O_NOFOLLOW` + regular-file
checked and writes are tmp-file-plus-rename. But `syncDir`
deletes on the strength of three things it never verifies: that
its writes landed, that the ini it was handed was whole, and
that the parse was not truncated by its own caps. Around that,
the platform seam CU-EMU-DEFS-5 built stops halfway through
this file: identity, ini path and "gone" went behind
EmulatorPaths, while the mirror root, the package names and a
second copy of the listing predicate stayed hardcoded in shared
code.

## Medium

1. **`syncDir` ignores write failures, then deletes the old
   copy anyway and returns true.** `writeAtomic`'s result is
   discarded (`:338`), the stale sweep (`:352-353`) runs
   unconditionally, and the only false return is "dir cannot be
   made" (`:316`). Probe: sync a game as `Old Name.scummvm`,
   change its description, block the tmp file (a pre-planted
   symlink at the deterministic `.<name>.<pid>.tmp` path makes
   the `O_NOFOLLOW` open fail — a full or read-only filesystem
   does the same): `syncDir` returns true, `Old Name.scummvm`
   is unlinked as stale, `New Name.scummvm` does not exist.
   The game vanishes from the system until a later sync
   succeeds, and its Recently Played / scrape / ES-DE-media
   path identity with it. The caller (`syncScummvmList`)
   ignores the return value too, so nothing anywhere reports
   it. A rename whose write failed should keep the old file;
   at minimum the sweep should not run, and the failure should
   surface, when any write failed.

2. **`iniComplete` proves presence, not wholeness, and the
   caps truncate silently — both feed the delete path.**
   `iniComplete` (`:280-293`) returns true for any text
   containing a `[scummvm]` header, including
   `"[scummvm]\ngfx=1\n"` with every game section cut off, and
   `"[scummvm]"` with no final newline (probe). The caller's
   `settled` mtime check (≥3 s) covers a rewrite in progress,
   not a ScummVM crash mid-write whose partial file then ages,
   nor a hand-truncated ini: probe shows the resulting
   `syncDir(dir, parseGames(trunc), iniComplete(trunc))`
   deleting the existing mirror file. The same shape exists
   without truncation: `parseGames` stops at 10,000 games /
   200,000 lines (`:37-38`, `:182`, `:207`) with no truncation
   signal, `iniComplete` still returns true, and the sweep
   deletes mirror files for every game past the cap — a
   partial list treated as whole, which is exactly what
   `removeStale=false` exists to prevent. Either completeness
   needs a stronger witness (final newline, no partial last
   line, section count stable across two reads) or
   `parseGames` needs to report "truncated" so the caller can
   withhold removal.

3. **`gameid` is the one identifier never validated, and an
   empty one hides a game that has a path.** Targets pass
   `validId` (`:56-62`, `:208`); the `gameid` value is taken
   verbatim (`:209-214`). Probe: `gameid=../../etc/passwd` and
   `gameid=-rf x` both become `Game.gameid`, are written to
   the mirror file's second line by `fileText` (`:295-297`),
   and are then rejected by `mirrorGameId`'s own `validId`
   check (`:307`) — so scraping silently falls back to the
   file name instead of the game ID, with no signal. Worse,
   `[sky]\ngameid=\npath=/games/sky` yields zero games: the
   key exists, so the old-entry fallback ("a path and no
   gameid", header `:52-55`) never fires, and the empty value
   then drops the section. An empty `gameid=` is "no gameid"
   in every reading that matters, and a non-empty one should
   have to pass the same charset as a target (ScummVM game
   IDs do) before it is stored, written and trusted.

4. **The EmulatorPaths seam stops halfway through this file.**
   CU-EMU-DEFS-5 moved identity, ini path and "gone" behind
   the seam so Linux answers from the definition, and
   `NanoMenuXmb.cpp` grew `scummvmListed` on the seam side —
   but this shared file still hardcodes the Android answers:
   `isScummvmPkg` (`:155-157`), `iniPath` (`:163-165`,
   `/data/data/<pkg>/…`), `listsGames` (`:159-161`, a second
   copy of the listing predicate, still called by
   `romSeedCandidates` — filed in the XMB review), and the
   mirror location itself: `kMirrorRoot =
   "/data/system/nano_scummvm"` (header `:33`), `mirrorDir`
   (`:167-169`), `isMirrorPath` (`:171-174`) and
   `mirrorGameId`'s default root, all called directly from
   shared menu/scraper code with no seam. It works today
   because Linux deliberately provides the Android `/data`
   tree, but the decision is baked into shared code rather
   than stated by the platform: a platform whose data root
   differs (the host build, a future layout) cannot move the
   mirror, and the scrape worker's "links it with no platform
   file" constraint (DECISIONS) is preserved by hardcoding
   instead of by passing the root in. Suggested shape: the
   seam answers `scummvmMirrorDir(pkg)` beside
   `scummvmIniPath`, `mirrorGameId` takes the root it already
   accepts as a parameter from its caller, and
   `isScummvmPkg`/`iniPath`/`listsGames` move to the
   firmware/host seam implementations that are their only
   callers, leaving this file the pure parse/name/sync core
   its header describes.

## Low

5. **`mirrorGameId` trusts any file under the root, of any
   kind, at any depth.** The check (`:299-308`) is a string
   prefix on `root + "/"`: probe returns the game ID for
   `<root>/sub/notes.txt` and for a path containing `..`
   components that string-matches the prefix. It does not
   require the `.scummvm` extension, the `<pkg>/scummvm`
   shape `mirrorDir` creates, or a valid target on line one.
   The header promises "a file in the mirror folder"; the
   implementation is "any descendant". `validId` on the
   result keeps the ScreenScraper query safe, so this is
   contract drift rather than injection, but the scraper
   (`NanoScraper.cpp:604`) is trusting a wider set of files
   than the design states.

6. **Uniqueness folds ASCII case only; the card's filesystem
   folds more.** `lower` (`:42-45`) is ASCII-only, so
   `fileNames` happily returns both `Äpfel.scummvm` and
   `äpfel.scummvm` (probe) — one file on exFAT/Windows, where
   the second `writeAtomic` rename overwrites the first and
   one game is lost, flip-flopping on each sync. The same
   ASCII folding decides `taken`, `fits` and the extension
   check, while `syncDir`'s `want` set (`:332`) is
   case-sensitive, so the sweep's idea of "the same name"
   differs from `fileNames`' already. Descriptions differing
   only in non-ASCII case are rare; the fix is to fold with
   the UTF-8 case code Nano already has (`NanoUtf8Case`) or
   to document ASCII-only as a limit.

7. **Two own-section lists, and neither matches the other.**
   `isOwnSection` (`:110-114`) is `{scummvm, keymapper,
   cloud, achievements}`; `NanoEmuSync::mergeGames` uses
   `{scummvm, keymapper, cloud}` plus a `__` prefix rule
   ("__ ones are never saved"). Probe: `[__transient]` with
   a `gameid` counts as a game here, while `[achievements]`
   counts as a game section in the merge. One shared
   predicate (or one list, cited by both) would keep the
   listing and the sync from drifting further. Relatedly,
   malformed headers are accepted as sections: `[sky` (no
   closing bracket) and `[queen]junk` both parse as games
   (probe), where ScummVM's own INI reader would not produce
   those domains — a truncated header line in a partial ini
   can therefore invent a game the completeness check in
   finding 2 was meant to guard against.

8. **A partial sync leaves duplicate games in the folder.**
   With `removeStale=false` (the may-be-partial list), a
   second file naming an already-listed target is never
   cleaned up: probe leaves `Copy.scummvm` (target `sky`)
   beside the synced `Old Name.scummvm`, so the scan shows
   the game twice. The `current` map (`:319-327`) also keeps
   whichever duplicate `readdir` returns first
   (`emplace`), so which name is "kept" for stability is
   filesystem-order luck. Dedupe by target is safe even when
   the list may be partial — the duplicate names a game that
   is in the list — unlike stale removal.

9. **The package is interpolated into paths unvalidated.**
   `mirrorDir("../../tmp/evil")` and `iniPath("../../tmp/evil")`
   return exactly the traversed strings (probe). Today's
   callers pass built-in or definition packages, and
   `NanoEmuDefs::validPackage` rejects `/` — but it allows
   `..` and `.` as whole packages, which still step the
   mirror one level up (`/data/system/scummvm`), where
   `syncDir` then writes and unlinks `.scummvm` files. This
   file owns the path construction; it should reject a
   package that is not a single safe component, the way
   `validId` guards targets. Same hardening family:
   `syncDir` follows a symlinked `dir` (`stat`, `:315-316`,
   not `lstat`) and its `mkdir` loop ignores every error,
   so a planted link at the mirror path redirects the write
   and delete sweep — the boot tree guards `/data` links,
   but the `nano_scummvm/<pkg>/scummvm` components are
   created here, unguarded.

10. **Another private copy of the atomic-write/read helpers.**
    `writeAtomic` (`:137-151`), `readSmall` (`:116-135`),
    `lower` and `trim` re-implement what the tree already
    has several of: `writeAtomic`/`writeFileAtomic` copies in
    `NanoArcadeRemap.cpp`, `NanoDsLayout.cpp`,
    `NanoScrapeQueue.cpp`, `platform/linux/Launcher.cpp` and
    `Updater.cpp`, plus `nanora::raReplaceFile`
    (`NanoRaConfig.cpp:350`) with dirfd discipline
    (`openParent`/`openat`/`unlinkat`, owner/mode
    preservation) that this copy lacks — it works by path
    string, creates 0644 files in 0755 dirs regardless of
    the parent's owner/mode, and never fsyncs. The mirror is
    regenerable, so the durability gap is minor; the missed
    sharing is the point — one shared replace-file helper
    would give every copy the dirfd treatment at once. This
    is also why finding 1's silent failure is a local
    invention: `raReplaceFile` returns an errno its callers
    check.

## What holds up

- Caps on lines, games and name bytes, with the UTF-8 cut
  backing off continuation bytes (`:99-103`) and empty-name
  fallback to the target.
- Name stability: `fits`/`current` keeps a game's file name
  across variant additions, with the ` (k)` suffix recognised
  on the way back in; the collision tests
  (`NameCollidingWithASuffixedOneStillUnique`,
  `AddingAVariantKeepsTheFirstName`) cover the tricky cases.
- Reads: `O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC`, regular-file
  check, bounded size, EINTR loops on both read and write.
- The stale-tmp ageing (`:349-351`) correctly allows for
  another Nano process writing concurrently, and the
  in-process mutex covers the scan thread vs menu scan.
- Repeated sections merge case-insensitively into the first,
  matching ScummVM's ConfigManager; BOM and CRLF handled;
  old path-only entries listed with target as gameid.
- `syncDir` preserves mtime for unchanged games (read-compare
  before write), so rescans do not churn the scrape/Recently
  Played keys.

## Suggested order

1. Finding 1: propagate write failure; skip the sweep (and
   keep old files) when any write failed.
2. Finding 2: a truncation signal from `parseGames` and a
   stronger completeness witness before removal is allowed.
3. Finding 3: validate `gameid` like a target; empty means
   absent.
4. Finding 4: finish the seam — mirror root from the
   platform, Android package/ini answers out of shared code.
5. Findings 5-10 as hardening, with 7's shared own-section
   predicate alongside the next EmuSync touch.
