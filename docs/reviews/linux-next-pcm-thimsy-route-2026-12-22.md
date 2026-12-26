# Adversarial review: `linux/src/libthimsy-audioroute/src/pcm_thimsy_route.c`

Queue base `373eaef6` (715 lines). At current `linux-next`
tip `b7f38abd` the file is unchanged (no delta base→tip), so
every finding stands at tip. Review only — no fixes, no
merges.

Deduped against the comprehensive/laptop-pass reviews (the
same-uid `/run/thimsy/props` trust boundary — any game can
write `sys.thimsy.audio.card` and move every stream; that is
the already-filed props finding, not re-filed), the
documented known limits in the file header/README (cached
poll descriptors naming the old slave, the smaller-slave
blocking wait in `tr_transfer`, playback only, armhf copy
missing), and the recurring PR #160 themes (success reported
without verification, one-shot events with no retry,
unbounded waits). Items below are new instances that
materially extend those, in this file.

Evidence: full read of the subject, `route_core.{h,c}`,
`tests/ioplug_test.c`, `tests/core_test.c`, the README,
CMake/Makefile, `20-route.conf`, and the session's
`AudioCard.cpp` publisher, all at base. Built and ran the
suite locally from a base extract (`make check`, ASan/UBSan,
alsa-lib 1.2.11): core 33/33, btaudio 50/50, ioplug 21/21.
Two probes against the built plugin with a synthetic ALSA
conf (file PCMs over `null`): a switch to a card whose slave
cannot yet be opened, then made openable with no further key
change; and a FIFO planted at the key path. No device, dmix
on real hardware, HDMI, or Bluetooth run.

## Architecture verdict

The shape is right and is the pattern the tree asks for: the
pure decisions (card parse, slave name, queued frames,
mirrored pointer, boundary, rate limit) are in
`route_core.c` with host tests and no alsa-lib, and this file
is the Linux-only seam — ioplug callbacks, the inotify watch,
the switch. Nothing Android-shaped leaks in, the slave is
whatever the configuration defines, and the switch opens and
sets up the new slave before dropping the old, so a card
that cannot be opened leaves the stream where it is.

The weakness is the state machine around failure. Following
the key is edge-triggered with no retry, "wanted" conflates
unreadable/invalid/unset, the fallback to the conf's card
exists only at `snd_pcm_open`, and several callbacks report
success for work that did not happen (drain after resume,
drain on error, start/stop/pause). The happy path the
ioplug test pins — open on the key's card, follow it, stay
when a card name does not exist, `follow false`, unset key —
works; everything one step off it (a card that appears late,
a slave that opens but cannot be set up, a dead slave at
prepare, a watch that dies) degrades silently and, in the
retry case, permanently for that stream.

## Findings (new / materially extended only)

### Medium-high

1. **A failed switch is never retried in inotify mode, so a
   card that becomes available a moment later is never taken**
   (`tr_follow` `:243-259`, `tr_switch` `:206-239`). The watch
   event is consumed, `tr_switch` fails (card still
   registering after the HDMI uevent burst, dmix busy, hw not
   yet openable), and nothing re-arms: `tr_follow` returns
   early until the *next* key change, and the session only
   republishes when the chosen card changes
   (`AudioCard.cpp:92`). The stream stays on the old card
   indefinitely while the key names the new one — the exact
   live-switch failure AUDIO-ROUTE exists to prevent, with
   one log line. Probe-verified: key moved to a card whose
   slave file's directory did not exist, the directory was
   then created, and two further writes 300 ms apart still
   landed on the old card; the new card received nothing.
   The poll path has the opposite defect: with no watch,
   `tr_follow` re-reads the key every `TR_POLL_MS` and
   re-attempts (and re-logs via `SNDERR`) a doomed switch
   every second, forever. Fix: while `wanted != slave_card`,
   retry on a backoff (and log once per distinct failure),
   in both modes; pin it in `ioplug_test` by making the
   missing card appear without touching the key.

