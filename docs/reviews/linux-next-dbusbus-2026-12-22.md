# Adversarial review: `linux/src/thimsy-btagent/src/io/DbusBus.cpp`

Reviewed at queue base `373eaef6` (1,202 lines). Byte-identical at current
linux-next `5567085d` and untouched by PR #164 (`af0ddc04`), so every finding
stands at tip and survives #164. Review only; no fixes.

## Architecture verdict

The core/io split is the right shape and better than most of the tree: every
pairing/media decision lives in the pure, unit-tested `core/Agent.cpp` and
`core/MediaBridge.cpp` behind the `Bus`/`MediaBus` interfaces, and this file
is only the libdbus glue — agent object, MPRIS player object, registration
and re-registration, ObjectManager parsing, and the poll() integration. It is
single-threaded as claimed, answers to BlueZ are held/taken exactly once, and
the long calls (Pair/Connect/Powered) are asynchronous with answers delivered
after dispatch via `later_`, never inside the call that started them.

The weaknesses are at the boundary this file owns. Registration is one-shot
and never revalidated, while the bus policy shipped beside it lets the whole
`nano` group — Nano, its scraper, and its games — call any BlueZ interface,
including the agent manager that can replace this agent as default. The
"short" calls are synchronous on the daemon's only thread and retry on a
fixed 2 s cadence with no backoff, so a wedged-but-present bluetoothd keeps
the loop blocked a large fraction of the time. Several failure exits
(message construction, `Release`, a failed owner check at start) deliver no
answer and schedule no retry, leaving state stuck until bluetoothd restarts.
And none of this file ever executes in a test: the Makefile/CMake test
targets link the core alone ("the tests need no libdbus"), CI compiles the
program where libdbus exists (`tests/run.sh` thimsy-btagent-program) but
nothing runs it, even though `open()` honours `DBUS_SYSTEM_BUS_ADDRESS` and
a private bus with a fake BlueZ could exercise registration, signal parsing
and the wire signatures end to end.

