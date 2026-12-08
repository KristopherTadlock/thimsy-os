#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The GammaEQ golden vectors (FEATURE-GAPS S-15; DECISIONS.md CU-EQ-7).

A second, independent working of Android's GammaEQ chain: nano/GammaEqDsp.h's stages in the order
DrasticRunner's AAudio sink runs them (aaApplyGammaEq), written again here in Python with every
float step rounded to IEEE single precision, as the C++ does it without fused multiply-adds. The
C++ chain (src/EqChain.cpp, which compiles GammaEqDsp.h itself) must give the same samples
(tests/eq_test.cpp, within one step of rounding for the library's expf and powf). So a slip in
either working, or a change to GammaEqDsp.h that this file does not follow, fails the test.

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
from typing import Dict, List, Optional, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "golden", "gammaeq-48k.txt")

RATE = 48000
FRAMES = 1024

_F = struct.Struct("<f")


def f32(x: float) -> float:
    """x rounded to the nearest IEEE single (as a C float store)."""
    return _F.unpack(_F.pack(x))[0]


PI_F = f32(math.pi)            # (float)M_PI
EPS = f32(1e-6)                # 1e-6f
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


def strtoimax0(s: str) -> Optional[int]:
    """strtoimax(s, &end, 0); None when no digits were read."""
    i = 0
    while i < len(s) and s[i] in " \t\n\v\f\r":
        i += 1
    neg = False
    if i < len(s) and s[i] in "+-":
        neg = s[i] == "-"
        i += 1
    base = 10
    if s[i:i + 2].lower() == "0x" and i + 2 < len(s) and s[i + 2] in "0123456789abcdefABCDEF":
        base, i = 16, i + 2
    elif s[i:i + 1] == "0":
        base = 8
    digits = "0123456789abcdef"[:base]
    j = i
    while j < len(s) and s[j].lower() in digits:
        j += 1
    if j == i:
        return None
    v = int(s[i:j], base)
    return -v if neg else v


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
        """propFloat and the loaders' rf lambda: (float)atof(v), else the default (a float)."""
        x = self.get(key)
        return f32(atof(x)) if x is not None else f32(d)

    def int32(self, key: str, d: int) -> int:
        x = self.get(key)
        if x is None:
            return d
        r = strtoimax0(x)
        if r is None or r < -(1 << 31) or r > (1 << 31) - 1:
            return d
        return r


def db2lin(db: float) -> float:
    return powf(10.0, f32(db * C20TH))


# ---- The stages ---------------------------------------------------------------------------------

class BQ:
    def __init__(self) -> None:
        self.b0, self.b1, self.b2, self.a1, self.a2 = 1.0, 0.0, 0.0, 0.0, 0.0
        self.z1L = self.z2L = self.z1R = self.z2R = 0.0

    def process(self, x: List[float], frames: int) -> None:
        b0, b1, b2, a1, a2 = self.b0, self.b1, self.b2, self.a1, self.a2
        for i in range(frames):
            xl, xr = x[2 * i], x[2 * i + 1]
            yl = f32(f32(b0 * xl) + self.z1L)
            yr = f32(f32(b0 * xr) + self.z1R)
            self.z1L = f32(f32(f32(b1 * xl) - f32(a1 * yl)) + self.z2L)
            self.z1R = f32(f32(f32(b1 * xr) - f32(a1 * yr)) + self.z2R)
            self.z2L = f32(f32(b2 * xl) - f32(a2 * yl))
            self.z2R = f32(f32(b2 * xr) - f32(a2 * yr))
            x[2 * i], x[2 * i + 1] = yl, yr


class SpeakerPEQ:
    def __init__(self, p: Props) -> None:
        self.enabled = p.bool("persist.sys.spk.peq", False)
        self.s2enabled = p.bool("persist.sys.spk.peq2", False)
        self.pregain = p.float("persist.sys.spk.peq.pregain", 1.0)
        self.keep_headroom = p.bool("persist.sys.spk.peq.keepheadroom", True)
        self.limiter = p.float("persist.sys.spk.peq.limit", 0.0)
        self.s1, self.s2 = BQ(), BQ()
        self.s1.b0 = p.float("persist.sys.spk.peq.b0", 1.0)
        self.s1.b1 = p.float("persist.sys.spk.peq.b1", 0.0)
        self.s1.b2 = p.float("persist.sys.spk.peq.b2", 0.0)
        self.s1.a1 = p.float("persist.sys.spk.peq.a1", 0.0)
        self.s1.a2 = p.float("persist.sys.spk.peq.a2", 0.0)
        self.s2.b0 = p.float("persist.sys.spk.peq2.b0", 1.0)
        self.s2.b1 = p.float("persist.sys.spk.peq2.b1", 0.0)
        self.s2.b2 = p.float("persist.sys.spk.peq2.b2", 0.0)
        self.s2.a1 = p.float("persist.sys.spk.peq2.a1", 0.0)
        self.s2.a2 = p.float("persist.sys.spk.peq2.a2", 0.0)

    def process(self, x: List[float], frames: int) -> None:
        if not self.enabled:
            return
        n = frames * 2
        if self.pregain != 1.0:
            for i in range(n):
                x[i] = f32(x[i] * self.pregain)
        self.s1.process(x, frames)
        if self.s2enabled:
            self.s2.process(x, frames)
        if not self.keep_headroom and self.limiter > 0.0:
            t = self.limiter
            for i in range(n):
                v = x[i]
                if v > t:
                    v = f32(t + f32(f32(v - t) * 0.25))
                if v < -t:
                    v = f32(-t + f32(f32(v + t) * 0.25))
                x[i] = v


