# Adversarial review: `nano/platform/linux/tests/settings_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (468 lines, 19 tests). The test file
is byte-identical at linux-next tip `3f3bc53d`; the only subject delta
there is `Settings.cpp` taking `kAccelTurnKey` from
`display/AccelKey.h` instead of a hand copy, so every finding stands
at tip.

Deduped against PR #160: the `Settings.cpp` review already filed the
subject defects (fragment store-key aliasing, prefix scope, duplicate
resolution, the open-ended shader prefix, credentials as ordinary
preferences, hand-copied keys and the narrower Bluetooth device-flag
dialect, radio success being the key not the radio, C-string identity,
empty-vs-unset, the unbounded refusal set, no value domain). Those are
cited, not re-raised; this review is about what the test would catch.
Capability *detection* is `capabilities_test.cpp`'s and the fragment
rows are the per-package `settings_*_test.cpp` files' (the header says
so), so gaps those files cover are not claimed here — where a mutation
below is caught by one of them, that is said.

Evidence: the file and its subjects (`Settings.cpp`/`.h`,
`Capabilities.cpp`/`.h`) read in full at base, tip diffed. Built from
a base extract (compat log/properties, libthimsy config/json/atomic/
watch, gtest stand-in) under ASan/UBSan: **19/19 passed**. Two combined
runs of disjoint subject mutations (14 and 6) also passed **19/19**
each; the mutations are named in the findings.

## Verdict

The centre is exact where it names things: a Nano preference, the
rescue and audio-output keys and the padd keys round-trip through the
real store under their own names; Android's tables, unknown keys and
other processes' keys fail closed with nothing stored under any name;
the two native system settings land in the keys Nano reads; both radio
switches go through the actions, refuse a non-boolean, and do not
re-start an already-on radio; Bluetooth hides without the device key
and both radios without the actions; the shader keys follow the
shipped probe; the device name is read-only; and on a fresh store no
capability is claimed. Weaknesses are identity and shape: the tables
are checked for sortedness and family, not for which keys they hold;
the capability rules are checked for shape, not for which rule each
capability has; and several one-dialect presentations (half-shipped
shaders, radio spellings, empty values) leave the neighbouring shape
free to drift.

## Medium-high

### 1. The tables are pinned by family and order, not by identity

`IsSortedUniqueAndNanosOwn`, `PaddsTableIsSortedAndControls` and
`SessionsTableIsSortedAndApart` assert sortedness, non-emptiness, a
prefix family, and (for session) disjointness — never the key list or
a count. Mutation-green in one combined run: adding
`persist.gammaos.nano.ctrl_screen` (the key the subject comment names
as deliberately excluded because inputflinger acts on it) to
`kNanoPreferences`, deleting `persist.gammaos.nano.battpct`, renaming
`persist.gammaos.nano.iptv.url` to `…iptv.url2`, adding a bogus
`persist.gammaos.display.bogus` to the session table, and dropping
the devices and vibration-device keys from `kPaddSettings` (second
run). Only the keys other tests happen to name (nav_sounds,
scraper.region, rescue.always, system_name, the seven padd keys in
`ControlsSettingsAreThimsyPadds`, display.audio) are identity-pinned;
the other ~55 Nano preferences and the rest of the padd table can be
lost, renamed, or joined by an excluded neighbour while every table
test stays green. The disjointness checks are also one-directional:
the session table is checked against Nano and padd, the padd table
against Nano, the Nano table against neither.

### 2. EveryCapHasALinuxRule checks rule shape, not the rule

