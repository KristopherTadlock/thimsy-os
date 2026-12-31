/*
 * Copyright (C) 2026 GammaOS
 *
 * Settings tree: hierarchical menu definition, navigation logic,
 * and property read/write for the Nano settings browser.
 *
 * The tree is built once at startup via buildSettingsTree(). Navigation
 * uses a parent-index stack; the render thread reads cached property
 * values that a background thread refreshes.
 *
 * Labels are in English here and translated as they are drawn (trDyn);
 * test/i18n_check.py checks that every language has them.
 */

#define LOG_TAG "GammaOSNano"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include <cutils/properties.h>
#include <android-base/properties.h>
#include <log/log.h>

#include "NanoHotkeys.h"   // Controller Enable going on: the player bindings are written now (PE-4)
#include "NanoMenu.h"
#include "NanoMenuSettingsTree.h"
#include "NanoDeviceKeys.h"
#include "NanoMenuStrings.h"
#include "NanoI18n.h"
#include "NanoPlatform.h"   // the settings dispatcher's stores and the capabilities (W6-caps, W26-shaders)
#include "NanoPadMerge.h"   // Merge Controllers: its two keys and the one reader (padmerge56 section 14)
#include "NanoSettingRows.h"   // what a row stores and does (CU-W40-C8-1 to 3)
#include "NanoStreamList.h"    // a playlist address too long for its property
#include "platform/seams/FactoryReset.h"   // Factory Reset (CU-MENU-A-3)
#include "platform/seams/Radios.h"         // Reset Wi-Fi & Bluetooth (CU-MENU-A-3), Airplane Mode (CU-W40-C8-2)

