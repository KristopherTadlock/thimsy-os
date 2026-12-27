# libthimsy-audioroute

The routing PCM and, since AUDIO-BT, the Bluetooth output's forwarder `thimsy-btaudio` (below).
The routing PCM: an alsa-lib ioplug plugin, `type thimsy_route`, that plays into the sound card
thimsy-session chose and moves an open stream to another card when that choice changes. It is the
live switch of External Display > Audio Output on Linux (AUDIO-ROUTE; `docs/linux/DECISIONS.md`
CU-AUDIO-ROUTE; FEATURE-GAPS D-8). C11, no libstdc++, MIT, no code from Nano (I5). GitHub's host
tests build it and run its tests.

## Where it sits

`/etc/alsa/conf.d/20-route.conf` (common overlay) builds `default` as

    default (plug) -> thimsy_pre (empty; EQ overrides it) -> thimsy_out -> thimsy_out_live (this plugin) -> thimsy_card:CARD=<N> (a dmix)

when the program's environment says `THIMSY_AUDIO_ROUTE=live`. thimsy-session's `AudioCard` module
sets that for Nano and each game when this plugin is on the image for the program's ABI, and
`persist.thimsy.audio.route` is not `launch`. With `launch` (or unset: a program the session did
not start), `thimsy_out` ends in the card's dmix directly, chosen when the stream opens, and this
plugin is not loaded.

## What it does

| Part | Files | What |
|---|---|---|
| Core (pure, host-tested) | `src/route_core.{h,c}` | the card a key value names (`0` to `7`), the slave's name, the frames the slave still holds, the mirrored hardware pointer, alsa-lib's boundary, the rate limit for looking at the key |
| The plugin | `src/pcm_thimsy_route.c` | the ioplug callbacks; the slave opened through alsa-lib's configuration; the key's directory watch; the switch |

- The slave is `"<slave_prefix><card>"`, by default `thimsy_card:CARD=<card>`: 20-route.conf's dmix
  for that card, with its own `ipc_key`.
- The application's frames go from its buffer into the slave with `snd_pcm_writei`: one copy into
  the dmix, as without the plugin. The hardware pointer is the application pointer less what the
  slave still holds, so `avail`, blocking and `delay` are the slave's. The generic write loop of
  alsa-lib waits on the slave's poll descriptors.
- The key (`sys.thimsy.audio.card`, a file in `/run/thimsy/props`) is looked at only while the
  application writes: an inotify read on the directory at most every 100 ms (`TR_CHECK_MS`), which
  normally finds nothing, or the file itself every second without inotify. A new card: the next
  write opens its slave, sets it up like the stream, and drops and closes the old one. What the old
  card still held (at most one buffer, about 43 ms with the conf's 2048 frames) is not played. A
  card that cannot be opened leaves the stream where it is and is tried again after 1, 2, 4, 8 and
  16 s (`TR_RETRY_MS`, `TR_RETRY_MAX`), then at the next change of the key or prepare.
- It offers mmap access as well as read/write. The EQ's extplug and every conversion of `plug` write
  into their slave through mmap only; without it `default` cannot be opened ("Slave PCM not
  usable"), which made the first RG ARC-D image silent.
- The slave's underruns are recovered in the plugin, and a suspend by a sleep, also one found while the
  application waits: the slave's `POLLERR` becomes "write now" (`tr_poll_events`), as an error there
  would end the stream with `EIO`, after which RetroArch and SDL play no more sound. A slave
  stopped under a running stream (an underrun, a pause the dmix cannot do, a card change) starts
  again once it holds the stream's start threshold, at most half the buffer (`tr_restart_level`), or
  after 50 ms with less: started on the first write it would hold one video frame's sound and underrun
  again at the next late one. A slave that fails (a card gone before the key moved) is replaced by the
  key's card, else the conf's.

## thimsy-btaudio: the Bluetooth output (AUDIO-BT)

bluez-alsa (`bluealsa`, profile `a2dp-source`) plays to Bluetooth headphones, but lets one client
open a device's PCM at a time, and Nano and a game keep several streams open. So the Bluetooth
output is a sound card of its own: `snd-aloop`, which `D35bluetooth` loads as card 7 with id
`ThimsyBt` (`modprobe snd-aloop index=7 id=ThimsyBt pcm_substreams=1`). Its playback side is that
card's dmix (`20-route.conf`'s `thimsy_card`, as for every card), so every stream mixes there, and
this program is bluealsa's one client:

    Nano, a game -> default -> ... -> thimsy_card:CARD=7 (dmix, loopback playback)
    thimsy-btaudio: thimsy_bt_capture (loopback capture, hw:ThimsyBt,1) -> thimsy_bt (plug -> bluealsa)

| Part | Files | What |
|---|---|---|
| Core (pure, host-tested) | `src/btaudio_core.{h,c}` | which bluez-alsa controls mean a connected sink and which one is new, where the sound goes (`tb_link`), silence, the clock keeping, the store key it writes |
| The program | `src/thimsy_btaudio.c` | bluez-alsa's control device and its events, the two PCMs, the copy |

- It watches bluez-alsa's control device (`bluealsa`, every connected device): an `A2DP` control
  means a sink is connected. It hears of each change through the device's events and counts again
  then; nothing is read while nothing changes.
- With a sink connected it opens the sink's PCM (`thimsy_bt`, `/etc/alsa/conf.d/25-bluealsa.conf`:
  plug over `bluealsa:DEV=00:00:00:00:00:00,PROFILE=a2dp`, the sink connected last), then the
  loopback's capture side, then sets `sys.thimsy.audio.a2dp=1`. thimsy-session's AudioCard module then
  gives every stream card 7 (the routing PCM moves the open ones); the key's removal gives them back
  the card they had.
