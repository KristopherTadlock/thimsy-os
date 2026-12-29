/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Nano mode's pop-ups (nano_systemui_plan.md 5.2): what system_server asks for, the dialog's
// controls and its press rule, the replies, and the layout. No Android code: host tested
// (test/unit/NanoPrompt_test.cpp). NanoMenuPrompt.cpp reads the properties, draws and takes input.
//
// Nothing is allowed without a fresh press: the dialog arms kArmMs after its first fully visible
// frame, focus starts on Deny and the box unticked, and Allow needs a key press and its release
// (or a touch and its lift) both after arming and before its time is up, with Allow focused. The box
// takes no press before arming either. B, Back or a timeout deny.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace android {
namespace nanoprompt {

constexpr int kSchema = 1;
constexpr const char* kReqProp = "sys.gammaos.prompt.req";
constexpr const char* kReplyProp = "sys.gammaos.prompt.reply";
constexpr const char* kReadyProp = "sys.gammaos.prompt.ready";
constexpr const char* kRequestFile = "/data/system/nano_prompt/current.json";
// Passive banners (phase 3): an app's text toast or a Nano notice, nothing to answer.
constexpr const char* kToastProp = "sys.gammaos.prompt.toast";
constexpr const char* kToastFile = "/data/system/nano_prompt/toast.json";
// The types this Nano shows, as the ready line lists them.
constexpr const char* kTypes = "adb_wifi,adb_usb,usb_permission,battery_saver,brightness";
constexpr int64_t kArmMs = 600;
// Nano closes a pop-up itself, as a deny, this long after its timeout: a lost system_server never
// leaves the layer up.
constexpr int64_t kOwnExpiryGraceMs = 2000;
// A request answered busy is looked at again this long after. system_server publishes it again each
// second, sooner than this; thimsy-session asks once, and without this its question never came up.
constexpr int64_t kBusyAgainMs = 1500;
// Untrusted text is cut to this many code points.
constexpr size_t kMaxText = 64;
// A toast's text, in code points.
constexpr size_t kMaxToast = 200;

// usb_permission: an app asks for a USB device or accessory (no "Always" box, D21). battery_saver:
// the first "Turn on Battery Saver?". brightness: Settings' Brightness level, Nano's bar (Left and
// Right change it, nothing to grant).
enum class Type { None, AdbWifi, AdbUsb, UsbPermission, BatterySaver, Brightness };

struct Request {
    int64_t id = 0;
    std::string nonce;
    Type type = Type::None;
    int64_t timeoutMs = 0;
    int display = 0;
    std::string ssid, bssid, fingerprint;
    std::string appLabel, appPkg, device;   // usb_permission
    bool accessory = false;                 // usb_permission: an accessory, not a device
    bool audioWarning = false;              // usb_permission: it could record audio
    int saverLevel = 0;                     // battery_saver: the schedule's level (10 to 75 %); 0: turn on now
    bool checkbox = false;
};

// A passive banner: an app's text toast, or a notice named by key (Nano owns its text; arg fills
// it). Never answered, never takes the controller.
struct Banner {
    int64_t gen = 0;
    bool notice = false;
    std::string text;      // the toast's text, cleaned and cut
    std::string pkg;       // the toast's app
    std::string key, arg;  // the notice
    int64_t durationMs = 0;
};
// The notices that are about the start of the Nano that reads them, so the home finds them already there.
// thimsy-session writes launch_failed as it starts the home again after a switch whose next game never
// started, storage_volatile before the boot's first Nano, when internal storage did not mount, and
// wrong_table when a card or drive shows nothing because of its partition table: one that is in at boot is
// found about when the home first looks. drive_unclean and drive_hibernated, about an NTFS drive that
// is read-only, are the same. storage_low and storage_full (internal storage has little or no
// room left) may be found before the boot's first Nano, or as a game has just ended. deep_sleep_failed is
// written before the boot's first Nano when the last start ended in a deep sleep that did not wake (Linux).
// kToastStartProp holds the generation of the last one shown, so a later start does not say it again.
constexpr const char* kLaunchFailedKey = "launch_failed";
constexpr const char* kStorageVolatileKey = "storage_volatile";
constexpr const char* kWrongTableKey = "wrong_table";
// Linux only (CU-DRIVERS-4; thimsy-session's CardNotice).
constexpr const char* kDriveUncleanKey = "drive_unclean";
constexpr const char* kDriveHibernatedKey = "drive_hibernated";
// Linux's launcher writes these as it starts an emulator whose saves belong on the memory card
// (platform/linux/CardFiles.h; CU-CARD-FILES), so the home says it when it is back.
constexpr const char* kFilesOnDeviceKey = "files_on_device";
constexpr const char* kFilesCardFullKey = "files_card_full";
constexpr const char* kFilesTwoCopiesKey = "files_two_copies";
constexpr const char* kStorageLowKey = "storage_low";
constexpr const char* kStorageFullKey = "storage_full";
constexpr const char* kDeepSleepFailedKey = "deep_sleep_failed";
constexpr const char* kToastStartProp = "sys.gammaos.prompt.toast_start";
// What they say, with a %s for the emulator's name (the notice's argument); nullptr for any other notice. In
// ps3xmb/i18n as these literals.
inline const char* cardFilesText(const Banner& b) {
    if (b.key == kFilesOnDeviceKey) return "The memory card can't be used. %s keeps new saves on this device until it can.";
    if (b.key == kFilesCardFullKey) return "The memory card is full. %s keeps its saves on this device until there is room.";
    if (b.key == kFilesTwoCopiesKey) return "%s: two different saves were found. The one not in use is in the card's older-saves folder.";
    return nullptr;
}
inline bool startNotice(const Banner& b) {
    return b.notice && (b.key == kLaunchFailedKey || b.key == kStorageVolatileKey || b.key == kWrongTableKey ||
                        b.key == kDriveUncleanKey || b.key == kDriveHibernatedKey ||
                        b.key == kStorageLowKey || b.key == kStorageFullKey || b.key == kDeepSleepFailedKey ||
                        cardFilesText(b));
}
// Whether a banner found at the first look is shown: only those notices, by the home, once. Anything else
// there is from before.
inline bool shownAtStart(const Banner& b, bool overlay, const std::string& lastShown) {
    return !overlay && startNotice(b) && std::to_string((long long)b.gen) != lastShown;
}
// What launch_failed says instead of "The game did not start" when it was PortMaster's image file on the games
// card (Linux: thimsy-session's modules/PortsImage.h writes these args); nullptr for any other notice. In
// ps3xmb/i18n as these literals.
inline const char* portsFilesText(const Banner& b) {
    if (b.key != kLaunchFailedKey) return nullptr;
    if (b.arg == "ports_room") return "PortMaster needs at least 1 GB of free space on the card";
    if (b.arg == "ports_damaged") return "PortMaster's files on the card could not be repaired";
    return nullptr;
}
// sys.gammaos.prompt.toast: "<gen>" (show) or "<gen>|hide" (gone before its time). False if bad.
bool parseToastProp(const std::string& v, int64_t* gen, bool* hide);

// One banner on screen at a time: the same text again while it shows keeps that banner up, under the
// newer generation (a toast that waited goes, a notice still comes), and a new one starts at least
// kBannerGapMs after the one before (the newest waiting one wins).
constexpr int64_t kBannerGapMs = 2000;
struct BannerSlot {
    Banner cur;            // text: what is drawn (a notice's resolved text)
    bool up = false;
    int64_t startMs = 0, untilMs = 0;
    Banner pending;
    bool hasPending = false;
    int64_t lastStartMs = -kBannerGapMs;

