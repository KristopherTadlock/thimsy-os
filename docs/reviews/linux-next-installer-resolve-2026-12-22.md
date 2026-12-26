# Adversarial review: `installer/engine/crates/thimsy-engine/src/resolve.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (521 lines). The file is byte-identical
at current linux-next tip `3f3bc53d`, so every finding stands at tip.

Deduped against PR #160: `validate()` never domain-checking
`Flash.method`/`Unlock.route`, duplicate profile/item/core ids,
`editable` patterns unvalidated (bare `*`, `nano*` matching `nanoevil`),
`Requires` false indistinguishable from absent, buildable/downloadable
never established at load, and guide completeness test-only are the
`catalog.rs` review; `check_space` not bound to what `build` does
(bundled imports invisible, existing workspace uncredited, cached by
size only, FAT32 equal-split guess, unknown/unpublished profile
returning an ok verdict, unchecked `u64` sums in space accounting) is
the `job.rs` review; package manifest binding is the `package.rs`
review; overrides rejected by `build` before resolve is cited from
`job.rs`. What follows is this file: the plan it assembles, the space
model, journeys, settings precedence, and host text.

Evidence: static review of the file at base and tip, its consumers
(`cli.rs` catalog/resolve, `job.rs` build/check_space, `flash.rs`
require_host/trs, the Dart `Plan`/`Journey`/`PlanItem` parsers and
profile/journey/review screens), the separate suite
`src/tests/resolve.rs` (140 lines, its own queue entry), and the
bundled catalog data (32 devices, 3 profiles) read at base. Space
figures below are arithmetic on the bundled RG Cube catalog values.
No code executed; relay resources were red (tiny jobs only).

## Verdict

The centre is sound and unusually legible: one pure function from
catalog + device + profile + overrides + host to one explicit,
serialisable plan; settings precedence profile → device → user with
device values held as hardware constraints and the refusal explained;
hardware exclusions carry reasons; the plan's disk figure is defined
as exactly what `space` reports for an empty workspace, and a build
test pins that equality; journeys distinguish first-time unlock from
returning, and a device that never unlocks is not offered an
"already unlocked" card (test-pinned). The weaknesses are at the
joins: the plan describes the catalog's intent rather than anything
bound to the package that will actually be built, `available` and
host support are separate axes a consumer must combine correctly,
the host message hard-codes Windows even for the bundled Linux-only
devices, journeys and `connect_first` are derived from single fields
without the checks the flash path later applies, and several
user-facing strings bypass translation or placeholder substitution.

## Medium

### 1. `host_text`/`require_host` hard-code Windows; bundled Linux-only devices get told to use Windows

`host_text` (`:452-461`) falls back to "{device} can't be installed
from {host}. Run Thimsy Installer on a Windows PC to install it." and
`require_host` (`:464-472`) always hints "Use a Windows PC", whatever
the support matrix says. The bundled catalog already contains the
counterexample: `anbernic-rg-arc-d` and `anbernic-rg-arc-s` are
Linux boot-card devices (`windows: none, linux: untested,
macos: none, android: none`) with no custom `host_message`. On
Windows their plan (and the catalog command's `host_message`, which
calls the same function) reads "Anbernic RG ARC-D can't be installed
from Windows. Run Thimsy Installer on a Windows PC to install it." —
self-contradictory, and on macOS/Android it directs the user to the
one desktop host that also cannot install them. The app already
knows better (the device card badges Linux devices "needs Linux",
never Windows, and `deviceNext` bypasses the needs-Windows dialog
for them), so engine and app disagree about the same device; any
consumer of the engine JSON — CLI, a future app screen, the export
flow — gets the wrong instruction. The same shape applies to any
catalog device whose only supported host is Linux or macOS, and to
Android hosts generally, where "run on Windows" is asserted even
for devices installable from Linux/macOS too (most of the bundled
catalog). The support matrix is right there in `d.support.install`
(plus `d.linux`); the message should be derived from which hosts
are not `none`, with the custom `host_message` as an override, not
the only escape from a Windows assumption.

