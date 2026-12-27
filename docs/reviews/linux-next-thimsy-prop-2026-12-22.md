# Adversarial review: `libthimsy/tools/thimsy-prop.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (647 lines). The file is byte-identical
at current linux-next tip `fe5b0e7a`, so every finding stands at tip.

Deduped against the `config.cpp`/`config_test.cpp` reviews (persist-file
parsing, secret classification, lock identity) and the Settings review;
store-internal behaviour is not re-filed. What follows is the tool's own
contract: its CLI surface and the `boot` source-merge it alone implements.

Evidence: full read of the tool, `config.h`, the S01props caller and the
26-case `thimsy_prop_test.cpp` suite at base. The tool was also built
standalone from a base extract (ASan/UBSan) and probed; claims marked
probe-verified were observed, the rest are by construction. No device run.

## Verdict

The shape is right: a thin shell over `ConfigStore` for get/set/list/watch,
and a `boot` that merges four sources in precedence order with warnings,
seals `ro.*`, and seeds persist defaults without overwriting choices.
`install.json` is confined to `ro.thimsy.install.*`, device `props` to
scalar `ro.*`, module names and the backlight/touch names are validated,
list/watch redact secrets and escape values, and cross-source conflicts
warn. The weaknesses are at the trust and failure edges: the one
user-writable input is read with the least care of any file in the store,
a partially-written `ro.*` set is sealed anyway, and several merges
resolve collisions silently with exit 0.

## Medium-high

### 1. `install.json` — the user-writable input — is read uncapped, following links, and can hang boot

The comment at `installSource` says it plainly: "install.json is on a
user-writable card partition". Yet it is loaded with `thimsy::readFile`
(`loadJson`), the plain whole-file reader: no size cap, symlinks followed,
no regular-file check. The store itself learned this lesson for
persist.props (`readRegularFile` with `kMaxPersistFileBytes`, O_NOFOLLOW,
FIFO refused — config.h), but `boot`'s inputs never got it. Probe-verified:
an `install.json` that is a FIFO hangs `boot` forever (killed by timeout),
which in S01props means init stalls before family detection with no
warning and no seal. A symlink to `/dev/zero` or a multi-GB file is read
into memory whole, then JSON-parsed, then merged with an O(n²) scan
(`addUnique` per key, then the linear `merged` search per key), so a
crafted install.json with many keys is also a quadratic-time boot delay.
Values face no cap either: `ro.*` is exempt from the 91-byte limit, and a
probe 5,000-character install value was stored verbatim as
`ro.thimsy.install.big`. The same reader serves build.props, device.json
and the defaults file, but those are image files; install.json is the one
an unprivileged writer controls, and it gets identical trust.

### 2. `boot` seals an incomplete `ro.*` set after an I/O failure, and the boot cannot be repaired

The write loop records `failed` on `IoError` but keeps going, and
`sealReadOnly()` is then called unconditionally. Probe-verified: with
`ro/ro.a` pre-created as a directory, `boot` reported the I/O error,
wrote the remaining keys, sealed, and exited 1; a retry `set ro.a` was
refused as read-only and a second `boot` exited 1 with "already sealed".
So a transient write failure (full tmpfs, a racing writer, a stray file
in `ro/`) permanently locks in a partial identity/capability set for the
boot — family, modules, panel keys can be the missing ones — with reboot
as the only remedy, even though the failure was detected and reported.
Sealing with warnings (exit 2) is the documented design; sealing after
`failed` is not distinguished from it. Relatedly, there is no boot lock:
two concurrent `boot` runs both pass the `readOnlySealed()` check, and
the loser's writes fail as read-only warnings against the winner's
values, so the sealed set can be a mix decided by timing.

## Medium

### 3. Collisions and duplicates inside one source resolve silently, exit 0

Cross-source conflicts warn, but within a source `addUnique` drops later
keys without a word, and `sanitizeKeyPart` manufactures collisions:
probe-verified, device.json `{"a.b":"first","a_b":"second"}` stored only
`ro.thimsy.device.a_b=first`, install.json `{"x.y":…,"x_y":…}` likewise,
a duplicated `ro.a` line in build.props kept the first, and an empty
value (`ro.empty=`, or an empty device prop) vanished — all with exit 0
and no warning. Empty also cannot mask: a higher-precedence source
cannot blank a lower one's value, it just abstains. The derived keys
compete in the same silent pool: top-level scalars are added before the
derived block keys, so a scalar `"panels"` or `"touch"` in device.json
would silently beat the derived `ro.thimsy.device.panels`/`.touch`.
For a file whose whole job is naming the device, a typo'd duplicate key
in device.json or build.props producing a silently wrong sealed value
is exactly the failure the warning machinery exists to catch.

### 4. Derived device keys are validated unevenly

