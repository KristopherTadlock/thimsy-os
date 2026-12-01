/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The built-in global shaders' numeric parameters, one row each (GlobalShaderModel.h):
 *
 *   GS_PARAM(id, type, key suffix, label, uniform, min, max, step, default, decimals,
 *            render lo, render hi, bad text, in menu)
 *
 * The key is persist.gammaos.shader.<suffix>. min, max, step, default and decimals are the
 * Parameters slider (they mirror Android's ShaderControl app). render lo and hi, and what bad text
 * gives (GS_BAD_ZERO: atof's 0; GS_BAD_DEFAULT: the default), are how the GammaOS base renderengine
 * reads the key (skia/filters/GammaCrtSimple.cpp, GammaLcd3x.cpp, GammaLcdShader.cpp and
 * GammaBlurFill.cpp at GammaOSNextDistribution-14 0bc531e2d64698316f28cedc8992ffa0e44f1a76):
 * GS_UNBOUNDED where the filter does not clamp that side. in menu is 0 for a key the filter reads
 * that no menu offers (lcd.scan_phase).
 *
 * Rows of one type are contiguous, in the menu's order. Nano's Parameters menu, Linux's runner and
 * the built-in bundles' uniforms all come from these rows; nothing else lists them.
 */
GS_PARAM(CRT_SCAN_PX,          GS_TYPE_CRT_SIMPLE, "crt-simple.scan_px",        "Scanline Size",      "uScanPx",           1.0f,  12.0f,   0.1f,   4.0f,   1, 1.0f,          GS_UNBOUNDED, GS_BAD_ZERO,    1)
GS_PARAM(CRT_SCAN_STRENGTH,    GS_TYPE_CRT_SIMPLE, "crt-simple.scan_strength",  "Scanline Strength",  "uScanStrength",     0.0f,  1.0f,    0.01f,  0.40f,  2, 0.0f,          1.0f,         GS_BAD_ZERO,    1)
GS_PARAM(CRT_CURV,             GS_TYPE_CRT_SIMPLE, "crt-simple.curv",           "Curvature",          "uCurv",             0.0f,  0.1f,    0.001f, 0.03f,  3, -GS_UNBOUNDED, GS_UNBOUNDED, GS_BAD_ZERO,    1)
GS_PARAM(CRT_VIGNETTE,         GS_TYPE_CRT_SIMPLE, "crt-simple.vignette",       "Vignette",           "uVignette",         0.0f,  0.4f,    0.004f, 0.01f,  3, 0.0f,          1.0f,         GS_BAD_ZERO,    1)
GS_PARAM(CRT_EDGE_SOFT_PX,     GS_TYPE_CRT_SIMPLE, "crt-simple.edge_soft_px",   "Edge Softness",      "uEdgeSoftPx",       0.0f,  32.0f,   0.1f,   4.0f,   1, 0.0f,          GS_UNBOUNDED, GS_BAD_ZERO,    1)
GS_PARAM(CRT_BLUR_INTENSITY,   GS_TYPE_CRT_SIMPLE, "crt-simple.blur_intensity", "Blur Intensity",     "uBlurIntensity",    0.0f,  1.0f,    0.01f,  0.0f,   2, 0.0f,          1.0f,         GS_BAD_ZERO,    1)
GS_PARAM(LCD3X_BRIGHTEN_SCAN,  GS_TYPE_LCD3X,      "lcd3x.brighten_scanlines",  "Brighten Scanlines", "uBrightenScan",     1.0f,  10.0f,   0.01f,  4.0f,   2, 1.0f,          GS_UNBOUNDED, GS_BAD_ZERO,    1)
GS_PARAM(LCD3X_BRIGHTEN_LCD,   GS_TYPE_LCD3X,      "lcd3x.brighten_lcd",        "Brighten LCD",       "uBrightenLcd",      1.0f,  10.0f,   0.01f,  4.0f,   2, 1.0f,          GS_UNBOUNDED, GS_BAD_ZERO,    1)
GS_PARAM(LCD3X_GRID_PX_X,      GS_TYPE_LCD3X,      "lcd3x.grid_px_x",           "Grid Width",         "uGridPxX",          1.0f,  32.0f,   0.1f,   4.0f,   1, 1.0f,          GS_UNBOUNDED, GS_BAD_ZERO,    1)
GS_PARAM(LCD3X_GRID_PX_Y,      GS_TYPE_LCD3X,      "lcd3x.grid_px_y",           "Grid Height",        "uGridPxY",          1.0f,  32.0f,   0.1f,   4.0f,   1, 1.0f,          GS_UNBOUNDED, GS_BAD_ZERO,    1)
GS_PARAM(LCD_RESPONSE_TIME,    GS_TYPE_LCD,        "lcd.response_time",         "Response Time",      "uResponseTime",     0.0f,  0.78f,   0.01f,  0.0f,   2, 0.0f,          0.78f,        GS_BAD_ZERO,    1)
GS_PARAM(LCD_SCAN_STRENGTH,    GS_TYPE_LCD,        "lcd.scan_strength",         "Scanline Strength",  "uScanStrength",     0.0f,  1.0f,    0.01f,  0.20f,  2, 0.0f,          1.0f,         GS_BAD_ZERO,    1)
GS_PARAM(LCD_SUBPIXEL_STRENGTH, GS_TYPE_LCD,       "lcd.subpixel_strength",     "Subpixel Strength",  "uSubpixelStrength", 0.0f,  1.0f,    0.01f,  0.40f,  2, 0.0f,          1.0f,         GS_BAD_ZERO,    1)
GS_PARAM(LCD_GAP_STRENGTH,     GS_TYPE_LCD,        "lcd.gap_strength",          "Gap Strength",       "uGapStrength",      0.0f,  1.0f,    0.01f,  0.10f,  2, 0.0f,          1.0f,         GS_BAD_ZERO,    1)
GS_PARAM(LCD_GAP_PX,           GS_TYPE_LCD,        "lcd.gap_px",                "Gap Size",           "uGapPx",            0.0f,  0.45f,   0.01f,  0.05f,  2, 0.0f,          0.45f,        GS_BAD_ZERO,    1)
GS_PARAM(LCD_SCAN_PHASE,       GS_TYPE_LCD,        "lcd.scan_phase",            "Scanline Phase",     "uScanPhase",        0.0f,  1.0f,    1.0f,   0.0f,   0, 0.0f,          1.0f,         GS_BAD_ZERO,    0)
GS_PARAM(BLUR_SIGMA,           GS_TYPE_BLUR_FILL,  "blurfill.sigma",            "Blur Amount",        "uSigma",            0.1f,  64.0f,   0.1f,   12.0f,  1, 0.1f,          64.0f,        GS_BAD_DEFAULT, 1)
GS_PARAM(BLUR_BLUR_SCALE,      GS_TYPE_BLUR_FILL,  "blurfill.blur_scale",       "Blur Scale",         "uBlurScale",        0.25f, 4.0f,    0.01f,  1.0f,   2, 0.25f,         4.0f,         GS_BAD_DEFAULT, 1)
GS_PARAM(BLUR_EDGE_PX,         GS_TYPE_BLUR_FILL,  "blurfill.edge_px",          "Edge Width",         "uEdgePx",           1.0f,  4096.0f, 1.0f,   160.0f, 0, 1.0f,          4096.0f,      GS_BAD_DEFAULT, 1)
GS_PARAM(BLUR_FEATHER_PX,      GS_TYPE_BLUR_FILL,  "blurfill.feather_px",       "Feather",            "uFeatherPx",        0.0f,  1024.0f, 1.0f,   40.0f,  0, 0.0f,          1024.0f,      GS_BAD_DEFAULT, 1)
GS_PARAM(BLUR_STRENGTH,        GS_TYPE_BLUR_FILL,  "blurfill.strength",         "Strength",           "uStrength",         0.0f,  1.0f,    0.01f,  1.0f,   2, 0.0f,          1.0f,         GS_BAD_DEFAULT, 1)
GS_PARAM(BLUR_RES_SCALE,       GS_TYPE_BLUR_FILL,  "blurfill.res_scale",        "Resolution",         "uResScale",         0.1f,  1.0f,    0.01f,  0.5f,   2, 0.1f,          1.0f,         GS_BAD_DEFAULT, 1)
GS_PARAM(BLUR_LUMA_THRESHOLD,  GS_TYPE_BLUR_FILL,  "blurfill.luma_threshold",   "Luma Threshold",     "uLumaThreshold",    0.0f,  0.3f,    0.001f, 0.06f,  3, 0.0f,          0.3f,         GS_BAD_DEFAULT, 1)
