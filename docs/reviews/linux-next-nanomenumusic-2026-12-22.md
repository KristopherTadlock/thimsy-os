# Adversarial review: `nano/NanoMenuMusic.cpp`

Queue base `373eaef6` (2,084 lines). Current `linux-next` `54a8247f`
is byte-identical for this file; PR #164 (`af0ddc04`, DraStic-wrapper
removal) does not touch it. Review only; no fixes. Prior PR #160
coverage deduped: the NanoMenu.h review noted the music/video scan
snapshot race in general and the Photos review noted scan/config/cache
triplication and the embedded-art helpers in that TU; the findings
below are the concrete instances in this file, not repeats.

## Architecture verdict

`[core]` (`nano/build/sources.txt:89`, also `nano/Android.bp:117`),
~70 `NanoMenu::` methods: `nano_music.json` library model +
persistence, recursive scanner + `.m3u` import, albums/playlists/
folders columns, Now-Playing screen, control panel, playlist chooser,
delete flow, and the audio command worker. No compiled test links
the TU (host headless/syntax-core compile it only).

The playback half is mostly behind the right seam
(`NanoAudioPlayer`, Canyon/Globe visualizers), but the library half
is Android-shaped in shared code: `<utils/SystemClock.h>`,
`<cutils/properties.h>`, `property_get/set`, hardcoded
`/data/system/nano_music.json`, no `nanoplat::` seam — Linux runs it
against compat emulation. Identity is positional indices into
mutable `mMusicTracks`/`mMusicPlaylists` plus bare file paths;
background scan/reload can shift both under open screens and the
playing queue. Recurring classes: destructive operations that don't
capture identity, latches with no failure path, and whole-library
serialize+fsync on the render thread.

## Findings (new / materially extended only)

### High

1. **Async seek races the next open — double-join / extractor UAF**
   (`:952-994`; seam `NanoAudio.cpp:497-545`). `mpAudioWorker`
   serializes commands, but `Seek` doesn't:
   `NanoAudioPlayer::seek()` spawns its own detached coalescing
   worker and returns, so the mp worker proceeds to the next queued
   `OpenPlay` while `seekSync()` still runs. `open()` then joins the
   decode thread, frees the extractor, and reassigns
   `mDecodeThread` concurrently with `seekSync()` doing the same;
   `mSeekMx` serializes seek vs stop/release but not vs open.
   Scrub, then press Next inside the seek's join window (long on
   slow/network sources): double `join()` / use-after-free. Lesser
   sibling: Pause during `seekSync` is overridden by its trailing
   `play()` — user pauses, playback resumes.

2. **Delete confirm doesn't capture identity** (`:1965-2019`).
   `mpDelConfirmOpen` stores only the display name; confirm unlinks
   `mMpQueueFiles[mMpIdx]` at select time. Nothing stops the
   current track changing under the modal: auto-advance at EOS
   (`:1066-1072`, no modal check), L1/R1, AVRCP next/prev,
   Triangle/Square all unguarded. Open Delete near track end,
   confirm, and a different file than the one named is permanently
   unlinked. L/R also move panel selection behind the modal.

3. **Delete is recursive, root, render-thread, result ignored**
   (`:2001,2009,2019`). `nanoRemovePath` is
   `nanofilejob::treeRemove`; the path comes from the library,
   which accepts absolute paths from `.m3u` entries (`:311-330`)
   and `nano_music.json`; the confirm shows only the title, never
   the path. A track entry pointing outside the music folders, or
   a file replaced by a directory between scan and delete,
   deletes a whole tree as root. It runs synchronously on the
   render thread followed by full-library `saveMusicConfig()`
   serialize + fsync (watchdog exposure), and the return value is
   discarded: unlink failure still drops the entry and shows
   "Track deleted"; the file reappears on rescan. Playlist delete
   is the same shape (`:798-808`): unsanitized `m3uPath` from
   config goes to recursive delete, contrary to the dialog's
   "Your music files are not deleted" — even legitimately, the
   user's `.m3u` file is deleted.

4. **Scan worker snapshot happens inside the worker** (`:369`,
   `:380-387`; plain-bool flags `NanoMenu.h:4790-4792` — concrete
   extension of the NanoMenu.h scan-race note). The detached
   thread copies `mMusicFolders`/`mMusicCfgVersion`/`mMusicTracks`
   after spawn while the render thread can mutate them (folder
   add/remove, playlist ops, external reload gated only on the
   racy plain bool). Vector reallocation during the copy is a
   data race / potential UAF in the root UI. No `mWorkerExit`
   token (unlike the audio worker), so destruction mid-scan is
   UAF if NanoMenu is not process-lifetime.

### Medium-high

5. **Partial-source scan permanently shrinks the saved library**
   (`:342-357`, `:398-415`, `:475-491`). Readiness is "any dir
   openable"; the wipe guard only fires when the total result is
   empty. SD removed / share dropped while internal `Music/` has
   files → scan publishes without the missing source and persists
   it; metadata cache lost, playlist entries dangle.