The backlight and touch names are carefully checked (port range, charset,
length) and module names are restricted to `[A-Za-z0-9_-]+`, but the
neighbouring derivations accept almost anything. Probe-verified in one
boot, all stored with exit 0: `mount_rotation` values `999` and `-45`
(no range check, unlike `panels.main`'s 0–3), `"sensors":{"accel":false}`
still deriving `ro.thimsy.device.accelerometer=1` (only null is absent),
an empty `"fan":{}` deriving `ro.thimsy.device.fan=1`, and duplicate
module names kept (`"a a"`). `productField` accepts numbers and booleans
for manufacturer/model/brand via `scalarText`, so `"model": true` seals
`ro.product.model=true` into the Android match keys. These keys drive
capability rules in Nano and the session; a malformed device.json should
warn here, at the one place that reads it, rather than present as a
device that has hardware it doesn't.

### 5. build.props outranks the running system for serial and kernel

`runtimeSource` is placed after build.props "so a device.json props entry
cannot stand in for them" — but build.props can. Probe-verified:
`ro.thimsy.serial=SPOOFED` in build.props was sealed as the unit serial
with no warning (the runtime serial was empty, so there was not even a
conflict to warn about), and `ro.thimsy.kernel=fake` lost only because
uname's value differed and triggered the conflict warning. build.props is
an image file, so this is not an attack; it is an identity-integrity
ordering bug — the two keys whose entire value is that they describe
*this* unit and *this* kernel are the two a stale or templated
build.props can silently replace, and DEVINFO/PCFG-A read the serial as
device identity.

### 6. `watch` duplicates overlapping patterns, and its output path can wedge it

Each pattern gets its own observer with no deduplication. Probe-verified:
`watch sys. sys.w sys.w` printed `sys.w=42` three times for one change.
A script watching a prefix plus a specific key — the natural way to use
the documented pattern forms — gets every specific change twice and
cannot tell a duplicate from a second change. The callback also prints
and flushes while holding the mutex the timeout wait needs: a stdout
pipe nobody drains blocks `fwrite`/`fflush` inside the callback, the
watcher thread stalls, and `--timeout` cannot fire because `wait_for`
cannot reacquire the mutex — the timeout that exists to bound the wait
is defeated by the output it was waiting to produce. An invalid pattern
(`bad..pattern`) is accepted and simply never matches, indistinguishable
from a quiet key until the timeout (or forever, without one).

### 7. Stdout write failures are ignored; invalid keys read as unset

`cmdGet`/`printLine` never check `printf`/`fwrite` results.
Probe-verified: `get` and `list` redirected to `/dev/full` both exit 0.
A script capturing `list` to a full disk or a closed pipe sees success
and partial output. Similarly `get bad..key dflt` prints the default and
exits 0, and `list nope.` prints nothing and exits 0: a typo'd key or
prefix is indistinguishable from an unset key, which for the shell
scripts this tool serves (lib.sh reads family/modules through it) turns
a naming mistake into a silently wrong branch rather than an error.

## Medium-low

- `cleanSerial` deletes invalid characters instead of rejecting the
  serial, so distinct device-tree serials (`AB CD`, `ABCD`, `A-BCD`
  variants after truncation at 91 bytes) can collapse to one identity;
  the nvmem scan takes the first sorted device whose compatible matches,
  and the blank check passes a fuse block filled with any repeated
  non-00/non-ff byte. The CRC mix and cell offsets are acknowledged
  guesses in the comments (CU-REG-BUILD), not re-filed.
- Already-sealed `boot` ignores `seedDefaults`' return value and its
  warnings; duplicate boot flags silently last-win; a flag value that is
  itself a flag is taken as a path. `seedDefaults` re-implements the
  store's value limits (NUL, 91 bytes) to pre-filter, so a future limit
  in `trySetDefaults` would refuse the whole map the pre-filter meant to
  save.
- `propsSource` trims value whitespace (Android's rule, documented) and
  drops empty values, so defaults cannot seed an intentionally empty or
  space-padded value; a NUL in a line truncates the warning message at
  the NUL while the line is rejected for other reasons.

## Cleared

`get` printing a secret value is explicit and tested ("get is explicit:
it prints the value, for scripts that need it") while list/watch redact
and escape — not filed. Install confinement to `ro.thimsy.install.*`,
device `props` restricted to scalar `ro.*` with warnings, module-name
and backlight/touch validation, cross-source conflict warnings with
origins, defaults never overwriting a stored choice and seeding even
when sealing fails or already happened, the watch ready-line on stderr
after the inotify rescan, and the 0/1/2/64 exit-code contract all check
out against the suite and the S01props caller.

## Gaps

No device run; S01props/init behaviour read, not observed. The suite
itself (540 lines) was read, not run — probes above are the standalone
build. Whether any consumer depends on duplicate watch lines or on
build.props serial override is from code reading only. Deduped by prior
report text.
