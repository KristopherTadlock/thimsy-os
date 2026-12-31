// GammaOS Nano - bottom-screen Control Center (AYN-THOR-inspired dashboard).
//
// Shown on the BOTTOM panel of a dual-screen device (RG DS) while a SINGLE-SCREEN
// (non-dual-stack) app is running fullscreen on the top panel, in nano overlay mode.
// Live performance dashboard: CPU/GPU/temp/RAM/battery ring gauges, brightness and volume
// sliders, and tiles (the bottom screen's sleep among them). Gated by persist.gammaos.nano.ps3xmb.controlcenter.
//
// The enabler lives in NanoMenu.cpp threadLoop (the overlay park branch) + the EGL
// plumbing in NanoMenuRender.cpp (renderControlCenterFrame). This file owns the data
// poll (sysfs, root; the GPU, temperature and battery readouts through the platform's
// DeviceInfo, platform/seams/DeviceInfo.h, CU-DEVINFO) and the GLES2 dashboard draw. Design
// space is 640x480, scaled uniformly to the panel so it adapts to any secondary size. The
// visual style is kept deliberately flat (solid cards, single-pass numerals, single-pass ring
// gauges, no glow) so the bottom panel costs as little GPU as possible while a game runs on
// the top panel.

#define LOG_TAG "GammaOSNano"
#include "NanoMenu.h"
#include "NanoControlCenterRules.h"
#include "NanoMenuShaders.h"   // FONT_CHAR_H
#include "NanoI18n.h"
#include "NanoTriggerKeys.h"
#include "NanoLaunch.h"        // shellQuote, isValidPackageName
#include "NanoMenuStrings.h"   // nanoGetLocale (the cache rebakes per language)
#include "NanoMenuUtils.h"     // setLaunchRomPath
#include "NanoPhotoRules.h"    // dropLastChar
#include "NanoLaunchCommit.h"  // commitLaunch: the launch handshake's writes
#include "NanoPlatform.h"      // Cap::CpuProfiles and Cap::MouseMode gate two tiles
#include "platform/seams/Apps.h"         // the bottom app's stop and launches (CU-W40-C1)
#include "platform/seams/ControlCenter.h" // volume, backlights, screenshot (CU-DUAL-PANEL-6)
#include "platform/seams/SecondScreen.h"   // the bottom panel where the platform lights it (CU-DUAL-PANEL-7)
#include "platform/seams/DeviceInfo.h"   // the GPU, temperature and battery readouts
#include <cutils/properties.h>
#include <sys/system_properties.h>
// Exported by libc but declared only in its internal header, as in NanoMenu.cpp.
extern "C" uint32_t __system_property_serial(const prop_info* __pi);
#include <GLES2/gl2.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <linux/input.h>
#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <thread>
#include <atomic>
#include <mutex>
#include <utils/Log.h>

// The fd of the bottom or top panel's digitizer among the open input devices, by the name the platform
// gives it (the Control Center seam's touchName; CU-DUAL-PANEL-7); -1 when it is not open or has no name.
static int ccTouchFd(const std::map<int, std::string>& names, bool bottom) {
    const std::string dev = nanoseam::controlcenter::touchName(bottom);
    if (dev.empty()) return -1;
    for (const auto& kv : names) if (kv.second == dev) return kv.first;
    return -1;
}

namespace android {

// ---------------------------------------------------------------------------
// Live system stats (root-readable sysfs on the RK3568 RG DS). File-static: only
// this translation unit touches them; the render reads the last poll.
// ---------------------------------------------------------------------------
namespace {

struct CcStat {
    int   cpuMhz = 0,  cpuMaxMhz = 2160;
    int   cpuPct = 0;
    int   gpuMhz = 0,  gpuMaxMhz = 900;
    int   gpuPct = 0;
    int   socTempC = 0, gpuTempC = 0;
    int   ramUsedMb = 0, ramTotalMb = 0;
    int   battPct = 0;
    float watts = 0.0f;
    bool  charging = false;
    int   briTop = 0,  briTopMax = 255;
    int   briBot = 0,  briBotMax = 255;
    int   volCur = 0,  volMax = 15,  volMin = 0;   // master (STREAM_MUSIC = max of per-display when multi-volume on)
    int   volTop = 0,  volBot = 0;                 // per-display media volume (display 2 = top, display 0 = bottom)
    bool  multiVol = false;                        // persist.gammaos.audio.multivolume && !dualstack.active
    int   hh = 0, mm = 0;
    bool  wifiOn = false;
    int64_t lastPollMs = 0;
    int64_t lastVolMs  = 0;
    int64_t lastSlowMs = 0;
    unsigned long long prevIdle = 0, prevTotal = 0;
    bool  primed = false;
    // Async volume/wifi refresh: the popen reads run on a detached worker so they never stall the
    // render thread. The worker writes ONLY these staging fields; the render thread publishes them
    // to the live fields above, staying the single writer of the live values.
    int   sVolCur = 0, sVolMin = 0, sVolMax = 15;
    int   sVolTop = 0, sVolBot = 0;
    bool  sMultiVol = false;
    bool  sWifiOn = false;
    int64_t sWifiReadMs = 0;             // when the worker's wifi_on read started (nowMs)
    std::atomic<bool> volFresh{false};   // worker: staging ready; render: consume + clear
    std::atomic<bool> volBusy{false};    // a refresh is in flight (prevents overlapping workers)
};
CcStat sCc;

// The bottom digitizer's contacts (Type-B slots): a gesture a second finger joins taps, swipes and
// drags nothing.
constexpr int kCcSlots = 5;
int  sCcSlot = 0;
int  sCcMinX = 0, sCcMinY = 0;   // where the digitizer's own range begins
int  sCcIds[kCcSlots] = { -1, -1, -1, -1, -1 };
bool sCcMulti = false;
bool sCcDropped = false;   // a SYN_DROPPED: the rest of the packet is skipped, then the device is read
void ccResetContacts() {
    sCcSlot = 0; sCcMulti = false; sCcDropped = false;
    for (int& id : sCcIds) id = -1;
}
// Reads the contacts from the device; true when any is down.
bool ccReadContacts(int fd) {
    ccResetContacts();
    struct { uint32_t code; int32_t v[kCcSlots]; } mt;
    mt.code = ABS_MT_TRACKING_ID;
    std::fill(mt.v, mt.v + kCcSlots, -1);
    if (ioctl(fd, EVIOCGMTSLOTS(sizeof(mt)), &mt) >= 0) std::copy(mt.v, mt.v + kCcSlots, sCcIds);
    struct input_absinfo a{};
    if (ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &a) >= 0) sCcSlot = a.value;
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
    bool down = ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) >= 0
                && ((keys[BTN_TOUCH / kBits] >> (BTN_TOUCH % kBits)) & 1UL) != 0;
    if (!down) for (int& id : sCcIds) id = -1;
    int n = 0;
    for (int id : sCcIds) n += id >= 0;
    sCcMulti = n >= 2;
    return down;
}

int64_t nowMs() {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int readIntFile(const char* path, int def) {
    FILE* f = fopen(path, "r");
    if (!f) return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}

// Backlight node paths. The CC renders on the BOTTOM panel; the platform names each panel's node
// (nanoseam::controlcenter::backlightName: on the RG DS's firmware "backlight" is the bottom and
// "backlight1" the top, flipped by persist.gammaos.nano.cc.bl_bottom / bl_top; on Linux device.json's
// panels.backlight). Read once.
const char* ccBlBri(bool bottom) {
    static std::string sBot, sTop; static bool r = false;
    if (!r) {
        sBot = std::string("/sys/class/backlight/") + nanoseam::controlcenter::backlightName(true) + "/brightness";
        sTop = std::string("/sys/class/backlight/") + nanoseam::controlcenter::backlightName(false) + "/brightness";
        r = true;
    }
    return bottom ? sBot.c_str() : sTop.c_str();
}
// Whether the platform names a backlight for the panel: without one its slider takes no touch.
bool ccHasBacklight(bool bottom) {
    static const bool sBot = !nanoseam::controlcenter::backlightName(true).empty();
    static const bool sTop = !nanoseam::controlcenter::backlightName(false).empty();
    return bottom ? sBot : sTop;
}
const char* ccBlMax(bool bottom) {
    static std::string sBot, sTop; static bool r = false;
    if (!r) {
        sBot = std::string("/sys/class/backlight/") + nanoseam::controlcenter::backlightName(true) + "/max_brightness";
        sTop = std::string("/sys/class/backlight/") + nanoseam::controlcenter::backlightName(false) + "/max_brightness";
        r = true;
    }
    return bottom ? sBot.c_str() : sTop.c_str();
}

void ccReadCpu() {
    int mx = 0;
    for (int c = 0; c < 8; c++) {
        char p[96];
        snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", c);
        int khz = readIntFile(p, 0);
        if (khz > mx) mx = khz;
    }
    if (mx > 0) sCc.cpuMhz = mx / 1000;
    int maxk = readIntFile("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", 2160000);
    if (maxk > 0) sCc.cpuMaxMhz = maxk / 1000;
    FILE* f = fopen("/proc/stat", "r");
    if (f) {
        char line[256];
        if (fgets(line, sizeof(line), f)) {
            unsigned long long u = 0, n = 0, s = 0, idle = 0, io = 0, irq = 0, sirq = 0, st = 0;
            int got = sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                             &u, &n, &s, &idle, &io, &irq, &sirq, &st);
            if (got >= 4) {
                unsigned long long tot = u + n + s + idle + io + irq + sirq + st;
                unsigned long long idl = idle + io;
                if (sCc.prevTotal && tot > sCc.prevTotal) {
                    sCc.cpuPct = nanocc::busyPct(tot - sCc.prevTotal,
                                                 idl > sCc.prevIdle ? idl - sCc.prevIdle : 0);
                }
                sCc.prevTotal = tot;
                sCc.prevIdle = idl;
            }
        }
        fclose(f);
    }
}

// The GPU's clock against its hardware ceiling, and its load (DeviceInfo: the firmware's RK3566
// devfreq node, Linux's from device.json's gpu block). A value the platform could not read leaves
// the gauge as it was.
void ccReadGpu() {
    const nanoseam::deviceinfo::GpuReading g = nanoseam::deviceinfo::readGpu();
    if (g.curHz > 0) sCc.gpuMhz = (int)(g.curHz / 1000000);
    if (g.hwMaxHz > 0) sCc.gpuMaxMhz = (int)(g.hwMaxHz / 1000000);
    if (g.loadPct >= 0) sCc.gpuPct = g.loadPct > 100 ? 100 : g.loadPct;
}

void ccReadRam() {
    FILE* f = fopen("/proc/meminfo", "r");
    if (!f) return;
    char line[128];
    long total = 0, avail = 0;
    while (fgets(line, sizeof(line), f)) {
        long v;
        if (sscanf(line, "MemTotal: %ld kB", &v) == 1) total = v;
        else if (sscanf(line, "MemAvailable: %ld kB", &v) == 1) avail = v;
    }
    fclose(f);
    if (total > 0) { sCc.ramTotalMb = (int)(total / 1024); sCc.ramUsedMb = (int)((total - avail) / 1024); }
}

// The battery's charge, watts and charging state (DeviceInfo: the firmware's battery node, Linux's
// battery supply as its Power reads it). A charge or status the platform could not read is kept.
void ccReadBattery() {
    const nanoseam::deviceinfo::BatteryReading b = nanoseam::deviceinfo::readBattery();
    if (b.percent >= 0) sCc.battPct = b.percent;
    const long long uv = b.microvolts, ua = b.microamps;
    sCc.watts = (float)(((double)uv / 1e6) * ((double)(ua < 0 ? -ua : ua) / 1e6));
    if (b.statusKnown) sCc.charging = b.charging;
}

void ccReadBrightness() {
    sCc.briTop    = readIntFile(ccBlBri(false), sCc.briTop);
    sCc.briTopMax = readIntFile(ccBlMax(false), 255);
    sCc.briBot    = readIntFile(ccBlBri(true),  sCc.briBot);
    sCc.briBotMax = readIntFile(ccBlMax(true),  255);
}

// Runs on the detached worker thread. Writes ONLY the staging fields (sVol*); the render thread
// publishes them to the live volCur/volMin/volMax under its slider guard.
void ccReadVolume() {
    // The platform's media volume (the firmware's media_session; Linux's session level). On a miss
    // keep the previous staging values so the slider never snaps.
    nanoseam::controlcenter::Volume v;
    if (nanoseam::controlcenter::readVolume(&v)) {
        sCc.sVolCur = v.cur;
        sCc.sVolMin = v.min;
        sCc.sVolMax = v.max;
    }
    // Multi-volume (per-display media volume): display 0 = bottom screen, display 2 = top screen,
    // in STREAM_MUSIC's range; STREAM_MUSIC (sVolCur, read above) already equals max(per-display) = the
    // master. Where the platform keeps no level per panel, both follow the master.
    int bot = sCc.sVolCur, top = sCc.sVolCur;
    const bool mv = nanoseam::controlcenter::readPanelVolumes(sCc.sVolCur, sCc.sVolMax, &bot, &top);
    sCc.sMultiVol = mv;
    sCc.sVolBot = mv ? bot : sCc.sVolCur;
    sCc.sVolTop = mv ? top : sCc.sVolCur;
}

void ccReadClock() {
    time_t t = time(nullptr);
    struct tm lt;
    if (localtime_r(&t, &lt)) { sCc.hh = lt.tm_hour; sCc.mm = lt.tm_min; }
}

// Wi-Fi enabled state: the platform's global wifi_on (the firmware's `settings get global wifi_on`;
// Linux's Wi-Fi switch, persist.thimsy.wifi.enabled, S-3/cc). Runs on the detached worker thread;
// writes only staging. Nothing read (no value) keeps the last state.
void ccReadWifi() {
    sCc.sWifiReadMs = nowMs();
    const std::string v = readSettingValue(SettingSource::kGlobal, "wifi_on", "");
    if (!v.empty()) sCc.sWifiOn = (atoi(v.c_str()) != 0);
}

// The Wi-Fi tile's taps (CU-DEVINFO-7). Each tap stores the wanted state and starts a short thread;
// the threads take sWifiMu one at a time and each applies the LATEST wanted state, so two quick taps
// can never leave the radio in the first tap's state. While a tap is being applied (sWifiPending > 0)
// and for kWifiSettleMs after, the tile keeps the tapped state: only a wifi_on read that STARTED after
// sWifiHoldUntilMs is published, so a read from before the radio turned cannot flip the tile back.
constexpr int64_t kWifiSettleMs = 2500;
std::mutex sWifiMu;
std::atomic<int> sWifiWant{0};
std::atomic<int> sWifiPending{0};
std::atomic<int64_t> sWifiHoldUntilMs{0};

