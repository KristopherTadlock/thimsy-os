# Adversarial review: `tools/yabasanshiro2/linux/main.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (496 lines). Current linux-next tip
`3f3bc53d` changes the file +189/−38 in the diff shown (build-8 tree,
0012 player devices with hotplug and held-button release, 10-state
pruning, RetroAchievements/recorder stubs, resize through
`VdpRevoke`/`VdpResume`, shared context made current with no surface).
That fixes the base pad-identity/hotplug finding (4) and the base
resize/revoke shapes; the rest below stands at tip unless noted.
Deduped against PR #160: `test_yabasanshiro2.py` already filed that
this frontend is compiled by no test and listed its untested paths
(argv, XDG divergence from the def's BIOS/config paths, BIOS path
join/traversal, save/load-newest + auto-save, F2/F4/F6/F8 dispatch,
init ordering) — below are the concrete defects in those paths, not
the coverage gap re-raised. Config parsing/keymap/state-dir-name
semantics are `yaba_linux_config.h`'s and its host test's, cited only
where this file consumes them wrongly.

## Architecture verdict

The seam is right: one Linux-only SDL2 frontend in place of the
Android Java/JNI layer, the same patched core tree, settings parsing
factored into a pure header a host test compiles, the universal
hotkeys native (the def's close step sends F8, matching `exitGame`),
settings/saves under `$HOME/.config/yabasanshiro2` with the def
pinning `HOME=/storage`. Weaknesses are identity and failure honesty
at the joins: which pad, which state file, which BIOS/backup pair,
and whether GL/save/exit actually happened are taken on trust, and
several failures are reported only to stderr Nano never shows.

## Medium-high

### 1. Exit and hotkeys do not mean what the queue says

`onKey` ignores `ev.key.repeat` (main passes only `true`, `:448`), so
holding F2 re-saves on every repeat, holding F4 reloads repeatedly,
and holding F6 toggles fast-forward at the repeat rate. `exitGame`
only sets `g_quit` (`:251-255`): the rest of the queued events are
still drained, so an F2/F6 queued after F8 or `SDL_QUIT` still acts
(F6 re-enables the fast-forward `exitGame` just turned off), pads are
polled, and one more `YabauseExec()` runs after the auto-save — the
saved state is therefore not the state at exit, though backup RAM is
flushed after. A failed auto-save still quits, with the failure only
on stderr.

### 2. Save/load state identity is a second and a suffix

`saveState` names by whole seconds (`:240-242`): F2 twice in one
second, or F8 auto-save in the same second as a manual save,
silently overwrites the earlier state (at tip, pruning then keeps
the survivor as one of the 10). The 512-byte name buffer truncates a
long home/code path into a different file than `loadNewestState`
scans. Load takes any `*.yss` in the folder (`:268-282`) — another
game's copied state, a directory or symlink named `*.yss` (stat
follows, no regular-file check; tip's pruning lstats, load does
not) — newest by one-second `st_mtime`, ties broken by readdir
order, a future-dated or mtime-preserved file winning forever over
newer saves. The folder itself is the sanitised code, so codes
differing only in punctuation collide and every codeless disc shares
`unknown`. A failed load is stderr-only; whether the core leaves the
running game intact on a bad state is not checked here.

### 3. Filesystem helpers trust type, size and the other writer

`readFile` (`:113-122`) is unbounded and type-blind: a huge or FIFO
`yabasanshiro2.ini`/`keymap_v2.json` (both in user-writable
`/storage`) OOMs or blocks before SDL starts, and a mid-read error
returns true with a partial file. Worse, a read *failure* of the ini
is treated as empty (`:355-362`), completed to defaults and written
back over the existing file — an unreadable ini holding `bios=` is
replaced by defaults. `writeFile` uses a fixed `path + ".tmp"` with
no fsync of file or directory, so the "cut write never leaves half a
file" comment holds for process death, not power cut, and two
instances (nothing takes a single-instance lock; both also share
`memory.ram` and the states folder) interleave on the same tmp and
rename each other's writes. Rename also replaces a symlinked ini
rather than writing through it. `makeDirs` and `writeFileIfAbsent`
ignore every error and accept any existing type, so a file or FIFO
where a folder/keymap belongs fails later, elsewhere, silently:
`loadKeymap` ignores the write result entirely, and a keymap that
fails to parse midway keeps the slots parsed before the error while
the log claims "the default pad map is used" (`:196-205`); a slot
name SDL does not know silently reverts to its default.

### 4. Pads: enumeration order is player identity (base; fixed at tip)

At base the first two game controllers SDL enumerates at startup are
players 1 and 2 for the whole session (`:385-387`): no hotplug, a
pad joining or leaving mid-game is invisible, player order is
enumeration order, and `SDL_GameControllerOpen` failure pushes a
null pad that is then polled and closed as if present. Tip's 0012
work (padd player numbers, `updatePads` on device events, held
buttons released on close, open failure logged) addresses this;
what stands at tip is the input mapping itself: an axis mapped to a
digital slot only ever presses on its positive side (`padDown`
`> 8000`, `:210-214`), so a stick direction cannot be bound; the 3D
stick has no deadzone, so resting drift is a permanent input; both
players share the one keymap; `PerPadAdd`/`Per3DPadAdd` results are
unchecked before `PerSetKey` (`:226-237`); and `kSlotTargets` order
must match the header's slot enum by convention, with no static
assert tying them. There is no keyboard path to the Saturn pad at
all — no pad, no input, only hotkeys.

