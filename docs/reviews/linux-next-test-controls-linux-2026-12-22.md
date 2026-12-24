# Adversarial review: `tools/nano-tree/tests/test_controls_linux.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (501 lines, 18 tests).
At current linux-next tip `3f3bc53d` the file is 490 lines
(+118/−129: the padmerge56/player-slots merge, OA-85/OA-86 — 16
players, one plan, players table). The phys pin there is exact
string including `== 0` (finding 4's inversion is fixed at tip);
the player-case checker was rewritten weaker (no lowest-free, no
change-list application, steps floor 150, numbers capped at a
literal 16 with `max_players` tied to the header), which
supersedes the assign-cap note below and strengthens finding 6's
coverage point. Everything else stands at tip: the fragment,
reads, written-once, menu/rumble, parser and skip shapes are
unchanged there (tip adds a basename exemption — any `PadSlots.h`
anywhere is skipped by the written-once scan — and two more
unguarded reads, `NanoSlots.h` and the players table).

Deduped against PR #160: the padd `io_test` review (dropping a watched
prefix is caught by `padd_protocol.h`'s `allHeard` static_assert, not
by a suite like this one — cited, not re-raised), the
`NanoMenuSettingsTree` review (External Controllers page staleness
and labels are that file's behaviour; here only what this suite pins
about the page), the router-lease test review (`interceptChanged`
ordering), and the shared-cases test review (the C++ consumers of
`players/cases.json`; here only the Python property checker over the
same fixture).

Evidence: the suite run from a base extract of its subjects
(`libthimsy/include`, padd `src`, `nano/platform/linux`, the merge
headers, menus and `cases.json`): **18/18 passed**. A combined run
of eight disjoint subject mutations also passed 18/18 (orphan
fragment, dropped `mode_quick_settings` setting, duplicate setting,
concatenated copy, inverted phys check, dead menu-view call, dead
settings tick, indirect rumble stop — each below). Parser and skip
shapes probe-verified against the same extract. No device, padd,
Nano or menu run; whether the menus/rows behave as the text suggests
is assessed from the sources, not observed.

## Verdict

The centre is right and the idea is the right one: the names both
sides compile from one header are left to the compiler, and this
file checks exactly the joins a compiler cannot — the Android-shared
headers' copies (`NanoAbxy.h` phys prefix, `NanoPadMerge.h` merge
key and player cap, `NanoRumbleRoute.h` vibration key), settings
table against padd's reads and watched keys both ways, the contract
written once, both menus opening one External Controllers view, and
the shared player cases checked as properties of the owner's rule
rather than by a second copy of the algorithm (106 steps, floor
100). The weaknesses are identity and reachability: at every join
the match is text — a name mentioned, a literal spelled one way, a
call present in a function body — so the suite can stay green while
the thing it names is disconnected, inverted, or never compiled in.

## Medium-high

### 1. A fragment the header never includes joins the contract; a listed one is only mentioned

`padd_fragments()` (`:82-96`) reads every `*.inc` in
`padd_settings.d/` except `fragments.inc`, in name order. The header
takes in only the seven names `fragments.inc` lists, each by
`__has_include`. The two sets are never compared:

- An eighth fragment (`orphan.inc`, a new package's file before
  REG-BUILD adds its line, or a renamed one whose old line was
  removed) is counted by this suite — its keys join the constants,
  its settings join `kPaddSettings`, its watches join
  `kWatchedKeys` — while no build ever sees it. Probe: an orphan
  fragment declaring `persist.gammaos.gamepad.orphan` as a setting,
  with the name mentioned only in a padd comment, passed 18/18.
  The suite then certifies a Settings row Linux does not support
  (the row is driven by the compiled table) and a watch padd does
  not have.
- The other way, `test_the_header_takes_the_fragments_in_three_times`
  (`:172-178`) checks substrings: three occurrences of the include
  line in the header, and each `__has_include(".../<name>.inc")`
  string in `fragments.inc`. A commented-out include line counts
  the same; the `#include` under each `__has_include` is never
  checked, nor that the seven names are the files on disk
  (`display.inc` is listed and absent at base — legitimately, by
  `__has_include` — but a deleted `xform.inc` would look identical
  to this test while its 18 settings silently left the compiled
  table; the Python side would agree, because the file is gone
  from both readings, and only the floor in finding 6 would notice
  if the table fell under 10).
