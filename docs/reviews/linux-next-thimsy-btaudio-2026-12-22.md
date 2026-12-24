# Adversarial review: `linux/src/libthimsy-audioroute/src/thimsy_btaudio.c`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (499 lines). Byte-identical at
linux-next tip `3f3bc53d`, so every finding stands at tip.

Deduped against PR #160: the `pcm_thimsy_route.c` review (the
routing plugin this forwarder feeds; its key-read/watch findings are
that file's, not re-raised), the `audio_route_test.cpp` review
(the session's card rule, its 5 s dead-forwarder check, and the
unverified bluealsa mixer naming — cited where this file's key
behaviour meets it, not re-raised), and the same-uid
`/run/thimsy/props` trust finding (any game can write
`sys.thimsy.audio.a2dp` itself; already filed). `btaudio_core.{h,c}`
is a separate queue file: its decisions are taken as given here,
except where this file's use of them loses information the core
had (finding 2). D35bluetooth and `25-bluealsa.conf` are read as
callers/configuration, not reviewed.

Evidence: full read of the subject, `btaudio_core.{h,c}`,
`tests/btaudio_test.c`, the README, Makefile/CMakeLists,
`25-bluealsa.conf`, and D35bluetooth's start/stop, all at base.
Built from a base extract with
`-Wall -Wextra -Werror -Wshadow -fsanitize=address,undefined`
against alsa-lib and ran it with no `bluealsa` control device
(probe for finding 1); a synthetic ALSA `multi` PCM probed
`poll_descriptors_revents` argument checking (finding 4). No
device, snd-aloop card, bluez-alsa, or Bluetooth sink run: PCM/
control behaviour on the shipped names is assessed from the code
and alsa-lib's contracts, not observed. Note the shipped test
shape: `btaudio_test` links only `btaudio_core.c`; `make check`
builds `thimsy-btaudio` when alsa-lib headers exist but never
runs it, so nothing in the suite executes this file.

## Verdict

The shape is right and follows the tree's pattern: pure decisions
(which controls mean a sink, silence, drift, the key write) in
`btaudio_core.c` with host tests, this file the alsa-lib seam —
control events, the two PCMs, the copy. The happy path is careful:
both PCMs open before the key is first published, capture is
drained while unpublished, idle silence closes the sink so the
link can suspend, drift correction is bounded to one frame per
period, a stalled sink write drops the period instead of holding
the forwarder, and control/PCM opens retry on a 2 s cadence.

The weaknesses are state honesty at the joins. `published` tracks
what this process last wrote, not what the key file says, and its
failure paths either never retry or retry every loop iteration.
`connected` is a boolean over a control count, while the sink PCM
is bound to one specific device, so device changes that keep the
count above zero are invisible. And a PCM failure after publishing
leaves the key at `1` — the session keeps routing every stream to
the loopback card — although the header promises the key is
removed when the sink's PCM fails.

## Medium-high

### 1. `published` is this process's memory, not the key: a stale key survives start and stop, a failed removal is never retried, a failed publish retries every iteration

`tb_publish` (`:117-127`) returns early when `published == on`, and
on a write failure leaves `published` unchanged with no retry
time recorded. Three shapes follow.

A key left by a killed forwarder: `main` (`:491`) calls
`tb_write_key(run_dir, key, "")` and ignores the result, despite
the comment "A key a killed forwarder left says nothing about
this one." If that removal fails (props dir not yet made,
permissions, a name planted where unlink fails), the stale `1`
stays, and because `published` starts 0, the shutdown
`tb_stop_forwarding` → `tb_publish(s, 0)` is a no-op — the file is
never touched again until a sink connects. Meanwhile the session's
5 s check sees this daemon's pid alive in the pidfile, so the
stale key is believed and every stream is routed to the loopback
card with no sink connected. Probe-verified: with the key file
present in a read-only props dir, the daemon started, ran, and
stopped on SIGTERM with the `1` still in place and nothing logged
about it. D35bluetooth's stop removes the key, but its start does
not, so a kill-then-restart cycle carries the stale key into the
new daemon.

