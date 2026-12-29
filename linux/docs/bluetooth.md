# Bluetooth on Linux

How Bluetooth works on the Linux build: the daemons, the pairing agent, the keys it shares with
Nano's Bluetooth wizard, what happens across a sleep, and Bluetooth audio. Written, uncompiled
(OA-36). Decisions: `docs/linux/DECISIONS.md` linux-ux-10 to -20, REV5-a to -e, OA-15, OA-30,
W7-BT-1 to -12, CU-BT-AGENT-1 to -11, CU-AUDIO-BT-1 to -10 and CU-BT-MEDIA-1. Feature rows:
`docs/linux/FEATURE-GAPS.md` N-3, N-5 and M-5.

## The pieces

| Piece | Where | Licence | What it does |
|---|---|---|---|
| `D35bluetooth` | `board/common/rootfs-overlay/etc/init.d/deferred/` | MIT | Starts D-Bus, `bluetoothd` and `thimsy-btagent` when the device has Bluetooth and the switch is on; stops them in reverse order (`init.md`). |
| BlueZ (`bluetoothd`, `bluetoothctl`) | Buildroot's `bluez5_utils` | GPL-2.0+ / LGPL-2.1+ | The stack. Nano's Network runs `bluetoothctl` for the state, scans, trust, connect and remove. |
| `thimsy-btagent` | `src/thimsy-btagent/` | MIT, links libdbus | BlueZ's default pairing agent: takes pairing questions to the wizard and answers with the user's choice; reconnects pads after a wake. Also the media player BlueZ's AVRCP target calls for a headphone's or car's buttons (Media buttons, below). |
| Nano's Linux Network | `nano/platform/linux/actions/Network.cpp` | Apache-2.0 | The wizard's and the legacy screen's Bluetooth calls (`nanoplat::Network`). |
| The `BtPairing` seam | `nano/platform/seams/BtPairing.h` | Apache-2.0 | The wizard's discoverable window, its answer to a registration request, a pairing with a PIN. |
| `BtSleep` | `src/thimsy-session/src/modules/` | MIT | Powers the controller off before a suspend and on after the wake (`session.md`, Sleep). |
| bluez-alsa (`bluealsa`) | Buildroot's `bluez-alsa`, with `libopenaptx` and this tree's `ldacbt` | MIT (codecs LGPL-2.1+, Apache-2.0) | The A2DP source: encodes the sound for headphones and speakers (SBC, aptX, aptX HD, LDAC). |
| `thimsy-btaudio` | `src/libthimsy-audioroute/` | MIT, links alsa-lib | Copies the Bluetooth output's loopback card to the connected sink and tells the session (Bluetooth audio, below). |

All of BlueZ, D-Bus, `thimsy-btagent`, bluez-alsa with its codecs and `thimsy-btaudio` live in the
Bluetooth pack (`bluetooth.erofs`, OA-15): only the roots of devices whose `device.json` says
`"bluetooth": true` get them. The agent links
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
bus and registers again whenever bluetoothd restarts; a registration that fails is tried again after
2 s, then after twice as long each time, 30 s at most. The registrations and the long calls wait for
no answer, so a bluetoothd that hangs stops neither the media buttons nor a shutdown. Only
bluetoothd's own connection is listened to: any program may send the agent a signal. It handles three
kinds of request:

1. **Nano's own pairing.** The wizard's Register (`btWizPairAsync(addr, "--ask")`) reaches
   `Network::btWizPair` on a worker thread. While the agent runs (`sys.thimsy.btagent.ready=1`),
   Nano writes `sys.thimsy.bt.pair_cmd`, and the agent calls `Device1.Pair` itself, so BlueZ asks
   this agent and no other. Each question goes to the wizard in `sys.gammaos.bt.pair_request`
   (`<seq>\t<variant>\t<key>`); the wizard's answer comes back in `sys.gammaos.bt.pair_reply`
   (`<seq> pin <text>`, `<seq> confirm`, `<seq> cancel`, or `cancel` from Back). A code to type on
   the other device is shown through `sys.gammaos.bt.passkey` and `pk_variant`. This is the
   protocol gammaos-net speaks on Android, so the wizard is unchanged. When the pairing ends the
   agent writes `sys.thimsy.bt.pair_result`, and Nano trusts and connects the device as before.
   An agent that ends first (Bluetooth switched off) writes `<seq> error:Stopped`; for one that was
   killed, the next agent does. Nano waits for the result and starts no other pairing meanwhile.
   The device is looked for on every controller, one it is not paired with yet first: with a USB
   stick beside the built-in controller, `bluetoothctl` scans with the one BlueZ lists first, which
   is the one that came last.