- Order also differs (Python: alphabetical; header:
  `fragments.inc` order) and duplicates are invisible to the
  suite: a second `THIMSY_PADD_SETTING(kSwapKey)` passed 18/18 in
  the combined run. The header's `allDistinct` static_asserts
  catch that one if anything compiles the header — but this suite
  is the one that claims the table's shape, and it models the table
  as a list it never checks for duplicates, order, or the sorted
  base list the header documents.

### 2. "padd reads it" is "the name appears in padd's text"

`test_padd_reads_every_setting_the_table_holds` (`:206-211`)
searches the concatenated padd sources for `\b<name>\b`. A mention
in a comment, a string, dead code, an `#if 0` block, a write, or
the replay harness (`core/Replay.cpp` writes `kSwapKey` for its
scripted store) satisfies it exactly as a store read does. The
orphan-fragment probe above relied on this: comment-only mention,
green. So a setting whose read is deleted from padd — the precise
regression the test's comment names ("a Settings row that does
nothing") — stays green as long as any file still spells the
constant, and the constant's own declaration is in the header the
suite does not scan, so even deleting every use but one comment
passes.

The reverse direction has the mirror shape. `named` (`:218`) is
every header constant whose value starts with a controls prefix,
whether or not padd references it: a Nano-only or future key
declared in the header must join `kPaddSettings` or
`DELIBERATELY_UNSUPPORTED` even if padd never reads it, while a
key padd reads under a different prefix is out of scope by
construction — `CONTROLS_KEYS`' one entry,
`persist.gammaos.nano.mode_quick_settings`, is never asserted to
be in the table at all. Deleting its `THIMSY_PADD_SETTING` line
from `chords.inc` (padd still reads it, the Toolbox row then
unsupported on Linux) passed 18/18 in the combined run. The same
holds for any `persist.gammaos.nano.*` / `sys.thimsy.*` setting a
package adds: heard and read, but no row, and nothing here notices
unless someone remembers to add it to `CONTROLS_KEYS` — which then
still would not be checked.

### 3. The contract written once, in one spelling, in two directories

`test_the_contract_is_written_once` (`:235-245`) compares whole
string literals from `nanotree.ratchets.lex` against the constant
values, over `*.h`/`*.cpp` under padd `src` and
`nano/platform/linux` (minus its top-level `tests`). What slips:

- Concatenation and construction: `"persist.gammaos.gamepad."
  "abxy_swap"` in a new Nano-Linux file passed 18/18; a prefix
  literal plus a suffix, an escaped spelling (`\x70ersist...`,
  which `lex` returns undecoded), or `kPlayerKeyPrefix`-style
  prefix-plus-number (`"sys.thimsy.padd.player.1"`) are likewise
  not the value, so not copies. The written-out check in
  `test_padd_reads_no_controls_key_the_table_lacks` exempts any
  literal ending in `.` outright (`:220-221`), which is exactly
  the first half of such a construction.
- Unscanned files: `.inc` is not in `sources()`' extensions
  (`:140`), so the 21 `settings.d`/`controlkeys.d` fragments
  under `nano/platform/linux` and padd's `core/InputCodes.inc`
  are never read — a key spelled out in a settings fragment, the
  likeliest place for a row to name one, is invisible. Nano's
  shared headers are out of scope too, by design for the three
  checked copies, but `NanoPadTransform.h` names the xform keys
  again (its own comment in `xform.inc` says padd's `Xform.cpp`
  checks each against it) and nothing here ties that set to the
  fragment's.
- Identity by value alone: `values = {v: k ...}` (`:238`)
  collapses two constants with one value to the last, and generic
  values (`kDockWakeVerb = "wake"`, `kTapKeyRequest = "key "`,
  `kTapActionRequest = "action "`) make any innocent literal with
  that text a reported copy of the contract, while the
  `NANOS_OWN` exemption is by constant name — a second constant
  with a `NANOS_OWN` value under another name is not exempt, and
  a renamed one silently loses its exemption.

### 4. Menu and rumble pins are presence, not reachability

