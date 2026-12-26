# Adversarial review: `installer/engine/crates/thimsy-engine/src/catalog.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (728 lines). The file is byte-identical
at current linux-next `b7f38abd`, so every finding stands at tip.

Deduped against PR #160: catalog path components joined unsanitised
(source part files, `source.contains`, device/profile IDs), `kind`
unvalidated with empty `parts` panicking downstream, and the flat cache
namespace's missing uniqueness check are `job.rs` finding 4, cited not
re-raised; no URL policy / unbounded package download is `fetch.rs`;
erase/`never_write` partition-set cross-checks are `flash.rs` finding 5;
unchecked `approx_size` in space accounting is `job.rs`; guide-link
schemes are the installer `common.dart` review. What follows is this
file: schema shape, loading, and what `validate()` does not check.

Evidence: static review of the file, consumers in `cli.rs`, `detect.rs`,
`resolve.rs`, `fetch.rs`, `flash.rs`, the separate suite
`src/tests/catalog.rs` (149 lines, its own queue entry), and the bundled
catalog data layout. No code executed (a local fetch tripped an
execution-risk notice; the file was read as plain text via the relay).

## Architecture verdict

The schema is the installer's trust root — devices, official-firmware
pins, package locations, flash recipes, Linux image pins — and the good
parts are real: `deny_unknown_fields` on every struct (typos and removed
fields are refused, and a test pins that), `InstallSupport` is a typed
enum, the published-Linux-image hash pin is enforced in `validate()`
with a dedicated test, update/update-check overlap is refused at load
rather than at flash time, and system folders get case-insensitive
duplicate checks. The weakness is that `validate()` is a short list of
spot checks around a much larger schema: identity uniqueness stops at
device id, several safety-relevant fields are free strings whose typos
silently change behaviour, loading silently drops or last-wins whole
files, and "buildable"/"downloadable" are never established at load.
A bundled-catalog typo therefore tends to surface late (at download,
detect, or flash) or not at all, instead of at the one choke point
every catalog passes through.

## Medium

### 1. Identity uniqueness stops at device id; duplicates resolve first-wins

`validate()` (`:488-630`) checks duplicate device ids and duplicate
system folders, and nothing else. Duplicate **profile** ids load fine:
`profile()` (`:474-479`) returns the first match, so a device's
`packages: {heavy: …}` binds to whichever `heavy` sorts first by
`order`/filename, and the other profile's settings/emulators are
shadowed with no error. The same first-wins shape repeats inside a
device: duplicate artifact `id`s/`file`s within a source, duplicate
`ProfileItem`/`Core` ids within a profile (two cores for one system,
both or neither `default`), and duplicate `identify.adb_model` across
devices (`detect.rs` returns the first device whose model matches).
Shared USB ids are handled deliberately in `detect.rs` (device named
only when exactly one owner), but the reported `mode`/`label` still
come from the first owner, so two devices sharing a vid:pid with
different modes report whichever sorts first. `identify.fastboot_product`
is parsed and never read anywhere in the engine — a catalog author who
fills it in gets no identification from it and no warning.
(Cache-file name collisions across devices/profiles are the `job.rs`
flat-namespace finding, cited.)

### 2. Loading silently drops, ignores, and last-wins whole files

`from_files` (`:428-465`) recognises exactly `catalog.yaml`,
`profiles/*`, `devices/*`, `systems.yaml` and ignores everything else
without a word. That is load-bearing for `i18n/*.yaml` (kept raw in
`files`), but it also means a typo'd directory (`device/`, `profile/`),
a `.yml` or `.YAML` file (`from_dir` matches extension `yaml`
case-sensitively, `:418`), or a nested `devices/sub/x.yaml` (accepted,
any depth) silently changes the catalog instead of failing. Duplicate
`catalog.yaml`/`systems.yaml` entries are last-wins after
`files.sort()` — and since the sort is on `(name, text)` tuples, the
winner is whichever text sorts last, not an error. Nothing requires
any devices, profiles, or systems to exist: a `--catalog` directory
(`cli.rs:163`) containing only `catalog.yaml` loads as a valid empty
catalog. `from_dir` (`:410-426`) recurses with no depth, file-count, or
file-size bound, follows symlinks (a cycle recurses until stack
overflow; a link out of the tree reads arbitrary `*.yaml` on disk into
`files`), and its I/O errors carry no path context, unlike the parse
errors. The raw `files` are then cloned and retained for the catalog's
lifetime (`:463`), including every device file with its source
`password` (see finding 6).