2. **Reading the key can block the audio thread forever**
   (`tr_read_key` `:111-120`). `open(key_path, O_RDONLY |
   O_CLOEXEC)` has no `O_NONBLOCK` and no regular-file check,
   and it runs inside `tr_transfer` (via `tr_follow`), at
   prepare, and at open. A FIFO at the key path — planted by
   anything that can write the props directory, or left by a
   crashed writer — hangs the open/write indefinitely.
   Probe-verified: with a FIFO at
   `props/sys.thimsy.audio.card`, `snd_pcm_open("route")`
   did not return within 3 s (killed by timeout). A symlink
   to a FIFO or a slow device is the same hang, and every
   program that plays sound loads this plugin. Fix:
   `O_NONBLOCK`, `fstat` and require a regular file, treat
   anything else as unreadable.

3. **The watch can die silently and following stops for the
   life of the stream** (`tr_watch_open` `:128-135`,
   `tr_watch_changed` `:138-152`, `tr_follow` `:249-253`).
   The watch asks only for `IN_MOVED_TO | IN_CLOSE_WRITE |
   IN_CREATE | IN_DELETE` on the directory and the drain
   loop recognises only `IN_Q_OVERFLOW` and the key's name.
   If the props directory is deleted/moved and recreated
   (session restart, tmpfs remount), inotify delivers
   `IN_DELETE_SELF`/`IN_MOVE_SELF`/`IN_IGNORED`, none of
   which is handled: `inotify_fd` stays ≥ 0, so the poll
   fallback never engages, no re-watch is attempted, and
   key changes are invisible until the next prepare forces
   a read. The drain loop is also unbounded — it reads
   until `EAGAIN`, so a writer flooding the props directory
   with events (any key, not just this one) keeps
   `tr_transfer` draining instead of writing audio. Fix:
   handle the self/ignored masks by closing the fd (falling
   back to poll) and re-trying `tr_watch_open` on the poll
   cadence; bound the drain to a fixed number of reads per
   check and remember overflow.

### Medium

4. **"Wanted" conflates unreadable, invalid, and unset — all
   move the stream to the conf's card** (`tr_read_key`
   `:111-120`, `tr_wanted` `:123-126`). A transient read
   failure (`EINTR`, a momentary permission/rename race), a
   value the parser rejects, and a genuinely unset key are
   indistinguishable, and while following, each switches the
   stream to `default_card` (dropping up to a buffer), then
   back when the key reads cleanly again. Two shipped cases:
   the session publishes a card past 7 with only a log line
   (`AudioCard.cpp:98-102`), which parses as invalid here, so
   live streams go to card 0 while launch-mode programs fail
   on the same choice — the two modes disagree about where
   sound goes; and a hand-written or corrupted value does
   the same. At open, falling back to the conf's card is the
   documented behaviour; while following, unreadable/invalid
   should mean "stay", and only a clean unset should mean
   the conf's card. `ioplug_test` pins unset-at-open only.

5. **The conf-card fallback exists only at `snd_pcm_open`; a
   slave that opens but cannot be set up strands the stream**
   (open `:664-676`, `tr_constraints` `:505-540`,
   `tr_hw_params` `:373-387`). If the key's card is present
   but rejects the fixed format/rate/channels (an HDMI sink
   that will not take 48 kHz S16 stereo through the dmix),
   or is busy, open succeeds, constraints are derived from
   that slave (or silently from the hard-coded defaults when
   `hw_params_any`/set-format/channels/rate fails,
   `:513-515`), and every `hw_params` fails with no attempt
   on the conf's card. The state left behind is also wrong:
   `tr_hw_params` sets `configured = 1` and the new
   buffer/period *before* `tr_slave_sw`, so an sw-params
   failure returns an error to the application while the
   plugin considers itself configured; a failed reconfigure
   leaves `configured` and the old `slave_buffer`/
   `slave_period` describing a slave whose hw params may
   have been torn down. `tr_sw_params` likewise records
   `avail_min`/`boundary` before applying them (`:396-402`),
   and `avail_min`/`boundary`/`slave_buffer` survive
   `hw_free` into the next configuration (`:389-394`), so
   the pointer and the first slave sw-params of a
   reconfigure use the previous stream's numbers. The test's
   missing card is an undefined PCM name (open fails); the
   present-but-unusable shape is unpresented.