Deduped, cited not re-raised: the wizard's silent Just-Works downgrade when
this agent is absent/wedged and the stale `sys.thimsy.btagent.ready` trust
(Network.cpp review), legacy-BT auto-accept and PIN-in-property
(NanoMenuSettings review), and the same-uid game/Nano trust collapse in
general (main adversarial review's session critical). What is new here is
the Bluetooth-specific surface of that collapse and this file's own failure
modes.

## Medium-high

### 1. Default-agent registration is one-shot, never revalidated, and the shipped policy lets the `nano` group replace it

`registerAgent()` (`:494-529`) registers and requests default once;
`registered_` then stays true and `sys.thimsy.btagent.ready` stays `1` until
`NameOwnerChanged` or `Release`. Nothing re-asserts or verifies that this
agent is still the default. The policy packed with BlueZ,
`linux/board/common/rootfs-overlay/etc/dbus-1/system.d/thimsy-nano.conf`,
is `<allow send_destination="org.bluez"/>` for group `nano` — every
interface and member, not just the `Device1`/`Adapter1`/`Properties` calls
bluetoothctl needs. Nano, its scraper and its games all run as uid/gid 1000
(`linux/board/common/users.table:5,36`), so any of them that can reach
`/run/dbus/system_bus_socket` can call
`org.bluez.AgentManager1.RegisterAgent` + `RequestDefaultAgent` and become
the default pairing agent, auto-confirming its own pairing (e.g. an attacker
HID device, then `Device1` Trusted/Connect for input injection), or simply
call `Properties.Set` Trusted / `Device1.Pair` / `RemoveDevice` /
`Adapter1.Powered` directly. This daemon would not notice: no signal is
watched for it, `ready` stays `1`, and the wizard keeps trusting the agent
path (the Network review's downgrade is the absent-agent case; this is the
present-but-displaced case). Whether the game jail masks the bus socket is
outside this file and was not verified here; nothing in this file or the
policy distinguishes Nano from a game.

Fix direction: narrow the policy by interface/member (AgentManager1 is the
critical exclusion), and/or move Nano's Bluetooth operations behind this
daemon or the session so `nano` needs no direct BlueZ access; re-request
default (or at least clear `ready`) if displacement can be detected.

### 2. Synchronous calls on the only thread, fixed 2 s retry, no backoff: a wedged bluetoothd stalls pairing, media buttons and SIGTERM

Every "short" call blocks the main loop for up to `kCallTimeoutMs` (1 s):
`findAdapter` (`:596-617`), RegisterAgent + RequestDefaultAgent (`:494-529`),
RegisterPlayer (`:531-581`), `device()` GetAll (`:923-949`), `pairedDevices`
(`:962-983`), `stop()` (`:466-485`). They compose: `registerAgent` is up to
3 s (find + register + default), then `registerPlayer` up to 2 s more in the
same `afterPoll` (`:1182-1183`); `devicePath` is find + GetAll (`:954-960`);
the wake reconnect (`Agent::poweredDone`) calls `pairedDevices()` then a
blocking `device()` per paired device until four input devices are
collected, so a slow-but-answering BlueZ with many paired devices stalls
the loop for seconds inside one `later_` answer. Failure retries are a
fixed `kRetryMs` = 2 s (`DbusBus.h:43`) forever, with a log line each time:
a bluetoothd that accepts calls and never replies keeps this daemon blocked
roughly half the time (2 s of blocking per 2 s retry), delaying the
signalfd (SIGTERM), media-button methods, agent ask deadlines and
`tick()` by seconds at a time. The header's contract ("wait at most
kCallTimeoutMs") is per call, not per loop iteration, and nothing budgets
the composition.

### 3. Several failure exits deliver no answer and schedule no retry; state sticks until bluetoothd restarts

- `pair()`/`connect()` (`:1028-1038`): if `dbus_message_new_method_call`
  returns null (OOM, or a path libdbus rejects — `adapter_` comes from
  BlueZ's object tree), the function returns silently. `pairDone`/
  `connectDone` are never delivered, unlike the send-failure path in
  `asyncCall` (`:996-1011`) which carefully queues the failure. `Agent` has
  no pairing deadline (`tick()` covers only the pending question and the
  resume), so `pairing_` stays active and every later pair command is
  refused `error:busy` for the life of the process. `powerOn` via
  `setProperty` (`:1051-1074`) has the same hole for `poweredDone` (bounded
  only by the resume deadline), and `setProperty` with `replyTimeoutMs <= 0`
  sends no-reply and never answers at all.
- `registerAgent()`/`registerPlayer()` (`:502`, `:545`): a null message
  returns with `retryAt_`/`playerRetryAt_` already cleared to -1 — no retry
  is ever scheduled.
- `Release` (`:671-675`): sets `registered_ = false` and tells the agent,
  but schedules no re-registration and leaves `playerRegistered_` untouched.
  If BlueZ releases the agent for any reason short of bluetoothd dying,
  pairing runs without the agent (ready=0) until the next
  `NameOwnerChanged`, while the media player stays registered.
- `start()` (`:446-452`): a `dbus_bus_name_has_owner` error is freed and
  treated as "no owner"; if BlueZ was in fact already there, no
  `NameOwnerChanged` will ever come and the agent waits forever, with no
  retry armed. The match-then-check ordering is right; the error path
  discards it.
- Argument appending is unchecked throughout (`dbus_message_append_args`
  and the iter appends in `putProps`/`putMetadata`/`setProperty`): on OOM
  the daemon sends argument-less calls (BlueZ errors, retry loop), empty
  method returns where BlueZ expects `s`/`u` (a signature error at the
  pairing moment), or a truncated PropertiesChanged. Same class as above:
  construction failure is not a handled outcome anywhere in the file.

## Medium

### 4. One controller, chosen by sort order, and the unsupported latch can pin the player to the wrong one

`findAdapter()` (`:610-616`) takes the first object with `Adapter1` in
lexicographic path order (hci0, then hci10 before hci2), regardless of
powered state or whether it has `Media1`. Everything else keys off that
one `adapter_`: `devicePath`/`pairedDevices` (prefix-filtered, `:977-981`)
and `powerOn` never see devices on a second controller. The player path
makes it concrete: if hci0 has no `Media1` and hci1 does,
`registerPlayer` gets UnknownMethod/UnknownInterface and latches
`playerUnsupported_` (`:565-572`); the `InterfacesAdded` that would clear
it is filtered by `additionOffersPlayer(adapter_, …)`, which requires the
media interface to appear on the already-chosen adapter — hci1's arrival is
ignored (`:871-877`, MediaBridge.cpp:179-186). Even with `adapter_` empty,
an `InterfacesAdded` for hci1 triggers `registerPlayer`, which re-runs
`findAdapter`, picks hci0 again, and latches unsupported. The comments
contemplate dongles and late-attached UART controllers; the selection logic
defeats exactly those cases when a second controller exists. A stale
`adapter_` is likewise trusted forever: `devicePath` verifies the device
object exists but never clears/refinds a dead adapter, and with the
ObjectManager watch refused (`watching_ == false`, `:438-445`) a controller
swap is never noticed by the agent functions at all (only the player gets
the timer fallback).

### 5. The agent and player objects never authenticate their sender

`onMessage` (`:645-737`) and `onPlayerMessage` (`:740-796`) dispatch on
interface/member alone; `dbus_message_get_sender` is never read. The only
thing standing between a local process and `RequestConfirmation` /
`Cancel` / `Release` / player `Play`/`Next` is the system-bus policy, which
is not in this tree (Buildroot's `system.conf`, BlueZ's `bluetooth.conf`)
and is exactly the file finding 1 shows being widened for `nano`. The
legitimate caller of both objects is only bluetoothd; tracking the
`org.bluez` owner unique name (already watched via `NameOwnerChanged`) and
checking the sender against it is cheap defence in depth for a pairing
boundary. As written, a future policy widening silently becomes a pairing
spoof: a forged `RequestPinCode` for the device being paired in PIN mode
is answered with the user's PIN (`Agent::requestPinCode`), and a forged
`Cancel`/`Release` drops the held request and the ready flag.

### 6. Reply parsing overclaims success; a malformed-but-answered reply suppresses the retry timer forever

`readObjects`/`readDict` (`:145-195`) return true as soon as the first
argument is an array; structurally wrong contents are silently skipped and
produce an empty map. `findAdapter` then sets `*answered = true` (`:606`)
even when parsing yielded nothing, and `registerPlayer` treats
answered-but-no-controller as "wait for InterfacesAdded, no timer"
(`:535-543`) — if the interface was already there and the reply was merely
unparseable (BlueZ version skew, signature change), no signal will come
and the player never registers. Same shape elsewhere: `device()` sets
`known = true` (`:941`) for an empty property dict with no Address;
`pairedDevices()` ignores `readObjects` failure and returns an empty list
indistinguishable from "none paired", ending a wake reconnect silently.
The full-tree `GetManagedObjects` parse is also repeated and uncapped
(every object, interface and scalar property into nested maps, `:120-195`)
on each `findAdapter`/`pairedDevices` call, including every pair command
and resume while no adapter is known; discovered-device count and
remote-controlled names/aliases bound it only through BlueZ.

### 7. `afterPoll` retries before dispatching, and dispatch is unbounded

Retries run before the dispatch loop (`:1182-1188`), so a due
`registerAgent`/`registerPlayer` acts on state that queued messages may
already have invalidated — a queued `NameOwnerChanged` (bluetoothd gone or
replaced) or `InterfacesRemoved` is processed only after up to seconds of
blocking registration calls against the old state, then the dispatch resets
everything and registers again (ready flag flaps, double registration).
Conversely the dispatch loops (`:1185-1186`, `:1194-1195`) have no budget:
the `later_` rounds are capped at 8 but message dispatch is not, so a
flood of matched signals (ObjectManager churn from a flapping controller)
starves the signalfd, agent deadlines and media keys for as long as it
lasts. The matched set is small and the sender is BlueZ, which bounds this
in practice; the asymmetry with the capped `later_` loop is the tell.

## Medium-low / low

- No-reply operations fail invisibly: `setTrusted` (`:1067-1070`),
  `cancelPairing` (`:1040-1047`) and `playerChanged` (`:583-595`) never
  check `dbus_connection_send`'s result or ask for an error reply, so a
  device the user accepted can silently stay untrusted (no auto-reconnect)
  and a cancel can silently not happen. `stop()` skips UnregisterPlayer
  entirely when `adapter_` is empty even if `playerRegistered_` is true
  (`:467`).
- MPRIS surface is approximate and device-untested: no
  `org.mpris.MediaPlayer2` root interface (Identity/Raise/Quit) in the
  introspection or handler; `GetAll` for a wrong interface returns empty
  success, `Get` for a wrong interface returns UnknownProperty, `Set` is
  refused without parsing its arguments, player methods are accepted with
  no interface specified (`:791`), `CanControl` is true while
  Seek/SetPosition/OpenUri return NotSupported, Metadata carries no
  `mpris:trackid`, and Position is emitted in PropertiesChanged, which the
  MPRIS spec discourages (BlueZ may want it; nothing here proves either
  way). Metadata strings are valid UTF-8 by construction (the JSON parser
  rejects invalid UTF-8), but an embedded NUL from a `\u0000` escape
  truncates title/artist/album at `putString`'s `c_str()` (`:214-217`).
- `device()` input detection (`:947-948`) reads Class major-class and the
  `input-` Icon prefix but not the BLE Appearance property, so a BLE HID
  device BlueZ does not icon-tag is never reconnected after wake;
  `pairedDevices()` already parsed every property and discards them, then
  `Agent::poweredDone` re-fetches each device with a second blocking
  GetAll — the interface shape (`vector<string>` paths) forces the double
  fetch and the race between the two reads.
- Exceptions cross C callbacks unguarded: allocations in `addWatch`,
  `onMessage`, `onSignal` and the agent/media callbacks propagate through
  libdbus frames and terminate the root daemon. The destructor
  (`:401-408`) closes/unrefs the connection without unregistering the
  object paths or removing the filter, and pending-call `CallData` holds a
  raw `this`; whether a notify can fire after the object is gone depends
  on libdbus close semantics and was not verified — in `main` the agent
  and media bridge are also destroyed before the bus, with only the
  setAgent/setMedia nulling protecting the callbacks.
- `pollTimeoutMs` casts an int64 wait to int (`:1162`); timer intervals
  come from libdbus so this is theoretical. `addTimeout` arms `due` even
  for a disabled timeout and relies on the toggle callback to re-arm on
  enable (`:1090-1101`).

## Checked / cleared

Private connection with exit-on-disconnect off (`:386-399`); match rules
for `NameOwnerChanged` (arg0-pinned) and ObjectManager, with the
watch-refused fallback logged and timer-backed for the player; full state
reset on owner change including held calls and the unsupported latch
(`:807-831`); hold/take exactly-once replies, double-reply and
reply-after-Cancel both no-op (`:621-643`); Cancel/Release clearing held
requests; async answers delivered via `later_` with error names preserved
(`:1013-1026`); watch removal nulling the polled snapshot so a watch
removed mid-iteration is not handled (`:1083-1086`); due-timeout existence
recheck before handling (`:1173-1180`); `pollTimeoutMs` returning 0 for
queued dispatch and pending answers (`:1146-1149`); path validation in
`device`/`cancelPairing`/`setTrusted` and MAC validation in `devicePath`;
no PIN/passkey logging anywhere in the file; UnknownObject vs
UnknownMethod/Interface distinction for the player (`:552-572`);
`stateNow()` position used for registration and property reads, not the
stale last-sent value; introspection signatures match the handlers
(including DisplayPasskey's `q`); the pure `removalDropsPlayer`/
`additionOffersPlayer` helpers are unit-tested in media_test.cpp — it is
their wiring here that is not.

## Refactors, in leverage order

1. Narrow the bus policy (exclude AgentManager1 at minimum) and/or take
   Nano's direct BlueZ access away; authenticate the sender of agent and
   player calls against the tracked `org.bluez` owner; revalidate or
   re-request default-agent status instead of trusting `registered_`
   forever.
2. Make construction failure a delivered outcome everywhere: one helper
   that builds a call and routes null/append failure to the same
   failure/retry path as send failure; arm a retry (or clear `ready`
   permanently and say so) on `Release` and on a failed owner check.
3. Budget the blocking: backoff on registration retries, a per-iteration
   cap or async short calls, and return `DeviceInfo`s from
   `pairedDevices()` so the wake path does one fetch, not 1+N.
4. Choose the adapter by capability (Media1 present, powered) and allow
   the player and device functions to follow a controller change instead
   of the first-sorted path and the unsupported latch.
5. Validate reply structure before claiming "answered"/"known"; dispatch
   before retries in `afterPoll` and cap the dispatch loop like `later_`.
6. A private-bus integration test (fake BlueZ via
   `DBUS_SYSTEM_BUS_ADDRESS`) covering registration, owner change,
   InterfacesAdded/Removed wiring, agent request/reply signatures and the
   player properties — the core fakes cannot catch any of this file's
   failure modes.

## Gaps

Static review only: no build, no device, no private-bus run, no crafted
BlueZ. Bus-policy reachability (finding 1) and libdbus close/notify
semantics (destructor note) depend on configuration and library behaviour
outside the tree and are stated as such. Dedupe by prior report text.