namespace android {

// Gamepad > External Controllers' category (player_slots_plan.md section 10.1).
static const char* const kSettingsExtPadsId = "gp_ext_pads";

// ---------------------------------------------------------------------------
// SettingListOption parser
// ---------------------------------------------------------------------------

std::vector<SettingListOption> parseListOptions(const std::string& opts) {
    std::vector<SettingListOption> out;
    size_t p = 0;
    while (p < opts.size()) {
        size_t comma = opts.find(',', p);
        if (comma == std::string::npos) comma = opts.size();
        std::string pair = opts.substr(p, comma - p);
        p = comma + 1;
        size_t colon = pair.find(':');
        if (colon == std::string::npos) continue;
        SettingListOption o;
        o.value = pair.substr(0, colon);
        o.label = pair.substr(colon + 1);
        out.push_back(std::move(o));
    }
    return out;
}

// ---------------------------------------------------------------------------
// SettingsTreeBuilder
// ---------------------------------------------------------------------------

SettingsTreeBuilder::SettingsTreeBuilder(std::vector<SettingNode>& nodes)
    : mNodes(nodes) {}

int SettingsTreeBuilder::parent() const {
    return mParentStack.empty() ? -1 : mParentStack.back();
}

void SettingsTreeBuilder::beginCategory(const char* id, const char* label) {
    int idx = (int)mNodes.size();
    SettingNode n;
    n.id = id;
    n.label = label;
    n.type = SettingNodeType::kCategory;
    n.source = SettingSource::kNone;
    n.selfIdx = idx;
    n.parentIdx = parent();
    n.screenId = -1;
    mNodes.push_back(std::move(n));
    mParentStack.push_back(idx);
}

void SettingsTreeBuilder::endCategory() {
    if (!mParentStack.empty()) mParentStack.pop_back();
}

void SettingsTreeBuilder::toggle(const char* id, const char* label,
                                 SettingSource src, const char* key,
                                 const char* def) {
    int idx = (int)mNodes.size();
    SettingNode n;
    n.id = id;
    n.label = label;
    n.type = SettingNodeType::kToggle;
    n.source = src;
    n.key = key;
    n.defaultVal = def;
    n.selfIdx = idx;
    n.parentIdx = parent();
    n.screenId = -1;
    mNodes.push_back(std::move(n));
}

void SettingsTreeBuilder::text(const char* id, const char* label,
                               SettingSource src, const char* key,
                               const char* def) {
    int idx = (int)mNodes.size();
    SettingNode n;
    n.id = id;
    n.label = label;
    n.type = SettingNodeType::kText;
    n.source = src;
    n.key = key;
    n.defaultVal = def;
    n.selfIdx = idx;
    n.parentIdx = parent();
    n.screenId = -1;
    mNodes.push_back(std::move(n));
}

void SettingsTreeBuilder::list(const char* id, const char* label,
                               SettingSource src, const char* key,
                               const char* def, const char* options) {
    int idx = (int)mNodes.size();
    SettingNode n;
    n.id = id;
    n.label = label;
    n.type = SettingNodeType::kList;
    n.source = src;
    n.key = key;
    n.defaultVal = def;
    n.options = options;
    n.selfIdx = idx;
    n.parentIdx = parent();
    n.screenId = -1;
    mNodes.push_back(std::move(n));
}

void SettingsTreeBuilder::action(const char* id, const char* label,
                                 SettingSource src, const char* key,
                                 const char* def, const char* options) {
    int idx = (int)mNodes.size();
    SettingNode n;
    n.id = id;
    n.label = label;
    n.type = SettingNodeType::kAction;
    n.source = src;
    n.key = key;
    n.defaultVal = def;
    n.options = options;
    n.selfIdx = idx;
    n.parentIdx = parent();
    n.screenId = -1;
    mNodes.push_back(std::move(n));
}

void SettingsTreeBuilder::screen(const char* id, const char* label,
                                 int screenId) {
    int idx = (int)mNodes.size();
    SettingNode n;
    n.id = id;
    n.label = label;
    n.type = SettingNodeType::kScreen;
    n.source = SettingSource::kNone;
    n.selfIdx = idx;
    n.parentIdx = parent();
    n.screenId = screenId;
    mNodes.push_back(std::move(n));
}

void SettingsTreeBuilder::info(const char* id, const char* label,
                               SettingSource src, const char* key,
                               const char* def) {
    int idx = (int)mNodes.size();
    SettingNode n;
    n.id = id;
    n.label = label;
    n.type = SettingNodeType::kInfo;
    n.source = src;
    n.key = key;
    n.defaultVal = def;
    n.selfIdx = idx;
    n.parentIdx = parent();
    n.screenId = -1;
    mNodes.push_back(std::move(n));
}

// ---------------------------------------------------------------------------
// Tree construction
// ---------------------------------------------------------------------------

void NanoMenu::buildSettingsTree() {
    mSettingsNodes.clear();
    mSettingsNodes.reserve(256);

    SettingsTreeBuilder b(mSettingsNodes);

    // ===== Network & Internet =====
    b.beginCategory("net", "Network & Internet");
      b.screen("wifi", "Wi-Fi", 0);
      b.toggle("airplane", "Airplane Mode",
               SettingSource::kGlobal, "airplane_mode_on", "0");
    b.endCategory();

    // ===== Language =====
    b.beginCategory("lang", "Language");
      b.list("language", "Language / Region",
             SettingSource::kProp, "persist.sys.locale", "en-US",
             "en-US:English,"
             "es-ES:Espa\xC3\xB1ol,"
             "fr-FR:Fran\xC3\xA7""ais,"
             "de-DE:Deutsch,"
             "it-IT:Italiano,"
             "pt-BR:Portugu\xC3\xAAs,"
             "nl-NL:Nederlands,"
             "ru-RU:\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9,"
             "ja-JP:\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E,"
             "ko-KR:\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4,"
             "zh-CN:\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87,"
             "zh-TW:\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87,"
             "ar-SA:\xD8\xA7\xD9\x84\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A\xD8\xA9,"
             "tr-TR:T\xC3\xBCrk\xC3\xA7""e,"
             "pl-PL:Polski,"
             "el-GR:\xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC,"
             "he-IL:\xD7\xA2\xD7\x91\xD7\xA8\xD7\x99\xD7\xAA,"
             "th-TH:\xE0\xB9\x84\xE0\xB8\x97\xE0\xB8\xA2,"
             "da-DK:Dansk,"
             "fi-FI:Suomi,"
             "sv-SE:Svenska,"
             "nb-NO:Norsk bokm\xC3\xA5l");
    b.endCategory();

    // ===== Connected Devices =====
    b.beginCategory("devices", "Connected Devices");
      b.screen("bt", "Bluetooth", 1);
    b.endCategory();

    // ===== Display =====
    b.beginCategory("display", "Display");
      b.list("timeout", "Screen Timeout",
             SettingSource::kSystem, "screen_off_timeout", "60000",
             "15000:15 seconds,30000:30 seconds,60000:1 minute,"
             "120000:2 minutes,300000:5 minutes,600000:10 minutes,"
             "1800000:30 minutes,-1:Never");
      // A list, as the XMB row: Android's values are 1 (off) and 2 (on), not a toggle's 0 and 1.
      b.list("dark_theme", "Dark Theme",
             SettingSource::kSecure, "ui_night_mode", "1", "1:Off,2:On");
      // Screen Orientation is the single control for accelerometer_rotation (its
      // "Auto" value enables the sensor), so no separate Auto-Rotate toggle - two
      // controls on the same key desync (Auto-Rotate On silently overrides a fixed
      // orientation because WMS short-circuits when isAutoRotationEnabled()).
      b.list("nano_orientation", "Screen Orientation",
             SettingSource::kProp, "persist.gammaos.nano.orientation", "landscape",
             "auto:Auto,landscape:Landscape,rev_landscape:Landscape (reverse),"
             "portrait:Portrait,rev_portrait:Portrait (reverse)");
      b.list("font_scale", "Font Size",
             SettingSource::kSystem, "font_scale", "1.0",
             "0.85:Small,1.0:Default,1.15:Large,1.30:Largest");
    b.endCategory();

    // ===== Sound =====
    b.beginCategory("sound", "Sound");
      b.toggle("touch_sounds", "Touch Sounds",
               SettingSource::kSystem, "sound_effects_enabled", "1");
      b.toggle("charging_sounds", "Charging Sounds",
               SettingSource::kSecure, "charging_sounds_enabled", "1");
      b.toggle("lock_sounds", "Screen Lock Sounds",
               SettingSource::kSystem, "lockscreen_sounds_enabled", "1");
    b.endCategory();

    // ===== Battery =====
    b.beginCategory("battery", "Battery");
      b.toggle("battery_pct", "Battery Percentage",
               SettingSource::kSystem, "status_bar_show_battery_percent", "0");
      b.toggle("battery_saver", "Battery Saver",
               SettingSource::kGlobal, "low_power", "0");
    b.endCategory();

    // ===== Apps =====
    b.beginCategory("apps", "Apps");
      b.info("apps_info", "Manage apps from full Android Settings",
             SettingSource::kNone, "", "");
    b.endCategory();

    // ===== GammaOS Toolbox =====
    b.beginCategory("gammaos", "Thimsy");

      // -- Display --
      b.beginCategory("gos_display", "Display");
        b.toggle("immersive", "Immersive Mode",
                 SettingSource::kProp, "persist.gammaos.immersive", "0");
        b.toggle("refresh_lock", "Refresh Rate Lock",
                 SettingSource::kProp, "persist.gammaos.refresh.lock", "0");
        b.text("refresh_rate", "Refresh Rate",
               SettingSource::kProp, "persist.gammaos.refresh.rate", "0");
        b.toggle("display_tweaks", "Display Tweaks",
                 SettingSource::kProp, "persist.gammaos.display.tweaks", "false");
        b.toggle("force_client_comp", "Force Client Composition",
                 SettingSource::kProp, "persist.gammaos.force_client_comp", "false");
        b.text("rotation_cooldown", "Rotation Cooldown (ms)",
               SettingSource::kProp, "persist.gammaos.rotation_cooldown", "0");
        b.toggle("desktop_fullscreen", "Desktop Fullscreen",
                 SettingSource::kProp, "persist.gammaos.desktop.fullscreen", "false");
        b.toggle("display_unique_names", "Display Unique Names",
                 SettingSource::kProp, "persist.gammaos.display.unique_names", "true");
        b.toggle("keep_underlay", "Keep Underlay on Shade",
                 SettingSource::kProp, "persist.gammaos.sf.keep_underlay_on_shade", "true");
        b.text("renderengine_backend", "RenderEngine Backend",
               SettingSource::kProp, "persist.gammaos.renderengine.backend", "");
        b.text("vsync_period_ns", "Vsync Period (ns)",
               SettingSource::kProp, "persist.gammaos.vsync_period_ns", "0");
        b.text("square_sticky_ms", "Square Sticky (ms)",
               SettingSource::kProp, "persist.gammaos.square.sticky_ms", "1200");
      b.endCategory();

      // -- BFI --
      b.beginCategory("gos_bfi", "BFI");
        b.toggle("bfi_enable", "Enable",
                 SettingSource::kProp, "persist.gammaos.bfi.enable", "false");
        b.list("bfi_mode", "Mode",
               SettingSource::kProp, "persist.gammaos.bfi.mode", "ctm",
               "ctm:CTM,gamma:Gamma,layer:Layer");
        b.text("bfi_preset", "Preset",
               SettingSource::kProp, "persist.gammaos.bfi.preset", "");
        b.text("bfi_pattern", "Pattern",
               SettingSource::kProp, "persist.gammaos.bfi.pattern", "");
        b.text("bfi_black_floor", "Black Floor",
               SettingSource::kProp, "persist.gammaos.bfi.black_floor", "0.0");
        b.text("bfi_polarity_ms", "Polarity Period (ms)",
               SettingSource::kProp, "persist.gammaos.bfi.polarity_period_ms", "1000");
        b.toggle("bfi_subframe", "Subframe Enable",
                 SettingSource::kProp, "persist.gammaos.bfi.subframe.enable", "false");
        b.text("bfi_subframe_phase", "Subframe Phase Step",
               SettingSource::kProp, "persist.gammaos.bfi.subframe.phase_step", "0.5");
        b.text("bfi_subframe_cadence", "Subframe Cadence Min",
               SettingSource::kProp, "persist.gammaos.bfi.subframe.cadence_min", "1.0");
        b.text("bfi_seam_brightness", "Seam Brightness",
               SettingSource::kProp, "persist.gammaos.bfi.seam_brightness", "");
        b.text("bfi_seam_follow", "Seam Follow Brightness",
               SettingSource::kProp, "persist.gammaos.bfi.seam_follow_brightness", "");
      b.endCategory();

      // -- BFI Flip Transition --
      b.beginCategory("gos_bfi_flip", "BFI Flip Transition");
        b.text("flip_out_frames", "Out Frames",
               SettingSource::kProp, "persist.gammaos.bfi.flip.out_frames", "10");
        b.text("flip_in_frames", "In Frames",
               SettingSource::kProp, "persist.gammaos.bfi.flip.in_frames", "10");
        b.text("flip_sat", "Saturation",
               SettingSource::kProp, "persist.gammaos.bfi.flip.sat", "1.0");
        b.text("flip_gamma", "Gamma",
               SettingSource::kProp, "persist.gammaos.bfi.flip.gamma", "1.0");
        b.toggle("flip_use_auto", "Use Auto",
                 SettingSource::kProp, "persist.gammaos.bfi.flip.use_auto", "true");
        b.text("flip_auto_dip", "Auto Dip",
               SettingSource::kProp, "persist.gammaos.bfi.flip.auto_dip", "0.92");
        b.toggle("flip_contrast_enable", "Contrast Enable",
                 SettingSource::kProp, "persist.gammaos.bfi.flip.contrast.enable", "false");
        b.text("flip_contrast", "Contrast",
               SettingSource::kProp, "persist.gammaos.bfi.flip.contrast", "1.0");
        b.text("flip_contrast_pivot", "Contrast Pivot",
               SettingSource::kProp, "persist.gammaos.bfi.flip.contrast_pivot", "0.5");
        b.toggle("flip_contrast_hw", "HW Contrast",
                 SettingSource::kProp, "persist.gammaos.bfi.flip.contrast.hw", "false");
        b.toggle("flip_zero_eps", "Zero Epsilon",
                 SettingSource::kProp, "persist.gammaos.bfi.flip.zero_eps", "true");
        b.text("flip_rgb_r", "RGB Red",
               SettingSource::kProp, "persist.gammaos.bfi.flip.rgb.r", "1.0");
        b.text("flip_rgb_g", "RGB Green",
               SettingSource::kProp, "persist.gammaos.bfi.flip.rgb.g", "1.0");
        b.text("flip_rgb_b", "RGB Blue",
               SettingSource::kProp, "persist.gammaos.bfi.flip.rgb.b", "1.0");
      b.endCategory();

      // The global shader categories, where the global shaders run (W26-shaders: hidden, not
      // store-only, OA-4 R3/R4); the custom engine's rows where it runs too.
      const bool globalShaders = nanoplat::get().has(nanoplat::Cap::GlobalShaders);
      const bool customShaders = globalShaders && nanoplat::get().has(nanoplat::Cap::CustomShaders);
      if (globalShaders) {
      // -- CRT Shader --
      b.beginCategory("gos_shader", "CRT Shader");
        b.toggle("shader_enable", "Enable",
                 SettingSource::kProp, "persist.gammaos.shader.enable", "0");
        b.text("shader_type", "Shader Type",
               SettingSource::kProp, "persist.gammaos.shader.type", "");
        b.text("shader_bp_grace", "BP Grace Frames",
               SettingSource::kProp, "persist.gammaos.shader.bp_grace_frames", "6");
        if (customShaders) {
        b.text("shader_custom_preset", "Custom Preset",
               SettingSource::kProp, "persist.gammaos.shader.custom.preset", "");
        b.text("shader_custom_res", "Custom Res Scale",
               SettingSource::kProp, "persist.gammaos.shader.custom.res_scale", "");
        }
      b.endCategory();

      // -- CRT Simple --
      b.beginCategory("gos_crt_simple", "CRT Simple Shader");
        b.text("crt_scan_px", "Scanline Width (px)",
               SettingSource::kProp, "persist.gammaos.shader.crt-simple.scan_px", "4");
        b.text("crt_scan_strength", "Scanline Strength",
               SettingSource::kProp, "persist.gammaos.shader.crt-simple.scan_strength", "0.4");
        b.text("crt_curvature", "Curvature",
               SettingSource::kProp, "persist.gammaos.shader.crt-simple.curv", "0.03");
        b.text("crt_vignette", "Vignette",
               SettingSource::kProp, "persist.gammaos.shader.crt-simple.vignette", "0.01");
        b.text("crt_edge_soft", "Edge Soft (px)",
               SettingSource::kProp, "persist.gammaos.shader.crt-simple.edge_soft_px", "4");
        b.text("crt_blur", "Blur Intensity",
               SettingSource::kProp, "persist.gammaos.shader.crt-simple.blur_intensity", "0");
        b.toggle("crt_half_res", "Half Resolution",
                 SettingSource::kProp, "persist.gammaos.shader.crt-simple.half_res", "false");
      b.endCategory();

      // -- LCD3x Shader --
      b.beginCategory("gos_lcd3x", "LCD3x Shader");
        b.toggle("lcd3x_half_res", "Half Resolution",
                 SettingSource::kProp, "persist.gammaos.shader.lcd3x.half_res", "false");
        b.text("lcd3x_brighten_scan", "Brighten Scanlines",
               SettingSource::kProp, "persist.gammaos.shader.lcd3x.brighten_scanlines", "4.0");
        b.text("lcd3x_brighten_lcd", "Brighten LCD",
               SettingSource::kProp, "persist.gammaos.shader.lcd3x.brighten_lcd", "4.0");
        b.text("lcd3x_grid_x", "Grid Size X",
               SettingSource::kProp, "persist.gammaos.shader.lcd3x.grid_px_x", "4.0");
        b.text("lcd3x_grid_y", "Grid Size Y",
               SettingSource::kProp, "persist.gammaos.shader.lcd3x.grid_px_y", "4.0");
      b.endCategory();

      // -- LCD Shader --
      b.beginCategory("gos_lcd", "LCD Shader");
        b.toggle("lcd_half_res", "Half Resolution",
                 SettingSource::kProp, "persist.gammaos.shader.lcd.half_res", "false");
        b.text("lcd_response_time", "Response Time",
               SettingSource::kProp, "persist.gammaos.shader.lcd.response_time", "0");
        b.text("lcd_scan_strength", "Scan Strength",
               SettingSource::kProp, "persist.gammaos.shader.lcd.scan_strength", "0.20");
        b.text("lcd_subpixel", "Subpixel Strength",
               SettingSource::kProp, "persist.gammaos.shader.lcd.subpixel_strength", "0.40");
        b.text("lcd_gap_strength", "Gap Strength",
               SettingSource::kProp, "persist.gammaos.shader.lcd.gap_strength", "0.10");
        b.text("lcd_gap_px", "Gap (px)",
               SettingSource::kProp, "persist.gammaos.shader.lcd.gap_px", "0.05");
      b.endCategory();

      // -- Blur Fill Shader --
      b.beginCategory("gos_blurfill", "Blur Fill Shader");
        b.text("blurfill_sigma", "Sigma",
               SettingSource::kProp, "persist.gammaos.shader.blurfill.sigma", "12.0");
        b.text("blurfill_strength", "Strength",
               SettingSource::kProp, "persist.gammaos.shader.blurfill.strength", "1.0");
        b.text("blurfill_edge_px", "Edge (px)",
               SettingSource::kProp, "persist.gammaos.shader.blurfill.edge_px", "160.0");
        b.text("blurfill_feather_px", "Feather (px)",
               SettingSource::kProp, "persist.gammaos.shader.blurfill.feather_px", "40.0");
        b.text("blurfill_res_scale", "Resolution Scale",
               SettingSource::kProp, "persist.gammaos.shader.blurfill.res_scale", "0.5");
        b.text("blurfill_orientation", "Orientation",
               SettingSource::kProp, "persist.gammaos.shader.blurfill.orientation", "auto");
      b.endCategory();
      }  // globalShaders

      // -- Dual-Stack Display --
      b.beginCategory("gos_dualstack", "Dual-Stack Display");
        b.toggle("ds_enable", "Enable",
                 SettingSource::kProp, "persist.gammaos.dualstack.enabled", "false");
        b.toggle("ds_swap", "Swap Displays",
                 SettingSource::kProp, "persist.gammaos.dualstack.swap", "false");
        b.text("ds_pkgs", "Packages",
               SettingSource::kProp, "persist.gammaos.dualstack.pkgs", "");
        b.toggle("ds_kill_pkgs", "Kill Packages",
                 SettingSource::kProp, "persist.gammaos.dualstack.killpackages.enabled", "false");
        b.toggle("ds_nn", "Nearest Neighbor",
                 SettingSource::kProp, "persist.gammaos.dualstack.sf.nearest_neighbor", "true");
        b.toggle("ds_sv_only", "SurfaceView Only",
                 SettingSource::kProp, "persist.gammaos.dualstack.sf.surfaceview_only", "true");
        b.toggle("ds_keep_sysui", "Keep SystemUI",
                 SettingSource::kProp, "persist.gammaos.dualstack.sf.surfaceview_only.keep_systemui", "true");
        b.text("ds_max_fb", "Max FB Acquired Buffers",
               SettingSource::kProp, "persist.gammaos.dualstack.sf.max_fb_acquired_buffers", "3");
        b.toggle("ds_no_backpressure", "Disable GL Backpressure",
                 SettingSource::kProp, "persist.gammaos.dualstack.sf.disable_gl_backpressure", "true");
        b.toggle("ds_blast_tune", "Blast Tune",
                 SettingSource::kProp, "persist.gammaos.dualstack.blast.tune", "true");
        b.toggle("ds_blast_async", "Blast Async",
                 SettingSource::kProp, "persist.gammaos.dualstack.blast.async", "true");
      b.endCategory();

      // -- External Display --
      b.beginCategory("gos_external", "External Display");
        b.toggle("sec_force_on", "Secondary Force On",
                 SettingSource::kProp, "persist.gammaos.sec_force_on", "false");
        b.text("sec_home", "Secondary Home Package",
               SettingSource::kProp, "persist.gammaos.secondary_home", "");
        b.list("display_mode", "Mode",
               SettingSource::kProp, "persist.gammaos.display.mode", "docked",
               "docked:Docked,dual:Dual Screen,mirror:Mirror");
        b.text("delay_primary_frames", "Display Delay Primary (frames)",
               SettingSource::kProp, "persist.gammaos.display.delay.primary_frames", "0");
        b.text("delay_external_frames", "Display Delay External (frames)",
               SettingSource::kProp, "persist.gammaos.display.delay.external_frames", "0");
      b.endCategory();

      // -- Multi-Display --
      b.beginCategory("gos_multidisplay", "Multi-Display");
        b.toggle("dual_focus", "Dual Focus",
                 SettingSource::kProp, "persist.gammaos.multidisplay.dual_focus", "false");
        b.toggle("split_brightness", "Split Brightness",
                 SettingSource::kProp, "persist.gammaos.multidisplay.split_brightness", "0");
      b.endCategory();

      // -- IME --
      b.beginCategory("gos_ime", "IME");
        b.toggle("ime_pin", "Pin IME to Display",
                 SettingSource::kProp, "persist.gammaos.ime.pin.enabled", "false");
        b.text("ime_display_id", "Display ID",
               SettingSource::kProp, "persist.gammaos.ime.pin.display_id", "0");
        b.toggle("ime_swap", "Swap IME",
                 SettingSource::kProp, "persist.gammaos.ime.pin.swap", "false");
      b.endCategory();

      // -- Audio --
      b.beginCategory("gos_audio", "Audio");
        b.toggle("multivolume", "Multi-Volume",
                 SettingSource::kProp, "persist.gammaos.audio.multivolume", "false");
        b.toggle("unisoc_hdmi", "Unisoc HDMI Audio",
                 SettingSource::kProp, "persist.gammaos.unisoc.hdmi.enable", "false");
        b.toggle("allwinner_hdmi", "Allwinner HDMI Audio",
                 SettingSource::kProp, "persist.gammaos.allwinner.hdmi.enable", "false");
      b.endCategory();

      // -- Gamepad --
      b.beginCategory("gos_gamepad", "Gamepad");
        // On-screen button prompts (the X/O glyphs and A/B/X/Y letters in dialogs
        // and legends). face_glyphs picks the glyph set; face_swap relabels which
        // face button reads as OK vs Cancel (display only, the input is unchanged).
        b.list("btn_glyphs", "Button Prompts",
               SettingSource::kProp, "persist.gammaos.nano.face_glyphs", "letters",
               "letters:A / B / X / Y,playstation:PlayStation");
        b.list("btn_swap", "OK Button",
               SettingSource::kProp, "persist.gammaos.nano.face_swap", "0",
               "0:A / Cross,1:B / Circle");
        // enable/merge/hide_source: the init rc starts gammapad on enable=1 and the
        // daemon reads these via GetIntProperty, so store 0/1 (a "true"/"false" string
        // never matches =1 and fails GetIntProperty), like the transform toggles below.
        b.toggle("gp_enable", "Enable",
                 SettingSource::kProp, "persist.gammaos.gamepad.enable", "1");
        // External Controllers (section 10.1): the PS3 screens' page in this tree's form. Its one
        // builder row is the Merge Controllers toggle (Merge's one key, on unless stored 0, read through
        // readSettingValue's two-key rule); the attached controllers' rows and their Player Number pages
        // are made from the shared list while it is shown (settingsExtPadsBuild, below).
        b.beginCategory(kSettingsExtPadsId, "External Controllers");
          b.toggle("gp_merge", "Merge Controllers",
                   SettingSource::kProp, padmerge::kMergeKey, "1");
        b.endCategory();
        b.toggle("gp_hide_source", "Hide Source Device",
                 SettingSource::kProp, "persist.gammaos.gamepad.hide_source", "1");
        b.text("gp_devices", "Device Paths",
               SettingSource::kProp, "persist.gammaos.gamepad.devices", "");
        // Gamepad transform props read by the gammapad daemon via GetIntProperty:
        // store 0/1 (a "true"/"false" string parses to 0 = Off). Default "0".
        b.toggle("gp_abxy_swap", "ABXY Swap",
                 SettingSource::kProp, "persist.gammaos.gamepad.abxy_swap", "0");
        // The arcade cores' Neo Geo layout (D2), through Thimsy's per-game remaps (NanoArcadeRemap.h).
        b.list("gp_neogeo_layout", "Neo Geo Layout",
               SettingSource::kProp, "persist.gammaos.nano.neogeo_layout", "mini",
               "mini:NEOGEO mini,classic:Classic");
        // Thimsy's per-game Wii Remote layouts in Dolphin (NanoDolphinWii.h, wiictl53).
        b.toggle("gp_wii_layouts", "Wii Layouts",
                 SettingSource::kProp, "persist.gammaos.dolphin.wii_layouts", "1");
        b.toggle("gp_invert_left", "Invert Left Stick",
                 SettingSource::kProp, "persist.gammaos.gamepad.invert_left", "0");
        b.toggle("gp_invert_right", "Invert Right Stick",
                 SettingSource::kProp, "persist.gammaos.gamepad.invert_right", "0");
        b.toggle("gp_analog_dpad", "Analog to D-Pad",
                 SettingSource::kProp, "persist.gammaos.gamepad.analog_to_dpad", "0");
        b.toggle("gp_dpad_analog", "D-Pad to Analog",
                 SettingSource::kProp, "persist.gammaos.gamepad.dpad_to_analog", "0");
        b.toggle("gp_dpad_reset", "Reset D-pad After Each Game", SettingSource::kProp, dpadaxis::kResetKey, "1");
        b.text("gp_dpad_threshold", "D-Pad Threshold",
               SettingSource::kProp, "persist.gammaos.gamepad.dpad_threshold", "50");
        b.text("gp_sensitivity", "Global Sensitivity",
               SettingSource::kProp, "persist.gammaos.gamepad.global_sensitivity", "0");
        b.toggle("gp_pwm_enable", "PWM Enable",
                 SettingSource::kProp, "persist.gammaos.gamepad.pwm_enable", "1");
        b.text("gp_pwm_intensity", "PWM Intensity",
               SettingSource::kProp, "persist.gammaos.gamepad.pwm_intensity", "255");
        b.text("gp_remap_btn", "Button Remap",
               SettingSource::kProp, "persist.gammaos.gamepad.remap_btn", "");
        b.text("gp_remap_axis", "Axis Remap",
               SettingSource::kProp, "persist.gammaos.gamepad.remap_axis", "");
        b.text("gp_combo_map", "Combo Map",
               SettingSource::kProp, "persist.gammaos.gamepad.combo_map", "");
        b.text("gp_axis_btn", "Axis to Button",
               SettingSource::kProp, "persist.gammaos.gamepad.axis_btn", "");
        // Button-to-axis: a digital button emulates an analog axis, e.g. "304:10" =
        // A pulls the left trigger (Brake) fully. Press = value (default 32767), release = 0.
        // Format is "btn:axis[:value[:keep]]"; keep=1 also forwards the original button.
        // The virtual pad's triggers are analog only (gammapad README, Triggers): there
        // is no L2/R2 key, so a rule on 312/313 never applies to a pad's own analog
        // trigger (it would write a full pull over the analog value) and keep does
        // nothing for them. A pad with digital L2/R2 only already gets a full pull
        // without a rule; gammapad's one-time triggers_v2 rewrite removes the old
        // "312:10,313:9" default and the keep field of other 312/313 rules.
        b.text("gp_btn_axis", "Button to Trigger Axis",
               SettingSource::kProp, "persist.gammaos.gamepad.btn_axis", "");
        b.text("gp_ff_device", "FF Vibrate Device",
               SettingSource::kProp, "persist.gammaos.gamepad.ff_vibrate_device", "");
        b.text("gp_blacklist_pass", "Blacklist Passthrough",
               SettingSource::kProp, "persist.gammaos.gamepad.blacklist_pass", "");
        b.toggle("gp_screenmap", "Screen Map",
                 SettingSource::kProp, "persist.gammaos.screenmap.enabled", "0");
      b.endCategory();

      // -- Mouse Mode --
      b.beginCategory("gos_mouse", "Mouse Mode");
        b.text("mouse_stick_speed", "Stick Speed",
               SettingSource::kProp, "persist.gammaos.gamepad.mouse_stick_speed", "12");
        b.text("mouse_dpad_speed", "D-Pad Speed",
               SettingSource::kProp, "persist.gammaos.gamepad.mouse_dpad_speed", "6");
        b.text("mouse_boost", "Boost",
               SettingSource::kProp, "persist.gammaos.gamepad.mouse_boost", "20");
        b.text("mouse_scroll_speed", "Scroll Speed",
               SettingSource::kProp, "persist.gammaos.gamepad.mouse_scroll_speed", "4");
      b.endCategory();

      // -- RGB LED --
      b.beginCategory("gos_rgb", "RGB LED");
        // "1"/"0" (not the true/false default): the vendor init.gammargb.rc only starts/stops
        // gammargb on persist.gammaos.rgb.enable=1 / =0, so a "true"/"false" value never turns
        // the LEDs off. The "1" default also makes settingsToggleValue emit 0/1.
        b.toggle("rgb_enable", "Enable",
                 SettingSource::kProp, "persist.gammaos.rgb.enable", "1");
        b.text("rgb_fps", "FPS",
               SettingSource::kProp, "persist.gammaos.rgb.fps", "6");
        b.text("rgb_brightness", "LED Brightness",
               SettingSource::kProp, "persist.gammaos.rgb.led_brightness", "255");
        b.toggle("rgb_scale", "Scale with Display Brightness",
                 SettingSource::kProp, "persist.gammaos.rgb.scale_with_brightness", "1");
        b.toggle("rgb_fade", "Fade Enable",
                 SettingSource::kProp, "persist.gammaos.rgb.fade.enable", "1");
        b.text("rgb_fade_fps", "Fade FPS",
               SettingSource::kProp, "persist.gammaos.rgb.fade.fps", "60");
        b.toggle("rgb_pre_fx", "Pre-FX Sampling",
                 SettingSource::kProp, "persist.gammaos.rgb.sample.pre_fx", "1");
        b.text("rgb_effect", "Effect Name",
               SettingSource::kProp, "persist.gammaos.rgb.effect", "");
        b.toggle("rgb_split", "Split LEDs",
                 SettingSource::kProp, "persist.gammaos.rgb.split", "0");
        b.text("rgb_sat_boost", "Saturation Boost",
               SettingSource::kProp, "persist.gammaos.rgb.saturation_boost", "1.4");
      b.endCategory();

      // -- Launch Guard --
      b.beginCategory("gos_launch_guard", "Launch Guard");
        b.toggle("lg_enable", "Enable",
                 SettingSource::kProp, "persist.gammaos.launch.guard.enabled", "false");
        b.text("lg_callers", "Callers",
               SettingSource::kProp, "persist.gammaos.launch.guard.callers", "");
        b.text("lg_targets", "Targets",
               SettingSource::kProp, "persist.gammaos.launch.guard.targets", "");
      b.endCategory();

      // -- System --
      b.beginCategory("gos_system", "System");
        b.toggle("drm_force_l3", "Widevine L3 Compatibility Mode",
                 SettingSource::kProp, "persist.gammaos.drm.force_l3", "true");
        b.text("qs_blacklist", "QS Blacklist",
               SettingSource::kProp, "persist.gammaos.qs.blacklist", "");
        b.text("bg_process_limit", "BG Process Limit",
               SettingSource::kProp, "persist.gammaos.bg_process_limit", "");
        b.text("gesture_wake_ignore", "Gesture Wake Ignore",
               SettingSource::kProp, "persist.gammaos.gesture_wake_ignore", "");
        b.text("performance_mode", "Performance Mode",
               SettingSource::kProp, "persist.gammaos.performance_mode", "stock");
        b.text("qs_override_tiles", "QS Override Default Tiles",
               SettingSource::kProp, "persist.gammaos.qs.override_default_tiles", "");
      b.endCategory();

      // -- Power & Performance --
      b.beginCategory("gos_power", "Power & Performance");
        b.text("fan_mode", "Fan Mode",
               SettingSource::kProp, "persist.gammaos.fan_mode", "");
        b.toggle("ultra_low_power", "Ultra Low Power Saving",
                 SettingSource::kProp, "persist.gammaos.ultra_low_power_saving_mode", "0");
        b.text("ulp_exclude", "Exclude Packages",
               SettingSource::kProp, "persist.gammaos.ultra_low_power_saving_freeze_exclude_packages", "");
      b.endCategory();

      // -- RetroArch & Emulation --
      b.beginCategory("gos_retro", "RetroArch & Emulation");
        b.toggle("ra_backbutton", "RetroArch Back Button Override",
                 SettingSource::kProp, "persist.gammaos.retroarchoverride.backbutton", "0");
        b.toggle("startselectled", "Start+Select LED",
                 SettingSource::kProp, "persist.gammaos.startselectled", "0");
        b.toggle("rom_recursive_scan", "Scan ROM Subfolders",
                 SettingSource::kProp, "persist.gammaos.nano.rom.recursive", "0");
        b.toggle("rom_m3u_group", "Group Multi-Disc (.m3u)",
                 SettingSource::kProp, "persist.gammaos.nano.rom.m3u_group", "1");
        // On: show each game's scraped / renamed Display Name (games without one fall back to the
        // file name) and order the list by it. Off: show and order games by the raw ROM file name.
        b.toggle("rom_show_display_names", "Show Display Names",
                 SettingSource::kProp, "persist.gammaos.nano.rom.show_display_names", "1");
      b.endCategory();

      // -- USB & Docking --
      b.beginCategory("gos_usb", "USB & Docking");
        b.toggle("usb_controller_switch", "USB Controller Switch",
                 SettingSource::kProp, "persist.gammaos.usbcontrollerswitch", "false");
        // In nano mode nothing switches the USB gadget into MTP, so the desktop only ever
        // sees the boot default (adb / charge-only). These match how normal Android does it:
        // "svc usb setFunctions mtp" goes through UsbManager -> UsbDeviceManager (the same
        // path SystemUI's File Transfer notification uses), links mtp.gs0, rebinds the UDC and
        // starts MtpService. Non-persistent: resets to charge-only on unplug/reboot, as stock.
        b.action("usb_mtp",    "File Transfer (MTP)");
        b.toggle("dc_dimming", "DC Dimming Emulation",
                 SettingSource::kProp, "persist.gammaos.dcdimmingemulation", "0");
      b.endCategory();

      // -- Desktop & Taskbar --
      b.beginCategory("gos_desktop", "Desktop & Taskbar");
        b.toggle("taskbar_phone", "Phone Taskbar",
                 SettingSource::kProp, "persist.gammaos.taskbar.phone", "true");
        b.toggle("taskbar_dual", "Dual Taskbar",
                 SettingSource::kProp, "persist.gammaos.taskbar.dual", "false");
        b.toggle("wallpaper_multidisplay", "Force Multi-Display Wallpaper",
                 SettingSource::kProp, "persist.gammaos.wallpaper.force_multidisplay", "false");
      b.endCategory();

    b.endCategory(); // GammaOS

    // ===== System =====
    b.beginCategory("system", "System");
      b.beginCategory("sys_datetime", "Date & Time");
        b.toggle("auto_time", "Automatic Date & Time",
                 SettingSource::kGlobal, "auto_time", "1");
        b.toggle("auto_timezone", "Automatic Time Zone",
                 SettingSource::kGlobal, "auto_time_zone", "1");
        b.toggle("time_24hr", "Use 24-Hour Format",
                 SettingSource::kSystem, "time_12_24", "12");
      b.endCategory();

      // The CPU fallback Quick Menu, always (nano-rescue, PLAN.md section 5).
      b.toggle("rescue_always", "CPU Quick Menu",
               SettingSource::kProp, "persist.gammaos.nano.rescue.always", "0");

      b.beginCategory("sys_dev_options", "Developer Options");
        b.toggle("stay_awake", "Stay Awake While Charging",
                 SettingSource::kGlobal, "stay_on_while_plugged_in", "0");
        b.toggle("show_touches", "Show Touches",
                 SettingSource::kSystem, "show_touches", "0");
        b.toggle("pointer_location", "Pointer Location",
                 SettingSource::kSystem, "pointer_location", "0");
        b.list("transition_scale", "Transition Animation Scale",
               SettingSource::kGlobal, "transition_animation_scale", "1.0",
               "0:Off,0.5:0.5x,1.0:1x,1.5:1.5x,2.0:2x");
        b.list("window_scale", "Window Animation Scale",
               SettingSource::kGlobal, "window_animation_scale", "1.0",
               "0:Off,0.5:0.5x,1.0:1x,1.5:1.5x,2.0:2x");
        b.list("animator_scale", "Animator Duration Scale",
               SettingSource::kGlobal, "animator_duration_scale", "1.0",
               "0:Off,0.5:0.5x,1.0:1x,1.5:1.5x,2.0:2x");
        b.toggle("usb_debug", "USB Debugging",
                 SettingSource::kGlobal, "adb_enabled", "0");
        b.toggle("wifi_debug", "Wireless Debugging",
                 SettingSource::kGlobal, "adb_wifi_enabled", "0");
        b.action("debug_password", "Debugging Password",
                 SettingSource::kProp, nanodebug::kPasswordKey, "0", "0:Not Set,1:Set");
      b.endCategory();

      b.beginCategory("sys_reset", "Reset Options");
        b.action("reset_wifi_bt", "Reset Wi-Fi & Bluetooth");
        b.action("factory_reset", "Factory Reset");
      b.endCategory();
    b.endCategory();

    // ===== About Device =====
    b.beginCategory("about", "About Device");
      b.info("about_device_name", "Device Name",
             SettingSource::kProp, "ro.product.model", "");
      b.info("about_android_ver", "Android Version",
             SettingSource::kProp, "ro.build.version.release", "");
      b.info("about_build_num", "Build Number",
             SettingSource::kProp, "ro.build.display.id", "");
      b.info("about_lineage_ver", "LineageOS Version",
             SettingSource::kProp, "ro.lineage.version", "");
      b.info("about_kernel", "Kernel Version",
             SettingSource::kProp, "ro.gammaos.kernel.version", "");
      b.info("about_baseband", "Baseband Version",
             SettingSource::kProp, "gsm.version.baseband", "");
    b.endCategory();

    mSettingsBuiltNodes = mSettingsNodes.size();   // External Controllers' made rows come after these
    ALOGI("Settings tree built: %zu nodes", mSettingsNodes.size());
}

// ---------------------------------------------------------------------------
// Navigation
// ---------------------------------------------------------------------------

// What the platform offers (W6-caps; docs/linux/ARCHITECTURE-AUDIT.md R4). An action row whose
// capability the platform lacks, a hint row about a feature it lacks, a row bound to a setting it
// does not support, and a category with nothing left to show are hidden; the tree itself is built
// the same on every platform.
static bool settingsActionAvailable(const std::string& id) {
    const nanoplat::Platform& platform = nanoplat::get();
    if (id == "reset_wifi_bt") return platform.has(nanoplat::Cap::ResetRadios);
    if (id == "factory_reset") return platform.has(nanoplat::Cap::FactoryReset);
    if (id == "usb_mtp" || id == "usb_charge") return platform.has(nanoplat::Cap::Mtp);
    if (id == "debug_password") return platform.has(nanoplat::Cap::DebugPassword);
    return true;
}

// A row bound to no setting (kNone: a hint or a screen) that names a feature of its own.
static bool settingsHintAvailable(const std::string& id) {
    // Apps > "Manage apps from full Android Settings": only where that settings app exists.
    if (id == "apps_info") return nanoplat::get().has(nanoplat::Cap::SystemSettingsApp);
    // Network & Internet > Wi-Fi: only where the device has Wi-Fi.
    if (id == "wifi") return nanoplat::get().has(nanoplat::Cap::Wifi);
    // Connected Devices > Bluetooth: only where the device has Bluetooth.
    if (id == "bt") return nanoplat::get().has(nanoplat::Cap::Bluetooth);
    return true;
}

static bool settingsNodeShown(const std::vector<SettingNode>& nodes, int idx) {
    const SettingNode& n = nodes[idx];
    // External Controllers on every platform, as in the PS3 menus (on Android its toggle and
    // "Controller list not available yet"), and the rows made in it.
    if (n.id == kSettingsExtPadsId || n.ownValue) return true;
    if (n.type == SettingNodeType::kCategory) {
        for (int i = idx + 1; i < (int)nodes.size(); i++)   // the builder adds children after their parent
            if (nodes[i].parentIdx == idx && settingsNodeShown(nodes, i)) return true;
        return false;
    }
    if (n.type == SettingNodeType::kAction) return settingsActionAvailable(n.id);
    if (n.source == SettingSource::kNone) return settingsHintAvailable(n.id);
    return settingSupported(n.source, n.key);
}

void NanoMenu::settingsTreeGetChildren(int parentIdx,
                                       std::vector<int>& out) const {
    out.clear();
    for (int i = 0; i < (int)mSettingsNodes.size(); i++) {
        if (mSettingsNodes[i].parentIdx == parentIdx && settingsNodeShown(mSettingsNodes, i)) {
            out.push_back(i);
        }
    }
}

void NanoMenu::openSettingsTree() {
    mMenuState = MENU_SETTINGS;
    (void)mSettingsConfirm.cancel(nanoconfirm::Cancel::OverlayDismissed);   // a question left open means No
    mSettingsNavStack.clear();
    settingsExtPadsDrop();   // External Controllers' rows from a last visit
    mSettingsNavStack.push_back(-1);
    settingsTreeGetChildren(-1, mSettingsTreeVisible);
    mSettingsTreeSelected = 0;
    mSettingsTreeScrollTop = 0;
    mDisplayDirty = true;
    startSettingsValueRefresh();
}

void NanoMenu::settingsTreePushCategory(int nodeIdx) {
    mSettingsNavStack.push_back(nodeIdx);
    // External Controllers: the list read now and its rows made (the PS3 screen's QA_EXT_PADS_MENU).
    if (nodeIdx >= 0 && nodeIdx < (int)mSettingsNodes.size() && mSettingsNodes[nodeIdx].id == kSettingsExtPadsId) {
        extPadsRead();
        settingsExtPadsBuild();
    }
    settingsTreeGetChildren(nodeIdx, mSettingsTreeVisible);
    mSettingsTreeSelected = 0;
    mSettingsTreeScrollTop = 0;
    mDisplayDirty = true;
    startSettingsValueRefresh();
}

bool NanoMenu::settingsTreePop() {
    if (mSettingsNavStack.size() <= 1) return false;
    const int popped = mSettingsNavStack.back();
    const bool fromPicker = popped >= (int)mSettingsBuiltNodes;   // a Player Number page: only made rows are past them
    mSettingsNavStack.pop_back();
    int parentIdx = mSettingsNavStack.back();
    if (fromPicker) settingsExtPadsBuild();   // back to the list (nothing changed), its rows as they are now
    settingsTreeGetChildren(parentIdx, mSettingsTreeVisible);
    mSettingsTreeSelected = 0;
    // The cursor back on the controller's row, where the PS3 screens keep it.
    if (fromPicker) settingsExtPadsSelect(mExtPadId, mSettingsExtPadsListSel);
    // Leaving External Controllers: its made rows go (made again when it is opened).
    if (popped >= 0 && popped < (int)mSettingsBuiltNodes && mSettingsNodes[popped].id == kSettingsExtPadsId)
        settingsExtPadsDrop();
    mSettingsTreeScrollTop = 0;
    mDisplayDirty = true;
    startSettingsValueRefresh();
    return true;
}

std::string NanoMenu::settingsTreeBreadcrumb() const {
    std::string trail;
    for (size_t i = 1; i < mSettingsNavStack.size(); i++) {
        int idx = mSettingsNavStack[i];
        if (idx >= 0 && idx < (int)mSettingsNodes.size()) {
            if (!trail.empty()) trail += " > ";
            const SettingNode& n = mSettingsNodes[idx];
            trail += n.type == SettingNodeType::kExtPad ? n.label.c_str() : trDyn(n.label.c_str());   // a controller's own name
        }
    }
    if (settingsExtPadsShown() == 2) trail += std::string(" > ") + trDyn("Player Number");   // the page under the controller's name
    if (trail.empty()) trail = trDyn("Settings");
    return trail;
}

// ---------------------------------------------------------------------------
// Gamepad > External Controllers (player_slots_plan.md section 10.1)
// ---------------------------------------------------------------------------
//
// The PS3 screens' External Controllers (NanoMenuPS3Menu.cpp) in this tree's form, from the same
// shared helpers: the rows and the picker are extpads::buildRows / buildPicker (NanoExtPads.h), the
// list is extPadsRead / extPadsDue over ExternalPads (gammapad's slots file), a number is asked for
// with extPadRequest (the planner's own answer shown at once), Left/Right settle through
// extPadStepPress, Y is extPadVibrateId, and the row lights, identify mode and the answers of the
// buzz are extPadsTick's (it runs every frame from render, so it also turns identify off when the
// page is left). Merge Controllers is the category's builder row; the controllers' rows (a
// controller's row, the built-in row and the notes) are nodes made after the builder's
// (mSettingsBuiltNodes) from the list as last read, made again on every change and dropped when the
// page is left. A controller's row opens its Player Number page, a tree level over that row (the
// breadcrumb ends with its name). Only player 1 drives it: the input path drops every event of a
// player 2..16 controller before it reaches any handler (pollInput's fdMenuAllowed, section 8.2),
// so the handlers below need no player test of their own. As everywhere in this tree, no
// description line is shown.

static extpads::Tr settingsExtTr() {
    return [](const char* s) { return std::string(trDyn(s)); };
}

static int settingsExtPadsCategory(const std::vector<SettingNode>& nodes, size_t built) {
    for (size_t i = 0; i < built && i < nodes.size(); i++)
        if (nodes[i].id == kSettingsExtPadsId) return (int)i;
    return -1;
}

static SettingNode settingsExtPadsNode(SettingNodeType type, const std::string& label,
                                       const std::string& value, int arg, int lightId, int parentIdx,
                                       int idx) {
    SettingNode n;
    n.id = type == SettingNodeType::kExtPad ? "ext_pad"
         : type == SettingNodeType::kExtPadSet ? "ext_pad_set" : "ext_pads_row";
    n.label = label;
    n.type = type;
    n.source = SettingSource::kNone;
    n.selfIdx = idx;
    n.parentIdx = parentIdx;
    n.screenId = -1;
    n.ownValue = true;
    n.value = value;
    n.arg = arg;
    n.lightId = lightId;
    return n;
}

// 0 not shown, 1 the controller list, 2 a controller's Player Number page.
int NanoMenu::settingsExtPadsShown() const {
    if (mMenuState != MENU_SETTINGS || mSettingsNavStack.empty()) return 0;
    const int top = mSettingsNavStack.back();
    if (top >= (int)mSettingsBuiltNodes) return 2;   // only a controller's row is ever opened past the builder's nodes
    if (top >= 0 && top < (int)mSettingsNodes.size() && mSettingsNodes[top].id == kSettingsExtPadsId) return 1;
    return 0;
}

void NanoMenu::settingsExtPadsDrop() {
    if (mSettingsNodes.size() > mSettingsBuiltNodes)
        mSettingsNodes.erase(mSettingsNodes.begin() + static_cast<std::ptrdiff_t>(mSettingsBuiltNodes),
                             mSettingsNodes.end());
}

// The made rows again from the list as last read: the list's rows under External Controllers (its
// Merge row is the builder's own toggle) and, with a Player Number page shown, the numbers under its
// controller's new row, which the page's level moves to (the rows' order can change with the
// list). A pending Left/Right step shows its number at once, as on the PS3 list. Called with the
// page's controller listed (the callers close the page first); never a page over no controller.
void NanoMenu::settingsExtPadsBuild() {
    const bool picker = !mSettingsNavStack.empty() && mSettingsNavStack.back() >= (int)mSettingsBuiltNodes;
    settingsExtPadsDrop();
    const int cat = settingsExtPadsCategory(mSettingsNodes, mSettingsBuiltNodes);
    if (cat < 0) return;
    const extpads::Tr tr = settingsExtTr();
    int padNode = -1;
    for (const extpads::Row& r : extpads::buildRows(mExtPads, extPadsMergeOn(), extPadsEnableOn(), tr)) {
        if (r.kind == extpads::RowKind::Merge) continue;   // the builder's gp_merge row
        const int idx = (int)mSettingsNodes.size();
        std::string value = r.value;
        if (r.kind == extpads::RowKind::Controller && mExtPadStep.active && mExtPadStep.id == r.id)
            value = extpads::fmt1(trDyn("Player %d"), mExtPadStep.shown);
        const bool pad = r.kind == extpads::RowKind::Controller;
        mSettingsNodes.push_back(settingsExtPadsNode(pad ? SettingNodeType::kExtPad : SettingNodeType::kInfo,
                                                     r.label, value, pad ? r.id : -1,
                                                     r.kind == extpads::RowKind::Note ? -1 : r.id, cat, idx));
        if (pad && r.id == mExtPadId) padNode = idx;
    }
    if (!picker) return;
    if (padNode < 0) {   // its controller is not listed: the page closes
        mSettingsNavStack.pop_back();
        return;
    }
    mSettingsNavStack.back() = padNode;
    // Where the controller's row is in the list now: Back, or its going, puts the cursor there.
    std::vector<int> list;
    settingsTreeGetChildren(cat, list);
    for (size_t i = 0; i < list.size(); i++)
        if (list[i] == padNode) mSettingsExtPadsListSel = (int)i;
    const extpads::Picker pick = extpads::buildPicker(mExtPads, mExtPadId, tr);
    for (const extpads::PickerRow& r : pick.rows) {
        const int idx = (int)mSettingsNodes.size();
        mSettingsNodes.push_back(settingsExtPadsNode(SettingNodeType::kExtPadSet, r.label, r.value, r.player,
                                                     -2, padNode, idx));
    }
}

// The cursor on controller `id`'s row of the list, else on row `fallback` (kept inside the list).
void NanoMenu::settingsExtPadsSelect(int id, int fallback) {
    const int n = (int)mSettingsTreeVisible.size();
    mSettingsTreeSelected = std::max(0, std::min(fallback, n - 1));
    for (int i = 0; id >= 0 && i < n; i++) {
        const int idx = mSettingsTreeVisible[i];
        if (idx >= 0 && idx < (int)mSettingsNodes.size() && mSettingsNodes[idx].type == SettingNodeType::kExtPad &&
            mSettingsNodes[idx].arg == id)
            mSettingsTreeSelected = i;
    }
}

// The rows again after the list changed (extPadsTick: a hot-plug, a swap carried out, a settled
// step, a light-up) with the cursor kept on its controller (the list) or its place (Player
// Number); a Player Number page whose controller went (its id gone, or listed with another name)
// closes to the list, as the PS3 screen's does.
void NanoMenu::settingsExtPadsRefresh() {
    const int shown = settingsExtPadsShown();
    if (shown == 0) return;
    const int keepSel = mSettingsTreeSelected;
    const int keepId = settingsExtPadFocusedId();
    if (shown == 2 && !extPadListed()) {
        mSettingsNavStack.pop_back();
        settingsExtPadsBuild();
        settingsTreeGetChildren(mSettingsNavStack.back(), mSettingsTreeVisible);
        settingsExtPadsSelect(mExtPadId, mSettingsExtPadsListSel);
        mSettingsTreeScrollTop = 0;
    } else {
        settingsExtPadsBuild();
        settingsTreeGetChildren(mSettingsNavStack.back(), mSettingsTreeVisible);
        settingsExtPadsSelect(keepId, keepSel);
    }
    mDisplayDirty = true;
}

// Per frame (renderSettingsTree): if the builder ran again while the page was shown, its made rows
// are gone with the old nodes: read the list and make them again. (extPadsTick does the rest.)
void NanoMenu::settingsExtPadsTick() {
    if (settingsExtPadsShown() == 0) return;
    if (mSettingsNodes.size() > mSettingsBuiltNodes) return;
    extPadsRead();
    settingsExtPadsRefresh();
}

int NanoMenu::settingsExtPadFocusedId() const {
    if (settingsExtPadsShown() != 1) return -1;
    if (mSettingsTreeSelected < 0 || mSettingsTreeSelected >= (int)mSettingsTreeVisible.size()) return -1;
    const int idx = mSettingsTreeVisible[mSettingsTreeSelected];
    if (idx < 0 || idx >= (int)mSettingsNodes.size()) return -1;
    return mSettingsNodes[idx].type == SettingNodeType::kExtPad ? mSettingsNodes[idx].arg : -1;
}

// A controller's row (A): its Player Number page, a tree level over that row, the cursor on the
// controller's own number (the picker's `sel`: Automatic for a waiting controller).
void NanoMenu::settingsExtPadOpen(int nodeIdx) {
    if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) return;
    extPadOpen(mSettingsNodes[nodeIdx].arg);
    mSettingsExtPadsListSel = mSettingsTreeSelected;
    mSettingsNavStack.push_back(nodeIdx);
    settingsExtPadsBuild();
    settingsTreeGetChildren(mSettingsNavStack.back(), mSettingsTreeVisible);
    const int sel = extpads::buildPicker(mExtPads, mExtPadId, settingsExtTr()).sel;
    mSettingsTreeSelected = std::max(0, std::min(sel, (int)mSettingsTreeVisible.size() - 1));
    mSettingsTreeScrollTop = 0;
    mDisplayDirty = true;
}