// The apps' starts and stops, off the render thread, one after another in the order they were asked
// for: Close App pressed while the app still starts is not overtaken by that start.
std::mutex sAppsMu;
std::deque<std::function<void()>> sAppsJobs;
bool sAppsBusy = false;
void ccAppsRun(std::function<void()> job) {
    std::lock_guard<std::mutex> lk(sAppsMu);
    sAppsJobs.push_back(std::move(job));
    if (sAppsBusy) return;
    sAppsBusy = true;
    std::thread([] {
        for (;;) {
            std::function<void()> next;
            {
                std::lock_guard<std::mutex> hold(sAppsMu);
                if (sAppsJobs.empty()) { sAppsBusy = false; return; }
                next = std::move(sAppsJobs.front());
                sAppsJobs.pop_front();
            }
            next();
        }
    }).detach();
}
bool ccAppsWaiting() {
    std::lock_guard<std::mutex> lk(sAppsMu);
    return !sAppsJobs.empty();
}

// The exit watcher's answer and the launch it belongs to change together (mCcBottomGen, the streak and
// the gone flag): an answer about the app before never counts for the next one.
std::mutex sBottomMu;

} // namespace

void NanoMenu::pollControlCenterStats() {
    int64_t t = nowMs();
    if (sCc.primed && t - sCc.lastPollMs < 500) return;
    sCc.lastPollMs = t;
    ccReadCpu();          // cpu% + freq (fast-moving) - kept at 500ms
    ccReadGpu();          // gpu% + freq (fast-moving) - kept at 500ms
    ccReadClock();        // trivial
    // Slow-moving values shown as integers / one decimal (temps, battery, watts, RAM, brightness):
    // a 1s cadence is pixel-identical to 500ms and halves the sysfs I/O (the firmware's thermal
    // type-scan alone fopens ~24 files per read; Linux finds its zones once). Brightness slider fills
    // still track a live drag because ccApplySlider writes sCc.briTop/briBot directly; this 1s re-read
    // only catches an externally-changed backlight.
    if (!sCc.primed || t - sCc.lastSlowMs >= 1000) {
        sCc.socTempC = nanoseam::deviceinfo::socTempC();
        sCc.gpuTempC = nanoseam::deviceinfo::gpuTempC();
        ccReadRam();
        ccReadBattery();
        ccReadBrightness();
        sCc.lastSlowMs = t;
    }
    // Volume + Wi-Fi popen a shell + binder round-trip (tens to ~150ms). Run them on a DETACHED
    // worker so they never stall the render thread; the worker writes only the staging fields and we
    // publish below. Skipped while a slider is held so a live volume drag is never overwritten. The
    // volBusy guard prevents overlapping workers if a read ever outlasts the 2s interval.
    // Require the previous worker's result to be consumed (volFresh == false) before spawning a new
    // one, so the publish below never reads sVol* while a fresh worker is writing them. Combined with
    // volBusy (test-and-set, render-thread-only) this keeps exactly one producer's staging live at a
    // time, so there is no data race on the non-atomic staging ints. The volBusy.exchange is the last
    // term so it only runs (and only latches) when a spawn will actually happen.
    if ((!sCc.primed || t - sCc.lastVolMs > 2000) && mCcHeldSlider < 0 &&
        !sCc.volFresh.load(std::memory_order_acquire) && !sCc.volBusy.exchange(true)) {
        std::thread([]{
            ccReadVolume();     // popen off the render thread -> sVol*
            ccReadWifi();       // popen off the render thread -> sWifiOn
            sCc.volFresh.store(true, std::memory_order_release);
            sCc.volBusy.store(false, std::memory_order_release);
        }).detach();
        sCc.lastVolMs = t;
    }
    // Publish staging -> live on the render thread (the sole writer of the live fields). Volume only
    // when no slider is held, so a live drag is never clobbered; Wi-Fi unless a tap holds the tile (the
    // Wi-Fi tap's hold, above). The release/acquire on volFresh orders the staging ints.
    if (sCc.volFresh.exchange(false, std::memory_order_acquire)) {
        if (mCcHeldSlider < 0) {
            sCc.volCur = sCc.sVolCur; sCc.volMin = sCc.sVolMin; sCc.volMax = sCc.sVolMax;
            sCc.volTop = sCc.sVolTop; sCc.volBot = sCc.sVolBot;
        }
        sCc.multiVol = sCc.sMultiVol;   // safe to publish anytime (only gates draw + hit-test)
        // Wi-Fi only once no tap is being applied and the read started after the tap's hold.
        if (sWifiPending.load(std::memory_order_acquire) == 0 &&
            sCc.sWifiReadMs >= sWifiHoldUntilMs.load(std::memory_order_acquire))
            sCc.wifiOn = sCc.sWifiOn;
    }
    sCc.primed = true;
}

// ---------------------------------------------------------------------------
// Control tiles: shared geometry (design space) + definitions + live on-state, used by
// BOTH the render and the touch hit-test so a tap always matches what is drawn.
// ---------------------------------------------------------------------------
namespace {
// Byte length of the UTF-8 sequence at p (stops at a NUL), so letter-spaced headers
// step whole characters of translated text.
inline int ccUtf8Len(const char* p) {
    const unsigned char b = (unsigned char)*p;
    int n = (b >= 0xF0) ? 4 : (b >= 0xE0) ? 3 : (b >= 0xC0) ? 2 : 1;
    for (int i = 1; i < n; i++) if (!p[i]) return i;
    return n;
}
constexpr float CC_TX0 = 180, CC_TY0 = 58, CC_TW = 106, CC_TH = 70, CC_GX = 114, CC_GY = 82;
inline void ccTileXY(int i, float& x, float& y) { x = CC_TX0 + (i % 4) * CC_GX; y = CC_TY0 + (i / 4) * CC_GY; }
enum { A_SLEEP, A_PERF, A_SPLITBRI, A_SHADER, A_EQ, A_MOUSE, A_SHOT, A_WIFI };
// renderCcPass mask bits: STATIC layers are baked into the cache, DYNAMIC layers redraw over it each frame.
enum { CC_PASS_STATIC = 1, CC_PASS_DYNAMIC = 2 };
struct CcTileDef { const char* label; int act; };
const CcTileDef CC_TILE[8] = {
    { "Sleep Screen", A_SLEEP },  { "Performance", A_PERF },   { "Split Bright", A_SPLITBRI }, { "Shader", A_SHADER },
    { "Gamma EQ",     A_EQ },      { "Mouse",       A_MOUSE },  { "Screenshot",   A_SHOT },     { "Wi-Fi", A_WIFI },
};
// live on-state / mode of a tile action. 0 = off/inactive; 1 = on (or perf=powersave); 2 = perf=max.
int ccActState(int act, bool sleeping) {
    char v[PROPERTY_VALUE_MAX] = {};
    switch (act) {
        case A_SLEEP:    return sleeping ? 1 : 0;
        case A_PERF:     property_get("persist.gammaos.performance_mode", v, "stock");
                         if (!strcmp(v, "powersave")) return 1;
                         if (!strcmp(v, "max"))       return 2;
                         return 0;
        // Settings stores true or false here, the menus 1 or 0.
        case A_SPLITBRI: return property_get_bool("persist.gammaos.multidisplay.split_brightness", false) ? 1 : 0;
        case A_SHADER:   return property_get_bool("persist.gammaos.shader.enable", false) ? 1 : 0;
        case A_EQ:       return property_get_int32("persist.sys.gammaeq.enable", 0) ? 1 : 0;
        case A_MOUSE:    return property_get_int32("sys.gammaos.gamepad.mouse_active", 0) ? 1 : 0;
        case A_WIFI:     return sCc.wifiOn ? 1 : 0;
        default:         return 0;
    }
}
// Whether a tile is shown. The Performance tile picks the CPU and GPU profile, so it shows only where
// the platform has the profiles (Cap::CpuProfiles, S-4; CU-DEVINFO): always on the firmware, on Linux
// once the family hook offers perf-max. The Mouse tile turns Mouse Mode on, so it shows only where
// something answers the switch (Cap::MouseMode): gammapad on the firmware, thimsy-padd's marker on
// Linux (PADD-MOUSE; CU-PADD-MOUSE-1). Shader and Gamma EQ show where the platform has them, as their
// rows in Settings do, and Split Bright where the platform keeps the setting. A hidden tile leaves its
// slot empty and takes no tap. The answer reads no file or key and does not change while the Control
// Center runs, so the static cache needs no stamp for it; but for Wi-Fi, shown where the device has it
// (Cap::Wifi), which a USB stick brings and takes: ccStaticSignature stamps it.
bool ccTileShown(int act) {
    if (act == A_PERF)  return nanoplat::get().has(nanoplat::Cap::CpuProfiles);
    if (act == A_MOUSE) return nanoplat::get().has(nanoplat::Cap::MouseMode);
    if (act == A_SHOT)  return nanoseam::controlcenter::canScreenshot();
    if (act == A_SHADER) return nanoplat::get().has(nanoplat::Cap::GlobalShaders);
    if (act == A_EQ)    return nanoplat::get().has(nanoplat::Cap::SpeakerEq);
    if (act == A_WIFI)  return nanoplat::get().has(nanoplat::Cap::Wifi);
    if (act == A_SPLITBRI)
        return nanoplat::get().settings->supports(nanoplat::SettingSource::kProp,
                                                  "persist.gammaos.multidisplay.split_brightness");
    return true;
}
} // namespace