### 3. Safety-relevant fields are free strings; typos change behaviour silently

`InstallSupport` and the Linux profile list are typed/validated, but
`Device.status`, `Support.build`/`boot`, `Source.kind`,
`Container.format`, `Flash.method`, `Unlock.route`, `UsbId.mode`, and
`capabilities` are bare `String`s that `validate()` never domain-checks
(the `kind` half is cited from `job.rs`). Consequences are silent
downgrades, not errors: `method: spdd` skips the `writes_full`/
`writes_update` requirements in `validate()` (`:542`, gated on
`method == "spd"`) and is only refused inside `flash()` after a build
exists, while `resolve.rs` treats any non-`spd` method as
connect-first; `route: guide` (for `guided`) makes `needs_unlock`
true (`route != "none"`) with no automated/guided distinction honoured;
a `status: suported` device is displayed as-is. The schema already
shows the intended pattern — `InstallSupport` with
`rename_all = "lowercase"` — it just stops at the one field.

### 4. "Buildable" and "downloadable" are never established at load

`buildable()` (`:355-357`) is source-plus-packages only: no flash
recipe, no install support on any host, no status check. The bundled
suite asserts buildable devices have flash recipes and guide steps,
but that invariant lives in a test over today's data, not in
`validate()`, so a user catalog (or tomorrow's bundled edit that also
edits the test) can present a buildable device that cannot be flashed.
Downloadability is likewise unchecked: a package with no `urls`, no
`parts`, and no `note`; a `PackagePart` with `urls: []` (the field is
required but may be empty); an artifact with no `urls` and no `note`;
`approx_size: 0` defeating the free-space gate it exists for (the
space-accounting half is cited from `job.rs`); artifact/container
`size: 0`. Each loads, displays, and fails only when the user reaches
that step — or, for `approx_size`, doesn't fail at all.

### 5. Artifact sha256 accepts uppercase that fetch can never match

`validate()` requires artifact hashes to be 64 hex digits
(`is_ascii_hexdigit`, `:612-615`), while the container hash (`:619`)
and Linux image hash (`:552-559`) must be lowercase. `fetch.rs`
compares the computed lowercase hex and the `.ok` marker against
`a.sha256` with exact string equality, so an uppercase artifact pin —
accepted here — mismatches forever: every download "fails" its hash
check and no cache entry is ever verified. One normalisation rule
(lowercase-or-refuse, as the other two pins already enforce) closes it.

## Medium-low / low

- **Derived `Debug`/`Serialize` carry the archive password.**
  `Source.password` (`:166`) sits in structs deriving `Debug` and
  `Serialize` (`Source`, `Device`), and `Catalog` derives `Debug`
  over the raw `files` — so any future `{:?}` of a device/catalog in a
  log or error dumps the firmware-archive password (present in the
  bundled catalog) and the whole catalog text. No such formatting
  exists today (grepped); the derive makes it one careless log line
  away. A redacting `Debug` or `#[serde(skip_serializing)]` on
  `password` is the cheap guard.
- **System-folder FAT checks are incomplete.** Reserved DOS names
  (`CON`, `PRN`, `AUX`, `NUL`, `COM1`–`COM9`, `LPT1`–`LPT9`), control
  characters, leading space/dot, and >255-byte names pass; duplicate
  detection uses Unicode `to_lowercase()`, which neither matches FAT
  case folding nor catches all collisions. Extensions are
  shape-checked but not deduplicated case-insensitively, so `.ZIP` and
  `.zip` on one system (or a shared extension across systems, which
  the doc comment says must be reported, never guessed) load without
  complaint.