// A Player Number row (A): the request (extPadRequest, the planner's answer shown at once), and back
// to the list with the cursor on the controller's row, as the PS3 screen's extPadAssign does.
void NanoMenu::settingsExtPadAssign(int player) {
    const int id = mExtPadId;
    if (settingsExtPadsShown() == 2) mSettingsNavStack.pop_back();
    extPadRequest(id, player);
    settingsExtPadsBuild();
    settingsTreeGetChildren(mSettingsNavStack.back(), mSettingsTreeVisible);
    settingsExtPadsSelect(id, mSettingsExtPadsListSel);
    mSettingsTreeScrollTop = 0;
    mDisplayDirty = true;
}

// Left/Right (section 10.5): on the list, a controller's number steps (settles like the PS3 list's,
// sent by extPadsTick) and Merge Controllers toggles; on the built-in row, a note and in the Player
// Number page nothing. True when this page took the press.
bool NanoMenu::settingsExtPadStep(int dir) {
    const int shown = settingsExtPadsShown();
    if (shown == 0) return false;
    if (shown == 2) return true;
    if (mSettingsTreeSelected < 0 || mSettingsTreeSelected >= (int)mSettingsTreeVisible.size()) return true;
    const int idx = mSettingsTreeVisible[mSettingsTreeSelected];
    if (idx < 0 || idx >= (int)mSettingsNodes.size()) return true;
    const SettingNodeType type = mSettingsNodes[idx].type;
    if (type == SettingNodeType::kToggle) {   // Merge Controllers, the page's one builder row
        settingsToggleValue(idx);
        return true;
    }
    if (type != SettingNodeType::kExtPad) return true;
    extPadStepPress(mSettingsNodes[idx].arg, dir);
    settingsExtPadsRefresh();
    return true;
}