A failed removal while running: sink disconnects,
`tb_stop_forwarding` → publish 0 fails, `published` stays 1,
`connected` is now 0 and capture is closed, so `tb_timeout`
(`:375-383`) returns -1 and the loop sleeps in `poll()` on the
control device with no retry armed. The key says `1`, the pid is
alive, the session keeps the Bluetooth card, and sound goes to a
loopback nobody forwards — until the next control event or
SIGTERM (which retries exactly once).

A failed publish: both PCMs open, publish 1 fails, `published`
stays 0 and `open_retry_at` is in the past, so the loop top
(`:396`) calls `tb_start_forwarding` again on every iteration —
each attempt logs a line. With capture poll descriptors that is
~50 log lines a second into `btaudio.log` on tmpfs; if capture
gave no descriptors (finding 4) `tb_timeout` returns 0 and it is
an unbounded busy loop with a log write per turn. Fix: record a
retry time on publish failure (both directions), arm the loop
timeout for a pending removal, check the initial removal's result
(and retry it like a removal), and log once per distinct failure.

### 2. Sink identity is a count, the PCM is a device: a second sink, or one of two leaving, is invisible

`tb_recount` (`:345-361`) reduces bluez-alsa's controls to
`n > 0`. Once `connected` is 1, any recount that still finds an
A2DP control does nothing — including a second sink connecting
(the shipped sink name is `bluealsa:DEV=00:00:00:00:00:00`, "the
sink connected last", `25-bluealsa.conf`), the first of two sinks
disconnecting, or the connected sink being replaced by another
between events. The open sink PCM stays bound to the device it
was opened against: if that device is still connected, audio
keeps going to the old headphones while the user (and bluealsa's
last-connected rule, and the volume control the session picks)
has moved to the new one, indefinitely; if it left, the write
eventually fails and finding 3's path applies. The count also
cannot say which device: `tb_is_a2dp_element` is a substring
match, so a device whose alias contains "A2DP" connected only for
HFP/battery counts as a sink and starts forwarding (opening the
last A2DP PCM, or failing/retrying if there is none), and each
real sink contributes two controls (volume and switch), so the
number itself is not a device count either. Fix: track the set of
A2DP control names (or the device part of them) and reopen the
sink when the set changes, not only when it empties; anchor the
element match to bluez-alsa's "<alias> A2DP ..." shape in the core
when that file is reviewed.

### 3. A PCM failure after publishing keeps the key at `1`: no wired fallback, and reopening is driven by sound, not time

The header (`:38-39`) promises: "When the sink goes (its controls
removed, or its PCM fails), the key is removed." The code removes
it only on control removal. A sink write failure (`:291-296`)
closes the sink, sets `open_retry_at`, and keeps `published` 1;
a capture failure that cannot recover (`:252-258`) closes capture
and reopens it, key untouched; a capture that will not reopen
retries every 2 s with the sink held open and the key at `1`
(`tb_start_forwarding`, `:203-213`, skips the sink because
`published`). In all of these the session keeps giving every
stream the loopback card, so a permanently broken sink/capture
(loopback card unloaded, bluealsa PCM wedged but its controls
still listed) is silence with no fallback to speaker/jack/HDMI,
for as long as the control count stays above zero.

Reopening the sink is also not timer-driven once published:
`tb_timeout` arms `open_retry_at` only while `!cap ||
!published`, so after a write failure or a failed idle-reopen the
sink is retried only when a non-silent period arrives and the
retry time has passed (`:268-273`). A short sound that arrives
inside the 2 s retry window, or whose reopen attempt fails, is
discarded whole; if nothing plays after it, the sink stays closed
with the key at `1` and no attempt is made until the next sound.
The same applies to the first sound after idle-close: one failed
open loses that sound and arms no timer. Fix: either unpublish on
PCM failure (as documented) and let the existing start path
retry, or arm the retry timer while published-but-sinkless and
bound how long the key may say `1` with nothing forwarding.

### 4. "No events" is detected as "no poll descriptors", and descriptor errors stall or spin the loop

`tb_open_ctl` (`:330-342`) logs a subscribe failure and continues;
the 5 s recount (`:424-427`) and the `tb_timeout` recheck arm
(`:378`) engage only when `snd_ctl_poll_descriptors` returned 0.
A control device that has poll descriptors but refused the
subscription — the exact case the log line describes, "counting
every 5000 ms" — is never counted again after the initial
recount: sink connect/disconnect is invisible for the life of the
process. The capture side has the mirror hole: if
`snd_pcm_poll_descriptors` returns 0 or an error (`:402-405`,
error folded to 0), capture is never read and no timer fallback
exists; with the key published, audio stalls silently while the
loop sleeps on the control device.