// ---------------------------------------------------------------------------
// Dashboard draw. Design space 640x480, scaled uniformly + centred to the panel.
// Flat low-cost style: solid cards, single-pass numerals + ring gauges, no glow passes.
// ---------------------------------------------------------------------------
// Draws the dashboard for a given pass mask: CC_PASS_STATIC bakes the frame-invariant layers (into the
// static cache), CC_PASS_DYNAMIC redraws only the live elements over the composited cache, and both bits
// together is the legacy all-immediate render. Each element is drawn exactly once and in the same screen
// position in every pass, so cached-static + dynamic-overlay is byte-identical to the immediate path.
void NanoMenu::renderCcPass(int pass) {
    const bool st = (pass & CC_PASS_STATIC)  != 0;   // static layers (baked into mCcStaticTex)
    const bool dy = (pass & CC_PASS_DYNAMIC) != 0;   // dynamic layers (redrawn each frame over the cache)
    const float DW = 640.0f, DH = 480.0f;
    const float u  = fminf((float)mWidth / DW, (float)mHeight / DH);
    const float ox = ((float)mWidth  - DW * u) * 0.5f;
    const float oy = ((float)mHeight - DH * u) * 0.5f;
    auto X  = [&](float x){ return ox + x * u + mCcPassXoff; };   // mCcPassXoff = page-slide translation
    auto Y  = [&](float y){ return oy + y * u; };
    auto S  = [&](float s){ return s * u; };
    auto TS = [&](float px){ return (px * u) / (float)FONT_CHAR_H; };

    setUiBlend();

    // ---- background: flat dark fill (deep blue-black). No glow band: keep GPU fill to a minimum. ----
    if (st) drawQuad(0, 0, (float)mWidth, (float)mHeight, 0.015f, 0.017f, 0.028f, 1.0f);

    // Batch every flat-solid primitive (disc fans, ring arcs, procedural icons, clock, gauge arcs) into
    // a few glDrawArrays instead of ~1500 individual ones. drawRoundedRect/drawText self-flush the batch
    // first so painter z-order is byte-identical to the immediate path. Closed by endSolidBatch() below.
    beginSolidBatch();

    // ---- text helpers ----
    auto textL = [&](const char* s, float x, float topY, float px, float r, float g, float b, float a){
        drawText(s, X(x), Y(topY), TS(px), r, g, b, a);
    };
    auto textC = [&](const char* s, float cx, float topY, float px, float r, float g, float b, float a){
        float sc = TS(px); drawText(s, X(cx) - measureText(s, sc) * 0.5f, Y(topY), sc, r, g, b, a);
    };
    auto textR = [&](const char* s, float rightX, float topY, float px, float r, float g, float b, float a){
        float sc = TS(px); drawText(s, X(rightX) - measureText(s, sc), Y(topY), sc, r, g, b, a);
    };
    // Bright flat numeral (centred / left). No drawTextGlow: the 15-tap glow was by far the heaviest
    // GPU cost on this panel, so the big readouts are drawn as a single near-white pass instead.
    auto numC = [&](const char* s, float cx, float topY, float px){
        float sc = TS(px);
        float w  = measureText(s, sc);
        drawText(s, X(cx) - w * 0.5f, Y(topY), sc, 0.95f, 0.97f, 1.0f, 1.0f);
    };
    auto numL = [&](const char* s, float x, float topY, float px){
        drawText(s, X(x), Y(topY), TS(px), 0.95f, 0.97f, 1.0f, 1.0f);
    };
    // section header: tiny dim letter-spaced caps
    auto header = [&](const char* s, float x, float topY){ ccHeader(s, X(x), Y(topY), TS(11.0f), S(2.2f)); };

    // ---- card: single flat rounded body. The thin top-edge highlight pass was dropped to halve
    // ---- the rounded-rect (SDF) draws per card and keep GPU load minimal. ----
    auto card = [&](float x, float y, float w, float h){
        drawRoundedRect(X(x), Y(y), S(w), S(h), S(13.0f), 0.075f, 0.082f, 0.11f, 0.94f);
    };

    // ---- filled disc (triangle fan) ----
    auto disc = [&](float cxD, float cyD, float rD, float r, float g, float b, float a){
        const int N = 28; float px = cxD + rD, py = cyD;
        for (int i = 1; i <= N; i++) {
            float ang = (float)i / N * 2.0f * (float)M_PI;
            float nx = cxD + rD * cosf(ang), ny = cyD + rD * sinf(ang);
            drawTriangle(cxD, cyD, px, py, nx, ny, r, g, b, a); px = nx; py = ny;
        }
    };
    // ---- ring arc (rounded feel): from angle a0, sweep, between rI..rO ----
    auto ringArc = [&](float CX, float CY, float rI, float rO, float a0, float a1,
                       float r, float g, float b, float a){
        int n = 56; float span = a1 - a0; if (span <= 0) return;
        int segs = (int)fmaxf(2.0f, n * (span / (2.0f * (float)M_PI)));
        for (int i = 0; i < segs; i++) {
            float t0 = a0 + span * (float)i / segs, t1 = a0 + span * (float)(i + 1) / segs;
            float c0 = cosf(t0), s0 = sinf(t0), c1 = cosf(t1), s1 = sinf(t1);
            float ox0 = CX + c0 * rO, oy0 = CY + s0 * rO, ix0 = CX + c0 * rI, iy0 = CY + s0 * rI;
            float ox1 = CX + c1 * rO, oy1 = CY + s1 * rO, ix1 = CX + c1 * rI, iy1 = CY + s1 * rI;
            drawTriangle(ox0, oy0, ix0, iy0, ox1, oy1, r, g, b, a);
            drawTriangle(ix0, iy0, ix1, iy1, ox1, oy1, r, g, b, a);
        }
    };

    // ---- procedural monochrome icons (drawn in device px around cx,cy, radius r) ----
    auto icoSpeaker = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        // cone: small box + triangle
        drawQuad(CX - rr*0.75f, CY - rr*0.35f, rr*0.4f, rr*0.7f, R, G, B, A);
        drawTriangle(CX - rr*0.35f, CY - rr*0.7f, CX - rr*0.35f, CY + rr*0.7f, CX + rr*0.15f, CY, R, G, B, A);
        drawTriangle(CX - rr*0.35f, CY - rr*0.7f, CX + rr*0.15f, CY, CX + rr*0.15f, CY - rr*0.9f, R, G, B, A);
        drawTriangle(CX - rr*0.35f, CY + rr*0.7f, CX + rr*0.15f, CY, CX + rr*0.15f, CY + rr*0.9f, R, G, B, A);
        // two sound waves (arcs)
        ringArc(CX - rr*0.35f, CY, rr*0.55f, rr*0.68f, -0.7f, 0.7f, R, G, B, A);
        ringArc(CX - rr*0.35f, CY, rr*0.9f,  rr*1.03f, -0.6f, 0.6f, R, G, B, A*0.85f);
    };
    auto icoSun = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        disc(CX, CY, rr*0.5f, R, G, B, A);
        for (int k = 0; k < 8; k++) {
            float a = k / 8.0f * 2.0f * (float)M_PI;
            float ix = CX + cosf(a)*rr*0.72f, iy = CY + sinf(a)*rr*0.72f;
            float ox = CX + cosf(a)*rr*1.0f,  oy = CY + sinf(a)*rr*1.0f;
            float nx = -sinf(a)*S(1.4f), ny = cosf(a)*S(1.4f);
            drawTriangle(ix+nx, iy+ny, ix-nx, iy-ny, ox, oy, R, G, B, A);
        }
    };
    auto icoBroom = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        // handle
        drawTriangle(CX+rr*0.5f, CY-rr, CX+rr*0.7f, CY-rr, CX-rr*0.2f, CY+rr*0.2f, R,G,B,A);
        drawTriangle(CX+rr*0.7f, CY-rr, CX-rr*0.0f, CY+rr*0.2f, CX-rr*0.2f, CY+rr*0.2f, R,G,B,A);
        // bristles (fan of thin triangles)
        for (int k = 0; k < 5; k++) {
            float t = (k - 2) * 0.16f;
            float bx = CX - rr*0.1f + t*rr*0.9f, by = CY + rr*0.9f;
            drawTriangle(CX-rr*0.25f, CY+rr*0.15f, bx-S(1.3f), by, bx+S(1.3f), by, R,G,B,A);
        }
    };
    auto icoMoon = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        disc(CX, CY, rr*0.85f, R, G, B, A);
        disc(CX + rr*0.42f, CY - rr*0.28f, rr*0.72f, 0.075f, 0.082f, 0.11f, 1.0f);   // bite (card colour)
    };
    auto icoCamera = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        drawRoundedRect(CX - rr*0.95f, CY - rr*0.55f, rr*1.9f, rr*1.25f, rr*0.28f, R, G, B, A);
        drawQuad(CX - rr*0.35f, CY - rr*0.8f, rr*0.7f, rr*0.3f, R, G, B, A);   // hump
        disc(CX, CY + rr*0.05f, rr*0.42f, 0.075f, 0.082f, 0.11f, 1.0f);        // lens hole
        disc(CX, CY + rr*0.05f, rr*0.26f, R, G, B, A);
    };
    auto icoWifi = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy + r*0.5f), rr = S(r);
        ringArc(CX, CY, rr*1.15f, rr*1.35f, -2.36f, -0.78f, R, G, B, A);
        ringArc(CX, CY, rr*0.7f,  rr*0.9f,  -2.2f,  -0.94f, R, G, B, A);
        disc(CX, CY, rr*0.22f, R, G, B, A);
    };
    auto icoThermo = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        drawRoundedRect(CX - rr*0.22f, CY - rr, rr*0.44f, rr*1.6f, rr*0.22f, R, G, B, A);
        disc(CX, CY + rr*0.75f, rr*0.5f, R, G, B, A);
    };
    // performance: a speedometer/tachometer dial with a needle swept up-right (revs pinned).
    auto icoGauge = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy + r*0.30f), rr = S(r);
        ringArc(CX, CY, rr*0.74f, rr*0.98f, (float)M_PI*0.75f, (float)M_PI*2.25f, R, G, B, A);  // dial (top ~270deg)
        float na = (float)M_PI * 1.66f;                                                          // needle up-right
        float nx = cosf(na), ny = sinf(na);
        float tx = CX + nx*rr*0.86f, ty = CY + ny*rr*0.86f;
        float pnx = -ny*S(1.7f), pny = nx*S(1.7f);
        drawTriangle(CX+pnx, CY+pny, CX-pnx, CY-pny, tx, ty, R, G, B, A);                        // needle
        disc(CX, CY, rr*0.17f, R, G, B, A);                                                      // hub
    };
    // split-brightness: two small screens side by side, one bright, one dim.
    auto icoSplitBri = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        drawRoundedRect(CX - rr*1.0f,  CY - rr*0.7f, rr*0.9f, rr*1.4f, rr*0.2f, R, G, B, A);
        drawRoundedRect(CX + rr*0.1f,  CY - rr*0.7f, rr*0.9f, rr*1.4f, rr*0.2f, R, G, B, A*0.42f);
    };
    // shader: a screen/monitor outline with an inner sparkle.
    auto icoShader = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        drawRoundedRect(CX - rr*1.1f, CY - rr*0.8f, rr*2.2f, rr*1.5f, rr*0.25f, R, G, B, A);
        disc(CX, CY - rr*0.05f, rr*0.55f, 0.075f, 0.082f, 0.11f, 1.0f);
        drawQuad(CX - rr*0.5f, CY + rr*0.75f, rr*1.0f, rr*0.28f, R, G, B, A);   // stand
    };
    // music note (Gamma EQ).
    auto icoMusic = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        disc(CX - rr*0.45f, CY + rr*0.7f, rr*0.45f, R, G, B, A);              // note head
        drawQuad(CX - rr*0.05f, CY - rr*0.9f, rr*0.24f, rr*1.7f, R, G, B, A); // stem
        drawTriangle(CX - rr*0.05f, CY - rr*0.9f, CX + rr*0.7f, CY - rr*0.7f, CX + rr*0.7f, CY - rr*0.2f, R, G, B, A); // flag
        drawTriangle(CX - rr*0.05f, CY - rr*0.9f, CX + rr*0.7f, CY - rr*0.2f, CX - rr*0.05f, CY - rr*0.35f, R, G, B, A);
    };
    // Mouse: a pointer arrow (the classic tilted cursor) with a short tail.
    auto icoMouse = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r);
        // arrow head: tip top-left, two wings
        float tx = CX - rr*0.55f, ty = CY - rr*0.85f;
        drawTriangle(tx, ty, tx, ty + rr*1.35f, tx + rr*0.42f, ty + rr*1.0f, R, G, B, A);
        drawTriangle(tx, ty, tx + rr*0.42f, ty + rr*1.0f, tx + rr*1.05f, ty + rr*0.95f, R, G, B, A);
        // tail
        float bx = tx + rr*0.42f, by = ty + rr*1.0f, ex = bx + rr*0.35f, ey = by + rr*0.7f, t = S(1.6f);
        float dx = ex - bx, dy2 = ey - by, len = sqrtf(dx*dx + dy2*dy2);
        if (len > 1e-3f) {
            float nx = -dy2 / len * t, ny = dx / len * t;
            drawTriangle(bx+nx, by+ny, bx-nx, by-ny, ex-nx, ey-ny, R, G, B, A);
            drawTriangle(bx+nx, by+ny, ex-nx, ey-ny, ex+nx, ey+ny, R, G, B, A);
        }
    };
    // close: an X of two thick diagonal bars (the "Close App" tile while a bottom app runs).
    auto icoClose = [&](float cx, float cy, float r, float R, float G, float B, float A){
        float CX = X(cx), CY = Y(cy), rr = S(r)*0.82f, t = S(2.2f);
        const float ends[2][4] = {
            { CX - rr, CY - rr, CX + rr, CY + rr },   // top-left -> bottom-right
            { CX + rr, CY - rr, CX - rr, CY + rr },   // top-right -> bottom-left
        };
        for (int k = 0; k < 2; k++) {
            float ax = ends[k][0], ay = ends[k][1], bx = ends[k][2], by = ends[k][3];
            float dx = bx - ax, dy2 = by - ay, len = sqrtf(dx*dx + dy2*dy2);
            if (len < 1e-3f) continue;
            float nx = -dy2 / len * t, ny = dx / len * t;   // perpendicular half-thickness
            drawTriangle(ax+nx, ay+ny, ax-nx, ay-ny, bx-nx, by-ny, R, G, B, A);
            drawTriangle(ax+nx, ay+ny, bx-nx, by-ny, bx+nx, by+ny, R, G, B, A);
        }
    };

    char buf[80];

    // ==== STATUS BAR ====================================================
    if (st) header("CONTROL CENTER", 10, 8);
    if (dy) {
        snprintf(buf, sizeof(buf), "%02d:%02d", sCc.hh, sCc.mm);
        textR(buf, 632, 6, 15.0f, 0.92f, 0.94f, 1.0f, 1.0f);
        snprintf(buf, sizeof(buf), "%s  %d%%  %.1fW", trDyn(sCc.charging ? "CHG" : "BAT"), sCc.battPct, sCc.watts);
        textR(buf, 570, 8, 12.0f, 0.6f, 0.66f, 0.8f, 1.0f);
    }

    // ==== LEFT: two vertical brightness sliders (Top screen, Bottom screen). Volume moved to the
    //      per-screen VOLUME card (bottom-left) where the clock used to be. ====
    if (st) card(8, 30, 150, 202);
    {
        if (st) header("BRIGHTNESS", 22, 40);
        float sy = 66, sh = 120, sw = 20;
        float px[2] = { 50, 100 };
        float frac[2] = {
            sCc.briTopMax > 0 ? (float)sCc.briTop / sCc.briTopMax : 0,
            sCc.briBotMax > 0 ? (float)sCc.briBot / sCc.briBotMax : 0,
        };
        for (int i = 0; i < 2; i++) {
            float x = px[i] - sw*0.5f;
            if (st) drawRoundedRect(X(x), Y(sy), S(sw), S(sh), S(sw*0.5f), 0.16f, 0.17f, 0.21f, 1.0f);  // track
            if (dy) {
                if (frac[i] > 1.0f) frac[i] = 1.0f;
                float fh = sh * frac[i]; if (fh < sw) fh = (frac[i] > 0.01f) ? sw : 0;
                if (fh > 0) drawRoundedRect(X(x), Y(sy + sh - fh), S(sw), S(fh), S(sw*0.5f), 0.85f, 0.90f, 1.0f, 1.0f);
            }
        }
        // icons + labels under each (big sun = top screen, small sun = bottom screen)
        if (st) {
            icoSun(px[0], 200, 8, 0.7f, 0.75f, 0.85f, 1.0f);
            icoSun(px[1], 200, 6.5f, 0.55f, 0.6f, 0.72f, 1.0f);
            textC(trDyn("TOP"), px[0], 216, 10.0f, 0.6f, 0.66f, 0.8f, 1.0f);
            textC(trDyn("BTM"), px[1], 216, 10.0f, 0.55f, 0.6f, 0.72f, 1.0f);
        }
    }

    // ==== TOP-RIGHT: control tiles (2x4). All static (state-dependent -> in the cache signature). ====
    if (st) card(166, 30, 466, 202);
    if (st) {
        header("CONTROLS", 180, 40);
        // The Screenshot tile becomes a "Close App" button (red, X icon) while a grid-launched bottom app
        // runs. Folded into the static-cache signature (ccStaticSignature stamps tile[6]) so the baked layer
        // refreshes when the bottom-app state changes.
        bool closeTile = !mCcBottomApp.empty();
        for (int i = 0; i < 8; i++) {
            const CcTileDef& t = CC_TILE[i];
            if (!ccTileShown(t.act)) continue;
            int st = ccActState(t.act, mCcSleeping);   // 0 off, 1 on / perf=powersave, 2 perf=max
            bool isClose = (t.act == A_SHOT && closeTile);
            bool on = st > 0 || isClose;
            float x, y; ccTileXY(i, x, y);
            float bgR = on ? 0.34f : 0.11f, bgG = on ? 0.16f : 0.12f, bgB = on ? 0.52f : 0.155f;
            if (isClose) { bgR = 0.52f; bgG = 0.16f; bgB = 0.18f; }   // destructive red
            drawRoundedRect(X(x), Y(y), S(CC_TW), S(CC_TH), S(11.0f), bgR, bgG, bgB, 1.0f);
            float icx = x + CC_TW*0.5f, icy = y + 24;
            float ir = on ? 0.99f : 0.82f, ig = on ? 0.92f : 0.86f, ib = on ? 1.0f : 0.94f;
            if (isClose) { ir = 1.0f; ig = 0.86f; ib = 0.86f; }
            switch (t.act) {
                case A_SLEEP:    icoMoon(icx, icy, 10, ir,ig,ib,1); break;
                case A_PERF:     icoGauge(icx, icy, 11, ir,ig,ib,1); break;
                case A_SPLITBRI: icoSplitBri(icx, icy, 10, ir,ig,ib,1); break;
                case A_SHADER:   icoShader(icx, icy, 9,  ir,ig,ib,1); break;
                case A_EQ:       icoMusic(icx, icy, 11, ir,ig,ib,1); break;
                case A_MOUSE:    icoMouse(icx, icy, 11, ir,ig,ib,1); break;
                case A_SHOT:     if (isClose) icoClose(icx, icy, 11, ir,ig,ib,1);
                                 else         icoCamera(icx, icy, 11, ir,ig,ib,1); break;
                case A_WIFI:     icoWifi(icx, icy, 10, ir,ig,ib,1); break;
            }
            // Performance shows its mode name; the Screenshot tile shows "Close App" while a bottom app runs.
            const char* lbl = t.label;
            if (t.act == A_PERF)   lbl = (st == 2) ? "Max" : (st == 1) ? "Powersave" : "Stock";
            else if (isClose)      lbl = "Close App";
            textC(trDyn(lbl), icx, y + CC_TH - 20, 11.0f, 0.82f, 0.85f, 0.92f, 1.0f);
        }
    }

    // ==== BOTTOM-LEFT: per-screen VOLUME (Master / Top screen / Bottom screen) - replaces the clock ====
    // Master = STREAM_MUSIC (= max of the per-display values when multi-volume is on). Top = display 2,
    // Bottom = display 0. When multi-volume is off, only Master acts and Top/Bottom show dimmed + inert.
    if (st) card(8, 240, 210, 200);
    {
        if (st) header("VOLUME", 22, 254);
        const bool mv = sCc.multiVol;
        const float sy = 282, sh = 100, sw = 22;
        const float px[3] = { 48, 113, 178 };
        int vmin = sCc.volMin, vmax = sCc.volMax > sCc.volMin ? sCc.volMax : 15;
        float rng = (float)(vmax - vmin); if (rng < 1) rng = 1;
        int master = mv ? (sCc.volTop > sCc.volBot ? sCc.volTop : sCc.volBot) : sCc.volCur;
        int vals[3] = { master, sCc.volTop, sCc.volBot };
        for (int i = 0; i < 3; i++) {
            float x = px[i] - sw*0.5f;
            if (st) drawRoundedRect(X(x), Y(sy), S(sw), S(sh), S(sw*0.5f), 0.16f, 0.17f, 0.21f, 1.0f);  // track
            if (dy) {
                bool active = (i == 0) || mv;                    // Top/Bottom inert without multi-volume
                float frac = (float)(vals[i] - vmin) / rng; if (frac < 0) frac = 0; if (frac > 1) frac = 1;
                float fh = sh * frac; if (fh < sw) fh = (frac > 0.01f) ? sw : 0;
                float fr = active ? 0.85f : 0.28f, fg = active ? 0.90f : 0.30f, fb = active ? 1.0f : 0.36f;
                if (fh > 0) drawRoundedRect(X(x), Y(sy + sh - fh), S(sw), S(fh), S(sw*0.5f), fr, fg, fb, 1.0f);
            }
        }
        // speaker icons + labels (static, neutral; the dimmed fill conveys the inert Top/Bottom state)
        if (st) {
            icoSpeaker(px[0], 392, 9,   0.7f, 0.75f, 0.85f, 1.0f);
            icoSpeaker(px[1], 392, 7.5f, 0.7f, 0.75f, 0.85f, 1.0f);
            icoSpeaker(px[2], 392, 7.5f, 0.7f, 0.75f, 0.85f, 1.0f);
            textC(trDyn("ALL"), px[0], 410, 10.0f, 0.6f, 0.66f, 0.8f, 1.0f);
            textC(trDyn("TOP"), px[1], 410, 10.0f, 0.6f, 0.66f, 0.8f, 1.0f);
            textC(trDyn("BTM"), px[2], 410, 10.0f, 0.6f, 0.66f, 0.8f, 1.0f);
        }
    }

    // ==== BOTTOM-MIDDLE: temps ====
    if (st) card(226, 240, 132, 200);
    {
        if (st) header("THERMAL", 240, 254);
        if (st) icoThermo(252, 292, 11, 1.0f, 0.62f, 0.36f, 1.0f);
        if (dy) { snprintf(buf, sizeof(buf), "%d\xC2\xB0", sCc.socTempC); numL(buf, 272, 274, 40.0f); }
        if (st) textL("SoC", 272, 316, 11.0f, 0.55f, 0.6f, 0.7f, 1.0f);
        if (st) icoThermo(252, 384, 11, 0.36f, 0.82f, 1.0f, 1.0f);
        if (dy) { snprintf(buf, sizeof(buf), "%d\xC2\xB0", sCc.gpuTempC); numL(buf, 272, 366, 40.0f); }
        if (st) textL("GPU", 272, 408, 11.0f, 0.55f, 0.6f, 0.7f, 1.0f);
    }

    // ==== BOTTOM-RIGHT: 2x2 ring gauges (CPU / GPU / PWR / RAM) ====
    if (st) card(366, 240, 266, 200);
    {
        if (st) header("PERFORMANCE", 380, 254);
        struct G { float cx, cy; float frac; float r,g,b; const char* big; const char* unit; const char* label; };
        char cpuS[16], gpuS[16], pwrS[16], ramS[16];
        snprintf(cpuS, sizeof(cpuS), "%.2f", sCc.cpuMhz / 1000.0f);
        snprintf(gpuS, sizeof(gpuS), "%d",   sCc.gpuMhz);
        snprintf(pwrS, sizeof(pwrS), "%.1f", sCc.watts);
        snprintf(ramS, sizeof(ramS), "%.1f", sCc.ramUsedMb / 1024.0f);
        float ramFrac = sCc.ramTotalMb > 0 ? (float)sCc.ramUsedMb / sCc.ramTotalMb : 0;
        // The CPU and GPU rings show the number they surround: the current clock against the
        // hardware ceiling (cpuinfo_max_freq, the highest GPU OPP), so a chip at its top clock is
        // a full ring whatever the performance mode caps it to. Utilisation stays in cpuPct /
        // gpuPct for other readers.
        float cpuFrac = sCc.cpuMaxMhz > 0 ? (float)sCc.cpuMhz / sCc.cpuMaxMhz : 0;
        float gpuFrac = sCc.gpuMaxMhz > 0 ? (float)sCc.gpuMhz / sCc.gpuMaxMhz : 0;
        G gs[4] = {
            { 440, 312, cpuFrac,           0.96f,0.2f,0.56f, cpuS, "GHz", "CPU" },
            { 560, 312, gpuFrac,           0.24f,0.82f,0.98f, gpuS, "MHz", "GPU" },
            { 440, 400, sCc.watts/15.0f,   1.0f,0.62f,0.2f,   pwrS, "W",   "PWR" },
            { 560, 400, ramFrac,           0.45f,0.9f,0.42f,  ramS, "GB",  "RAM" },
        };
        for (int i = 0; i < 4; i++) {
            const G& g = gs[i];
            float frac = g.frac < 0 ? 0 : (g.frac > 1 ? 1 : g.frac);
            float CX = X(g.cx), CY = Y(g.cy), rO = S(40.0f), rI = S(30.0f);
            const float start = -(float)M_PI * 0.5f;
            if (st) ringArc(CX, CY, rI, rO, 0.0f, 2.0f*(float)M_PI, 0.16f, 0.17f, 0.21f, 1.0f);       // track
            if (dy && frac > 0.004f)
                ringArc(CX, CY, rI, rO, start, start + 2.0f*(float)M_PI*frac, g.r, g.g, g.b, 1.0f);   // arc (no glow pass)
            if (dy) numC(g.big, g.cx, g.cy - 15, 26.0f);
            if (st) textC(g.unit, g.cx, g.cy + 10, 12.0f, 0.62f, 0.66f, 0.76f, 1.0f);
            // The label sits on the bottom of the ring. In the arc's own colour it vanished once
            // the arc passed the half-way mark (reported), and baked into the static layer it was
            // painted over by the dynamic arc, so it is white and drawn after the arc every frame.
            if (dy) textC(trDyn(g.label), g.cx, g.cy + 30, 13.0f, 0.95f, 0.96f, 0.98f, 1.0f);
        }
    }

    endSolidBatch();   // flush the final batched solids (opened after the background fill above)
}

