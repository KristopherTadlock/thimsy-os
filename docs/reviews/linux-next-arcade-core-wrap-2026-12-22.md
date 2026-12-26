# Adversarial review: `tools/arcade-core-wrap/wrap.cpp`

Queue base `373eaef6` (478 lines). Byte-identical at linux-next tip
`3f3bc53d`; the only tip changes in the joins read here are comment
wording in `nano/NanoButtonMapArcade.h` and this tool's README, so all
findings stand at tip. Review only; no fixes.

This is the optional, **not shipped** MAME names wrapper (owner chose
overlay names only, 2026-12-02): installed under the core's file name,
it loads the unmodified core from `thimsy-real/` beside it, forwards
the 25 libretro calls, and after a game loads re-sends input
descriptors with the Button Map overlay's names from the shared
`NanoButtonMapArcade` table/layout code.

Evidence: full read at base; README, `build.sh`, `exports.map`, fake
core and host test read; shared arcade header and Nano caller joins
checked. Base extract built on the host: the shipped host test passes
**101 checks, 0 failed**. Additional fake-core/frontend probes
verified the subset/remapped/oversized descriptor lists, lifecycle
state, descriptor/profile updates, stale log callback, relative-path
load and FIFO cfg shapes below. No RetroArch, Android loader or device
run; the wrapper is not in the image.

Deduped against the `NanoButtonMapArcade.cpp`, arcade merge/inputs and
Button Map reviews: table/cfg parser defects, duplicate header keys,
`#soSize` parsing, many-to-one/compound cfg sequences and the
documented `names=fbneo:` limitation (65 shipped MAME rows; README
already says the wrapper would need to read `fbneo.tsv`) are cited
where relevant, not re-raised. This file is the wrapper's own
identity, lifecycle and descriptor handling.

## Verdict

The centre is right: one small forwarding core, no RetroArch/MAME
code, the same table and layout code Nano uses rather than a second
implementation, player 1's MAME cfg applied only to player 1, ports
past the game's player count left generic, and a copied descriptor
list whose strings the wrapper owns while RetroArch holds pointers.
The weaknesses are at the joins the host test's one well-behaved
frontend/core pair does not reach: "generic" is decided by descriptor
text alone, named state survives lifecycle boundaries it should not,
later core/option/cfg changes are overridden by the first list sent,
environment failure is recorded as success, and the real core is
identified by filename and size after it has already been loaded.

## Medium-high

### 1. "The generic list" is any subset of generic words, with no descriptor identity

`isGeneric` (`:245-253`) checks only that every copied description is
one of the 20 known strings. It does not check count, ports, devices,
indexes, ids, order or duplicates. Probe-verified:

- A core sending only `B`, `A`, `Start` — a core naming its own
  buttons with ordinary words — is treated as generic and overwritten
  with the game's names, contrary to the header promise that an
  upstream core that names buttons itself wins (`:29-31`).
- The same three words attached to remapped ids (`B` on id 8, `A` on
  id 0) are also renamed by id, so a changed MAME descriptor mapping
  with unchanged text gets confidently wrong names instead of being
  left alone.
- `copyList` stops at `kMaxDescriptors` (`:103`, `:237`) without
  recording truncation. A probe core sending 1,100 generic descriptors
  had its list replaced by the wrapper's 1,024-entry copy: descriptors
  past the cap are silently deleted from RetroArch's list, not merely
  left unnamed. A list with no terminator is likewise read up to the
  cap on trust, and each description string is copied unbounded.

The exact expected list (160 entries: 8 ports × the 20 known
port/device/index/id/text tuples, or a stated equivalent) is known;
identity should be that, and an over-cap list should refuse naming
rather than replace the core's list with a prefix.

### 2. Named state survives unload, special load, deinit and a fresh session

`g_named`, `g_base`, `g_sent`, `g_env` and `g_log` are process globals
(`:160-165`) that no lifecycle entry point resets:
`retro_unload_game` (`:473-475`) and `retro_deinit` (`:396-398`)
forward only, and `retro_load_game_special` (`:470-472`) forwards
without naming or clearing. Probe-verified with a fake core whose
special load succeeds:

- After `sf2` is named, a successful `retro_load_game_special` for
  other content leaves `Weak Punch` as RetroArch's list.
- Unloading the game leaves the names in place.
- After unload + deinit, a fresh `retro_set_environment` +
  `retro_init` in the same loaded wrapper receives two descriptor
  lists before any game loads: the core's generic list, then the
  previous game's names re-sent by `envTrampoline` (`:353-358`)
  because `g_named` is still true.

RetroArch normally closes and reopens the wrapper, which resets this
only if the library actually unloads; the file's own comments note the
real core may stay loaded across that cycle (`:35-37`), and nothing
here protects the wrapper's state if it stays loaded too (the host
test's unload check relies on `-fno-gnu-unique`, which the Android
build does not use). A failed `retro_load_game` after a named game
likewise leaves the previous names current.

