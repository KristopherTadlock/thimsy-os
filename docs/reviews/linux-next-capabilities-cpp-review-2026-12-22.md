# Adversarial review: `nano/platform/linux/Capabilities.cpp`

Queue base `373eaef6` (386 lines, review #457). At `linux-next` tip
`37b9da6ac` the file and `Capabilities.h` are byte-identical to base
(blobs `88be01ad` / `be113ec8` at base, review head and tip), so
every finding below stands at tip. Review only — no fixes, no merges.

Evidence: read the file in full, `Capabilities.h`, the
`nanoplat::Cap`/`Capabilities` seam in `NanoPlatform.h`,
`capabilities_test.cpp` (10 tests), `settings_test.cpp`'s
`EveryCapHasALinuxRule`, `tools/nano-tree/tests/test_registries.py`,
the firmware and host answers (`platform/firmware/Capabilities.cpp`,
`platform/host/FakeCapabilities.cpp`), `NanoLowMem.h`, all seven
`nano/cmake/features.d/*.cmake`, the two `create()` owners
(`LinuxPlatform.cpp:58`, `Settings.cpp:610`), the compat observer
implementation (`nano/compat/src/properties.cpp` `announce` /
`addPropertyObserver` / `removePropertyObserver`), and the
producers of every condition kind: marker installs in package
`.mk` files and the common overlay, `thimsy-prop`'s device-key
derivation, the runtime keys' writers, and the one shipped family
hook (`rk3566`, which does list `perf-max`). Probe-verified the
shapes below by compiling the base extract (blob-hash-checked)
with stub seam/property headers under ASan/UBSan; the shipped
suite was read, not rerun, and no device run was made.

Deduped against prior PR #160 reviews, cited not re-raised: the
`NanoPlatform.h` review (fixed conditions are a construction-time
snapshot while runtime keys flip live; `ShaderStatusEveryCustomType`
always true even with no shader runner; stale `ControlCenter`
"not yet" header claim); the Linux `Settings.cpp` review (two
capability objects — the dispatcher's own `caps::create()` and
`globalShadersShipped()` probe beside the Platform's — can
disagree around a flip; the Bluetooth device-flag dialect
`true`/`1`/`yes`/`on` here vs exactly `true` there); the
`DeviceInfo.cpp` review (the same test-env-redirect-plus-blocking-
`fopen` shape at `THIMSY_DEVICE_JSON`, and `access()`-only node
checks); the `Display.cpp` review (`removePropertyObserver` does
not quiesce an in-flight callback — the same exposure exists
here, see finding 3 for what is specific to this file); the
compat-properties review (observer patterns that can never match
are accepted silently — not reachable here, every key is a valid
exact name); the settings/settings-sys test reviews (detection is
`capabilities_test.cpp`'s, the fragment registry pins names not
sources).

## Verdict

The registry mechanics are the strong part and they hold: 69
rules in `Cap` order, a `static_assert` plus an order check plus
two test suites, so a new capability cannot land without a Linux
answer; `has()` is two atomic loads and nothing else; the
runtime-key initial-read race is closed correctly (observer
registered first, first read stored only by CAS from unknown);
observer keys are exact-match (no trailing `.`/`*`, so no prefix
bleed); `markerPath` refuses traversal spellings; `Count` and
out-of-enum values answer false. What is left is that the
evidence each rule trusts is weaker than the row it shows:
existence is taken for implementation, two construction-time
reads can block or grow without bound, and nothing checks that a
rule's producer or consumer exists at all. No critical or high;
one medium, two medium-low, the rest low. Framing throughout:
this file only gates rows and settings writes, so a false
positive shows a row whose backend then refuses or does nothing,
and a false negative hides a working feature — neither is a
direct exploit, and the session modules re-check their own
markers/keys before acting.

## Medium

### 1. Construction can hang or run out of memory on the files it probes

`LinuxCapabilities`' constructor evaluates every fixed condition
synchronously, and two of those reads are unbounded and blocking:

- `familyHookOffers` (`:351-379`) and `family()` (`:214-225`) use
  plain `fopen` with no `O_NONBLOCK` or regular-file check. A FIFO
  at `<family dir>/<family>/hook` blocks `fopen` forever —
  probe-verified (timeout, no output). `/run/thimsy/family` has
  the same shape. Both paths are root-owned in the shipped image
  (`S01props` writes the family file; the hook is in the board
  overlay), so today this needs a corrupt image, a wedged
  filesystem, or the test-env redirects of finding 5 — but the
  failure mode is Nano never reaching its first frame, with the
  session restarting it into the same hang, and there is no
  timeout anywhere above `create()`.
- The `MemAbove` condition (`:251-261`) reads the whole meminfo
  file into a `std::string` with no size cap. Pointed at
  `/dev/zero` it grows until `bad_alloc` — probe-verified
  (abort under a memory cap). `/proc/meminfo` is small and
  well-behaved; `THIMSY_MEMINFO` is the redirect that makes this
  reachable, and the read happens twice per `create()`
  (`BrowserTabs` and `KeepRunning` each re-read it), and
  `create()` itself runs twice per process (Platform and
  Settings, deduped above).

`DeviceInfo.cpp`'s `boardStopModel` in the same tree already
shows the intended pattern (non-blocking open, regular-file and
owner checks, bounded read); none of it is applied here. Fix
shape: `open(O_NONBLOCK)`, `fstat` regular-file check, and a
small read cap (meminfo's `MemTotal` line and the hook's first
64 lines are both in the first few KiB of any real file).

## Medium-low

### 2. `access()` existence is taken for a working implementation

Every filesystem condition checks existence/readability and
nothing about type or content, probe-verified in each case:

- A marker that is a directory, a FIFO, or a symlink to `/tmp`
  turns its capability on (`access(path, F_OK)` at `:239`).
  Packages install markers with `touch`, so this is a packaging
  mistake away: `mkdir` instead of `touch`, or a marker left by a
  package whose backend was removed, shows the row with nothing
  behind it — including `factory-reset`, `usb-debugging` (with
  its runtime key) and `ota-update`, where the row is the only
  thing standing between the user and a settings write the
  session then has to refuse.
- `globalShadersShipped()` (`:47-54`) is `access(R_OK)` on the
  plane-hook `.so` and on `crt-simple/manifest`. Both being
  directories returns true (probe); so does an empty or truncated
  `.so`, a manifest with garbage in it, or a bundle set missing
  every other shader. `Cap::GlobalShaders` and, with its marker,
  `Cap::CustomShaders` then offer rows whose runner cannot load.
  Readable is also not loadable: no `X_OK`, no ELF check, no
  check that the hook exports anything — the settings dispatcher
  separately trusts the same probe for its shader keys.
- The marker check is `F_OK`, so an unreadable marker still
  counts (defensible for a pure existence marker), but combined
  with the above there is no condition kind that verifies the
  thing a marker stands for is present, only that its name is.

### 3. Observer registration is not exception-safe, and teardown relies on the compat layer's non-quiescing remove

The constructor interleaves observer registration with allocating
fixed-condition evaluation (`:270-293`). If `observers_.push_back`
or a later `evalFixed` allocation throws, the object was never
constructed, so `~LinuxCapabilities` never runs: every observer
registered so far stays registered for the life of the process,
capturing `slot` pointers into the freed `state_` array. The
next write to any of those runtime keys stores through a
dangling pointer. This needs allocation failure during startup,
which is also when finding 1's unbounded meminfo read makes
`bad_alloc` most plausible — the two compose.

Separately, and cited from the `Display.cpp` review rather than
re-raised: `announce` snapshots callbacks and calls them
unlocked, and `removePropertyObserver` does not wait for an
in-flight callback, so destroying a `LinuxCapabilities` while
another process's write is being announced can store into the
object during/after destruction. Production objects live for the
process; the test suites construct and destroy them constantly,
and `Settings`' object is destroyed at shutdown while the store
watcher may still announce.

## Low

### 4. Value dialects disagree with each other, and `atoi` parses past the value

- `DeviceCount` is `atoi(v) >= 2` (`:245`): probe-verified
  `"2abc"`, `"2.0"`, `" 2"`, `"+2"` and `"02"` all read as two
  panels, and `"2147483648"` / a 21-digit count read as fewer
  than two (formally `atoi` overflow is undefined behaviour).
  `thimsy-prop` writes `panels.count` from `device.json`, so the
  realistic input is a catalogue error — a string count, a
  float — silently becoming a two-panel device (Control Center
  and Dual-Stack rows on a one-panel unit, once the session
  splits) or a two-panel device reading as one.
- `truthy` (`:196-198`) is exact and case-sensitive: `1`, `true`,
  `yes`, `on` only. `"True"`, `"TRUE"`, `" 1"`, `"1 "` are false
  (probe). That is the documented device-flag dialect, but the
  same function also decides runtime keys, whose header contract
  is "`1` (or `true`)" (`Capabilities.h:67`) — a writer using
  `yes`/`on` turns a runtime capability on against its stated
  contract, and a writer using `True` (a Python `str(bool)` in a
  boot script is the obvious source) leaves a device flag off.
  One dialect, stated once, shared with the writers, is the fix
  shape; today `Settings.cpp`'s Bluetooth check, this file, and
  the header each state a different one (the Settings half is
  deduped above).

### 5. Five test-env redirects are live in the production binary

`THIMSY_FEATURES_DIR`, `THIMSY_FAMILY_DIR`, `THIMSY_PLANE_LIB`,
`THIMSY_SHADERS_DIR` and `THIMSY_MEMINFO` (`:48-49,252,347,354`)
redirect every filesystem trust root this file has, with no
build-time or run-time gate. Whoever controls Nano's environment
controls its capabilities: a features dir with `factory-reset`,
`usb-debugging` and `ota-update` markers shows those rows; a
family dir with a crafted hook turns on `CpuProfiles`; a meminfo
with a large `MemTotal` turns on `BrowserTabs`/`KeepRunning` on
a low-memory device. No path was found by which a game, app or
share controls the session's environment for Nano, so this is
defence-in-depth rather than a reachable exploit — but the
redirects exist for tests, the test binary is not the shipped
binary, and `THIMSY_SHADERS_DIR` is the only one another
component (the plane hook) also reads. Relative paths are
accepted as-is, so the answer also depends on Nano's working
directory when a redirect is set.

### 6. Nothing checks that a rule's producer or consumer exists

`test_registries.py` checks that every device key has a
documented producer, and `EveryCapHasALinuxRule` checks shape —
but no test checks the other condition kinds, and the table
already contains rules that can never turn on or that nothing
reads:

- `MirrorMode` (`sys.thimsy.display.mirror`, `:143`) and
  `UsbRoleSwitch` (`sys.thimsy.usb.role_switch`, `:161`): no
  writer of either key exists anywhere in the tree outside docs
  and this table. The rows they gate can never show on Linux,
  whatever the hardware does, and the `owner` strings
  ("MIRROR: a mirror path on this device", "MTP-B: the
  controller's role switch") read as implemented.
- `ScreenMap`, `CpuQuickMenu`, `ScreenSaver` and
  `PadTransforms`: their markers (`screen-map`, `cpu-quick-menu`,
  `screen-saver`, `pad-transforms`) are installed by no package
  or overlay, and no production code
  consumes the caps (the one `CpuQuickMenu` test name is the
  rescue menu, not the capability). Four registry rows are dead in both
  directions.
- `MonitorModes` is the opposite: `thimsy-nano` installs the
  marker, and the owner string itself admits "no row reads it".

Some of these are deliberate catch-up placeholders — that is the
registry's purpose — but the registry cannot distinguish
"placeholder, package coming" from "producer renamed last
month", which is exactly the drift the device-key producer check
was added to catch. Extending that check to runtime keys (a
writer exists) and markers (an installer exists), with an
explicit placeholder allowlist, closes it.

### 7. Family and hook parsing are brittle in the false-negative direction

Probe-verified, all with a hook that does offer `perf-max`:

- `family()` trims trailing `\n`, space and `\r` from the
  `/run/thimsy/family` file but not tab, and does not trim the
  `ro.thimsy.family` fallback at all: `"rk3566 "`, `" rk3566"`
  and `"rk3566\t"` all miss the hook. A non-empty garbage family
  file also suppresses the property fallback entirely, and a
  family name longer than 63 bytes is silently truncated to a
  different directory name. Traversal itself is refused (any
  `/`, or a leading `.`), so this is identity brittleness, not
  escape — but `markerPath`'s strict `[a-z0-9_-]+` validation
  shows the intended standard, and `family()` does not meet it.
- `familyHookOffers` reads 512-byte `fgets` chunks and counts
  them as lines: an actions line longer than 511 bytes is split,
  and actions past the split are missed (probe: a 600-byte token
  before `perf-max` reads as not offered). The tag must start at
  column 0 within the first 64 chunks, and tokens are split only
  on space/tab/CR/LF, so `boot,perf-max` does not offer
  `perf-max`. The one shipped hook (`rk3566`) is well inside all
  of these limits; the next family's hook author gets no error,
  just a missing Performance Mode row.

### 8. Conditions are re-probed per rule, so one object can straddle a change

Within a single construction, `globalShadersShipped()` runs
twice, the meminfo file is read twice, the `pad-actions` marker
is accessed four times, and `panels_split`/`usb.supported` each
get two observers. The cost is trivial; the consistency point is
that fixed conditions are not one snapshot — a package install
or removal landing mid-construction can yield `GlobalShaders`
true and `CustomShaders` false (or the reverse) from the same
image state, and the two-object version of this is the deduped
Settings finding. Evaluating each distinct condition once per
object makes the snapshot the header describes
(`Capabilities.h:35-37`) actually atomic.

## Cleared

- Rule-table completeness and order are enforced three ways
  (static asserts, `EveryCapHasALinuxRule`, `test_registries.py`);
  a new `Cap` breaks compilation here and in the firmware switch.
- The runtime-key first-read race is closed: observer first,
  CAS from unknown, so a write racing construction is never
  overwritten by the older read. No rule has two runtime
  conditions, so `has()`'s two loads cannot straddle a pair.
- Observer keys are exact names (no `.`/`*` suffix), so the
  compat layer's prefix matching cannot bleed a neighbouring
  key's write into a capability; the callback ignoring the key
  name is safe for this reason.
- `markerPath` refuses empty, uppercase, slash and `..` names;
  `family()` refuses `/` and leading `.`; neither can escape its
  root. `has()`/`ruleFor()` refuse `Count` and negative values.
- Feature defines are tied to real build switches
  (`features.d`: media/archive/pdf build the code;
  airplane/reset-radios are define-only but their `Radios` seam
  implementation is always linked, and the switches are turned
  on by the same `deps.d/sys.mk` that ships it).
- Every device key (`fan`, `leds`, `touch`, `accelerometer`,
  `slide`, `panels`) has a `thimsy-prop` derivation, and the
  shipped `rk3566` hook lists `perf-max`, so `CpuProfiles` is
  reachable as designed.

## Gaps

Static review plus probe of the base extract with stub property
store; the shipped `capabilities_test.cpp` suite was read, not
rerun, and no device run was made, so marker installs in a built
image, `thimsy-prop`'s actual `panels.count` values per device,
and whether the session ever sets the five `THIMSY_*` redirects
in Nano's environment are assessed from the tree, not observed.
The constructor-exception and teardown races are code-evidence
findings, not probe-reproduced. Tip assessed by blob identity
(empty diff).
