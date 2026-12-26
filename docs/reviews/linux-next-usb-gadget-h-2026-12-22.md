# Adversarial review: `linux/src/thimsy-session/src/core/UsbGadget.h` (419 lines)

Reviewed at queue base `373eaef6` (sha256 verified against the laptop
worktree). At linux-next tip `6ec58779c` the file gains one constant
(`kSupportedRetries = 12`, used by `modules/Usb.cpp`'s retry window);
nothing else changes, so every finding stands at tip. Review only; no
fixes.

Subject: the USB file-transfer core's whole contract surface — published
keys/paths/timing constants, `GadgetPlan`/`debugState`/
`renderUdhcpdConf`, cable parsing, `gadgetFrom`, the slot types
(`Drive`, `SlotFill`, `SlotTable`, `SlotSync`, `KeptSlot`), the kept
file and `umtprd.conf` renderers, `confString`/`serialFor`, and the
`Connection` state machine's interface. The only inline code is
`isComputer`, `SlotFill::empty`, `SlotTable::at`, `SlotSync`'s
started/want/adopt/have/sent/inStep, and `Connection`'s accessors;
everything else is declarations, defaults, types and comments, so this
review is of the API shape those impose on the implementation and its
callers (`core/UsbGadget.cpp`, `modules/Usb.cpp`, `io/UsbIo.{h,cpp}`,
the usb tests).

Dedupe: the `UsbGadget.cpp` review already covers the implementations
behind these declarations (kept-format round-trip, adopt overwriting,
no act acknowledgement/deadlines, `state()` ignoring
supported/ready/asleep, `gadgetFrom` unknown keys, `serialFor`'s hash,
unchecked slot indices/null out-parameters in `at`/`sent`/`slotPath`,
extcon priority, `confString` backslash, `seed` overwriting); the
`UsbIo.cpp` review covers `debugLink` recording success before the
work (so `debugState(debug, configured)` reading "up" with no link is
filed there — noted below only as the signature that makes it
inexpressible); the usb test reviews cover the suites. What follows is
only what the header itself decides: object lifecycle, defaults,
expressiveness and type choices.

Run evidence (VM, base extracts, sha256-matched to the laptop): the
header plus `UsbGadget.cpp` and libthimsy's `json.cpp` compiled clean
under `-Wall -Wextra -Werror` with ASan+UBSan, and a probe program
verified the behaviours quoted below (copyability and duplicated acts,
the `renderConf` read-only default, the conf's product id against the
debug plan's, `stop()` clearing `supported`, and assignment replacing
a slept connection). No device, configfs, umtprd or Windows-host run;
whether a host actually misbinds on M3's id mismatch is unobserved.

## Verdict

The contract is unusually well documented — nearly every constant,
key and state carries its reason, and the pure-core/io split keeps
sysfs and processes out. The weaknesses are in the type-level
contract: the three stateful classes are freely copyable value types
although each owns something unique (queued acts, a responder pid, a
generation counter), "supported" can only be set by destroying and
replacing the `Connection` (which silently discards its sleep latch),
and two defaults fail open — a forgotten argument renders a read-only
drive read-write and drops the unplaced-drive report the header
promises is logged.

## Medium

### M1. `supported` is constructor-only, so becoming supported means replacing the `Connection` and losing its latches; `stop()` is indistinguishable from unsupported
There is no setter: the module's only route is
`conn_ = Connection(supported, gadget_.cable == "udc")`
(`modules/Usb.cpp:62`, every `ensureSupported` retry). Assignment
discards everything the old object latched — `ready_`, `cable_`,
`asleep_`, `failures_`, and any queued `acts_`. The caller compensates
for ready (re-reads the first-frame key) and cable (`readCable`), but
not for sleep: a connection that was told `sleep()` while unsupported
(the module's PreSuspend step returns early when unsupported, so the
latch is not even set there) and then becomes supported on a uevent,
timer or request in the suspend window comes back awake and, with
ready+cable restored, probe-verified to queue `StartResponder` — a
bound gadget with umtprd frozen across suspend, exactly what the
sleep step exists to prevent. The mirror image: `stop()` sets
`supported_ = false` (implementation), a fact the header comment
("the session stops: the connection ends") does not state, so after
stop the object is indistinguishable from never-supported and any
later `ensureSupported` caller (request, uevent, timer) re-probes,
re-prepares the gadget and can restart file transfer after the
module was stopped; nothing in the type says stop is terminal.
A `setSupported(bool)` that preserves the latches, and a distinct
stopped state, are header-level decisions currently left to caller
folklore.

### M2. `Connection`, `SlotTable` and `SlotSync` are copyable and movable value types, but each owns unique state
No copy/move operations are declared or deleted, and probe-verified
all three are copy- and move-constructible. Copying a `Connection`
duplicates its queued acts (probe: original and copy each yield the
pending `StartResponder` from `take()`) and its responder pid, so two
objects can each order a bind/unbind/stop for one responder; copying
a `SlotTable` duplicates `nextGen_`, so both tables mint the same
generation for different fillings — the generation is the identity
`SlotSync` and the kept file compare, so a copied table defeats the
stale-drive protection the gen exists for; copying a `SlotSync`
forks have/want, and `sent()` on one copy leaves the other believing
an unmount is still owed. No current caller copies (the module holds
one of each and exposes const refs), and assignment is load-bearing
for M1's replacement, which is precisely why the header should say
which operations are meant: delete copy construction (keep assignment
if M1's pattern stays), or make the replacement an explicit
`reset(supported, cableFromUdc)` and delete copy/assign outright.

### M3. `ConfInfo`/`renderConf` cannot express the debug/composite gadget, so `umtprd.conf` always advertises the MTP-only identity
`gadgetPlan(debug)` switches configfs to product `0x0104`,
Misc/IAD class and the "MTP + Debug" configuration while NCM is
linked, expressly "so a computer does not reuse the MTP-only
binding". But `ConfInfo` carries only product/serial/version and
`renderConf` takes no plan or debug flag, so the rendered conf
unconditionally writes `usb_product_id 0x0100` and MTP class 6/1/1
(probe-verified against `gadgetPlan(true).productId == 0x0104`).
The two descriptor sources the host can see — configfs and whatever
umtprd derives from its conf — therefore disagree exactly in the
mode whose whole point is a distinct identity. Whether umtprd's conf
ids reach the wire under FunctionFS, and whether Windows then binds
the cached MTP-only driver against the composite gadget, needs the
device check; that the header makes the consistent rendering
inexpressible does not.

## Medium-low

### M4. Two defaults fail open: `renderConf`'s read-only array and `SlotTable::update`'s unplaced list
`renderConf(info, filled)` with the third argument omitted renders
every filled slot `"rw,removable"` (probe-verified) — the default
for the one array that carries the read-only-for-Nano guarantee
(OA-29) is "writable", so a future caller that forgets it silently
offers a declined/fs-error ext4 drive read-write in the conf (the
slot bind still refuses writes, per the header's own note, but the
conf is what umtprd enforces for the connection's life once bound
rw). Symmetrically, `update(drives)` with `unplaced` defaulted to
`nullptr` silently drops the ids that found no slot, although the
header's slot contract says such a drive "is not offered (logged)".
Both callers pass the argument today; both defaults choose the
unsafe/silent reading of an omission. Removing the defaults costs
nothing at the two call sites.

## Low

- **`GadgetPlan` mixes ownership and duplicates a constant.**
  `functions` is `vector<string>` but `configuration` is a bare
  `const char*` — only string literals are assigned today, and
  nothing in the type says so; a plan built from a temporary's
  `c_str()` dangles into `UsbIo::prepare`. Its `productId` default
  is the literal `0x0100` with the comment "kProductId (below)"
  because `kProductId` is declared 70 lines later: change the
  constant and the default plan silently keeps the old id (they
  agree today, probe-verified). The class/subclass/protocol and
  product fields are plain `unsigned`, so values wider than the
  one/two configfs bytes they become are representable and only
  truncated by `hex2`/`hex4` formatting downstream.
- **Positional bool pairs.** `explicit Connection(bool supported =
  false, bool cableFromUdc = false)` — `explicit` does nothing on a
  two-argument constructor, and the two bools are swappable at the
  one call site with no type error: `Connection(cableIsUdc,
  supported)` compiles and inverts both meanings. Same shape in
  `debugState(bool, bool)`, `ffsMountData(bool, uid, gid)` and
  `seed(slot, id, path, bool)`. Named structs or enums would make
  the swap unrepresentable.
- **No `[[nodiscard]]` on results that must be acted on.**
  `Connection::take()` (dropping it loses Unbind/StopResponder
  acts), `SlotTable::update()` (dropping the changes desyncs binds
  from the table), `SlotSync::pending()`, `gadgetFrom()` and
  `extconCable()` all compile silently when ignored, in a codebase
  built with `-Wall -Wextra -Werror` where the attribute would be
  enforced. `slotOf`'s `kSlotCount` sentinel is the same family:
  `at(slotOf(id))` is UB for a missing id, and only caller discipline
  (present today) checks first.
- **The header drags in `Accounts.h` and re-exports its constants.**
  The only use is `using session::kNanoUid/kNanoGid`, which pulls
  `<map>` and the whole accounts surface into every includer
  (module, io, tests) and republishes the names as `usb::kNanoUid`
  for `using namespace usb` callers to collide with the session
  ones. The uid/gid values belong with the other path/identity
  constants, or the using-declarations could go and callers qualify.
- **Stringly-typed, publicly mutable aggregates.** `Gadget::cable`
  and `maxSpeed` are validated by `gadgetFrom` but remain public
  strings the caller compares against `"udc"` by hand in three
  places; `Drive::kind` is a free string whose unknown values
  `slotKindFor` silently treats as USB drives; `KeptSlot`,
  `SlotFill` and `SlotSync::Message` expose every field, so
  invariants the parsers enforce (slot < 16, path under /storage,
  `then` matching the pending message) are unenforced for any other
  constructor of these values — `sent()` trusts a forged or stale
  `Message` completely (the bounds half is filed in the .cpp
  review; the trust-the-aggregate half is the header's).
- **Two guarantees the comments assign to types that cannot enforce
  them.** The slot contract says mount/unmount messages go out
  "only while the UDC reads configured (SlotSync)", but `SlotSync`
  has no configured input — the gate is caller discipline in
  `flush()`'s three call sites. Likewise `debugState(bool, bool)`
  has no input for "NCM actually linked", so the published "up"
  cannot reflect a failed `debugLink` (filed against UsbIo; the
  signature is why no caller could fix it from outside).

## Cleared

- Include hygiene otherwise: `#pragma once`, self-contained
  declarations, `string_view` for parse inputs, const-ref accessors,
  `slots()` returning a const ref to the static table, and every
  declared constant has at least one real user (checked across
  src+tests) — no dead contract surface.
- The timing/key/path constants are single-sourced between module,
  io and tests (tests advance by `kBindFirstMs`/`kPollMs` rather
  than literals), and the tip's `kSupportedRetries` follows the same
  pattern.
- `Connection`'s accessor set (`active`, `configured`, `responder`,
  `nextDeadline`, `cable`) is exactly what the module's poll/publish
  loop needs, with `kNever` as the deadline sentinel; `Act`/
  `BindResult`/`ReleaseResult` are scoped enums and the module's
  act switch is exhaustive under `-Werror`.

## Refactors, in leverage order

1. Give `Connection` a supported/stopped lifecycle that preserves
   latches (`setSupported`, terminal `stop`), retiring the
   assignment-replacement pattern (M1).
2. Delete copy construction for `Connection`/`SlotTable`/`SlotSync`
   (and assignment once 1 lands) (M2).
3. Pass the `GadgetPlan` (or debug flag) into `renderConf`/
   `ConfInfo` so conf and configfs identities cannot diverge (M3).
4. Drop the fail-open defaults on `renderConf` and `update` (M4).
5. `[[nodiscard]]` on take/update/pending/gadgetFrom/extconCable;
   `std::optional` for `slotOf`; enum/struct wrappers for the bool
   pairs; `configuration` as `std::string` and the plan default
   referencing `kProductId` (move the id constants above the plan).

## Gaps

No device/configfs/umtprd run, so M3's host-visible effect and M1's
suspend-window reachability (whether uevents/requests are dispatched
between the PreSuspend step and actual suspend) are argued from the
call graph, not observed. The usb test suites were not re-run; the
probe compiled the base header+implementation only. Tip assessed by
diff (one added constant) plus its callers, not recompiled.
