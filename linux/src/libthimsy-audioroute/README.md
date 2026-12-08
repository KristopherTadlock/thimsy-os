# libthimsy-audioroute

The routing PCM: an alsa-lib ioplug plugin, `type thimsy_route`, that plays into the sound card
thimsy-session chose and moves an open stream to another card when that choice changes. It is the
live switch of External Display > Audio Output on Linux (AUDIO-ROUTE; `docs/linux/DECISIONS.md`
CU-AUDIO-ROUTE; FEATURE-GAPS D-8). C11, no libstdc++, MIT, no code from Nano (I5). Written,
uncompiled (OA-36).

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
  card that cannot be opened leaves the stream where it is.
- The slave's underruns are recovered in the plugin; a slave that fails (an HDMI card gone before
  the key moved) is replaced by the key's card, else the conf's.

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
reached as the key moves (a card that is missing, `follow false`, the key unset).
`tests/run.sh cxx` runs the same suite (guard target `libthimsy-audioroute`, a small target in
`linux/tools/build_guard.sh`).

## Build

Both builds define `PIC` (CMake's `target_compile_definitions`, the Makefile's `-DPIC`), as libtool
does for alsa-plugins. alsa-lib's `global.h` exports the plugin's version symbol only under it; the
static-build branch would need `snd_dlsym_start`, which a shared libasound lacks (DECISIONS.md
CU-AUDIO-ROUTE-11).