### 2. The plan describes catalog intent; nothing binds it to the package that ships

The module header promises "what ships, which settings win and why,
what gets downloaded and written". Emulators, apps, cores and
settings are copied from the catalog profile/device (`:290-292`,
`:398-405`, `:410`); the package that `build` actually opens is
checked for device/profile/source identity and member hashes (the
`package.rs` review), but no step compares its contents against the
plan's item/core/setting lists, and `build` refuses user overrides
outright (`job.rs`, cited) while profile/device settings are
presumably baked into the package by whoever built it. So if the
catalog profile and the published package diverge — a core dropped
from the package, a setting changed in the build, an emulator added
— `resolve` still presents the catalog's version as the plan, the
profile screen shows it as what will be installed, and nothing
anywhere detects the mismatch. This is the descriptive half of the
package-binding gap: identity is bound, contents are not. Either
the package manifest should carry the item/core/settings list for
`resolve`/`build` to check against, or the plan should be labelled
as profile intent. The settings list is the sharpest case: it is
computed with precedence, sources and refusal reasons, parsed by
the app into `Plan.settings`, and then displayed nowhere and
applied nowhere — a fully worked-out answer to a question no
consumer asks, which will silently rot against the packages.

### 3. Cores are listed unconditionally, with no hardware gating and their `default` flag dropped by the app

`items()` gates emulators and apps on `Requires`, but cores
(`:398-405`) are copied verbatim: `Core` has no `requires` field,
`CoreOut` has no `included`/`reason`, and every core is presented
for every device. A no-Vulkan device correctly excludes Azahar,
Dolphin, hakuX and Vita3K from Heavy, yet still lists all 31 cores
including the accuracy set; a device below the API/RAM floors gets
the same core list as the RG Cube. Whether each core actually runs
on that hardware is exactly the question the emulator gating
answers one list earlier. The one piece of core metadata that does
exist, `default`, is then dropped by the Dart side: `PlanItem`
parses cores through the same `items()` helper as emulators, which
reads `id`/`name`/`systems|system`/`included`/`reason` and ignores
`default`, and no screen renders `plan.cores` at all. So the core
list is simultaneously over-claimed (no gating) and unused (no
consumer) — protocol surface that can only mislead a future
consumer into treating it as device-checked.

### 4. Journeys and update mode are derived from single fields, without the flash path's checks

`journeys()` (`:85-126`) decides `needs_unlock` from
`route != "none"` and `can_update` from `flash.update` being
non-empty, and offers the returning journey with `modes:
["update", "full"]` on that basis alone. It does not check
`writes_update`/`update_check` (catalog validation requires those
only for buildable `spd` devices — cited), the flash method, host
support, or whether the plan is even `available`: every bundled
device except the RG Cube is unbuildable today, yet each still gets
a fully-formed first-time (and, where the route is not `none`, a
returning) journey in its plan JSON, promising an unlock and a
fresh install that erases the device. The app happens to gate on
`available` before the journey step, so this is latent in the UI
and live for any other plan consumer. The mirror shape is
`connect_first` (`:419`): true when there is no flash recipe at
all, and for every method string other than exactly `"spd"` —
including a typo'd method (catalog review, cited) and
`wait_seconds: 0`, where the tool does not in fact wait. A
microSD/guided device with no flash recipe is told the device
"must already be connected in its flashing mode", which drives
the app's connect step and `canInstallForReal` gating for a
connection that may not exist. Both derivations should consult
the same conditions the flash path enforces, or be absent when
there is nothing to flash.

### 5. `available` means "profile published", not "installable here" — and the reason precedence hides the rest

