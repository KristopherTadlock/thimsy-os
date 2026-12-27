# Adversarial review: `nano/platform/linux/Settings.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (780 lines). Current linux-next tip
`b7f38abd7` changes one thing: `kAccelTurnKey` is no longer a hand copy
here, it is `display::kAccelTurnKey` from a new `display/AccelKey.h`
(+1 include, 781 lines) — that closes the Accel half of finding 6 and
nothing else. PR #164 (`af0ddc04`) carries the base blob byte-identical,
so every finding survives #164.

Deduped against the NanoProvisionFile review (the other registry that
writes settings files: duplicate identity, success-without-usable,
string-match guards — cited where the same shape recurs, not re-raised),
the NanoMenuSettings/NanoMenuSettingsTree reviews (the rows and bindings
above this dispatcher), the ShareMounts review (share credentials in the
property store) and the initial review's same-uid property trust (games
share Nano's uid, so any key here is readable/writable by a game that
finds the store; that is the documented platform gap, not re-raised —
finding 5 is only about which keys this table classifies as ordinary).
Evidence: full read of the file and `Settings.h`, the firmware and host
implementations of the same seam, every `settings.d/*.inc` present at
base (16 fragments), `settings_test.cpp` (468 lines) and
`settings_reg_nano_test.cpp` (189 lines), `Capabilities.h`,
`actions/SystemActions.cpp` (the radio actions) and `NanoCanvasTurn.h`.
No build or device run: a local execution-risk check on the checkout
barred compiling its content, so text was read as plain text via the
GitHub connector at exact base/tip/#164 blobs.

## Verdict

The fail-closed shape is right and mostly kept: an unknown key, a new
upstream row, another Android process's key — all unsupported, read as
the default, write refused and logged once. The base tables are sorted
and disjoint, the fragment index is order-independent for well-formed
rows, and the special cases (radios, orientation restart, Clock12,
BuildNumber) each carry the reasoning in comments. The weaknesses are
in what the fragment registry does *not* validate — store identity,
prefix scope, duplicate resolution — and in success being reported for
writes whose effect is asynchronous, aliased, or truncated. A fragment
is trusted compile-time code, so these are registry-invariant holes: a
package's mistake is silent and reopens exactly what the fail-closed
table exists to close.

## Medium-high

### 1. A fragment row's store key (`linuxKey`) is never validated: aliasing bypasses every special case

`rowProblem` (`:422-438`) checks the row's own `(source, key)` against
the base tables, but nothing checks where the row *stores* its value.
`resolve` (`:570-575`) takes `linuxKey` as given. So a fragment row can
alias any property in the store:

- `THIMSY_SETTING(Global, "anything", "persist.thimsy.wifi.enabled", AsIs)`
  writes the Wi-Fi switch key directly — no `SystemActions` call, no
  D30net run, no already-on guard (`:680`); the row then reads "on"
  while the radio never started, and the next real toggle-on is
  swallowed by the already-on check.
- A row storing into `persist.gammaos.nano.orientation` bypasses the
  restart logic, which is keyed on the *row's* key
  (`homeOrientation`, `:639`), not the store key: the home keeps the
  old turn and nothing restarts it.
- Two rows may store into the same property with different encodings
  or gates ("one row per setting" is checked by `(source, key)` only,
  `:459-467`); a gated row and an ungated row over one store make the
  gate decorative. The same applies to aliasing `ro.*` keys, the
  padd/session keys, `persist.sys.locale`, or another fragment's
  store.
- `linuxKey` is not checked for shape either: a key with spaces, `=`
  or over the store's name limit resolves as supported
  (`supports()` true) and then every write fails in `property_set`
  and every read returns the default.

At base no fragment aliases anything (all 16 checked: `linuxKey` is
`""` or a `persist.thimsy.*`/`ro.thimsy.*` key of its own), so this is
the invariant the next package can break silently — the same class the
ProvisionFile review found in `validRule`, fixed there at tip, still
open here.

### 2. Prefix rows reopen whole namespaces, and are exempt from the base-table check