// Y (Vibrate): the focused controller on the list, the page's own controller in Player Number; the
// built-in row, a note and Merge do nothing. A motorless controller answers with the notice.
void NanoMenu::settingsExtPadVibrate() {
    const int shown = settingsExtPadsShown();
    if (shown == 1) {
        const int id = settingsExtPadFocusedId();
        if (id >= 0) extPadVibrateId(id);
    } else if (shown == 2) {
        extPadVibrateId(mExtPadId);
    }
}

// The footer's Y prompt: "Vibrate" only where Y buzzes a controller with a motor (the screens' one
// rule, extpads::yActionLabel); null elsewhere.
const char* NanoMenu::settingsExtPadYAction() const {
    const int shown = settingsExtPadsShown();
    const int id = shown == 1 ? settingsExtPadFocusedId() : shown == 2 ? mExtPadId : -1;
    if (id < 0) return nullptr;
    for (const extpads::Pad& p : mExtPads) {
        if (p.id != id || p.builtIn) continue;
        return shown == 1
            ? extpads::yActionLabel(extpads::kExtPadsKind, extpads::RowKind::Controller, p.canVibrate, false)
            : extpads::yActionLabel(extpads::kExtPadPickKind, extpads::RowKind::Note, false, p.canVibrate);
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Property read / write
// ---------------------------------------------------------------------------

// The stores behind the dispatcher are the platform's (nanoplat::Settings, W6-caps): the firmware's
// keeps Android's property and Settings-provider code and its post-write hooks
// (platform/firmware/Settings.cpp); Linux's answers from its own table and supports only what it
// implements. android::SettingSource and nanoplat::SettingSource name the same stores.
static_assert(static_cast<int>(SettingSource::kNone) == static_cast<int>(nanoplat::SettingSource::kNone) &&
              static_cast<int>(SettingSource::kProp) == static_cast<int>(nanoplat::SettingSource::kProp) &&
              static_cast<int>(SettingSource::kGlobal) == static_cast<int>(nanoplat::SettingSource::kGlobal) &&
              static_cast<int>(SettingSource::kSecure) == static_cast<int>(nanoplat::SettingSource::kSecure) &&
              static_cast<int>(SettingSource::kSystem) == static_cast<int>(nanoplat::SettingSource::kSystem),
              "android::SettingSource and nanoplat::SettingSource must name the same stores");

static nanoplat::SettingSource platformSource(SettingSource src) {
    return static_cast<nanoplat::SettingSource>(static_cast<int>(src));
}

// Shared with the PS3 binding path (declared in NanoMenuSettingsTree.h).
std::string readSettingValue(SettingSource src, const std::string& key,
                             const std::string& def) {
    // Merge Controllers: the one reader of its two keys (padmerge56 section 14), for every row that
    // shows or toggles it (Gamepad Settings, the Settings tree, External Controllers). Until the new
    // key is stored the older one is read, so a stored Off shows Off before gammapad has copied it,
    // exactly as gammapad's own mergeOn reads it; the answer is "1" or "0". Linux never had the older key.
    if (src == SettingSource::kProp && key == padmerge::kMergeKey) {
        return padmerge::mergeSetting(
            [src](const std::string& k) { return nanoplat::get().settings->read(platformSource(src), k, ""); },
            def);
    }
    const std::string value = nanoplat::get().settings->read(platformSource(src), key, def);
    // A playlist address too long for a property is in a file the value names (NanoStreamList.h).
    const streamlist::AddressSetting* address =
            src == SettingSource::kProp ? streamlist::addressSetting(key) : nullptr;
    return address ? streamlist::addressOf(*address, value) : value;
}

bool writeSettingValue(SettingSource src, const std::string& key,
                       const std::string& val) {
    if (const streamlist::AddressSetting* address =
                src == SettingSource::kProp ? streamlist::addressSetting(key) : nullptr) {
        nanoplat::Settings& store = *nanoplat::get().settings;
        return streamlist::saveAddress(*address, store.read(platformSource(src), key, ""), val,
                [&](const std::string& v) { return store.write(platformSource(src), key, v); });
    }
    // A write the platform did not take (an unsupported setting, a value too long) changes nothing more.
    if (!nanoplat::get().settings->write(platformSource(src), key, val)) return false;
    // Controller Enable going on: the player-binding rules (Dolphin, Flycast, RetroArch's reservations, ARMSX2's
    // pins, ...) write nothing while it is Off, so the background run provisions them now instead of at the next
    // home start. This one function is where every Nano front-end (the PS3 screens, the Settings tree, Gamepad
    // Settings) writes the property, so none needs its own trigger (padmerge56 review 3, PE-4). Written after
    // the property is set, as provisionState reads it.
    if (src == SettingSource::kProp && key == "persist.gammaos.gamepad.enable" && val == "1")
        std::thread([] { nanohotkeys::provision(""); }).detach();
    // The friendly slide-clock Parallax rows (on/off, strength, direction) recompose into the single
    // pspclock.tilt.cal "gain,rot,sx,sy" string that pspClockPollTilt re-reads ~1s. The rot field is a
    // per-device accel-mount correction the user never sets, so preserve whatever is already in
    // tilt.cal (default 1). Parallax Off => gain 0 (pspClockPollTilt treats gain 0 as no pan). The
    // default composition (on, Normal=12, Peek Behind) yields "0.12,1,-1,-1" - the shipped default, so
    // existing installs are unchanged until a row is touched. property_set below writes tilt.cal, which
    // does not match this "...parallax" prefix, so there is no recursion.
    if (src == SettingSource::kProp &&
        key.rfind("persist.gammaos.nano.pspclock.parallax", 0) == 0) {
        int rot = 1;
        char cur[PROPERTY_VALUE_MAX] = {};
        if (property_get("persist.gammaos.nano.pspclock.tilt.cal", cur, "") > 0 && cur[0]) {
            float g = 0.12f, sx = -1.0f, sy = -1.0f; int rt = 1;
            if (sscanf(cur, "%f,%d,%f,%f", &g, &rt, &sx, &sy) >= 2) rot = rt;
        }
        char pv[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.nano.pspclock.parallax", pv, "1");
        bool on = (pv[0] == '1' || pv[0] == 't' || pv[0] == 'o');
        property_get("persist.gammaos.nano.pspclock.parallax.strength", pv, "12");
        int strength = atoi(pv); if (strength < 0) strength = 0; if (strength > 100) strength = 100;
        property_get("persist.gammaos.nano.pspclock.parallax.dir", pv, "0");
        int dir = atoi(pv);
        float gain = on ? (float)strength / 100.0f : 0.0f;
        int sx = -1, sy = -1;
        switch (dir) {
            case 1: sx =  1; sy =  1; break;   // Follow Tilt
            case 2: sx =  1; sy = -1; break;   // Invert X Only
            case 3: sx = -1; sy =  1; break;   // Invert Y Only
            default: sx = -1; sy = -1; break;  // Peek Behind (current default)
        }
        char cal[PROPERTY_VALUE_MAX];
        snprintf(cal, sizeof(cal), "%.4g,%d,%d,%d", gain, rot, sx, sy);
        property_set("persist.gammaos.nano.pspclock.tilt.cal", cal);
    }
    return true;
}

bool NanoMenu::saveSetting(SettingSource source, const std::string& key, const std::string& val) {
    if (writeSettingValue(source, key, val)) return true;
    if (!settingSupported(source, key)) return true;   // nothing to keep here; its row is not shown
    settingNotSaved(val, streamlist::textLimit(key));
    return false;
}

void NanoMenu::settingNotSaved(const std::string& val, size_t limit) {
    showXmbMessage(trDyn("Cannot Save"), trDyn(val.size() > limit
                                                   ? "This is too long to be saved."
                                                   : "The setting could not be saved."), 240);
}

std::string settingsListOptions(const SettingNode& n) {
    const nanoplat::Platform& platform = nanoplat::get();
    settingrows::ListCaps caps;
    caps.dualScreen = platform.has(nanoplat::Cap::DualScreen);
    caps.mirrorMode = platform.has(nanoplat::Cap::MirrorMode);
    caps.accelerometer = platform.has(nanoplat::Cap::Accelerometer);
    caps.automaticSwap = platform.has(nanoplat::Cap::SwapAutomatic);
    return settingrows::listOptionsShown(n.key, n.options, caps);
}

bool settingSupported(SettingSource src, const std::string& key) {
    // Reset D-pad After Each Game only where D-pad Acts As is: a device that lacks a stick (CU-DPAD-AXIS).
    if (key == dpadaxis::kResetKey && !dpadaxis::offered(devkeys::current().sticks)) return false;
    return nanoplat::get().settings->supports(platformSource(src), key);
}

bool ps3BindingSupported(const Ps3SettingBinding* b) {
    return b == nullptr || settingSupported(b->source, b->key);
}

// A row with a stored value this platform keeps: what the refresh below reads.
static bool settingsRowStored(const SettingNode& n) {
    return n.source != SettingSource::kNone && n.type != SettingNodeType::kCategory && settingSupported(n.source, n.key);
}

// The shown rows' stored values, read on a thread (a Settings-provider read takes a command each) and
// shown row by row as they come. Until its first value comes a row shows "..." and a press on it does
// nothing (settingsValueKnown).
void NanoMenu::startSettingsValueRefresh() {
    struct Row {
        int idx;
        SettingSource source;
        std::string key, def;
    };
    std::vector<Row> rows;
    for (int idx : mSettingsTreeVisible) {
        if (idx < 0 || idx >= (int)mSettingsNodes.size()) continue;
        const SettingNode& n = mSettingsNodes[idx];
        if (settingsRowStored(n)) rows.push_back({idx, n.source, n.key, n.defaultVal});
    }
    if (rows.empty()) return;
    unsigned began;
    {
        std::lock_guard<std::mutex> lk(mSettingsValueMutex);
        began = mSettingsValueWrites;
    }
    std::thread([this, running = mWorkerExit.enter(), rows, began] {
        for (const Row& r : rows) {
            if (mWorkerExit.quitting()) return;   // ~NanoMenu: the cache is its member
            std::string val = readSettingValue(r.source, r.key, r.def);
            if (mWorkerExit.quitting()) return;
            {
                std::lock_guard<std::mutex> lk(mSettingsValueMutex);
                // A row changed since this read began keeps what was saved: the read may be older.
                const auto w = mSettingsValueWritten.find(r.idx);
                if (w == mSettingsValueWritten.end() || w->second <= began)
                    mSettingsValueCache[r.idx] = std::move(val);
            }
            mDisplayDirty = true;
        }
    }).detach();
}

bool NanoMenu::settingsValueKnown(int nodeIdx) const {
    {
        std::lock_guard<std::mutex> lk(mSettingsValueMutex);
        if (mSettingsValueCache.count(nodeIdx) != 0) return true;
    }
    return nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size() || !settingsRowStored(mSettingsNodes[nodeIdx]);
}

std::string NanoMenu::getSettingsCachedValue(int nodeIdx) const {
    std::lock_guard<std::mutex> lk(mSettingsValueMutex);
    auto it = mSettingsValueCache.find(nodeIdx);
    if (it != mSettingsValueCache.end()) return it->second;
    if (nodeIdx >= 0 && nodeIdx < (int)mSettingsNodes.size())
        return mSettingsNodes[nodeIdx].defaultVal;
    return "";
}

void NanoMenu::settingsCacheSaved(int nodeIdx, const std::string& val) {
    std::lock_guard<std::mutex> lk(mSettingsValueMutex);
    mSettingsValueCache[nodeIdx] = val;
    mSettingsValueWritten[nodeIdx] = ++mSettingsValueWrites;
}

// Airplane Mode, from either row (the Settings tree's toggle and the XMB menu's): the radios
// through platform/seams/Radios.h (the firmware runs cmd connectivity airplane-mode; Linux
// turns the radios through SystemActions), off the render thread (PARITY PA-89, CU-W40-C8-2).
// One at a time, latest toggle wins (settingrows::LatestToggle): a superseded toggle applies
// nothing, so the radios cannot end opposite the row.
void NanoMenu::airplaneModeApply(bool on) {
    static settingrows::LatestToggle latest;
    const unsigned gen = latest.next();
    std::thread([on, gen] {
        static std::mutex order;
        std::lock_guard<std::mutex> lk(order);
        if (latest.current(gen)) nanoseam::radios::setAirplaneMode(on);
    }).detach();
}

void NanoMenu::settingsToggleValue(int nodeIdx) {
    if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) return;
    if (!settingsValueKnown(nodeIdx)) return;   // not read yet: there is nothing to turn round
    const auto& n = mSettingsNodes[nodeIdx];
    std::string cur = getSettingsCachedValue(nodeIdx);
    const bool isOn = settingrows::toggleIsOn(n.key, cur);
    const settingrows::ToggleValues values = settingrows::toggleValues(n.key, n.defaultVal);
    const std::string newVal = isOn ? values.off : values.on;
    const settingrows::ToggleEffect effect = settingrows::toggleEffect(n.key);
    // Wireless Debugging turns on only on a joined Wi-Fi network (as Android's own switch): with
    // none, nothing is written and the switch stays Off; the notice says why.
    if (adbWifiRefused(n.key.c_str(), newVal)) {
        mDisplayDirty = true;
        return;
    }
    // The held write is this toggle again, once the password is set: the same row, if the tree
    // still has it there.
    if (debugCredentialGate(n.key.c_str(), cur, newVal, [this, nodeIdx, key = n.key] {
            if (nodeIdx < (int)mSettingsNodes.size() && mSettingsNodes[nodeIdx].key == key)
                settingsToggleValue(nodeIdx);
        })) {
        mDisplayDirty = true;
        return;
    }
    // Use 24-Hour Format sets the clock's format as Setup's Time Format does: Nano's clocks, the XMB's
    // Time Format row and the system's time_12_24 (PARITY PA-85, CU-W40-C8-1).
    if (effect == settingrows::ToggleEffect::TimeFormat) applyTimeFormat(newVal == values.off);
    else if (!saveSetting(n.source, n.key, newVal)) {   // the user was told: the row keeps its value
        mDisplayDirty = true;
        return;
    }
    noteDeveloperOptionWrite(n.key, newVal);   // Stay Awake / touches apply at once (parity-13)
    settingsCacheSaved(nodeIdx, newVal);
    // Airplane Mode turns the radios off and back as the Quick Menu's toggle does
    // (airplaneModeApply, shared with the XMB row).
    if (effect == settingrows::ToggleEffect::AirplaneMode) airplaneModeApply(!isOn);
    // ROM scan-behaviour toggles: re-scan the library (the recursion / .m3u
    // grouping is baked into each system's cache; a stale cache would keep the old
    // grouping). Same effect as the XMB-theme commit in closePs3Dialog.
    if (n.key == "persist.gammaos.nano.rom.recursive" ||
        n.key == "persist.gammaos.nano.rom.m3u_group")
        romRescanFromSettings();
    // Display Name view: update the flag and re-derive every library's labels + order. A rescan
    // re-runs applyRomNameOverrides, which now honours the new mode (label + sort).
    if (n.key == "persist.gammaos.nano.rom.show_display_names") {
        mShowDisplayNames = (newVal == "1" || newVal == "true");
        romRescanFromSettings();
    }
    mDisplayDirty = true;
}

void NanoMenu::settingsCycleListValue(int nodeIdx, int direction) {
    if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) return;
    if (!settingsValueKnown(nodeIdx)) return;   // not read yet: no place to step from
    const auto& n = mSettingsNodes[nodeIdx];
    auto opts = parseListOptions(settingsListOptions(n));
    if (opts.empty()) return;
    const std::string cur = getSettingsCachedValue(nodeIdx);
    std::vector<std::string> values, every;
    for (const SettingListOption& o : opts) values.push_back(o.value);
    for (const SettingListOption& o : parseListOptions(n.options)) every.push_back(o.value);
    // A value that is none of the row's choices stays one more choice (settingrows::steppedChoice), but
    // not one this platform leaves out (settingsListOptions).
    if (!cur.empty() && settingrows::choiceIndex(every, cur) < 0) mSettingsUnlisted[nodeIdx] = cur;
    const auto kept = mSettingsUnlisted.find(nodeIdx);
    const std::string newVal = settingrows::steppedChoice(
        values, kept == mSettingsUnlisted.end() ? std::string() : kept->second, cur, direction);
    if (!saveSetting(n.source, n.key, newVal)) {
        mDisplayDirty = true;
        return;
    }
    settingsCacheSaved(nodeIdx, newVal);
    if (n.key == "persist.sys.locale") {
        nanoInitLocaleFromSystem();
        buildMenu();
    }
    if (n.key == "ui_night_mode") darkThemeApply(newVal);   // as the PS3 menus' row
    mDisplayDirty = true;
}

void NanoMenu::settingsSetTextValue(int nodeIdx, const std::string& val) {
    if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) return;
    const auto& n = mSettingsNodes[nodeIdx];
    if (saveSetting(n.source, n.key, val)) settingsCacheSaved(nodeIdx, val);
    mDisplayDirty = true;
}