`available` (`:359-376`) is `buildable() && packages.contains_key
(profile)`. It ignores host support, flash recipe, status, and
guide completeness (the buildable half is the catalog review,
cited). The RG Cube Heavy plan on Android is `available: true`
with `install: none` and a host message; that is deliberate for
the build-and-export flow, but it makes `available` a trap for
consumers: the app must combine `available`, `install`,
`host_message`, `device.linux` and `build_verified` across two
commands (catalog and resolve) to answer "can I install this
here", and each screen re-derives it slightly differently
(device card badge, `deviceNext`, profile gating, export gating).
The unavailable-reason precedence compounds it: a device that is
not buildable always reports "isn't supported by this version of
the installer yet", even when the real story is "Linux boot-card
device, use the card flow" (ARC-D/S again) or "profile not
published"; a buildable device with an unpublished profile
reports only the profile, even on a host that cannot install it
at all. One reason string is asked to carry three independent
axes. Splitting the plan's availability into published /
installable-on-this-host / linux-card (or documenting the
combination rule in the protocol) would stop each consumer
inventing it.

## Medium-low / low

- **Space model: flash peak assumes unpacking the whole image.**
  `space()` sets `flash_extra = image + 5%` (`:272`) regardless of
  which partitions a mode writes, and `need()` charges
  `image + flash_extra + kept downloads` for flashing (`:255`).
  For the bundled RG Cube (downloads 4,630,279,714; image
  7,722,216,910) the plan's `disk_bytes` is 20,460,824,379 —
  dominated by a flash term that unpacks the entire PAC next to
  itself, although update mode writes seven partitions and even
  full mode writes only the recipe's list. Conservative is safe
  for a free-space gate, but the figure is shown to the user as
  "disk needed" on the profile screen, and `check_space` demands
  it before building (existing-workspace credit is the `job.rs`
  finding, cited). The recipe's write lists are in the catalog;
  their sizes are not, so the model cannot do better without
  package/PAC data — worth stating in the doc comment, which
  currently presents the figure as exact ("the same figure
  `space` reports as `need`", true, but both are the same
  over-estimate). `need()` also treats `cached` and `in_place`
  as interchangeable and saturates (`:249-251`): a picked package
  larger than `approx_size` (the normal case, since the estimate
  is unchecked — catalog review, cited) silently floors `fresh`
  at 0 and the overage vanishes from the accounting rather than
  being reported.
- **Settings edges.** The editable check runs before the
  device-fixed check (`:327-347`), so overriding a device-fixed
  key that is not also listed editable — both bundled Cube device
  settings, `shader.square_crop` and `input.abxy`, are in no
  profile's editable list — is a hard `BadInput` error that
  discards the whole plan, instead of the explained
  "not applied" the same code produces when the key happens to
  be editable. Duplicate overrides are last-wins with no note;
  an override equal to the device value still reports "your
  choice X was not applied"; a device setting equal to the
  profile's changes `source` to `device` with no reason, so
  provenance claims a decision nobody made; editable keys accept
  any value string (no domain check, and a prefix pattern admits
  keys present in neither profile nor device, creating settings
  from nothing — pattern validation itself is cited from the
  catalog review).
- **Untranslated and unsubstituted strings.** The two setting
  reasons and the non-editable error are built with `format!`
  (`:316`, `:331`, `:339`), never pass through `tr`, and are
  absent from `catalog/i18n/en.yaml`, so they are English in
  every language while neighbouring strings translate.
  `update_note` is translated but never gets `{device}`
  substituted (`:94-96`), unlike every other journey/guide
  string, so a catalog author writing "{device} already runs…"
  ships the literal placeholder. `host_text` substitutes
  `{device}` before `{host}` (`:459-461`), so a device name
  containing `{host}` would be rewritten with the host name;
  guide `link`s get neither translation nor substitution
  (`trs`, `:73-82`), so a per-device link cannot be expressed
  the way per-device text can.
- **Excluded identity is ambiguous.** `excluded` (`:192-213`)
  merges emulators and apps into one list with no kind field;
  the same id in both lists (or twice in one — duplicate ids
  cited from the catalog review) produces indistinguishable
  duplicate entries, each also present as `included: false` in
  its own list. Only the first unmet requirement is reported
  (`unmet`, `:178-190`, fixed order API → ARMv8.2 → Vulkan →
  RAM), so an item failing three floors explains one; the user
  cannot tell whether another device would fix it.