`rowProblem` skips the base-table overlap check for `PropPrefix`
(`:435`), and nothing bounds what a prefix may cover. The one prefix
at base is `persist.gammaos.share.` (shares.inc, gated
`NetworkShares`) — every share key, including other shares' host and
stored-password keys, is readable/writable through the dispatcher with
none of NanoShareConfig's validation. The shape generalises badly: a
`persist.gammaos.nano.` prefix would silently support every key the
base table deliberately excludes (`ctrl_screen`, `emu_sd`,
`screencal.*`, the orientation key without its restart), and a `ro.`
prefix would make read-only system state "supported" and writable
wherever the store allows it. A prefix row also cannot be read-only
(`PropPrefix` has no read-only variant), so a namespace that is safe
to show but not to write cannot be expressed. The fail-closed promise
in `Settings.h` ("any key not in the table, a new upstream row
included") holds only until a package adds a broad prefix, and
`fragmentProblems()` will not list it.

### 3. Duplicate and shadowed rows resolve by include order, and a gated exact row shadows a working prefix

The header promises "the order of rows and files does not matter"
(`Settings.h:44-45`). For duplicates it does: `buildIndex`
stable-sorts by `(source, key)` and keeps the first of a duplicate set
(`:458-467`), so which row wins — its gate, store key and encoding —
is decided by the `__has_include` order in this file (`:217-313`),
i.e. by which package's fragment is listed first. Duplicate *prefix*
rows are not even dropped: both stay in `idx.prefixes`, a problem is
logged, and the first in include order wins every lookup (`:469-474`),
contrary to the header's "a row that … repeats a setting is left out".

Shadowing is the live version: `fragmentFor` returns an exact row in
preference to any prefix (`:485-496`), and `resolve` then refuses the
setting outright if that row's gate is closed (`:571`) — it never
falls back to a prefix row that would have supported it. So adding a
gated exact row for one key under an ungated (or differently gated)
prefix makes that key *less* supported than its neighbours, and
removing the capability hides a row the prefix package still
implements. The mirror image also holds: an ungated exact row under a
gated prefix stays supported when the feature is absent — a row shown
when nothing acts on it, which the gate exists to prevent.

### 4. The global-shader exception is an open-ended prefix, and a fragment can defeat its one exclusion

`isGlobalShaderKey` (`:164-167`) supports *every* key under
`persist.gammaos.shader.` once the runner ships, including keys no
Linux runner reads and any future SurfaceFlinger-only row upstream
adds — the one place the dispatcher is not fail-closed, by design, but
broader than the runner's actual key set. The single exclusion,
`bp_grace_frames`, is only excluded from this path: a fragment row
naming it (or any shader key) is not rejected by `rowProblem` —
`inBaseTables` does not know the shader family — so with shaders
unshipped a fragment row supports the key anyway, and with shaders
shipped `resolve` checks the shader path before fragments (`:561`),
silently ignoring the fragment row's gate, encoding and read-only
flag. Which registry owns a shader key depends on a filesystem probe
(`globalShadersShipped()`, read once at `create()`).

### 5. Credentials are ordinary preferences in the same store

`kNanoPreferences` includes `persist.gammaos.scraper.sspass` and
`persist.gammaos.scraper.tgdbkey` (`:128,130`), plus `iptv.url` /
`radio.url` (`:82,105`), which routinely carry embedded credentials.
They are kept as plain properties alongside `nav_sounds`, readable by
anything that can read the store and writable through the dispatcher
by any caller that can name the key — no distinction in the table, the
read path, or the log-once refusal set. The same-uid store exposure is
the platform's documented gap (initial review, cited not re-raised);
what is this file's is the classification: a future hardening that
moves secrets out of the property store has no marker to find them by,
and `nanoPreferences()` hands the full list, secrets included, to any
audit or menu code that asks.

### 6. Hand-copied keys across the seam, and two registries of "Nano's own"

The orientation/shown/home-turn keys are string literals here
(`:50-53`) duplicated from `display/Display.h`, the orientation key
again in `orientation-home.inc`, and again in the firmware
implementation; the radio switch keys (`:328-331`) duplicate
`SystemActions.cpp`'s `kWifiEnabledKey`/`kBluetoothEnabledKey`; the
Bluetooth device key (`:333`) duplicates Network.cpp's reading, in a
narrower dialect — exactly `"true"` here (`:662`), while the
capabilities layer's DeviceFlag accepts `true`/`1`/`yes`/`on`
(`Capabilities.h`), so a boot that writes `1` leaves Bluetooth
unsupported here while `Platform::has` claims it. Tip fixes the Accel
key (shared `AccelKey.h`); the rest remain. Drift is silent in both
directions: rename the Display's `shown` value and the orientation
restart simply never fires (or fires on a monitor).

Relatedly, "Nano's own preferences" now live in two registries:
`kNanoPreferences` (61 keys) and fragment `Prop` rows
(`neogeo_layout`, `qs.blacklist*`, `browser_pkg`, the colour keys,
`orientation` itself). `isNanoPreference("persist.gammaos.nano.orientation")`
is false and `nanoPreferences()` omits every fragment key, although
`Settings.h` calls orientation "Nano's own preference" — an audit or
backup built on the exported table misses exactly the newer keys.

## Medium

- **Radio write success is the key, not the radio.** `switchRadio`
  returns true once the action is dispatched (`:669-687`); the action
  sets the switch key synchronously but only logs if that
  `property_set` fails, and the script runs on a worker. If D30net
  fails, the key stays "1", the row reads on, and writing "on" again
  is a no-op by the already-on guard — the failure is unretryable from
  the row and invisible in the read. Wi-Fi also has no device gate:
  unlike Bluetooth (`:662`), `wifi_on` is supported on any device with
  system actions, Wi-Fi hardware or not.
- **Identity is C-string identity.** Table lookups compare
  `key.c_str()` (`lessCStr`, `:335-337`; `compareRow`, `:410`), so a
  key with an embedded NUL — `"persist.gammaos.nano.nav_sounds\0junk"`
  — matches the table entry and writes the real key, while
  `refusedOnce` logs and stores the truncated spelling. A *value* with
  an embedded NUL is silently truncated at the NUL and the write
  returns true (`property_set(r.store.c_str(), stored.c_str())`,
  `:647`). The firmware implementation has the same shape; the seam
  contract states neither.
- **Empty is not unset, except where it is.** An AsIs read bypasses
  `decode` and returns `""` for a stored empty value, not the
  caller's default (`:620-624`); `decode`'s AsIs branch, which would
  return the default, is dead code (`:510-512`). Clock12 and
  BuildNumber ignore the default by design, the host fake returns the
  default for empty, and Android's tables return `""` — so clearing a
  setting restores the default on one platform and sticks as empty on
  another, per encoding.
- **`supports()` over-promises at the edges.** A prefix or shader key
  with an overlong or illegal suffix is supported and then refused by
  the store on every write; a read-only key is supported (for
  reading) with no way to ask which; the orientation row is supported
  with `restartHome == nullptr`, when its effect is silently deferred
  and not even logged on the panel path (`:698-706`).
- **The refusal set grows without bound and logs keys verbatim.**
  `refused_` (`:715`) inserts every distinct unsupported
  `(source, key)` forever, key length unbounded, and `refusedOnce`
  logs the key as given (`:692`) — a caller cycling generated keys
  (a settings tree built from untrusted bindings, a fuzzing row)
  grows Nano's memory and injects newlines into the log. Values are
  never logged, only sizes — that part is right.
- **Two capability objects, two answers.** `LinuxSettings` creates
  its own `caps::create()` (`:610`) and reads `globalShadersShipped()`
  itself, separate from the Platform's capabilities the menus gate
  rows on. Runtime-key caps are observer-updated per object, so
  around a flip the menu can show a row this dispatcher refuses, or
  hide one it would accept; the shader answer can likewise disagree
  with `Cap::GlobalShaders` if the two probes straddle a change.
  Passing the Platform's capabilities in would make one answer.
- **Audit exports disagree with resolution.** `nativeStoreKey`
  returns `""` for the radios although they are kept in switch keys,
  and returns a fragment row's store key whatever its gate (documented)
  but also whatever its kind; `isReadOnlySetting` is true for a gated
  read-only row that `supports()` currently refuses;
  `fragmentSettings()` lists gated rows and puts prefixes after all
  exact rows, not in lookup order. Each is defensible alone; together
  an audit built on them misstates what is supported now.
- **No value domain anywhere.** AsIs stores any string the store
  takes: `font_scale` "banana", a negative `screen_off_timeout`, an
  arbitrary `persist.sys.locale`, an orientation token no choice
  matches (stored, read back verbatim, treated as landscape by
  `homeTurnFor`, and the restart arithmetic runs on it). Consumers
  parse defensively or not at all; the dispatcher that knows each
  key's owner is the one place a domain could be stated, and the
  fragment row has no field for it.
- **Concurrent writes are unserialised.** Only `refused_` is locked.
  Two orientation writes race `turnBefore`/restart; a radio write
  racing the worker's failure path (Bluetooth "no device" writing the
  key back off) can leave key and radio opposite. Callers are mostly
  the render thread today; the seam does not state that.