// ---------------------------------------------------------------------------
// Input handling for MENU_SETTINGS
// ---------------------------------------------------------------------------

// A key while the page asks before an action that cannot be undone (Factory Reset): the shared
// No / Yes question (NanoConfirm.h), which opens on No. Only Yes does it.
void NanoMenu::settingsConfirmKey(nanoconfirm::Key k) {
    if (mSettingsConfirm.key(k) == nanoconfirm::Result::Yes && mSettingsConfirm.target() == "factory_reset")
        nanoseam::factoryreset::request();   // firmware: sys.gammaos.nano.factory_reset=1
    mDisplayDirty = true;
}

void NanoMenu::handleSettingsTreeSelect() {
    if (mSettingsConfirm.isOpen()) { settingsConfirmKey(nanoconfirm::Key::A); return; }
    if (mSettingsTreeVisible.empty()) return;
    if (mSettingsTreeSelected < 0 ||
        mSettingsTreeSelected >= (int)mSettingsTreeVisible.size()) return;

    int nodeIdx = mSettingsTreeVisible[mSettingsTreeSelected];
    if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) return;
    const auto& node = mSettingsNodes[nodeIdx];

    switch (node.type) {
    case SettingNodeType::kCategory:
        settingsTreePushCategory(nodeIdx);
        break;
    case SettingNodeType::kToggle:
        settingsToggleValue(nodeIdx);
        break;
    case SettingNodeType::kList:
        settingsCycleListValue(nodeIdx, 1);
        break;
    case SettingNodeType::kText: {
        if (!settingsValueKnown(nodeIdx)) break;   // not read yet: the keyboard opens on the stored text
        mSettingsEditNodeIdx = nodeIdx;
        std::string prompt = node.label;
        std::string cur = getSettingsCachedValue(nodeIdx);
        openOskForPassword(prompt, [this](const std::string& val) {
            if (mSettingsEditNodeIdx >= 0) {
                settingsSetTextValue(mSettingsEditNodeIdx, val);
                mSettingsEditNodeIdx = -1;
            }
        });
        mOskQuery = cur;
        mOskPlaintext = true;
        mOsk.caret = (int)mOskQuery.size();  // caret at end of the pre-seeded text
        break;
    }
    case SettingNodeType::kScreen:
        if (node.screenId == 0) openWifiScreen();
        else if (node.screenId == 1) openBtScreen();
        break;
    case SettingNodeType::kAction:
        if (!settingsActionAvailable(node.id)) break;   // hidden; never attempted (W6-caps)
        if (node.id == "reset_wifi_bt") {
            // Both radios off, 500 ms, both on (platform/seams/Radios.h: the firmware runs the cmd wifi
            // and bluetooth_manager lines this row ran). It blocks for at least 500 ms, so it runs on a
            // worker, not the render thread (CU-MENU-A-3).
            std::thread([] { nanoseam::radios::resetRadios(); }).detach();
        } else if (node.id == "factory_reset") {
            mSettingsConfirm.open(node.id);   // it erases everything: it asks first (settingsConfirmKey)
            mDisplayDirty = true;
        } else if (node.id == "debug_password") {
            debugPasswordAsk();
        } else if (node.id == "usb_mtp") {
            setUsbMode("mtp");    // kept up while a computer is connected (usbModeTick)
        } else if (node.id == "usb_charge") {
            setUsbMode("none");   // back to charge-only
        }
        break;
    case SettingNodeType::kInfo:
        break;
    case SettingNodeType::kExtPad:
        settingsExtPadOpen(nodeIdx);   // the controller's Player Number page
        break;
    case SettingNodeType::kExtPadSet: {
        const int player = node.arg;   // read now: the rows are made again by the call
        settingsExtPadAssign(player);
        break;
    }
    }
}