def _envelope_coefs(atk_ms: float, rel_ms: float, sr: float) -> Tuple[float, float]:
    atk = max(atk_ms, 1.0)
    rel = max(rel_ms, 10.0)
    a_atk = expf(f32(-1.0 / f32(f32(atk * C001) * sr)))
    a_rel = expf(f32(-1.0 / f32(f32(rel * C001) * sr)))
    return a_atk, a_rel


class LowBandProtector:
    def __init__(self, p: Props, sr: int) -> None:
        self.enabled = p.bool("persist.sys.spk.lbp", False)
        self.fc = p.float("persist.sys.spk.lbp.fc", 120.0)   # kept; updateCoef's use of it changes nothing
        self.thr = p.float("persist.sys.spk.lbp.thr", 0.85)
        atk = p.float("persist.sys.spk.lbp.atk", 4.0)
        rel = p.float("persist.sys.spk.lbp.rel", 60.0)
        self.zL = self.zR = self.envL = self.envR = 0.0
        self.a_atk, self.a_rel = _envelope_coefs(atk, rel, f32(max(sr, 8000)))

    def process(self, x: List[float], frames: int) -> None:
        if not self.enabled:
            return
        t, atk, rel = self.thr, self.a_atk, self.a_rel
        one_atk, one_rel = f32(1.0 - atk), f32(1.0 - rel)
        lpL, lpR, eL, eR = self.zL, self.zR, self.envL, self.envR
        for i in range(frames):
            L, R = x[2 * i], x[2 * i + 1]
            lpL = f32(lpL + f32(f32(L - lpL) * one_atk))
            lpR = f32(lpR + f32(f32(R - lpR) * one_atk))
            hL = f32(L - lpL)
            hR = f32(R - lpR)
            aL, aR = abs(hL), abs(hR)
            eL = f32(f32(atk * eL) + f32(one_atk * aL)) if aL > eL else f32(f32(rel * eL) + f32(one_rel * aL))
            eR = f32(f32(atk * eR) + f32(one_atk * aR)) if aR > eR else f32(f32(rel * eR) + f32(one_rel * aR))
            gL = f32(t / f32(eL + EPS)) if eL > t else 1.0
            gR = f32(t / f32(eR + EPS)) if eR > t else 1.0
            x[2 * i] = f32(f32(hL * gL) + lpL)
            x[2 * i + 1] = f32(f32(hR * gR) + lpR)
        self.zL, self.zR, self.envL, self.envR = lpL, lpR, eL, eR


class MidProtector:
    def __init__(self, p: Props, sr: int) -> None:
        self.enabled = p.bool("persist.sys.spk.mp", False)
        # Read and kept by mpLoad, used by no step of the process (as in GammaEqDsp.h).
        self.hpf = p.float("persist.sys.spk.mp.hpf", 200.0)
        self.lpf = p.float("persist.sys.spk.mp.lpf", 6000.0)
        self.thr = p.float("persist.sys.spk.mp.thr", 0.90)
        atk = p.float("persist.sys.spk.mp.atk", 3.0)
        rel = p.float("persist.sys.spk.mp.rel", 80.0)
        self.zLpL = 0.0
        self.env = 0.0
        self.a_atk, self.a_rel = _envelope_coefs(atk, rel, f32(max(sr, 8000)))

    def process(self, x: List[float], frames: int) -> None:
        if not self.enabled:
            return
        t, atk, rel = self.thr, self.a_atk, self.a_rel
        one_atk, one_rel = f32(1.0 - atk), f32(1.0 - rel)
        lpL, e = self.zLpL, self.env
        for i in range(frames):
            L, R = x[2 * i], x[2 * i + 1]
            M = f32(0.5 * f32(L + R))
            S = f32(0.5 * f32(L - R))
            lpL = f32(lpL + f32(f32(M - lpL) * one_atk))
            band = f32(M - lpL)
            a = abs(band)
            e = f32(f32(atk * e) + f32(one_atk * a)) if a > e else f32(f32(rel * e) + f32(one_rel * a))
            g = f32(t / f32(e + EPS)) if e > t else 1.0
            M = f32(f32(band * g) + lpL)
            x[2 * i] = f32(M + S)
            x[2 * i + 1] = f32(M - S)
        self.zLpL, self.env = lpL, e


