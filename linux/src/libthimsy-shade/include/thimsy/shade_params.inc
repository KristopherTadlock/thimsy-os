/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The built-in shaders' sliders, one row each:
 *
 *   TS_PARAM(enum name, type, key suffix, uniform, min, max, step, default)
 *
 * The key is persist.gammaos.shader.<suffix>. Ranges, steps and defaults are Nano's GsParamDef
 * tables (nano/NanoMenuPS3Menu.cpp, kCrtParams, kLcd3xParams, kLcdParams, kBlurParams), which
 * mirror Android's ShaderControl app. The runner clamps every stored value into [min, max].
 * linux/tests/test_global_shaders.py fails when a row here, a row there, or a built-in bundle's
 * manifest disagree. Keep the rows in Nano's order.
 */
TS_PARAM(CRT_SCAN_PX,          TS_TYPE_CRT_SIMPLE, "crt-simple.scan_px",        "uScanPx",          1.0f,  12.0f,  0.1f,   4.0f)
TS_PARAM(CRT_SCAN_STRENGTH,    TS_TYPE_CRT_SIMPLE, "crt-simple.scan_strength",  "uScanStrength",    0.0f,  1.0f,   0.01f,  0.40f)
TS_PARAM(CRT_CURV,             TS_TYPE_CRT_SIMPLE, "crt-simple.curv",           "uCurv",            0.0f,  0.1f,   0.001f, 0.03f)
TS_PARAM(CRT_VIGNETTE,         TS_TYPE_CRT_SIMPLE, "crt-simple.vignette",       "uVignette",        0.0f,  0.4f,   0.004f, 0.01f)
TS_PARAM(CRT_EDGE_SOFT_PX,     TS_TYPE_CRT_SIMPLE, "crt-simple.edge_soft_px",   "uEdgeSoftPx",      0.0f,  32.0f,  0.1f,   4.0f)
TS_PARAM(CRT_BLUR_INTENSITY,   TS_TYPE_CRT_SIMPLE, "crt-simple.blur_intensity", "uBlurIntensity",   0.0f,  1.0f,   0.01f,  0.0f)
TS_PARAM(LCD3X_BRIGHTEN_SCAN,  TS_TYPE_LCD3X,      "lcd3x.brighten_scanlines",  "uBrightenScan",    1.0f,  10.0f,  0.01f,  4.0f)
TS_PARAM(LCD3X_BRIGHTEN_LCD,   TS_TYPE_LCD3X,      "lcd3x.brighten_lcd",        "uBrightenLcd",     1.0f,  10.0f,  0.01f,  4.0f)
TS_PARAM(LCD3X_GRID_PX_X,      TS_TYPE_LCD3X,      "lcd3x.grid_px_x",           "uGridPxX",         1.0f,  32.0f,  0.1f,   4.0f)
TS_PARAM(LCD3X_GRID_PX_Y,      TS_TYPE_LCD3X,      "lcd3x.grid_px_y",           "uGridPxY",         1.0f,  32.0f,  0.1f,   4.0f)
TS_PARAM(LCD_RESPONSE_TIME,    TS_TYPE_LCD,        "lcd.response_time",         "uResponseTime",    0.0f,  0.78f,  0.01f,  0.0f)
TS_PARAM(LCD_SCAN_STRENGTH,    TS_TYPE_LCD,        "lcd.scan_strength",         "uScanStrength",    0.0f,  1.0f,   0.01f,  0.20f)
TS_PARAM(LCD_SUBPIXEL_STRENGTH, TS_TYPE_LCD,       "lcd.subpixel_strength",     "uSubpixelStrength", 0.0f, 1.0f,   0.01f,  0.40f)
TS_PARAM(LCD_GAP_STRENGTH,     TS_TYPE_LCD,        "lcd.gap_strength",          "uGapStrength",     0.0f,  1.0f,   0.01f,  0.10f)
TS_PARAM(LCD_GAP_PX,           TS_TYPE_LCD,        "lcd.gap_px",                "uGapPx",           0.0f,  0.45f,  0.01f,  0.05f)
TS_PARAM(BLUR_SIGMA,           TS_TYPE_BLUR_FILL,  "blurfill.sigma",            "uSigma",           0.1f,  64.0f,  0.1f,   12.0f)
TS_PARAM(BLUR_BLUR_SCALE,      TS_TYPE_BLUR_FILL,  "blurfill.blur_scale",       "uBlurScale",       0.25f, 4.0f,   0.01f,  1.0f)
TS_PARAM(BLUR_EDGE_PX,         TS_TYPE_BLUR_FILL,  "blurfill.edge_px",          "uEdgePx",          1.0f,  4096.0f, 1.0f,  160.0f)
TS_PARAM(BLUR_FEATHER_PX,      TS_TYPE_BLUR_FILL,  "blurfill.feather_px",       "uFeatherPx",       0.0f,  1024.0f, 1.0f,  40.0f)
TS_PARAM(BLUR_STRENGTH,        TS_TYPE_BLUR_FILL,  "blurfill.strength",         "uStrength",        0.0f,  1.0f,   0.01f,  1.0f)
TS_PARAM(BLUR_RES_SCALE,       TS_TYPE_BLUR_FILL,  "blurfill.res_scale",        "uResScale",        0.1f,  1.0f,   0.01f,  0.5f)
TS_PARAM(BLUR_LUMA_THRESHOLD,  TS_TYPE_BLUR_FILL,  "blurfill.luma_threshold",   "uLumaThreshold",   0.0f,  0.3f,   0.001f, 0.06f)