    // b.text already holds what is drawn. True when what is shown changed.
    bool offer(const Banner& b, int64_t now);
    bool hide(int64_t gen, int64_t now);
    bool tick(int64_t now);
};

// sys.gammaos.prompt.req: "<id>.<seq>", "<id>.<seq>|cancel", "cancel" or empty.
struct ReqValue {
    enum Kind { Empty, Show, Cancel, CancelAll, Bad };
    Kind kind = Empty;
    int64_t id = 0;
    int64_t seq = 0;
};
ReqValue parseReq(const std::string& v);

enum class ParseResult { Ok, BadJson, BadVersion, WrongId, Unsupported, BadFields };
// The request file's text, for the request id expectId. Every string is checked and cut.
ParseResult parseRequest(const std::string& json, int64_t expectId, Request* out);
// toast.json for banner expectGen. Every string is checked and cut; a notice's key is one Nano knows
// only if its caller says so (the text is Nano's).
ParseResult parseToast(const std::string& json, int64_t expectGen, Banner* out);
// A package name: letters, digits, '_' and '.', at most 255 characters.
bool validPackage(const std::string& s);

// Untrusted text made safe to show: valid UTF-8 only, no controls, line breaks or bidi controls,
// at most maxCodePoints.
std::string cleanText(const std::string& s, size_t maxCodePoints);
// A key fingerprint "AB:CD:...": 16 hex pairs, 47 characters.
bool validFingerprint(const std::string& s);
// A BSSID "aa:bb:cc:dd:ee:ff".
bool validBssid(const std::string& s);

// Replies (sys.gammaos.prompt.reply), at most 91 characters. Only an allow carries the nonce.
std::string replyState(int64_t id, int64_t seq, const char* state, int64_t shownMs);
std::string replyAnswer(int64_t id, int64_t seq, const std::string& nonce, int64_t shownMs, bool allow,
                        int64_t pressMs, bool always);
// sys.gammaos.prompt.ready: "<pid>|<schema>|<types>|<home, overlay or handoff>".
std::string readyValue(int pid, const char* mode);
// The pid a ready value names (0 when malformed), and whether it says handoff.
int readyPid(const std::string& v, bool* handoff);
// Whether a /proc/<pid>/cmdline is a gammaos-nano process: its first argument ends in
// "/gammaos-nano", as system_server checks it.
bool nanoCmdline(const std::string& cmdline);

enum class Focus { Checkbox, Deny, Allow };
enum class Key { None, Up, Down, Left, Right, Confirm, Cancel };
// Touch targets.
enum class Target { None, Checkbox, Deny, Allow };

// One pop-up on screen.
struct Dialog {
    Request req;
    int64_t seq = 0;
    int64_t openedMs = 0;  // when it was opened (the caller sets it): the expiry of one never shown
    int64_t shownMs = 0;   // the first fully visible frame; 0 until then
    bool checked = false;
    Focus focus = Focus::Deny;
    int allowCode = -1;    // the key pressed on Allow after arming, waiting for its release
    Target touchTarget = Target::None;
    bool answered = false;
    bool allowed = false;
    int64_t pressMs = 0;
    int adjust = 0;        // brightness: Left and Right steps not yet applied (the caller takes them)
    bool barDrag = false;  // brightness: a touch that began on the bar sets the level while it is held

