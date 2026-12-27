# Adversarial review: `nano/NanoMenuPS3Boot.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (444 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file is
byte-identical there, so every finding stands at tip. Review only; no
fixes.

Evidence: read the file in full, its callers (`NanoMenuRender.cpp`'s
ambiance/hold ticks, `NanoBootScreen.cpp`'s boot-sound arm/play/drop,
the park/sleep release sites in `NanoMenu.cpp`, `NanoMenuInput.cpp`
and `NanoMenuDrasticPark.cpp`), `NanoSfxPlayer` in `NanoAudio.h/.cpp`,
the direct engine's public surface and worker caps in
`NanoBootChime.cpp`, the `nanoplat::Boot::soundSystemReady` seam, and
`nano/build/sources.txt`'s classification. The gain curve and the
property dialects were probe-checked with a small replica. No device
or audio run; no test in tree names this file's dispatchers, ticks or
boot-sound state machine.

Dedupe: the `NanoBootChime.cpp` review already filed the direct
engine's internals (synchronous whole-WAV load on the caller, rate/
channel handling, shutdown/failure latching, mixer-route mutation);
the `NanoAudio.cpp` material is the player's own. Those are cited
where this file's joins depend on them, not re-raised. New material
is this file's ownership, generation and failure-honesty shapes.

## Verdict

The shape is right: one file owns the per-theme SFX dispatchers, the
DSi ambiance bed, the early-boot direct-ALSA hold and its hand-off,
and the ES-DE startup sound; every dispatcher bounds-checks its id,
gates on the live navigation-sounds setting, decodes off the render
thread behind a per-clip opening guard, and routes pre-boot-complete
effects to the direct mixer so the early menu is not silent; the
boot sound is a small CAS state machine that drops rather than plays
late; the guaranteed hand-off tick covers the setup-wizard case the
render ticks miss. Weaknesses are identity and generation at the
joins: two owners share one hold bool with no refcount, detached
load/open threads carry no generation so their completions land in
whatever state the menu has since moved to, the file-static players
have no park/release surface at all, and several "done" answers are
given before anything has succeeded.

## Medium-high

1. **The direct-card hold has two owners and one bool, and the tick
   order lets one cancel the other.** `nanoDirectHoldOpen(bool)` is a
   single engine flag; the DSi warm hold (`mDirectWarmHold`) and the
   PS3 hold (`mPs3DirectHolding`) each treat it as theirs. Render
   calls `ndsAmbianceTick` before `ps3EarlyAudioTick`, so on a live
   PS3→DSi theme switch inside the pre-boot window the DSi tick sets
   `holdOpen(true)` and the PS3 tick's theme-switch release then sets
   `holdOpen(false)` in the same frame — while `mDirectWarmHold`
   stays true, so the DSi tick never re-asserts it. The card is
   unheld exactly in the configuration the hold exists for, and the
   next nav one-shot re-opens it against the initialising HAL, the
   EBUSY-then-latched-failure path the comments describe. The same
   mirror-without-feedback shape covers the engine's own exits: the
   worker releases a silent hold and a looping bed at its 60 s wall
   caps and breaks on a `pcm_write` error, but `mPs3DirectHolding`,
   `mDirectWarmHold` and `mDirectAmbiancePlaying` stay true, the
   ticks only ever `setGain` from then on, and `nanoDirectActive()`
   — the engine's own "do I still own the PCM" answer — has no
   caller. A boot that takes over a minute of menu time loses the
   ambiance bed and the warm hold silently and never restarts either.

2. **The ambiance open has no generation, so a stopped bed starts
   anyway.** Phase B spawns a detached thread capturing `this` that
   unconditionally `open`s, `setVolume`s, `play`s and sets
   `mAmbiancePlaying = true` whenever it finishes. Every stop site —
   this file's `!wantOnHome` branch and the sleep/park sites in
   `NanoMenu.cpp`, `NanoMenuInput.cpp`, `NanoMenuDrasticPark.cpp` —
   either returns early while `mAmbianceOpening` or skips `release()`
   for the same reason, and none of them can cancel the thread. A
   launch, screen-off or park that lands during the (explicitly
   slow, cold-boot) AAudio open is therefore followed by the bed
   starting over the game or behind the dark panel, and it keeps
   looping until some later tick happens to run with `wantOnHome`
   false; the render branch that ticks it is exactly what stops
   running in those states. The mirror failure is churn: if `open`
   fails, `mAmbiancePlaying` stays false and the next frame spawns
   another open thread, every frame, for as long as the home is up —
   while the direct phase has the opposite bug, setting
   `mDirectAmbiancePlaying = true` whether or not
   `nanoDirectStartLoop` loaded anything, so a missing/corrupt
   `menu_ambiance.wav` (or a dev override that is a directory, see
   4) is silence with no retry for the whole boot window.

