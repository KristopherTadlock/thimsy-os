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
// (or a touch and its lift) both after arming, with Allow focused. B, Back or a timeout deny.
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
// The types this Nano shows, as the ready line lists them.
constexpr const char* kTypes = "adb_wifi,adb_usb";
constexpr int64_t kArmMs = 600;
// Nano closes a pop-up itself, as a deny, this long after its timeout: a lost system_server never
// leaves the layer up.
constexpr int64_t kOwnExpiryGraceMs = 2000;
// Untrusted text is cut to this many code points.
constexpr size_t kMaxText = 64;

enum class Type { None, AdbWifi, AdbUsb };

struct Request {
    int64_t id = 0;
    std::string nonce;
    Type type = Type::None;
    int64_t timeoutMs = 0;
    int display = 0;
    std::string ssid, bssid, fingerprint;
    bool checkbox = false;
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
    int64_t shownMs = 0;   // the first fully visible frame; 0 until then
    bool checked = false;
    Focus focus = Focus::Deny;
    int allowCode = -1;    // the key pressed on Allow after arming, waiting for its release
    Target touchTarget = Target::None;
    bool answered = false;
    bool allowed = false;
    int64_t pressMs = 0;

    void open(const Request& r, int64_t s);
    bool armed(int64_t now) const { return shownMs > 0 && now - shownMs >= kArmMs; }
    float armFraction(int64_t now) const;
    bool expired(int64_t now) const { return shownMs > 0 && now - shownMs >= req.timeoutMs + kOwnExpiryGraceMs; }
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
    std::string deny, allow;
    std::string footer;    // the countdown; its width is reserved for the widest value
};

// measure(text, em): the text's width at an em height in pixels.
using MeasureAt = std::function<float(const std::string&, float)>;

struct Layout {
    Rect panel, box, deny, allow, checkRow;
    std::vector<Line> lines;
    float scale = 1.0f;    // the dialog's size relative to its full size
    float buttonEm = 0;
    bool fits = false;     // Nano's own texts are all shown, none cut
};

constexpr float kMinScale = 0.6f;
Layout layout(const Texts& t, float screenW, float screenH, const MeasureAt& measure);

}  // namespace nanoprompt
}  // namespace android
