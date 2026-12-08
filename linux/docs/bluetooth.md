# Bluetooth on Linux

How Bluetooth works on the Linux build: the daemons, the pairing agent, the keys it shares with
Nano's Bluetooth wizard, and what happens across a sleep. Written, uncompiled (OA-36). Decisions:
`docs/linux/DECISIONS.md` linux-ux-10 to -20, REV5-a to -e, OA-15, OA-30, W7-BT-1 to -12 and
CU-BT-AGENT-1 to -11. Feature row: `docs/linux/FEATURE-GAPS.md` N-3.

## The pieces

| Piece | Where | Licence | What it does |
|---|---|---|---|
| `D35bluetooth` | `board/common/rootfs-overlay/etc/init.d/deferred/` | MIT | Starts D-Bus, `bluetoothd` and `thimsy-btagent` when the device has Bluetooth and the switch is on; stops them in reverse order (`init.md`). |
| BlueZ (`bluetoothd`, `bluetoothctl`) | Buildroot's `bluez5_utils` | GPL-2.0+ / LGPL-2.1+ | The stack. Nano's Network runs `bluetoothctl` for the state, scans, pairing without the agent, trust, connect and remove. |
| `thimsy-btagent` | `src/thimsy-btagent/` | MIT, links libdbus | BlueZ's default pairing agent: takes pairing questions to the wizard and answers with the user's choice; reconnects pads after a wake. |
| Nano's Linux Network | `nano/platform/linux/actions/Network.cpp` | Apache-2.0 | The wizard's and the legacy screen's Bluetooth calls (`nanoplat::Network`). |
| The `BtPairing` seam | `nano/platform/seams/BtPairing.h` | Apache-2.0 | The wizard's discoverable window, its answer to a registration request, a pairing with a PIN. |
| `BtSleep` | `src/thimsy-session/src/modules/` | MIT | Powers the controller off before a suspend and on after the wake (`session.md`, Sleep). |

All of BlueZ, D-Bus and `thimsy-btagent` live in the Bluetooth pack (`bluetooth.erofs`, OA-15):
only the roots of devices whose `device.json` says `"bluetooth": true` get them. The agent links
libdbus, which leaves the tier root with the pack, so `configs/fragments/bluetooth.fragment`
selects it and `tools/bt_pack.py` lists it in `PACKAGES` and `REQUIRED` (rule 3 would fail the
build if it stayed in the root).

## The pairing agent

BlueZ asks the default agent (`org.bluez.Agent1`) whenever a pairing needs an answer: a PIN, a pass
key, whether two codes match, whether to allow a device. Before the agent, nothing answered on Linux:
Nano paired with `bluetoothctl --agent NoInputNoOutput pair`, so a device that needed a PIN or a
code could not be registered, and no other device could register with the handheld.

`thimsy-btagent` registers at `/org/thimsy/btagent` with capability `KeyboardDisplay` (Nano can show
a code and the user can type one), as Android's stack offers. It waits for `org.bluez` on the system
bus and registers again whenever bluetoothd restarts. It handles three kinds of request:

1. **Nano's own pairing.** The wizard's Register (`btWizPairAsync(addr, "--ask")`) reaches
   `Network::btWizPair` on a worker thread. While the agent runs (`sys.thimsy.btagent.ready=1`),
   Nano writes `sys.thimsy.bt.pair_cmd`, and the agent calls `Device1.Pair` itself, so BlueZ asks
   this agent and no other. Each question goes to the wizard in `sys.gammaos.bt.pair_request`
   (`<seq>\t<variant>\t<key>`); the wizard's answer comes back in `sys.gammaos.bt.pair_reply`
   (`<seq> pin <text>`, `<seq> confirm`, `<seq> cancel`, or `cancel` from Back). A code to type on
   the other device is shown through `sys.gammaos.bt.passkey` and `pk_variant`. This is the
   protocol gammaos-net speaks on Android, so the wizard is unchanged. When the pairing ends the
   agent writes `sys.thimsy.bt.pair_result`, and Nano trusts and connects the device as before.
2. **Another device asking to pair** (a phone, a PC, a pad in pairing mode that connects itself).
   Only while Receive Registration Request is open (`sys.gammaos.bt.inbound_open=1`): the request
   goes to `sys.gammaos.bt.inbound` (`<mac>\t<name>\t<variant>\t<key>`), the wizard asks "Accept
   this device?", and its Yes or No comes back in `sys.thimsy.bt.inbound_reply`. A PIN request is
   answered 0000, as Android's accept does. At other times the request is refused at once.
3. **A profile of a device** (`AuthorizeService`, an untrusted device connecting a service):
   allowed for a paired device, the one being paired and one the user just accepted; refused
   otherwise.