3. **The file-static SFX players have no lifecycle surface, and the
   park path releases a dead player instead.** Twenty-three
   `NanoSfxPlayer`s (DSi 5, PS3 6, Minima 5, ES-DE 7) plus the boot
   player live as file statics with no park/release/shutdown entry
   point in this file. `drasticParkSession` releases `mNavSfx` with
   the comment "the DSi navigation and launch sounds: their stream
   kept the mixer awake into the game's exclusive open" — but
   `mNavSfx` is never loaded or triggered anywhere (`ps3NavSound`
   goes through `gPs3Sfx`), so the release is a no-op and the actual
   launch/nav streams stay open into the game's exclusive open until
   the player's ~1.5 s idle-stop. The same absence covers sleep and
   screen-off. Load completions are equally ungenerational: each
   dispatcher spawns `load(); trigger()` and the trigger fires
   whenever decode finishes — after the user toggles navigation
   sounds off, switches theme, or launches a game in the meantime.
   ES-DE adds a data race on top: `gEsdeSfxPath[which]` is a plain
   `std::string` written on the load thread and compared on the
   render thread, and a theme change reloads a player whose previous
   clip may still be sounding through the callback.

4. **`earlySfxOneShot` reports "done" before anything has played,
   and the dev override can shadow the bundled clip with an
   unplayable one.** The hook returns true — suppressing the AAudio
   path — as soon as `nanoDirectAudioUsable()` and not-boot-complete
   hold; `nanoDirectPlayOneShot` is void and silently drops the
   effect when the file is missing/corrupt or the worker's
   `pcm_open` then fails and latches `failed`. `dsiAudioPath` picks
   the `/data/system/nano_xmb/audio/` override on `access(R_OK)`
   alone, so an override that is a directory, truncated or the wrong
   format shadows the working bundled clip for every effect and the
   ambiance loop, with no fallback and (per 2) no retry on the loop.
   Each pre-boot nav press also pays the engine's synchronous
   whole-file load on the calling thread (filed against
   `NanoBootChime.cpp`; this file is what puts it on the nav path),
   including re-attempting the same failing load on every press.

5. **The boot-sound state machine has no start guard and its
   deadline is only checked between blocking calls.**
   `bootSoundStart` stores state 0 and spawns a thread
   unconditionally; a second call (re-arm, theme re-entry) runs two
   threads through `loadMedia`/`prepare`/`release` on the same
   `gBootSfx` with the state word as the only arbiter, and either
   can release the stream the other just prepared. The 60 s deadline
   is evaluated between `loadMedia` attempts, but one attempt is
   itself a long blocking decode (the player's codec loop is
   spin-bounded, not time-bounded), so state 0 — the value the boot
   screen holds on — can outlive the deadline by that whole attempt;
   only the boot screen's own 60 s cap saves the picture.
   `bootSoundPlay` consumes state 1 before `trigger()` and never
   learns whether the stream started, and its unconditional
   release-after-3 s thread carries no generation, so it will close
   a stream a later start cycle prepared inside that window.
   `bootSoundDrop` only releases in state 1; in state 0 it relies on
   the worker noticing the exchanged state, which the blocking
   attempt above delays.

6. **Failed SFX loads retry as a fresh thread per press, forever.**
   For every dispatcher, a load failure clears the opening guard and
   leaves `loaded()` false, so the next nav event spawns another
   decode thread; a missing clip set (asset filter, bad override)
   turns cursor movement into thread churn with a `fopen` and a log
   line per press, with no negative cache or backoff. The ES-DE
   variant is worse: on failure `gEsdeSfxPath` keeps the old path,
   so the new theme's sound retries per press while the old clip —
   still loaded — is never played either. None of the detached
   `std::thread` constructions (dispatchers, preload, ambiance,
   boot sound, boot release) is guarded, so thread-creation failure
   under memory pressure is an uncaught `std::system_error` on the
   render/input thread rather than a dropped sound. Only the DSi
   preload sets thread priority; the other decode threads inherit
   whatever the caller had.

