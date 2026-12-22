# Adversarial review: `nano/NanoMenu.h` (2026-12-22)

Single-file review at queue base `373eaef6` (7,576 lines, 558 KB). Current
`linux-next` has moved to `9139adde`; the header delta is +5/−2 (a gamelist
comment, `shaderPresetWatch()` and `touchTuneLoad()` declarations) — no finding
below is affected. PR #164 (`remove/drastic-runner`, unmerged) does not change
the verdicts. Read in full in four ranges; includers, constructor, destructor
and call sites cross-checked. Deduped against PR #160's existing findings
(god-object A11, detached-thread lifetime A12, session-request verbs, default
root password, property-length loss, calibration, facade wizards, stb/PNG
decode, DSi launch undo, share/scraper credential items are not repeated).
Review only; no fixes.

## Usage / architecture verdict

`NanoMenu` is one class, `android::NanoMenu : Thread, IBinder::DeathRecipient`
(`:193`), spanning ~7,380 lines of the header: ~2,095 method declarations,
127 class/struct and 27 enum definitions, ~1,008 declaration lines. 60 files
include it directly (59 `.cpp` + `NanoMenuPS3Data.h`): 53 of 136 `[core]`
TUs, 4 `[firmware]`, `platform/linux/main_linux.cpp`, and the headless host
main. No unit test includes it — the extracted model headers are testable,
this class is not.

The header carries 75 direct includes (45 project headers; transitive quoted
closure ~56 headers / ~17,477 lines parsed per TU). Any edit rebuilds ~57 TUs
on Android, ~54 on Linux/host — about 39% of `[core]` for a one-line member
addition in any subsystem.

Platform leakage is structural, not incidental: unconditional
`<sys/system_properties.h>`, `<utils/Thread.h>`, `<binder/IBinder.h>`,
`<android/sensor.h>`, `<android/looper.h>`, EGL/GLES2 and FreeType (`:94-104`);
`sp<>`/`status_t`/`prop_info`/`ASensor*`/`AMediaFormat*` in the shared
interface; 75 `persist.` and 38 `sys.` property references; `/data/system`
paths in inline accessors (`:563`, `:595-597`); `dumpsys` notifications,
`cmd display` trials and package/activity launch state in the shared class.
Linux/host satisfy the Android types via `nano/compat/` shims with silently
different semantics (binder death never fires, sensor manager null, prop
serials per-process) that the header does not disclose. Seams exist and are
used well in places (`nanoplat::`, extracted model headers with shared-state
workers); the findings are where state was added to the god class instead.

Encapsulation is per-process, not per-subsystem: every member function in 59
TUs has full access to all state, thread ownership is conveyed only by
comments, and the recurring failure shape below — identity-by-title, thread
teardown by enumeration, GL ownership by convention, generation-less worker
hand-offs — is the predictable cost: each new subsystem must remember to
register itself in the destructor, the park keep-set, the identity checks and
the generation guards, and several didn't.

## High

### H1. `Ps3Level::sel` uninitialized; ES-DE/Minima Quick Menu reads an indeterminate value
`NanoMenu.h:2095` — `int sel;` is the only field without a default
initializer. Almost all builders set `out.sel = 0`, but `toggleQuickMenu()`'s
ES-DE/Minima-settings path does not (`NanoMenuPS3Menu.cpp:2719`:
`Ps3Level lvl; lvl.title = …; lvl.items = …; mPs3Stack.push_back(lvl);`),
and `ndsFocusSel()` returns `stack.back().sel` verbatim into `mNdsCamera`.
UB on every Anbernic-button Quick Menu open in those themes; camera/selection
start at a garbage index, the intended landing row is never applied to the
level, and downstream nav/render index `items[sel]` with only spot clamps.
Fix: `int sel = 0;` — also hardens the ~dozen other `Ps3Level lvl;` sites
that rely on builders remembering.

## Medium-high

### M1. Lazy MKV subtitle load has no generation/file identity: cross-title adoption, two-worker race
`NanoMenu.h:5755-5760` — load state is `mVidSubLoadBusy/Ready` atomics plus
plain `mVidSubLoadIdx`/`mVidSubLoadCues`; no file, track identity or
generation. On title change `vidAdoptOpen` clears Busy/Ready but does not stop
the detached worker; the abandoned worker later sets Ready and its cues are
adopted into the *new* title's track at the same index. Worse, force-clearing
Busy lets the new title start its own load concurrently — two workers assign
`mVidSubLoadCues`/`mVidSubLoadIdx` simultaneously: a data race on a
`std::vector`, potential heap corruption. Fix: generation counter captured by
the worker and checked at publish (as `mSaDecGen:5349` already does); don't
clear Busy for a load you didn't join.