For each cap it asserts a non-`None` first source, a non-empty owner,
named-source ⇔ non-empty name, a marker path that resolves, the
`sys.thimsy.`/`NANO_FEATURE_` name prefixes, and a `sourceName` that
is not `"?"`; seven first-condition names and two `Never` sources are
pinned. Mutation-green: `Cap::QuickResume`'s marker becoming a device
flag of the same name (name pinned, source not — `capabilities_test`
does catch this one), `Cap::Syncthing` and `Cap::Swap` becoming
`never()` (no test anywhere names those caps), a second condition of
`never()` added to `Cap::SpeakerEq`, `Cap::KeepRunning`'s memory
threshold raised past any device (caught by `capabilities_test`),
`NANO_FEATURE_MEDIA` renamed to a decoy `NANO_FEATURE_BOGUS` (the
`defined` bool still comes from the real macro), an owner string
replaced with wrong text, and `sourceName(Marker)` renamed from
`"marker"` to `"file"` (the docs table's spelling). `ClaimsNothing…`
cannot distinguish these: on a fresh store a wrong rule and a right
one both answer false. Device-flag/count and hook-action names have
no shape check at all (a name with a slash or a dot passes), the
second condition's source is otherwise unconstrained, and
`ruleFor`/`has` for a cap outside the enum are presented only at
`Cap::Count`, never below zero.

### 3. The shipped-shaders probe is presented only whole

`GlobalShaderKeysOnceShipped` creates both the plane library and the
`crt-simple` manifest (both empty files) and checks the keys turn on;
`ClaimsNothing…` points both env vars at nonexistent paths. The
half-shipped shapes — library without bundles, bundles without the
library — are never presented: mutation-green both ways (dropping
either half of `globalShadersShipped()`'s `&&` passes, one per run).
A directory where the library or the manifest should be also passes
`access(R_OK)`, and empty-string env vars (which fall back to the
installed paths) are unpresented. The fixture's own `settings` object
is the not-shipped control only because it was created before the env
vars were set; nothing in the other tests clears
`THIMSY_PLANE_LIB`/`THIMSY_SHADERS_DIR` (or `THIMSY_FEATURES_DIR`/
`THIMSY_FAMILY_DIR`, which feed the fragment gates), so on a machine
where those are set — or where `/usr/lib/thimsy/libthimsy-plane.so`
and the built-in bundles are actually installed —
`KeysAnotherAndroidProcessActsOnAreUnsupported`'s shader row and the
fragment-gated rows answer differently. `ClaimsNothing…` likewise
redirects the marker/family/shader dirs but not `THIMSY_MEMINFO`, so
its memory conditions read the host's real `/proc/meminfo`
(`capabilities_test` does redirect it). The env vars are also set and
unset by hand around `create()`: an assertion failure in between
leaks them into every later test in the process.

### 4. Radio dialects are one spelling each, and the already-off guard is unpresented

Wi-Fi is written `"1"`, `"true"` (already on) and `"0"`; Bluetooth
`"1"`, `"1"` again and `"false"`. Mutation-green: accepting `"on"`/
`"off"` as radio values, widening the Bluetooth device key to accept
`"1"` as well as `"true"` (the subject's narrower dialect is filed in
the `Settings.cpp` review; here the point is the test presents
neither spelling, so the dialect can move either way unnoticed), and
making the already-in-state guard apply only when turning on — a
write of `"0"` to an already-off switch, which must not run D30net's
stop, is never presented for either radio. The switch keys are only
ever read back at `"1"` or unset: a switch key holding `"true"` (or
any other value a script might write) reading as off is unpresented,
as are uppercase/empty/`"01"` write values. `FakeRadios` records only
the two radio switches; its other four actions are empty bodies, so a
settings write that also called `setTimeZone`/`forgetWifiNetwork`
would pass. `UnsupportedWithoutTheSystemActions` checks Wi-Fi's
support and write but not Bluetooth's write or either radio's read.

### 5. ScratchDir failure is unchecked, and aims the store at the filesystem root

The fixture and the two standalone tests use `compat_test::ScratchDir`
without asserting `dir.path()` is non-empty (the shared `StoreTest`
in the same header does assert it). `ScratchDir` leaves `path_` empty
when `mkdtemp` fails, and `storeOptions` then builds
`/persist.props` and `/run`: on a machine where the test runs as root
with a bad `TMPDIR`, the suite initialises its property store at the
filesystem root and in `/run` instead of failing, and
`GlobalShaderKeysOnceShipped` creates `/libthimsy-plane.so` and
`/builtin/crt-simple/manifest`. By construction from
`compat_test_util.h`; not executed here (this VM runs as root, the
privileged case).

## Medium

- Refusal logging is asserted by comment only:
  `AndroidSettingsTablesAreUnsupported` writes each row twice
  ("again: still refused, logged once") but nothing captures the log;
  mutation-green: removing `refusedOnce`'s dedupe so every refused
  write logs. The same holds for the read-only and unsupported
  refusals elsewhere in the file.
- Empty and boundary values are unpresented: writing `""` to a Nano
  preference and reading it back (mutation-green: empty reads as the
  default instead of `""` — the subject shape is filed in the
  `Settings.cpp` review, the test pins neither answer), a value of
  exactly 91 and 92 bytes (only 200 is refused), a refused write over
  an existing value, and an over-long key. `AValueTheStoreRefusesFails`
  also never checks the refused value is absent under the key, only
  that the read returns the default.
- `nativeStoreKey` is checked for `screen_off_timeout` and for a
  `kProp` key, not for `font_scale`: mutation-green, returning a
  wrong store key for `font_scale` (the read/write path does not use
  it). Its answers for the radios, `kNone`, and fragment rows are
  unpresented here.
- Unknown-key shapes are three spellings: a known key with a suffix
  (`…nav_sounds.extra`), a prefix of a known key, a trailing space,
  and case variants are never presented, so a lookup that matched by
  prefix or case-insensitively for *supported* keys would pass (the
  table tests would not catch it either, finding 1).
- No test-count or name floor: deleting a whole test is green at 18,
  and the table tests' only floor is non-empty (finding 1).
- `DeviceNameIsReadNotWritten` never reads the key unset (the default
  path), and `AudioOutputIsTheSessions`/`ControlsSettingsAreThimsyPadds`
  check `isSessionSetting` for the one key but not `isPaddSetting`
  for the function-button key, whose table membership is the point of
  its comment.

## Cleared

Round-trips under the real names with the store checked directly, not
just through the dispatcher; fail-closed reads/writes with nothing
stored under Android's name or the key's own; the already-on radio
guard and the `scan` refusal; Bluetooth's device gate and both radios
without actions; the shader prefix alone and other families staying
unsupported when shipped; read-only device name with the hidden About
rows; sortedness of all three tables (the binary searches' premise);
every cap having a rule with an owner, in Cap order, and the seven
plan-named rules' names; no capability claimed on a fresh store
except the always-true shader-status one.

## Gaps

Base extract only (compat log/properties and four libthimsy TUs, not
the full compat/libthimsy archives or `platform.mk`'s guard/sanitizer
harness, though ASan/UBSan were on); mutation evidence two combined
runs, not each isolated; the ScratchDir shape by construction, not
executed; whether the caps mutations named as uncaught here are
caught by suites outside `nano/platform/linux/tests/` was checked by
grep at base, not by running them; tip assessed by diff, suite not
re-run at tip. Extract cleaned up.
