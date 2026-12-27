# Adversarial review: `nano/platform/linux/Emulators.cpp`

Queue base `373eaef6` (601 lines). At linux-next tip `14b93135` the file
differs by two lines only (`logErrors` also logs load notes;
`autoAddTakesImageDefault` replaced by `choicesReady` as the seam moved);
all findings below stand at tip. Review only; no fixes.

Evidence: full read of the subject and `Emulators.h`, the seam contract in
`NanoPlatform.h`, `NanoEmuDefs.h/.cpp` (parse/visibleOn/installed/load),
the shipped `mods/emulators/*.json` set, and the consumers
(`NanoMenuPS3EmuCatalog.cpp` catalog readiness, `NanoMenuState.cpp`
browser-list reader, `NanoHotkeys.cpp`/`NanoRaConfig.cpp` core-options
writer, `main_linux.cpp` publish timing). Standalone ASan+UBSan probe from
a base extract driving the verbatim `parseDevices`/`defaultApplies`/
`parseImageDefaults`/`parseCoreOptions` over the real `NanoJson`.
Deduped against the emulators_test review (shipped set never loaded
through C++, glue bypassed by injection, sort/branch escapes, browser
publish as a test gap), the NanoEmuDefs review (origin policy, duplicate
JSON keys first-wins/merging as a class, identity uniqueness stopping at
`id`, `validSystem` accepting `"."`/`".."`, `installed()` judging by the
first entry), and the NanoRaConfig review. Subject-level instances are
filed only where this file adds a consequence of its own.

## Verdict

The shape is right: one Linux implementation of the seam over the shared
definition reader, pure `*For` list builders that tests can drive,
fail-closed answers for unknown cores/packages, image-only defaults and
core options (a user definition cannot set either), a stricter
known-facts rule for device-specific defaults than for visibility, and
bounded, strict-shape parsers for the two lists NanoEmuDefs does not read.
The weaknesses are at the joins: an Android-shaped readiness input is
still OR-ed in on Linux, the one file this module publishes is written in
a format its inputs can break, whole-list refusal makes one bad entry
poison a definition's defaults, and several identity checks check a
neighbour of the thing they mean (the core file but not the frontend, the
first launch entry but not the browser's, presence of a devices block but
not its restrictiveness).

## Medium

### 1. `catalogAppReady` still ORs in the Android package list, which on Linux is a file on writable storage

`catalogAppReady(package, inPackageList)` returns
`inPackageList || appInstalled(package)`, under a comment saying there is
no package list here. The caller computes `inPackageList` from
`/data/system/packages.list` (`installedPackages()` in
`NanoMenuPS3EmuCatalog.cpp`), and on Linux `/data` is a link into
`/storage` — the same writable tree games and the user write to. The file
normally does not exist, so this is dormant; but a stale Android
`packages.list` copied onto the card, or one planted by anything that can
write storage, makes every named standalone count as ready to pick
regardless of whether a definition names it, its program is installed, or
its devices block hides it on this device — exactly the three checks this
file exists to make, bypassed by a text file. The seam contract says
Linux's answer is its runnable definitions; the firmware's list-only
answer has leaked into the Linux override. Linux should ignore
`inPackageList` (the host fake already models the two answers as a
switch; this file picked both).

### 2. The browser list is published unescaped, and a definition's name can forge or break entries

`publishBrowserList` writes `package|label|component` lines by plain
concatenation. `package` and `component` are built from the definition
`id` and launch-entry `id`, both charset-validated by NanoEmuDefs, but
`label` is the definition's `name`, which NanoEmuDefs checks only for
non-empty and ≤64 bytes — `|` and newline are legal. A browser definition
(user definitions may be browsers; only kind `app` is required) named
`x|y` publishes a line whose component the reader
(`loadInstalledBrowsers`, first two `|` split) reads as `y|emu:<id>/<entry>`,
so the listed browser launches nothing resolvable; a name containing a
newline forges whole extra lines — an arbitrary package/label/component
row in the Default Browser picker, including one impersonating another
browser. The author of a user definition can already list their own
browser, so this is spoofing/corruption rather than privilege gain, but
the format is this file's to defend: refuse or sanitise `|`/control
characters in the label at publish (or in `browsersFor`), as
`parseCoreOptions` already does for option values. The emulators_test
review noted this shape as untested; the subject has no guard either.

### 3. One bad entry refuses a definition's whole defaults/core-options list

`parseImageDefaults` and `parseCoreOptions` are all-or-nothing, and the
callers drop the entire list on any error. Probe-verified: a defaults
list of a good `nes` entry plus `{"system":"snes","core":"Snes9x"}` is
refused whole — the mixed-case core (the DoubleCherryGB shape, whose
library keeps its capitals and which `coreHiddenOn` is explicitly
case-blind for) costs the definition every other default too. For
`retroarch.json` that is 35 systems falling back to Nano's built-in
defaults because of one typo, with one log line as the only signal; the
same for a single unknown key or a 65th entry. Strictness per entry is
right; the blast radius is the list. Refusing the entry and keeping the
rest (logging each) matches how `load` treats a bad definition file
among good ones.