A question waits a minute for its answer (Android's prompt gives up then too), then is refused. One
question at a time: a second device asking meanwhile is refused as busy.

### The variants

The wizard reads Android's `BluetoothDevice.PAIRING_VARIANT_*` numbers. The agent maps BlueZ's calls
to them:

| BlueZ call | Variant | The wizard's screen |
|---|---|---|
| `RequestPinCode` | 0 PIN | Pass Key entry with 0000 as the default |
| `RequestPasskey` | 1 pass key | Pass Key entry, the code the device shows |
| `RequestConfirmation` | 2 confirm | "Do the codes match?" |
| `RequestAuthorization` | 3 consent | (inbound only) "Accept this device?" |
| `DisplayPasskey` | 4 display pass key | "Enter this pass key on the device" |
| `DisplayPinCode` | 5 display PIN | as 4 |

### The agent's keys

| Key | Written by | Read by | Value |
|---|---|---|---|
| `sys.thimsy.btagent.ready` | the agent | Nano's Network, thimsy-session's BtSleep | `1` while it is BlueZ's default agent |
| `sys.thimsy.bt.pair_cmd` | Nano (`btWizPair`) | the agent | `<seq>\t<mac>\t<mode>[\t<pin>]`; mode `ask`, `pin` or `auto` |
| `sys.thimsy.bt.pair_result` | the agent | Nano | `<seq> pairing` at once, then `<seq> ok` or `<seq> error:<why>` |
| `sys.thimsy.bt.inbound_reply` | Nano (`btConfirmInbound`, the `BtPairing` seam) | the agent, which clears it | `<mac> accept` or `<mac> reject` |
| `sys.thimsy.bt.resume` | thimsy-session's BtSleep | the agent | a number that changes at each wake |
| `sys.gammaos.bt.pair_request`, `pair_reply` | the agent, the wizard | the wizard, the agent | Android's, as above |
| `sys.gammaos.bt.inbound`, `inbound_open`, `passkey`, `pk_variant` | the agent, the wizard | the wizard, the agent | Android's, as above |

Every value fits Android's 91-byte limit: a long device name is cut. A PIN given in `pair_cmd` sits
in the run directory (tmpfs) for the pairing, as Android's `pair_reply` property holds it.

### Without the agent

An image without the package, or an agent that died: `sys.thimsy.btagent.ready` is not `1`, or the
agent does not take a pair command within 3 s. Nano then pairs as before (no questions, logged), and
registration requests from other devices cannot be accepted.

## The `BtPairing` seam

`nanoseam::btpair` (`nano/platform/seams/BtPairing.h`):

| Call | Android (firmware) | Linux |
|---|---|---|
| `setDiscoverable(seconds)` | `gammaos-net bt discoverable <seconds>` | `bluetoothctl pairable on`, `discoverable-timeout <seconds>`, `discoverable on`; `discoverable off` for 0. Only while Bluetooth runs. |
| `confirmInbound(mac, variant, accept)` | accept: `Network::btConfirmInbound` (gammaos-net `confirm <mac> accept`); reject: `gammaos-net bt confirm <mac> reject` | `sys.thimsy.bt.inbound_reply` |
| `pairWithPin(mac, pin)` | `Network::btWizPair` (gammaos-net `bt pair`) | `Network::btWizPair`, through the agent |

The wizard calls the seam for its discoverable window and its refusal (NanoMenuPS3Menu.cpp's
`btWizStartReceive`, `btWizStopReceive` and the receive screen's No; MENU-A, CU-MENU-A-4), so the
handheld is discoverable on Linux for the window's 120 s and a No answers the agent at once. On
Android the firmware runs gammaos-net's commands as the wizard did before.

## Across a sleep

Android's stack turns the controller off for a suspend and back on after it, and registered pads
come back. On Linux, thimsy-session's `BtSleep` module does the same: before the suspend (after Wi-Fi
stops) `bluetoothctl power off`, bounded at 900 ms; after the wake (after Wi-Fi comes back) the agent
powers the controller on and connects the paired, trusted input devices that are not connected, one
at a time, at most 4, 8 s each, 40 s in all, and stops if the device sleeps again. The agent counts
when `sys.thimsy.btagent.ready` is 1 and `/run/thimsy-btagent.pid` names a live `thimsy-btagent` (a
killed agent leaves its key at 1). Without it the session runs `bluetoothctl power on` alone. With Bluetooth off nothing runs. The doze (a sleep
during a scrape) leaves Bluetooth on, as the screen-off wakelock does on Android.

## Device checks (Phase 0, Bluetooth)

Listed in `TODO.md` under "Catch-up BT-AGENT". The agent and BtSleep wait on facts not read on a unit:
whether `bluetoothctl` in non-interactive mode registers an agent of its own (it should not, since
BlueZ 5.5x; if it does, a request that arrives while Nano's poll runs `bluetoothctl show` goes to
that agent), whether the UART controller survives `power off` and `on` around a suspend on each
family, and how long a pad takes to reconnect after a wake.