- It copies each 20 ms period. After 3 s of silence (every sample 0) it closes the sink, so bluealsa
  can suspend the link, as Android's A2DP stream suspends; the first sound opens it again. One frame
  per period at most is dropped or repeated to keep the loopback's clock and the link's together.
- Another sink connected meanwhile takes the sound, as on Android: the sink's PCM is opened again, on
  the one connected last. The key is written again (`1` as before), and the session then sets the
  volume of the new one. When one of two sinks goes, the other has the sound: its PCM is opened after
  the write to the first fails, and the key is written again too.
- A sink that will not open, fails or takes nothing while bluez-alsa still lists it is tried again
  after 250 ms, and every 2 s once 3 s have passed. After those 3 s the key is removed, so the wired
  card plays; it is set again once the sink has taken what is written for 1 s. A shorter gap moves
  nothing.
- `SIGTERM` (`D35bluetooth stop`): the key is removed and everything closed.

Cost: nothing while no sink is connected (it sleeps on the control device). While one is: a read, a
scan and a write every 20 ms, and plug's rate conversion to the codec's rate; bluealsa encodes in
its own process. Measured on the H700 in Phase 0 (TODO.md, AUDIO-BT).

It is installed into `/usr/bin` with the plugin; `tools/bt_pack.py` moves it into the Bluetooth
pack, so only devices with Bluetooth have it.

## Configuration

    pcm.NAME {
        type thimsy_route
        card N              # the card while the key names none (default 0)
        key STR             # default sys.thimsy.audio.card
        run_dir STR         # default $THIMSY_RUN_DIR, else /run/thimsy/props
        slave_prefix STR    # default "thimsy_card:CARD="
        rate N              # default 48000 (what every slave takes)
        channels N          # default 2
        format STR          # default S16_LE
        follow BOOL         # default true; false keeps the card of the open
    }

## Limits

- Playback only.
- A program that keeps the poll descriptors it read before a switch polls the old card's until it
  asks again. alsa-lib's own `snd_pcm_wait` asks each time, and so do SDL2 and RetroArch's ALSA
  drivers, which write blocking or call `snd_pcm_wait`.
- Every slave is assumed to take the first one's period and buffer (20-route.conf gives every card
  the same dmix). A slave that takes less is handled by a short blocking wait in the transfer
  callback.
- The armhf copy for 32-bit games is not built yet. thimsy-session gives an armhf game `launch`
  while `/usr/lib32/alsa-lib/libasound_module_pcm_thimsy_route.so` is missing (a guessed path,
  TODO.md).

## Cost (Phase 0, TODO.md)

Nothing per video frame. Per audio period: a coarse clock read, and the plugin's pass-through of the
period into the dmix. Measure on the H700 and the RK3566 (CPU of a game's audio thread with and
without the plugin, and the latency of `delay`); if either rises, set
`persist.thimsy.audio.route=launch` as the image default for that family, which takes the plugin out
of every chain and keeps next-launch routing.

## Tests

`nice -n 19 make -C linux/src/libthimsy-audioroute -j1 check`: `tests/core_test.c` (no alsa-lib),
and, when alsa-lib's headers are there, `tests/ioplug_test.c`, the plugin against alsa-lib's null
PCM: each "card" is a file PCM over `null`, and the test checks which card each written chunk
reached as the key moves (a card that is missing, one that opens late, `follow false`, the key
unset). `tests/sleeper_pcm.c` is a card that a sleep suspends while the program waits to write.
`tests/chain_test.c` opens the image's own `default` (the committed `10-thimsy-default.conf`,
`20-route.conf` and `30-eq.conf`, with a file in the dmix's place) as RetroArch and as Nano open it,
for live and launch routing, with and without the EQ. The EQ there is `tests/stub_eq.c`;
`EQ_PLUGIN=<libasound_module_pcm_thimsyeq.so>` (thimsy-eq's `asan/` build) puts the real one in.
`tests/underrun_test.c` plays over `tests/stub_card.c`, a card that underruns or goes away when the
test says so, also in the middle of a wait, and refuses to pause, as a dmix does.
`tests/btaudio_test.c` checks thimsy-btaudio's core (no alsa-lib: the controls, where the sound goes
when a sink comes, fails or stalls, silence, the clock keeping, the key written into a temporary
directory) and, where the program was built, that it removes a key left over and ends on `SIGTERM`.
`tests/run.sh cxx` runs the same suite (guard target `libthimsy-audioroute`, a small target in
`linux/tools/build_guard.sh`).

## Build

Both builds define `PIC` (CMake's `target_compile_definitions`, the Makefile's `-DPIC`), as libtool
does for alsa-plugins. alsa-lib's `global.h` exports the plugin's version symbol only under it; the
static-build branch would need `snd_dlsym_start`, which a shared libasound lacks (DECISIONS.md
CU-AUDIO-ROUTE-11).