### 4. A devices block counts as "device-specific" by presence, not by restricting anything

`imageDefaultsFor` ranks a candidate `specific` when its default merely
has a devices block, and `defaultApplies` returns true for an empty one.
Probe-verified: `{"system":"nes","core":"fceumm","devices":{}}` parses,
`hasDevices` is true, and it applies even with unknown family/RAM — so it
outranks a plain RetroArch default and a plain standalone default on
every device, the opposite of the stated rule (a device-specific default
applies only where the facts it names are known and match; an empty block
names no facts). `{"min_ram_mb":0}` and a `not_families` naming some other
family are the same shape in weaker form: specificity is measured by
syntax, not by how much of the device space the entry excludes. The
priority tier should require the block to actually constrain (non-empty
families, or a positive `min_ram_mb`, at least), or an empty block should
be refused at parse.

### 5. `coreOptionsFor` checks neighbours of the core it means

Four identity slips in one loop, none of which the shipped set triggers
today:

- A definition of any kind may carry `core_options` (`parseCoreOptions`
  ignores `kind` on purpose), but only kind `retroarch` is required by
  NanoEmuDefs to have `cores.dir`. A standalone/app/port definition with
  a launch entry naming a core and a `core_options` list gets
  `root + "" + "/" + core + "_libretro.so"` — the filesystem root — as
  its core check, and `root + "/" + core + "_libretro.info"` for the
  corename, where `imageDefaultsFor` explicitly skips an empty core
  folder. On the device that is a stat of `/<core>_libretro.so`.
- The `.so` check here is regular-file only; `coreInstalled` and
  `imageDefaultsFor` also require non-empty. An empty/truncated core file
  gets options provisioned for a core nothing else counts as installed.
- `byCore` is keyed by the launch entry's core name exactly, while core
  identity elsewhere in this file is case-blind (`coreHiddenOn` lowers
  both sides for DoubleCherryGB). Two definitions naming `DoubleCherryGB`
  and `doublecherrygb` produce two `CoreOptions` for one core; if their
  info files give the same corename, the writer provisions the same
  `.opt` file twice with first-value-wins applied per set, not across
  them.