6. **Deferred-scan busy loop** (`:400`, `:408-413`). Empty result
   + one unreadable folder sets pending, but readiness is
   any-dir-openable, so the main loop immediately respawns the
   scan forever: thread churn, log spam, repeated walks. Same if
   all folders removed, no defaults, cache non-empty.

7. **mtime cache broken across restarts by double precision**
   (`:163`, `:206`, `:427`). ns mtime (~1.76e18, double spacing
   256) persisted via `makeNumber((double)...)` almost never
   equals the stat value, so every cold start re-probes the whole
   library (extractor open per file, incl. network shares)
   despite the cache design. (Same class as the Photos
   `%.6g` finding, different mechanism.)

### Medium

8. **Open failure stalls the queue silently** (`:988-989`,
   `:1066-1072`, `:1140-1147`). Only radio gets an error. Corrupt/
   deleted local track: nobody skips or reports; `isPlaying()`
   can stay true over silence (holding the screen-off wakelock),
   or `ended()` stays true so the advancing latch never clears.
   A radio stream that drops mid-play is the same: no reconnect,
   "LIVE" over silence forever.

9. **Invalid/empty open leaves latches set** (`:996-1011`).
   `mMpAdvancing`/`mMpOpening` set before index/track validation;
   bad index returns without enqueueing, empty station URL
   no-ops in the worker — previous track plays under the new
   title, or spinner forever with auto-advance latched off.

10. **Pause/Stop during opening wedges the spinner** (`:1139`,
    `:1545-1560`). Latch clears only on playing/failed; pause
    queued behind a slow open lands after open+play → permanent
    dim+spinner, touch blocked, Back closes instead of
    minimizing, X sends Play not Pause.

11. **End-of-queue Play is a facade** (`:1047`, `:1069`).
    Repeat-off at end pauses with latch set; Play restarts the
    stream at EOS: silence, `isPlaying()` true, no replay.

12. **`mpPrev` seeks the live radio stream** (`:1059-1062`). No
    radio guard (unlike FF/REW): Previous issues `Seek 0` instead
    of stepping stations; ICY radio clears ring+clock and keeps
    the same station. Stop/Pause on ICY doesn't stop the demuxer,
    so Play resumes stale buffered audio far behind live.

13. **Audio command queue unbounded/stale; cancel doesn't cancel**
    (`:899-903`, `:952-971`). Coalescing only merges adjacent
    pending Seek/OpenPlay; skipping five stations plays five
    sequential connects. Close clears pending but in-flight
    `open()` still completes and plays before Release: Back
    during "Connecting…" doesn't abort, audio blips after close.
    "Back: Cancel" overpromises.

14. **`mEffectTime` 500s wrap breaks slice timers** (extension
    of the Video/Photos class): scrub debounce seek never
    commits if scrubbed just before wrap (`:1132`); message
    overlay stuck dimming up to ~500s (`:1151`); panel open anim
    clamps to invisible (`:1631-1633`); close anim never
    completes (`:1524`); spinner delay suppressed (`:1545`).
    Music is exactly the long-running screen that crosses wraps.

15. **Delete bookkeeping leaves dangling indices**
    (`:2002-2017`). Only queue indices fixed: duplicate queue
    entries point at the next track (and `mpPlayCurrent` plays
    the track file, not the queued file — wrong audio, right
    label); playlist memberships dangle and persist; browse-stack
    indices select shifted tracks; art index inherits deleted
    track's art. Deleted track keeps playing from the open fd.

16. **Playlist chooser wrong-target create + unbounded panel**
    (`:1861-1959`). "New Playlist…" adds to `playlists.back()`,
    but create no-ops on empty/duplicate name — confirming an
    existing name silently adds to whatever playlist is last.
    Panel height `titleH + n*rowH`, no scroll/clip: rows run
    offscreen, selection can sit on invisible entries. "Added"
    shows even when dedup no-oped.

17. **Lifecycle seams bypass the audio queue.** Video start
    pauses via `mMusicPlayer.pause()` directly
    (`NanoMenuVideo.cpp:2720`), racing in-flight OpenPlay —
    music can start over video. Drastic park stops only
    `if isPlaying()`, so an opening track starts behind the app.
    Close doesn't clear chooser/delete/panel/message state; a
    delete-confirm left across minimize→auto-advance→resume
    reappears naming a stale track (compounds finding 2).

18. **Cross-process lost update + shared tmp** (`:185-240`).
    Save never re-checks stamp or locks; two nano processes
    overwrite each other's whole file and both write fixed
    `nano_music.json.tmp` with `O_TRUNC` — concurrent saves can
    interleave into corrupt JSON that bricks persistence via the
    load-error path. Library file 0644.

