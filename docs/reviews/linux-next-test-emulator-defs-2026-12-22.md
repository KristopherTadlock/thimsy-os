# Adversarial review: `linux/tests/test_emulator_defs.py` (728 lines, 41 tests)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6`. Current linux-next `b7f38abd` changes
the file +19/−38: `joey64-app` folds into `joey64`'s `app` entry (the
with-app set gains joey64, its rotation becomes `none`), the DraStic
README sample becomes a generic `exampleds` sample, and the dead
`folders` paths drop out of `test_paths`. None of the findings below is
fixed by that delta. PR #164 (`af0ddc04`) touches it −1 line only.

Deduped against: the `emulators_test.cpp` review (shipped definitions
never loaded through C++; this suite is the Python reimplementation it
cites — that gap is cited, not re-raised), the `NanoEmuDefs.cpp` review
(duplicate JSON keys first-wins in Nano, origin policy, identity
collisions — cited where this suite is the other half), and the
test_defconfig / test_packages reviews (fragment merge and light-set
selection are pinned there; what is raised here is what this file
itself models or fails to join).

Evidence: full read of the file, the schema, all 18 shipped
definitions, `NanoEmuDefs.cpp` validators, `Emulators.cpp`
`imageDefaultsFor`/`coreHiddenOn`/`defaultApplies`, the packaging
fragments and `thimsy-emulators.mk`; the suite run at base (41/41,
0.04 s) and mutation probes against a scratch worktree at base
(marked "probe": mutation applied, suite re-run, tree restored).

## Verdict

A strong data suite where it looks: the exact shipped file list, every
definition against the schema, exact per-family default maps, exact
core-visibility sets, and detailed pins for the standalones it cares
about, all genuinely running in CI (`tests/run.sh linux` →
`linux/tests/run.sh` discover, in host-tests on push/PR to linux-next).
Its false confidence is at the joins it claims in its own docstring —
"a shipped file that Nano would refuse fails before any build" and
"the image's default emulators they name per device": Nano-refusal is
restated incompletely (duplicate keys, placeholder grammar, rotation
paths), and installed-ness — the thing that decides whether a default
is effective — is modelled by hand rather than derived from the
packaging it also claims to check.

## Medium-high

### 1. Installed-ness is assumed, not derived; packaging checks are substrings

`image_defaults` (`:297-322`) counts a core default as installed
unless it is in the hand-kept `NOT_SHIPPED_CORES`, and every
standalone default as installed unconditionally ("every standalone
named here is"). `packaged_cores` (`:325-333`) is "a `libretro-*`
package directory exists", not "a tier selects it" — and its fallback
invents a core name from the directory name when the `.mk` has no
`_CORE` line, while a package dir without a `.mk` is skipped silently.
The packaging tests then check fragments by substring for a subset
(light set, cores-extra, SDL) and never join definition → program →
package → tier selection for the standalone defaults (joey64,
seedlessds, yabasanshiro2, flycast, ppsspp, scummvm, cog, portmaster).
Probes, all green: adding `# tiers: v8_2` to `joey64.fragment` (N64's
default would vanish from v8_0 images; `LIGHT` still asserts it on
every family); changing `thimsy-emulators.mk` to install only
`retroarch.json` (`test_definitions_package_installs_every_file`
asserts only that the destination path string and the build.sh
archive line appear); typo-ing PPSSPP's and Cog's `argv[0]`
(`/usr/bin/ppsspp2`, `cog-strt` — the pinned standalones are flycast,
seedlessds, mupen64plus, yabasanshiro2, joey64; ppsspp/scummvm/cog/
portmaster program paths are pinned nowhere here). The light cores'
selection is pinned by test_defconfig/test_packages, cited above;
the standalone half of "effective default" is pinned by nobody.

### 2. "A shipped file Nano would refuse" — the restated rules diverge

- **Duplicate JSON keys** (probe): `load`/`definitions` use plain
  `json.loads`, last-wins. A `ppsspp.json` with `"id": "wrong"` before
  `"id": "ppsspp"` passes every test; Nano's parser is first-wins
  (NanoEmuDefs review finding 2) and would refuse the file for an id
  that does not match — or worse, load a different definition than
  the one this suite validated. No `object_pairs_hook` anywhere.
- **Placeholder grammar** (probe): the check is a regex plus brace
  counting (`:161-173`). `"{{file.path}}"` and `"{file.path}{"`-style
  balanced stray braces (`"}{file.path}{"`) pass; Nano's
  `checkPlaceholders` refuses both (unknown name `{file.path`, stray
  `}`). Env *keys* are never placeholder/control-checked here (the
  schema's propertyNames pattern covers shipped files, but the
  restated-rules claim does not).
- **Rotation config paths are not in `test_paths`** (`:190-198` covers
  config/cores/folders/bios only). Probe: scummvm rotation
  `"file": "/storage/../etc/x.ini"` is green — schema pattern allows
  it, Nano's `validPath` refuses the `..` part, so Nano would refuse
  a shipped definition this suite passes. `good_path` also omits
  Nano's 1024-byte cap and control-character refusal (schema patterns
  catch controls in most fields; length is caught nowhere).

## Medium

### 3. `FAMILIES` is a hand copy of the catalog, one RAM size per family

`:247-251` claims "every family a Linux device has (linux/catalog)"
but never reads the catalog. A new family added to
`linux/catalog/catalog.json` gets no default/visibility verdict here
until someone remembers this table — and the failure mode is silent:
an unlisted family string is not tested at all (only `""` unknown is,
where hiding is disabled by design), so e.g. bsnes/mednafen-psx-hw
visibility on a new weak family would default to shown. The single
RAM size per family likewise cannot express a low-RAM variant of a
known family; no shipped definition uses `min_ram_mb` today, so the
RAM dimension of `visible`/`applies` is currently exercised by
nothing in this suite.