- The library name that names the options folder/file is the info file's
  `corename`, checked only for non-empty, and the writer joins it as a
  path component (`dir + "/" + library + "/" + library + ".opt"`). A
  corename containing `/` or `..` writes the options file outside the
  core's folder. Info files are image content, so this is a validation
  asymmetry rather than an attack — option keys and values beside it are
  charset-checked, the one value used as a path is not. A value ending in
  a backslash is likewise accepted (probe-verified) and written as
  `key = "foo\"`, which RetroArch's cfg reader does not read back as
  `foo\`.

## Medium-low

### 6. A core default (and `coreInstalled`) checks the core file, never the frontend

`imageDefaultsFor` counts a core default installed when the `.so` is in
the definition's core folder and not hidden; `coreInstalled` the same
against `options_.coreDir`. Neither checks that the definition's program
— RetroArch itself, the first launch entry — is installed, although the
standalone branch does exactly that via `emudefs::installed`. An image
that ships cores without the frontend package (they are separate
packages) gets core defaults written on first run and systems listed as
runnable, and every launch fails. The header also still says the
opposite of the code here: "A core default stays in the list whether or
not the image ships the core" (top of `Emulators.h`) against the
installed-only rule the code and the header's own lower half implement
(parity-03) — one of them is the contract a reader will code against.

### 7. The list builders pick by position where identity was available

- `browsersFor` builds the component from `launch[0]`, whatever entry
  that is. Nothing requires a browser definition's first entry to be the
  one that takes `{url}` (or starts without content); a definition whose
  first entry is a content entry and whose browser entry is second lists
  a component that launches the wrong entry with a URL it may not accept.
  `applicationsFor` already has the right shape (`startsWithoutContent`
  looks for the `app` entry by id); browsers have no equivalent.
- `applicationsFor` emits `packages[0]` per definition with no dedupe:
  two runnable definitions standing for the same package (identity
  uniqueness stops at `id`, already filed) list the same package twice
  under two labels, and which one a pick launches is the reader's
  first-match, not this list's decision.
- `platformSystemsFor` takes the first runnable port definition and
  ignores the rest entirely — name, package and, critically, extensions
  are the first definition's alone. A second port system whose games use
  another extension is runnable, listed nowhere, and its files are
  invisible in the one playlist, with no log line. One playlist may be
  the design; silently dropping the other definitions' extensions is
  the part that will look like a scanning bug.
- `padActionAppsFor` includes every kind that can run, apps and ports
  included. That may be intended for Per-App Actions, but the header
  says "the emulator definitions", and a browser/app scope in padd is a
  different thing from an emulator scope; nowhere is the inclusion
  reasoned about.

### 8. Publishing can fail silently and leave a stale list looking current

`publishAppsListed` ignores `publishBrowserList`'s return, and
`publishBrowserList` itself returns true even when the generation bump
fails (`property_set` unchecked) and after a `chmod` it does not check,
applied after the rename — so the file is briefly whatever mode the
umask gave it, and a reader that keys on the generation (the stated
contract) may never re-read a list that did change, or re-read one that
did not. The temp file is a fixed `path + ".tmp"` opened with `fopen`
(following a planted symlink at that name in `/data/system`, i.e. on
storage), with no fsync of file or folder: a power cut can leave the
previous list, a torn list, or none, while the generation — a runtime
property, reset each boot — says nothing about which. Home and overlay
both publish at start and are documented never to run at once, which
covers the race between them, but nothing covers a failed publish: the
stale file from a previous image remains the browser list indefinitely,
and `sys.thimsy.apps.listed` is set from the in-memory answer regardless
of whether anything was published.

### 9. Defaults and definitions are read once and never refreshed, on two different clocks

`emulatorDefinitions()` loads once per process (safe-mode flag and user
folder read at that moment) and `imageDefaults()` caches its answer on
first call, empty included; but `applications()`, `browsers()`,
`padActionApps()` and `coreOptions()` re-stat and (for core options)
re-read definition files on every call. So within one Nano process a
newly added user definition is invisible to every list (consistent, if
surprising), while a core installed after the first `imageDefaults()`
call is visible to `coreInstalled` but never becomes a default, and a
first call made before the image's cores are in place caches "no
defaults, fall back to built-ins" for the process. The re-reads have the
mirror problem: `imageDefaultsFor`/`coreOptionsFor` re-read `def.file`
from disk rather than using the text `load` parsed, with no identity
check that it is the same file — a definition file replaced between load
and re-read contributes defaults/options for a definition (id, kind,
devices, core folder) parsed from its predecessor. `readDefinitionFile`
also follows symlinks and does not check regularity: a FIFO at that path
blocks `fopen`/`fread` forever in the caller (first run, provisioning),
where `load`'s own reader at least bounds size. Image-folder trust caps
the severity; the inconsistency of the two clocks is the finding.

## Low

- The two parsers here merge duplicate keys where NanoEmuDefs is
  first-wins (the class is filed there; these are new instances):
  probe-verified, a repeated `devices` key unions both family lists, a
  repeated option key yields both pairs (first wins later, in the
  merge), a repeated system in one defaults list yields both entries
  (first wins in the pick). `min_ram_mb` accepts a float and truncates
  (4096.9 → 4096, probe-verified), and family names are length-uncapped
  and untrimmed, so `" rk3588"` silently matches nothing.
- `parseCoreOptions` accepts `"options":{}` although the header says an
  entry with no options is refused; the entry then contributes nothing
  and, if it is the only entry, the definition is skipped as if it had
  no list. (Also noted as a test-table gap in the emulators_test
  addendum.)
- `deviceFacts()` parses RAM with `atoi`: trailing junk is accepted
  (`"4096MB"` → 4096) and a huge digit string is `atoi` overflow
  (undefined behaviour, in practice a wrapped value that can read as a
  small-memory device and hide RAM-gated definitions). The property is
  image-written, so this is robustness, not trust.
- `imageDefaultsFor` output order is first-candidate order, not winning
  candidate order: a system whose plain candidate is seen first and
  device-specific winner later keeps its early slot. Harmless if every
  consumer maps by system; the header promises definition order, which
  this is not quite.
- `logErrors` logs load refusals once at load; a definition refused for
  its defaults/core-options list is logged on every `coreOptions()` call,
  since that path re-reads and re-refuses each time.

## Cleared

Fail-closed `coreInstalled`/`appInstalled` for empty, unknown and
unparseable names (empty string is the seam's "nothing to check");
case-blind core hiding with any-visible-definition wins, and a core no
definition names never hidden; user definitions excluded from defaults
and core options by origin, and from replacing image ids by `load`;
device-specific defaults requiring known-and-matching facts (the
empty-block case in finding 4 aside); priority specific > RetroArch >
file order among installed candidates, with fallback in both directions
when the preferred candidate is not installed; bounded definition
re-reads (size cap enforced during the read, not after); option key
charset and value quote/control refusal; sorted, stable list outputs;
`shippedLabelPicks` false with its reason stated; the defaults cache
mutex and the `call_once` load; safe mode excluding user definitions and
ports at load.

## Gaps

No device run; whether a `packages.list` ever exists on a Linux image's
storage today is not measured (finding 1 is about the dormant path, not
an observed one). Browser-label and corename shapes are by construction
from the parse rules and the reader/writer code, not from a planted
definition on hardware. Probes covered the two parsers and
`defaultApplies` only; the list builders and publish path were read, not
executed. Whether RetroArch's cfg reader treats a trailing backslash as
an escape is assessed from the written form, not from RetroArch source.