19. **No caps on scan/m3u/config; quadratic UI paths**
    (`:107-179`, `:282-331`). Scan depth 8 but no file/dir/total
    cap; follows symlinks via `stat` — symlink branching gives
    exponential blowup (dedup only after collection) and escapes
    the imported tree to any readable audio, auto-probed as root
    without selection. `parseM3u` uncapped, duplicates kept; a
    huge/self-repeating .m3u inflates persisted JSON past the
    64MB load ceiling, after which saves are refused forever.
    Config caps bytes, not counts/string lengths. Album sort
    comparators call O(tracks) helpers per comparison;
    column/playlist/folder builders are O(albums×tracks) etc. —
    large library or crafted config freezes the UI.

20. **Load failures that still allow clobbering** (`:110-144`).
    Open failure for any errno and fstat failure return with
    load-error false — transient permission error lets next save
    overwrite a good library. Valid-JSON wrong-schema (`{}`)
    clears vectors and next save persists the empty library.
    Single `read()` without loop: short read → parse failure →
    saves permanently refused.

21. **Whole-library serialize+fsync on render thread per op**
    (`:185-240`, called `:763-833`); load parses up to 64MB DOM
    on UI thread. No directory fsync after rename; fsync/close
    results ignored.

### Medium-low / low

- Edits to m3u-derived playlists silently lost on rescan
  (`:487-490`, `:790-834`); delete is the only special case.
- One `.m3u` hides every track in its directory from album/
  folder views, including unreferenced tracks (`:460-464`).
- Queue remap keeps invalid indices when all queued files
  vanish (`:524`); playing file vanishing jumps index while
  decoder plays removed track (`:526`).
- Folder paths unnormalized (duplicates, `//` paths); folder
  count is raw prefix match (`/Music` counts `/Music2`, `:728`).
- Albums keyed by tag only — same-named albums merge
  (`:552-565`); positional indices go stale across reload,
  `payloadStr` path stored but ignored (`:649-710`, `:841-854`).
- Shuffle cycle always restarts from previous cycle's first
  track (`:1049`); toggling loses played history.
- Unchecked numeric casts from config: `(int)asNumber`,
  `(int64_t)asNumber` UB for huge/Inf (`1e999`); `durationSec`
  accepts NaN/Inf/negative (`:146-163`).
- Radio facades: Add-to-Playlist dead button, Repeat does
  nothing (`:1848-1852`). Touch panel enlargement dead code —
  claimed 1.55× targets never happen (`:1612-1628`, `:1774-1779`).
- Visualizer: `getBands()` twice per frame in crossfade,
  mutating smoothing (2× FFT, 2× advance); paused bands converge
  non-zero — Canyon/Globe "react" to silence; first vis switch
  compiles shaders/decodes synchronously on render thread.
- Blank-player early returns leave `mMpActive` true with no
  zones/spinner (`:1252`, `:1262`); stale "Added" message
  surfaces on next resume; dead delete-message chain.
- `mpFmtTime` `(int)sec` UB on huge/inf duration (`:1179-1182`).
- Raw `glDisable(GL_SCISSOR_TEST)` clobbers caller scissor
  (`:1409`, `:2061`); `BTN_EAST`/`sDrmRotMat` leakage in core.

## Refactors (leverage order)

1. Identity-capturing destructive ops: delete/playlist ops carry
   file path + show it; single-file unlink, not treeRemove, for
   tracks; modal blocks transport/auto-advance.
2. One serialized audio state machine: seek inside the command
   queue (or open joins seek), generation on every open, failure
   = skip/report, cancel aborts in-flight connect.
3. Library store extraction: snapshot inputs before spawn, owned
   scan thread, per-source publish (missing source ≠ deleted),
   capped scan/m3u/config, mtime as sec/nsec, locked atomic save
   off render thread, identity (path) not indices in UI/queue.
4. Monotonic deadlines instead of `mEffectTime` differences.
5. Platform seam for config path/props/clock; split model/scan/
   player/panel out of the god class; compiled tests for the TU.

## Checked and cleared

Depth-8 scan bound, hidden-entry skip, exact-path dedup before
probing; parse-failure/oversize config refuses overwrite; atomic
rename + file fsync; all-sources-unreadable wipe guard; queue
remap by path for survivors; bounds checks in album/playlist/
folder ops; m3u entries must exist, be regular, audio-ext;
NanoJson depth cap; treeRemove never follows links; audio worker
exit token/CV; radio queue separate from track queue; touch zone
ordering/modal guards; Canyon/Globe dt clamp, shutdown/reopen;
extra-vis IDs in bounds; volume mapping; `mpStep` bounds/wrap;
chooser modulo; delete defaults to Cancel; FF/seek clamping.

## Gaps

No device/host run, no code executed, no crafted config/m3u/card
PoC; dedupe by report text. Relay/bridge writer outside tree not
reviewed.