6. **`slave_running` desync makes drain report success with
   frames still queued; drain/start/stop/pause swallow
   failure** (`tr_recover` `:271-279`, `tr_drain` `:419-431`,
   `tr_start`/`tr_stop` `:283-296`, `tr_pause` `:433-443`).
   `tr_recover` clears `slave_running` unconditionally, so a
   successful `snd_pcm_resume` leaves a running slave marked
   not-running; `tr_drain` then skips the drain entirely,
   forces `SND_PCM_STATE_SETUP`, and returns 0 with the
   queue unplayed — the application is told the stream
   drained. Drain also ignores the results of
   `snd_pcm_drain` and both `snd_pcm_nonblock` calls, treats
   an `avail` error as "nothing queued", and returns 0 when
   `tr_kick` could not start a prepared slave holding
   frames. `tr_resume`'s `EAGAIN` loop (`:275`) has no
   deadline, so a slave that keeps answering `EAGAIN` spins
   at 1 ms inside the callback forever. Start and stop
   return 0 whatever `avail`/`drop` said. None of
   drain/pause/resume/stop is exercised by `ioplug_test`
   (the null slave accepts everything and drains instantly).

7. **Transfer treats every unexpected error as "card gone",
   and a failed wait is not treated as anything**
   (`tr_transfer` `:327-363`). Anything that is not
   `EAGAIN`/`EPIPE`/`ESTRPIPE` — `EINTR`, `EINVAL`,
   `EBADFD` from a state the application put the stream in —
   goes down the card-gone path: switch (dropping what the
   old slave held), reopening even the *same* card when
   wanted and default both equal the current slave
   (`:357`), then retry. A signal interrupting `writei`
   should not cost a buffer of audio and a slave reopen.
   Conversely, in the smaller-slave wait, `snd_pcm_wait`'s
   result is ignored (`:349`): a wait that fails at once
   (`ENODEV` — the card actually gone) loops three 1 s
   waits under the ioplug lock and returns `-EIO` without
   attempting the replacement the error path exists for.
   The `failures` counter is shared between the xrun and
   card-gone arms, so mixed sequences give up earlier than
   either arm's budget suggests.

8. **A dead slave is only replaced from the transfer path;
   prepare/hw_params/poll on it just fail**
   (`tr_prepare` `:404-414`, `tr_hw_params` `:373-387`,
   poll/delay `:450-471`). `tr_prepare` force-follows only
   when the key names a *different* card; if the slave died
   (HDMI unplug) and the key still names that card — the
   session has not republished yet, or the conf's card is
   the dead one — prepare returns the slave's error and an
   application in a prepare/retry loop never reaches the
   transfer path that would replace it. `hw_params` on a
   dead slave fails the same way, with no fallback attempt
   (finding 5). `poll_descriptors_count`/`poll_descriptors`/
   `poll_revents` forward the dead slave's negative result,
   and `delay` reports 0, so an application polling for
   writability sees an error or a ready stream rather than
   a switch. The header's "a slave that fails is replaced"
   holds only for failures that surface in `writei`.

### Medium-low / low

- **Conf validation gaps** (`:600-661`, `tr_constraints`
  `:531-538`): `rate` is cast from `long` to `unsigned int`
  with only a positivity check, so a rate past 2^32 wraps to
  a small one instead of being rejected; period/buffer byte
  constraints multiply the slave's frame limits by
  `frame_bytes` into `unsigned int`, and when a slave's
  minimum period/buffer exceeds the hard caps the code
  raises the cap to the minimum (`:524-525`), so the
  product can overflow the constraint it advertises.
  `key "."`/`".."` passes the no-slash check and names the
  directory/its parent (read always fails, watch never
  fires); an empty `run_dir` makes the key path `/<key>`;
  an empty or self-referential `slave_prefix` (a prefix
  naming this same PCM type) recurses in `snd_pcm_open`
  with no depth guard. The shipped conf uses none of these;
  they are reachable from any user ALSA config that names
  the type.
- **`frame_bytes` truncates non-byte-multiple formats**
  (`:653-657`, used at `:335`): `physical_width / 8 *
  channels` floors, so a format whose physical width is not
  a multiple of 8 (or whose area `first`/`step` are not
  byte-aligned, `:330`) makes transfer advance the buffer
  pointer by the wrong stride and hand the slave misaligned
  frames. The shipped S16_LE is exact; the conf accepts any
  format alsa-lib names.
- **One 32-byte read decides the key** (`:112-119`): a value
  with more than ~30 bytes of surrounding blanks, or a short
  read on a slow filesystem, parses as invalid and (finding
  4) moves the stream to the conf's card. The store writes
  one digit with no newline, so this needs a hand-written
  file; a loop-until-EOF with a small cap is the cheap fix.
