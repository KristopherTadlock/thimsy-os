# Adversarial review: `linux/src/thimsy-eq/tests/gen_golden.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (520 lines). At current linux-next tip
`3f3bc53d` the file differs by one docstring line (the chain is now
described as AudioFlinger's rather than DrasticRunner's sink); the model,
cases and output are unchanged, so every finding stands at tip.

Deduped against PR #160: no earlier single-file review covers thimsy-eq
or `nano/GammaEqDsp.h` (490 lines, still in the queue). The
self-oracle/fixture themes of the monitor-policy and stubgen reviews are
cited only where this file has its own instance.

Evidence: the file read in full at base and tip; its consumers
(`tests/test_golden.py`, `tests/eq_test.cpp`'s golden loader and
tolerance, `src/EqChain.cpp`, `src/EqGate.cpp`, `src/EqProps.cpp`,
`compat/cutils/properties.h`, `nano/GammaEqDsp.h` at base, the menu rows
in `nano/NanoMenuPS3Menu.cpp` and `settings.d/eq.inc`). Probe-verified
from a base extract: `--check` passes; the model was run against
mutated property sets (gate values, unused keys, extreme values); a
small C probe confirmed glibc `atof` on the forms below. The full
`test_golden.py` could not run in the extract (it reads
`nano/platform/linux/settings.d/eq.inc`, outside the extract); 7 of its
8 tests passed there, the eighth erroring on that missing file, not on
an assertion. No device/Android/AudioFlinger run.

## Verdict

The centre is right and unusually honest: a second working of the chain
in Python, every float step rounded to single precision in the same
grouping the C++ uses without fused multiply-adds, an integer-only
input (loud half, quiet half, so attack and release both show), nine
cases covering every stage together, each stage alone, the gains and
value parsing, and a `--check` that makes a stale golden file a test
failure rather than a silent drift. `test_golden.py` additionally ties
the model's key names and loader defaults to `GammaEqDsp.h`'s text.
The weaknesses are at the edges of what the vectors can see: the
property-value dialect is narrower than C's, several keys in the cases
are read by neither side, the single rate/input never reaches the
clamps, and the writer's CLI treats a mistyped flag as an instruction
to overwrite.

## Medium-high

### 1. `atof` is one dialect; C's other forms read as 0, and large finite values crash the model

`atof` (`:65-69`) matches only decimal forms — its docstring says so —
but the file's claim is that it models "libc and libcutils, as
GammaEqDsp.h's property calls see a value" (`:58`), and the
`value-parsing` case is presented as covering that parsing. Probe
(glibc vs model): `0x1p4` is 16 in C, 0 here; `0x10` is 16, here 0;
`inf`, `-infinity`, `nan`, `nan(1)` are the non-finite values in C,
here all 0. The divergence is not cosmetic for the stages: a threshold
of `nan` in C makes every `e > t` comparison false (gain 1, protector
inert), while the model reads `thr=0` and zeroes the band
(`t/(e+EPS)`); an attack of `nan` propagates NaN coefficients in C,
while the model clamps 0 up to the 1 ms floor and produces clean
samples. So for exactly the malformed values a hand-edited or restored
property store can contain, the golden vectors would bless the opposite
behaviour — and no case contains such a value, so nothing notices.

The same edge crashes rather than diverges for large finite values:
`Props.float` (`:117-120`) is `f32(atof(x))`, and `f32` (`:39-41`) is a
bare `struct.pack("<f", x)`, which raises `OverflowError` for any
magnitude above float range (probe: `1e300`, `3.5e38`). C's
`(float)atof("1e300")` is `inf` and the chain proceeds. Likewise
`db2lin(10000)` raises `OverflowError` from `math.pow` where C's
`powf` returns `inf`, and a PEQ coefficient of `1e999` reaches
`lrintf` as NaN and raises `ValueError` where C++ clamps/compares its
way to some sample. A future case added to cover extreme gains — the
natural next case — cannot be generated at all.

### 2. Keys in the cases that neither side reads: the gate, the seq triggers, and the menu-only rows

