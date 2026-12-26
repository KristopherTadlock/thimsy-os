# Adversarial review: `nano/platform/linux/DeviceInfo.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (447 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file is
byte-identical there. Review only; no fixes.

Evidence: read the file, `DeviceInfo.h`, the seam header, Power's
`readBattery`, the Control Center / MTP / settings / board-stop callers,
`deviceinfo_test.cpp`, and the gpu block schema. Deduped against the
NanoControlCenter, NanoMenuMtp, NanoMenuSettings and NanoMenuOta reviews
(caller-side gauge/board-stop handling cited there, not re-raised).

## Verdict

The centre is right: device.json's gpu block is size-capped and its paths
confined to `/sys/` with no `..` component, a named-but-missing devfreq
node or thermal zone falls back to finding by name, load is clamped,
"not read" values are distinct from real zeroes where the seam promises
it, and `boardStopModel` is the careful part — folder and file both
owner-checked, group/other write refused, no link followed, FIFO opened
non-blocking and refused, bounded read. The weaknesses are identity and
latching at the joins: nodes are found once from first matches that are
never re-checked for actually working, several reads on the poll path
can block or parse past what the value means, and storage identity is
inferred from names and `st_dev` rather than mounts. No critical;
several medium-high.

## Medium-high

### 1. Found once, first match wins, and "found" is never verified to work