The External Controllers tests (`:291-344`) regex for bindings,
row strings and helper calls in function bodies extracted by
first-`\n}`; the rumble test (`:475-485`) bans five substrings in
`interceptChanged`'s body, extracted the same way. In the combined
run, `if (false)` around the `buildExtPadsSubmenu` call in the
`QA_EXT_PADS_MENU` case and around `settingsExtPadsTick();` in the
render tick both passed, as did an indirect `quietMenu()` call
from `interceptChanged` (the stop itself one function away, under
any name not containing the five banned substrings — `ff->stop()`
or `stop_all` would do as well). The same shape throughout:
`extPadsListRows()`/`extPadPickerRows()` present in a body, not
their results used; `nanoplat::get().pads` anywhere in the PS3
menu file; the Merge Controllers binding is the first regex match,
with no count on the PS3 side (the tree side counts one row,
`:335`); the quick/settings sections not containing the literal
`"Merge Controllers"` says nothing about a row added through a
helper or a translated label. Body extraction by first closing
brace at column 0 also means a reformat, or a nested block ending
at that indent, silently shrinks what is checked rather than
failing.

The phys-prefix pin is the same shape in miniature:
`test_phys_prefix` (`:193-201`) checks the first
`strncmp(phys, "...", N)` in `NanoAbxy.h` has the right prefix and
length, and that the `gammapad-virtual` strcmp text exists. It
does not check the comparison's sense or the `||` joining them:
inverting `== 0` to `!= 0` — every real pad counted as padd's,
padd's own not — passed 18/18 (fixed at tip, where the pin is the
whole `strncmp(...) == 0` string). `test_nanos_table_is_the_headers`
(`:203-204`) is likewise one substring: the alias line in a comment
satisfies it, and nothing checks `Settings.cpp` actually supports
rows from the table (its `isPaddSetting` wrapper and key list are
separate lines this suite never reads).

### 5. The parsers read one dialect, and misread others silently

`protocol()`, `padd_fragments()` and `constant()` are regexes over
text the compiler reads differently (probe-verified):

- A commented-out constant is a constant:
  `// inline constexpr const char* kFake = "persist...";` joins
  `consts` and then fails the named-key check for a key that does
  not exist. A commented table entry becomes a bogus value
  (`"// kA"`), an unknown identifier in a table becomes its own
  spelling as a value (`kMissing` → `"kMissing"`, which in
  `kWatchedKeys` is a watch that hears nothing and in
  `kPaddSettings` is caught only by the prefix check), and a
  string containing a comma splits into two table entries.
  Duplicate constant definitions resolve last-wins; `constant()`
  takes the first match, commented or in `#if 0`, over the real
  one — so the merge key, player cap, vibration key and tap base
  are each whichever spelling appears first in the file.
- Fragments: `//` stripping is not comment-aware, so a value
  containing `//` truncates the line and the key vanishes;
  a `/* THIMSY_PADD_SETTING(kBlock) */` block comment counts as a
  setting; `THIMSY_PADD_SETTING (kSpaced)` — valid C++ — is
  missed, so the compiled table gains a setting the Python table
  lacks and the reads/watched checks run on the smaller table.
  Escaped quotes in values, multi-line macro invocations with the
  value on the next line in a `KEY` (the regex's `\s*` covers
  some, `[^"]*` the rest), and constants declared in any form
  other than the one `inline constexpr const char*` spelling
  (`constexpr auto`, `string_view`, an alias) are all invisible
  or misread the same way: the suite's model of the header and
  the header drift, and the checks certify the model.

### 6. Skip shape and floors: the contract can shrink to nothing green

`ControlsContract` skips whole (8 tests) if any of four files is
missing, including `core/Chords.cpp`, which no test reads directly
(it is only part of the padd source scan). Probe: renaming
`Settings.cpp` gave `OK (skipped=8)` — the phys prefix, both
directions of the settings table, watched keys, written-once and
tap keys all unrun, suite green, no floor anywhere on how much
ran. `MergeControllers` guards on three files but reads four more
unguarded (`NanoRumbleRoute.h`, `NanoMenuPS3Menu.cpp`,
`NanoMenuSettingsTree.cpp`, `NanoMenuSettingsRender.cpp`), and
`RumbleUnderTheMenu` has no guard at all, so a partial tree errors
there instead of skipping — the two failure shapes side by side.