void NanoMenu::handleSettingsTreeBack() {
    if (mSettingsConfirm.isOpen()) { settingsConfirmKey(nanoconfirm::Key::B); return; }
    const int left = mSettingsNavStack.empty() ? -1 : mSettingsNavStack.back();
    if (!settingsTreePop()) {
        mMenuState = MENU_MAIN;
        mDisplayDirty = true;
        return;
    }
    // The cursor on the category just left (settingsTreePop puts a Player Number page's on its controller).
    for (size_t i = 0; left < (int)mSettingsBuiltNodes && i < mSettingsTreeVisible.size(); i++)
        if (mSettingsTreeVisible[i] == left) mSettingsTreeSelected = (int)i;
}

void NanoMenu::handleSettingsTreeUp() {
    if (mSettingsConfirm.isOpen()) { settingsConfirmKey(nanoconfirm::Key::Up); return; }
    if (mSettingsTreeSelected > 0) mSettingsTreeSelected--;
    mDisplayDirty = true;
}

void NanoMenu::handleSettingsTreeDown() {
    if (mSettingsConfirm.isOpen()) { settingsConfirmKey(nanoconfirm::Key::Down); return; }
    int maxIdx = (int)mSettingsTreeVisible.size() - 1;
    if (mSettingsTreeSelected < maxIdx) mSettingsTreeSelected++;
    mDisplayDirty = true;
}