### 3. Later descriptor, profile and cfg changes are overridden by the first list sent

Once named, every later core descriptor list is answered by re-sending
a copy of `g_sent` (`:353-358`), and every controller-port-device
change re-sends the same copy (`:424-429`). Nothing recomputes names
for the current game. Probe-verified:

- A core that sends its own named list (`Kick`/`Punch`) after the game
  has loaded — the upstream-names-itself case the design says should
  win — has it replaced by the wrapper's earlier list (three further
  descriptor calls: core list, trampoline re-send, port-change
  re-send; RetroArch ends with the full 160-entry named list).
- Toggling `mame_buttons_profiles` from disabled to enabled and then
  changing the port device leaves the profiles-off layout
  (`B=Weak Punch`, `Y=Strong Punch`) instead of the profiles-on one.

The same staleness applies to MAME cfg edits made in the core's own
menu during a game, and to a core list that changes shape with device
type: the re-send is the old list verbatim, not the new base list with
names applied. A core sending an empty list, or `NULL` data, to clear
descriptors is also not honoured as a state change: `NULL` passes
through without clearing `g_base`/`g_named` (`:350`), so a later port
change resurrects the names.

### 4. Environment failure is recorded as success, and the replaced list is freed anyway

`send` (`:256-262`) ignores the environment callback's return value,
then moves the previously sent list to `g_old` and resets it. If the
frontend rejects the new list, it still holds pointers into the old
list that has just been freed — the exact lifetime the `List` design
exists to protect (`:145-146`). `retro_load_game` then sets
`g_named = true` and logs success (`:454-457`) whether or not the
frontend took the list; if `g_env` is null, `send` does nothing and
the state still records named.

The mirror shapes exist on the way in: `envTrampoline` replaces
`g_base` before calling the frontend (`:351-352`), so a rejected core
list still becomes the base names are computed from. And
`retro_set_environment` (`:372-377`) never clears `g_log` when the new
callback provides no log interface — probe-verified: a second
environment without a log callback still receives log lines through
the first environment's callback — and with a null callback the core
is still given `envTrampoline`, so its environment calls return false
from a wrapper that was told there is no environment, while the stale
log callback is still used. A new environment also gets no replay of
the current list; it inherits whatever `g_named` says.

### 5. The real core is identified by filename and size, after loading it

`loadReal` (`:198-228`) derives the core from the wrapper's file name
and `dlopen`s `thimsy-real/<same name>` before any identity check;
the table's `#soSize` comparison happens later, in `namesFor`
(`:308-310`), after the core has already loaded the game. Size is the
whole check: the header's `#soSha256`/`#lockSha256` are never read, so
any same-size core under the right name gets MAME's names, and `stat`
follows symlinks without a regular-file check on a path that may have
been replaced since `dlopen` — the size checked is the file now at the
path, not the loaded object.

The path itself is spelling-deep. `dladdr`'s `dli_fname` is used as
given (`:200-203`): probe-verified, a wrapper `dlopen`ed as
`./mamearcade_libretro_android.so` and first called after a `chdir`
looks for `./thimsy-real/...` under the new working directory and
reports no core. A symlinked wrapper likewise looks beside the link,
not the target. `coreOf` accepts only the two exact suffixes
(`:184-190`), so a versioned or differently-cased core name forwards
to a real core but can never be named. And `std::call_once`
(`:230-233`) latches failure for the life of the loaded library: a
wrapper first called before `thimsy-real/` is installed, or against a
core missing one symbol, never retries even after the install is
fixed, unless the library truly unloads.

### 6. MAME cfg reading can hang the load

`readSmall` (`:270-287`) opens the cfg path with plain
`O_RDONLY | O_CLOEXEC` — no `O_NONBLOCK`, no `O_NOFOLLOW` — and only
then `fstat`s for a regular file. Probe-verified: a FIFO at
`<save>/mame/cfg/default.cfg` blocks `retro_load_game` indefinitely
(killed by timeout). The shared table reader in
`NanoButtonMapArcade.cpp` already opens `O_NOFOLLOW | O_NONBLOCK`
and checks regular-file; the cfg path, which is user-writable save
data, gets the weaker treatment. Related edges in the same function:
a file that grows between `fstat` and `read` is parsed truncated to
the old size, one that shrinks fails the whole cfg, and an `EINTR`
read (`r <= 0`, `:280`) abandons the cfg instead of retrying.

## Medium

### 7. No exception, thread or reentrancy boundary at the C ABI

