# Adversarial review: `nano/NanoBootChime.cpp`

Queue base `373eaef6` (530 lines). The file is
byte-identical at current `linux-next` tip
`3f3bc53d`, so every finding stands at tip.
Review only; no fixes.

Evidence: the file and `NanoBootChime.h` read in
full at base, callers in `NanoMenuPS3Boot.cpp`
(`earlySfxOneShot`, `ndsAmbianceTick`,
`ps3EarlyAudioTick`, `nanoDirectHandoffTick`) and
the `sys.gammaos.nano.direct_test` hook in
`NanoMenu.cpp` read for contract use, the
`[firmware]`/`[dropped-linux]` partition in
`nano/build/sources.txt` checked. The WAV parser
was extracted from the base file and probed with
crafted files (normal, 22050 Hz mono, 44100 Hz
4-channel, 65535-channel, WAVE_FORMAT_EXTENSIBLE,
odd-sized `fmt `, data-before-fmt, and a 586-byte
file claiming a 1 GiB data chunk); the whole TU
syntax-checks clean (`-Wall -Wextra`) against stub
tinyalsa/cutils/log headers. No test in the tree
links this TU. Deduped against the stubgen review
(the Linux link gets generated no-op stubs for
`nanoDirect*`; that mechanism is not re-filed) and
the sources.txt review (the partition itself).

Verdict: the shape is right for the window it
serves — one detached worker owning the substream
only while a voice or the hold is up, one-shots
mixed over the looping bed instead of preempting
it, per-voice gain with clipping, a 60 s wall cap
on both the loop and the silent hold, MTK/SPRD
devices excluded to the AAudio path, the smart-PA
card picked over card 0 on the RG DS Plus, and
existence-guarded route-enable so one binary
covers rk817, Allwinner, ES8388 and MTK codecs.
The weaknesses are that the header's contract
(non-blocking, render-thread safe, failure marks
the path unusable, shutdown closes before AAudio
opens) is not what the code does at the edges,
and that identity — of the WAV format, the card,
the loop voice, and the mixer state it rewrites —
is trusted or cached past the point where it can
change.

## Medium-high

