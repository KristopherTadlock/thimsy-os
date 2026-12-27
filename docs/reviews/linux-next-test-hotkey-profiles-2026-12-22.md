# Adversarial review: `linux/tests/test_hotkey_profiles.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (483 lines, 36 tests). At current
linux-next tip `3f3bc53d` the file is 613 lines: OA-86 player-binding
rules and a launch-roots test are added, and the subject tool
(`linux/tools/hotkey_profiles.py`) is unchanged. None of the findings
below is addressed by that delta. Deduped against PR #160: the
`HotkeyRouter.cpp`, `hotkey_router_test.cpp`, `NanoHotkeys.cpp` and
`test_controls_linux.py` reviews filed the consumer-side parsing,
delivery and contract-text shapes; those are cited where this file is
the missing presentation, not re-raised. Below is what these 36 tests
pin.

Evidence: base extract (the test, the tool, `mods/hotkeys`,
`mods/emulators`, the Flycast/PPSSPP/RetroArch/Joey64/YabaSanshiro/
SeedlessDS subjects it reads, the packaging files) run here:
**36/36 passed**. A combined run of **13 disjoint shipped-file and
packaging mutations also passed 36/36** (named in findings 1, 3, 4
and 6). Tool shapes the fixture never presents were probe-run against
the same extract. No image build, Buildroot package build, device,
padd or Nano run.

## Architecture verdict

The centre is right and unusually well aimed at the joins: every Linux
definition is served or falls to the one fallback, only profiles with
a Linux file ship, no Android provision path or shared Dual Screen
state leaks through the merge, the sharp-bilinear once-rules are tied
to Android's rule and to the file each Linux frontend actually reads,
SeedlessDS's shared rules move whole into its config home with no
copied rule in the overlay, the merge refusals (unknown member,
driverless action, non-list definitions, id/filename mismatch,
provision_paths escapes, menu_row's four shapes, a definition served
twice) are each presented, Flycast's shipped mapping, Nano's binds and
the profile's keys are tied three ways, and the packaging chain
(build.sh archive, package tool run, fragment enable, Android never
reading `linux/`) is named end to end. The weaknesses are identity and
reachability: several pins are presence or prefix where the consumer
matches exactly, whole shipped action/provision values are unpinned
outside the profiles the file happens to spell out, the tool's
validation is presented in one dialect per family, and the packaging
pins are substrings that survive being commented out, swapped or
bypassed in another spelling.

## Medium-high

### 1. A definition claim can be dead or bogus and still ship

`test_a_definition_is_served_once` presents two profiles listing the
same definition. It does not present a profile listing a definition
that another profile serves by its implicit id: padd's
`forDefinition` tries `find(definition)` (the profile id) before any
`definitions` list (`HotkeyRouter.cpp`), and the tool's served map
only records listed definitions. Adding `"fallback"` and
`"mupen64plus-fz"` (neither lists itself) plus `"bogus-def"` to
ScummVM's definitions passed the whole suite: the first two claims are
unreachable, the third names no definition at all, and
`test_every_linux_definition_has_a_profile` only checks the forward
direction (each real definition is served), never that every claim
resolves. The tool does not help: `build(..., emulators_dir)` only
consults the definitions folder for `provision_paths` homes, so a
bogus definition passes even with `--emulators` (probe-verified), and
the package build does not pass `--emulators` at all
(`thimsy-hotkeys.mk`), a fact the packaging pin cannot see (finding
6).

### 2. Provision identity is a prefix, not a clean path in the right home

