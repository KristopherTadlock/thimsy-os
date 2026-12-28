#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The GammaEQ golden vectors (FEATURE-GAPS S-15; DECISIONS.md CU-EQ-7).

A second, independent working of nano/GammaEqDsp.h, written again here in Python with every float step
rounded to IEEE single precision, as the C++ does it without fused multiply-adds. The C++ chain
(src/EqChain.cpp, which compiles GammaEqDsp.h itself) must give the same samples (tests/eq_test.cpp,
within one step of rounding for the C library's functions). So a slip in either working, or a change to
GammaEqDsp.h that this file does not follow, fails the test.

    python3 -B gen_golden.py           writes golden/gammaeq-48k.txt
    python3 -B gen_golden.py --check   exits 1 when the file differs from what it would write

The input is made of integers only (triangle waves and a linear congruential noise), loud for the
first half and quiet for the second, so the limiters' attack and release both show. Standard
library only.
"""

from __future__ import annotations

import math
import os
import re
import struct
import sys
from typing import Dict, List, Optional, Sequence, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "golden", "gammaeq-48k.txt")

RATE = 48000
FRAMES = 1024

_F = struct.Struct("<f")


def f32(x: float) -> float:
    """x rounded to the nearest IEEE single (as a C float store)."""
    return _F.unpack(_F.pack(x))[0]


PI_F = f32(math.pi)            # static_cast<float>(kPi)
C001 = f32(0.001)              # 0.001f
C045 = f32(0.45)               # 0.45f
C20TH = f32(1.0 / 20.0)        # 1.f / 20.f, folded by the compiler
INV32768 = 1.0 / 32768.0       # exact in float


def expf(x: float) -> float:
    return f32(math.exp(x))


def powf(b: float, e: float) -> float:
    return f32(math.pow(b, e))


# ---- libc and libcutils, as GammaEqDsp.h's property calls see a value ---------------------------

_FLOAT_RE = re.compile(r"[ \t\n\v\f\r]*([+-]?(?:\d+\.?\d*(?:[eE][+-]?\d+)?|\.\d+(?:[eE][+-]?\d+)?))")


def atof(s: str) -> float:
    """C's atof for the decimal forms (leading space skipped, trailing text ignored, 0 when none)."""
    m = _FLOAT_RE.match(s)
    return float(m.group(1)) if m else 0.0


class Props:
    """The snapshot as GammaEqDsp.h reads it (compat/cutils/properties.h's rules)."""

    def __init__(self, values: Dict[str, str]):
        self.v = {k: x[:91] for k, x in values.items() if x}

    def get(self, key: str) -> Optional[str]:
        return self.v.get(key)

    def bool(self, key: str, d: bool) -> bool:
        x = self.get(key)
        if x is None:
            return d
        if len(x) == 1:
            if x in "0n":
                return False
            if x in "1y":
                return True
            return d
        if x in ("no", "false", "off"):
            return False
        if x in ("yes", "true", "on"):
            return True
        return d

    def float(self, key: str, d: float) -> float:
        """propFloat: (float)atof(v), else the default (a float)."""
        x = self.get(key)
        return f32(atof(x)) if x is not None else f32(d)


def db2lin(db: float) -> float:
    return powf(10.0, f32(db * C20TH))


# ---- The settings -------------------------------------------------------------------------------

class Params:
    """loadParams(): every setting of the sound, in the range the menu's slider has."""

    def __init__(self, p: Props) -> None:
        def ranged(v: float, lo: float, hi: float) -> float:
            return min(max(v, f32(lo)), f32(hi))

        self.preamp_db = ranged(p.float("persist.sys.gammaeq.preamp_db", 0.0), -24.0, 6.0)
        self.postgain_db = ranged(p.float("persist.sys.gammaeq.postgain_db", 0.0), -12.0, 12.0)
        self.band = [
            ranged(p.float("persist.sys.spk.eq.bass", 0.0), -12.0, 12.0),
            ranged(p.float("persist.sys.spk.eq.low_mid", 0.0), -12.0, 12.0),
            ranged(p.float("persist.sys.spk.eq.mid", 0.0), -12.0, 12.0),
            ranged(p.float("persist.sys.spk.eq.high_mid", 0.0), -12.0, 12.0),
            ranged(p.float("persist.sys.spk.eq.treble", 0.0), -12.0, 12.0),
        ]
        self.cryst = p.bool("persist.sys.spk.cryst", False)
        self.cryst_amount = ranged(p.float("persist.sys.spk.cryst.amount", 4.0), 0.0, 4.0)
        self.cryst_mix = ranged(p.float("persist.sys.spk.cryst.mix", 0.95), 0.0, 1.0)
        self.cryst_hz = ranged(p.float("persist.sys.spk.cryst.hz", 9000.0), 2000.0, 20000.0)
        self.cryst_pre_db = ranged(p.float("persist.sys.spk.cryst.pregain_db", -8.0), -24.0, 6.0)
        self.cryst_post_db = ranged(p.float("persist.sys.spk.cryst.postgain_db", 0.0), -12.0, 12.0)
        self.bass = p.bool("persist.sys.spk.lbp", False)
        self.bass_thr = ranged(p.float("persist.sys.spk.lbp.thr", 0.50), 0.05, 1.0)
        self.bass_atk = ranged(p.float("persist.sys.spk.lbp.atk", 4.0), 1.0, 50.0)
        self.bass_rel = ranged(p.float("persist.sys.spk.lbp.rel", 100.0), 10.0, 500.0)
        self.bass_hz = ranged(p.float("persist.sys.spk.lbp.fc", 200.0), 40.0, 400.0)
        self.mid = p.bool("persist.sys.spk.mp", False)
        self.mid_thr = ranged(p.float("persist.sys.spk.mp.thr", 0.60), 0.05, 1.0)
        self.mid_atk = ranged(p.float("persist.sys.spk.mp.atk", 3.0), 1.0, 50.0)
        self.mid_rel = ranged(p.float("persist.sys.spk.mp.rel", 80.0), 10.0, 500.0)
        self.mid_low = ranged(p.float("persist.sys.spk.mp.hpf", 200.0), 100.0, 1000.0)
        self.mid_high = ranged(p.float("persist.sys.spk.mp.lpf", 6000.0), 2000.0, 16000.0)
        self.wide = p.bool("persist.sys.spk.wide", False)
        self.wide_amount = ranged(p.float("persist.sys.spk.wide.amount", 1.0), 0.0, 2.0)
        self.wide_mix = ranged(p.float("persist.sys.spk.wide.mix", 0.35), 0.0, 1.0)
        self.wide_pre = ranged(p.float("persist.sys.spk.wide.pre", 1.0), 0.1, 2.0)
        self.wide_limit = ranged(p.float("persist.sys.spk.wide.limit", 1.0), 0.0, 1.0)
        self.wide_hz = ranged(p.float("persist.sys.spk.wide.hpf", 2500.0), 500.0, 16000.0)


# ---- The coefficients ---------------------------------------------------------------------------

BAND_HZ = (180.0, 500.0, 1200.0, 3000.0, 7000.0)
TOP_SHARE = 0.45
PINK = (63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800,
        1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500)
Shape = Tuple[float, float, float, float, float]


def band_shape(i: int, db: float, rate: float) -> Shape:
    """b0, b1, b2, a1, a2 of band i: the Audio EQ Cookbook's low shelf, peak or high shelf."""
    A = math.pow(10.0, db / 40.0)
    w = 2.0 * math.pi * BAND_HZ[i] / rate
    c = math.cos(w)
    if 0 < i < 4:
        al = math.sin(w) / (2.0 * 0.9)
        b = (1.0 + al * A, -2.0 * c, 1.0 - al * A)
        a = (1.0 + al / A, -2.0 * c, 1.0 - al / A)
    else:
        al = math.sin(w) / (2.0 * 0.7071)
        r = 2.0 * math.sqrt(A) * al
        if i == 0:
            b = (A * ((A + 1.0) - (A - 1.0) * c + r), 2.0 * A * ((A - 1.0) - (A + 1.0) * c),
                 A * ((A + 1.0) - (A - 1.0) * c - r))
            a = ((A + 1.0) + (A - 1.0) * c + r, -2.0 * ((A - 1.0) + (A + 1.0) * c), (A + 1.0) + (A - 1.0) * c - r)
        else:
            b = (A * ((A + 1.0) + (A - 1.0) * c + r), -2.0 * A * ((A - 1.0) + (A + 1.0) * c),
                 A * ((A + 1.0) + (A - 1.0) * c - r))
            a = ((A + 1.0) - (A - 1.0) * c + r, 2.0 * ((A - 1.0) - (A + 1.0) * c), (A + 1.0) - (A - 1.0) * c - r)
    return b[0] / a[0], b[1] / a[0], b[2] / a[0], a[1] / a[0], a[2] / a[0]


def shapes_of(band: Sequence[float], rate: float) -> List[Optional[Shape]]:
    """Each band's filter; None for one at 0 dB or out of the rate's reach."""
    return [band_shape(i, db, rate) if db != 0.0 and BAND_HZ[i] < TOP_SHARE * rate else None
            for i, db in enumerate(band)]


def headroom_db(shapes: Sequence[Optional[Shape]], rate: float) -> float:
    """How many dB louder the bands make pink noise; 0 when they make it quieter."""
    on = [q for q in shapes if q is not None]
    points = [f for f in PINK if f < TOP_SHARE * rate]
    if not on:
        return 0.0
    total = 0.0
    for f in points:
        power = 1.0
        for b0, b1, b2, a1, a2 in on:
            z = complex(math.cos(2.0 * math.pi * f / rate), -math.sin(2.0 * math.pi * f / rate))
            power *= abs((b0 + b1 * z + b2 * z * z) / (1.0 + a1 * z + a2 * z * z)) ** 2
        total += power
    return max(0.0, 10.0 * math.log10(total / len(points)))


def _onepole(hz: float, rate: float) -> Tuple[float, float]:
    a = expf(f32(f32(f32(-2.0 * PI_F) * min(hz, f32(rate * C045))) / rate))
    return a, f32(1.0 - a)


def _split(g: float, k: float) -> Tuple[float, float, float, float]:
    a1 = 1.0 / (1.0 + g * (g + k))
    return f32(k), f32(a1), f32(g * a1), f32(g * (g * a1))


def _decay(ms: float, rate: float) -> float:
    return expf(f32(-1.0 / f32(f32(ms * C001) * rate)))


# ---- One copy of the chain ----------------------------------------------------------------------

class Copy:
    """The chain at one set of settings. A filter that `old`, the copy that plays now, has too goes on from
    its memory, and so does a limiter whatever its corners are now; the others start from silence."""

    def __init__(self, p: Params, rate: float, old: Optional["Copy"] = None) -> None:
        self.p = p
        shapes = shapes_of(p.band, rate)
        head = headroom_db(shapes, rate)
        self.in_gain = db2lin(p.preamp_db)
        if head > 0.0:
            self.in_gain = f32(self.in_gain * f32(math.pow(10.0, -head / 20.0)))
        self.out_gain = db2lin(p.postgain_db)
        self.bands = [None if q is None else tuple(f32(v) for v in q) for q in shapes]
        self.on = (self.in_gain != 1.0 or self.out_gain != 1.0 or any(self.bands)
                   or p.cryst or p.bass or p.mid or p.wide)
        self.cryst_pole = _onepole(p.cryst_hz, rate)
        self.bass_split = _split(math.tan(math.pi * p.bass_hz / rate), math.sqrt(2.0))
        lo = math.tan(math.pi * p.mid_low / rate)
        hi = math.tan(math.pi * min(p.mid_high, TOP_SHARE * rate) / rate)
        g = math.sqrt(lo * hi)
        self.mid_split = _split(g, (hi - lo) / g)
        self.bass_level = _decay(p.bass_atk, rate), _decay(p.bass_rel, rate)
        self.mid_level = _decay(p.mid_atk, rate), _decay(p.mid_rel, rate)
        self.wide_pole = _onepole(p.wide_hz, rate)
        self.last_rel = _decay(200.0, rate)

        self.z_band = [[0.0] * 4 for _ in BAND_HZ]
        self.z_cryst, self.z_bass, self.z_mid = [0.0] * 2, [0.0] * 6, [0.0] * 6
        self.z_wide, self.z_last = [0.0], [0.0]
        if old is None or not old.on:
            return
        q = old.p
        for i in range(5):
            if self.bands[i] is not None and q.band[i] == p.band[i]:
                self.z_band[i] = list(old.z_band[i])
        if p.cryst and q.cryst and q.cryst_hz == p.cryst_hz:
            self.z_cryst = list(old.z_cryst)
        if p.bass and q.bass:
            self.z_bass = list(old.z_bass)
        if p.mid and q.mid:
            self.z_mid = list(old.z_mid)
        if p.wide and q.wide and q.wide_hz == p.wide_hz:
            self.z_wide = list(old.z_wide)
        if self.on:
            self.z_last = list(old.z_last)

    def run(self, x: List[float]) -> List[float]:
        """The stages in the header's order, over x (left, right, left, ...)."""
        if not self.on:
            return x
        if self.in_gain != 1.0:
            x = [f32(v * self.in_gain) for v in x]
        left, right = x[0::2], x[1::2]
        for i, q in enumerate(self.bands):
            if q is not None:
                self._biquad(q, self.z_band[i], left, right)
        if self.p.cryst:
            self._crystalizer(left, right)
        if self.p.bass:
            self._bass_limiter(left, right)
        if self.p.mid:
            self._mid_protector(left, right)
        if self.p.wide:
            self._widener(left, right)
        if self.out_gain != 1.0:
            left, right = [f32(v * self.out_gain) for v in left], [f32(v * self.out_gain) for v in right]
        self._last_limiter(left, right)
        return [v for pair in zip(left, right) for v in pair]

    @staticmethod
    def _biquad(q: Sequence[float], z: List[float], left: List[float], right: List[float]) -> None:
        b0, b1, b2, a1, a2 = q
        for at, x in ((0, left), (2, right)):
            z1, z2 = z[at], z[at + 1]
            for i, v in enumerate(x):
                y = f32(f32(b0 * v) + z1)
                z1 = f32(f32(f32(b1 * v) - f32(a1 * y)) + z2)
                z2 = f32(f32(b2 * v) - f32(a2 * y))
                x[i] = y
            z[at], z[at + 1] = z1, z2

    def _crystalizer(self, left: List[float], right: List[float]) -> None:
        a, b = self.cryst_pole
        amount, mix = self.p.cryst_amount, self.p.cryst_mix
        pre, post, dry = db2lin(self.p.cryst_pre_db), db2lin(self.p.cryst_post_db), f32(1.0 - mix)
        for at, x in ((0, left), (1, right)):
            lp = self.z_cryst[at]
            for i, v in enumerate(x):
                v = f32(v * pre)
                lp = f32(f32(b * v) + f32(a * lp))
                e = f32(f32(v - lp) * amount)
                bent = f32(e / f32(1.0 + abs(e)))
                x[i] = f32(f32(f32(dry * v) + f32(mix * f32(v + bent))) * post)
            self.z_cryst[at] = lp

    @staticmethod
    def _svf(split: Sequence[float], x: float, s1: float, s2: float) -> Tuple[float, float, float, float]:
        """The band part v1, the low part v2, and the two memories."""
        _, a1, a2, a3 = split
        v3 = f32(x - s2)
        v1 = f32(f32(a1 * s1) + f32(a2 * v3))
        v2 = f32(f32(s2 + f32(a2 * s1)) + f32(a3 * v3))
        return v1, v2, f32(f32(2.0 * v1) - s1), f32(f32(2.0 * v2) - s2)

    @staticmethod
    def _follow(level: Sequence[float], now: float, peak: float, e: float) -> Tuple[float, float]:
        atk, rel = level
        peak = max(now, f32(rel * peak))
        return peak, f32(f32(atk * e) + f32(f32(1.0 - atk) * peak))

    def _bass_limiter(self, left: List[float], right: List[float]) -> None:
        k, thr = self.bass_split[0], self.p.bass_thr
        s1l, s2l, s1r, s2r, peak, e = self.z_bass
        for i, (xl, xr) in enumerate(zip(left, right)):
            v1l, v2l, s1l, s2l = self._svf(self.bass_split, xl, s1l, s2l)
            v1r, v2r, s1r, s2r = self._svf(self.bass_split, xr, s1r, s2r)
            peak, e = self._follow(self.bass_level, max(abs(v2l), abs(v2r)), peak, e)
            if e > thr:
                g = f32(thr / e)
                band, low = f32(k * f32(f32(math.sqrt(g)) - 1.0)), f32(g - 1.0)
                left[i] = f32(xl + f32(f32(band * v1l) + f32(low * v2l)))
                right[i] = f32(xr + f32(f32(band * v1r) + f32(low * v2r)))
        self.z_bass = [s1l, s2l, s1r, s2r, peak, e]

    def _mid_protector(self, left: List[float], right: List[float]) -> None:
        k, thr = self.mid_split[0], self.p.mid_thr
        s1l, s2l, s1r, s2r, peak, e = self.z_mid
        for i, (xl, xr) in enumerate(zip(left, right)):
            v1l, _, s1l, s2l = self._svf(self.mid_split, xl, s1l, s2l)
            v1r, _, s1r, s2r = self._svf(self.mid_split, xr, s1r, s2r)
            band_l, band_r = f32(k * v1l), f32(k * v1r)
            peak, e = self._follow(self.mid_level, max(abs(band_l), abs(band_r)), peak, e)
            if e > thr:
                down = f32(f32(thr / e) - 1.0)
                left[i], right[i] = f32(xl + f32(down * band_l)), f32(xr + f32(down * band_r))
        self.z_mid = [s1l, s2l, s1r, s2r, peak, e]

    def _widener(self, left: List[float], right: List[float]) -> None:
        _, b = self.wide_pole
        p = self.p
        wet, dry, limit = p.wide_mix, f32(1.0 - p.wide_mix), p.wide_limit
        lp = self.z_wide[0]
        for i, (xl, xr) in enumerate(zip(left, right)):
            L, R = f32(xl * p.wide_pre), f32(xr * p.wide_pre)
            M, S = f32(0.5 * f32(L + R)), f32(0.5 * f32(L - R))
            lp = f32(lp + f32(f32(S - lp) * b))
            side = f32(f32(S - lp) * p.wide_amount)
            if limit < 1.0:
                side = min(max(side, -limit), limit)
            left[i] = f32(f32(dry * L) + f32(wet * f32(M + side)))
            right[i] = f32(f32(dry * R) + f32(wet * f32(M - side)))
        self.z_wide[0] = lp

    def _last_limiter(self, left: List[float], right: List[float]) -> None:
        e = self.z_last[0]
        for i, (xl, xr) in enumerate(zip(left, right)):
            e = max(abs(xl), abs(xr), f32(e * self.last_rel))
            if e > 1.0:
                g = f32(1.0 / e)
                left[i], right[i] = f32(xl * g), f32(xr * g)
        self.z_last[0] = e


def lrintf(v: float) -> int:
    return int(round(v))   # round half to even, as lrintf in the default rounding mode


def chain(props: Dict[str, str], pcm: List[int], sr: int = RATE, at: int = 0,
          then: Optional[Dict[str, str]] = None) -> List[int]:
    """The chain with its gate open, over the whole input at once. With `then`, those are the settings from
    frame `at` on (None there: the gate closes), faded in over 20 ms."""
    rate = max(sr, 8000)
    x = [f32(s * INV32768) for s in pcm]
    copy = Copy(Params(Props(props)), rate)
    if at == 0:
        y = copy.run(x)
    else:
        fade = rate // 50
        a, b = 2 * at, 2 * (at + fade)
        y = copy.run(x[:a])
        fresh = Copy(Params(Props(then or {})), rate, copy)
        old, new = copy.run(x[a:b]), fresh.run(x[a:b])
        step = f32(1.0 / fade)
        y = y + [f32(o + f32(f32(n - o) * f32((i // 2 + 1) * step))) for i, (o, n) in enumerate(zip(old, new))]
        y = y + fresh.run(x[b:])
    out = []
    for v in y:
        v = f32(v * 32768.0)
        v = 32767.0 if v > 32767.0 else (-32768.0 if v < -32768.0 else v)
        out.append(lrintf(v))
    return out


# ---- The input and the cases --------------------------------------------------------------------

def tri(i: int, period: int, amp: int) -> int:
    ph = i % period
    half = period // 2
    if ph < half:
        return (4 * amp * ph) // period - amp
    return 3 * amp - (4 * amp * ph) // period


def make_input() -> List[int]:
    state = 20261208
    out = []
    for i in range(FRAMES):
        state = (state * 1103515245 + 12345) & 0x7FFFFFFF
        n1 = (state >> 16) % 4001 - 2000
        state = (state * 1103515245 + 12345) & 0x7FFFFFFF
        n2 = (state >> 16) % 4001 - 2000
        left = tri(i, 160, 14000) + tri(i, 11, 6000) + n1
        right = tri(i, 96, 12000) - tri(i, 7, 5000) + n2
        if i >= FRAMES // 2:   # quiet half: the limiters release
            left //= 4
            right //= 4
        out.append(max(-32768, min(32767, left)))
        out.append(max(-32768, min(32767, right)))
    return out


EN = {"persist.sys.gammaeq.enable": "1"}


def bands(*db: int) -> Dict[str, str]:
    """Bass, Low Mids, Mids, High Mids, Treble."""
    names = ("bass", "low_mid", "mid", "high_mid", "treble")
    return {"persist.sys.spk.eq." + n: str(v) for n, v in zip(names, db)}


CASES: List[Tuple[str, Dict[str, str]]] = [
    ("all-stages", dict(EN, **bands(5, -3, 2, -4, 6), **{
        "persist.sys.gammaeq.preamp_db": "-3",
        "persist.sys.gammaeq.postgain_db": "2",
        "persist.sys.spk.cryst": "1",
        "persist.sys.spk.lbp": "1", "persist.sys.spk.lbp.thr": "0.15",
        "persist.sys.spk.mp": "1", "persist.sys.spk.mp.thr": "0.2",
        "persist.sys.spk.wide": "1", "persist.sys.spk.wide.limit": "0.5",
    })),
    ("bands-up", dict(EN, **bands(12, 6, 3, 9, 12))),
    ("bands-down", dict(EN, **bands(-12, -6, -3, -9, -12))),
    ("gains-into-the-last-limiter", dict(EN, **{
        "persist.sys.gammaeq.preamp_db": "6", "persist.sys.gammaeq.postgain_db": "12",
    })),
    ("crystalizer-menu", dict(EN, **{
        "persist.sys.spk.cryst": "1", "persist.sys.spk.cryst.amount": "0.5", "persist.sys.spk.cryst.mix": "1.0",
        "persist.sys.spk.cryst.hz": "11500", "persist.sys.spk.cryst.pregain_db": "0",
        "persist.sys.spk.cryst.postgain_db": "0",
    })),
    ("crystalizer-defaults", dict(EN, **{"persist.sys.spk.cryst": "1"})),
    ("bass-limiter", dict(EN, **{
        "persist.sys.spk.lbp": "1", "persist.sys.spk.lbp.thr": "0.05", "persist.sys.spk.lbp.atk": "4",
        "persist.sys.spk.lbp.rel": "110", "persist.sys.spk.lbp.fc": "160",
    })),
    ("mid-protector", dict(EN, **{
        "persist.sys.spk.mp": "1", "persist.sys.spk.mp.thr": "0.05", "persist.sys.spk.mp.hpf": "220",
        "persist.sys.spk.mp.lpf": "5800", "persist.sys.spk.mp.atk": "2", "persist.sys.spk.mp.rel": "120",
    })),
    ("stereo-widener", dict(EN, **{
        "persist.sys.spk.wide": "1", "persist.sys.spk.wide.amount": "1.5", "persist.sys.spk.wide.mix": "0.6",
        "persist.sys.spk.wide.pre": "0.9", "persist.sys.spk.wide.limit": "0.3", "persist.sys.spk.wide.hpf": "500",
    })),
    ("gains-only", dict(EN, **{
        "persist.sys.gammaeq.preamp_db": "-6", "persist.sys.gammaeq.postgain_db": "4.5",
    })),
    # libcutils' and libc's parsing: "on" and "yes" are true, atof stops at the first other character and
    # skips leading space, a value with no number is 0; then the range (0 is below Bass Release's 10).
    ("value-parsing", {
        "persist.sys.gammaeq.enable": "on",
        "persist.sys.spk.lbp": "yes", "persist.sys.spk.lbp.thr": "0.1x", "persist.sys.spk.lbp.atk": " 6",
        "persist.sys.spk.lbp.rel": "abc",
        "persist.sys.spk.wide": "true", "persist.sys.spk.wide.mix": ".5", "persist.sys.spk.wide.hpf": "2.5e3",
    }),
]

# Sliders moved while the sound plays: (name, the settings, the frame, the settings from there on).
CHANGES: List[Tuple[str, Dict[str, str], int, Dict[str, str]]] = [
    ("bands-moved-while-playing", dict(EN, **bands(-6, 0, 4, 0, 0), **{"persist.sys.spk.wide": "1"}), 30,
     dict(EN, **bands(6, 0, 4, 0, -5), **{"persist.sys.spk.wide": "1"})),
    ("limiter-corners-moved-while-playing", dict(EN, **{
        "persist.sys.spk.lbp": "1", "persist.sys.spk.lbp.thr": "0.05", "persist.sys.spk.lbp.fc": "200",
        "persist.sys.spk.mp": "1", "persist.sys.spk.mp.thr": "0.05", "persist.sys.spk.mp.hpf": "200",
    }), 30, dict(EN, **{
        "persist.sys.spk.lbp": "1", "persist.sys.spk.lbp.thr": "0.05", "persist.sys.spk.lbp.fc": "300",
        "persist.sys.spk.mp": "1", "persist.sys.spk.mp.thr": "0.05", "persist.sys.spk.mp.hpf": "400",
    })),
]


def hexline(samples: List[int]) -> str:
    return " ".join("%04x" % (s & 0xFFFF) for s in samples)


def render() -> str:
    pcm = make_input()
    lines = [
        "# GammaEQ golden vectors: tests/gen_golden.py writes this file; do not edit it.",
        "# Interleaved stereo S16 as 4-digit hex (two's complement), 16 samples a line.",
        "# A case lists its store keys (\"prop KEY VALUE\": VALUE is the rest of the line), for a change while",
        "# the sound plays its frame and the keys from there on (\"at FRAME\", \"then KEY VALUE\"), and the",
        "# chain's output for the input (src/EqChain.h; DECISIONS.md CU-EQ-7).",
        "rate %d" % RATE,
        "frames %d" % FRAMES,
        "input",
    ]
    for i in range(0, len(pcm), 16):
        lines.append(hexline(pcm[i:i + 16]))
    lines.append("end")
    changes = [(name, props, 0, {}) for name, props in CASES] + CHANGES
    for name, props, at, then in changes:
        lines.append("case " + name)
        for k in sorted(props):
            lines.append("prop %s %s" % (k, props[k]))
        if at > 0:
            lines.append("at %d" % at)
            for k in sorted(then):
                lines.append("then %s %s" % (k, then[k]))
        out = chain(props, pcm, RATE, at, then)
        lines.append("output")
        for i in range(0, len(out), 16):
            lines.append(hexline(out[i:i + 16]))
        lines.append("end")
    return "\n".join(lines) + "\n"


def main(argv: List[str]) -> int:
    text = render()
    if "--check" in argv:
        try:
            with open(OUT, encoding="ascii", newline="") as f:
                old = f.read()
        except OSError:
            old = ""
        if old != text:
            sys.stderr.write("gen_golden.py: %s differs from what it would write\n" % OUT)
            return 1
        return 0
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="ascii", newline="\n") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