- **`editable` settings patterns are unvalidated.** In `resolve.rs`,
  a bare `"*"` makes every setting user-editable, and a prefix like
  `"nano*"` matches `nanoevil` (no dot-boundary requirement); empty
  keys and duplicate entries load fine. The catalog is where a typo
  here silently widens what the user may override.
- **Guide completeness is test-only.** `unlock.route: automated` or
  `guided` with zero steps, and buildable devices with empty
  backup/download-mode guides, load fine; only the bundled-data test
  asserts the latter for today's catalog.
- **Root `version`/`release` may be empty.** `version` is the identity
  flash records bind to (`flash.rs` refuses a record whose catalog
  version differs); an empty version makes every such record match
  every empty-version catalog. No non-empty check exists.
- **Ordering ties are filename order.** Profiles sort by `order` only
  (default 0, stable sort over filename-sorted files) and devices are
  never sorted, so UI order for equal-`order` profiles and all devices
  is an accident of file naming.
- **`Requires` false is indistinguishable from absent.** `armv82:
  false`/`vulkan: false` mean "no requirement" in `resolve.rs`
  (only `Some(true)` gates), so the schema cannot express "must not
  have" and a reader cannot tell intent from omission.
- **In-file tests are narrow.** The three tests (`:634-728`) pin
  systems-vs-Nano's-list, bundled load/profile order, and the Linux
  hash pin. `from_dir` (symlinks, `.yml`, empty catalog), duplicate
  profiles/files, stringly-field typos, and uppercase artifact hashes
  are untested here and in `src/tests/catalog.rs` (which covers
  duplicate devices, unknown fields/profiles, path package names,
  malformed container hash, and update overlap).

## Checked / cleared

`deny_unknown_fields` throughout (removed build-pinning fields are
refused, test-pinned); published Linux image requires its hash and
plain file names, parts/urls exclusivity for packages and Linux image;
update/update-check overlap refused case-insensitively at load;
`writes_full`/`writes_update` required for buildable `spd` devices;
packages require a source and a known profile; container and Linux
hashes forced lowercase; `min_card_bytes` floor and Linux profile
allowlist with duplicate check; missing host in `support.install`
defaults to `None` (fail-closed); `device()` error lists known ids;
bundled systems held byte-equal to Nano's list by test, extensions
included.

## Refactors, leverage order

1. Make `validate()` the choke point it already pretends to be:
   unique profile/item/core/artifact ids, unique `adb_model`, typed
   enums for `status`/`kind`/`format`/`method`/`route`/`mode`
   (the `InstallSupport` pattern), non-empty root version, lowercase
   artifact hashes, downloadability (urls-or-note, non-zero sizes),
   and buildable⇒flash-recipe as a load rule, not a data test.
2. Fail loading loudly: refuse unknown top-level paths (allowlisting
   `i18n/`), duplicate `catalog.yaml`/`systems.yaml`, empty
   device/profile sets, and non-`yaml` files in known directories;
   bound `from_dir` (depth/count/size, no symlink following) and add
   path context to its errors.
3. Redact `password` from `Debug`/`Serialize` and stop retaining raw
   device files in `Catalog.files` (keep only `i18n/`).
4. Complete the FAT folder/extension rules (reserved names, control
   chars, length, case-insensitive extension dedupe) and validate
   `editable` patterns (no bare `*`, dot-boundary prefixes).
5. Tests for the joins: duplicate profile, duplicate root file,
   `.yml` device, empty catalog, `method` typo, uppercase artifact
   hash, part with no urls.

## Gaps

Static review only; no code executed and no crafted catalog loaded
(local execution tripped an execution-risk notice, so the file and
consumers were read as plain text via the relay; consumer behaviour is
from `cli.rs`/`detect.rs`/`resolve.rs`/`fetch.rs` at base). Whether
serde_yaml rejects duplicate YAML keys within one file was not
exercised. Dedupe by prior report text.