    void open(const Request& r, int64_t s);
    bool armed(int64_t now) const { return shownMs > 0 && now - shownMs >= kArmMs; }
    // Allow counts from arming until its time is up ("0 s left"): what asked may have given up by then,
    // and Nano's own expiry comes kOwnExpiryGraceMs later.
    bool mayAllow(int64_t now) const { return armed(now) && now - shownMs < req.timeoutMs; }
    float armFraction(int64_t now) const;
    // Its time counts from its first frame, or from its opening while it has none: a pop-up that never
    // reaches the screen must not hold the controller for good.
    bool expired(int64_t now) const {
        const int64_t from = shownMs > 0 ? shownMs : openedMs;
        return from > 0 && now - from >= req.timeoutMs + kOwnExpiryGraceMs;
    }
    int secondsLeft(int64_t now) const;
    // A key: value 1 press, 0 release, 2 repeat (ignored). code tells keys apart for the press and
    // release pairing. True when the dialog was answered by it.
    bool key(Key k, int code, int value, int64_t now);
    // A touch's press and lift on a target.
    bool touchDown(Target t, int64_t now);
    bool touchUp(Target t, int64_t now);
    void answer(bool allow, int64_t now);
    bool hasCheckbox() const { return req.checkbox; }
};

// The layout, in screen pixels.
struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
// The brightness bar by touch: a touch on the bar, or within its own height above or below it.
bool barHit(const Rect& bar, float px, float py);
// The level (1 to 255) for a touch at x px on the bar, in 5 % steps; past either end, the end.
int barLevel(const Rect& bar, float px);
struct Line {
    std::string text;
    float x = 0, y = 0;    // top left of the line
    float em = 0;
    float w = 0;
    int role = 0;          // kTitle, kLabel, kValue, kCheck, kFooter
};
constexpr int kTitle = 0, kLabel = 1, kValue = 2, kCheck = 3, kFooter = 4;

// The texts, in the language shown. rows: (text, untrusted value). Untrusted values are cut to one
// line with "..."; Nano's own texts wrap and the whole dialog gets smaller until they fit.
struct Texts {
    std::string title;
    std::vector<std::pair<std::string, bool>> rows;
    std::string check;     // empty: no box
    std::string deny, allow;   // allow empty: one button (deny's place, centred)
    std::string footer;    // the countdown; its width is reserved for the widest value
    float bar = -1.0f;     // a level bar (0 to 1) below the rows; below 0: none
};

// measure(text, em): the text's width at an em height in pixels.
using MeasureAt = std::function<float(const std::string&, float)>;

struct Layout {
    Rect panel, box, deny, allow, checkRow, bar;
    std::vector<Line> lines;
    float scale = 1.0f;    // the dialog's size relative to its full size
    float buttonEm = 0;
    bool fits = false;     // Nano's own texts are all shown, none cut
};

constexpr float kMinScale = 0.6f;
Layout layout(const Texts& t, float screenW, float screenH, const MeasureAt& measure);

// A banner's box, near the foot of the screen: at most kBannerLines lines; Nano's own notice text
// must fit (fits), an app's toast text is cut with "..." on the last line.
constexpr int kBannerLines = 2;
struct BannerLayout {
    Rect box;
    std::vector<Line> lines;
    bool fits = false;
};
BannerLayout bannerLayout(const std::string& text, float screenW, float screenH, const MeasureAt& measure);

}  // namespace nanoprompt
}  // namespace android