1. **The "non-blocking, render-thread safe" calls
   do synchronous, unbounded file I/O and
   allocation on the caller.** `nanoDirectPlayOneShot`
   and `nanoDirectStartLoop` (:470, :481) call
   `loadDVoice` inline: `fopen`, parse, then
   `out.pcm.resize(w.dataLen / 2)` (:123) sized by
   the header's claimed data length before a single
   byte is checked against the file. Probe: a
   586-byte WAV claiming a 1 GiB data chunk is
   `ok` from `parseWav`, and the resize shape it
   drives took 3.58 s and ~1 GiB RSS zero-filling
   on this host; a larger claim is an uncaught
   `bad_alloc` on the render thread. The paths are
   not all shipped assets: `dsiAudioPath` prefers a
   `/data/system/nano_xmb/audio/` dev override, and
   the `direct_test` property plays an arbitrary
   path. There is also no cache (every nav SFX
   re-reads and re-allocates the whole clip), no
   cap on the one-shot queue or the active-shots
   vector (each entry a full PCM copy, mixed at
   O(shots × 960) per period), and the loop voice
   exists twice (the engine's `loopVoice` plus the
   worker's copy). A stuck input repeat or a large
   ambiance file is render-thread stall and memory
   the header says cannot happen.

2. **WAV format identity is recorded, then ignored
   in playback.** `parseWav` accepts any rate and
   any channel count above zero (:76; probe:
   22050 Hz mono, 44100 Hz 4-channel and
   65535-channel all `ok`), but the PCM is always
   opened 48 kHz stereo (:327) and the mixer
   treats every non-mono voice as stereo
   interleaved (:348, :364). A 44.1 kHz clip plays
   fast and sharp, a 22.05 kHz clip at double
   speed, and a 4-channel clip folds all four
   channels into the stereo sequence at half
   duration. The comment at :88 says the shipped
   files are verified S16/48k/2ch, but nothing
   enforces it where the file actually comes from
   (dev override, `direct_test`, the next asset
   added), and `w.rate` is never read after the
   `> 0` check. Conversely a valid
   WAVE_FORMAT_EXTENSIBLE file (tag `0xfffe`, the
   shape many editors write for plain PCM) is
   rejected outright (:66).

3. **Shutdown does not guarantee the card is
   closed, and work queued around it can be lost
   or resurrect the engine.** `pcmOwned` is set
   only after `pcm_open` succeeds (:339), so a
   `nanoDirectShutdown` that lands while the
   worker is in `directEnableSpeaker()` /
   `pcm_open` sees `pcmOwned == false`, waits
   0 ms, logs success, and the worker then opens
   and owns the PCM after the caller has been told
   the handoff is safe — the exact EBUSY race
   against the HAL the bounded wait exists to
   prevent. The same window exists at worker exit:
   `pcmOwned` clears in `closePcm()` before
   `workerRunning` clears under the lock (:397),
   so a one-shot or hold queued in between sees
   `workerRunning == true`, spawns nothing, and is
   dropped when the old worker finishes exiting.
   And `pcm_write` has no deadline: on a codec
   whose DMA stalls the way the SPRD comment
   describes (excluded only for the two named
   families), the worker blocks inside the write
   past the 1 s wait, `nanoDirectShutdown` returns
   with `pcmOwned=1`, and nothing ever aborts or
   closes from another thread — the card is held
   indefinitely, past both wall caps, which are
   only checked between periods.

4. **Worker exit paths neither latch failure nor
   clear the request, so caps and yields are not
   sticky.** The header promises the engine "marks
   itself unusable on the first pcm_open/pcm_write
   failure" (NanoBootChime.h:13-14); only the
   open-failure path sets `gEng.failed` (:336).
   A write error (:375), the loop wall-cap (:381)
   and the hold-open wall-cap (:390) all `break`
   with `haveLoop` and `holdOpen` still set in the
   engine, so the next one-shot respawns the
   worker, which re-syncs the same loop from the
   beginning with a fresh 60 s cap, or re-holds
   silence for another 60 s. The caps therefore
   bound one worker lifetime, not the card
   ownership they are documented to bound, and a
   write-error yield retries on the next nav sound
   instead of falling back. The open-failure latch
   has the opposite asymmetry: `failed` is never
   cleared, so if a later unconditional
   `direct_test` play respawns the worker and the
   open now succeeds, `nanoDirectAudioUsable()`
   still reports false for the rest of the session
   even though the direct path demonstrably works.
   `nanoDirectShutdown` also leaves `holdOpen`
   set, so a respawn after shutdown silently
   re-holds the card.

5. **Mixer route mutation happens before the PCM
   open is even attempted, is never restored, and
   the generalized walk trusts control names.**
   `directEnableSpeaker()` runs on every (re)open
   ahead of `pcm_open` (:324-328), so a failed
   open (EBUSY against the HAL, the normal
   post-boot `direct_test` shape) still rewrites
   the route under whoever owns the card. Nothing
   snapshots or restores prior values; the comment
   relies on the audio server re-programming its
   route, which covers the controls the HAL touches
   and not the ones it assumes at defaults. The
   explicit list sets absolute values in unknown
   units (`DAC volume` 160, `headphone volume` 60,
   output volumes 30) without checking type or
   range or the `mixer_ctl_set_value` result, and
   logs them as set regardless; a same-named enum
   control would take the integer as an enum index.
   The generalized walk (:238-285) turns on every
   boolean whose name matches
   speaker/headphone/lineout/receiver/earpiece/
   playback-switch shapes — speaker and headphone
   and lineout together, not the one output in
   use — and lifts any matching analog output
   volume parked at its minimum to its maximum.
   The exclusion list (capture/mic/adc/loopback/
   bypass/jack/sidetone/monitor/detect/mute) is
   name-shape only: an inverted or
   differently-meaning switch that matches the
   positive shapes and none of the exclusions is
   flipped on a codec nobody has tested, at full
   output volume, before the HAL ever runs.

## Medium

6. **Loop replacement while playing is silently
   ignored, and start failure is reported as
   success to the caller.** The worker syncs the
   bed only on the `!loopActive -> loopActive`
   edge (:309-310): `nanoDirectStartLoop` with a
   different file while a loop is active updates
   `loopVoice` and the live gain but the old
   content keeps playing, and a stop/start pair
   that lands within one period likewise keeps
   the old voice and the original `loopStartMs`
   cap. The header documents set/replace. In the
   other direction, `nanoDirectStartLoop` returns
   void and `ndsAmbianceTick` sets
   `mDirectAmbiancePlaying = true` unconditionally,
   so a load failure (missing/corrupt ambiance,
   including a corrupt dev override shadowing the
   bundled file) is never retried for the whole
   boot window; `earlySfxOneShot` likewise returns
   true — suppressing the AAudio fallback — even
   when the one-shot failed to load or the worker
   then fails to open the card.

7. **Card and exclusion identity is cached
   forever, including negative answers taken
   before the hardware settles.** `directCard()`
   (:144), `nanoBootChimeIsMtkDevice()` (:417),
   `nanoBootChimeIsSprdDevice()` (:441) and the
   `hasNode` check in `nanoDirectAudioUsable()`
   (:465) all latch their first answer for the
   process. If the first call lands before
   `/proc/asound/card0/id` or the smart-PA PCM
   node exists or is writable, an MTK/SPRD device
   is cached as direct-usable (the silent/
   contending path those exclusions exist to
   avoid), the RG DS Plus is cached to card 0
   (headphone path, silent speaker), or the
   direct path is cached unusable for the session.
   The exclusions also read card 0's id only,
   while the card actually driven may be the
   forced or smart-PA card; the forced
   `persist.gammaos.nano.direct_card` value is
   accepted at any non-negative index with no
   existence check before it drives mixer/PCM
   opens; and the PCM device is always device 0,
   so a card whose playback is on another device
   is simply unusable with no diagnostic beyond
   the open failure latch.

8. **Parser edges beyond the format-identity
   finding.** A `fmt ` chunk shorter than 16 bytes
   reads `channels`/`rate`/`bits` from
   uninitialised stack beyond the bytes read
   (:59-65). An odd-sized `fmt ` chunk is skipped
   without its RIFF pad byte, so the next chunk
   header is misread and a valid file is rejected
   (probe: `fmt ` size 17 with pad -> not ok),
   while unknown chunks are pad-aligned correctly
   (:73). `fseek` results are never checked, a
   chunk size of `0xffffffff` wraps the aligned
   skip to 0, a truncated data chunk plays its
   partial contents with no indication, duplicate
   `fmt `/`data` chunks resolve first-data-wins
   with no consistency check, and `blockAlign`/
   `byteRate` are never validated against
   channels/bits/rate.

9. **Gain is not sanitised before the float->int
   cast.** A NaN gain passes every guard
   (`gain <= 0.0009f` and `gain < 0.0f` are both
   false for NaN) and reaches
   `(int)(gain * 32768.0f + 0.5f)` in the mixer
   (:347, :363), which is undefined behaviour for
   NaN and for infinities/very large values before
   the clamp that follows it. Callers compute
   bounded gains today; the API takes a bare float
   from three call sites and the live-gain atomic
   can be set independently of any voice.

10. **No drain or tail flush before the PCM is
    closed.** When the last one-shot finishes, the
    worker writes its final full period and the
    next loop iteration closes the PCM
    immediately (:306-315); the config leaves
    start/stop thresholds at tinyalsa defaults
    (memset config, :326) and there is no drain,
    stop, or trailing-silence write anywhere in
    the file. Whether the last up-to-a-buffer of
    audio is heard is therefore left to tinyalsa's
    close semantics, which nothing here pins. The
    two themes mask this by holding the card open
    with silence through the boot window; a lone
    one-shot (the `direct_test` shape, or any
    future caller without the hold) is exposed to
    a truncated tail.

## Medium-low

11. `ensureWorkerLocked` sets `workerRunning =
    true` before `std::thread(...).detach()`
    (:400-405); if thread creation throws, the
    exception propagates to the render thread and
    the latch stays true with no worker, so every
    later play queues into a dead engine. The
    cached-identity statics in finding 7 are also
    plain `int`s read and written without
    synchronisation; today the callers are
    effectively one thread plus the worker's
    `directCard()`, which is a convention, not a
    stated contract.

12. The device route tables and the name-heuristic
    walk live in this firmware TU with no catalog
    facts behind them, so each new codec is a code
    change here (the multi-device plan already
    notes one device conditional lost in this
    file's rewrite), and the pure parts — WAV
    parsing, mixer decision, card/exclusion
    identity — are not separable from
    tinyalsa/cutils, which is why no test links
    the TU and the parser edges above are
    unpresented anywhere.

## Cleared

- The mixing core is sound: loop plus one-shots
  summed per period with per-voice gain and S16
  clipping, mono duplicated to both channels,
  stereo taken as interleaved pairs, loop wrap at
  the exact sample boundary, finished shots
  retired, and the live loop gain read once per
  period lock-free.
- The park/wake shape is right: the PCM is closed
  when nothing is playing and no hold is up, the
  CV predicate covers queue/loop/hold/shutdown,
  and both the loop and the silent hold have a
  wall cap checked between periods (finding 4 is
  about the cap not surviving a respawn, not its
  absence).
- The MTK/SPRD exclusions and the smart-PA card
  pick are the right shape and device-confirmed
  per the comments; the explicit route controls
  are existence-guarded per codec, and the mute/
  capture exclusion in the generalized walk shows
  the active-high-mute trap was considered.
- An open failure does clear the queued one-shots
  and the loop request and latches `failed` so
  callers fall back to AAudio (finding 4 is the
  asymmetry with the other exit paths).
- Unknown RIFF chunks between `fmt ` and `data`
  are skipped pad-aligned, which is the shape the
  shipped files actually have; 16-bit PCM is
  enforced; a muted one-shot is dropped before
  any file I/O.

## Gaps

Static review plus the parser probe and a
syntax-only compile against stub headers; no
device, tinyalsa, codec, or audio-HAL run, so
mixer-control shapes on untested codecs, tinyalsa
close/threshold semantics (finding 10), PCM DMA
stall behaviour, and the route the HAL does or
does not re-program at handoff are assessed from
the code and its device-confirmed comments, not
observed. The shipped WAV assets are not in this
tree (patch-created), so their actual rate/
channel shape is taken from the comment at :88.
Caller behaviour is assessed from the three tick
call sites and the `direct_test` hook at base.
Probe extract cleaned up.