def _onepole(corner: float, lo: float, sr: int) -> Tuple[float, float]:
    srf = f32(max(sr, 8000))
    f = min(max(corner, lo), f32(srf * C045))
    x = expf(f32(f32(f32(-2.0 * PI_F) * f) / srf))
    return f32(1.0 - x), x   # b, a


class CrystalizerLite:
    def __init__(self, p: Props, sr: int) -> None:
        self.enabled = p.bool("persist.sys.spk.cryst", False)
        self.amount = p.float("persist.sys.spk.cryst.amount", 4.0)
        self.mix = p.float("persist.sys.spk.cryst.mix", 0.95)
        self.pregain_db = p.float("persist.sys.spk.cryst.pregain_db", -8.0)
        self.postgain_db = p.float("persist.sys.spk.cryst.postgain_db", 0.0)
        corner = p.float("persist.sys.spk.cryst.hz", 9000.0)
        self.zL = self.zR = 0.0
        self.b, self.a = _onepole(corner, 2000.0, sr)

    def process(self, x: List[float], frames: int) -> None:
        if not self.enabled:
            return
        amt, mx = self.amount, self.mix
        pre, post = db2lin(self.pregain_db), db2lin(self.postgain_db)
        one_mx = f32(1.0 - mx)
        a, b = self.a, self.b
        hpL, hpR = self.zL, self.zR
        for i in range(frames):
            L = f32(x[2 * i] * pre)
            R = f32(x[2 * i + 1] * pre)
            hpL = f32(f32(b * L) + f32(a * hpL))
            hpR = f32(f32(b * R) + f32(a * hpR))
            hL = f32(L - hpL)
            hR = f32(R - hpR)
            eL = f32(hL * amt)
            eR = f32(hR * amt)
            nL = f32(eL / f32(1.0 + abs(eL)))
            nR = f32(eR / f32(1.0 + abs(eR)))
            outL = f32(f32(one_mx * L) + f32(mx * f32(L + nL)))
            outR = f32(f32(one_mx * R) + f32(mx * f32(R + nR)))
            x[2 * i] = f32(outL * post)
            x[2 * i + 1] = f32(outR * post)
        self.zL, self.zR = hpL, hpR


class StereoWidenerHB:
    def __init__(self, p: Props, sr: int) -> None:
        self.enabled = p.bool("persist.sys.spk.wide", False)
        self.amount = p.float("persist.sys.spk.wide.amount", 1.0)
        self.mix = p.float("persist.sys.spk.wide.mix", 0.35)
        self.pregain = p.float("persist.sys.spk.wide.pre", 1.0)
        self.limit = p.float("persist.sys.spk.wide.limit", 1.0)
        fc = p.float("persist.sys.spk.wide.hpf", 2500.0)
        self.sLP = 0.0
        self.b, self.a = _onepole(fc, 20.0, sr)

    def process(self, x: List[float], frames: int) -> None:
        if not self.enabled:
            return
        wet = self.mix
        dry = f32(1.0 - wet)
        pre, lim, b, amount = self.pregain, self.limit, self.b, self.amount
        lpS = self.sLP
        for i in range(frames):
            L = f32(x[2 * i] * pre)
            R = f32(x[2 * i + 1] * pre)
            M = f32(0.5 * f32(L + R))
            S = f32(0.5 * f32(L - R))
            lpS = f32(lpS + f32(f32(S - lpS) * b))
            Sh = f32(S - lpS)
            Sw = f32(Sh * amount)
            if lim < 1.0:
                aL = abs(Sw)
                if aL > lim and aL > EPS:
                    Sw = f32(Sw * f32(lim / aL))
            Lw = f32(M + Sw)
            Rw = f32(M - Sw)
            x[2 * i] = f32(f32(dry * L) + f32(wet * Lw))
            x[2 * i + 1] = f32(f32(dry * R) + f32(wet * Rw))
        self.sLP = lpS


def lrintf(v: float) -> int:
    return int(round(v))   # round half to even, as lrintf in the default rounding mode


