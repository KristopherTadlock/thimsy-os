# Adversarial review: `nano/test/unit/NanoDisplayTarget_test.cpp`

Queue base `373eaef6` (576 lines, 35 tests). At linux-next tip
`14b93135` the test and `NanoDisplayTarget.h` differ by one comment line
each (the DraStic removal) and `NanoDisplayTarget.cpp` is byte-identical;
all findings stand at tip. Review only; no fixes.

Evidence: full read of the test, `NanoDisplayTarget.h/.cpp`,
`NanoDisplayTargetSf.h` (how `Display` values are gathered),
`test_nano_units.py`'s `displaytarget` wiring, and the callers that
consume `Choice`/`secondScreen` (`NanoDockState.h`, `NanoMenu.cpp`,
`EmulatorPaths.cpp`, `nano_rescue.cpp`). Built from a base extract with
direct g++ under ASan/UBSan against the in-tree gtest stand-in:
**35/35 passed; 14 of 20 named subject mutations stayed green** (listed
in Gaps). Subject shapes the suite never presents were probe-verified
against the base extract. Deduped against the dual-screen, display and
monitor-mode reviews: nothing there files this suite's presentation
gaps; `NanoDisplayTarget.cpp` itself is still in the queue and is read
here only to map presentation.

## Verdict

A strong scenario suite over a pure decision core: monitor takeover and
the pre-swap moment, the two-panel port rule, mirror keeping the panel
in both list orders, dual screen beside the monitor and swapped (panel
main, monitor second), waiting for a blanked panel (`blankSecond`), the
pad-never-drives-the-second-screen rule, touch routing in both
arrangements, the CPU Quick Menu following Nano's UI and never landing
on a blanked stack, the settled-size rule for the second surface, and
the dock-removed-while-asleep ghost in docked, dual and swapped forms.
`isMonitor`/`isGhostMonitor` are pinned term by term. The weaknesses
are the usual ones for this queue, in sharper form: the cross-process
constants are self-oracles or unasserted, several decision branches are
deletable green because the one input shape that discriminates them is
never presented, the harness name-pins under half the tests, and the
fixture's one spelling per surface (well-formed stacks, one monitor,
distinct ports/ids, `choose()` output fed to every consumer) leaves
order, multiplicity and hand-built-state behaviour unpinned.

## Medium-high

### 1. The cross-process constants are self-oracles or never asserted

