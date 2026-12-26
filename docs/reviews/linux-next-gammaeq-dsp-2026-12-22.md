# Adversarial review: `nano/GammaEqDsp.h`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (490 lines). At current linux-next
tip `3f3bc53d` the file is 387 lines (+7/−110): the gate helpers
(`gammaeqMasterEnabled` and friends), every `maybeReload*`, the
global pre/post-amp helpers and the `lastCheckNs` fields are deleted,
and the header comment now says thimsy-eq is its only user and owns
the gate, gains and reloads. The stage bodies, loaders and
`updateCoef` functions are unchanged, so the findings about them
stand at tip; findings about the deleted helpers are marked
base-only. Deduped against PR #160: the `gen_golden.py` review
already filed that `lbp.fc`/`mp.hpf`/`mp.lpf` are read but never used
by `process`, that `cryst.limit`/`wide.fc` are menu-only keys, that
the model's `atof` dialect is narrower than C's (including a `nan`
threshold leaving the C protector inert), the one-rate/one-input
vector coverage, and the fresh-state-only vectors. Those are cited,
not re-raised; below is the header itself.

Evidence: the file read in full at base, diffed against tip; its
in-tree consumer `linux/src/thimsy-eq/src/EqChain.cpp` (the only
includer at base; the Android AAudio sink the header comment names
is patch-created and not in this tree) and `EqGate.cpp` read for the
call contract. Probe-verified from a base extract compiled with
stub property/timer headers (plain g++; ASan would not start under
this VM's ptrace): channel-count, coefficient-latch, reload,
threshold, mix and transient shapes below are observed outputs, not
just construction. No device, Android or AudioFlinger run.

## Architecture verdict

The shape is right for what it is: one header holding the five
GammaEQ stages as small stateful structs with property loaders, so
Android's sink and Linux's thimsy-eq compile the identical chain
(EqChain includes it unchanged and runs PEQ → CrystalizerLite →
LowBandProtector → MidProtector → StereoWidenerHB, matching the
header's stated order), the PEQ deliberately keeps its delay lines
across the once-a-second reload (the comment records the audible
tick resetting caused), finite corner frequencies are clamped in
`updateCoef`, and the golden vectors pin the centre sample-for-sample
through a second working. Weaknesses are at the joins the vectors
don't reach: nothing validates what the property store hands the
stages, state poisoned once stays poisoned, the `channels` argument
promises more than the stride-2 bodies deliver, loading and
coefficient computation are separate steps the header never ties
together, and the two "protectors" attenuate only the high-pass
residue of the band they are named for.

## Medium-high

### 1. No parameter is validated, and poisoned state never recovers

Every loader is `atof`/`atoi` straight into the stage
(`propFloat`/`propInt`, `:113-121`, and the four identical `rf`
lambdas). The only clamps anywhere are the finite-frequency clamps
in `updateCoef`, and NaN defeats even those: `min(max(NaN, lo), hi)`
is NaN under `std::min`/`std::max`, so a `cryst.hz` of `nan` gives
`a = b = NaN` coefficients (probe-verified) and every later sample
is NaN. Thresholds are unchecked in both directions: `lbp.thr=nan`
leaves the protector inert at full level (probe: settled HF output
−1.0 where `thr=0.1` gives −0.103; the model-side divergence is
already filed in the gen_golden review, the subject accepting the
value is this file), and `lbp.thr=-0.5` inverts the band
(probe: −1 in, +0.497 out). Pregains, mixes, amounts and dB gains
are likewise unbounded (`db2lin` of a large finite dB is `inf`;
`mix` outside [0,1] extrapolates; a negative widener `limit`
sign-flips the side signal it scales).

Worse, the state has no recovery path. An unstable PEQ coefficient
set (probe: `a1=-2`, one impulse, then silence) drives the delay
lines to NaN within 200 frames, and correcting the coefficients
afterwards changes nothing — output stays NaN, because the state is
reset only on an off→on transition of the whole PEQ (`:150`) and
the reload path deliberately keeps it. The same latch exists in
every stage: one NaN input sample leaves the widener's `sLP` NaN
and all subsequent output NaN (probe-verified); LBP/MP envelope and
low-pass state and the crystalizer's `zL/zR` behave the same, and
none of those four stages resets on an enable transition at all.
On the shipped path the store is menu-written with bounded sliders,
but the store is also hand-editable and restored from backups, the
header is the last place a bad value can be refused, and the
failure mode is not "wrong tuning" but "silence/NaN until the
process restarts" — for a speaker-protection chain, the threshold
shapes above additionally fail open at full level.

### 2. `channels` is accepted and then ignored past the `< 2` check

Every stage's `process(x, frames, ch)` returns early for `ch < 2`
and then hard-codes a stereo stride: `x[2*i]`, `x[2*i+1]`. For
`ch > 2` the result is corruption, not a refusal. Probe: PEQ with
`b0=2`, two 4-channel frames `1 2 3 4 / 5 6 7 8` comes out
`2 4 6 8 5 6 7 8` — the first frame's channels are filtered as two
stereo frames, the second frame is untouched except by the
`frames*channels` pregain/soft-limit passes, which do use the real
count, so the two halves of the same function disagree about the
buffer layout. The widener probe shows the same split. Both current
callers pass 2 (EqChain hard-codes it; the Android sink is stereo),
so this is latent, but the signature is the contract a future
multichannel caller will trust, and `ch < 2` returning silently
(rather than the mono case being handled or asserted) makes the
contract read as "any channel count is safe". The buffer pointer
and frame count are likewise trusted: a null `x` with `frames > 0`
dereferences, and PEQ's `frames * (size_t)channels` is unchecked.

### 3. Loading and coefficients are separate steps, and the reload path doesn't join them (base; Linux fixed at tip by deletion)

No loader calls `updateCoef`, and no `maybeReload*` does either.
Two consequences at base. First, `process` before any `updateCoef`
is silently a different effect, not an error: LBP/MP have
`aAtk = aRel = 0`, so the low-pass state jumps to the input, the
high-pass residue is zero and both protectors are exact pass-through
(probe-verified for LBP); the crystalizer and widener have
`a = b = 0`, so their "high-pass" is the full-band signal and the
enhancer/widener act on bass they are meant to leave alone.
Second, a hot reload that changes a coefficient-bearing key —
`lbp.atk`/`rel`, `cryst.hz`, `wide.hpf` — loads the new parameter
and keeps the old coefficients indefinitely (probe: `atk` 4→100 ms
reload leaves `aAtk` at the 4 ms value). On Android the seq-bump
reload is the documented tuning path, so the slider that changes
attack or corner does nothing until something else recomputes
coefficients; nothing in the header says the caller must. EqChain
does call `updateCoef` after every load, and at tip the
`maybeReload*` functions are gone, so the Linux path is correct —
but that correctness lives in the consumer, not in this file's
contract, and the base Android path has no such join visible in
this tree.

### 4. The protectors attenuate the high-pass residue; the named band passes unattenuated, and the first transient always passes

LBP's output is `lp + h*g` (`:205-206`): the gain computed from the
envelope is applied only to `h = x − lp`, and the low-pass part —
which is where the low band the stage is named for actually is —
is added back at full level. Probe: a DC/full-scale constant input
settles to output 1.0 with the envelope at ~0, however low `thr`
is set; the stage limits high-frequency content (settled HF is
pulled to ~`thr`, probe above) and leaves sustained bass energy,
the speaker-excursion risk, untouched. MP has the same shape
(`M = bandM*g + lpL`, `:290`): the mid low-pass part is
unattenuated and, with `lpf` dead (already filed), the "band" being
limited is everything above the attack-derived corner (~53 Hz at
the default 3 ms, probe-computed; LBP's is ~40 Hz at 4 ms, not the
`fc=120` the property names). The envelope also starts at zero and
attacks with the same coefficient, so the first peak is never
limited: probe, a full-scale first sample with `thr=0.1` comes out
at 1.0 with the envelope at 0.005 — protection arrives only after
the transient that needed it, with no lookahead anywhere in the
chain. LBP additionally gains L and R independently, so limiting
moves the stereo image; MP's linked gain shows the alternative was
available. If this is a verbatim AudioFlinger copy, the finding is
that the copy faithfully reproduces a protector that does not
protect the band in its name, and the header's "keep the two copies
identical" rule then propagates it to Linux as a feature.

### 5. Base reload/gate helpers: property reads on every buffer, seq latency, and racy global caches (base-only; deleted at tip)

At base, `lbpMaybeReload`/`mpMaybeReload`/`crystMaybeReload`/
`wideMaybeReload` evaluate `property_get_int32(seq)` on every call
(the `||` right-hand side runs whenever the once-a-second check is
not due), so four property reads happen per audio buffer on the
fast path the gate comment calls "fast-path safe"; only
`maybeReloadPEQ` gates its reads behind the timer — and pays for
it with up to a second of latency on a seq bump, the very mechanism
that exists for prompt hot-reload, while storing only `peq.seq`
even though it compares against `max(peq.seq, peq2.seq)`.
`getGlobalPreampLin`/`getGlobalPostampLin` cache in function-local
statics with no atomic or lock, so two streams/threads calling
concurrently race on `sLin`/`sLast`; the gate helpers likewise
leave the actual combination (master/force/speaker-only/routed)
to each caller, and `isSpeakerRoutedNow` defaults to `true` when
the route property is absent, failing open toward speaker tuning
on whatever output is actually routed if Threads.cpp is not
maintaining it (master-enable defaulting off is the only backstop).
All of this is deleted at tip in favour of EqGate/EqWatch, which
is the right direction; it is filed because at the queue base it
is the shipped Android-side contract, and because the deletion
leaves the stage-level equivalents (finding 3) as the only reload
story in the header.

## Medium

- **The header is not self-contained.** It uses `std::atomic`,
  `std::min`/`std::max` and `size_t` without including `<atomic>`,
  `<algorithm>` or `<cstddef>`, and `M_PI` without a feature macro;
  a standalone syntax check against stub property headers fails at
  the first atomic. EqChain works around it by pre-including
  headers and suppressing warnings, with a comment saying bionic's
  headers bring them in on Android — so the "identical copy" claim
  depends on each includer's preamble, and `<vector>`, `<cstring>`
  and `<log/log.h>` are included and unused. A future includer
  (a test, a second plugin) discovers this as a compile error in
  someone else's file.
- **Atomics invite a threading contract the rest of the struct
  doesn't honour.** The four non-PEQ stages make parameters atomic,
  suggesting load-from-another-thread, but `seq`, `lastCheckNs`,
  the envelope/filter state and the coefficients `a`/`b`/`aAtk`/
  `aRel` are plain fields written by `updateCoef`/loaders and read
  by `process` with no synchronisation; PEQ has no atomics at all.
  Nothing states load/process must be same-thread (EqChain happens
  to do that), so the atomic fields advertise a safety the struct
  as a whole does not provide.
- **Mix at zero is not transparent, and the widener's limit is
  mostly absent.** Crystalizer output is `(1−mx)*L + mx*(L+n)` =
  `L + mx*n` where `L` is already pregained, so `mix=0` still
  applies pre+post gain (probe: −8 dB pregain, mix 0, output
  0.398× input) — an enabled-but-neutral stage changes level, which
  breaks A/B comparisons and any "amount zero means off" reasoning
  in the menu. The widener at `mix=0` likewise applies its pregain.
  Widener `limit` only acts when `< 1`, so the default `limit=1`
  limits nothing (probe: amount 4, mix 1, output ±3.08), the
  scaling when it does act is a hard gain step on the side signal
  only, and `M ± Sw` can still exceed full scale; `amount.load()`
  is also re-read inside the per-frame loop, an atomic load per
  sample where every other stage hoists its parameters.
- **PEQ limiter semantics.** `softLimit` runs only when
  `keepHeadroom` is false, so with the default `keepheadroom=1` a
  configured `limit` does nothing at all; when it does run it is
  `t + (v−t)/4`, unbounded above (probe: 10 → 2.875 at `t=0.5`),
  so it neither limits to the threshold nor prevents downstream
  clipping, and a negative or NaN threshold disables it silently
  via the `limiter <= 0` / comparison-false paths. Stage 2 has no
  reset on its own off→on transition: probe, stale `s2.z1L=10`
  with s2 toggled on while s1 runs puts 10.0 into silent output.
  The other four stages have no enable-transition reset either
  (finding 1), so stale envelope/LP state from a previous track,
  rate or route shapes the first buffers after re-enable, and every
  parameter change is an instantaneous step with no ramp — the
  tick the PEQ comment describes avoiding for coefficients remains
  available through pregain/mix/amount steps.
- **Rate is only half a contract.** `updateCoef` clamps the rate
  floor at 8000 (a slower stream gets coefficients for a faster
  one) and has no ceiling, while the PEQ's raw biquad coefficients
  are rate-blind entirely: they are tuned at 48 kHz per the header
  comment, and EqChain passes the stream's rate, so at any other
  rate the PEQ corners move with the rate while the other stages'
  corners stay put — the chain's voicing changes shape, not just
  pitch, and nothing warns. (Vector coverage of other rates is
  already filed in the gen_golden review.)
- **Struct defaults and loader defaults disagree.** A
  default-constructed crystalizer is amount 3 / mix 0.9 /
  pregain −6 dB; after `crystLoad` with no properties set it is
  4 / 0.95 / −8 dB (probe-verified; MP `hpf` 120 vs 200 likewise).
  Any path that processes before the first load, or compares
  against the struct defaults, gets a different tuning than the
  property defaults the menu displays. The gen_golden review
  cleared the loader defaults against the model; the disagreement
  inside this file is the finding.
- **Parsing edges beyond the filed dialect gap.** `atoi` overflow
  is undefined behaviour for a large seq value; `atof` accepts
  trailing garbage (`"0.5abc"` is 0.5) and leading whitespace, so a
  corrupted value is silently a plausible one rather than the
  default; an explicitly empty value reads as unset only because
  `property_get` returns 0 for it, which the Linux compat layer
  must reproduce exactly or the two builds diverge on empty keys.

## Medium-low

- Denormal state is never flushed: envelope and one-pole states
  decay through the denormal range on silence, which is slow on
  some ARM cores without FTZ and keeps `env` non-zero indefinitely;
  DC offset likewise passes the whole chain (PEQ DC gain, LBP/MP
  low-pass part, crystalizer dry path, widener mid), so a DC-biased
  source stays biased and eats headroom the protectors then measure
  as signal.
- `using std::min; using std::max;` inside the namespace plus
  unqualified `min`/`max` calls is one macro-defining includer away
  from the classic Windows/Android `min`/`max` macro breakage; the
  loaders' four copy-pasted `rf` lambdas and five near-identical
  `maybeReload*` bodies (base) are where a fix to one stage's
  parsing/reload will be applied to four of five.
- `SpeakerPEQ::process` compares `pregain != 1.0f` exactly, so a
  pregain of `0.9999999` from a slider does a full extra pass for
  no audible change — trivial, but it is the only stage with a
  fast path, and the crystalizer/widener pay `db2lin`/`powf` per
  buffer regardless of whether anything changed.

## Checked and cleared

Stage order and the EqChain join (load-then-`updateCoef`, stereo,
chunked) match the header's claims; the PEQ keeping delay lines
across reloads is deliberate and documented with a measurement;
finite corner frequencies are clamped to sane ranges in all four
`updateCoef`s; the crystalizer nonlinearity `e/(1+|e|)` is bounded
for finite input; master enable defaults off; `ch < 2` at least
refuses rather than corrupting mono; the golden vectors pin the
finite, in-range, 48 kHz centre through an independent working
(gen_golden review), including loader defaults and bool parsing.
The dead `fc`/`hpf`/`lpf` reads, menu-only keys and model-dialect
gaps are already filed there and not re-raised.

## Gaps

Static review plus probes from a base extract with stub
property/timer headers; no device, Android, AudioFlinger or
AAudio-sink run, so whether the Android caller calls `updateCoef`
per buffer (which would narrow finding 3 on that side), what
channel counts and rates actually reach the stages, and whether
shipped property stores contain out-of-range values are assessed
from the header, EqChain and the menu-bounded writers, not
observed. The AudioFlinger original was not available to diff
against, so "verbatim copy" is taken from the header comment.
Tip assessed by diff; the deleted helpers' replacements
(EqGate/EqWatch) were read only where they touch this file's
contract.