## Medium

### M2. Two `std::thread` members never joined/detached in `~NanoMenu` → `std::terminate`
`mEsdeDlThread` (`:2553`, theme downloader) and `mVidPreviewThread`
(`:3421`, wallpaper-picker hover preview). The destructor carefully detaches
Wi-Fi/net/BT scan threads and stops other workers — its comment documents
exactly this terminate-on-handoff failure — but neither of these two.
`mEsdeDlThread` is joined only by `esdeDlTick()` while the ES-DE menu
renders; `vidPreviewStop()` only from `vidPreviewTick()`. Exit/handoff with a
theme fetch or preview open in flight (or finished-but-unticked) leaves a
joinable member → SIGABRT mid-teardown. Both capture `this`, so detach-only
would trade terminate for UAF; they need join-or-cancel like their siblings.

### M3. The last 860 lines are accidentally `public:` (6717–7576)
Access flips four times in 40 lines (`private:` 6678, `public:` 6711,
`private:` 6716, `public:` 6717) and never flips back. Everything to
end-of-class is public: Wi-Fi/PPPoE/EAP credentials (`mPs3WizKey` 6908,
`mPs3WizPppoePass` 6922, `mPs3WizEapPass` 6923, `mBtWizPin` 6978), worker
threads/mutexes, the OSK password callback (7004), all GL handles
(7207–7285), setup/SD-move/queued-launch state. No includer needs it — mains
use only the 194–406 API, friends are the two HUD adapters. Any of 60 TUs can
mutate invariants the comments document; the boundary is void exactly where
credentials and threads live. Fix is one `private:` at 6718 (verify no TU
silently relied on it; grep says none).

