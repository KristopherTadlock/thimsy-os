# Adversarial review: `linux/src/thimsy-session/src/core/UsbGadget.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (632 lines). `UsbGadget.cpp` is
byte-identical at current linux-next tip `14b93135`; the header gains
only the `kSupportedRetries` constant/comment and the module/io
consumers change around unsupported-retry bounding. No finding below
is touched at tip.

Deduped against the `usb_gadget_test.cpp` review (duplicate drive ids,
`gadgetFrom` dot-names and type-confused fields, `udcCable` fail-open,
charger-first `pickExtcon`, `mountedDrives` path/unknown-ownership
dialects, `parseKept` field validation and duplicate slots,
`renderUdhcpdConf` interface interpolation, serial golden vector) and
the `usb_test.cpp` review (module wiring over the fake). What follows
is subject-level behaviour those reviews did not file.

Evidence: full read of the file and header at base, the
`modules/Usb.cpp` / `io/UsbIo.cpp` consumers at base, and the
base→tip diff, all via the relay. Static review only: an
execution-risk notice on the local tree limited this pass to
plain-text reading, so nothing was built or run and no device was
involved. Behaviour claims are by construction from the named code
paths.

## Verdict

The pure-decision shape is right: cable parsing, slot assignment,
kept-slot rendering, config rendering and the connection state
machine are host-testable, and the module/io layers own the sysfs,
mount and process effects. The weaknesses are identity that is
narrower than the thing it names (a slot kept by id+path across a
remount, a kept line that cannot represent some ids/paths it emits),
an `adopt()` that overwrites whatever connection exists, and
act-delivery with no acknowledgement or deadline once `take()` has
handed an act out. It is also Linux-only decision code: Android's
gadget handling lives separately in Nano, so cable/slot/config
decisions have no shared home across the two platforms.

## Medium-high

### 1. A slot is kept by id+path across a remount of a different filesystem

`SlotTable::update` (`:176-190` in queue-base numbering, the
keep loop) keeps a filling when id, path, read-only flag and kind
all match. `Drive` carries no mount generation, so a card removed
and reinserted — or unmounted and remounted — between two
volumes.json updates, landing at the same `/storage/...` path with
the same volume id, is indistinguishable from the drive that never
left. The slot keeps its generation, no `Change` is emitted, and
the module never rebinds: the slot bind still pins the old mount,
so the computer is served the detached filesystem (or writes into
it) while Nano sees the new one. The same applies to an ownership
change that does not flip `readOnly` (e.g. `owned` after a decision
that was already writable) and to a relabel: identity is
id+path+ro+kind, and everything else about the drive can change
under a kept slot. A mount generation (or device/inode identity)
in `Drive`, compared in the keep loop, is the missing input.

### 2. `renderKept` emits lines `parseKept` cannot read back

The kept file is the session-restart contract, but writer and
reader disagree on what an id/path may contain:

- A bound drive whose id is `"-"` is rendered as-is; `parseKept`
  rejects bound id `"-"` as the unbound marker, so the line is
  dropped. Adoption then has `have == 0` for a slot the responder
  still shows: no `unmount:` is ever sent for it, and when
  volumes.json is read the same drive can be placed in a second
  slot and offered twice.
- An id or path containing a tab or newline (a storage path is
  label-derived) breaks the six-field line the same way: rendered
  verbatim, dropped or mis-split on parse, with the same
  stale-slot consequence. `mountedDrives` accepts both shapes
  (only empty id and the `/storage/` prefix are checked).

Either the writer must escape/validate, or `mountedDrives` must
refuse ids/paths the kept format cannot carry; today neither side
owns the invariant.

### 3. `Connection::adopt` overwrites a live connection and keeps its queued acts

`adopt(pid, now)` checks only `supported_` and `pid > 0`. Called
over a Starting/Binding/Up/Backoff connection it replaces
`responder_` without emitting `StopResponder` for the old pid
(orphaning that responder), forces `bound_ = true` and
`phase_ = Up` regardless of the gadget's actual bind state, and
clears `asleep_`/`ready_` gates the adopted connection never
passed. It also does not clear `acts_`: acts queued before the
adopt (an `Unbind`, a `StopResponder`, a `Bind`) are still
delivered by the next `take()`, and the module executes
`StopResponder` against its current pid — after adoption, the
adopted responder. The one current caller adopts into a freshly
constructed `Connection`, so this is latent in the API rather than
live, but nothing in the type states or enforces that precondition.

