# thimsy-eq: GammaEQ, the speaker EQ, on Linux

Settings > EQ on Android runs GammaEQ: a parametric EQ, a crystalizer, a bass limiter, a mid
protector and a stereo widener, tuned for the handheld's speaker. AudioFlinger runs the chain on
its normal mixer, and DrasticRunner's AAudio sink runs the same chain itself
(`nano/GammaEqDsp.h`). On Linux there is no AudioFlinger: thimsy-eq is the chain as an alsa-lib
plugin, `libasound_module_pcm_thimsyeq.so` ("type thimsyeq"), in "default" for every program the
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
   new snapshot with a try-lock (never a wait), works out the gate and, when on, loads the chain.
2. EQ off, nothing on in the chain, or not stereo S16: a plain copy (`snd_pcm_areas_copy`).
3. Else the chain, 256 frames at a time, in place:
   S16 to float, preamp, speaker PEQ, CrystalizerLite, Low Band Protector, Mid Protector,
   StereoWidenerHB, postgain, float to S16. The same order as Android's sink (`aaApplyGammaEq`).

No key or file is read on the audio thread, and nothing runs per video frame. With Enable EQ off
(the default) a period costs one atomic load and a copy.

## The gate (src/EqGate.h)

Android's rule, as the AAudio sink applies it:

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

`kEqKeys` lists every key the plugin reads: the 51 persist keys of `nano/GammaEqDsp.h` and the
Settings > EQ pages, and the session's `sys.thimsy.audio.card` and `sys.thimsy.audio.headphones`.
One watch per process: libthimsy's store reader with its watcher thread, asleep in inotify. It
starts with the first open stream and stops with the last. Its observers on those keys build a new
snapshot and bump the generation. The chain's loaders are GammaEqDsp.h's own
(`loadSpeakerPEQFromProps`, `crystLoad`, `lbpLoad`, `mpLoad`, `wideLoad`). Their property calls
are `compat/cutils/properties.h`'s, which read the snapshot with Android's parsing rules. Android
polls them once a second; here they load when a key changes, which gives the same values sooner.

Without a store (none on the system, or no permission to read it) the snapshot is empty and the EQ
stays off. Without inotify the first snapshot stays: a change applies from the next stream.

## Files

| Path | What |
|---|---|
| `src/pcm_thimsyeq.cpp` | the extplug: open, hw_params, transfer, close |
| `src/EqChain.{h,cpp}` | the chain on GammaEqDsp.h's stages; the only file that includes it |
| `src/EqGate.{h,cpp}` | the gate |
| `src/EqProps.{h,cpp}` | the snapshot, `kEqKeys`, the property calls GammaEqDsp.h makes |
| `src/EqWatch.{h,cpp}` | the store watch |
| `compat/` | `cutils/properties.h`, `utils/Timers.h`, `log/log.h`: what GammaEqDsp.h includes |
| `tests/eq_test.cpp` | the property rules, the gate, the chain against the golden vectors, the watch |
| `tests/extplug_test.cpp` | the plugin loaded by alsa-lib over a file PCM and the null PCM |
| `tests/gen_golden.py`, `tests/golden/gammaeq-48k.txt` | the golden vectors: the chain worked out again in Python with single-precision rounding |
| `tests/test_golden.py`, `tests/test_eq_conf.py` | the vectors are current, the model follows GammaEqDsp.h, the key lists agree, 30-eq.conf's shape |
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
- **Android's output:** the golden vectors come from a second working of the same chain, not from a
  capture of Android. Android's build may fuse multiply-adds (clang), so its samples may differ by
  one step of rounding. A capture of DrasticRunner's sink on the Cube, with the same keys and the
  same input, would settle it (TODO.md, EQ).
- **armhf:** no 32-bit copy yet (`/usr/lib32/alsa-lib`, a guessed path). An armhf game gets
  `plain`.
- **Audio Preview** (S-15/preview): Nano plays the preview through `nanoplat::Audio` (MENU-A,
  CU-MENU-A-7), and so through this plugin.