### M4. Applications view identified by display title; user-named levels collide
`applicationsViewOpen()`/`kioskAppsOpen()` (`:2505-2515`) test
`mPs3Stack.back().title == "Applications"`. Titles also come from user data
(playlist names, album folders, system/share names). A playlist named
"Applications" makes Anbernic+Start *close* it instead of opening
Applications; with a stale `mAppsReturn.valid`, closing restores that old
stack wholesale. It also feeds the overlay gate, misclassifying the screen.
Needs a real identity flag/`screenKind` (extends the PS3Menu review's
identity-by-title item to the header's own inline predicate).

### M5. ES-DE animated-image cache: synchronous render-thread decode, no byte budget
`mEsdeAnimCache` (`:2607-2610`): `esdeAnimGet` decodes up to 240 frames
synchronously on first draw; the 512px cap applies only if
`AImageDecoder_setTargetSize` succeeds, native size otherwise. Worst case
512×512×240 ≈ 240 MB of textures (native fallback unbounded), multi-second
render stall toward the 8 s watchdog. No total-bytes cap or eviction, unlike
the game-media LRU beside it (96 entries / 128 MB). Downloaded/user theme is
the input. Distinct from the stb/PNG item (AImageDecoder GIF, all frames
resident).

### M6. Chapter thumbnails leak per title step; TS/AVI inherit previous chapters
`VidChapter` (`:5868-5878`) owns a raw `GLuint thumbTex`; freeing is a
separate manual call. `vidBeginOpen` (next/prev/auto-advance) doesn't free,
and `vidParseChapters` simply `clear()`s — up to 200 texture ids lost per
title change. For `.ts`/AVI the parse is skipped and nothing clears the
vector, so Scene Search shows the previous file's chapters and
jump-to-chapter seeks to the wrong file's timestamps.

### M7. Syncthing pending chooser acts on a bare index into a refreshing snapshot
`mStPendingIdx` + `mStPendingIsDevice` (`:4696-4705`), resolved against
`mStShown` at answer time, while `stTick` replaces `mStShown` every ~2 s.
If the pending list changes while the Accept/Ignore dialog is up, the index
names a different entry: **Accept can trust the wrong device or add the wrong
folder**. Bounds check prevents OOB, not wrong identity. Capture the
device/folder id at open, resolve by id, refuse if gone.

### M8. Scrape-index art paths validated only in ES-DE store mode → arbitrary-file unlink
`ScrapeEntry::box/fan` are absolute paths from `index.json`; the boxart
folder can be moved to any browsable (card) folder. `loadScrapeIndex`'s
`artOk` prefix/`..` guard runs only in `esdeStoreMode()`, but a custom card
boxart folder is equally writable by anything. `gsClearSystemArt` then
`unlink()`s `box`/`fan` per game as root nano (unless the index's own
`artKept` flag says keep — also index-controlled). A crafted `index.json`
turns "Clear Boxart" into arbitrary file deletion; decode likewise reads
arbitrary paths. Apply `artOk` whenever the index isn't in the default
internal dir, or always.

### M9. Stale launch worker can post `overlaySwitchRefused` over a newer launch
`mSwitchRefusedOld` plain string + atomics (`:1527-1535`).
`overlaySwitchRefused()` writes the string then sets the flag, but neither
call site is generation-guarded, unlike every neighbouring signal-clear.
Path: launch A closing → go_home unfreezes input → user launches B →
worker A posts Refused → `overlayPoll` clears **B's** pending/watch/target,
restores A's package, re-takes the menu hold, shows "did not start" while B
is still starting. Concurrent posts / post-vs-poll is an unsynchronized
`std::string` race. Pass `launchGen` in and drop stale posts, as adjacent
branches do.

## Medium-low / low

- **Net-state mutex contract violated by readers** (`:1779-1796`): header
  says all fields guarded by `mNetStateMutex`; `NanoMenuPS3Menu.cpp:11576`
  and `NanoMenuThemeEngine.cpp:5997-5998` read `mWifiRadioOn`/`mBtLevel`
  unlocked; poll thread reads plain `mLastInputMs` (int64, tearable on
  32-bit ARM) and `mMenuState` unsynchronized; exit/running flags plain
  bools beside atomic neighbours.
- **Music/video scan snapshot is itself the race** (`:4787-4792`,
  `:5470-5474`): workers copy library vectors unsynchronized while render
  thread can mutate them (vector copy vs `push_back` = UAF race); scan flags
  plain bools. Snapshot before spawning or under the mutex.
- **NDS banner caches resident-unbounded + O(n²) prefetch under mutex**
  (`:5105-5112`): 4 KB pix per ROM retained until drawn, title/ident never
  evicted (10k-ROM library ≈ 40 MB held); prefetch holds `mNdsBannerMu`
  across per-ROM `stat`, file reads and linear queue finds.
- **GL/scalar members with no NSDMI and no ctor init**, safe only by call
  order: 10 handles/locations in slice A (`mXmbProgram` + locations
  `:1606-1611`, rotation locations `:1586-1601`) and slice D
  (`mGlassTex` sentinel pattern `:7233-7255` — `freeGlassScratch` treats 0
  as unallocated but nothing sets 0 before `initShaders`; a park/teardown
  path first would delete/bind an indeterminate handle), `mOskPlaintext`,
  settings-tree indices, `mIconTextures[21]`. NSDMIs close permanently.
- **`CartArt::src` dangling-pointer identity** (`:4861-4862`): cache keyed
  by raw pointer into `mScrapeIndex`; reload frees pointee, ABA reallocation
  serves stale synthesized metadata; entries never evicted.
- **`mVidCustomIconCache` unbounded** (`:5498`): one texture per browsed
  video poster, misses cached, no LRU/teardown.
- **Icon-import cache invalidation leaks GL textures** (`mPs3IconRefCache`):
  erase on re-import without `glDeleteTextures`, unlike every other erase
  site; fix needs the alias check the park path uses.
- **Bulk auto-add silently drops requests** (`:4457-4459`): second pick
  during a scan dropped or overwrites the single queued-root slot, no
  message.
- **Notifications synchronous unbounded `dumpsys --noredact`** (`:4127-4129`)
  on the UI thread, no timeout/cap (extends Render/PS3Menu dumpsys items to
  this declaration site; key validation before snooze is correct).
- **Shader param meta uncapped** (`:4150`): `fgets` loop over
  `.shader_param_meta` in shared storage, O(params × lines) overlay,
  duplicate ids written back duplicated. **IPTV/radio row indices**
  (`:5559-5597`) can be re-pointed by 24 h refresh before selection
  (playback safe — rows carry copied name/url).
- **Plain-bool cross-thread flags** beside atomic neighbours:
  `mVidOpenCancelReq` (`:3253`), bg-scan/wifi/BT/photo-scan flags
  (`:6336-6337`, `:6811-6812`, `:6828-6829`, `:6955-6957`). Formal UB,
  inconsistent with the file's own convention.
- **Two gratuitous includers**: `platform/firmware/Power.cpp:53` includes
  the whole header for `nanoThreadNormalPriority` (lives in
  `NanoThreadPriority.h`); `NanoMenuPS3Data.h:30` for two namespace-scope
  PODs (`:160-179`). Both trivially removable.
- **`XmbSystem` mixes four lifetimes** (`:257-323`): persisted config,
  view-only fields, runtime scan results and scraper credentials in one
  copyable struct; safety is by denylist at each serializer — a future
  secret field defaults to persisted/card-written. Allowlist serializer or
  split config/view/runtime inverts the default.
- **Redundant launch fields** (`launchType`/`packageName`/`launchPkg`
  `:284-288`): invariant re-established by hand at ~15 sites; any site
  setting one without the others flips `isStandalone()`.
- **Magic-int dispatch allocated in comments**: `mFolderPickTarget`
  (`:4773`, targets 11 dead, 12 undocumented, several not reset), theme keys
  with no registry; unscoped enums inject names into class scope while state
  fields are plain `int`. **Interior-pointer returns** (`scrapeEntryFor`,
  `gameEmulatorFor`, …) with no lifetime contract in the header.
  **`mPowerFds` (`:1650`) is dead** — declaration only, comment misleads.
  Virtuals (`:411-415`) lack `override`, so shim signature drift would
  silently unhook them (matching today).

## Refactors, in leverage order

1. **Pimpl the state clusters** behind `std::unique_ptr<XState>` members,
   NanoMenu keeping the method facade — slice D is already clustered by
   comment banners: TextRenderState (7163–7328, removes FreeType + most GL
   handles), NetworkWizardState (6823–7019, also fixes M3's credential
   exposure), PhotoState, MusicPlayerState, ControlCenterState,
   Setup/SdMoveState. This, not textual header splitting, is what shrinks
   the 57-TU rebuild set, since most includers are method implementations
   that legitimately need the class definition.
2. **One worker-registration discipline**: every `std::thread` member gets
   join-or-cancel in the destructor by construction (RAII wrapper), every
   worker hand-off carries a generation (M1, M9 are the same bug twice).
3. **Identity, not titles/indices**: `screenKind` for levels (M4), id-based
   resolution for choosers (M7), allowlist serializers (XmbSystem).
4. **Header-only extractions**: `Ps3DataItem/Ps3DataCat`, nested PODs into
   model headers; Power.cpp/PS3Data includer removal; mains to a small
   factory header (they use ctor + ~4 methods).
5. **NSDMI sweep** for GL handles/locations/scalars; `override` on virtuals;
   delete `mPowerFds`.

## Checked and cleared

ODR: inline bodies are in-class/trivial accessors, no non-inline definitions
or header static state; only macro is the include guard. `xmbCachePath`
traversal: id sources constrained (`plainName`/`slugify`/backend), remaining
source is privileged `nano_systems.json` — defense-in-depth only. Scraper
credentials cleared before card write, masked in UI. Hand-offs done right:
split-heal, `mMove*`, `StartupPreload`, `PropEdge`, `FeOp`/`FeArcLoad`
shared-state workers, BIOS static worker, gamelist writer, bounded caches
(boxart 96, icon-grid LRU, ES-DE media, chapters capped 200), IPTV/radio
parse caps and http/https-only URLs, catalog read caps, notification key
validation, share-password handling. Ctor init list covers most non-NSDMI
scalars; public struct construction sites value-initialize or fill all
fields (only `Ps3Level::sel` has a live unassigned path). Copy/move
implicitly deleted via mutex/thread/atomic members. Forward declarations
already done well for `NanoVideo`/`NanoDvbSub`/`AMediaFormat`/`Surface*`.

## Gaps

No device run, no code executed; Linux/host conclusions from code and shim
contracts. Dedupe by report text. Destructor/thread claims verified by
reading `~NanoMenu`, not by reproduction.