### 5. GL context failures are latched as success

`g_sub_ctx` creation is unchecked (`:380-381`), as are both
`SDL_GL_MakeCurrent` calls in main. At base `YuiRevokeOGLOnThisThread`
returns 0 when there is no shared context, telling the async
renderer it may draw with nothing current; at tip the fallback
(`MakeCurrent(window, nullptr)`) likewise returns 0, so a failed
shared context still reads as a successful revoke and the failure
surfaces only inside the core. `YuiSwapBuffers` records the wanted
swap interval whether or not `SDL_GL_SetSwapInterval` succeeded
(`:297-302`), and main ignores the initial `SetSwapInterval(1)`
result while `g_swap_interval` starts at 1 — if the panel refuses
vsync at startup, normal mode tears and is never retried because
want already equals the recorded value; a transient refusal when
fast-forward starts is likewise never retried until the next toggle.
`YuiGetShaderCachePath`'s static is initialised without synchrony
although the core may call it from the drawing thread.

### 6. BIOS, cartridge and shader are selected by string alone

A non-empty `bios=` other than exact `builtin` selects
`memory_filebios.ram` and `extend_backup = 0` (`:390-393,422`)
whether or not the named file exists — delete the BIOS file (or
miscase `Builtin`) and the game silently switches backup-RAM files,
orphaning its saves, before `YabauseInit` ever sees the missing
path. The join does not confine the name to `bios/` (`../` escapes;
the BIOS worker rewrites such values when it runs, a hand edit does
not get that pass). `cartpath` is always `dram32.ram` although
`cart=` accepts 0–16, so a backup-RAM or other cartridge type
shares the DRAM cartridge's file. `custom_shader` is handed to the
core unchecked and relative to the working directory, and
`filter=7` without a path (or a path without `filter=7`) fails
silently in the core.

## Medium

- **Home identity.** `configHome` accepts a relative
  `XDG_CONFIG_HOME`/`HOME` (the XDG spec says relative values are
  ignored), making settings cwd-relative; any XDG value at all
  diverges from the def/ButtonMapPaths/BIOS-worker hardcoded
  `/storage/.config/yabasanshiro2` (divergence filed in the
  test_yabasanshiro2 review; the relative case is new).
- **Argv and exit codes.** Extra arguments are ignored, the game
  path is not checked before the window opens, early returns after
  `SDL_Init`/window/context creation skip teardown, a failed
  `YabauseInit` skips `YabauseDeInit`/backup flush, and main returns
  0 however save/flush/deinit went — Nano cannot tell a clean exit
  from a failed one. `YabauseExec`'s return is ignored and there is
  no pacing or event wait in the loop, so a core that returns
  immediately (error, ejected disc) spins at full CPU polling pads.
- **Init choices with no config key.** `videoformattype` is hardcoded
  NTSC while `regionid` autodetects — either the core overrides it
  from the disc (dead setting) or PAL games run at NTSC timing;
  nothing in the tree says which. `m68kcoretype = M68KCORE_MUSASHI`
  is unconditional while `M68KCoreList` includes Musashi only
  `#ifdef HAVE_MUSASHI`; a build without it requests a core the list
  does not offer. SDL audio/game-controller subsystem failure is
  fatal although dummy sound/no-pad fallbacks exist in the core
  lists.
- **Window events.** Only `SDL_WINDOWEVENT_RESIZED` is handled, not
  `SIZE_CHANGED`, so a fullscreen/KMS mode change that SDL reports
  as the latter never reaches `VIDOGL.Resize`; every resize also
  turns fast-forward off without telling the player, and a 0×0
  drawable size is passed through as unsigned. At base Resize ran on
  the main thread against the async renderer's context; tip's
  `resizeCore` addresses the threading, not the event choice.
- **Signals.** No SIGTERM handling: the def's close is F8 with a 5 s
  grace, but a session kill after that, or any external SIGTERM,
  loses the backup-RAM flush and auto-save the F8 path exists to
  guarantee.

## Low

- `init.mpegpath = ""` where `biospath` uses nullptr for absent;
  `filter` is set both in the init struct and again via
  `VideoSetSetting`; `loadNewestState` is split across three
  anonymous namespaces for no reason; `SetOSDToggle` runs after every
  swap rather than on change.

## Checked and cleared

The frontend/core seam and shared settings header; state folder name
sanitised against disc-supplied codes; write-beside-then-rename
shape; pad transition tracking by slot position rather than raw
`PERPAD_*` values; analog conversions are in range at both ends
(trigger 0–255, stick 0–255 centred 128); def close key, HOME and
config paths match this file's defaults; tip's player assignment,
held-release and state pruning are the right shapes for finding 4
and the unbounded-states growth.

## Gaps

Static review only: file, config header, CMakeLists, emulator def
and hotkey/BIOS-worker call sites read at base, tip assessed by diff
through the relay (green resources, image build running, tiny jobs
only). Nothing built or run — no SDL/KMS window, core, disc, pad or
device — so core contracts (`YabauseExec` return, `PerPadAdd`
failure, load-state failure atomicity, NTSC-vs-region precedence,
async-render context expectations) are assessed from call sites and
comments, not observed. Whether two instances can actually be
launched through Nano is assessed from the def, which names no lock.