2. **Another device asking to pair** (a phone, a PC, a pad in pairing mode that connects itself).
   Only while Receive Registration Request is open (`sys.gammaos.bt.inbound_open=1`): the request
   goes to `sys.gammaos.bt.inbound` (`<mac>\t<name>\t<variant>\t<key>`), the wizard asks "Accept
   this device?", and its Yes or No comes back in `sys.thimsy.bt.inbound_reply`. A PIN request is
   answered 0000, as Android's accept does. At other times the request is refused at once. A device
   that wants a code typed on it (a keyboard) keeps its pairing while the player types after the Yes:
   BlueZ gives the agent the code again for every key.
3. **A profile of a device** (`AuthorizeService`, an untrusted device connecting a service):
   allowed for a paired device, the one being paired and one the user just accepted; refused
   otherwise. The Yes only bridges the time until BlueZ says the device is paired: it ends then, when
   Receive is opened again, or a minute after it (or after the last key typed on the device). A device
   that was deleted is refused.

A question waits a minute for its answer (Android's prompt gives up then too), then is refused. One
question at a time: a second device asking meanwhile is refused as busy, Nano's own pairing too when
Receive shows another device's question. After Back, every later question of that pairing is refused. A
code of a request that was refused or withdrawn leaves the screen with it.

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
agent does not take a pair command within 3 s. The wizard's Register then fails with its own message
and nothing is paired (logged): bluetoothctl's pairing would accept the device without showing or
asking for a code. Switching Bluetooth off and on starts the agent again. Registration requests from
other devices cannot be accepted either.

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

## The list, Connect and Disconnect

The menu's list, its rows and its pages are shared with Android (`nano/NanoBtRows.h`, `NanoWizText.h`).
Linux's part is `nano/platform/linux/actions/Network.cpp`:

- **The list** is every device `bluetoothctl devices Paired` names, connected or not. One whose `info`
  does not answer in time keeps its row, as not connected.
- **Connect** runs `bluetoothctl connect`, then reads `info` every half second. It says yes when
  `Connected` has held for three looks (twelve when the link was up before: one that is dying is still
  shown for some seconds), and no after 36 s in all. BlueZ's own attempt gives up earlier, after about
  5 s for a classic device and 20 s for a Bluetooth LE one, but it goes on listening for a paired
  device, so a pad switched on during the wait still connects. With Bluetooth off, no controller, or a
  device BlueZ does not know, the answer comes at once. When `bluetoothd` itself is gone it comes after
  about 6 s: `bluetoothctl` then waits without a word, and two looks of 3 s in a row tell it. After
  that nothing is asked for 30 s, or until the switch is used.
- **Disconnect** answers when the link has ended, 8 s at most. BlueZ keeps listening for a trusted
  Bluetooth LE pad after it, as Android does: a pad that stays on may come back by itself.
- **Leaving with Back** ends nothing that a later attempt needs. A Connect that was left goes on
  looking and its answer is ignored. A scan that was left runs out after its 15 s; each `bluetoothctl`
  is a client of its own, and BlueZ scans while any client asks. Back while a pairing still looks for
  the device cancels that pairing and no other. The wizard's Register needs the agent (above); a
  pairing that asks nothing (the older Settings list's) can run without it, cannot be cancelled then,
  and ends after 60 s at most.

## How many controllers, and how fast

Read in the sources of the kernels and the BlueZ this build uses (7.3.5, 6.12.117, BlueZ 5.86); not
measured on a device.

- **No fixed count** in the kernel's HIDP, uhid or connection code, nor in BlueZ's input plugins. A
  classic Bluetooth controller chip carries 7 active devices, by the standard. For Bluetooth LE the
  limit is the chip's firmware, which only a device can tell. padd has 16 players.
- **The connection interval.** The kernel connects at 30 to 50 ms. A pad then asks for its own, and the
  kernel takes any valid request and remembers it: the next connection starts with it. BlueZ also reads
  the pad's list of preferred parameters at each connection (its GAP plugin) and, when they differ from
  the ones the link was made with, has the kernel change the link to them. On the Cube that same step
  took 8BitDo pads from the 11.25 ms they had asked for to 37.5 ms. On Linux the one that comes last
  wins, and the source does not say which that is.
- **To measure it:** copy `linux/tools/bt_pad_rate.sh` to the device and run it as root while turning a
  stick on every controller. It prints the reports a second of each one and the interval BlueZ has
  stored for it, and changes nothing. About 90 a second is 11.25 ms; about 27 is 37.5 ms.

## Across a sleep

Android's stack turns the controller off for a suspend and back on after it, and registered pads
come back. On Linux, thimsy-session's `BtSleep` module does the same: before the suspend (after Wi-Fi
stops) `bluetoothctl power off`, bounded at 900 ms; after the wake (after Wi-Fi comes back) the agent
powers every controller on and connects the paired, trusted input devices that are not connected, one
at a time, at most 16 (as many as players), then the headphones or speaker that were connected when the
device went to sleep (Android's stack brings back the last ones too), 8 s each, 40 s in all. With many
pads switched off, the headphones' 8 s are kept for them. It stops if the device sleeps again; an answer that
comes later is not taken for the next wake's. A controller of the device's own that is not back yet is asked again every 2 s,
five times in all. The agent counts
when `sys.thimsy.btagent.ready` is 1 and `/run/thimsy-btagent.pid` names a live `thimsy-btagent` (a
killed agent leaves its key at 1). Without it the session runs `bluetoothctl power on` alone. With Bluetooth off nothing runs. The doze (a sleep
during a scrape) leaves Bluetooth on, as the screen-off wakelock does on Android.

## Bluetooth audio

AUDIO-BT (FEATURE-GAPS N-5; `DECISIONS.md` CU-AUDIO-BT-1 to -10; PARITY PA-193 to PA-196). Headphones
and speakers registered in the wizard play the system's sound, Nano's and a running game's, as an
A2DP sink does on Android.

### The chain

bluez-alsa 4.3.1 lets one client open a device's PCM at a time, and Nano keeps several streams open
while a game opens its own. So the Bluetooth output is a sound card of its own:

    Nano, a game -> default -> (EQ) -> thimsy_out -> routing PCM -> thimsy_card:CARD=7
        (a dmix on snd-aloop's playback side, every stream mixed there)
    thimsy-btaudio: thimsy_bt_capture (snd-aloop's capture side) -> thimsy_bt -> bluealsa -> sink

- `D35bluetooth` loads `snd-aloop` as card 7 with id `ThimsyBt` (`device.json`'s
  `audio.bt_card_index` moves it; a kernel module, so devices without Bluetooth never have it),
  then starts `bluealsa -p a2dp-source` with the codecs aptX and LDAC (`--ldac-abr`) besides SBC
  (OA-83, OQ-A2DP; no AAC), aptX HD, which libopenaptx adds (CU-AUDIO-BT-1), and a
  first-connection volume of 40 %, then `thimsy-btaudio`. A
  bluealsa that exits at once is started again with SBC only. Stop ends them first and removes the
  key.
- `thimsy-btaudio` watches bluez-alsa's control device: an `A2DP` control means a sink is
  connected. It then opens the sink's PCM (`thimsy_bt`, plug over
  `bluealsa:DEV=00:00:00:00:00:00,PROFILE=a2dp`, the sink connected last;
  `/etc/alsa/conf.d/25-bluealsa.conf`) and the loopback's capture side, and sets `sys.thimsy.audio.a2dp=1`. After 3 s of silence it
  closes the sink so the link can suspend; the first sound opens it again.
- thimsy-session's card rule picks card 7 while the key is `1` and the forwarder runs, before
  Audio Output and the dock (`session.md`, Sound card). The routing PCM moves open streams there;
  when the sink goes, the key goes and the streams move back. A forwarder that dies leaves the key
  at `1`: the session's check every 5 s, while the key says `1`, moves the streams back then.
- A second pair of headphones takes the sound when it connects; when it goes, the first has it again
  within a second. Both times the volume that is set goes to the pair that plays now.
- Headphones that stay connected but fail, or take no sound (out of range), keep the streams for 3 to
  5 s; then the wired card plays until they have worked for a second again.
- The volume keys set bluez-alsa's `A2DP` control of the sink (`session.md`, Volume per output);
  with Multi-Volume on the sink keeps a level of its own.

### Keys

| Key | Written by | Read by | Value |
|---|---|---|---|
| `sys.thimsy.audio.a2dp` | `thimsy-btaudio` | thimsy-session's `AudioCard` module | `1` while a sink is connected and takes the sound; removed otherwise. Written again, still `1`, when another sink takes over or one of two goes |

### Limits

- One sink plays at a time: the one connected last.
- No AAC (OQ-A2DP); an AAC-only sink plays SBC.
- No headset profile (HFP, HSP): nothing records, as Nano has no microphone use.
- The first period or two of a sound after 3 s of silence are lost while the sink opens again.
- A game started with `persist.thimsy.audio.route=launch` keeps the card it opened (AUDIO-ROUTE's
  limit).
- An armhf game plays through the routing PCM only when the 32-bit plugin is built (AUDIO-ROUTE);
  until then it gets `launch`, so the card at its start.

## Media buttons

A headphone's or car's play, pause, next and previous reach Nano's music, radio, video and IPTV
players, and the remote shows what plays (FEATURE-GAPS M-5; DECISIONS.md CU-BT-MEDIA-1). On
Android, `NanoMediaBridge` in system_server does this; on Linux `thimsy-btagent` does, with the
same keys, and Nano's side (`NanoMenuMedia.cpp`) is the same code on both.

- The agent exports an MPRIS player (`org.mpris.MediaPlayer2.Player`) at
  `/org/thimsy/btagent/player` and registers it with `org.bluez.Media1.RegisterPlayer` on every
  controller that has the interface, after the agent registers, again when bluetoothd comes back, and
  when a controller's media interface appears while bluetoothd stays (ObjectManager's
  `InterfacesAdded`): a controller attached after the agent started, or the controller's own object
  gone and back (CU-REVIEW-20). While BlueZ says no controller is there, nothing is asked on a timer
  (review round 2, B3: the 2 s retry never stopped on a device whose controller is gone for good).
- BlueZ's AVRCP target calls the player's `Play`, `Pause`, `Stop`, `Next` and `Previous` for the
  remote's buttons (`PlayPause` too); each becomes one command in `sys.gammaos.nano.media`, which
  Nano runs and clears. `Seek`, `SetPosition` and `OpenUri` are not supported. While Nano has
  nothing loaded (`kind` `none`), nothing is sent. The buttons work with music minimised behind a game
  and in Nano's own sleep loop while a song or a station plays there (`NanoMenu::mediaKeysTick`); after
  a Pause in it, Play works for two minutes. A button nobody took in the sleep is dropped at the wake.
  While a film or channel opens the buttons do nothing (Back on the pad cancels); at "Resume Playback"
  Play takes the choice that is lit, Pause and Stop do nothing (`nano/NanoMediaKeys.h` `filmButton`,
  START on the pad too).
- Nano's `sys.gammaos.nano.media.*` keys and `/data/system/nano_media_meta.json` become the
  player's `PlaybackStatus`, `Metadata` (title, artist, album, length) and `Position`, sent to BlueZ
  as `PropertiesChanged`: the status and track on every change, the position with them and on a
  seek only (BlueZ counts it on by itself while playing). What BlueZ asks for itself (the
  registration's properties, `Get`, `GetAll`) gets the position as it is at that moment, counted on
  the same way from the last one sent (`MediaBridge::stateNow`), so a player registered late does
  not leave the remote behind.
- A track's title and length are told together. Nano writes the keys in one frame and the title from
  another thread, so the length comes first; told at once, it went out with the old title, and a remote
  still asking about that first change missed the second and kept the old title. A length that comes
  alone waits for the title, 1 s at most (`MediaBridge::kTitleWaitMs`).
  Nano tells neither while it opens a song: until then its player has the last song's tags and length.
  A radio station is told at once, with no length.
- The title is what Now Playing shows: a song without tags has its file's name, a radio station its
  own (`nano/NanoMediaKeys.h`, Android too). Where a song's file cannot be written (a full data
  partition), Nano removes the last song's and tries once more; without a file the remote shows no title.
- The generation in `.meta` counts from 1 again in every Nano process, and Nano exits at each game
  launch. The file of the first track after "nothing loaded" (`kind` `none`) is read whatever its
  number: at once when the number has moved, after the same 1 s when it has not.
- The agent is root and `/data/system` is user `nano`'s, so it does not trust the name: the file
  is opened without waiting and not through a link at the name, only a regular file is read, and at
  most 64 KiB of it (`readMetaFile`). A FIFO left there once stopped the agent's only thread, and
  pairing with it. The folders on the way are opened one at a time without following a link, except
  one that only root can have made and changed, such as `/data` (CU-REVIEW-47): a link nano puts in
  place of `system` is not followed.

| Key | Written by | Read by | Value |
|---|---|---|---|
| `sys.gammaos.nano.media` | `thimsy-btagent` | Nano (cleared after) | `play`, `pause`, `playpause`, `stop`, `next`, `prev` |
| `sys.gammaos.nano.media.state` | Nano; thimsy-session sets `stopped` when Nano is gone | `thimsy-btagent` | `playing`, `paused`, `stopped` |
| `sys.gammaos.nano.media.kind` | Nano; thimsy-session sets `none` when Nano is gone | `thimsy-btagent` | `music`, `radio`, `video`, `stream`, `none` |
| `sys.gammaos.nano.media.pos`, `.dur` | Nano | `thimsy-btagent` | whole seconds |
| `sys.gammaos.nano.media.meta` | Nano | `thimsy-btagent` | the generation of `nano_media_meta.json` (`title`, `artist`, `album`, `kind`, `dur`), written before it |

## Device checks (Phase 0, Bluetooth)

Listed in `TODO.md` under "Catch-up BT-AGENT" and "Catch-up AUDIO-BT". The agent and BtSleep wait on facts not read on a unit:
whether `bluetoothctl` in non-interactive mode registers an agent of its own (it should not, since
BlueZ 5.5x; if it does, a request that arrives while Nano's poll runs `bluetoothctl show` goes to
that agent), whether the UART controller survives `power off` and `on` around a suspend on each
family, and how long a pad takes to reconnect after a wake.
