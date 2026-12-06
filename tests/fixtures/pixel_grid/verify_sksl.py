"""Runs ThimsySurfaceScaler's SkSL (Passes A, B and C) on Skia's CPU backend (skia-python) and
compares the results with ThimsyPixelGrid's C++ reference, as dump_reference.cpp wrote it
(tests/unit/test_thimsy_pixel_grid.py). Needs skia-python and numpy.

    verify_sksl.py SCALER_CPP CASE_DIR...
"""
import json
import re
import sys

import numpy as np
import skia

SAMPLE_LINES = 96
DEAD_ZONE2 = 2.5 / 255
DEAD_ZONE1 = 1.5 / 255


def raw_string(src, marker):
    i = src.index(marker)
    start = src.index('R"(', i) + 3
    return src[start:src.index(')"', start)]


def effect(sksl, name):
    fx = skia.RuntimeEffect.MakeForShader(skia.String(sksl))
    if fx is None:
        raise SystemExit(f"{name}: SkSL did not compile")
    return fx


def rows(sksl):
    # skia-python can't set a float3x3 uniform: pass the matrix as its first two rows instead.
    sksl = sksl.replace("uniform float3x3 displayToTexel;",
                        "uniform float3 matRow0; uniform float3 matRow1;")
    return sksl.replace("(displayToTexel * float3(p, 1)).xy",
                        "float2(dot(matRow0, float3(p, 1)), dot(matRow1, float3(p, 1)))")


def mat(m):
    sx, kx, tx, ky, sy, ty = m
    return {"matRow0": [sx, kx, tx], "matRow1": [ky, sy, ty]}


def run(fx, w, h, uniforms, children, color_type=skia.kRGBA_F32_ColorType):
    b = skia.RuntimeShaderBuilder(fx)
    for k, v in uniforms.items():
        b.setUniform(k, v)
    for k, v in children.items():
        b.setChild(k, v)
    info = skia.ImageInfo.Make(w, h, color_type, skia.kPremul_AlphaType)
    surface = skia.Surface.MakeRaster(info)
    paint = skia.Paint(Shader=b.makeShader(), BlendMode=skia.BlendMode.kSrc)
    surface.getCanvas().drawPaint(paint)
    return surface.makeImageSnapshot().toarray(colorType=skia.kRGBA_F32_ColorType)