Floors are thin where they exist: `kPaddSettings` at least 10
(actual 39) is the only size check on the contract — deleting
every fragment setting and half the base list passes it;
`kWatchedKeys` (19) and the constants (87) have none; the player
cases floor is steps ≥ 100 (actual 106) with no case count and no
branch coverage, so deleting whole cases (assign-refused is 5
steps, merge-on 4) stays green while the remaining steps clear
100; `merge_on` has no floor at all, an empty list passes, and its
checker (`:466-472`) is a hand copy of `boolValue`'s table with
default-true — the one place the file does duplicate the algorithm
it elsewhere avoids, so a value the header parses differently
(case variants, `"2"`) is certified against the copy, not the
header, and `old_value` (the retired key) is ignored entirely.

## Medium

- **Tap keys**: `test_tap_keys_stay_clear_of_real_descriptors`
  (`:247-252`) reads `kTapKeyBase` and checks it against 1024 and
  900, both hand-copied: `FdState`'s table size and the
  `base - player` derivation (players 1..63, clamped in
  `tapKey`) are never read, so the table shrinking, or `tapKey`
  becoming `base + player`, leaves this green. The 63 is also
  unconnected to `kMaxPublishedPlayers` (8) it is compared
  against nowhere.
- **Assign cap is a literal**: the player-case checker caps
  reassignment at 8 (`:423`) rather than at the `kMaxPlayers` it
  elsewhere ties to `kMaxPublishedPlayers`; raising both headers
  to 16 (or lowering to 4) leaves the fixture's rule certified
  against 8. Arrival numbers are rightly unbounded (the fixture's
  last case goes to 9), but nothing distinguishes that from a
  case assigning 99 by arrival error beyond the lowest-free check
  when `want` is non-empty.
- **Merge-on/arrive/leave no-ops**: a `merge` step that does not
  change the state, an arrival of a known id, and a leave of an
  unknown id fall through to the general checks only (`:395-403`);
  they are held by `check_changes` and the order check, which is
  enough for the current fixture's one such case, but `moved` is
  never asserted empty for them, so a no-op step whose `want`
  encodes a consistent renumbering would pass as the owner's rule.
- **`sources()` skip is by relative path**: `skip_dirs=("test",
  "tests")` over `nano/` skips `nano/test` but not
  `nano/platform/linux/tests` (73 test files included in the
  retired-key scan, probe-verified) — a retired key spelled in a
  Linux test fixture fails the suite, while one in `nano/test`
  does not; and symlinked directories are not walked at all.
  Reading is strict UTF-8, so one non-UTF-8 `.h` under either tree
  errors the class rather than being reported.
- **Watched means table math**: `watched()` re-implements
  `heardThrough`/`isWatched` in Python and checks the tables
  against each other; nothing checks padd's loop actually
  subscribes through `kWatchedKeys`/`isWatched` (today
  `io/Control.cpp` and `core/Replay.cpp` each walk the table
  themselves), nor that a prefix watch does not also wake padd for
  its own writes under that prefix beyond the two names checked
  (`kPadsKey`/`kMergedKey`, `:281-283` — `kAssignKey`'s neighbours
  under `sys.thimsy.padd.` are not).
- **Header parse completeness**: `test_the_header_parses`
  (`:184-191`) names five constants and the SDL path composition
  as string equality; the rest of the header's contract — tap
  record codes, `kValueMax`, pads/assign value formats — is
  outside this file (other suites may cover them; nothing here
  would notice a constant changing form and dropping out of
  `consts`, since only referenced names are looked up).

## Cleared

- The settings table both ways at the centre: every table key's
  name in padd, every controls-prefix constant and written literal
  in the table, every setting heard, stage pid and intercept
  heard, assign heard and pads/merged not — exact at base
  (39 settings, 19 watched, 87 constants, no duplicate values).
- The player-case property checker itself: order, player 1
  composition, uniqueness, lowest-free arrival, no promotion,
  swap semantics, merge off/on movement, and `check_changes`'
  give-up-before-take ordering with no number held twice — a
  genuinely strong reading of the fixture, and the fixture covers
  the awkward cases (known/unknown ids, merge-on-while-on, past
  the published cap).
- Retired merge keys and display-mode independence are checked
  over both trees, not just the constants.
- Fragment lines in the one dialect the tree uses, including the
  comment line in the synthetic case, parse exactly; the header's
  three inclusions are present at base.