Every entry point can throw across the libretro C interface:
`copyList`, `namesFor`, the map/string work in `retroPadNames` and the
list copies in the re-send paths all allocate, with no `try`/`catch`
anywhere in the file. An allocation failure after the core has
successfully loaded a game propagates out of `retro_load_game` into
the frontend instead of leaving the core's list alone — the failure
mode the design promises for every other naming problem. The globals
are likewise unguarded (`<mutex>` is included only for `once_flag`):
a core calling the environment callback from a worker thread while
the frontend loads a game or changes a port races `g_base`/`g_sent`/
`g_named`, and a frontend callback that reenters the wrapper during
`send` or `envTrampoline` mutates the state those functions are in
the middle of replacing.

### 8. Missing-core and symbol handling are all-or-nothing, with callback loss

All 25 symbols must resolve or the whole core is refused
(`:206-227`), including ones a frontend might tolerate missing;
`dlsym` on the handle also searches the core's dependencies, so a
symbol the core itself lacks can bind to a dependency's. When no core
is present, the five callback setters discard their callbacks
(`:378-392`) with no replay if a core later appears (compounded by
the latched `call_once` above), `retro_get_system_av_info` leaves the
caller's struct untouched (`:418-420`) where
`retro_get_system_info` carefully zeroes its fallback, and
`retro_get_region` reports NTSC (`:476`). Conversely, merely asking
for system info or setting a callback `dlopen`s the real core and
runs its constructors, so a frontend scanning cores loads MAME
through the wrapper even when it never runs it.

### 9. Naming coverage joins are narrower than "the same names the overlay shows"

- Only descriptors the core already sent are renamed (`:330-341`); a
  named pad or axis the core does not describe gets no descriptor.
  Joypad `index` is ignored, so a sub-device descriptor is renamed as
  the main pad, and `port` is assumed to be the player number.
  `game.players` of 0 or less still names port 0 (`:328`), and the
  device argument of `retro_set_controller_port_device` is ignored,
  so a port switched to keyboard/mouse keeps joypad names.
- Game identity is the content basename only (`arcadeKey`): in-memory
  content, playlists, folders and archive-member paths get no names,
  and a renamed ROM gets another set's names. `layoutFor` is always
  called with device 1 (`:312`), which is right for mamearcade
  profiles but means the `tableFor` support for fbneo/mame2003_plus
  can never work through this wrapper — their lists are not the MAME
  generic list, so they are left alone by accident rather than by
  design.
- A table lookup that fails as missing/malformed is logged as
  "<key> is not in <table>" (`:306`), and a game found before a
  malformed region of the table is named anyway; the header comment's
  "table missing or malformed" refusal (`:29-30`) is only as strong
  as the shared lookup's searched path (already filed there).
- Names are sent and logged even when no descriptor actually changed
  (a layout whose pads the core does not describe), because
  `retroPadNames` always contains Coin/Start.

### 10. Platform facts are baked into the supposedly shared wrapper

The default table directory is the Android path
`/system/etc/nano_xmb/buttonmap/arcade` (`:113-115`); the Linux build
the README describes needs a manual `-DTHIMSY_ARCADE_TABLE_DIR=` and
has no `build.sh` mode, and the generic list, profile option name and
cfg folder are MAME-on-RetroArch facts with no seam. That is
proportionate for an unshipped option, but it means the file as
committed is an Android MAME wrapper with a Linux filename suffix
recognised (`:185`), not yet the shared-core/platform-seam shape the
rest of the tree uses.

## Cleared

- Forwarding is exact: all 25 libretro functions, arguments and
  returns unchanged, verified by the host test's call counts; exports
  are only `retro_*` (`exports.map`, checked in `build.sh`).
- The centre naming path: profiles off/on layouts, clone sets, OutRun
  pedals/wheel, player-1 cfg remap not leaking to player 2, ports past
  the player count left generic, missing table / unknown game / wrong
  `#soSize` / initially-named core / refused game all leaving the
  core's list, and the run-ahead copy with no `thimsy-real/` loading
  no game while the first instance keeps its names.
- Descriptor ownership in the single-threaded happy path: copied
  strings, `finish()` re-pointing after a list copy, the replaced
  list held until the frontend call returns.
- Table identity checks that do exist: header `#core` must match the
  filename-derived core, `#soSize` must be non-zero and equal, cfg
  reads are size-capped and applied only when button positions are
  known.

## Gaps

Host probes only, against fake cores/frontends; no RetroArch run, so
whether RetroArch ever rejects a descriptor list, reuses a loaded
wrapper across sessions, calls environment callbacks off-thread, or
loads content through `retro_load_game_special` for MAME is assessed
from the libretro contract and the file's own comments, not observed.
Android loader behaviour for `dladdr` paths, unique-symbol unload
resistance and the run-ahead copy remains unchecked on device, as the
README already states. The rejected-send lifetime finding is by
construction from `send`; the ASan probe build did not report the
read of the freed list (allocations across the `dlopen` boundary were
not intercepted), so it is not claimed as sanitizer-verified.