def main():
    src = open(sys.argv[1]).read()
    tmpl = raw_string(src, "std::snprintf(buf, sizeof(buf),")
    profile_sksl = tmpl % (SAMPLE_LINES, SAMPLE_LINES, DEAD_ZONE2, DEAD_ZONE1, SAMPLE_LINES,
                           SAMPLE_LINES)
    fx_profile = effect(profile_sksl, "profile")
    fx_recon = effect(raw_string(src, "kReconSkSL"), "reconstruct")
    effect(raw_string(src, "kResampleSkSL"), "resample")
    effect(raw_string(src, "kSharpSkSL"), "sharp")
    fx_resample = effect(rows(raw_string(src, "kResampleSkSL")), "resample")
    fx_sharp = effect(rows(raw_string(src, "kSharpSkSL")), "sharp")
    print("all four SkSL effects compile")
    failed = False
    for case in sys.argv[2:]:
        plan = json.load(open(f"{case}/plan.json"))
        frame = np.fromfile(f"{case}/frame.bin", dtype=np.uint8).reshape(720, 720, 4)
        img = skia.Image.fromarray(frame, colorType=skia.kRGBA_8888_ColorType)
        nearest = img.makeShader(skia.TileMode.kClamp, skia.TileMode.kClamp,
                                 skia.SamplingOptions(skia.FilterMode.kNearest))
        linear = img.makeShader(skia.TileMode.kClamp, skia.TileMode.kClamp,
                                skia.SamplingOptions(skia.FilterMode.kLinear))

        # Pass A, through F16 as on the device.
        out = run(fx_profile, 720, 4, {"region": [0, 0, 720, 720]}, {"image": nearest},
                  skia.kRGBA_F16_ColorType)
        want = np.fromfile(f"{case}/profiles.bin", dtype=np.float32).reshape(2, 6, 720)
        assert np.all(out[:, :, 3] == 1.0), "Pass A alpha must stay 1"
        for axis in range(2):
            # E, F, spread; the red, green and blue maxima.
            got = np.concatenate([out[2 * axis, :, 0:3].T, out[2 * axis + 1, :, 0:3].T])
            err = np.abs(got - want[axis])
            # F16 keeps about 3 significant digits.
            tol = 2e-3 * np.maximum(np.abs(want[axis]), 1.0 / 255)
            bad = err > tol + 1e-4
            print(f"{case} Pass A axis {axis}: max error {err.max():.2e}, "
                  f"{bad.sum()} outside tolerance")
            failed |= bool(bad.any())

        # Pass B, in F32 so the comparison sees the arithmetic, not 8-bit rounding.
        w, h = plan["reconW"], plan["reconH"]
        recon = run(fx_recon, w, h, {"axisX": plan["axisX"], "axisY": plan["axisY"],
                                     "range": plan["range"]}, {"image": nearest})
        want_recon = np.fromfile(f"{case}/recon.bin", dtype=np.float32).reshape(h, w, 4)
        err = np.abs(recon - want_recon)
        print(f"{case} Pass B {w}x{h}: max error {err.max():.2e}")
        failed |= bool(err.max() > 1e-4)

        # Pass C against the same arithmetic in numpy.
        recon_img = skia.Image.fromarray(np.ascontiguousarray(recon),
                                         colorType=skia.kRGBA_F32_ColorType)
        recon_shader = recon_img.makeShader(skia.TileMode.kClamp, skia.TileMode.kClamp,
                                            skia.SamplingOptions(skia.FilterMode.kLinear))
        out = run(fx_resample, 720, 720, {
            **mat(plan["displayToTexel"]), "span": plan["span"],
            "grid": plan["grid"], "sharpK": plan["sharpK"], "reconOffset": plan["reconOffset"],
            "reconClamp": plan["reconClamp"], "srcClamp": plan["srcClamp"]},
            {"src": linear, "recon": recon_shader})
        want_c = resample_reference(plan, frame.astype(np.float64) / 255, recon.astype(np.float64))
        err = np.abs(out[:, :, :3] - want_c[:, :, :3])
        print(f"{case} Pass C: max error {err.max():.2e}, mean {err.mean():.2e}")
        failed |= bool(err.max() > 2e-3)

        # The mirror copy kernel still compiles and runs.
        run(fx_sharp, 8, 8, {**mat([1, 0, 0, 0, 1, 0]), "scale": [1, 1],
                             "texClamp": [0.5, 0.5, 719.5, 719.5]}, {"image": linear})
    print("FAILED" if failed else "OK")
    return 1 if failed else 0


def bilinear(img, u, v):
    h, w = img.shape[:2]
    cx, cy = u - 0.5, v - 0.5
    x0, y0 = np.floor(cx).astype(int), np.floor(cy).astype(int)
    fx, fy = (cx - x0)[..., None], (cy - y0)[..., None]
    at = lambda x, y: img[np.clip(y, 0, h - 1), np.clip(x, 0, w - 1)]
    return ((1 - fy) * ((1 - fx) * at(x0, y0) + fx * at(x0 + 1, y0)) +
            fy * ((1 - fx) * at(x0, y0 + 1) + fx * at(x0 + 1, y0 + 1)))


def resample_reference(plan, frame, recon):
    sx, kx, tx, ky, sy, ty = plan["displayToTexel"]
    py, px = np.mgrid[0:720, 0:720] + 0.5
    t_x = sx * px + kx * py + tx
    t_y = ky * px + sy * py + ty
    s0x, s0y, s1x, s1y = plan["span"]
    outside = (t_x < s0x) | (t_y < s0y) | (t_x > s1x) | (t_y > s1y)
    cl = plan["srcClamp"]
    direct = bilinear(frame, np.clip(t_x, cl[0], cl[2]), np.clip(t_y, cl[1], cl[3]))
    px_, py_, ox, oy = plan["grid"]
    kxs, kys = plan["sharpK"]

    def sharp(u, k):
        c = u - 0.5
        i = np.floor(c)
        return i + 0.5 + np.clip((c - i - 0.5) * k + 0.5, 0, 1)

    ux = sharp((t_x - ox) / px_, kxs) + plan["reconOffset"][0]
    uy = sharp((t_y - oy) / py_, kys) + plan["reconOffset"][1]
    rc = plan["reconClamp"]
    inside = bilinear(recon, np.clip(ux, rc[0], rc[2]), np.clip(uy, rc[1], rc[3]))
    return np.where(outside[..., None], direct, inside)


if __name__ == "__main__":
    sys.exit(main())