## Cleared

- Fail-closed core: unknown keys, other processes' keys, `kNone` and
  empty keys are unsupported, read as the default, and a refused write
  stores nothing under any name (settings_test pins each shape).
- Base tables: `kNanoPreferences` (61) and `kSessionSettings` are
  strcmp-sorted, duplicate-free, and disjoint from the padd table;
  the binary searches are sound. Fragment exact lookup
  (`lower_bound` over the sorted index) is correct, and an exact row
  beating a prefix is the right precedence — the gate interaction in
  finding 3 is the problem, not the precedence.
- `rowProblem` does catch: empty key, Android-table rows with no store
  key, prefix keys not ending in `.`, prefix rows with a store key or
  encoding, BuildNumber on a writable row, and fragment rows
  duplicating a base-table setting. `settings_reg_nano_test` fails on
  any problem in the shipped fragments, and at base there are none.
- Clock12's default handling (unset reads "24", as the clocks draw)
  and BuildNumber's composition are careful and tested; BP Grace
  Frames is excluded from the shader path and pinned unsupported.
- The orientation restart compares against the turn actually shown
  (`home_turn`), not the previously stored token, so Auto lag and
  behind-the-back changes still restart; a failed `property_set`
  returns false before any restart is considered.
- Radio reads never block on the live radio state, invalid radio
  values are refused, and the already-on guard correctly avoids
  re-running the non-idempotent D30net start. Write refusals log the
  value's size, never the value.