void NanoMenu::handleSettingsTreeLeft() {
    if (settingsExtPadStep(-1)) return;   // External Controllers: a number steps, Merge toggles
    if (mSettingsTreeVisible.empty()) return;
    if (mSettingsConfirm.isOpen()) { settingsConfirmKey(nanoconfirm::Key::Left); return; }
    if (mSettingsTreeSelected < 0 ||
        mSettingsTreeSelected >= (int)mSettingsTreeVisible.size()) return;
    int nodeIdx = mSettingsTreeVisible[mSettingsTreeSelected];
    if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) return;
    const auto& node = mSettingsNodes[nodeIdx];
    if (node.type == SettingNodeType::kList) {
        settingsCycleListValue(nodeIdx, -1);
    }
}

void NanoMenu::handleSettingsTreeRight() {
    if (settingsExtPadStep(1)) return;   // External Controllers: a number steps, Merge toggles
    if (mSettingsTreeVisible.empty()) return;
    if (mSettingsConfirm.isOpen()) { settingsConfirmKey(nanoconfirm::Key::Right); return; }
    if (mSettingsTreeSelected < 0 ||
        mSettingsTreeSelected >= (int)mSettingsTreeVisible.size()) return;
    int nodeIdx = mSettingsTreeVisible[mSettingsTreeSelected];
    if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) return;
    const auto& node = mSettingsNodes[nodeIdx];
    if (node.type == SettingNodeType::kList) {
        settingsCycleListValue(nodeIdx, 1);
    } else if (node.type == SettingNodeType::kCategory) {
        settingsTreePushCategory(nodeIdx);
    } else if (node.type == SettingNodeType::kExtPad) {
        settingsExtPadOpen(nodeIdx);   // as Right opens a category
    }
}

} // namespace android