// Thin pass wrappers. The static bake and the dynamic overlay share the ONE body above so their layout
// can never desync. Poll happens once per frame in renderControlCenterFrame, not here.
void NanoMenu::renderControlCenterUI() { renderCcPass(CC_PASS_STATIC | CC_PASS_DYNAMIC); }  // all-immediate fallback
void NanoMenu::renderCcStatic()        { renderCcPass(CC_PASS_STATIC); }
void NanoMenu::renderCcDynamic()       { renderCcPass(CC_PASS_DYNAMIC); }

// Capture the STATIC-layer cache signature: every runtime input that changes a BAKED pixel (never a live
// number). st = ccActState(act, mCcSleeping) folds mCcSleeping (A_SLEEP), the perf mode (incl. the
// Stock/Powersave/Max label), split_brightness, shader, gammaeq, mouse_active and sCc.wifiOn; plus the clock
// DATE (belt-and-braces; the date is drawn dynamic) and the panel size (drives the layout scale u).
NanoMenu::CcStaticSig NanoMenu::ccStaticSignature() const {
    CcStaticSig s;
    s.w = mWidth;
    s.h = mHeight;
    for (int i = 0; i < 8; i++)
        s.tile[i] = (uint8_t)ccActState(CC_TILE[i].act, mCcSleeping);
    // Wi-Fi's tile (index 7) is left out while the device has no Wi-Fi (ccTileShown).
    if (!ccTileShown(A_WIFI)) s.tile[7] = 3;
    // The A_SHOT tile (index 6) is baked as "Close App" while a grid-launched bottom app runs; give it a
    // distinct signature value so the cache re-bakes when that state flips (ccActState(A_SHOT) is always 0).
    if (!mCcBottomApp.empty()) s.tile[6] = 3;
    time_t t = time(nullptr);
    struct tm lt;
    if (localtime_r(&t, &lt)) { s.wday = lt.tm_wday % 7; s.mday = lt.tm_mday; }
    s.locale = (int)nanoGetLocale();
    s.fontNews = mFontNews;
    return s;
}

// (Re)bake the frame-invariant layers into mCcStaticTex when the signature changes. No-op when current.
// Runs on the already-current secondary EGL context (called from renderControlCenterFrame). On FBO failure
// it frees the cache and returns, so the frame falls back to the all-immediate path (pixel-identical).
// A section header: small dim caps, letter-spaced. Scripts from Hebrew on (right-to-left, joined,
// with combining marks, or CJK) are drawn as one string so the renderer can lay them out.
void NanoMenu::ccHeader(const char* english, float x, float y, float sc, float gap) {
    const char* s = trDyn(english);
    bool spaced = true;
    for (const unsigned char* p = (const unsigned char*)s; *p && spaced; p++)
        if (*p >= 0xD6) spaced = false;   // lead byte of U+0580 and above
    if (!spaced) { drawText(s, x, y, sc, 0.46f, 0.52f, 0.64f, 1.0f); return; }
    for (const char* p = s; *p; ) {
        const int n = ccUtf8Len(p);
        char c[5] = {};
        memcpy(c, p, n); p += n;
        drawText(c, x, y, sc, 0.46f, 0.52f, 0.64f, 1.0f);
        x += measureText(c, sc) + gap;
    }
}

void NanoMenu::ccEnsureStaticCache() {
    CcStaticSig sig = ccStaticSignature();
    if (mCcStaticValid && mCcStaticFbo && mCcStaticTex && mCcStaticSig == sig) return;

    GLint prevFbo = 0;           glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint prevVp[4] = {0,0,0,0}; glGetIntegerv(GL_VIEWPORT, prevVp);

    bool reallocTex = (mCcStaticTex == 0 || mCcStaticSig.w != mWidth || mCcStaticSig.h != mHeight);
    if (mCcStaticTex == 0) glGenTextures(1, &mCcStaticTex);
    glBindTexture(GL_TEXTURE_2D, mCcStaticTex);
    if (reallocTex)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, mWidth, mHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);   // 1:1 texel copy -> exact
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    if (mCcStaticFbo == 0) glGenFramebuffers(1, &mCcStaticFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, mCcStaticFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mCcStaticTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        ALOGW("cc: static cache FBO incomplete - using immediate path");
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
        ccFreeStaticCache();
        return;
    }

    glViewport(0, 0, mWidth, mHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);   // opaque base under the (opaque) background fill
    glClear(GL_COLOR_BUFFER_BIT);
    // Bake the STATIC subset. renderCcStatic() -> renderCcPass() calls setUiBlend() itself, so the static
    // layers draw over the opaque background with the exact same blend as the immediate path -> the baked
    // RGB is identical. FBO alpha is not load-bearing: the per-frame composite blits with blend OFF (a 1:1
    // RGB replace), and the opaque background keeps FBO alpha ~1 regardless.
    renderCcStatic();

    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    mCcStaticSig = sig; mCcStaticValid = true;
    ALOGI("cc: baked static cache tex=%u %dx%d", mCcStaticTex, mWidth, mHeight);
}

// Free the static cache (CC teardown / GPU failure). Caller must have a surface with mContext current.
void NanoMenu::ccFreeStaticCache() {
    if (mCcStaticFbo) { glDeleteFramebuffers(1, &mCcStaticFbo); mCcStaticFbo = 0; }
    if (mCcStaticTex) { glDeleteTextures(1, &mCcStaticTex);     mCcStaticTex = 0; }
    mCcStaticValid = false;
    mCcStaticSig = CcStaticSig{};   // sentinel -> next activation always rebuilds
}

// Load the installed-app list for the launcher page, gated on the framework's apps_generation counter
// (bumped when a package is added/removed, at which point the label + icon caches on disk are refreshed).
void NanoMenu::ccEnsureAppList() {
    static int sLastGen = -1;
    int gen = property_get_int32("sys.gammaos.nano.apps_generation", 0);
    if (!mAppsLoaded || gen != sLastGen) {
        loadInstalledApps();     // fills mAppEntries (pkg + label) from /data/system/packages.list + labels.txt
        sLastGen = gen;
        mCcAppScroll = nanocc::firstAppRow(mCcAppScroll, (int)mAppEntries.size());
    }
}

// An app opens on the bottom panel only where the platform can put one there (Cap::SecondScreenApps:
// the firmware's am start --display; not on Linux yet, CU-DUAL-PANEL-6). Elsewhere there is no
// Applications page, and the screen options follow the dashboard.
bool NanoMenu::ccHasAppsPage() { return nanoplat::get().has(nanoplat::Cap::SecondScreenApps); }

// Page 1: the app-launcher grid. Real app icons (appIconTex: Android's from SystemServer's folder, Linux's
// from the emulator definitions), loaded once per package into the shared mPs3AppIcons cache. Drawn
// immediate (not in the static cache) - it is icons + labels, cheap at 20fps, and only visible on page 1 /
// during a slide. mCcPassXoff (set by the caller) slides the whole page horizontally for the page transition.
void NanoMenu::renderCcApps(bool /*st*/, bool /*dy*/) {
    const float DW = 640.0f, DH = 480.0f;
    const float u  = fminf((float)mWidth / DW, (float)mHeight / DH);
    const float ox = ((float)mWidth  - DW * u) * 0.5f + mCcPassXoff;
    const float oy = ((float)mHeight - DH * u) * 0.5f;
    auto X  = [&](float x){ return ox + x * u; };
    auto Y  = [&](float y){ return oy + y * u; };
    auto S  = [&](float s){ return s * u; };
    auto TS = [&](float px){ return (px * u) / (float)FONT_CHAR_H; };
    auto textC = [&](const char* s, float cx, float topY, float px, float r, float g, float b, float a){
        float sc = TS(px); drawText(s, X(cx) - measureText(s, sc) * 0.5f, Y(topY), sc, r, g, b, a);
    };

    setUiBlend();
    drawQuad(X(0), Y(0), S(DW), S(DH), 0.015f, 0.017f, 0.028f, 1.0f);   // page background (opaque during slide)

    // header (tiny dim letter-spaced caps, matching the dashboard)
    ccHeader("APPLICATIONS", X(10), Y(8), TS(11.0f), S(2.2f));
    if (mCcNotice && nowMs() < mCcNoticeUntilMs) {   // the app tapped last has to wait
        const char* why = trDyn(mCcNotice);
        const float w = measureText(why, TS(12.0f));
        textC(why, DW * 0.5f, 30.0f, w > S(DW - 20.0f) ? 12.0f * S(DW - 20.0f) / w : 12.0f, 1.0f, 0.78f, 0.4f, 1.0f);
    }

    ccEnsureAppList();
    const int   cols = nanocc::kAppCols, visRows = nanocc::kAppRows;
    const float cellW = 128.0f, rowH = 104.0f, iconSz = 56.0f, gridTop = 54.0f;
    int n = (int)mAppEntries.size();
    for (int i = 0; i < n; i++) {
        int col = i % cols, row = i / cols - mCcAppScroll;
        if (row < 0 || row >= visRows) continue;
        float cellX = (float)col * cellW, cellY = gridTop + (float)row * rowH;
        float icx = cellX + cellW * 0.5f;
        // cell body
        drawRoundedRect(X(cellX + 8), Y(cellY + 2), S(cellW - 16), S(rowH - 12), S(12.0f), 0.075f, 0.082f, 0.11f, 0.9f);
        // real APK icon (lazy-loaded + cached)
        const std::string& pkg = mAppEntries[i].packageName;
        const GLuint tex = appIconTex(pkg, /*everyFrame=*/true);
        if (tex) drawIconTex(tex, X(icx - iconSz * 0.5f), Y(cellY + 8), S(iconSz), S(iconSz), 1.0f, 1.0f, 1.0f, 1.0f);
        else     drawRoundedRect(X(icx - iconSz * 0.5f), Y(cellY + 8), S(iconSz), S(iconSz), S(12.0f), 0.2f, 0.22f, 0.28f, 1.0f);
        // An app the platform's list names no icon for never gets one (Android's may still be on its way):
        // the Applications list's own glyph on the tile.
        if (!tex && mAppIconSource.listed)
            drawIconTex(mIconTextures[16], X(icx - iconSz * 0.35f), Y(cellY + 8 + iconSz * 0.15f), S(iconSz * 0.7f), S(iconSz * 0.7f),
                        0.82f, 0.85f, 0.92f, 1.0f);
        // label (centred, truncated with an ellipsis to the cell width)
        std::string lbl = mAppEntries[i].label;
        if (lbl.size() > 128) { lbl.resize(129); nanophoto::dropLastChar(&lbl); }   // far more than fits
        float sc = TS(11.0f), maxw = S(cellW - 18);
        if (measureText(lbl.c_str(), sc) > maxw) {
            while (lbl.size() > 1 && measureText((lbl + "..").c_str(), sc) > maxw) nanophoto::dropLastChar(&lbl);
            lbl += "..";
        }
        textC(lbl.c_str(), icx, cellY + 72, 11.0f, 0.82f, 0.85f, 0.92f, 1.0f);
    }
    // More rows than fit: a thin bar shows where the list stands (a finger moves it up and down).
    const int rows = (n + cols - 1) / cols;
    if (rows > visRows) {
        const float trackH = rowH * (float)visRows - 14.0f, barH = trackH * (float)visRows / (float)rows;
        const float barY = gridTop + 2.0f + (trackH - barH) * (float)mCcAppScroll / (float)(rows - visRows);
        drawRoundedRect(X(634), Y(barY), S(4), S(barH), S(2), 0.6f, 0.66f, 0.8f, 0.8f);
    }
}