`chain()` (`:365-388`) is documented as "aaApplyGammaEq's body after
its gate" and never reads `persist.sys.gammaeq.enable`; `EqChain`
doesn't either (the gate is `EqGate.cpp`, fed separately). Yet every
case carries `enable` (`EN`, `:430`, and `"on"` in `value-parsing`),
the golden file prints it, and `eq_test` loads it into the snapshot —
where nothing consumes it. Probe: `enable` absent/`0`/`off`/garbage
all produce byte-identical model output (2,047 of 2,048 samples
changed with the crystalizer on). So the one bool whose parsing the
`value-parsing` case appears to pin (`"on"`) is pinned nowhere; a
regression in `gammaeqMasterEnabled`/`eqOn`'s enable handling would
not move any golden sample. The same holds for the `.seq` reload
triggers (excluded by design in `test_golden.py`, but then reload
behaviour has no vector at all — see §4) and, in the other direction,
for the menu rows the stage never reads: `persist.sys.spk.cryst.limit`
and `persist.sys.spk.wide.fc` are written by the Settings pages and
followed by `EqWatch`, but appear in neither the model nor any case,
so the vectors cannot show that turning those sliders does nothing.
(`EqProps.cpp` comments acknowledge both; the golden file is where a
reader would look for proof.)

Relatedly, two cases vary keys the process ignores, which reads as
coverage it isn't: `bass-limiter` sets `lbp.fc=160` and `mid-protector`
sets `mp.hpf=220`/`mp.lpf=5800`, but `LowBandProtector.process` and
`MidProtector.process` never use them (the model comments say so;
probe: changing them leaves output byte-identical). Deleting the
`fc`/`hpf`/`lpf` reads from `GammaEqDsp.h` — or, worse, wiring them
into `updateCoef`'s dead `b`/`xH` computations — is invisible to the
vectors until someone also edits this file, and `test_golden.py`'s key
check only fails in the direction dsp-key-not-in-model, not
model-key-no-longer-in-dsp.

## Medium

### 3. One rate, one input, no clamps: the coefficient edges are unpresented