`test_no_android_provision_ships` checks each rule's file starts with
`/storage/.config/` (Joey64's root excepted). A Flycast rule on
`/storage/.config/flycast/../../etc/flycast/SDL_Keyboard.cfg` passed:
the prefix holds, the path leaves the config home, and Nano's
provisioner follows it. The same run gave Drastic a rule writing
RetroArch's `retroarch.cfg` and an integer `name`; both passed,
because outside the profiles spelled out field by field (PPSSPP,
RetroArch, Joey64, YabaSanshiro, SeedlessDS) nothing ties a rule to
its own emulator's config home, and `name`/`note` types are never
presented to the tool (probe: `name: 123`, `name: ""` and a dict
`note` all merge cleanly; padd and Nano read `name` as a string with
the id as fallback, so the menu row silently renames). The
`requires` pin is likewise a prefix: the file must start with the
shipped shaders folder, but `contains` is pinned only in the exact
dicts of the three sharp-bilinear tests, and a `requires` of the
wrong shape crashes the leak test with `TypeError` instead of failing
as an assertion. The leak blob itself is substring identity:
`${sdcard}`, `ExternalDisplay`, `stickClicks` and friends are caught
only in that spelling, which is the consumer's spelling today, but a
rule assembled from parts (`/data/` + `data/…` in two values) is
invisible to it.

### 3. Whole shipped values are unpinned outside the spelled-out profiles

Every action needs a driver, and that is all most actions get:
setting every fallback action's driver to `"bogus"` passed, so the
profile every unlisted game falls to can lose its quit and its
deliberate `none`s without a failure. PPSSPP's controls rule is
pinned by file list and template absence only: changing its
`Save State` bind to `9-999` passed. RetroArch's add rule is pinned
by file, `mkdir` and a template starting with `#`: changing
`input_save_state` to `f9` passed, and YabaSanshiro's template gained
a second line (`filter = 0`) under its `#` first line and passed,
seeding the ini the once-rule then edits. Flycast is tied three ways
for the binds that exist, but Nano's rule is checked as a subset:
dropping the fast-forward bind from `binds` passed (a user's own
mapping then never gets it, while the shipped `/etc` mapping still
does), and adding `mods: ["ALT"]` to the shared save action passed,
because the tie-out compares key names through the hand-copied
`SDL_SCANCODE` table and never looks at driver or modifiers. Mupen64Plus
is exact but self-oracled: its defaults are a comment citing
mupen64plus-core, tied to nothing in the tree. The sharp-bilinear
tests compare Linux's rule to Android's except for the file, so a
change made to both together is invisible by construction; that is
the intended single source, but the values themselves (filter `7`,
`PostShader1`) rest on it.

### 4. The merge fixture presents one dialect per validation family

`test_bad_files_are_refused` presents four shapes. Probe-verified
shapes that merge cleanly and are never presented: a shared profile
carrying unknown members or a stale `definitions` list (both carried
into the Linux output whole; `definitions: []` in the Linux file
cannot clear the shared list, because empty means absent), a shared
action with no driver, a Linux action with an integer driver or an
unknown action name, a provision list containing a string, and an
empty provision list silently meaning no provision. The refusals that
exist are asserted as any `hp.Error`, so which check fired is
unpinned outside `menu_row`. `provision_paths` is better covered, but
the overlapping-folder rule (longest prefix wins, either dict order),
a moved file that becomes unclean (`/data/app/../secret.ini`, refused
by the tool), a destination of exactly `/storage/.config/`, a rule
with no `file`, and the multi-definition home check (`any` home, so a
destination under one served definition's home passes for a profile
serving two) are all unpresented; a rule whose `file` is not a string,
or a rule that is not an object, crashes the tool with
`AttributeError` instead of its `Error`, which no test distinguishes.
`config_homes`' own refusals (missing definition, no `config.home`)
are never presented, and duplicate definitions within one profile
are refused with the misleading "already served by" itself, also
unpresented.

### 5. Empty, missing and stale are success shapes

`main` is presented only succeeding on the shipped files, twice with
`--check` and once writing to a fresh directory whose listing is
compared. Probe-verified: an empty Linux folder checks as
`0 Linux profiles` with exit 0 and writes nothing, leaving a stale
profile already in `--out` in place (the package `rm -rf`s first, but
the tool's contract does not, and the test's fresh directory cannot
see it); a missing `--base` folder is also `0 Linux profiles` when
the Linux folder is empty, and otherwise surfaces only as missing
names; a missing `--linux` folder is an uncaught
`FileNotFoundError` traceback rather than the tool's error exit 1,
which itself is never presented. File enumeration is one dialect: a
`.JSON` profile and a dotfile profile are both silently skipped by
`build` (probe-verified), and `test_only_profiles_with_a_linux_file_ship`
compares against the same `*.json` glob, so the uppercase file is
invisible to both sides and its definition quietly falls to the
fallback unless the forward definition check happens to catch it.
Duplicate JSON keys in a shipped file are last-wins in both the tool
and the test's own reads, so a stale first `definitions` list is
invisible.

### 6. Packaging pins are substrings, not reachability

Commenting out the `archive thimsy-hotkeys …` line in `linux/build.sh`
and the `BR2_PACKAGE_THIMSY_HOTKEYS=y` fragment line, swapping
`--base` and `--linux` in `thimsy-hotkeys.mk`, and appending
`cp -a "$MODS"/hotkeys "$dest-copy"` to `mods/55-hotkeys.sh` all
passed in the same run. Each pin is presence of a string: the archive
line and the fragment enable survive as comments, the package pin
checks that the tool path and install folder are mentioned somewhere
in the `.mk`, not the command's arguments (so the missing
`--emulators` of finding 1, a wrong `--out`, or a commented-out
command all pass), and the Android pin bans the literal
`hotkeys/linux` and a bare `-r` token on hotkeys lines, which
`cp -a`, `--recursive`, `find` or a variable holding the folder all
walk past. Nothing runs `55-hotkeys.sh` or the package install, so
what Android actually installs from `mods/hotkeys` is asserted from
text.

