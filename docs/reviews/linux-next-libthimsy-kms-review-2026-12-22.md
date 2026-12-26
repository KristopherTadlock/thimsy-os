# Adversarial review: `libthimsy/src/kms.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (491 lines). At current linux-next
tip `3f3bc53d` the file is 556 lines: `uprightPlanes` added, and
`readPlaneType`/`readPlanes` refactored over shared
`eachPlaneProp`/`planeIds` helpers. The base findings below stand
at tip; the tip addition was diffed, not re-reviewed as a subject.
Deduped against PR #160: the dual-screen test review already filed
that `planLeases` does not check `connected` and that the fixture's
two sources of connected truth never diverge; the fake-kms,
menu-kms, bfi-kms and display reviews cover the fake and the
callers. Below is this file itself: the card snapshot, the lease
plan, and the legacy lighting calls.

## Architecture verdict

The shape is right: one small TU over the raw uapi ioctls (no
libdrm), every call through an injectable `IoctlFn` so the fake
card drives the same code, listings that never probe (one mode
asked for, so no EDID read), bounded re-ask when a listing grows
between the two calls, a lease plan that backtracks over CRTC
choice and prefers a primary only one CRTC can use, and errors
that name the ioctl and the object id. `readCard` and `planLeases`
write their out-parameter only on success. Weaknesses are identity
and completeness at the joins: the plan is computed over ids and
`possible_crtcs` masks, not over the encoders, formats and primary
choice a modeset actually needs, and several success answers mean
less than their names say.

## Medium-high

### 1. `assign` backtracks over CRTCs but not over the primary plane

`primaryFor` (`:288-297`) returns one plane — the first whose
`crtcs` is exactly this CRTC, else the first that can be on it —
and `assign` (`:302-316`) tries each CRTC with that one primary.
A valid split can therefore be refused. Probe-verified against a
base extract: connectors A (CRTC 1 only) and B (CRTC 2 only),
primaries P50 on {1,2} listed before P57 on {1,3}. The plan
A=P57, B=P50 exists; `planLeases` returns false with "the card has
no CRTC and primary plane of its own for each of the outputs",
because A takes P50 (neither primary is sole-CRTC, so first-any
wins) and B is left with none, and only A's CRTC choice — of
which there is one — is retried. The sole-CRTC preference covers
the case the test pins (`PlanLeavesAPrimaryForTheCrtcThatNeedsIt`);
overlapping-but-different masks are not exotic on multi-display
SoCs, and the header's promise ("False … when the CRTCs or primary
planes do not go round") is exactly what fails. The fix shape is
to iterate primary candidates inside the backtracking, like CRTCs.

### 2. The plan drops encoder identity, so a planned split can be unmodesettable

`readConnector` ORs every encoder's `possible_crtcs` into one mask
(`:106-114`) and `Card` keeps no encoder ids, no
`possible_clones`, and no current encoder. Two connectors that
share one encoder (a shared encoder is how some SoCs wire a panel
and an HDMI port) each look independently able to drive their
assigned CRTC, `planLeases` succeeds, both leases are created —
leases name connector/CRTC/planes, never encoders — and the
second modeset then fails or steals the encoder, because the one
encoder can feed one CRTC at a time. The same loss applies within
one connector: which encoder provides which CRTC is gone, so
clone restrictions between the two outputs are invisible to the
plan. Nothing downstream re-checks: the session logs a lease
success and hands the game a descriptor whose first modeset is
the first place the conflict can surface.

### 3. Plane formats are never read, so "has a primary plane" is not "can scan out"