`RATE` is fixed at 48000 (`:33`) and `render()` has no other rate,
while the plugin is "any rate" (`pcm_thimsyeq.cpp`: the rate is the
stream's, defaulting to 48000 only when unknown) and `EqChain::load`
takes the rate as a parameter. `chain()` even accepts `sr` — nothing
calls it with anything else. So the `max(sr, 8000)` floor, the
`0.45*sr` corner cap in `_onepole` (`:237-241`, reached by the menu's
crystalizer frequency slider up to 20000 Hz at any rate below
~44.4 kHz), and every coefficient's rate dependence are exercised at
exactly one point. The input likewise never clips (probe: min/max
−20670/21531, no sample at full scale) and no case's output clips
either (largest magnitude 27867), so the final clamp in `chain()`
(`:385-387`) and its C++ twin are covered only by `eq_test`'s separate
four-sample `ClampsAtFullScale`, not by the vectors; there is no
silence, DC, single-channel or full-scale segment. Branch shapes the
nine cases never present include: PEQ stage 2 on with stage 1 off
(`s2enabled` without `enabled` is inert in both workings — unshown),
`keepheadroom=1` with a nonzero limiter (soft limit suppressed),
limiter ≤ 0 with headroom off, widener `limit >= 1` (the `if lim < 1`
false branch; both widener cases set 0.5/0.3), attack/release below
their floors except via `rel="abc"`→0, corner frequencies outside
`[lo, 0.45*sr]`, and negative pregain. Each is a place where the two
workings could drift in opposite directions with the vectors green.

### 4. Fresh state only: reload, coefficient change and enable transitions have no vectors

Every `chain()` call builds new stages with zeroed state. The shipped
behaviour is stateful across reloads: Android reloads each stage about
once a second keeping delay lines (the PEQ comment in `GammaEqDsp.h`
records the audible tick that resetting caused), the PEQ resets only
on an off→on transition, and Linux reloads on any followed key change
(`EqWatch`). `eq_test` covers reloading the *same* keys mid-stream,
but no vector covers a coefficient change, a stage toggling, or a rate
change mid-stream — precisely the transitions where the model's
stateless shape cannot follow, and where a C++ change (e.g. resetting
state in `load`) would pass every golden sample while changing the
sound on device. The model has no way to express such a case today:
`chain()` takes one property set for the whole input.

### 5. The writer overwrites on a mistyped flag, and writes non-atomically

`main()` (`:504-516`) checks only whether `"--check"` is somewhere in
`argv`; every other argument is ignored. Probe: `main(["--bogus",
"--check"])` checks, and `main(["--check=1"])` — a plausible typo of
the documented flag — silently *rewrites* the golden file and exits 0,
the exact opposite of the caller's intent, destroying the evidence a
`--check` failure would have shown. The write itself is a bare
truncating `open(OUT, "w")` with no temporary file, rename or fsync,
so an interrupted regeneration leaves a partial golden file that the
next `--check` reports only as "differs". `--check` also collapses
missing and unreadable into the same "differs" message (`OSError` →
`old = ""`), which is fine for a gate but unhelpful when the path
itself is wrong.

## Medium-low

- `Props.int32`/`strtoimax0` (`:72-124`) are dead in the model — no
  stage reads an int property (the seq keys are the only int32 reads
  in `GammaEqDsp.h`, and they are excluded) — so ~50 lines model a
  parser the vectors never use; `test_golden.py` tests it in
  isolation, which keeps the code honest but not the chain. Its
  overflow shape also differs from C (`99999999999999999999999`
  returns the full Python int; only the caller's range check saves
  the result).
- `Props.__init__` truncates values to 91 *characters* (`:95`); the
  C++ side truncates to 91 *bytes* (`PROPERTY_VALUE_MAX - 1` in
  `EqProps.cpp`). Identical for the ASCII cases here; a non-ASCII
  value would diverge, and `render()`'s `encoding="ascii"` would
  raise rather than write it.
- `chain()`'s input contract is unstated: an odd-length `pcm` keeps
  its last sample, transformed by the gains but skipped by every
  stage (`frames = len(pcm)//2`, `:378`), where the C++ chain's
  contract is interleaved stereo frames. No case presents it.
- `lrintf` (`:360-361`) is Python's round-half-to-even on a float
  that has already been clamped; for NaN it raises (see §1) where C
  `lrintf(NaN)` is undefined-but-in-practice some integer. The clamp
  comparisons also pass NaN through (`v > 32767` and `v < -32768`
  both false), so the model and C++ disagree on whether NaN samples
  are even representable.
- Case identity is by name string only, with no uniqueness check in
  `render()`; `eq_test` requires ≥9 cases but not distinct names, so
  a duplicated case name (two `case` blocks, second silently
  shadowing in any name-keyed tooling) would pass both suites.
- The 1-LSB / ≤1%-of-samples tolerance in `eq_test` (not this file,
  but the vectors' consumer) masks small drifts: probe, changing
  `lbp.thr` 0.3→0.31 inside `all-stages` changes zero output samples
  (later stages absorb it), so that case does not pin the threshold
  it appears to set; the bass-only case is the one doing the work.

## Cleared

- Float grouping matches the C++ stage by stage (biquad state update,
  envelope, one-pole, M/S transforms), including the deliberate
  reuse of the attack coefficient as the low-pass coefficient in
  LBP/MP and the unused `zLpR`.
- Loader defaults in the model match `GammaEqDsp.h`'s (including
  where they differ from the struct initialisers, e.g. crystalizer
  amount 4.0/mix 0.95/pregain −8 dB), and `crystalizer-defaults`
  presents them.
- Bool parsing matches libcutils exactly (case-sensitive, default on
  anything else), empty value reads as unset, 91-byte truncation for
  ASCII, `atof` trailing-text/leading-space handling for decimal
  forms, octal/hex `strtoimax` for in-range values.
- Input generation is integer-only and deterministic; `--check`
  passes at base; the golden file is current.
- Stage order (PEQ → crystalizer → LBP → MP → widener, pre/post gains
  outside) matches `EqChain::process`.

## Gaps

Static review plus probes from a base extract; the C++ chain was not
built or run here (relay red, tiny jobs only), so sample-level
agreement is taken from `eq_test`'s stated tolerance, not observed.
`test_golden.py`'s eighth test needs files outside the extract and
was not run. Whether non-decimal property values occur in shipped
stores is by construction from the menu rows (sliders write bounded
decimals; the store itself is `AsIs`), not from a captured store.
Android/AudioFlinger behaviour (including FMA contraction there) was
not observed; tip assessed by diff.