Descriptor counts are also unchecked against the space given:
ctl is capped at `TB_MAX_FDS/2` and capture gets the remainder
(`:398-405`), and the returned counts are used as-is for `poll()`
and the `revents` calls. If a plugin's descriptor set does not
fit, the truncated set makes `snd_*_poll_descriptors_revents`
fail (probe: alsa-lib returns `-EINVAL` when `nfds` does not
match the descriptor count) — and both revents results are
ignored (`:416`, `:432`), so `poll()` returns ready on the
same descriptors every iteration and the loop spins at 100% CPU
without recounting or forwarding. Capture `POLLHUP`/`POLLNVAL`
without `POLLIN|POLLERR` (`:432-433`) is the same spin: the device
is gone, nothing closes or reopens it, the key stays `1`. Fix:
remember whether the subscription succeeded and recheck on that,
give capture a timer fallback (or fail the open) when it has no
descriptors, clamp/validate descriptor counts against
`*_poll_descriptors_count`, and treat revents failure and
HUP/NVAL as device failure (close and reopen on the retry
cadence, as the control side already does).

### 5. SIGTERM can be slept through, and the "non-blocking" calls can block the stop

`g_stop` is checked at the loop top and after `poll()` returns
(`:387`, `:407`), but not before entering `poll()`. A SIGTERM
delivered while the loop is in `tb_open_ctl`/`tb_recount`/
`tb_start_forwarding` at the top of an iteration — with no sink
connected, the common idle case — sets the flag and the process
then blocks in `poll(fds, …, -1)` until a control event arrives.
D35bluetooth waits 2 s and then KILLs, and removes the key
itself, so the user-visible cost is a killed daemon and a log
that never says "stopped"; but the documented "SIGTERM: the key
is removed, everything closed, exit 0" does not hold. The same
shape, bounded, inside forwarding: a stalled sink write waits up
to `TB_SINK_WAIT_TRIES × TB_SINK_WAIT_MS` = 1 s before the flag
is looked at (`:223-242`), and `snd_pcm_open`/`set_params`/
`recover`/`close` on the plug→bluealsa stack can block in the
plugin (D-Bus/socket work) despite `SND_PCM_NONBLOCK`, which only
governs PCM I/O; a signal during those is acted on whenever the
library returns, if it returns. Fix: check `g_stop` immediately
before `poll()` (timeout 0 when set), or use a self-pipe/signalfd
in the poll set; the plugin-blocking part is a documented-limit
candidate once the stop path is otherwise prompt.

## Medium

- **A transient control error tears down forwarding.** Any
  `tb_count_a2dp` failure or drain error closes the control
  device and recounts as zero (`:347-351`, `:418-423`), which
  unpublishes the key and closes both PCMs; 2 s later the control
  reopens, recounts, and forwarding restarts. A bluealsa hiccup
  that a recount retry would have ridden out becomes an audible
  route flap to the wired card and back, with streams moved twice
  by the routing plugin. The two-step element list
  (`:302-320`) also trusts the first count: elements added between
  the calls are truncated to the allocated space (their event
  should re-trigger a recount, but an event-queue overflow in the
  same window loses it), and the count from the device sizes an
  allocation with no bound.
- **Negotiated PCM parameters are not verified.** Capture/sink
  setup (`:147-199`) asks for S16_LE stereo 48 kHz and a latency,
  then reads back only buffer/period. Rate, channels, and format
  actually granted are never checked, `period == 0` is the only
  sanity test, sink `buffer` may be 0 (drift then treats queued
  as unknown forever), and a period far from 20 ms — a plugin
  rounding the 80 ms latency differently — silently changes the
  wake cadence, the idle-close granularity, and the drift
  thresholds, and sizes the `realloc` (`:159-166`, unchecked
  multiplication, failure retried every 2 s with the capture
  closed). With `--capture`/`--sink` naming anything other than
  the shipped pair, a mono or 44.1 kHz grant would be copied as
  if it were stereo 48 kHz.