`readPlanes` asks for zero format types (`:195`, "the formats are
not asked for") and `Plane` carries only id/type/crtcs. A primary
plane that cannot scan out the framebuffer format or modifier
the lessee will use — an NV12-only or tiled-only primary, a cursor
plane with a small size cap — counts exactly like one that can.
`planLeases` can therefore hand the overlay a lease whose primary
cannot show its buffers, and `freeCrtc` (below) has the same hole
for the legacy path. On the current handhelds the primaries are
general-purpose, which is why this is latent; the API gives a
caller no way to even ask.

## Medium

- **`freeCrtc` does not check for a primary plane.**
  `planLeases` requires one per CRTC; `freeCrtc` (`:393-403`)
  checks only that the connector can use the CRTC and it is not
  in `taken`. The second-screen plan (`SecondScreen.cpp:192`)
  then lights it with legacy `SETCRTC`, which needs the CRTC's
  primary plane: a CRTC with no primary (atomic-only), or whose
  primary is leased to the game, plans cleanly and fails at first
  present. `crtcLit` compounds it: `lit` is `mode_valid` alone
  (`:385-391`), with the CRTC's fb and connectors ignored, so
  "taken" means "has a mode", not "is showing the main screen".
- **`readCard` mutates the caller's descriptor and fails whole
  reads for a lease-only need.** Setting
  `DRM_CLIENT_CAP_UNIVERSAL_PLANES` (`:257-261`) is a one-way
  change to the file description every later user of that fd
  shares — in the home, the same card fd the main display and
  overlay code use, whose plane listings then change shape. And
  if the cap is refused, `readCard` fails entirely, although the
  connector/CRTC/mode information the legacy lighting path needs
  does not require universal planes; only lease planning does.
  The failure mode is "no second screen" where "second screen,
  no leases" was available.
- **`sysIoctl` retries `EAGAIN` forever, with no sleep, timeout or
  cancellation** (`:213-219`). The header cites libdrm, but here
  the callers are a session launch path and a present loop: a
  driver that persistently answers `EAGAIN` (a flip or modeset
  that wants the caller to come back next frame) spins a core
  inside `pageFlip`/`setCrtc` instead of returning the errno
  `FlipChain` is built to handle, and `EINTR` retry likewise
  defeats signal-based shutdown of a stuck call. The same library
  functions behave differently by caller, because Nano's own
  `sysIoctl` copies (`SecondScreenSeam.cpp:98`, `Display.cpp:100`)
  do not retry at all: an `EINTR` that the session rides over
  fails the home's second-screen plan.
- **The card snapshot has no generation.** `readCard` is a dozen
  ioctls with no revalidation: a connector hot-removed between
  `GETRESOURCES` and its `GETCONNECTOR` fails the whole read (the
  launch then gets no leases at all, rather than a plan for the
  outputs that remain), a hot-added one is silently absent, and
  `possible_crtcs` bit positions are resolved against the CRTC
  list from the first call. `Mode` is likewise unbound: it carries
  no connector id, and `setCrtc` accepts any blob of the right
  size (`:413-416`), so a mode read from one connector, or before
  an EDID change, is presented to another with only the kernel's
  refusal to catch it.
- **Connector identity is a name that can collide.**
  `connectorTypeName` is a frozen table (`:222-248`); a connector
  type the table does not know is `"Unknown"`, so two such
  connectors with the same type id are both `"Unknown-1"`,
  `Card::connector` returns the first, and the second is
  unreachable by name — `planLeases`'s named-twice check compares
  pointers, so it cannot see the collision. Probe-verified shape.
  `Connector` also carries no `non-desktop`, writeback or
  link-status flag, so nothing here distinguishes a headset or
  writeback connector from a screen if a caller names it.
- **Unknown or missing plane `type` becomes Overlay.**
  `readPlaneType` maps any value that is not primary/cursor —
  including a future plane type — to `Overlay`, and a driver
  without the property makes every plane an overlay (`:157-163`;
  `kTypeOverlay` is defined and never used). The all-overlay case
  fails lease planning safe, but the mixed case does not: a
  cursor plane whose type is misread is leased to the first
  output as an overlay, and the second output gets no cursor.
  Conversely, a `GETPROPERTY` failure on any property of any
  plane, however irrelevant, fails the whole `readCard`.

## Medium-low

- **Out-parameters and the `IoctlFn` are trusted.** `readCard`,
  `readModes`, `planLeases` and `crtcLit` dereference their
  out-parameter without a null check (only `err`/`why` are
  optional, and the header does not say so); an empty `IoctlFn`
  throws `bad_function_call` and every allocation can throw
  `bad_alloc`, with no exception boundary in the session or home
  callers. Listing counts from the ioctl are used as allocation
  sizes unchecked (`:58-60`, `:91`, `:370`), so a bogus count is
  an unbounded allocation before the bounded retry logic runs.
- **`createLease` validates nothing and ownership is unstated.**
  Empty, duplicated, or connector-less object sets go straight
  to the kernel for a generic refusal; the returned descriptor's
  ownership (caller closes) and the fixed `O_CLOEXEC`-only flags
  (no `O_NONBLOCK` choice for the lessee) are not in the header.
  `revokeLease`/`removeFb`/`setMaster`/`dropMaster` are equally
  bare pass-throughs, which is fine, but then the header's lease
  explanation is the only contract and it does not cover them.
- **`assign` is exponential and recursive in the connector
  count**, and the remaining-planes pass gives every overlay and
  cursor to the first lease that can use it: with more than two
  outputs the later leases are starved of shared planes by
  construction. Documented for two; the API does not limit it
  to two.
- **Error strings can lie about errno.** `fail` reads `errno`
  after the message string is built, and an `IoctlFn` that
  returns -1 without setting `errno` (the contract says it does,
  the fake always does) produces a stale or "Success" suffix;
  `pageFlip` alone guards the zero case. `errno` itself is not
  preserved for callers of the bool functions.
- **`readModes` fields are thinner than they look.**
  `refreshHz` is the integer `vrefresh`, which is 0 for some
  listed modes; `interlaced` conflates interlace and doublescan;
  multiple or zero `preferred` modes are passed through for the
  caller to resolve. `connected` is `connection == 1` only, so
  `DRM_MODE_UNKNOWNCONNECTION` reads as disconnected and the
  second-screen plan refuses a connector that lists modes.
- **`setCrtc` is one connector at 0,0 with no readback.** No
  mirroring one CRTC to two connectors, no panning offset, no
  check that fb/connector ids are non-zero, and success is the
  ioctl's word — the resulting connector/encoder binding is
  never verified, unlike the lease path where the kernel at
  least validates the object set at creation.

## Checked and cleared

Two-call listings re-ask when counts grow, bounded at four tries,
and shrink is handled by resize; no-probe mode reading
(`count_modes` 1 in both calls) matches the comment's claim about
the kernel; CRTC backtracking and the sole-CRTC primary
preference do what the tests pin; duplicate connector names in
one plan request are refused; lease objects are connector, CRTC,
then planes with the primary first; the lease descriptor is
close-on-exec; `setCrtc` refuses a mode blob of the wrong size;
`pageFlip` returns the errno (with an `EIO` fallback) rather than
a bool, so `EBUSY` is distinguishable; connector type names match
the kernel's current enum list for every type it defines; error
messages name the ioctl and object id; `planLeases` not checking
`connected` is already filed in the dual-screen test review and
is not re-raised here.

## Gaps

Static review plus a compiled probe of the base extract
(`planLeases` primary-choice counterexample, duplicate
`"Unknown-1"` name, disconnected-connector plan) against the
system DRM headers; `kms_test` was read, not run, and nothing was
run on a device or against a real card, so encoder sharing,
format limits, `EAGAIN` behaviour and hotplug timing are assessed
from the uapi contracts and call sites, not observed. Whether the
target SoCs' primaries have overlapping-but-different
`possible_crtcs` masks — which decides if finding 1 can bite on
shipped hardware — was not checked against device trees. Tip
assessed by diff; `uprightPlanes` and its test were not reviewed
as subjects.