// Which app cell (design space) is under a press on the app grid? Mirrors renderCcApps' layout exactly.
int NanoMenu::ccAppAt(float px, float py) {
    ccEnsureAppList();
    const int cols = nanocc::kAppCols, visRows = nanocc::kAppRows;
    const float cellW = 128.0f, rowH = 104.0f, gridTop = 54.0f;
    int n = (int)mAppEntries.size();
    for (int i = 0; i < n; i++) {
        int col = i % cols, row = i / cols - mCcAppScroll;
        if (row < 0 || row >= visRows) continue;
        float cx = (float)col * cellW, cy = gridTop + (float)row * rowH;
        if (px >= cx && px <= cx + cellW && py >= cy && py <= cy + rowH) return i;
    }
    return -1;
}

// --- Screen-options page (CC page 2) ---------------------------------------
// Prop-driven toggles for the dual-screen bottom panel, surfaced inside the Control
// Centre (swipe left past Applications) so they are reachable without leaving nano.
// Both are read live every frame elsewhere, so a change here takes effect at once:
//   persist.gammaos.nano.cc.doubletapwake (bool)   - require TWO taps to wake the
//       bottom screen, so brushing it while using the top-screen app does not wake it.
//   persist.gammaos.nano.cc.sleeptimeout  (int ms) - idle auto-sleep delay, 0 = Never.
static const char* kCcTimeoutLbl[] = {"Never", "15s", "30s", "1 min", "2 min", "5 min", "10 minutes"};
static_assert(sizeof(kCcTimeoutLbl) / sizeof(kCcTimeoutLbl[0]) == nanocc::kTimeouts, "a label for each time");
static const int   kCcSettingsRows = 2;

// Row rect in the 640x480 design space, shared by the render and the hit-test so
// they can never desync (mirrors the ccAppAt / renderCcApps pairing).
static void ccSettingsRowRect(int i, float& x, float& y, float& w, float& h) {
    w = 600.0f; h = 74.0f; x = 20.0f; y = 66.0f + (float)i * (h + 16.0f);
}

void NanoMenu::renderCcSettings() {
    const float DW = 640.0f, DH = 480.0f;
    const float u  = fminf((float)mWidth / DW, (float)mHeight / DH);
    const float ox = ((float)mWidth  - DW * u) * 0.5f + mCcPassXoff;
    const float oy = ((float)mHeight - DH * u) * 0.5f;
    auto X  = [&](float x){ return ox + x * u; };
    auto Y  = [&](float y){ return oy + y * u; };
    auto S  = [&](float s){ return s * u; };
    auto TS = [&](float px){ return (px * u) / (float)FONT_CHAR_H; };

    setUiBlend();
    drawQuad(X(0), Y(0), S(DW), S(DH), 0.015f, 0.017f, 0.028f, 1.0f);   // page background (opaque during slide)

    // header (tiny dim letter-spaced caps, matching the dashboard and app grid)
    ccHeader("SCREEN OPTIONS", X(10), Y(8), TS(11.0f), S(2.2f));

    const bool dtw = property_get_bool("persist.gammaos.nano.cc.doubletapwake", false);
    const int  tms = property_get_int32("persist.gammaos.nano.cc.sleeptimeout", 30000);

    for (int i = 0; i < kCcSettingsRows; i++) {
        float rx, ry, rw, rh; ccSettingsRowRect(i, rx, ry, rw, rh);
        drawRoundedRect(X(rx), Y(ry), S(rw), S(rh), S(14.0f), 0.075f, 0.082f, 0.11f, 0.95f);   // card

        const char* label; const char* desc; std::string valTxt; bool on;
        if (i == 0) {
            label = trDyn("Double Tap to Wake");
            desc  = trDyn("Two taps to wake the bottom screen");
            valTxt = trDyn(dtw ? "On" : "Off"); on = dtw;
        } else {
            label = trDyn("Screen Timeout");
            desc  = trDyn("Auto-sleep the bottom screen when idle");
            for (int k = 0; k < nanocc::kTimeouts; k++) if (nanocc::kTimeoutMs[k] == tms) { valTxt = trDyn(kCcTimeoutLbl[k]); break; }
            if (valTxt.empty()) { char b[32]; snprintf(b, sizeof(b), trDyn("%ds"), tms / 1000); valTxt = b; }
            on = (tms > 0);
        }

        drawText(label, X(rx + 18), Y(ry + 14), TS(15.0f), 0.92f, 0.94f, 0.98f, 1.0f);
        drawText(desc,  X(rx + 18), Y(ry + 44), TS(11.0f), 0.52f, 0.57f, 0.68f, 1.0f);

        // value pill, right-aligned; green when the option is active, neutral otherwise
        const float pillW = 120.0f, pillH = 44.0f;
        float pillX = rx + rw - pillW - 16.0f, pillY = ry + (rh - pillH) * 0.5f;
        float pr = on ? 0.15f : 0.13f, pg = on ? 0.45f : 0.14f, pb = on ? 0.26f : 0.17f;
        drawRoundedRect(X(pillX), Y(pillY), S(pillW), S(pillH), S(pillH * 0.5f), pr, pg, pb, 1.0f);
        float vsc = TS(14.0f), vtw = measureText(valTxt.c_str(), vsc);
        drawText(valTxt.c_str(), X(pillX + pillW * 0.5f) - vtw * 0.5f,
                 Y(pillY + (pillH - 14.0f) * 0.5f), vsc, 0.95f, 0.97f, 1.0f, 1.0f);
    }

    // footer hint
    { const char* h = trDyn("Tap a row to change"); float sc = TS(11.0f);
      drawText(h, X(320) - measureText(h, sc) * 0.5f, Y(DH - 34.0f), sc, 0.44f, 0.49f, 0.60f, 1.0f); }
}

// Options-page hit-test: toggle/cycle the prop under a tap. Coords are the 640x480
// design space (same space ccAppAt / ccOnTap use), matching ccSettingsRowRect.
void NanoMenu::ccOnSettingsTap(float px, float py) {
    for (int i = 0; i < kCcSettingsRows; i++) {
        float rx, ry, rw, rh; ccSettingsRowRect(i, rx, ry, rw, rh);
        if (px < rx || px > rx + rw || py < ry || py > ry + rh) continue;
        if (i == 0) {
            bool dtw = property_get_bool("persist.gammaos.nano.cc.doubletapwake", false);
            property_set("persist.gammaos.nano.cc.doubletapwake", dtw ? "0" : "1");
        } else {
            int tms = property_get_int32("persist.gammaos.nano.cc.sleeptimeout", 30000);
            char b[16]; snprintf(b, sizeof(b), "%d", nanocc::nextTimeout(tms));
            property_set("persist.gammaos.nano.cc.sleeptimeout", b);
        }
        return;
    }
}

// An app replacing the top app: the button map over it must not take the last game's system and ROM,
// as overlayLaunchPackage and launchInstalledApp do.
static void clearLaunchedGame() {
    commitLaunch(LaunchTuple()
            .romPath("")
            .core(""));
}

// PKG takes the place of the top app CUR. Until PKG is ready CUR stays what it is, in front with the pad, the
// Quick Menu and Back: a lock can hold the preparation for seconds, and killing=1 keeps the menu away. So
// everything that names the new app is written right before CUR is stopped.
void NanoMenu::ccReplaceTopApp(const std::string& cur, const std::string& pkg, int display) {
    mCcTopStart.store(true, std::memory_order_release);
    const uint32_t goHome = mGoHomeCount.load(), launchGen = mLaunchGen.load();
    NanoMenu* self = this;
    const std::string dpad = dpadAppValue(pkg);   // an emulator opened with no game (read on the menu's thread)
    ccAppsRun([self, cur, pkg, display, goHome, launchGen, dpad] {
        bool began = false;
        self->startAppOnScreen(cur, pkg, display, [&] {
            // Not when Back was held or the menu launched something else meanwhile (as overlayLaunchCommand).
            began = self->mGoHomeCount.load() == goHome && self->mLaunchGen.load() == launchGen;
            if (began) {
                // Guard the exit+launch transition (same as overlayLaunchCommand): RootWindowContainer skips
                // its startHome handling while killing=1, so force-stopping the old app cannot make it raise
                // the home in the gap before the new app registers. Cleared once it is foreground.
                property_set("sys.gammaos.nano.killing", "1");
                if (cur != pkg) {
                    clearLaunchedGame();
                    if (!dpad.empty()) commitLaunch(LaunchTuple().dpadDefault(dpad));
                }
                // review X1: this app has the pad: gammapad's session for it first (a property write; the
                // force-stop and start take far longer than its answer).
                self->appSessionWrite(pkg);
                LaunchTuple names;
                names.app(pkg);
                if (display >= 0) names.launchedPkg(pkg);
                commitLaunch(names);
                property_set("sys.gammaos.nano.app_launched", "1");
            }
            self->mCcTopStart.store(false, std::memory_order_release);
            return began;
        });
        if (!began) return;
        for (int i = 0; i < 60 && !ccAppsWaiting(); i++) { usleep(100000); if (self->overlayResolveForegroundPkg() == pkg) break; }
        property_set("sys.gammaos.nano.killing", "0");
    });
}