- **Plan contract edges.** `partitions` is cloned from
  `partitions_update` with the comment "older apps read this"
  (`:156-157`, `:415`), while the Dart parser documents the same
  field as "the partitions of a full install, from engines that
  don't send partitionsFull/partitionsUpdate" and falls back to
  it for both modes — the two sides disagree about the legacy
  field's meaning, and only the fact that the current engine
  always sends both new fields keeps it harmless. `wipes_data`
  is hard-coded `true` (`:418`) even for a returning/update
  journey and a recipe with empty `erase_full`; the app
  compensates by only warning in full mode, but the field as
  sent is a constant wearing a variable's clothes. Partition
  lists are copied in catalog order with duplicates preserved,
  while the flash plan's write order is PAC order, so plan and
  dry-run lists can differ in order (the e2e check compares them
  as ordered lists) for a catalog that lists them differently.
- **In-file tests are narrow and one comment is wrong.** The
  three tests (`:475-521`) pin the Vita no-returning-journey
  shape, Cube available/light-unavailable, and the Windows
  message for two devices. `rg_cube_plans` comments "A user
  override of a device-fixed setting is reported, not applied"
  over an assertion that `nano.theme` was applied as `user` —
  the bundled catalog has no device-fixed editable setting, so
  that path is untested here (the separate suite covers it with
  a synthetic catalog). Untested in both suites: `space`/
  `need`/`disk_estimate` arithmetic directly (only via
  `check_space` in build tests, self-oracled against the same
  formula), host text for a Linux-only device, journeys for
  route-none-with-update and unavailable devices, duplicate
  overrides, excluded merging, and `connect_first` for
  no-flash/non-spd devices.

## Checked / cleared

Settings precedence and the device-wins explanation; hardware
exclusion reasons with translated templates; profile/device
lookup errors (unknown device lists known ids, from `catalog.rs`);
plan disk figure defined as `space` need on an empty workspace
and pinned equal by a build test; returning journey absent for
never-unlocked devices with no update mode, including its JSON
omission; guide text translated with `{device}` filled in and
untranslated text staying English (separate suite); `require_host`
failing only on `InstallSupport::None`, so `untested` hosts may
try; deterministic output (settings sorted by key via `BTreeMap`,
items in catalog order); no I/O, no globals beyond the i18n table,
pure function of its inputs.

## Refactors, leverage order

1. Derive host text from the support matrix (and `linux` flag):
   name the hosts that can install, hint the nearest one; keep
   custom `host_message` as override. Add a bundled-catalog test
   that no device's message directs the user to a `none` host.
2. Bind the plan to the package: carry items/cores/settings (or a
   hash of them) in the package manifest and check at
   build/resolve time; until then, label plan contents as
   profile intent in the protocol docs. Give `Core` a `requires`
   (or gate cores by their emulator) and either render cores in
   the app or drop them from the plan.
3. Make journeys/`connect_first`/`available` one derivation that
   consults flash recipe, method, host and linux-card state, and
   split availability into published vs installable-here so
   consumers stop re-combining axes.
4. Route setting reasons through `tr`, substitute `{device}` in
   `update_note`, substitute placeholders in one pass, and check
   device-fixed before editable so the explained refusal is the
   only refusal shape.
5. State the space model's over-estimate in its doc comment (or
   size `flash_extra` from the recipe once partition sizes are
   known), and report `cached`/`in_place` overage instead of
   saturating it away.
6. Tests for the joins: Linux-only host text, route-none update
   journey, unavailable-device plan shape, duplicate/equal
   overrides, space arithmetic table, legacy `partitions`
   meaning pinned on both sides.

## Gaps

Static review only; no code executed and no plan generated (relay
resources red, tiny jobs only; the file and consumers were read
as plain text at base, tip diffed byte-identical). Bundled-catalog
claims are from reading the 32 device files and 3 profiles at
base; space figures are arithmetic on those values, not a run.
Whether any consumer outside this repo reads `partitions`,
`cores` or `settings` is unknown. Dedupe by prior report text.