- **Silence is exact-zero and period-driven.** Idle-close needs
  3 s of all-zero periods (`:262-266`): a stream that dithers or
  idles at ±1 LSB keeps the sink open and the link awake forever,
  and if capture periods stop arriving (dmix closed, loopback
  clock stopped, capture wedged) `silent_since` is never
  evaluated, so the sink is never idle-closed either. Conversely
  a capture xrun/recover does not reset `silent_since`, so the
  first silent period after a long stall can close the sink
  immediately. Partial periods are forwarded as-is, one period
  per poll wake, so after a stall the backlog is played out stale
  at one frame of drift correction per period rather than
  dropped to the live edge (bounded in practice by the 80 ms
  capture buffer, then xrun).
- **Write-drop is reported as success.** When the wait budget is
  exhausted `tb_write_sink` returns 0 with the remainder of the
  period unwritten (`:232-234`); the caller cannot tell a dropped
  period from a played one, `snd_pcm_wait`'s own result is
  ignored (an erroring wait just burns the two tries), and the
  wait budget is cumulative across partial writes within a
  period. A sink that accepts a few frames then stalls loses the
  rest of every period with nothing logged and no drift
  accounting for the loss.
- **Unbounded event drain.** `tb_drain_ctl` (`:364-371`) reads
  until `EAGAIN`; a control device generating events continuously
  (volume-sync chatter from a headset, a buggy plugin) starves
  capture forwarding for as long as the stream of events lasts,
  and the recount that follows is the only thing the drain was
  for. Bound it per iteration and recount anyway.
- **Retry logging is unbounded.** Capture/sink open failures log
  every 2 s forever (`:152`, `:187`), publish failure far faster
  (finding 1), into an append-only `btaudio.log` on tmpfs with no
  rotation in D35bluetooth. A Bluetooth-on device with a broken
  loopback card grows the log ~43k lines a day; the control-open
  failure is already quiet for exactly this reason.

## Medium-low

- **Operator surface is trusted whole.** Duplicate options
  last-win silently; `--capture --sink` takes `--sink` as the PCM
  name; `--help` is a usage error (exit 2). `--run-dir`/
  `$THIMSY_RUN_DIR` and `--key` are not checked against where the
  session watches, so a mismatched environment publishes a key
  nobody reads and forwards silence with a healthy-looking log.
  There is no singleton lock: D35bluetooth's pidfile is the only
  guard, and a second instance (pidfile lost, manual start)
  removes/publishes the same key and opens the same capture side
  against the first. As root, the PCM/control names are alsa-lib
  configuration, so a name like a `file` PCM would write audio to
  an arbitrary path — operator-supplied only, but worth a line in
  the header since the daemon runs privileged.
- **Small state leftovers.** `silent_since` is reset on capture
  open but not on sink reopen or stop/start forwarding;
  `buf_frames` only grows; `tb_close_capture` does not drop
  before close (a capture-side close can wait on the device);
  `SIGHUP` has no handler, so a hangup kills the daemon and
  leaves the key for the session's 5 s check and D35's stop to
  clean up.

## Cleared

- Core/seam split is as the tree asks: no Android-shaped code, no
  Nano code, alsa-lib only; the key is published only after both
  PCMs first open, and capture is drained while unpublished so
  the loopback does not back up (`:436-440`).
- Drift correction is bounded (one frame per period, repeat reads
  within the `period + 1` allocation, drop keeps `count ≥ 1`),
  silence scan and element match are the core's tested decisions,
  and the `realloc` failure path keeps the old buffer.
- Control reopen, PCM open retry, and xrun recover-then-start are
  present and cadenced; the signal handler itself is async-safe
  (flag only, no `SA_RESTART` so `poll()` wakes).
- The element list allocation is freed on every path in
  `tb_count_a2dp`; argument parsing rejects empty values and
  invalid keys before anything is opened.

## Gaps

Static review plus the two probes above; no snd-aloop/bluez-alsa/
Bluetooth device run, so whether bluealsa's control device
subscribes and polls as assumed, what period/buffer the plug
stack actually grants, how its PCM behaves on device switch
(finding 2's write-failure timing), and whether capture periods
continue while nothing plays are assessed from code and
contracts, not observed. Whether a second sink or an
alias-containing-"A2DP" device occurs in practice is by
construction. Tip assessed by byte-identity, not by running tip.