`deviceNodes()` (201-208) caches the result of the first call for Nano's
whole life. That is the documented design ("the nodes do not change
while Nano runs"), but the first call's *result* is not verified, so a
transient or wrong first answer latches:

- `findDevfreq` (156-164) returns the first name ending `.gpu` (else the
  first containing `gpu`/`mali`) without checking it has a readable
  `cur_freq`. A broken, permission-denied or not-yet-probed first node —
  or a second GPU's node that sorts first — shadows a working one
  forever; the clock gauge stays at its initial value. The block-named
  path does check `access(cur_freq, R_OK)` (241-248) and falls back;
  the by-name path, which is the fallback, does not.
- Even the block check is only `access()`: a `cur_freq` that is a
  directory, or readable-but-unparseable, passes, suppresses the
  fallback, and then `readGpu` fails every poll.
- `block.load` is taken unchecked (266-270): a named load file that is
  missing or unreadable shadows the devfreq node's own `load`, so load
  reads -1 forever instead of falling back — the one field with no
  fallback, unlike devfreq and both thermal zones.
- If the first poll happens before the GPU/thermal drivers have probed
  (or device.json is replaced), the empty/partial answer is kept until
  Nano restarts. `hwMaxHz` likewise freezes whatever
  `available_frequencies`/`max_freq` said at first call.

### 2. Reads on the poll path can block, and numbers parse past their meaning

The seam promises "never blocks on another process" and the Control
Center polls every 500 ms, but every reader here is a plain `fopen`:

- `readSmallFile` (83-98) caps device.json at 1 MiB but opens it
  blocking with no `O_NONBLOCK`/regular-file check: a FIFO at
  `THIMSY_DEVICE_JSON`'s path (or in place of the default) hangs the
  first poll indefinitely. `readLine`/`readLongLong` (101-122) have the
  same shape for the load/temp/cur_freq files, including the
  device.json-named load file — a FIFO or a wedged sysfs attribute
  stalls the poll thread, where `boardStopModel` in the same file
  already shows the non-blocking pattern.
- `readLongLong` is bare `fscanf("%lld")`: overflow is undefined
  behaviour, trailing junk is accepted (intended for Rockchip's
  `45@800000000Hz`, but `45garbage` and `0x10`→0 parse too), and
  `readTempC` (290-294) casts `v/1000` to `int` unchecked. The
  `available_frequencies` loop (253-258) stops silently at the first
  non-number, so one malformed token truncates the ceiling search, and
  falls back to `max_freq`, which is the policy cap, not the hardware
  maximum the gauge labels it as.

### 3. Thermal-zone identity is reconstructed, not kept

`zones()` (167-180) parses the number out of `thermal_zoneN` and
`zoneTemp` rebuilds the path from the integer. A zone directory with a
leading zero (`thermal_zone007`) is read for its type, then its temp is
read from `thermal_zone7/temp` — a different or missing file. The
number is `strtol` cast to `int` with no range check, so a huge suffix
truncates (possibly negative) and rebuilds a nonsense path; duplicate
numbers under different spellings both enter the list and sort as
equals. Real sysfs names are canonical, so this bites fake trees and
future kernels rather than today's units, but the identity the code
found is not the identity it reads. `readLine` also truncates the type
at 127 bytes with no truncation signal, so an over-long type can
prefix-match a named zone.

### 4. Write-buffer mounts are classified by entry name, not by mount

`writeBufferMounts` (345-356) lists every non-dot entry of `/storage`
— files, symlinks, anything — and marks each removable. The MTP caller
stats each, drops non-directories and major-0 devices, and dedupes by
`st_dev`, which saves the file cases, but identity is still the name:

- A symlink inside `/storage` pointing at another internal filesystem
  (rootfs, a second internal partition) is reported as a removable
  drive, so the write buffer sizes/measures it as a card.
- A real mount whose folder name starts with `.` is never listed.
- Two mounts of the same device keep whichever name sorts first, so
  the removable/internal label of the surviving entry depends on
  spelling; `/storage` itself is first, which covers the internal
  case, but two removable mounts of one card keep the first name's
  identity for logging and stat paths.

### 5. Storage places: `st_dev` equality is not "a mount of its own"

`storagePlaces` (358-372) decides the games drive is separate by
`st_dev` differing from the data dir's. A bind mount of a subfolder of
the data partition — a mount of its own, with its own free-space
answer via statvfs on a quota'd bind — is omitted because the device
matches; conversely a games root that is a plain file or symlink onto
another filesystem is included as "Games" without checking it is a
directory. If the data dir itself is missing, it is still returned as
System Storage while a present games drive is dropped by the failed
`stat` of the data dir. The heading/path pair the caller statvfs's is
thus neither "mounts" nor "directories", but "paths whose device
differs".

## Medium

### 6. `readGpuBlock` success and path confinement are weaker than they read

- It returns true for any gpu object, including one whose every field
  was refused or of the wrong type (`asString()` on a number/object
  yields ""), so "block read" and "block usable" are conflated; the
  caller ignores the return anyway, but the test-facing contract
  promises more than it checks. Duplicate keys and unknown-key
  spellings are whatever the JSON reader does, unexamined here.
- `sysPathOk` (125-135) checks components textually: `.` components,
  empty components (`/sys//class/...`), a trailing slash, and `/sys/`
  itself all pass, and symlinks under `/sys/` are followed wherever
  they point — normal for sysfs, but it means the confinement is
  "spelled under /sys/", not "is a sysfs node". The load path can name
  any readable `/sys/` file whose first number is then shown as GPU
  load percent.
- The thermal-zone names are taken unbounded and unvalidated (the
  schema restricts them to `[A-Za-z0-9_.-]+`, the reader does not), and
  a missing named zone is logged with `%s` — a device.json value with
  newlines injects log lines.

### 7. Battery reading is two snapshots with a borrowed identity

`readBattery` (296-307) takes percent/charging/supply-name from
Power's scan, then reopens `voltage_now`/`current_now` by that name.
If the supply is removed and another takes the name between the two,
voltage/current come from a different battery than percent; if it is
simply removed, watts silently read 0 while percent/charging keep
updating from the next scan. `statusKnown` is set true whenever a
battery was found, including when Power inferred charging from a
charger being online because the battery has no status attribute —
the seam's "charging below was read" is then an inference, and the
caller cannot tell. (Power's own first-battery choice is its file's
finding, not re-raised.)

### 8. `boardStopModel`: the checks are strong, the value is not

The ownership/link/FIFO handling is the best in the file. What comes
back is looser: a read error after a partial read returns the partial
model (non-empty, so Nano still powers off, showing a truncated name);
an embedded NUL truncates the model silently; a first line over 127
bytes is truncated with no signal, so two models sharing a 127-byte
prefix are indistinguishable in the message; trailing tabs are kept
(spaces and `\r` are trimmed), so a whitespace-only file with a tab
counts as a stop while one with spaces does not; and only the final
component is `O_NOFOLLOW` — `/run/thimsy` itself being a symlink is
followed, with the owner/write checks on the target folder as the only
guard. None of these let Nano's user forge a stop on a normal boot;
they decide what a genuine-but-odd S04board file makes Nano do.

### 9. System lines trust property text whole

`systemLines` (320-327) concatenates `ro.thimsy.build.version` and
`ro.thimsy.kernel` into the OS line and passes build date and serial
through unvalidated — newlines or control characters in a property
reach the settings screen as-is. The properties are boot-sealed in the
normal flow, so this is a display-integrity note, not an exploit; the
serial is also shown wherever System Information is shown, by design.

## Cleared

- `sysPathOk` does refuse `..` components and non-`/sys/` paths, and a
  refused field falls back to by-name discovery rather than failing.
- Load clamping, cur_freq `> 0` gating, and -1/0 "not read" values
  match the seam's contract; the caller keeps the last gauge on a miss.
- Zone preference order (named zone, then list order, then zone
  number) is implemented as documented, including soc/cpu ordering.
- `boardStopModel` cannot be planted by Nano's user through the folder,
  a symlink, a FIFO, or a group/other-writable file, as far as mode
  bits and ownership show (ACLs beyond the mode mask were not checked).

## Gaps

Static review plus caller/schema reading; no device run, so devfreq/
thermal node shapes, driver probe timing relative to Nano's first
poll, and whether any family's load file can block are assessed from
the code and headers, not observed on a unit. The JSON reader's
duplicate-key and wrong-type behaviour was taken from `asString()`'s
contract, not probed. Tip assessed by diff (empty).
