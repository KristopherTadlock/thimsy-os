# thimsy-eq: GammaEQ, the speaker EQ, on Linux

Settings > EQ is GammaEQ: five bands, a crystalizer, a bass limiter, a mid protector and a stereo
widener. The chain is `nano/GammaEqDsp.h`, for both builds. On Android AudioFlinger's mixer is to run
it (see "Not done yet"). On Linux there is no AudioFlinger: thimsy-eq runs it as an alsa-lib plugin, `libasound_module_pcm_thimsyeq.so`
("type thimsyeq"), in "default" for every program the
session starts (FEATURE-GAPS S-15; `docs/linux/DECISIONS.md` CU-EQ).

Written, not compiled (OA-36). Apache-2.0, as Nano: it compiles `nano/GammaEqDsp.h`. It links
libthimsy (MIT) and alsa-lib (LGPL-2.1). It is a separate program, so the MIT daemons take no
Apache code (I5).

## Where it sits

```
default (plug) -> thimsy_pre -> thimsy_eq_plugin (this) -> thimsy_out -> the card's dmix
                             \-> thimsy_eq_plain ----------/
```

`/etc/alsa/conf.d/30-eq.conf` replaces AUDIO-ROUTE's pass-through `thimsy_pre` (20-route.conf).
`THIMSY_AUDIO_EQ` picks the end: the session's Jack module sets `plugin` for Nano and for each game
whose ABI has the plugin on the image, else `plain`. Unset (a program the session did not start)
is `plain`.

```
pcm.NAME {
    type thimsyeq
    slave.pcm PCM       # 30-eq.conf: "thimsy_out:CARD=$CARD"
    card CARD           # the card the stream opens on: an index or a card id (default 0)
    builtin_card N      # the built-in card (default: device.json's audio.card_index, else 0)
}
```

S16, two channels, any rate, on both sides (every Thimsy dmix is S16 stereo at 48 kHz). Playback
only: a capture stream is copied.

## What it does each period

1. It reads the store watch's generation: one atomic load. When the generation moved, it takes the
   new snapshot with a try-lock (never a wait), works out the gate and hands both to the chain.
2. EQ off, nothing set in it, or not stereo S16: a plain copy (`snd_pcm_areas_copy`).
3. Else the chain, 256 frames at a time, in place, between S16 to float and float to S16.

No key or file is read on the audio thread, and nothing runs per video frame. With Enable EQ off
(the default) a period costs one atomic load and a copy.

## The chain (nano/GammaEqDsp.h)

In this order; a stage that is off, and a band at 0 dB, leave every sample as it was.

| Stage | What it does |
|---|---|
| Headroom and Preamp | lowers the input by what the raised bands add to pink noise (Bass at +12: 5.1 dB; all five: 13.6 dB), so a raised band changes the tone and hardly the volume; then Preamp |
| Five bands, -12 to +12 dB | Bass: a low shelf at 180 Hz. Low Mids, Mids, High Mids: peaks at 500, 1200 and 3000 Hz. Treble: a high shelf at 7000 Hz. A shelf gives half its value at its frequency and all of it beyond |
| Crystalizer | adds a softly bent copy of what lies above its frequency |
| Bass Limiter | when what lies below Bass Frequency passes the threshold, it goes down to about the threshold; what lies above stays. The louder channel decides for both |
| Mid Protector | the same between Mid High-Pass and Mid Low-Pass |
| Stereo Widener | makes louder what differs between the channels above its frequency |
| Postgain | |
| Last limiter | full scale is the ceiling; lets go over 200 ms; below full scale it changes nothing |

A change (a slider, a switch, the gate) loads a second copy of the chain and fades to it over 20 ms.
A value outside a slider's range counts as the nearest end. Android and Linux must run the same
bytes: a change to the header belongs in Android's copy too.

## The gate (src/EqGate.h)

Android's rule, with the headphone jack checked beside the route:

```
on = enable && (force || !speakerOnly || (speakerRouted && !headphones))
```

