# thimsy-btagent

The Bluetooth pairing agent (BT-AGENT; `linux/docs/bluetooth.md`). BlueZ asks its default agent
(`org.bluez.Agent1`) every question a pairing needs answered; this program is that agent, with the
capability `KeyboardDisplay`, and takes the questions to Nano's Bluetooth wizard through the keys the
wizard already reads on Android:

- **Nano's own pairing.** The wizard's pairing (`nanoplat::Network::btWizPair` on Linux) writes
  `sys.thimsy.bt.pair_cmd`; the agent pairs the device itself (`Device1.Pair` on its own bus
  connection, so BlueZ asks this agent), puts each question in `sys.gammaos.bt.pair_request` and
  answers BlueZ with `sys.gammaos.bt.pair_reply`, as gammaos-net does on Android. With a PIN the PIN
  answers; with none it answers what it can (PIN 0000, codes confirmed).
- **Another device asking to pair** while Receive Registration Request is open
  (`sys.gammaos.bt.inbound_open=1`): the request goes to `sys.gammaos.bt.inbound`, and the user's
  Yes or No comes back in `sys.thimsy.bt.inbound_reply`. Otherwise it is refused.
- **A profile** of a device (`AuthorizeService`): allowed for paired devices only.
- **A headphone's or car's buttons** (FEATURE-GAPS M-5, CU-BT-MEDIA-1): the agent also exports an
  MPRIS player at `/org/thimsy/btagent/player` and registers it with `org.bluez.Media1`; BlueZ's
  AVRCP target calls its Play, Pause, Stop, Next and Previous, which go to Nano's player as
  `sys.gammaos.nano.media`, and Nano's `sys.gammaos.nano.media.*` keys and
  `/data/system/nano_media_meta.json` become what the remote shows, as NanoMediaBridge does on
  Android (`linux/docs/bluetooth.md`, Media buttons).
- **After a wake**, `sys.thimsy.bt.resume` (thimsy-session's BtSleep module): the controllers are
  powered on and the paired, trusted input devices, then the headphones that were connected at the
  sleep, are connected again, bounded.

`D35bluetooth` starts it after `bluetoothd` and stops it first; it waits for `org.bluez` on the bus
and registers again when bluetoothd restarts. It runs as root, logs to
`/run/thimsy/log/btagent.log`, and exits on SIGTERM. It links libdbus (the reference
implementation, AFL-2.1 or GPL-2.0+, dynamically), so it is in the Bluetooth pack with BlueZ
(decision OA-15, `linux/tools/bt_pack.py`).

Layout: `src/core/` is pure (the decisions in `Agent`, the media player in `MediaBridge`, the key
formats in `Protocol`) and tested over a fake bus (`tests/agent_test.cpp`, `tests/media_test.cpp`,
`tests/protocol_test.cpp`); `src/io/DbusBus.cpp` is the libdbus
side, tested on a bus of the test's own with a small bluetoothd played beside it
(`tests/bus/bus_test.cpp`); `src/main.cpp` the poll loop. MIT (I5): nothing of Nano (`nano/`, Apache-2.0) is copied or
linked; the key formats are written from the wizard's documented behaviour.

Build on the host with `nice -n 19 make -C linux/src/thimsy-btagent -j1 check` (the tests need no
libdbus) and `check-bus` (libdbus and dbus-daemon); the image builds it with CMake (`linux/package/thimsy-btagent`).