// Launch a chosen app on the BOTTOM panel (its own display), hiding the CC so the app owns the screen.
// A dual-stack app instead takes the full-screen both-panels path (Stage 3). Launching another bottom app
// closes the current one first. All the shell work runs off the render thread.
void NanoMenu::ccLaunchBottomApp(const std::string& pkg) {
    if (pkg.empty()) return;
    // As the overlay's launches: no emulator starts while its files move or a BIOS install writes them (the
    // app already on this panel only comes back). A move that ended behind the game is finished first:
    // nothing else does that while the overlay is parked.
    if (mFileJobKind == 4) fileJobTick();
    const char* held = mCcTopStart.load(std::memory_order_acquire) ? "Please wait..."   // the app tapped before
                       : pkg == mCcBottomApp ? nullptr : appStartHeld(pkg);
    if (held) {
        ALOGI("Control Center: %s does not start now: %s", pkg.c_str(), held);
        mCcNotice = held;
        mCcNoticeUntilMs = nowMs() + 4000;
        return;
    }
    mCcNoticeUntilMs = 0;
    ccRestoreBacklightIfSlept();   // chosen while the panel still woke up: the app gets it at full light
    if (dualstackHas(pkg)) {
        // Dual-stack app: it spans BOTH panels (the framework DualStackController drives it because the
        // package is in persist.gammaos.dualstack.pkgs and dual-stack is enabled). Unlike a single-panel
        // bottom app it REPLACES whatever is running, so exit any bottom app and the current top app, then
        // launch it full-screen on the default display via the normal launch path. The dual-stack app owns
        // both panels and controlCenterActive() excludes it, so the CC tears down and lets go of its focus
        // pin on the park iteration after launch_app names it (ccReplaceTopApp).
        ccEndBottomApp(true);                                   // force-stop + tear down any bottom app
        mCcForceVisible = false;                                // launching dismisses the KEY_ALL_APPLICATIONS overlay
        property_set("sys.gammaos.dualstack.enabled", "true");  // ensure dual-stack is on (default already is)
        char topApp[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.launch_app", topApp, "");
        std::string cur = nanolaunch::isValidPackageName(topApp) ? topApp : "";
        // What kept the pad and the touches from the app under the Control Center ends here, since the
        // Control Center is not up over the new one to end it.
        property_set("sys.gammaos.nano.cc.bottomapp", "");
        property_set("sys.gammaos.nano.drop_input", "0");
        mCcPage = 0;
        ccReplaceTopApp(cur, pkg, -1);
        return;
    }
    // Current foreground is a DUAL-STACK app (it spans BOTH panels: DualStackController has forced
    // display 0 to the tall 640x960 stacked canvas and mirrors its top half onto the top panel), and
    // the user picked a NON-dual-stack app from the grid. A non-dual-stack app cannot share that layout:
    // taking the single-panel bottom path here would `am start --display 0` onto the still-tall display,
    // orphan the dual-stack process, and leave the top panel blank (its only content was the mirror,
    // which DualStackController tears down the moment a non-whitelisted app becomes foreground on
    // display 0). Instead EXIT dual-stack mode and launch the new app as an ordinary single top app:
    //   1. force-stop the dual-stack app -> its package leaves the foreground on display 0, so
    //      DualStackController drops both mirrors and deferred-clears the forced tall size back to
    //      640x480 (updateMirroringIfNeeded / scheduleDeferredForcedTallSizeClearLocked). We do not
    //      touch persist.gammaos.dualstack.enabled: the allowlist stays intact so the dual-stack app
    //      works normally next time it is launched.
    //   2. launch the new app on the TOP panel (cc.topdisplay = display 2, a stable 640x480 panel) so
    //      it is never born on display 0's tall canvas and cannot race the tall-size clear.
    //   3. leave the CC on the BOTTOM (display 0, now reverting to 640x480). launch_app is rewritten to
    //      the new (non-dual-stack) package so controlCenterActive() stays true and the park loop keeps
    //      the CC on the bottom while the new app owns the top - exactly the normal single-top-app state.
    // mCcBottomApp stays EMPTY: the app is on top, watched by the framework the normal way, not by the
    // bottom-app exit poller. This mirrors the dual-stack LAUNCH branch above (force-stop old + relaunch
    // under the killing guard), only the target display and launch_app differ.
    {
        char curTop[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.launch_app", curTop, "");
        std::string cur = nanolaunch::isValidPackageName(curTop) ? curTop : "";
        if (!cur.empty() && dualstackHas(cur) && cur != pkg) {
            ccEndBottomApp(true);          // tear down any stray bottom-app state (no-op if none), force-stop it
            mCcForceVisible = false;       // launching dismisses the KEY_ALL_APPLICATIONS overlay
            int td = property_get_int32("persist.gammaos.nano.cc.topdisplay", 2);   // top panel = display 2 (RG DS)
            property_set("sys.gammaos.nano.cc.bottomapp", "");
            property_set("sys.gammaos.nano.drop_input", "0");   // let touch reach the top app + the CC's bottom digitizer
            (void)ccPollTopTapDown();      // flush the top digitizer's backlog so a stale touch does not bounce focus
            mCcPage = 0;                   // when the CC settles it shows the dashboard, not the app grid
            ccReplaceTopApp(cur, pkg, td);   // the park loop then pins the controller to the top panel
            return;
        }
    }
    int bd = property_get_int32("persist.gammaos.nano.cc.bottomdisplay", 0);   // bottom = display 0 (RG DS)
    mCcForceVisible = false;   // launching an app dismisses the KEY_ALL_APPLICATIONS overlay (app owns bottom)
    std::string prev = mCcBottomApp;
    mCcBottomApp = pkg;
    {
        std::lock_guard<std::mutex> lk(sBottomMu);
        mCcBottomGen.fetch_add(1, std::memory_order_acq_rel);   // invalidate any in-flight poll from a prior instance
        mCcBottomAppGone.store(false, std::memory_order_release);
        mCcBottomGoneStreak.store(0, std::memory_order_release);
    }
    mCcBottomWatchMs = nowMs() + 2500;   // grace: first poll lands ~1s later (launch+3.5s), after the app is up
    property_set("sys.gammaos.nano.cc.bottomapp", pkg.c_str());
    // Let InputDispatcher deliver motion to the apps again: with the CC hidden, the bottom digitizer
    // (gt9xx-0 -> display 0) should reach the bottom app and the top digitizer the top app. drop_input=1
    // (set when the overlay came up to isolate the top app from CC touches) would swallow both, so clear it.
    property_set("sys.gammaos.nano.drop_input", "0");
    ccSetFocusDisplay(bd);      // hand the controller to the app now on the bottom panel
    (void)ccPollTopTapDown();   // flush the top digitizer's backlog so a stale touch does not bounce focus up
    mCcPage = 0;   // when the CC returns it shows the dashboard, not the app grid

    // Make this one ready, then close the old bottom app and start it on the bottom display.
    mScreenStarts.fetch_add(1, std::memory_order_acq_rel);
    NanoMenu* self = this;
    ccAppsRun([self, prev, pkg, bd] {
        self->startAppOnScreen(prev, pkg, bd);
        self->mScreenStarts.fetch_sub(1, std::memory_order_acq_rel);
    });
}

// Detached ~1s poll: is the launched bottom app still present (a visible task OR the resumed activity on
// its display)? When the user exits it (back -> activity finishes) it stops being present -> after a few
// consecutive "gone" polls the gone flag is set; the park loop clears mCcBottomApp and re-shows the CC.
// Robustness:
//  - Two independent presence signals, OR'd, so a single fragile field can't cause a false exit:
//      (a) a visible standard task carrying the package as its affinity  (A=<uid>:<pkg> ... visible=true),
//      (b) the package appearing as a resumed activity (component form  <pkg>/<activity>) - this covers
//          apps whose taskAffinity is custom or empty, where signal (a) never matches (the old single
//          affinity grep flagged those as "gone" on the very first poll).
//  - DEBOUNCE: a transient background/relayout can momentarily drop both signals; require several
//    consecutive gone polls (~3s) before declaring exit so the CC never pops back over a live app.
// Captures the package by value and the flags by pointer so it never races the render thread's writes.
void NanoMenu::ccPollBottomAppExit() {
    if (mCcBottomApp.empty()) return;
    int64_t t = nowMs();
    if (mScreenStarts.load(std::memory_order_acquire) > 0) { mCcBottomWatchMs = t + 2500; return; }   // not started yet
    if (t - mCcBottomWatchMs < 1000) return;
    // Serialize: never run two poll threads at once. dumpsys can take >1s under a foreground game, so
    // without this the 1Hz throttle would still let polls overlap - concurrent fetch_add's break the
    // "consecutive" debounce, and a poll that outlives its app instance could corrupt the next app's
    // streak. One in flight at a time + a generation token make each result belong to one launch.
    bool expected = false;
    if (!mCcBottomPollBusy.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
    mCcBottomWatchMs = t;
    std::string pkg = mCcBottomApp;
    uint32_t gen = mCcBottomGen.load(std::memory_order_acquire);
    NanoMenu* self = this;
    std::thread([self, pkg, gen]{
        const bool present = nanoseam::apps::appPresent(pkg);   // Apps.h: visible task or resumed
        // Drop the result if the launch instance changed while we were polling (app was torn down and/or
        // a different app relaunched) - otherwise a stale "gone" would fire on a live app.
        {
            std::lock_guard<std::mutex> lk(sBottomMu);
            if (self->mCcBottomGen.load(std::memory_order_acquire) == gen) {
                if (present) {
                    self->mCcBottomGoneStreak.store(0, std::memory_order_release);   // present -> reset debounce
                } else {
                    int s = self->mCcBottomGoneStreak.fetch_add(1, std::memory_order_acq_rel) + 1;
                    if (s >= 3) self->mCcBottomAppGone.store(true, std::memory_order_release);   // ~3 consecutive -> exited
                }
            }
        }
        self->mCcBottomPollBusy.store(false, std::memory_order_release);
    }).detach();
}

// Tear down an outstanding bottom-screen app: optionally force-stop it (off-thread), clear the state +
// prop, and restore drop_input=1 so the top app is isolated from CC touches again. Idempotent. Called
// both on the normal exit path (bottom app closed by the user) and when the CC leaves the active state
// with a bottom app still outstanding (e.g. the TOP app was quit, so controlCenterActive() went false -
// without this the app would run orphaned and drop_input would stay stuck at 0, killing CC touch for the
// next session). Render-thread only.
void NanoMenu::ccEndBottomApp(bool stopApp) {
    if (mCcBottomApp.empty()) return;
    if (stopApp) {
        std::string bp = mCcBottomApp;
        ccAppsRun([bp] { nanoseam::apps::forceStop(bp); });
    }
    mCcBottomApp.clear();
    property_set("sys.gammaos.nano.cc.bottomapp", "");
    property_set("sys.gammaos.nano.drop_input", "1");
    {
        std::lock_guard<std::mutex> lk(sBottomMu);
        mCcBottomGen.fetch_add(1, std::memory_order_acq_rel);   // any in-flight poll for this instance is now stale
        mCcBottomAppGone.store(false, std::memory_order_release);
        mCcBottomGoneStreak.store(0, std::memory_order_release);
    }
    // A finger may have been down/queued while the app owned the panel; flush any residual evdev events
    // and start the returning CC from a clean touch state so no stale edge fires a tile/slider back.
    ccDrainBottomTouch();
}

void NanoMenu::ccCloseBottomApp() {
    if (mCcBottomApp.empty()) return;
    char mainApp[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.launch_app", mainApp, "");
    ccEndBottomApp(nanocc::stopsBottomApp(mCcBottomApp, mainApp,
                                          property_get_bool("sys.gammaos.nano.app_launched", false)));
}

// Read and DISCARD everything pending on the bottom digitizer while a bottom app owns the panel. The
// park loop skips ccPollTouch() during an app session, so without this the evdev fd backlog (each open
// fd has its own kernel buffer) would accumulate for the whole session and replay through ccTouchFrame
// on CC return, firing a spurious tap/slider from a long-stale position. Non-blocking; drains to empty.
bool NanoMenu::ccDrainBottomTouch() {
    int bfd = ccTouchFd(mInputFdNames, true);
    if (bfd < 0) { ccTouchResync(); return false; }
    bool down = false;
    struct input_event ev;
    while (read(bfd, &ev, sizeof(ev)) == sizeof(ev)) {
        if ((ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1) ||
            (ev.type == EV_ABS && ev.code == ABS_MT_TRACKING_ID && ev.value >= 0)) down = true;
    }
    ccTouchResync();
    touchResync(bfd, false);   // consumed on purpose: a plain state comparison
    return down;
}

// The bottom digitizer's contacts as the device holds them now, with no edge: what was drained or
// dropped taps nothing. A slider held when its lift was lost is let go as on a lift (its value is
// saved), and a finger still down is ignored until all are up.
void NanoMenu::ccTouchResync() {
    int bfd = ccTouchFd(mInputFdNames, true);
    if (mCcHeldSlider >= 0) {
        sCcMulti = true;   // the release saves the value and taps nothing
        mCcTouchDownRaw = false; mCcTouchWas = true;
        ccTouchFrame();
    }
    const bool down = bfd >= 0 && ccReadContacts(bfd);
    if (bfd < 0) ccResetContacts();
    mCcTouchDownRaw = down; mCcTouchWas = down; mCcHeldSlider = -1;
    if (down) sCcMulti = true;
}

// Drain the TOP digitizer (the seam's touchName(false): gt9xx-1 on the RG DS) and report a
// touch-DOWN. Used only while a bottom app runs, to switch controller focus to the top app when the user
// taps the top screen. nano and the framework each hold their own fd, so this peek does not steal the
// top app's touches. The caller flushes any state-1 backlog once at launch (a stale down must not switch
// focus the instant a bottom app comes up).
bool NanoMenu::ccPollTopTapDown() {
    int tfd = ccTouchFd(mInputFdNames, false);
    if (tfd < 0) return false;
    bool down = false;
    struct input_event ev;
    while (read(tfd, &ev, sizeof(ev)) == sizeof(ev)) {
        if ((ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1) ||
            (ev.type == EV_ABS && ev.code == ABS_MT_TRACKING_ID && ev.value >= 0)) down = true;
    }
    touchResync(tfd, false);   // consumed on purpose: a plain state comparison
    return down;
}

// Drain the gamepad key device (slot 1, "Thimsy Player 1"; override persist.gammaos.nano.cc.keydev;
// with no slot device, Controller Enable off, the RG DS's own "Xbox Wireless Controller")
// and report whether KEY_ALL_APPLICATIONS was pressed this poll. The park loop toggles mCcForceVisible on a
// down-edge to summon/dismiss the Control Center over any running app (a dual-stack app or a grid-launched
// bottom app). nano holds its own un-grabbed fd, so this peek does not steal the key from the framework -
// and code 204 is unmapped in the keylayouts, so the framework does nothing with it regardless. Non-blocking;
// drains the fd to empty each call so a session-long backlog cannot replay a stale press.
bool NanoMenu::ccPollAllAppsKey() {
    char dev[PROPERTY_VALUE_MAX] = {};
    // padmerge56 (sections 12, 18): the key device is slot 1; a stored old default
    // migrates (slots56), a name the user chose stays.
    property_get("persist.gammaos.nano.cc.keydev", dev, "Thimsy Player 1");
    if (strcmp(dev, "Xbox Wireless Controller") == 0) {
        strcpy(dev, "Thimsy Player 1");
        property_set("persist.gammaos.nano.cc.keydev", dev);
    }
    int kfd = -1;
    for (const auto& kv : mInputFdNames) if (kv.second == dev) { kfd = kv.first; break; }
    // No slot device (Controller Enable off, gammapad down): the pad is the raw device, as before.
    if (kfd < 0 && strcmp(dev, "Thimsy Player 1") == 0)
        for (const auto& kv : mInputFdNames)
            if (kv.second == "Xbox Wireless Controller") { kfd = kv.first; break; }
    if (kfd < 0) return false;
    static const int kAllApps = 204;   // KEY_ALL_APPLICATIONS (may be absent from older input headers)
    bool pressed = false;
    struct input_event ev;
    while (read(kfd, &ev, sizeof(ev)) == sizeof(ev)) {
        nanotrig::observe(kfd, ev);   // the pad's events end here: its trigger's state follows them
        if (ev.type == EV_KEY && ev.code == kAllApps && ev.value == 1) pressed = true;
    }
    return pressed;
}

// Pin the controller-focused panel. Writes sys.gammaos.nano.focus.display (top display id, bottom
// display id, or -1 to clear) only when it changes; the framework's WM poll picks it up within ~200ms
// and RootWindowContainer forces focus to that display (if it has a focused app). The Control Center
// never takes focus itself - callers only ever pass the top display when the CC is up with no bottom
// app, the bottom display while a bottom app runs, or -1 when the CC is not active.
void NanoMenu::ccSetFocusDisplay(int disp) {
    if (disp == mCcFocusDisplay) return;
    mCcFocusDisplay = disp;
    // Pulse a focus ring on the screen that just took the controller. Only for a real panel (>=0), so
    // releasing the pin (-1, CC not active) does not flash a ring. Gated so it can be turned off.
    if (disp >= 0 && property_get_bool("persist.gammaos.nano.focusring", true)) {
        mCcRingDisp    = disp;
        mCcRingStartMs = nowMs();
    }
    char v[16];
    snprintf(v, sizeof(v), "%d", disp);
    property_set("sys.gammaos.nano.focus.display", v);
}

// --- Focus ring: a ~1s glowing edge frame on the panel that just took the controller. -----------
static const int64_t kCcRingMs = 1000;

bool NanoMenu::ccRingActive() {
    return mCcRingDisp >= 0 && (nowMs() - mCcRingStartMs) < kCcRingMs;
}
float NanoMenu::ccRingT() {
    float t = (float)(nowMs() - mCcRingStartMs) / (float)kCcRingMs;
    return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
}

// Draw a glowing hollow edge frame (transparent centre so the app/CC shows through). Several nested
// edge bands with a quadratic alpha falloff give the bloom; a rise/hold/ease envelope + a gentle
// breathe animate the brightness over the ~1s pulse. Device-pixel + edge-relative so it adapts to any
// panel size/orientation. Assumes the framebuffer was cleared to alpha 0 and setUiBlend() is desired.
void NanoMenu::drawFocusRing(float t01) {
    // A thin GOLD stripe that sweeps once around the panel edge and fades out over ~1s. Tasteful: a
    // dim gold hairline as the base frame, and a brighter gold highlight (comet-style, soft trail)
    // travelling the perimeter. Transparent centre - only the ~4px edge band is ever painted, so the
    // app/CC shows through everywhere else.
    setUiBlend();
    float env = (t01 < 0.12f) ? (t01 / 0.12f)
              : (t01 > 0.70f) ? (1.0f - (t01 - 0.70f) / 0.30f) : 1.0f;   // ease in / hold / ease out
    if (env <= 0.0f) return;
    const float W = (float)mWidth, H = (float)mHeight;
    const float TH = (H < W ? H : W) * 0.008f;        // hairline thickness (~4px at 480), scales with panel
    const float gr = 1.0f, gg = 0.80f, gb = 0.30f;    // warm gold
    beginSolidBatch();
    // dim gold base frame (the full perimeter)
    float base = 0.20f * env;
    drawQuad(0.0f,    0.0f,   W,   TH,  gr, gg, gb, base);   // top
    drawQuad(0.0f,    H - TH, W,   TH,  gr, gg, gb, base);   // bottom
    drawQuad(0.0f,    0.0f,   TH,  H,   gr, gg, gb, base);   // left
    drawQuad(W - TH,  0.0f,   TH,  H,   gr, gg, gb, base);   // right
    // bright gold highlight sweeping the perimeter (the animated stripe), with a comet trail
    const float perim = 2.0f * (W + H);
    const float head  = fmodf(t01 * 1.15f, 1.0f) * perim;   // ~one clean lap across the pulse
    const float tail  = perim * 0.15f;                       // stripe length ~15% of the perimeter
    const int   N     = 24;
    const float sub   = tail / (float)N + 1.2f;              // sub-segment length (slight overlap)
    for (int i = 0; i < N; i++) {
        float f  = (float)i / (float)(N - 1);               // 0 = head (brightest) .. 1 = tail
        float aa = env * (1.0f - f) * (1.0f - f);
        if (aa <= 0.01f) continue;
        float p = fmodf(head - f * tail + perim, perim);
        float x, y, w, h;
        if      (p < W)              { x = p;                          y = 0.0f;     w = sub; h = TH; }
        else if (p < W + H)          { x = W - TH;                     y = p - W;    w = TH;  h = sub; }
        else if (p < 2.0f * W + H)   { x = W - (p - (W + H)) - sub;    y = H - TH;   w = sub; h = TH; }
        else                         { x = 0.0f;  y = H - (p - (2.0f * W + H)) - sub; w = TH; h = sub; }
        drawQuad(x, y, w, h, gr, gg, gb, aa);
    }
    endSolidBatch();
}
// renderTopFocusRing / renderBottomFocusRing / hideTopFocusRing live in NanoMenuRender.cpp (they need
// SurfaceComposerClient + the file-static sDrmRotMat, which are not visible in this translation unit).

// ---------------------------------------------------------------------------
// Interactivity: bottom-panel touch, tile actions, and the graceful sleep ramp.
// ---------------------------------------------------------------------------
namespace {
// writeSysfsInt is an existing NanoMenu member (NanoMenuSystem.cpp) - reused for backlight writes.
int sCcAppScrollAt = 0;   // the Applications page's first row when the finger came down
} // namespace

// Read the BOTTOM digitizer (the seam's touchName(true): gt9xx-0 on the RG DS) and dispatch each
// SYN frame. Called from the park loop so
// the CC has input while the render thread is not running the normal pollInput().
void NanoMenu::ccPollTouch() {
    int bfd = ccTouchFd(mInputFdNames, true);
    if (bfd < 0) return;
    // The digitizer's raw range differs per device (RG DS 640x480, RG DS Plus 1024x768):
    // read it from the device once instead of assuming the RG DS range.
    if (mCcRawMaxX <= 0.0f || mCcRawMaxY <= 0.0f) {
        struct input_absinfo ax = {}, ay = {};
        bool okx = ioctl(bfd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ax.maximum > ax.minimum;
        bool oky = ioctl(bfd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 && ay.maximum > ay.minimum;
        if (!okx) okx = ioctl(bfd, EVIOCGABS(ABS_X), &ax) == 0 && ax.maximum > ax.minimum;
        if (!oky) oky = ioctl(bfd, EVIOCGABS(ABS_Y), &ay) == 0 && ay.maximum > ay.minimum;
        sCcMinX = okx ? ax.minimum : 0;
        sCcMinY = oky ? ay.minimum : 0;
        mCcRawMaxX = okx ? (float)ax.maximum - (float)ax.minimum : 640.0f;
        mCcRawMaxY = oky ? (float)ay.maximum - (float)ay.minimum : 480.0f;
        ALOGI("NanoMenu CC: bottom digitizer %s raw range %gx%g",
              nanoseam::controlcenter::touchName(true).c_str(), mCcRawMaxX, mCcRawMaxY);
    }
    struct input_event ev;
    while (read(bfd, &ev, sizeof(ev)) == sizeof(ev)) {
        if (ev.type == EV_SYN && ev.code == SYN_DROPPED) { sCcDropped = true; continue; }
        if (sCcDropped) {
            if (ev.type == EV_SYN && ev.code == SYN_REPORT) ccTouchResync();
            continue;
        }
        if (ev.type == EV_ABS) {
            const bool known = sCcSlot >= 0 && sCcSlot < kCcSlots;   // a finger past those moves nothing
            if      (ev.code == ABS_MT_POSITION_X) { if (known) mCcRawX = ev.value - sCcMinX; }
            else if (ev.code == ABS_MT_POSITION_Y) { if (known) mCcRawY = ev.value - sCcMinY; }
            else if (ev.code == ABS_X)             mCcRawX = ev.value - sCcMinX;
            else if (ev.code == ABS_Y)             mCcRawY = ev.value - sCcMinY;
            else if (ev.code == ABS_MT_SLOT)      sCcSlot = ev.value;
            else if (ev.code == ABS_MT_TRACKING_ID) {
                // Down while any contact is: one of two fingers lifting is no release.
                if (known) sCcIds[sCcSlot] = ev.value;
                else if (ev.value >= 0) sCcMulti = true;
                bool any = ev.value >= 0;
                for (int id : sCcIds) any = any || id >= 0;
                mCcTouchDownRaw = any;
            }
        } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
            mCcTouchDownRaw = (ev.value != 0);
            if (!ev.value) for (int& id : sCcIds) id = -1;   // every finger is up
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            int n = 0;
            for (int id : sCcIds) n += id >= 0;
            if (n >= 2) sCcMulti = true;
            ccTouchFrame();
            if (!mCcTouchDownRaw) sCcMulti = false;
        }
    }
}

void NanoMenu::ccTouchFrame() {
    // Map the raw digitizer (its own ABS range, read in ccPollTouch) to the 640x480 design space;
    // optional axis fixups via props (persist.gammaos.nano.cc.touch_swap/flipx/flipy) in case the
    // bottom panel is mounted rotated.
    static bool sRead = false, sSwap = false, sFlipX = false, sFlipY = false;
    if (!sRead) {
        sSwap  = property_get_bool("persist.gammaos.nano.cc.touch_swap",  false);
        sFlipX = property_get_bool("persist.gammaos.nano.cc.touch_flipx", false);
        sFlipY = property_get_bool("persist.gammaos.nano.cc.touch_flipy", false);
        sRead = true;
    }
    float rx = (float)mCcRawX, ry = (float)mCcRawY;
    float rmx = (mCcRawMaxX > 0.0f) ? mCcRawMaxX : 640.0f;
    float rmy = (mCcRawMaxY > 0.0f) ? mCcRawMaxY : 480.0f;
    if (sSwap) { float t = rx; rx = ry; ry = t; t = rmx; rmx = rmy; rmy = t; }
    float dx = rx / rmx, dy = ry / rmy;
    if (sFlipX) dx = 1.0f - dx;
    if (sFlipY) dy = 1.0f - dy;
    float px = dx * 640.0f, py = dy * 480.0f;

    bool down = mCcTouchDownRaw;
    bool downEdge = down && !mCcTouchWas;
    bool upEdge   = !down && mCcTouchWas;
    static bool sWokeThisTouch = false;
    if (downEdge) {
        mCcDownX = px; mCcDownY = py;
        mCcLastTouchMs = nowMs();                        // any press resets the idle auto-sleep window
        // A touch wakes the slept bottom screen; that touch is consumed (no tile toggled / no drag).
        // "Double Tap" (persist.gammaos.nano.cc.doubletapwake): require TWO taps within ~450ms so an
        // accidental brush of the bottom panel - common when the app is on the top screen - does not
        // wake it. The first tap only arms the window (still consumed); the second one wakes.
        if (mCcSleeping || mCcSleepDir < 0) {
            bool wake = true;
            if (property_get_bool("persist.gammaos.nano.cc.doubletapwake", false)) {
                int64_t now = nowMs();
                wake = (mCcWakeTapMs > 0 && (now - mCcWakeTapMs) <= 450);
                mCcWakeTapMs = wake ? 0 : now;           // second tap wakes + clears; first tap arms
            }
            sWokeThisTouch = true;                       // consume the tap either way (arm or wake)
            mCcHeldSlider = -1;
            if (wake) { mCcSleeping = false; mCcSleepDir = +1; }
        } else {
            sWokeThisTouch = false;
            sCcAppScrollAt = mCcAppScroll;
            // sliders live on the dashboard (page 0) only; on the app page a press starts a swipe/tap.
            mCcHeldSlider = (mCcPage == 0 && mCcPageOffset <= 0.001f && !sCcMulti) ? ccSliderAt(px, py) : -1;
            if (mCcHeldSlider >= 0) ccApplySlider(mCcHeldSlider, py);
        }
    } else if (down) {
        mCcLastTouchMs = nowMs();                        // held/moving finger keeps the panel awake
        // held: drag a grabbed slider live (track Y only, so the finger can drift horizontally)
        if (mCcHeldSlider >= 0 && !sWokeThisTouch && !sCcMulti) ccApplySlider(mCcHeldSlider, py);
        // on the app page a finger moving up or down takes the rows with it
        const float mx = px - mCcDownX, my = py - mCcDownY;
        if (mCcPage == 1 && ccHasAppsPage() && !sWokeThisTouch && !sCcMulti && fabsf(my) > fabsf(mx))
            mCcAppScroll = nanocc::firstAppRow(sCcAppScrollAt - (int)lroundf(my / 104.0f), (int)mAppEntries.size());
    } else if (upEdge) {
        float ddx = px - mCcDownX, ddy = py - mCcDownY;
        bool swiped = false;
        // A big mostly-horizontal drag with no slider grabbed pages across the dashboard (0), the app
        // grid (1, where there is one) and the screen-options page (last). Left swipe -> next page, right swipe -> previous.
        // The offset eases in the render.
        if (!sWokeThisTouch && !sCcMulti && mCcHeldSlider < 0 && fabsf(ddx) > 120.0f && fabsf(ddx) > 2.0f * fabsf(ddy)) {
            if      (ddx < 0 && mCcPage < (ccHasAppsPage() ? 2 : 1)) { mCcPage++; swiped = true; }   // swipe left -> next page
            else if (ddx > 0 && mCcPage > 0) { mCcPage--; swiped = true; }   // swipe right -> previous page
        }
        // Otherwise a short press is a tap. Page 0 hits tiles/sliders; page 1 launches the app under it;
        // the last page toggles the screen option under it.
        if (!swiped && !sWokeThisTouch && !sCcMulti && mCcHeldSlider < 0 && ddx*ddx + ddy*ddy < 400.0f
                && mCcPageOffset >= 0.999f * (float)mCcPage && mCcPageOffset <= (float)mCcPage + 0.001f) {
            if (mCcPage == 0) ccOnTap(mCcDownX, mCcDownY);
            else if (mCcPage == 1 && ccHasAppsPage()) {
                int ai = ccAppAt(mCcDownX, mCcDownY);
                if (ai >= 0 && ai < (int)mAppEntries.size()) ccLaunchBottomApp(mAppEntries[ai].packageName);
            }
            else ccOnSettingsTap(mCcDownX, mCcDownY);
        }
        // Flush the final volume the finger ended on (the drag debounced the intermediate writes).
        // Sliders: 2 = Master, 3 = Top screen, 4 = Bottom screen. When multi-volume is on, all volume
        // changes go through the per-display map; the Master (2) with multi-volume off falls back to the
        // single STREAM_MUSIC set.
        if (mCcHeldSlider >= 2) {
            if (sCc.multiVol) ccSetDisplayVolMap(sCc.volBot, sCc.volTop);
            else if (sCc.volCur != mCcVolLastSet) ccSendVolume(sCc.volCur);
        }
        // Persist a brightness change through the framework so it survives a device sleep/wake. The raw
        // backlight node ccApplySlider writes is VOLATILE: on wake the display framework re-applies the
        // stored brightness and clobbers it. In unified mode both panels follow system screen_brightness
        // (verified 1:1 on this panel); in split mode the top panel (slot d1) is driven+persisted through
        // the gammaos split override the display worker re-applies. Done on release only (never per drag
        // frame). Slider 0 = top (backlight1/d1), slider 1 = bottom (backlight/slot0).
        if (mCcHeldSlider == 0 || mCcHeldSlider == 1) {
            int v = (mCcHeldSlider == 0) ? sCc.briTop : sCc.briBot;
            if (mCcHeldSlider == 0 && property_get_bool("persist.gammaos.multidisplay.split_brightness", false)) {
                char c[16];
                snprintf(c, sizeof(c), "%d", v);
                property_set("sys.gammaos.multidisplay.split_brightness.d1.override", c);
                property_set("persist.gammaos.multidisplay.split_brightness.d1.last", c);
            } else {
                // Unified brightness: this is nano's own level too. The home re-asserts mBrightness
                // (applyBrightness) the moment the app exits, and a fresh process starts with
                // persist.gammaos.nano.brightness, so unless both are updated here the Control Centre change is undone on return to the
                // menu. Scale the raw node value to nano's 0..255 level (max is 255 on this panel).
                const int mx = (mCcHeldSlider == 0) ? sCc.briTopMax : sCc.briBotMax;
                int lvl = (mx > 0) ? (int)lroundf((float)v * 255.0f / (float)mx) : v;
                if (lvl < 1) lvl = 1; if (lvl > 255) lvl = 255;
                // syncBrightnessToAndroid: persist.gammaos.nano.brightness, and the platform's second
                // record (the firmware's Settings.System screen_brightness, pushed off this thread).
                mBrightness = lvl;
                syncBrightnessToAndroid();
            }
        }
        mCcHeldSlider = -1;
        sWokeThisTouch = false;
    }
    mCcTouchWas = down;
}

void NanoMenu::ccOnTap(float px, float py) {
    // --- control tiles ---
    for (int i = 0; i < 8; i++) {
        float x, y; ccTileXY(i, x, y);
        if (px >= x && px <= x + CC_TW && py >= y && py <= y + CC_TH) {
            if (!ccTileShown(CC_TILE[i].act)) return;   // an empty slot
            switch (CC_TILE[i].act) {
                case A_SLEEP: {
                    if (!mCcSleeping && mCcSleepDir >= 0) {
                        ccBeginSleep();                         // graceful fade to off (shared with the 30s idle auto-sleep)
                    } else {
                        mCcSleeping = false; mCcSleepDir = +1;  // wake back up
                    }
                    break;
                }
                case A_PERF: {
                    char v[PROPERTY_VALUE_MAX] = {};
                    property_get("persist.gammaos.performance_mode", v, "stock");
                    const char* next = "stock";
                    if      (!strcmp(v, "stock"))     next = "powersave";
                    else if (!strcmp(v, "powersave")) next = "max";
                    else                              next = "stock";
                    property_set("persist.gammaos.performance_mode", next);
                    break;
                }
                case A_SPLITBRI: {
                    int on = property_get_bool("persist.gammaos.multidisplay.split_brightness", false);
                    property_set("persist.gammaos.multidisplay.split_brightness", on ? "0" : "1");
                    break;
                }
                case A_SHADER: {
                    // GetBoolProperty's reading, as SurfaceFlinger and the Quick Menu read it.
                    int on = property_get_bool("persist.gammaos.shader.enable", false);
                    property_set("persist.gammaos.shader.enable", on ? "0" : "1");
                    break;
                }
                case A_EQ: {
                    int on = property_get_int32("persist.sys.gammaeq.enable", 0);
                    property_set("persist.sys.gammaeq.enable", on ? "0" : "1");
                    break;
                }
                case A_MOUSE: {
                    // gammapad's virtual mouse (the same switch its QS tile and button combo use):
                    // the daemon watches sys.gammaos.gamepad.mouse_active and creates or tears down
                    // its uinput mouse + touchscreen. On a dual-panel device the cursor and the taps
                    // must land on the TOP (app) panel, not on this bottom panel: the vendor's
                    // /vendor/etc/input-port-associations.xml binds gammapad-mouse and gammapad-touch
                    // to display port 1 for that. The controller stays pinned to the top display
                    // while the mouse is on, so the app receives the clicks.
                    int on = property_get_int32("sys.gammaos.gamepad.mouse_active", 0);
                    property_set("sys.gammaos.gamepad.mouse_active", on ? "0" : "1");
                    break;
                }
                case A_SHOT:
                    // Contextual tile: while a grid-launched bottom app runs this is the "Close App" button
                    // (force-stop it + return the panel to the CC); otherwise it takes a screenshot. The exit
                    // watcher would also catch the close, but tearing it down here is immediate and idempotent.
                    if (!mCcBottomApp.empty()) {
                        ccEndBottomApp(true);        // force-stop the bottom app + restore drop_input=1
                        mCcActiveSeeded = false;     // re-seed the idle timer so the returning CC does not auto-sleep
                    } else {
                        // Capture the CONTENT panel (the launched app on the other screen), NOT the
                        // CC's own panel: the platform's screenshot (CU-DUAL-PANEL-6).
                        // Off this thread: the firmware's waits for the picture to be written.
                        static std::atomic<bool> sShooting{false};
                        if (!sShooting.exchange(true))
                            std::thread([] { nanoseam::controlcenter::screenshot(); sShooting.store(false); }).detach();
                    }
                    break;
                case A_WIFI: {
                    // The platform's radio switch (S-3/cc; CU-DEVINFO-7), the action the Quick Menu's
                    // Internet Connection row takes: SystemActions::setWifiEnabled. On Linux it sets
                    // persist.thimsy.wifi.enabled (the key global:wifi_on reads) and runs D30net, as the
                    // dispatcher's wifi_on write does; on the firmware the net bridge, else
                    // `cmd wifi set-wifi-enabled`, which stores wifi_on itself. Off the touch path (the
                    // firmware's may start a program), serialised, and only the latest tap applied.
                    const bool on = !sCc.wifiOn;
                    sWifiWant.store(on ? 1 : 0, std::memory_order_release);
                    sWifiPending.fetch_add(1, std::memory_order_acq_rel);
                    std::thread([] {
                        {
                            std::lock_guard<std::mutex> lk(sWifiMu);
                            const bool want = sWifiWant.load(std::memory_order_acquire) == 1;
                            nanoplat::get().actions->setWifiEnabled(want);
                            sWifiHoldUntilMs.store(nowMs() + kWifiSettleMs, std::memory_order_release);
                        }
                        sWifiPending.fetch_sub(1, std::memory_order_acq_rel);
                    }).detach();
                    sCc.wifiOn = on;
                    break;
                }
            }
            return;
        }
    }
}

// Which slider is under (px,py)? 0-1 = brightness (top, bottom); 2-4 = volume (master, top, bottom).
// A touch that lands here is "grabbed" so the finger can then drag it anywhere vertically.
int NanoMenu::ccSliderAt(float px, float py) {
    // Brightness sliders (LEFT card): 0 = top screen, 1 = bottom screen.
    { const float sy = 66, sh = 120; const float sx[2] = { 50, 100 };
      for (int i = 0; i < 2; i++)
          if (ccHasBacklight(i == 1) && px >= sx[i]-20 && px <= sx[i]+20 && py >= sy-12 && py <= sy+sh+12) return i; }
    // Volume sliders (VOLUME card): 2 = master, 3 = top screen, 4 = bottom screen. Top/bottom are only
    // grabbable when multi-volume is enabled (otherwise there is one system volume, driven by master).
    { const float sy = 282, sh = 100; const float sx[3] = { 48, 113, 178 };
      for (int i = 0; i < 3; i++) {
          if (i > 0 && !sCc.multiVol) continue;
          if (px >= sx[i]-22 && px <= sx[i]+22 && py >= sy-12 && py <= sy+sh+12) return 2 + i;
      } }
    return -1;
}

// Set the platform's media volume (the firmware's media_session volume --set: a forked shell + a
// binder round-trip to system_server, tens of ms; Linux's session request), so callers DEBOUNCE it; the on-screen fill is driven by sCc.volCur separately and the
// final value is always flushed on touch release. Honors a non-zero stream floor (volMin).
void NanoMenu::ccSendVolume(int v) {
    if (v < sCc.volMin) v = sCc.volMin;
    if (v > sCc.volMax) v = sCc.volMax;
    nanoseam::controlcenter::setVolume(v);
    mCcVolLastSet = v; mCcVolLastSetMs = nowMs();
}

// Set the volume of each panel (the firmware's per-display media volume map, Settings.Global
// "gammaos_audio_display_volume_map", which AudioService's ContentObserver applies live: display 0 =
// bottom screen, display 2 = top screen, each in STREAM_MUSIC's range). Forky (a settings binder
// round-trip), so callers debounce during a drag and flush the final value on release.
void NanoMenu::ccSetDisplayVolMap(int bot, int top) {
    if (bot < sCc.volMin) bot = sCc.volMin; if (bot > sCc.volMax) bot = sCc.volMax;
    if (top < sCc.volMin) top = sCc.volMin; if (top > sCc.volMax) top = sCc.volMax;
    nanoseam::controlcenter::setPanelVolumes(bot, top);
    mCcMapLastBot = bot; mCcMapLastTop = top; mCcMapLastSetMs = nowMs();
}

// Apply a live value to a grabbed slider from the current touch Y (called on grab + every drag frame).
// Volume updates the on-screen fill immediately but debounces the (expensive) media_session --set so a
// drag never forks per frame; brightness writes straight to the backlight node so a drag tracks smoothly.
void NanoMenu::ccApplySlider(int i, float py) {
    // Brightness sliders (LEFT card): 0 = top screen (backlight1), 1 = bottom screen (backlight).
    if (i == 0 || i == 1) {
        const float sy = 66, sh = 120;
        float frac = 1.0f - (py - sy) / sh; if (frac < 0) frac = 0; if (frac > 1) frac = 1;
        if (i == 0) {
            int v = (int)lroundf(frac * sCc.briTopMax); v = std::max(v, nanocc::darkestLevel(sCc.briTopMax));
            if (v != sCc.briTop) { writeSysfsInt(ccBlBri(false), v); sCc.briTop = v; }
        } else {
            int v = (int)lroundf(frac * sCc.briBotMax); v = std::max(v, nanocc::darkestLevel(sCc.briBotMax));
            if (v != sCc.briBot) { writeSysfsInt(ccBlBri(true), v); sCc.briBot = v; mCcSleepFromBri = v; }
        }
        return;
    }
    // Volume sliders (VOLUME card): 2 = master, 3 = top screen, 4 = bottom screen.
    const float sy = 282, sh = 100;
    float frac = 1.0f - (py - sy) / sh; if (frac < 0) frac = 0; if (frac > 1) frac = 1;
    int v = sCc.volMin + (int)lroundf(frac * (float)(sCc.volMax - sCc.volMin));
    if (v < sCc.volMin) v = sCc.volMin; if (v > sCc.volMax) v = sCc.volMax;
    if (!sCc.multiVol) {
        // Multi-volume off: only master acts, straight to STREAM_MUSIC (top/bottom aren't grabbable).
        if (i == 2) {
            sCc.volCur = v; sCc.volTop = v; sCc.volBot = v;                   // immediate on-screen fill
            if (v != mCcVolLastSet && nowMs() - mCcVolLastSetMs >= 90) ccSendVolume(v);   // debounced fork
        }
        return;
    }
    if (i == 2)      { sCc.volTop = v; sCc.volBot = v; sCc.volCur = v; }                  // master: both screens together
    else if (i == 3) { sCc.volTop = v; sCc.volCur = (v > sCc.volBot ? v : sCc.volBot); }  // top screen
    else             { sCc.volBot = v; sCc.volCur = (v > sCc.volTop ? v : sCc.volTop); }  // bottom screen
    // Debounce the (forky) settings write; the on-screen fill tracks sCc.* immediately.
    if (nowMs() - mCcMapLastSetMs >= 90 && (sCc.volBot != mCcMapLastBot || sCc.volTop != mCcMapLastTop))
        ccSetDisplayVolMap(sCc.volBot, sCc.volTop);
}

// Start the graceful bottom-screen dim-to-off. Shared by the Sleep tile tap and the 30s idle
// auto-sleep so both take the exact same ramp. Captures the current bottom backlight as the value
// to restore on wake (never a value that is already effectively off).
void NanoMenu::ccBeginSleep() {
    if (mCcSleeping || mCcSleepDir < 0) return;        // already sleeping / dimming
    // Never an already-off value, nor one the panel only passes while it still wakes up.
    if (mCcSleepRamp >= 1.0f)
        mCcSleepFromBri = nanocc::wakeLevel(readIntFile(ccBlBri(true), 0), readIntFile(ccBlMax(true), 255));
    mCcSleeping = true; mCcSleepDir = -1;              // graceful fade to off
}

// On CC teardown (exiting to the overlay or a new app), if the bottom panel was slept or mid-dim,
// snap its backlight back to the captured pre-sleep value and clear the sleep state. Without this
// the panel would be left dark for whoever owns the bottom screen next.
void NanoMenu::ccRestoreBacklightIfSlept() {
    // Skip only when truly settled at full brightness. A mid-wake ramp is mCcSleepDir=+1 with
    // mCcSleepRamp<1 (ccUpdateSleep last wrote a fractional value), so it must NOT be treated as
    // "awake, nothing to restore" or teardown during the 0.6s wake would leave the panel dimmed.
    if (!mCcSleeping && mCcSleepDir == 0 && mCcSleepRamp >= 1.0f) return;
    int restore = mCcSleepFromBri;
    if (restore < 1) restore = readIntFile(ccBlMax(true), 128);
    writeSysfsInt(ccBlBri(true), restore);
    mCcSleeping = false; mCcSleepDir = 0; mCcSleepRamp = 1.0f;
}

// Graceful bottom-screen dim-to-off / wake ramp. Called every frame from the park loop.
void NanoMenu::ccUpdateSleep() {
    if (mCcSleepDir == 0) return;
    float step = (mFrameDt > 0.0f ? mFrameDt : 0.016f) / 0.6f;   // ~0.6s full ramp
    mCcSleepRamp += (float)mCcSleepDir * step;
    if (mCcSleepRamp <= 0.0f) { mCcSleepRamp = 0.0f; mCcSleepDir = 0; }
    if (mCcSleepRamp >= 1.0f) { mCcSleepRamp = 1.0f; mCcSleepDir = 0; }
    int target = (int)lroundf((float)mCcSleepFromBri * mCcSleepRamp);
    writeSysfsInt(ccBlBri(true), target);
}

// The switch (Settings > Thimsy Toolbox > Control Centre), read live: the home's Settings and the Quick
// Menu's are two processes, and either may turn it. Its serial tells a change without a read by name.
static bool ccSwitchOn() {
    static const prop_info* sOnPi = nullptr;
    static uint32_t sOnSerial = 0;
    static bool sOnRead = false, sOn = false;
    if (!sOnPi) sOnPi = __system_property_find("persist.gammaos.nano.ps3xmb.controlcenter");
    if (!sOnPi) return false;   // never set: off
    const uint32_t serial = __system_property_serial(sOnPi);
    if (!sOnRead || serial != sOnSerial) {
        sOnRead = true;
        sOnSerial = serial;
        sOn = property_get_bool("persist.gammaos.nano.ps3xmb.controlcenter", false);
    }
    return sOn;
}

// The overlay is up, over a game or as the home, where the parked loop's end of the Control Center does not
// run. Switched off here, the app opened from it is closed now: left for later, it would be closed once
// the next game is in front, and that may be the same app.
void NanoMenu::ccSwitchedOffTick() {
    if (mCcBottomApp.empty() || ccSwitchOn()) return;
    const bool dropped = property_get_bool("sys.gammaos.nano.drop_input", false);
    ccCloseBottomApp();
    if (!dropped) property_set("sys.gammaos.nano.drop_input", "0");   // the menu that is up decides it
}

// The control center shows while: the feature prop is on, this is the resident overlay instance,
// the overlay menu is NOT up (that takes the whole screen), an app IS launched, the device is
// dual-screen, and the launched app is NOT a dual-stack app (those already use the bottom panel
// themselves). Works in BOTH the XMB and the DSi themes: the DSi bottom carousel only shows while
// the overlay is up (show_overlay=1), which the show_overlay gate below already excludes, so the
// bottom panel is free for the dashboard during app play in either theme.
bool NanoMenu::controlCenterActive() {
    if (!mOverlayMode) return false;
    if (!ccSwitchOn()) return false;
    if (!nanoplat::get().has(nanoplat::Cap::ControlCenter)) return false;   // CU-DUAL-PANEL-3
    if (property_get_bool("sys.gammaos.nano.show_overlay", false)) return false;
    if (!property_get_bool("sys.gammaos.nano.app_launched", false)) return false;
    if (!hasSecondaryDisplay()) return false;
    // A platform that lights the bottom panel itself (the second screen seam): only while the overlay
    // holds it (Linux: the session split the panels at this game's launch, CU-DUAL-PANEL-7).
    if (nanoseam::secondscreen::available() && !mBuiltInPanelSecond) return false;
    // KEY_ALL_APPLICATIONS override: the user asked to see the CC over whatever is running, so keep it
    // active even for a dual-stack app (excluded below). Checked before the dual-stack gate for exactly
    // that reason; a grid-launched bottom app is handled in the park loop (the CC renders over it).
    if (mCcForceVisible) return true;
    char pkg[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.launch_app", pkg, "");
    // A dual-STACK app spans both panels via one tall canvas; a dual-SCREEN "run on primary"
    // app (e.g. cocoonshell) puts a real activity on EACH physical panel - its main lands on the
    // bottom (display 0) via getNanoTargetDisplayId. Either way the app owns the bottom, so the CC
    // must not render there and hide it. Exclude both.
    if (pkg[0] && (dualstackHas(pkg) || primaryScreenHas(pkg))) return false;
    return true;
}

} // namespace android