| Fact | Android | Linux |
|---|---|---|
| enable | `persist.sys.gammaeq.enable` (default off) | the same key |
| force | `persist.sys.gammaeq.force` (default off) | the same key |
| speakerOnly | `persist.sys.gammaeq.spk_only` (default on) | the same key |
| speakerRouted | AudioFlinger's `sys.gammaeq.route.spk` | the stream plays on the built-in card: with `THIMSY_AUDIO_ROUTE=live`, the session's `sys.thimsy.audio.card`; else the card it opened on |
| headphones | the jack's extcon (`HEADPHONE=1` or `MICROPHONE=1`) | `sys.thimsy.audio.headphones` from the session's Jack module (the extcon, or the jack's input switch) |

## The keys (src/EqProps.h, src/EqWatch.h)

`kEqKeys` lists every key the plugin reads: the 34 persist keys of `nano/GammaEqDsp.h`, the gate and
the Settings > EQ pages, and the session's `sys.thimsy.audio.card` and
`sys.thimsy.audio.headphones`. One watch per process: libthimsy's store reader with its watcher
thread, asleep in inotify. It starts with the first open stream and stops with the last. Its
observers on those keys build a new snapshot and bump the generation. The settings are read by
GammaEqDsp.h's own `loadParams()`. Its property calls are `compat/cutils/properties.h`'s, which read
the snapshot with Android's parsing rules. Older builds' Parametric EQ, Cryst Limit and Widener
Centre keys may still be in a store: nothing here reads them. Nano looks at the old settings once, at
its first start with this chain: where they had made every sound at least 3 dB quieter, it lowers
Preamp by about as much (`nano/NanoEqUpdate.h`).

Without a store (none on the system, or no permission to read it) the snapshot is empty and the EQ
stays off. Without inotify the first snapshot stays: a change applies from the next stream.

## Files

| Path | What |
|---|---|
| `src/pcm_thimsyeq.cpp` | the extplug: open, hw_params, transfer, close |
| `src/EqChain.{h,cpp}` | S16 to float and back around GammaEqDsp.h's chain; the only file in `src/` that includes it |
| `src/EqGate.{h,cpp}` | the gate |
| `src/EqProps.{h,cpp}` | the snapshot, `kEqKeys`, the property calls GammaEqDsp.h makes |
| `src/EqWatch.{h,cpp}` | the store watch |
| `compat/` | `cutils/properties.h`, which GammaEqDsp.h includes |
| `tests/eq_test.cpp` | the property rules, the gate, the chain against the golden vectors, what each setting does to a tone, the watch |
| `tests/extplug_test.cpp` | the plugin loaded by alsa-lib over a file PCM and the null PCM |
| `tests/gen_golden.py`, `tests/golden/gammaeq-48k.txt` | the golden vectors: the chain worked out again in Python with single-precision rounding |
| `tests/test_golden.py`, `tests/test_eq_conf.py` | the vectors are current, the model has GammaEqDsp.h's keys, defaults and ranges, the menu's sliders have them too, the key lists agree, 30-eq.conf's shape |
| `tests/bench.cpp` | the chain's cost per 512-frame period (`make bench`) |

## Building and testing

```
nice -n 19 make -C linux/src/thimsy-eq -j1 check
nice -n 19 make -C linux/src/thimsy-eq bench
python3 -B linux/src/thimsy-eq/tests/gen_golden.py      # after a change to the chain
```

`tests/run.sh cxx` runs `check` with the other C++ suites, behind the memory guard
(`linux/tools/build_guard.sh`, target `thimsy-eq`).

The Makefile is the host build; `CMakeLists.txt` is the image's (`linux/package/thimsy-eq`, which
unpacks `GammaEqDsp.h` from the nano tarball and installs the marker
`/usr/share/thimsy/features/speaker-eq`, so `Cap::SpeakerEq` shows the EQ rows). Built with
`-ffp-contract=off`, so each float step is rounded as the golden vectors round it. `-DPIC`, as
libtool gives alsa-plugins: alsa-lib's `SND_PCM_PLUGIN_SYMBOL` needs it in a shared plugin.

## Not done yet

- **Phase 0 measurements (TODO.md, EQ):** `make bench` on an A55 (RK3566) and on the H700; the
  plugin's added latency and CPU at 48 kHz; the speaker by ear against Android's on the same unit.
- **Android's half:** AudioFlinger (`patches/thimsy/0001-frameworks-av.patch`) still has the older
  chain with the two Parametric EQs. It must take `nano/GammaEqDsp.h` as it is before a build has this
  menu.
- **Android's output:** the golden vectors come from a second working of the same chain, not from a
  capture of Android. A capture on the Cube, with the same keys and the same input, would settle it
  (TODO.md, EQ).
- **armhf:** no 32-bit copy yet (`/usr/lib32/alsa-lib`, a guessed path). An armhf game gets
  `plain`.
- **Audio Preview** (S-15/preview): Nano plays the preview through `nanoplat::Audio` (MENU-A,
  CU-MENU-A-7), and so through this plugin.