`kBlankLayerStack` is the value SurfaceFlinger/DisplayManager use for a
blanked display (`UINT32_MAX`); the fixture builds every blanked
display by assigning the constant itself, and no case asserts its
value — changing it to 999999 stays green (mutation-verified), while
the real blank stack would then read as an ordinary stack everywhere.
`kPanelNoticeProp` (`sys.gammaos.display.panel_notice`, read by
system_server's `GammaosScreenArrangement`) and `kArrangedProp`
(`sys.gammaos.display.arranged`, published by LogicalDisplayMapper and
by Linux's Display) are never asserted at all: a typo in either stays
green (mutation-verified), and the failure mode is silent — the panel
is never asked for, or a launch never waits. `kDockGhostProp` is pinned
as a literal in the last test, which is exactly the pattern the other
two lack. `kArrangeWaitMs` is asserted only `>= 2000`: 30000 — a launch
held for half a minute — stays green (mutation-verified), as does
exactly 2000 against the documented 3 s.

### 2. Discriminating input shapes are never presented, so branches are deletable green

- `panelForNotice`: 8 of 32 input combinations. The both-true case
  (`panelsOff && asked` — the arrangement-lag state the header
  describes, asked while the panel is still off) is never presented, so
  rewriting `(panelsOff || asked)` as xor stays green
  (mutation-verified): Nano would stop asking exactly while
  system_server is still arranging.
- `secondScreen`/`rescuePlace`: the `c.second < 0` guard in both is
  deletable green (mutation-verified). The shape that discriminates it
  — two panels plus a monitor, panel main, dual mode, where `choose`
  sets both `second` (the other panel) and `secondMonitor`
  (probe-verified) — is never presented; `secondScreen` there returns
  -1 and the CPU menu stays off the monitor, pinned neither way.
- `secondSurfaceStale`: the settled check is presented with both
  dimensions matching or both differing; a seen size matching in one
  dimension only (2560x1080 against a shown 2560x1440) is never
  presented, so weakening `&&` to `||` stays green (mutation-verified)
  — the surface would be remade at a size seen once, the dualcrash52
  shape the rule exists to prevent.
- `ghostNamed`: `"0"` naming id 0 is never presented, so requiring
  `v != 0` stays green (mutation-verified); leading zeros (`"0012"`,
  accepted), trailing space/newline, `+12`, and the exact
  `UINT64_MAX` / `UINT64_MAX+1` boundary are likewise unpresented (the
  overflow case given is 23 digits).
- `arrangedAsAsked`: `nullptr` mode and `nullptr` arranged are never
  presented, so deleting either nullptr guard stays green
  (mutation-verified) — a crash the suite cannot see. Mode/arranged
  spellings are one dialect: `"Dual"`, `" dual"`, a garbage arranged
  value, and unknown-mode-without-ask against `"mirror"` are
  unpresented (probe: all read as not-arranged / docked).
- `touchRoute`: the contradictory combination (monitor target and
  `secondIsMonitor`) is never presented, so dropping the
  `!targetMonitor` term stays green (mutation-verified).
- `choose`: a second monitor is never presented, so `secondMonitor`
  last-wins stays green (mutation-verified); nor are two monitors with
  no panel, a monitor alone on a non-zero/blank/no-state stack, or
  duplicate layer-stack-0 panels.

### 3. The harness name-pins 16 of 35 tests, with no count floor

`test_nano_units.py` asserts 16 test names across four methods
(`test_display_target` 5, surface 1, swapped 3, dock-removed 7);
`build_and_run` checks only `\d+ tests, 0 failed`. Deleting the other
19 — mirror, pad rule, touch route, CPU-menu placement, `isMonitor`,
`ghostNamed`, screens-off, the basic takeover/port cases — stays green
in CI. The whole program also skips where g++ is missing, with no floor
pinning that it ran. (The subject is additionally built into the
`dockstate` program, but that asserts DockState names, not these.)

## Medium

### 4. `choose` presentation is one spelling per surface

Displays always have distinct ids, distinct ports, and a stack that is
0, a small positive, blank, or absent-with-stack-0 (the fixture cannot
express no-state with a stale non-zero stack, and no case hand-builds
one). `primaryPort` is only 0, 1 or 2 — never negative (reachable:
`sfChoose` `atoi`s the property), never naming a blanked or no-state
panel. Probe-verified unpresented behaviour: a blanked or no-state
second panel is returned as `second` by the panel-target path (that
loop checks neither `hasLayerStack`, blank, nor ghost — unlike the
dual-monitor branch, which carefully reports `blankSecond`), so a
second screen can be named on a panel showing nothing; a primary port
naming a blanked panel makes it the target over the panel showing
stack 0, with `shown` still true; in dual mode with the monitor main,
a blanked first panel yields `blankSecond` and no `second` even when
the other panel is on (list order decides; only a primary port naming
the lit panel rescues it); the ghost fallback's primary-port
preference among two lit panels is unpresented. `Choice` fields are
asserted selectively — `shown`, `ghost`, `blankSecond`,
`secondMonitor` and `monitor` are each checked in a few cases and
unasserted in the rest, so spurious values in the unasserted
configurations are green. List order is varied only for mirror and
ghost-first; dual, swapped and two-panel cases run in one order.

### 5. Consumers are only ever fed `choose()` output

`secondScreen` and `rescuePlace` never receive a hand-built `Choice`:
out-of-range `target`/`second`/`secondMonitor`, a `second` naming a
monitor or a ghost, a no-state second (probe: falls through to the
target), and `secondScreen`'s `monitor` flag when the index is -1 are
all unpresented. `rescuePlace`'s keep cases assert `keep` (and
`display` only for no displays): setting `display = target` on the
keep path stays green (mutation-verified), and `placedStack` is only
ever 0 or blank, never a real non-zero stack. The ghost-only list is
presented to `choose` (target 0, codified) but never composed with
`rescuePlace`, which probe-verifiably places the CPU menu on the gone
monitor's stack 0 — pinned neither way. One assertion is weaker than
its comment: the blanked-second-monitor CPU-menu case asserts
`EXPECT_NE(1, p.display)`, which -1/keep would also satisfy.

### 6. The gathering layer and property parsing are outside the suite

Everything here starts from hand-built `Display` values. How
`sfDisplays` maps SurfaceFlinger state onto them — unknown static info
reading as internal, the connector/EDID/two-panels inputs to
`isMonitor`/`isGhostMonitor` as gathered, ghost-by-property requiring
`external`, port from the physical id — is unpresented here
(`NanoDisplayTargetSf.h` is still in the queue), as are `sfChoose`'s
property spellings (`atoi` port, exact `"dual"` mode; `"Dual"` reads as
docked). The pure functions are well pinned; whether production ever
feeds them the shapes the fixtures use is not established by this
suite. `uiOnPanel` likewise presents ~9 of 32 `UiState` combinations
(media alone touch-only, all-flags, and pad-driven media are among the
missing; the media-before-overGame mutation does go red).

## Cleared

Monitor takeover, pre-swap, mirror in both orders with the panel kept
as target, two-panel port rule and second screen, dual beside the
monitor, swapped panel-main with `secondMonitor`, blanked-panel
waiting via `blankSecond`, pad-never-drives-second-screen, touch
routing in both arrangements including the default-flag equivalence
loop, CPU menu on the showing screen / with Nano's UI / never blanked,
settled-size surface rule including rotation and unknown sizes, ghost
monitor in dual/docked/swapped/two-panel forms and never as CPU-menu
target beside a panel, `isMonitor`/`isGhostMonitor` term by term,
`ghostNamed` malformed shapes, dock-notice ask basics, arrangement
wait basics. Mutations that went red: media-before-overGame in
`uiOnPanel`, display0 first-wins (dropping the panel preference),
`blankSecond` never set, ghost flag never set, `isMonitor` without
the connector term, `shown` always true.

## Gaps

Built and run from a base extract with direct g++ under ASan/UBSan,
not through `test_nano_units.py`/CI or Soong (the harness was read, not
run; CI g++ presence not verified). Twenty named mutations:
kBlankLayerStack value, both prop-name typos, kArrangeWaitMs 30000,
panelForNotice xor, both `second < 0` guard deletions,
secondSurfaceStale seen-OR, ghostNamed v!=0, both arrangedAsAsked
nullptr-guard deletions, touchRoute `!targetMonitor` deletion,
secondMonitor last-wins and rescuePlace keep-display stayed green;
the six listed under Cleared went red. No device, SurfaceFlinger or
system_server run; gathered `Display` shapes and Java-side prop names
assessed from `NanoDisplayTargetSf.h` and header comments. Extract
cleaned up.