## Medium

7. **`ndsSfxTick` diffs bare indexes from statics that never
   reset.** `sInit` and the previous-frame snapshot are function
   statics: leaving and re-entering the DSi theme diffs against the
   stale snapshot, so the first frame back can fire a spurious
   enter/back/nav (or swallow a real one), and a launch fade already
   running on the first tick fires the launch sound before the init
   check. Modal identity is not tracked — `modalSel` is one integer
   fed by five different modals, so switching directly from one
   modal to another reads as a cursor move within one modal
   (`SET_NAV`) rather than close+open. Selection identity is the
   bare index, so a list whose contents change under the same index
   and depth is silent. Coalescing multiple moves per frame into one
   sound is by design and fine.

8. **A `[core]` file carrying Android boot facts, with the seam
   used for exactly one question.** `sources.txt` lists this file in
   `[core]`, and it does ask `nanoplat::get().boot->
   soundSystemReady()` — but everything else is firmware-shaped in
   shared code: `sys.boot_completed` as the early/late divider,
   `persist.gammaos.nano.*` keys, `/data/system` + `/system/etc`
   asset roots, RK3568/AudioFlinger narration, and direct-engine
   calls that are generated stubs on Linux. The divider is also a
   different fact from the seam's: on Linux `soundSystemReady()` is
   always true while `sys.boot_completed` is a key Nano itself
   writes, so the two halves of the file can disagree about whether
   "early" exists. Dead includes (`binder/IServiceManager.h`,
   `GLES2/gl2.h`, `utils/Log.h` — no symbol from any of them is
   used) force stub surface for nothing. The four dispatchers are
   four hand copies of the same guard/opening/thread shape (the DSi
   file table itself is duplicated between preload and play), ES-DE
   uses a magic `7` where the other themes have count enums, and
   `ps3Sfx`'s "PS3 XMB theme only" gate is really "every theme
   except DSi/Minima" — ES-DE, settings and PDF callers depend on
   that fallback, so the comment, not the behaviour, is what a
   reader would break.

9. **Property dialects are first-character and `atoi` deep.**
   `navSoundsOn` treats only `0`/`f`/`F` as off, so `off` and `no`
   read as on (the writer emits `0`/`1`, so this is latent).
   `dsiEarlyAudioGain` reads the volume pair with `atoi`: a
   non-numeric volume is 0 and mutes, an empty one is full master, a
   negative one is also full master, `5.9` truncates, and the
   rescale to the curve's domain is integer-truncated before the
   piecewise map (probe-checked; endpoints and the mute-at-zero
   case are exact). `dsiBootCompleted` accepts any value starting
   with `1`. None of these has a writer that emits the bad shapes
   today; they are the usual one-dialect readers at a property join.

10. **ES-DE sound identity is the path string alone.**
    `esdeCacheSounds` snapshots from `view("system")` while its own
    comment says the sounds are theme-global in `view name="all"` —
    a theme that declares them only there is silent. The cache is
    cleared before the validity check, so a failed theme reload
    empties the sounds rather than keeping the last good set, and
    nothing re-snapshots until the next `ensureEsdeTheme`. A theme
    updated in place at the same path never reloads its clip,
    because `loaded() && gEsdeSfxPath == path` is the whole identity
    check — no mtime or size.

## Cleared

Id bounds on all four dispatchers and the preload; the live
navigation-sounds gate on every dispatcher (boot sound correctly
has its own setting); the boot-sound CAS transitions themselves
(play/drop/too-late all exchange through state 2 exactly once);
gain-curve endpoints (index 0 mutes, full index is unity, the
dB→amplitude constant is right); ES-DE empty-path no-op; the
guaranteed hand-off tick's setup-wizard coverage when no bed or
hold is up; per-clip opening guards preventing duplicate decodes of
the same clip.

## Gaps

Static review plus replica probes of the gain/property logic; no
device, ALSA, AAudio or boot run, so hold-cancellation, ambiance
starting over a game, mixer-awake-into-exclusive-open and boot
timing are assessed from call order and the engine/player contracts,
not observed. Whether the boot screen can re-arm within one process
(second `bootSoundStart`) is assessed from `bootScreenArm`'s guards,
not exercised. Tip assessed by diff (empty); suite not run — there
is no suite for this file to run.