## Medium

### 4. Acts have no acknowledgement and Starting/Binding have no deadline

`take()` is exactly-once delivery with no ack. Once
`StartResponder` is taken, the connection sits in Starting until
`started()` is called; `nextDeadline()` returns `kNever` for
Starting, and `tick()` does nothing there. In Binding, `tick()`
emits `Bind` and sets `bindAt_ = kNever`, so until `bindDone()`
arrives there is again no deadline. A consumer that drops an act,
fails between taking and reporting, or reports to a reconstructed
connection strands the state machine in Starting/Binding forever —
cable changes in extcon mode can end it, but in `cableFromUdc`
mode `setCable` never ends a non-Up connection, so only
sleep/restart/stop recover it. The synchronous module consumer
makes this latent today; the core contract does not defend itself.
Related: `tick()` emits `Bind` whenever `now >= bindAt_`, even
after `bindUntil_` has passed — the bind window is enforced only
on a `Busy` answer, so a late timer attempts a bind the window was
meant to foreclose, and an `Ok` then brings the connection up
outside its window.

### 5. No quiesce delay outside UDC-cable mode

The `kUdcRestartMs` delay exists because the old responder is only
signalled and must close ep0 before a new one starts — but it is
applied only when `cableFromUdc_`. In extcon mode, `restart()`
(debug toggle) ends the connection and `evaluate()` immediately
queues `StartResponder`; a fast unplug/replug does the same via
`setCable`. The new responder is prepared, slot-bound and started
while the old one may still hold ep0 and the message queue; the
2 s bind-retry window is the only thing absorbing the overlap, and
a `prepare` that fails because the old gadget shape is still
bound is logged and continued past by the module. Either the
delay is a property of responder replacement (and belongs in both
modes) or the bind window is the designed absorber — the code
records neither decision.

### 6. `state()` ignores supported/ready/asleep, and Backoff outranks unplugged

`state()` reports `"connecting"` for Down with a computer cable
even when unsupported, before Nano's first frame (`ready_` false),
or asleep — the module blanks the unsupported case, but a
supported device waiting for its first frame publishes
"connecting" indefinitely. In Backoff it reports `failed:<why>`
even when the cable is gone: in UDC mode a responder that dies
while no host is attached leaves the published state at
`failed:responder` (retrying bound-and-waiting) rather than
"unplugged", because the waiting-cable logic only applies to
Up/Starting/Binding. The published state is Nano's user-facing
signal; two of its inputs are not consulted.

### 7. `gadgetFrom` silently defaults unknown keys

Field values are validated strictly (role, cable, max_speed), but
unknown keys are ignored: a device.json typo such as
`"cabel": "udc"` parses cleanly with cable defaulted to `extcon`,
and on a device whose cable is only visible via the UDC the
computer is then never seen, with no `why` anywhere. For a
hand-authored per-device block whose whole validation purpose is
catching authoring errors, key strictness is the missing half.
The same shape: `max_speed` is validated but its combination with
cable/role is not, and `plainName` accepts a leading `-` (a UDC
name that reads as a flag to anything that later shells out with
it — the current io layer does not).

### 8. `serialFor` is not the FNV-1a the header claims, and padding order changes identity

The offset basis `1469598103934665603` is missing a digit against
FNV-1a-64's `14695981039346656037`; the prime is the 64-bit one.
The hash is still a fine deterministic mixer, but the header's
"FNV-1a, 64 bits" is wrong, and anyone reimplementing from the
header (or pinning the golden vector the test review asked for)
gets a different serial for every unit. Separately, trimming runs
before NUL-stripping: `"abc\0\n"` and `"abc"` hash alike, but
`"abc\n\0"` keeps the newline in the hash — the same unit serial
with different device-tree padding order yields two identities.