### 4. The README user sample is checked against the schema, not against Nano

`test_the_user_drastic_sample_is_a_valid_definition` (`:222-237`)
validates the sample a user copies against the schema plus four pins.
Probe: replacing `{file.path}` with `{bogus}` in the sample is green
— Nano would refuse the copied definition. `LD_LIBRARY_PATH`/
`LD_AUDIT` in the sample's env, a placeholder in `cwd`, or a
`rotation` config block (image-only in Nano) would likewise pass;
only `LD_PRELOAD` is asserted absent. The sample is a user-facing
contract; it should go through the same restated rules as the shipped
files (and, at tip, the generic `exampleds` sample has the same gap).

### 5. Built-in-systems capture has a one-item floor

`test_nanos_built_in_systems_all_have_one` (`:377-385`) regex-scrapes
`NanoMenuXmb.cpp` and asserts only that `"psp"` was captured and every
captured system is in `LIGHT`. At base it captures 15 systems; a
table-format change (column added, system names gaining `_`/`-`,
which `[a-z0-9]+` cannot match) shrinks the capture silently and the
test stays green while built-in systems lose their default check.

## Medium-low / low

- Duplicate `systems`/`extensions` entries are green (probe): the
  schema's only `uniqueItems` is on `packages`, and no test dedupes
  the rest. Nano dedupes extensions; duplicate systems are at best
  noise the suite could refuse cheaply.
- `test_the_schema_refuses` is 13 mutations of one base definition
  (ppsspp). Schema weakening elsewhere — `launch.linux`/`argv`
  minItems, `grace_ms` maximum, name/notes length, other kinds'
  additionalProperties — is unguarded; the suite proves the schema
  refuses these 13 things, not that it refuses what Nano refuses.
- `test_only_joey64_opts_into_vulkan` checks env keys/values and
  `PAN_I_WANT` in JSON text, but not argv: probe `--renderer=vulkan`
  on flycast is green, against its own comment ("no definition …
  names Vulkan"). The mods sweep is suffix-case-sensitive
  (`.cfg/.glslp/.slangp/.json/.opt`) and skips other text formats.
- `test_drastic_is_not_shipped` is the definitions dict plus two
  README substrings; DraStic returning via systems/catalog/Nano code
  is other suites' problem, but the name overclaims.
- `definitions()` globs `*.json` case-sensitively; Nano lowercases
  the suffix before matching. An `FOO.JSON` in `mods/emulators/`
  would be archived but neither installed (`*.json` in the `.mk`)
  nor tested — currently impossible to notice from this suite.
- No count floor: discover-based CI would stay green if tests were
  deleted (same class as prior suites; 41 today).

## Cleared

Exact shipped-file list and id↔filename for all 18; every definition
schema-valid via the draft-07 subset validator (which does implement
pattern/propertyNames/uniqueItems/additionalProperties — verified in
devicejson.py, not assumed); one libretro frontend and it is
retroarch-kind with a `{core}` core_file; no package claimed twice;
app entries start without `{file.*}`, keep the content entry first,
and the with-app set is exact; RetroArch rotation mode `none` joined
to the launcher's `video_rotation` write by source text; exact
`LIGHT` default map for all 14 families plus unknown; one plain
default per system with the four named fallbacks exact; default cores
packaged and in retroarch's systems; core-only definitions name
packaged cores and no frontend; the six Q-20 cores' kind/argv/cores
dir/no-defaults and exact visibility sets incl. unknown-device;
Beetle PSX HW software-renderer families exact both ways;
DoubleCherryGB capitalisation joined to the `.mk` links and Android
lock; flycast/seedlessds/mupen64plus/yabasanshiro2/joey64 pins
(argv, env, hook/display/rotation, close, exit key, BIOS slots,
config paths); Joey64→Mupen64Plus fallback exercised by removing
joey64; seed/definition home agreement; Flycast version pin is the
full 40-hex commit with the tag named; cores-extra/SDL fragment
symbols and thimsy-sdl2 dependency joins; the Python
`visible`/`applies`/`core_hidden`/`image_defaults` transcriptions
match `Emulators.cpp` semantics at base (rank order specific >
retroarch > file order, core-hidden named-but-hidden, unknown-fact
asymmetry) — the divergence is in installed-ness inputs, finding 1,
not the ranking logic.

## Refactors, leverage order

1. Derive installed-ness: parse the feature fragments (tiers
   included) and package recipes once, map each definition's
   `argv[0]`/core to its providing package and selecting tiers, and
   compute `LIGHT` per family×tier from that — deleting
   `NOT_SHIPPED_CORES` and the standalone assumption. Assert the
   `.mk` install loop covers `*.json`, not just the destination.
2. Make `load` refuse duplicate keys (`object_pairs_hook`), and run
   the README sample through the same rules as shipped definitions.
3. Restate Nano's placeholder grammar exactly (scan, don't regex +
   count) and add rotation `file` (and env keys) to the path checks;
   or generate the rule table from one source both sides read.
4. Read `FAMILIES` from `linux/catalog/catalog.json` (family set at
   least; RAM variants where the catalog knows them), so a new
   family fails here until its defaults/visibility are decided.
5. Floor the XMB scrape (expected count or exact set) and widen the
   system-name pattern to the schema's.

## Gaps

Static review plus suite/mutation probes at base in a scratch
worktree; no image build, no device run, and tier selection was
traced through fragments/defconfig tooling by reading, not by
building a defconfig. Whether other suites pin ppsspp/scummvm/cog/
portmaster program paths or standalone tier selection was checked
only in the dedupe set above. Dedupe by prior report text.
