# Adversarial review: `nano/platform/linux/tests/power_test.cpp`

Queue base `373eaef6` (387 lines, review #455). At `linux-next` tip
`37b9da6ac` the delta is small and named: `Power.cpp`/`Power.h` gain
`powerActionClosesGame()` returning true, and the tip's copy of this
suite gains one line asserting it in `PowerActionsAreSessionRequests`.
Everything below is about the base suite and stands at tip; that new
assertion is tip-only and does pin the new seam answer. Review only —
no fixes, no merges. `Power.cpp` itself (338 lines) is still in the
queue, so subject-side behaviour is noted only where this suite fails
to pin it, not filed as a subject finding.

Evidence: full read of the target, `Power.h`/`.cpp`, the
`nanoplat::Power` seam in `NanoPlatform.h`, `SessionKeyWatch.h`,
`ControlKeys.cpp`'s request sequence, `compat_test_util.h`
(StoreTest), `platform.mk` wiring (registered once as `power_test`,
`Power.cpp ControlKeys.cpp`, sanitized; run via `tests/run.sh`'s
nano-platform-linux suite), and the callers that give it meaning
(`LinuxPlatform.cpp` create, `NanoMenuSystem.cpp` battery/brightness/
powerAction, `NanoMenuMtp.cpp` supplies/usbOnline/externalPower,
`NanoMenuInput.cpp` fileTransfer/takePowerHold/screen holds,
`NanoMenuOverlay.cpp` shutdownStarted/takePowerHold, DeviceInfo's
`readBattery` reuse). Built `power_test` alone from a base extract
(blob-hash-verified against base; removed after; memory-guard floors
lowered for the single `-j1` target, leak detection off): **15/15
passed** under ASan/UBSan. 26 targeted mutations of the subject
(Power.cpp, Power.h, SessionKeyWatch.h), each rebuilt and re-run:
**22 survived** (named per finding); four were killed — the three
controls (present check removed, `Full` not charging, DCP classified
as computer) and a first-call-records `FlagWatch`.

Deduped against prior PR #160 reviews, cited not re-raised:
`deviceinfo_test.cpp` (battery supply choice through DeviceInfo,
where deleting `Full` from Power survived — here it is killed, see
Cleared), `NanoPlatform.h` (Linux `setBrightnessViaHal`'s
false-but-publishes and forever-cached `rangeMax_`, `takePowerHold`
coalescing multiple bumps and ignoring same-value rewrites),
`NanoMenuSystem.cpp` (`powerAction`'s unchecked action string),
`NanoMenuSettings`/settings suites (brightness/settings rows), and
`HostControl.cpp` (host harness shape). The findings below are
test-side blind spots with new mechanisms.

## Verdict

A strong suite on the paths it walks: battery capacity/status/clamp/
charge-energy fallback, absent and non-battery supplies, the main
charger kinds, supplies/external-power transitions, saved-brightness
levels, the published backlight level with write-on-change, power
verbs through both the injected and default session request, screen
holds writing none of Android's keys, the transfer hold's full state
matrix, and the power-hold count's once-per-change rule are all
pinned with exact values. But the fake sysfs tree is not shaped like
the device's, whole branches of the charger classification table
never occur, precedence between competing readings is never set up,
and the "writes nothing" claims only check the keys they name.
22 of 26 mutations surviving is the summary. No critical or high;
three medium, the rest medium-low/low.

## Medium

### 1. The fake sysfs tree is not shaped like the device's, and the default root is unpinned

Every supply and backlight node in the fixture is a real directory
with regular files (`put`, `:39-45`). On the device,
`/sys/class/power_supply/*` and `/sys/class/backlight/*` entries are
symlinks into `../../devices/...`. Mutation: adding `O_NOFOLLOW` to
`readAttr`'s open **survived 15/15** — a change that would make every
battery, charger and backlight read fail on hardware is invisible
here. One symlinked supply and one symlinked backlight node in the
fixture would close it. Related absences: a supply entry that is a
regular file, an attribute that is a directory or FIFO (a FIFO would
block `readAttr`'s open), an attribute longer than `readAttr`'s
128-byte buffer (a long `usb_type` list with the bracket past the
cut), and hidden (dot) entries. The device root itself is never
pinned: mutation changing `Options::root`'s default from `""` to a
nonexistent path **survived**, because every sysfs-reading case
passes an explicit root — and the one case that does not,
`BrightnessIsTheStoresLevel` (`:217-234`), calls `create()` with the
default root and `setBrightnessViaHal(128)`, which reads the *host's*
`/sys/class/backlight` for the range and asserts only the false
return. That is a non-hermetic host read whose result varies by
machine, in the suite that is supposed to be the fake-tree one. Fix:
symlink fixtures, and a literal pin for the default root (or a root
seam) instead of reading the host.

### 2. Whole branches of the charger classification never occur

`ChargerKinds` (`:149-163`) and `SuppliesAndOutsidePower`
(`:165-215`) cover Mains, USB with SDP/CDP/DCP/PD chosen, Unknown,
empty `usb_type`, `USB_DCP` and `USB_CDP`. Never occurring, each
mutation **survived**: the old-kernel types `USB_C`, `USB_PD`,
`USB_PD_DRP` and `BrickID` (deleting all four from the Wall list),
`USB_ACA` (deleting it from Computer), `usb_type` choosing `ACA`,
`PD_PPS` or `BrickID` (deleting the last two from the Wall list),
and a `usb_type` with two bracketed values (making `chosen()` take
the last bracket instead of the first). Malformed `usb_type` shapes
are likewise absent: no closing bracket, empty brackets, `[ DCP ]`
with spaces, lowercase `dcp`, `[DCP]extra`. In `readSupplies`, two
further mutations **survived**: setting `externalPower` only for
Computer/Wall kinds (so an online `Wireless`/unknown supply counting
as outside power is unpinned — no such supply is ever online in the
suite), and deleting `"Charging"` from the battery-status list that
counts as outside power (the suite sets `Not charging` and `Full`
with no charger online, never `Charging`). Also absent: a computer
and a wall charger online at once (both flags), an offline DCP
beside an online SDP, `online` values other than 0/1 (2, -1,
garbage), a battery whose capacity is unknown while a charger is
online (`capacityKnown` false with `externalPower` true), and
`supplies().capacity`'s value when unknown. This classification is
what `NanoMenuMtp` uses to decide computer-vs-wall, so a wall
charger reclassified as a computer (or the reverse) ships green
for every type spelling above. Fix: one case per type/usb_type
spelling in the subject's tables, the malformed bracket shapes, and
the both-online / unknown-kind / Charging-status supplies cases.

### 3. Competing battery readings are never set up, so precedence and rounding are unpinned

Each charge source is exercised alone. Mutations that **survived**:
preferring `charge_now`/`charge_full` over a valid `capacity`,
preferring `energy_*` over `charge_*`, and removing the
`+ full / 2` rounding from the pair calculation (the two pair cases
are 75 exactly and 1/3, where truncation and rounding agree). The
first-battery search is similar: `SkipsAbsentAndNonBatterySupplies`
pins present=0 skipped and first-by-name among valid batteries, but
a first present battery with junk or missing charge files followed
by a valid second battery never occurs — mutation returning
not-found at the first chargeless battery instead of continuing
**survived**. Status handling: `Discharging`, `Charging`, `Full`,
`Not charging` and absent are pinned, but `Unknown` (and any garbage
status) never occurs — mutation treating `Unknown` as no-status,
falling back to the external-supply rule, **survived**; the
no-status fallback itself is only ever driven by a USB supply, so
restricting it to USB/Mains (an online Wireless supply no longer
counting) also **survived**. Defaults are unasserted: mutation
changing `BatteryReading::percent`'s not-found default from -1 to 0
**survived** (`NoSuppliesLeavesTheValues` checks `found` and the
object's leave-values behaviour, not the struct), and
`charging`/`supply` defaults are likewise unchecked. Absent shapes:
capacity `87x`/`+87`/empty/huge-overflow (the `parseLong` errno path
falling back to charge pairs), `charge_now` garbage with valid
`energy_*`, negative `now`, `now > full`, a supply with capacity but
no `type` file, lowercase `battery` type, `present` values other
than 0/1/absent. Fix: two-source and two-battery cases with
disagreeing values, a rounding case that separates truncation
(2/3), an `Unknown`-status case with a charger online, and full
default-struct assertions.

## Medium-low / low

### 4. Brightness publication: fallback, cache and clamp are untested

`BrightnessLevelIsPublishedForTheDisplay` (`:236-267`) pins the
255 default, `panel0-backlight` at 1000, write-only-on-change,
negative level to 0, and the key literal. Mutations that
**survived**: a typo in the `lcd-backlight` fallback path (that
node never occurs), accepting a `max_brightness` of 0 instead of
falling through, re-reading the range on every call instead of
caching it in `rangeMax_` (the cache the NanoPlatform.h review
filed subject-side is neither pinned nor contradicted here — a new
object is created after the panel node appears, so first-read
timing is unobservable), and clamping the level to the max (a level
above the max is never published, so `"2000/1000"` vs `"1000/1000"`
is undecided by the suite). Also absent: panel0 junk/negative/
over-`INT_MAX` falling through to lcd, panel0 and lcd both present
(precedence), level exactly at max, and a pre-existing identical
key value suppressing the first write (the observer is installed
after earlier writes, so only the repeat is counted).
`BrightnessIsTheStoresLevel` pins the saved level and bad values,
but `savedBrightness` at exactly 255, whitespace/`+77`/`077` shapes
through the store (only `parseLevel` direct gets `" 255\n"`), and a
huge overflow value are absent. Fix: lcd-only and both-nodes cases,
junk/zero panel max, a same-object max-change case that states the
intended cache semantics, and an above-max level.

### 5. The "writes nothing" claims only check the keys they name

`mirrorBrightness` is checked only by `savedBrightness()` being
unchanged after `mirrorBrightness(90)` (`:224-225`); mutation making
it write a different property key **survived** — a second brightness
record, exactly what the header says Linux must not keep, is
invisible unless it lands on the one key read back.
`ScreenHoldsWriteNothing` (`:313-325`) checks three Android keys
stay unset; mutation making `setScreenHold` write
`sys.thimsy.screen_hold`/`sys.thimsy.overlay_hold` **survived**.
The combinations are also partial: `setScreenHold(true, false)`,
`(false, false)` and `setOwnTimeout(false)` never occur, and the
keys are never pre-set, so clearing a pre-existing value is
unobservable. A property-store write observer (the suite already
uses one for the backlight key) asserting zero writes across these
calls would pin the actual claim. The same shape in miniature:
`PowerActionsAreSessionRequests` never sends `""`, `"shutdown "`,
`"sleep"` or `"poweroff"` as the action, and a throwing
`sessionRequest` handler is untested.

### 6. Power-hold and shutdown edges

The core is well pinned (pre-existing count ignored, once per
change, created-after-start is a hold, fresh object, shutdown
absent/1/0 and cached). Mutation that **survived**: `CountWatch`
reporting on serial change alone, ignoring the value — a same-value
rewrite of `sys.thimsy.key.power_long` (the session rewriting its
count, or a restart writing the same number) is never set up; the
NanoPlatform.h review filed the subject's same-value behaviour,
and this suite does not pin which way it should go. Also absent:
count decreasing/wrapping/restarting (9 → 1), two bumps between
polls (coalescing, cited above), two live objects both taking the
same new count, count set to garbage or `""`, shutdown values
`"true"`/`"01"`/`" 1"`/`"1 "` (the FlagWatch trim), shutdown
toggling 1 → 0 → 1, and a shutdown flag already `"1"` before the
object is created. (A first-call-records FlagWatch mutation was
killed, so the absent-then-`"1"` sequence is pinned; the
pre-existing-`"1"` first read is the unpinned half.) Transfer-hold
value shapes are thinner than its state matrix: `"01"`/`"true"`/
`" 1 "` transfer values and `"connected "`/case variants through
the object are absent, though the direct helper's trim is pinned.

### 7. Rig soft spots

`put()` (`:39-45`) asserts `fopen` but not `fputs`/`fclose`, and
`mkdirs` ignores every `mkdir` result, so a half-written fixture
fails as a subject assertion elsewhere (recurring across these
suites, noted). Global state is not fixture-owned: `StoreTest`
replaces the property store per test, but ControlKeys' installed
handlers and property observers are global — `DefaultRequest…`
uninstalls at its end and the brightness observer is removed at
its end, but an `ASSERT` failure in between (there is one after
`install()` in `DefaultRequest…`) leaks a handler capturing a stack
vector by reference into later tests. Several cases depend on the
fresh store rather than stating it (request sequence starting at
`1:reboot`, screen-hold keys unset, saved brightness -1), which is
sound only while StoreTest's replacement holds. No count floor
exists for this suite (recurring theme, noted not re-filed):
registration is checked, but deleting a TEST shrinks the summed
platform total green.

## Cleared

- Battery: capacity/status read exactly, `Charging`/`Full` charging
  (deleting `Full` killed here, unlike in deviceinfo_test),
  `Not charging` not, clamp at both ends, junk capacity falling
  back to charge then energy, `energy_full` 0 not found, present=0
  skipped (removing the check killed), non-battery capacity never
  read, first-by-name among valid batteries, no-status fallback to
  an online USB supply, no supplies leaves the caller's values.
- Chargers/supplies: Mains wall, SDP/CDP computer, DCP/PD wall
  (DCP-as-computer killed in two tests), Unknown and empty
  `usb_type` computer, `USB_DCP` wall, `USB_CDP` computer,
  Battery/Wireless none; supplies transitions offline → computer →
  wall, `usbOnline`/`externalPower` agreeing, full/charge-limit
  battery as outside power, Mains online as wall.
- Brightness: saved level from the store key, 0/256/-1/`12x`/empty
  refused, `parseLevel` bounds and trim, published `"<level>/<max>"`
  for 255 and panel0-1000 ranges, screen-off 0, negative to 0,
  write-only-on-change counted by an observer, both key literals.
- Power actions: reboot/shutdown/safemode verbs, recovery/android/
  nullptr ignored, case-sensitive, default request sequence
  `1:reboot` → `2:poweroff` shared with the control keys' dosleep
  request, installed handler receiving both, and (tip only)
  `powerActionClosesGame()` true.
- Holds/transfer: Android screen-hold keys unwritten, transfer
  hold only while connected and moving across six non-connected
  states with a stale `"1"`, both key literals, direct helper trim;
  power-hold once-per-change, pre-existing and created-after-start
  counts, fresh object, shutdown flag set/clear/cache.
- Wiring: registered once in `platform.mk`, built and run
  sanitized in CI via `tests/run.sh`; no skips in the file; the
  four killed mutations above.

## Gaps

- No device run: real power_supply/backlight symlink shapes,
  RK817 charger typing, and session key writers are assessed from
  the code, headers and caller reviews, not observed on a unit.
  The symlink absence in finding 1 is by fixture shape plus the
  `O_NOFOLLOW` mutation, not a device observation.
- Mutations were 26 hand-picked ones, not a mutation-tool sweep;
  leak detection could not run in this VM, and the build needed
  the memory-guard floors lowered for a single `-j1` target.
- Whether any shipped device actually presents the untested
  charger type spellings (`USB_C`/`USB_PD`/`BrickID`/`ACA`) or an
  `lcd-backlight`-only panel was not established from device
  definitions; the findings are what the subject's tables promise
  and the suite does not pin.
- Tip assessed by the three-file diff (the `powerActionClosesGame`
  addition); tip callers were not re-reviewed.
