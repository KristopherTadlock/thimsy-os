# Adversarial review: `nano/platform/host/FakeNetwork.cpp`

Queue base `373eaef6` (386 lines, review #456). At `linux-next` tip
`37b9da6ac` the file and `FakeNetwork.h` are byte-identical to base
(blobs `be430bce` / `73d0aed5` at base, review head and tip), so
every finding below stands at tip. Review only — no fixes, no merges.

Evidence: read the file in full, `FakeNetwork.h`, the
`nanoplat::Network` seam in `NanoPlatform.h`, `fake_network_test.cpp`
(4 tests), `HostConfig.cpp`'s `parseNetwork`, `HostPlatform.cpp`
wiring, `FakeActions.cpp` (the `SystemActions` half of the same
radios), and the consumers that give it meaning (`NanoMenuNet.cpp`
poll, `NanoMenuSettings.cpp` join/await/forget/toggle/BT flows).
Probe-verified the shapes below by compiling the base extract
(blob-hash-checked) with stub seam headers under ASan/UBSan; the
shipped suite was read, not rerun, and no nano-headless scenario
was run.

Deduped against prior PR #160 reviews, cited not re-raised: the
Linux `Network.cpp` / `network_test.cpp` reviews (this fake
diverging from Linux in ≥6 behaviours with no conformance test,
instant answers, bars/security classifiers belonging in shared
pure headers); `NanoPlatform.h` review (`forgetFailedJoin`
returning true for a nonexistent id, `wifiNetState().everConnected
= !wrongKey` counting a never-connected saved network as
ever-connected, `bondedBt()` ignoring radio state); `HostControl.cpp`
review (event channel failing silently — here only what `record()`
does with ordering). Framing: host-only test infrastructure, so
these are scenarios that cannot be expressed, or that pass for
reasons that have nothing to do with the code under test — not
device bugs. That is the whole value of a fake, so a fake that
answers a different state machine than the menu drives is a
medium even though nothing ships.

## Verdict

The centre is careful: every state access is under `mu_`, a Wi-Fi
key and a BT PIN are never recorded (test-pinned), `wifiRefusesKey`
delegates to the shared `nanowifi::passwordRefused`, `connectedNet()`
gates on `inRange`, and the bars thresholds match both real
platforms exactly. What is left is that the fake is two half-fakes
that do not share state, and a join/BT state machine that reports
success-shaped answers for attempts that failed. No critical or
high; one medium, two medium-low, the rest low.

## Medium

### 1. The radio state is split across two fakes that never meet

`FakeNetwork` owns `wifiOn`/`btOn`/saved networks/bonds, but the
menu drives half of that state through `SystemActions`:
`toggleWifiRadio` → `actions->setWifiEnabled`,
`forgetWifiNetwork` → `actions->forgetWifiNetwork`, the Settings
BT toggle → `actions->setBluetoothEnabled`, `connectBtDevice` →
`actions->connectBluetooth` (`NanoMenuSettings.cpp:677-689,1669,1728`).
On the host all four land in `FakeActions.cpp:41-44`, which only
records them. Nothing feeds back into `FakeNetwork`, and there is
no shared state object — `HostPlatform.cpp` creates the two fakes
independently. Consequences a scenario author hits immediately:
script `wifi_on: false` with no saved network (so `autoEnableWifi`
does not fire) and the Wi-Fi screen's toggle-on records
`"wifi on"` while `wifiRadioEnabled()`, `wifiListRadio()` and
`wifiLists()` keep reporting off/empty forever — the
turn-Wi-Fi-on flow cannot be exercised at all. Forget a saved
network and the rescan the menu immediately starts still lists it
saved, and still connected if it was (the header documents forget
as "not seen here", but not that the list then contradicts the
"Removed saved network" message). The Settings BT toggle likewise
never changes `btRadioOn()`/`pollState`, while the wizard path
(`setBtRadio`) does — so the same radio has two toggle paths with
opposite effects depending on which screen the scenario used.
This is the shared-core/seam failure in miniature: one radio, two
owners, and the seam between them is a record string. A shared
host radio-state object (or `FakeActions` forwarding into the
network fake) is the fix shape; until then any scenario covering
toggle/forget is asserting on the record, not on behaviour.

## Medium-low

### 2. `joinWifi` reports connected for attempts that failed, and invents profiles

Probe-verified, in one scripted config (Home connected, Cafe
in range with a scripted key, Away saved out of range):

- Force-joining the already-connected network with a wrong key
  (the Change Password flow) leaves `c_.connected` untouched, so
  `checkWifiJoin` returns `Connected` — it checks connectedness
  before `wrongKey_` — while `wifiNetState` simultaneously says
  `everConnected=false, reason=WrongPassword`. The menu's
  `wifiAwaitOutcome` keys on the connected SSID, so a wrong new
  key passes as a successful change.
- Joining Cafe as open (`security 0`, or OWE `4`) connects with no
  key regardless of the scripted password, and overwrites the
  saved entry's security to 0: `keyOk` trusts the caller's
  security claim over the network's own. A menu bug that
  misclassifies security, or a downgrade path, is invisible here.
- Joining an SSID that is not in the script (manual/hidden join)
  manufactures a saved profile whose scripted password is the
  attempted key, `inRange=false`, so it never connects, never
  appears in `scanned`, `checkWifiJoin` stays `Pending` forever,
  and `wifiNetState` reports `found, everConnected, reason=None`
  (the ever-connected half is the deduped finding; the invented
  profile is this file's). The await loop's silent-no-association
  retry re-joins and gets the same pending, so the scenario burns
  the full budget and fails as a timeout rather than as the
  not-in-range verdict the scan check is meant to produce. The
  same pending-forever shape applies to a wrong key on an
  out-of-range saved network: `wrongKey_` is only inserted when
  `inRange`, so Away with a wrong key is `Pending`, ever-connected,
  no reason.
- The mirror: joining the already-connected network when it is
  not saved returns false (not refused) without saving it, so
  `wifiSavedNow`/`wifiNetState` still say no profile exists after
  a "successful" join.

### 3. Stale join state survives the operations that should clear it

`wrongKey_` is erased only by a successful in-range `joinWifi`.
Probe-verified: join Cafe with a wrong key, then
`connectSavedWifi` its new id — connected to Cafe, yet
`wifiNetState("Cafe")` still reports `everConnected=false,
reason=WrongPassword`, and if the menu later leaves Cafe,
`checkWifiJoin` resurrects the stale `WrongPassword`. And
`forgetFailedJoin` on the currently connected network clears only
`savedId`: probe-verified, the fake stays connected to a network
it no longer has saved (`wifiListRadio`/`checkWifiJoin` still
Connected, `wifiNetState` now not-found), and `wrongKey_` for that
SSID is left behind for the next profile of the same name. Ids
are also recycled: `nextId()` is max+1, so forgetting the highest
id and joining a new network reissues the same id (probe: Cafe
5 → forgotten → NewNet 5), and a stale menu row holding the old
id would `connectSavedWifi` into the new network. (That
`forgetFailedJoin` also returns true for an id that never existed
is already filed in the `NanoPlatform.h` review.)

## Low

### 4. Bluetooth lifecycle: radio-off keeps connections, confirm does nothing, any PIN pairs

`setBtRadio(false)` flips only `btOn`. Probe-verified: a connected
bonded device still reports `connected=true` from `bondedBt()`
while the radio is off (the radio-state half is deduped; the
connected flag is this file's), `btWizDisconnect` while off
returns true, and turning the radio back on resurrects the
connection in `pollState` with no reconnect — so a scenario
cannot express "connections drop when BT is turned off", and the
chooser's want-state logic in `NanoMenuNet.cpp` is exercised
against a radio that never actually drops anything.
`btConfirmInbound` only records: probe-verified, accepting an
inbound pairing bonds nothing and connects nothing, so the wizard
flow that waits for the bond can never complete on the host.
Pairing checks no credential at all — the script has no PIN field,
so `btWizPair(addr, "9999")` bonds and connects (probe), and a
wrong-PIN scenario is inexpressible; pairing an already-bonded
device also succeeds and force-connects it. `unpair`/`disconnect`
ignore `btOn` while `pair`/`connect` check it, so the radio gate
depends on which verb the menu happened to use.

### 5. The record is written before the state it describes, and is global

Most mutators call `record()` before taking `mu_` and before
knowing whether they will succeed, while `autoEnableWifi` and
`forgetFailedJoin` record after the change, under `mu_` (so a
stuck event write stalls every `pollState`/render-thread reader
behind them, where the other paths stall nobody). A scenario
runner that waits for the `{"ev":"net"}` line and then reads
state races the mutation the line announces. Inside `record()`
the vector push (under `gRecordMu`) and the `event()` emission
are not atomic together, so under concurrent menu threads the
record order and the event order can disagree — the two evidence
channels the harness offers can tell different stories. The
record is a process-global cleared by the constructor:
probe-verified, creating a second fake empties the first, still
live, fake's record, and two live fakes interleave into one
indistinguishable list. It also grows without bound for the life
of the process. Record strings embed the raw SSID/address, so an
SSID containing spaces makes `"wifi join A 2 3"` ambiguous to any
parser (the event form is JSON-quoted and safe; the record form
is the one tests compare).

### 6. Snapshot inconsistencies at the edges

`wifiAddresses(true)` gates `ip` on actually being connected but
gates `gw`/`dns`/`dns2` only on the caller's `connected` claim:
probe-verified with Wi-Fi off it returns `ip=""` alongside the
scripted gateway and DNS, a snapshot no real platform produces.
`pollState` accumulates into `btConnected` (`btConnected++`, never
reset) and leaves `wifiBars`/`wifiSsid` untouched when off or
disconnected; the sole caller resets all three each tick and the
seam documents that precondition, so this is fragility rather
than a live bug — but it is exactly the kind a second caller
trips on, and the fake is where a conformance test would catch
it. Duplicate SSIDs/addresses/saved-ids in the script are
accepted silently and resolved first-match (`find`, `device`,
`connectedNet`), except `forgetFailedJoin`, which clears every
entry with the id; a script typo produces a quietly wrong world
instead of a config error (the validation itself belongs to
`HostConfig.cpp`, still in the queue). Scripted impossible
states — connected-but-unbonded BT device, connected SSID with
no matching network — are likewise accepted and then answered
inconsistently across `pollState`/`btListState`/`bondedBt`.

## Cleared

- Threading: all `c_`/`wrongKey_` access is under `mu_`, the
  record under `gRecordMu`; `wifiRefusesKey` is pure and delegates
  to the shared rule. No lock-order inversion found (`mu_` →
  `gRecordMu` in the two record-under-lock paths, never reversed).
- Secrets: Wi-Fi keys and BT PINs are never recorded or emitted
  (PIN collapses to `"pin"`/`"--ask"`), test-pinned for the key.
- `bars()` thresholds are byte-identical to firmware
  `rssiToBars` and Linux `barsOfRssi` (triplicated, but agreeing;
  the shared-header recommendation is already filed).
- `connectedNet()` requiring `inRange`, `wifiLists()` saved
  entries carrying `rssi=-127`/`savedNetId` and scanned entries
  `-1` per the seam, inquiry forcing `connected=false`, and
  `connectSavedWifi` refusing negative ids, radio-off and
  out-of-range all match the documented seam; the menu merge
  sets entry `connected` from `wifiListRadio()`, so the fake not
  setting it is correct.
- `autoEnableWifi` only when off and a network is saved, recorded
  once; `joinWifi` with Wi-Fi off returns true (refused) and
  saves nothing.
- Shared-core/seam shape: host-only file, no platform detail
  leaks into shared code, and it implements the full
  `nanoplat::Network` surface — the divergence is behavioural
  (findings 1–4), not structural.

## Gaps

- Probe driver compiled the base extract (blob-hash-verified)
  with stub seam/`HostControl` headers under ASan/UBSan, clean;
  the shipped `fake_network_test.cpp` suite was read, not rerun,
  and no nano-headless build or scenario was run, so finding 1's
  toggle/forget dead-ends are sized from the wiring, not observed
  as scenario failures. Whether any shipped scenario scripts a
  `network` block at all was checked by grep only (none under
  `nano/platform/host/scenarios/`), which may mean this fake is
  currently exercised only by its unit tests.
- The record/event ordering race (finding 5) is by inspection of
  the locking; no concurrent probe was run, and ThreadSanitizer
  does not run in this VM.
- Real-platform comparison was against the seam contract and the
  two `Network.cpp` implementations' poll/bars code, not a full
  re-read; behaviours the seam leaves unspecified (id recycling,
  pair-already-bonded) are filed as fake-vs-menu expectations,
  not proven platform divergences.
- Tip assessed by blob identity (file and header unchanged at
  `37b9da6ac`); tip consumers were not re-reviewed.