- **`io.poll_fd` is set once from the first slave and never
  updated on switch** (`:689-695` vs `tr_switch`). The
  poll-descriptors callback delegates to the current slave,
  so a fresh ask is correct; the stale field matters only
  if an alsa-lib path consults it directly. Noted for
  completeness beside the documented cached-descriptor
  limit, not as a separate defect claim.
- **Test shape**: `ioplug_test` presents one slave shape
  (file over null: infinite buffer behaviour, instant drain,
  every parameter accepted) and one failure shape (undefined
  PCM name). Smaller-buffer slaves, nonblocking writes,
  drain/pause/resume, key deletion/invalid values while
  following, the poll (no-watch) path, and a card appearing
  after a failed switch are all unpresented, which is why
  findings 1, 4, 6, and 7 are green today. There is also no
  count floor, so deleting a scenario stays green (the
  recurring suite theme, noted not re-filed).

## Cleared

- The switch order (open + set up new, then drop + close
  old) and restoring `slave_buffer`/`slave_period` on a
  failed set-up: a failed switch really does leave the
  stream where it was, as documented.
- The mirrored pointer math (`route_core.c` `tr_queued`/
  `tr_hw_pointer`/`tr_boundary`) is clamped and wrap-correct
  for the presented shapes, and core tests pin the boundary
  and switch-jump cases.
- Card parsing is strict (one digit 0–7, blanks only) and
  the slave name is length-checked; conf strings are
  length-checked, unknown fields and capture streams are
  rejected, and only the open function is exported.
- Following is rate-limited (100 ms watch check / 1 s poll)
  and does no per-period work beyond a coarse clock read on
  the happy path; underrun recovery in transfer is bounded
  (3 attempts) and does not report xruns to the application,
  as documented.
- The suite builds warning-free under
  `-Wall -Wextra -Werror -Wshadow` and passes sanitized
  (33 + 50 + 21) on this host, despite the README's
  "written, uncompiled (OA-36)" — that line is stale for
  the host build, though the image/Buildroot build and any
  device run remain unobserved here.

## Refactors, in leverage order

1. Make following level-triggered with backoff: while the
   key names a card the stream is not on, retry the switch
   on a bounded cadence in both watch and poll modes, log
   once per distinct failure, and re-arm/replace a dead
   watch (fall back to poll). This closes findings 1 and 3,
   the two ways the live switch silently stops being live.
2. Split "wanted" into three states — a card, cleanly unset
   (conf's card), unreadable/invalid (stay) — and read the
   key nonblocking from a regular file only (findings 2, 4).
3. Give the slave a single state owner: derive
   `slave_running` from `snd_pcm_state` at drain/start
   instead of a flag three paths clear, propagate
   drain/pause/stop failures, and bound the resume loop
   (finding 6).
4. Route prepare/hw_params failure through the same
   replacement/fallback as transfer failure, and only mark
   `configured` after hw+sw params both succeed (findings
   5, 8).
5. Narrow the transfer error taxonomy (`EINTR` retries,
   state errors surface, only device-gone errors switch)
   and act on `snd_pcm_wait` failure (finding 7); extend
   `ioplug_test` with a smaller-buffer slave, a
   present-but-unusable slave, and the retry/invalid-key
   scenarios.

## Gaps

- No device run: dmix on real hardware, HDMI hotplug,
  Bluetooth loopback card 7, and the session publishing
  under load were not observed; slave behaviour claims
  (dmix open failing for an absent card, pause/drain
  semantics) are from alsa-lib 1.2.11 on this host and
  reading, not the image's alsa-lib or hardware.
- The two probes used synthetic file/null slaves; the
  FIFO hang and the no-retry behaviour are properties of
  this file's logic and reproduce there, but their
  frequency on a device (how often a switch fails
  transiently) is unmeasured.
- Whether any alsa-lib path reads `io.poll_fd` directly
  when a poll-descriptors callback exists was not verified
  against alsa-lib source; noted as a completeness item
  only.
- Consumers above the plugin (Nano's AudioAlsa, SDL/
  RetroArch ALSA drivers, plug/EQ chain behaviour on the
  pointer jump at switch) were read only through the
  README/conf comments, not traced.