def chain(props: Dict[str, str], pcm: List[int], sr: int = RATE) -> List[int]:
    """aaApplyGammaEq's body after its gate, over the whole input at once."""
    p = Props(props)
    peq = SpeakerPEQ(p)
    cryst = CrystalizerLite(p, sr)
    lbp = LowBandProtector(p, sr)
    mp = MidProtector(p, sr)
    wide = StereoWidenerHB(p, sr)
    pre = db2lin(p.float("persist.sys.gammaeq.preamp_db", 0.0))
    post = db2lin(p.float("persist.sys.gammaeq.postgain_db", 0.0))
    if not (peq.enabled or wide.enabled or cryst.enabled or lbp.enabled or mp.enabled) and pre == 1.0 and post == 1.0:
        return list(pcm)
    frames = len(pcm) // 2
    x = [f32(s * INV32768) for s in pcm]
    if pre != 1.0:
        x = [f32(v * pre) for v in x]
    peq.process(x, frames)
    cryst.process(x, frames)
    lbp.process(x, frames)
    mp.process(x, frames)
    wide.process(x, frames)
    if post != 1.0:
        x = [f32(v * post) for v in x]
    out = []
    for v in x:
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

CASES: List[Tuple[str, Dict[str, str]]] = [
    ("all-stages", dict(EN, **{
        "persist.sys.gammaeq.preamp_db": "-3",
        "persist.sys.gammaeq.postgain_db": "2",
        "persist.sys.spk.peq": "1", "persist.sys.spk.peq.pregain": "0.9",
        "persist.sys.spk.peq.b0": "1.1", "persist.sys.spk.peq.b1": "-0.2", "persist.sys.spk.peq.b2": "0.05",
        "persist.sys.spk.peq.a1": "-0.3", "persist.sys.spk.peq.a2": "0.1",
        "persist.sys.spk.peq2": "1",
        "persist.sys.spk.peq2.b0": "0.95", "persist.sys.spk.peq2.b1": "0.1", "persist.sys.spk.peq2.a1": "0.05",
        "persist.sys.spk.cryst": "1",
        "persist.sys.spk.lbp": "1", "persist.sys.spk.lbp.thr": "0.3",
        "persist.sys.spk.mp": "1", "persist.sys.spk.mp.thr": "0.4",
        "persist.sys.spk.wide": "1", "persist.sys.spk.wide.limit": "0.5",
    })),
    ("peq-soft-limit", dict(EN, **{
        "persist.sys.spk.peq": "1", "persist.sys.spk.peq.keepheadroom": "0", "persist.sys.spk.peq.limit": "0.4",
        "persist.sys.spk.peq.pregain": "1.6",
        "persist.sys.spk.peq.b0": "1.2", "persist.sys.spk.peq.b1": "0.3", "persist.sys.spk.peq.b2": "0.1",
        "persist.sys.spk.peq.a1": "-0.5", "persist.sys.spk.peq.a2": "0.2",
    })),
    ("crystalizer-menu", dict(EN, **{
        "persist.sys.spk.cryst": "1", "persist.sys.spk.cryst.amount": "0.5", "persist.sys.spk.cryst.mix": "1.0",
        "persist.sys.spk.cryst.hz": "11500", "persist.sys.spk.cryst.pregain_db": "0",
        "persist.sys.spk.cryst.postgain_db": "0",
    })),
    ("crystalizer-defaults", dict(EN, **{"persist.sys.spk.cryst": "1"})),
    ("bass-limiter", dict(EN, **{
        "persist.sys.spk.lbp": "1", "persist.sys.spk.lbp.thr": "0.2", "persist.sys.spk.lbp.atk": "4",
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
    # libcutils' and libc's parsing: "on" and "yes" are true, atof stops at the first other
    # character and skips leading space, a value with no number is 0.
    ("value-parsing", {
        "persist.sys.gammaeq.enable": "on",
        "persist.sys.spk.lbp": "yes", "persist.sys.spk.lbp.thr": "0.3x", "persist.sys.spk.lbp.atk": " 6",
        "persist.sys.spk.lbp.rel": "abc",
        "persist.sys.spk.wide": "true", "persist.sys.spk.wide.mix": ".5", "persist.sys.spk.wide.hpf": "2.5e3",
    }),
]


def hexline(samples: List[int]) -> str:
    return " ".join("%04x" % (s & 0xFFFF) for s in samples)


def render() -> str:
    pcm = make_input()
    lines = [
        "# GammaEQ golden vectors: tests/gen_golden.py writes this file; do not edit it.",
        "# Interleaved stereo S16 as 4-digit hex (two's complement), 16 samples a line.",
        "# A case lists its store keys (\"prop KEY VALUE\": VALUE is the rest of the line) and the",
        "# chain's output for the input (src/EqChain.h; DECISIONS.md CU-EQ-7).",
        "rate %d" % RATE,
        "frames %d" % FRAMES,
        "input",
    ]
    for i in range(0, len(pcm), 16):
        lines.append(hexline(pcm[i:i + 16]))
    lines.append("end")
    for name, props in CASES:
        lines.append("case " + name)
        for k in sorted(props):
            lines.append("prop %s %s" % (k, props[k]))
        out = chain(props, pcm)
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