## Refactors, in leverage order

1. Validate store identity in `rowProblem`: `linuxKey` must be a
   well-formed property name, must not alias a base-table store key,
   a radio switch key, the orientation key, a shader key, or another
   row's store key; one store key, one row, one encoding.
2. Bound prefixes: forbid prefixes overlapping the base families
   (`persist.gammaos.nano.`, `ro.`, the shader prefix), require a
   minimum depth, and add a read-only prefix kind; make `resolve`
   fall back from a gated-off exact row to a supporting prefix (and
   refuse an ungated exact row under a gated-off prefix).
3. Make duplicates order-independent: refuse *all* rows of a duplicate
   set (exact and prefix alike) instead of keeping the include-order
   first, so the header's promise holds and the problem list names
   every offender.
4. Close the shader family to the runner's key set (or a prefix row
   with the same validation as any other), and reject fragment rows
   for shader keys so one registry owns them.
5. Mark secret keys in the table (or move them out of the property
   store) so hardening has a list to work from; share the remaining
   hand-copied keys (Display shown/home-turn, radio switch, Bluetooth
   device) the way tip shared the Accel key, and use one device-flag
   dialect.
6. One capabilities object: pass the Platform's into `create()`
   instead of probing again; cap or expire the refusal set and
   sanitise logged keys; state the seam's threading and empty-value
   contract in `Settings.h`.

## Gaps

No build or device run (execution-risk check on the checkout; plain
text via the GitHub connector at exact blobs). Whether the property
store refuses overlong/illegal names exactly as assumed, what
`thimsy-prop boot` writes for the Bluetooth device key, and which
shader keys the Linux runner actually reads are from the code and
comments, not measured. Fragment rows at tip were not re-read; the
tip delta in this file is the one include/key change noted above.
`settings_test.cpp` and the per-package fragment tests are separate
queue entries, read here only for coverage context.