## Medium

- The suite has no count or name floor: `linux/tests/run.sh` discovers
  whatever is there, so deleting a whole test class is green. The
  shipped-profile count (10) is printed by the tool but never asserted
  as a floor; a profile file deleted together with its definition's
  expectation would only be caught by the forward definition check.
- `test_the_tool_checks_the_shipped_files` runs the tool in-process;
  the `__main__` entry, argparse refusals and exit codes are
  unpresented, and `--check`'s count is not compared with the profiles
  built in `setUp`.
- SeedlessDS's overlay member list is exact, which is the right shape,
  but the other overlays' members are not: an extra member is refused
  by the tool, while a copied provision rule in another overlay (the
  drift the SeedlessDS pin exists to prevent) is only caught where a
  test spells the rules out.
- `test_no_shared_profile_has_menu_row` reads every shared file, but a
  shared `menu_row: false` is also refused by the tool (probe) and
  never presented; the Quick Menu consumer side is
  `NanoQuickEmuMenu.h`'s, cited not re-raised.
- The Flycast mapping parser splits each `bind` line on `:` exactly;
  a bind line with a trailing comment or spaces around the colon
  crashes the test rather than failing, and non-`bind` lines (the
  rest of the mapping) are unchecked, so a second mapping section
  could shadow the first in Flycast while the parser reads both into
  one dict and only the duplicate-option length check notices.
- Definition files are read by `id` only: a definition whose file name
  and id disagree, or two definitions with one id, are presented to
  neither the tool nor this suite (the emulator-definitions suite's
  territory, cited).

## Cleared

- The merge's centre: actions replace-or-add with shared actions kept,
  Android provision dropped unless replaced or moved, Linux-only
  profiles needing a name, `menu_row` kept/false/refused in its four
  shapes, and a definition listed by two profiles refused.
- The shipped centre at base: 10 profiles, one fallback, every Linux
  definition served, no Android provision path, no shared Dual Screen
  state, the three sharp-bilinear once-rules tied to Android's and to
  each frontend's file and keys, SeedlessDS's rules moved whole, the
  Quick Menu row only where a menu action exists, ScummVM's quick
  slot 9, Joey64's shared keys and both definitions, Mupen64Plus's
  keys as spelled.
- `provision_paths` refusals as presented: unmatched rule, destination
  outside `/storage/.config/`, unclean destination, non-folder source,
  empty map, both members together, paths with no shared rules, and a
  destination outside the served definition's `config.home`.

## Gaps

Static review plus the base extract run, the combined mutation run
and tool probes above. No image or Buildroot build, so whether the
package install, `55-hotkeys.sh` and the archive step behave as their
text says is assessed from the scripts, not observed. No device, padd
or Nano run: profile selection, provision writing and menu-row
behaviour are from `HotkeyRouter.cpp`/`NanoHotkeys.cpp` call sites.
Mutation evidence is one combined run of 13, not each isolated. Tip
assessed by diff; the suite was not re-run at tip, and the OA-86
player-rule tests added there were read only to check these findings
stand.
