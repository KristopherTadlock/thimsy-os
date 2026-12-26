# Adversarial review: `nano/NanoEmuDefs.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (910 lines). Current linux-next
`b7f38abd` changes the file +14/−13: the dead `folders` block is deleted,
the `drastic` BIOS slot is gone, and an unknown BIOS slot in a *user*
definition is now dropped with a note instead of refusing the file. None of
the findings below is fixed by that delta. PR #164 (`af0ddc04`) deletes only
the `folders` block (−9 lines); every other finding survives it.

Deduped against: the main/laptop-pass review (thimsy-session reads user
definitions before the image's and reimplements definition semantics in raw
JSON — cited, not re-raised; the duplicate-key finding below is this
parser's half of that differential), the `emulators_test.cpp` review
(shipped definitions never loaded through C++ in tests, BIOS slot
collisions untested — cited, not re-raised), and the NanoEsdeStore /
NanoMenuEsdeMenu reviews. What follows is this file's own behaviour.

Evidence: full read of the file, `NanoEmuDefs.h`,
`linux/schema/emulator-def.schema.json`, `NanoJson.h` lookup/number
semantics, the Emulators/EmulatorPaths/Launcher/ButtonMapPaths consumers,
and a host probe (base file + `NanoJson.cpp`, ASan+UBSan) verifying the
parse-acceptance claims marked "probe".

## Verdict

The shape is right — one pure, platform-free reader behind caller-supplied
facts, image definitions loaded first, duplicate ids refused, hard caps on
file/argv/entry/env/BIOS counts, `O_NOFOLLOW` capped file reads, argv never
through a shell. The weaknesses are at the joins: origin policy is applied
field-by-field from memory rather than as a table, identity uniqueness
stops at `id`, duplicate JSON keys are silently first-wins, and the code
and the schema it claims to mirror have drifted in a dozen small,
probe-verified places.

## Medium-high

### 1. Origin policy covers three env names and rotation; the other steering fields are origin-blind

A user definition's restrictions are: argv[0] in `/usr`, `/opt`, or its own
folder (`:325-334`), no `LD_PRELOAD`/`LD_LIBRARY_PATH`/`LD_AUDIT`
(`:355-358`), no rotation `config` because "a user definition would steer
Nano's writes" (`:212-218`), and no libretro frontend (`:393-396`).
Everything else a definition can steer is accepted identically from a user
file: arbitrary argv options to an image program (a literal
`-L /storage/…/evil_libretro.so` token needs no placeholder), `env` names
that redirect loaders and plugin searches (`PATH`, `VK_ICD_FILENAMES`,
`LIBGL_DRIVERS_PATH`, `PYTHONPATH`, `QT_PLUGIN_PATH`, `HOME`, … — probe:
all accepted), `cwd`, `hook: "none"`, `display`, `close`, `config.home/main`,
`bios` targets, `folders`, claimed `packages`/`systems`, and
`browser: true` on a kind-app definition with a new id (listed for Default
Browser by `browsersFor`). Downstream guards blunt some of this — BIOS
slot dirs are first-definition-wins with `allowedRoots = {"/storage"}`
(EmulatorPaths.cpp), ROM-seed writers re-check `/storage` + filename — but
they are per-consumer re-derivations of a policy this file is positioned to
state once. The rotation comment shows the intended principle; it is
applied to exactly one field.

### 2. Duplicate JSON keys are silently first-wins, and duplicates merge elsewhere

`njson::Value::find` returns the first match, and nothing in `parse`
rejects a repeated key. Probe: `{"id":"first","id":"second",…}` loads as
`first`; duplicate `env` names both land in `entry.env` (which one the
exec environment ends up with is the consumer's problem); duplicate
rotation `"0"` objects merge their settings into one list (the
`values.size() != 4` check at `:267` counts map keys, so a fifth object
passes); duplicate `folders` names are last-wins in the map. Any other
reader of the same file with last-wins semantics (Python's `json`, used by
the schema validator) sees a different definition than Nano does — the
parser-differential half of the main review's session finding, located in
this file: strictness here (refuse duplicates) is what would make every
reader agree.

### 3. Identity uniqueness stops at `id`; every other collision is silent first-wins

`load` refuses a duplicate `id` (`:731-734`) and nothing else. Two image
definitions can both declare the libretro frontend entry — `parse` checks
one-per-definition (`:687-691`), `libretroFrontend` returns the first by
filename order with no error or note (probe-verified on the struct API).
The same silent-first-wins applies to claimed `packages` (`byPackage`
scans in load order), BIOS slots (EmulatorPaths skips a slot already
taken), and `game_list`'s `scummvm_ini` config. A user definition cannot
replace an image id, but it can claim an image emulator's package or
systems under a fresh id and be offered wherever first-wins or
choice-listing reaches it. Collisions that change which program runs
should be load errors, or at least notes, not filename-order accidents.

## Medium

### 4. Code and schema have drifted; the reader accepts what the schema refuses (probe-verified)

- `"schema": 1.9` loads (`asInt` truncates, `:571`); `grace_ms: 60000.9`
  loads as 60000 (`:475-480`, no integer check — `first_frame_timeout_s`
  at `:448` does check); `devices.min_ram_mb: 1.9` loads as 1 (`:665`).
  The schema says `const 1` / `integer` for all three.
- Empty-string enums are defaults: `"hook":""`, `"display":""`,
  `"close":{"step":""}`, `"rotation":{"mode":""}` all load, and
  `hookStated` is false for `"hook":""` — a stated-but-empty hook is
  indistinguishable from absent, so the session's kind default applies.
- `close.key` is only prefix-checked: `"KEY_ESC;evil"` loads as a key-step
  close (`:471`); the schema pattern is `^KEY_[A-Z0-9_]+$`. A `key` given
  with a non-key step is retained unchecked.
- A BIOS target with `"dir":""` loads (`:517` skips empty paths; `dir` is
  required by the schema and by `readString(..., true)`, but empty is not
  refused). Downstream `fill("")` yields `""` and the slot is skipped, so
  the target silently does nothing.
- `config.home`/`config.main`/`cores.dir`/`cores.info_dir` are
  `validPath`-checked but never placeholder-checked (`:605-618`):
  `"/storage/{bogus}/x.ini"` loads and is handed to consumers as a literal
  path. The schema's `path` pattern forbids braces outright.
- Placeholder context is not checked anywhere: a BIOS `dir` of
  `"{file.path}/bios"` loads (probe) though the schema's `template_path`
  allows only `{card}`/`{home}` starts and the installer expands only
  those two — the target then silently never resolves. Same for
  `folders`, `cwd`, rotation `file` (schema: `{home}`/`{config}` starts).
- `core_file` accepts stray braces (`"}{core}}.so"` loads, `:383-388`);
  the schema pattern forbids them. `devices.families` accepts any string
  (lowercased) where the schema requires a slug; duplicate `packages`
  load where the schema says `uniqueItems`.

Individually small; together they mean "validates against the schema" and
"loads in Nano" are different predicates in both directions, and a
definition author gets no signal at the boundary that matters.

### 5. `validSystem` accepts `"."` and `".."`

`:71-76` allows dots anywhere, so a definition (or entry) can claim the
system `".."` (probe) — as can the schema's identical pattern, and
Emulators.cpp's copy of the validator. Any consumer that joins a system
name onto a ROM-folder path is then one `systems: [".."]` away from
scanning or seeding the parent. `validPackage` similarly accepts `"."`,
`".."`, `"-"`. Folder-name validators should require an alphanumeric
first character, as `validId` already does.

### 6. `installed()` judges the whole definition by its first entry, and any exec bit

`:807-812`: only `launch[0].argv[0]` is stat'ed, and any of `0111`
counts. Probe: first entry present + second missing → installed (the
second entry is offered and fails at launch); first missing + second
present → not installed (a runnable emulator is hidden). A file executable
only by a uid Nano is not also counts. Multi-entry definitions are a
shipped shape (the emulators_test review notes two-entry definitions), so
this is not a corner case. Per-entry installed-ness, or `access(X_OK)`,
is the honest check.

### 7. `load`'s 128-file cap is alphabetical crowd-out, and other silent skips

`:706-712`: names are sorted byte-wise (capitals before lowercase) and
truncated to `kMaxFilesPerDir` *before* parsing, so 128 junk or invalid
`aaa*.json` files in the user folder crowd out every real definition
after them; the error line is recorded but the definitions are simply
absent. Dotfiles are skipped silently, a symlinked definition file is
refused as "cannot be read" (`O_NOFOLLOW` in `readSmall`, `:145`) while a
symlinked *directory* is followed by `opendir` — the confinement story is
inconsistent in both directions. Safe mode silently drops image `port`
definitions with no error/note (`:728`), so "why is PortMaster gone" has
no answer in the load result.

### 8. `expand`/`argvFor`/`coreFileName` don't re-check what `parse` checked

The public helpers trust their inputs in ways the parser doesn't:
`argvFor` drops a `"{url}"` token for *any* entry when no `url` var is
present (`:830`), not only a browser definition's; `expand` accepts any
`{name}` the vars map happens to hold, with no `knownPlaceholder` check;
`coreFileName(entry, "../../evil")` returns `"../../evil_libretro.so"`
(probe) while its sibling `coreFromPath` validates the name it extracts.
Today's Launcher caller strips slashes/dot-starts from the core name
first, so this is an API asymmetry rather than a live traversal — but the
validation lives in the caller, duplicated weaker (`coreName` in
Launcher.cpp vs `coreFromPath` here), which is how the next caller gets
it wrong.

### 9. Error strings embed raw keys; entry `name`/`exit_key` are uncapped

`onlyKeys` (`:198`), the `folders` error (`:639`), and the `env` error
(`:352`) interpolate the offending key verbatim; a JSON key containing
`\n` (via escape) forges lines in whatever log the errors land in —
`readString`'s control check covers values, not keys. Separately, the
definition `name` is capped at 64 bytes (`:576`) but an entry `name`,
`exit_key`, and `close.key` have no length cap beyond the 256 KB file
limit, and `argv` tokens / `env` values likewise — a 200 KB entry name is
a UI and log problem the parser could refuse cheaply.

## Architecture

- The BIOS slot list is hard-coded here (`:504-505`), in the schema enum,
  and in NanoBiosCatalog — three copies that must move together; the tip
  delta (dropping `drastic`, user-slot leniency) had to touch this file
  for a catalog change. A slot registry passed in, or generated from one
  source, removes the coupling.
- Validators are duplicated across the seam: Emulators.cpp re-implements
  `validSystem`, core-name, devices parsing, and capped file reading
  (its comments say "as NanoEmuDefs reads it"); Launcher.cpp re-implements
  `coreFromPath` weaker. The pure reader is the natural home for all of
  them; the copies are where drift (finding 4) breeds.
- `folders` was parsed, stored, and consumed by nobody at base — dead
  schema surface (deleted at tip and in #164, correctly). `Definition`
  mixes the Android identity (`packages`) with the Linux launch model in
  one struct in the `android` namespace; that is the shared-core bargain
  as designed, but the origin-policy table (finding 1) is the part that
  should be explicit data, not scattered `if (origin == …)` checks.
- Refactors in leverage order: (1) an origin-policy table per field,
  stated once; (2) refuse duplicate JSON keys at parse; (3) load-level
  uniqueness for frontend/package/BIOS-slot with errors; (4) generate the
  schema and the C++ validators from one definition, or add a
  schema-vs-code conformance test over mutated definitions; (5) per-entry
  `installed()`.

## Cleared

Caps on file size, files per directory, argv, entries, env, BIOS/folders/
devices counts; argv[0] absolute with no placeholder and no `.`/`..`
parts; user argv[0] confinement and the three `LD_*` refusals as far as
they go; rotation `config` image-only with all four rotations required
and ini name/value control checks; frontend image-only and
RetroArch-kind-only per definition; image-first loading with duplicate-id
refusal; safe mode excluding user definitions and ports; `readSmall`
(`O_NOFOLLOW`, `O_NONBLOCK`, regular-file and size checks, read cap);
`expand` never through a shell and never re-scanning substituted values;
extension lowercasing/dedup; core-info parsing (first value wins,
`supported_extensions_foo` correctly not matched); `byPackage` image-first
with `emu:<id>`; `visibleOn` not-family precedence (unknown-facts
fail-open is the documented header contract, not re-raised).

## Gaps

Static review plus host probe of the parser only; no device run, no
session-side launch of a hostile user definition, and the downstream
guards cited (BIOS allowed roots, ROM-seed checks, Launcher core-name
stripping) were read, not exercised. Whether an imported definition pack
is a supported trust boundary at all is a product decision this review
flags but cannot settle.