### 9. Unchecked slot indices and null out-parameters in the public API

`slotPath(slot)`, `SlotTable::at(slot)` (via `slots()[slot]`) and
`SlotSync::sent(m)` index fixed arrays with no bounds check
(`seed()` alone checks); `gadgetFrom` dereferences `why`/`out` and
`extconCable` dereferences `out` unconditionally. All current
callers pass in-range values, so these are latent, but they are
the same class the file elsewhere defends against (parseKept
range-checks its slot), and a future caller feeding a kept-file or
request-derived slot into `sent()`/`slotPath()` gets UB rather
than a refusal.

## Medium-low

- `extconCable` priority: DCP beats CDP/SDP within one extcon, and
  `USB=0` with `SDP=1` still reads as a computer. If a dock or a
  charger-plus-host asserts both, file transfer never starts and
  the state reads "charger"; the priority order is a decision the
  header does not record (the charger-first `pickExtcon` half is
  already filed).
- `confString` strips `"` and `#` but keeps backslash: a product
  name ending in `\` puts a backslash directly before the closing
  quote of the uMTP value. Whether uMTP's parser treats `\"` as an
  escape is not recorded anywhere the header's "fit for a quoted
  value" claim can be checked against.
- `wake()` and `restart()` reset `failures_` unconditionally —
  a wake that was not preceded by sleep, or a debug toggle during
  Backoff, clears the back-off history and retries immediately.
  Plausibly intended for the toggle; unrecorded for wake.
- `ffsMountData` renders `uid=4294967295` for `(uid_t)-1` rather
  than refusing; `toString` maps an out-of-range `Cable` to
  `"none"`, masking the bug that produced it; `retryDelay`
  accepts any int and `failures_` increments without bound
  (overflow is unreachable at one failure per ≥1 s, but the cap
  belongs with the table).
- `SlotTable::seed` overwrites a filled slot silently and accepts
  any id/path/kind combination (a USB drive seeded into the Game
  slot stays until the next `update` evicts it); adoption is its
  only caller and feeds it parsed kept lines.

## Cleared

- Cable/slot/config/connection decisions are pure and host-tested;
  the module/io split keeps sysfs, mounts and processes out of the
  core.
- Read-only-for-Nano propagation (OA-29) is decided here and
  carried through slot fill, kept file and rendered config.
- Back-off table, bind window/retry, steady-state failure reset,
  adopted and UDC-cable lifecycles, and the two-round
  unmount/mount sequencing are coherent as far as they go.
- `confString` truncation does not split a UTF-8 character;
  `parseKept` range-checks slot and bound/shown fields.

## Refactors, in leverage order

1. Add mount identity to `Drive` (generation or device/inode) and
   compare it in the keep loop; a remount at the same path must
   emit a change and rebind.
2. Make the kept format round-trip: escape or refuse tab/newline/
   `"-"` ids and paths at `mountedDrives` or in `renderKept`, and
   pin writer→reader identity in the suite.
3. Guard `adopt()` to a Down, responder-less connection (or end
   the old one explicitly) and clear `acts_` on adopt.
4. Give Starting/Binding a deadline (or an act ack), and enforce
   `bindUntil_` in `tick()` as well as on `Busy`.
5. Decide the responder-replacement quiesce rule for extcon mode
   and record it beside `kUdcRestartMs`.
6. Consult supported/ready/asleep and cable presence in
   `state()`; Backoff with no cable should not publish `failed:`.
7. Reject unknown `usb.gadget` keys in `gadgetFrom`.
8. Fix the `serialFor` offset basis (accepting the identity
   change) or correct the header; strip NULs before trimming.
9. Bounds/null checks on `slotPath`/`at`/`sent`/`gadgetFrom`/
   `extconCable`, matching `seed()`/`parseKept`.

## Gaps

Static review only (execution-risk notice on the local tree):
nothing built or run, no mutations, no device run. Consumers were
read at base; the fake-hardware E2E and `io/UsbIo.cpp` beyond the
prepare/bind paths were not reviewed here. uMTP config-parser
behaviour (backslash) and extcon state combinations are from the
code's own claims, not observed. Tip assessed by diff.
