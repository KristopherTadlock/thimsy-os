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

#include "NanoPrompt.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "NanoJson.h"
#include "NanoTextWrap.h"

namespace android {
namespace nanoprompt {

namespace {

// Digits only, 1 to maxLen of them, no leading zero; the value in *out.
bool number(const std::string& s, size_t maxLen, int64_t* out) {
    if (s.empty() || s.size() > maxLen || s[0] == '0') return false;
    int64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    *out = v;
    return true;
}

bool hexLower(const std::string& s, size_t len) {
    if (s.size() != len) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

bool dropped(uint32_t cp) {
    return cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || cp == 0x2028 || cp == 0x2029 ||
           (cp >= 0x202a && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0x200e ||
           cp == 0x200f || cp == 0x061c || cp == 0xfeff;
}

// Characters that show nothing: spaces, joiners, fillers, variation selectors, tags. cleanText keeps
// them, as some scripts need them inside a text.
bool unseen(uint32_t cp) {
    return cp == ' ' || cp == 0xa0 || cp == 0xad || cp == 0x34f || cp == 0x115f || cp == 0x1160 ||
           (cp >= 0x2000 && cp <= 0x200d) || cp == 0x202f || (cp >= 0x205f && cp <= 0x2064) || cp == 0x2800 ||
           cp == 0x3000 || cp == 0x3164 || (cp >= 0xfe00 && cp <= 0xfe0f) || cp == 0xffa0 ||
           (cp >= 0xe0000 && cp <= 0xe0fff);
}

// Whether a cleaned text (cleanText: valid UTF-8) is empty or shows nothing.
bool blank(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char b = (unsigned char)s[i];
        const size_t len = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
        uint32_t cp = b;
        if (len > 1) cp &= 0x7Fu >> len;
        for (size_t k = 1; k < len && i + k < s.size(); k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3Fu);
        if (!unseen(cp)) return false;
        i += len;
    }
    return true;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += (char)cp;
    } else if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

}  // namespace

ReqValue parseReq(const std::string& v) {
    ReqValue r;
    if (v.empty()) return r;
    if (v == "cancel") {
        r.kind = ReqValue::CancelAll;
        return r;
    }
    r.kind = ReqValue::Bad;
    std::string body = v;
    bool cancel = false;
    const size_t bar = v.find('|');
    if (bar != std::string::npos) {
        if (v.compare(bar, std::string::npos, "|cancel") != 0) return r;
        body = v.substr(0, bar);
        cancel = true;
    }
    const size_t dot = body.find('.');
    if (dot == std::string::npos) return r;
    int64_t id = 0, seq = 0;
    if (!number(body.substr(0, dot), 12, &id) || !number(body.substr(dot + 1), 9, &seq)) return r;
    r.kind = cancel ? ReqValue::Cancel : ReqValue::Show;
    r.id = id;
    r.seq = seq;
    return r;
}

std::string cleanText(const std::string& s, size_t maxCodePoints) {
    std::string out;
    size_t n = 0;
    for (size_t i = 0; i < s.size() && n < maxCodePoints;) {
        const unsigned char b = (unsigned char)s[i];
        uint32_t cp;
        size_t len;
        if (b < 0x80) { cp = b; len = 1; }
        else if ((b & 0xE0) == 0xC0) { cp = b & 0x1F; len = 2; }
        else if ((b & 0xF0) == 0xE0) { cp = b & 0x0F; len = 3; }
        else if ((b & 0xF8) == 0xF0) { cp = b & 0x07; len = 4; }
        else { i++; continue; }
        if (i + len > s.size()) break;
        bool ok = true;
        for (size_t k = 1; k < len; k++) {
            const unsigned char c = (unsigned char)s[i + k];
            if ((c & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (c & 0x3F);
        }
        if (!ok) { i++; continue; }
        i += len;
        // Overlong forms, surrogates and code points past U+10FFFF are not text.
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) ||
            (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF)
            continue;
        if (dropped(cp)) continue;
        appendUtf8(out, cp);
        n++;
    }
    return out;
}

bool validFingerprint(const std::string& s) {
    if (s.size() != 47) return false;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        if (i % 3 == 2) {
            if (c != ':') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

bool validBssid(const std::string& s) {
    if (s.size() != 17) return false;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        if (i % 3 == 2) {
            if (c != ':') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

ParseResult parseRequest(const std::string& json, int64_t expectId, Request* out) {
    if (json.size() > 8192) return ParseResult::BadJson;
    njson::Value v;
    if (!njson::parse(json, &v) || !v.isObject()) return ParseResult::BadJson;
    const njson::Value* ver = v.find("v");
    if (!ver || !ver->isNumber() || ver->num != (double)kSchema) return ParseResult::BadVersion;
    const njson::Value* id = v.find("id");
    if (!id || !id->isNumber() || id->num != (double)expectId) return ParseResult::WrongId;
    Request r;
    r.id = expectId;
    const njson::Value* type = v.find("type");
    if (!type || !type->isString()) return ParseResult::BadFields;
    if (type->str == "adb_wifi") r.type = Type::AdbWifi;
    else if (type->str == "adb_usb") r.type = Type::AdbUsb;
    else if (type->str == "usb_permission") r.type = Type::UsbPermission;
    else if (type->str == "battery_saver") r.type = Type::BatterySaver;
    else if (type->str == "brightness") r.type = Type::Brightness;
    else return ParseResult::Unsupported;
    r.nonce = v.getString("nonce");
    if (!hexLower(r.nonce, 16)) return ParseResult::BadFields;
    const njson::Value* to = v.find("timeout_ms");
    if (!to || !to->isNumber() || to->num < 1000 || to->num > 600000) return ParseResult::BadFields;
    r.timeoutMs = (int64_t)to->num;
    r.display = v.getInt("display", 0);
    const njson::Value* args = v.find("args");
    if (!args || !args->isObject()) return ParseResult::BadFields;
    if (r.type == Type::AdbWifi) {
        const njson::Value* ssid = args->find("ssid");
        const njson::Value* bssid = args->find("bssid");
        if (!ssid || !ssid->isString() || !bssid || !bssid->isString()) return ParseResult::BadFields;
        r.ssid = cleanText(ssid->str, kMaxText);
        if (!validBssid(bssid->str)) return ParseResult::BadFields;
        r.bssid = bssid->str;
    } else if (r.type == Type::AdbUsb) {
        const njson::Value* fp = args->find("fingerprint");
        if (!fp || !fp->isString() || !validFingerprint(fp->str)) return ParseResult::BadFields;
        r.fingerprint = fp->str;
        for (char& c : r.fingerprint)
            if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 'A');
    } else if (r.type == Type::UsbPermission) {
        const njson::Value* label = args->find("app_label");
        const njson::Value* pkg = args->find("app_pkg");
        const njson::Value* dev = args->find("device");
        const njson::Value* kind = args->find("kind");
        if (!label || !label->isString() || !pkg || !pkg->isString() || !dev || !dev->isString() ||
            !kind || !kind->isString())
            return ParseResult::BadFields;
        // The package is shown under the label, so a renamed app can't pass as another: it must be
        // a real package name.
        if (!validPackage(pkg->str)) return ParseResult::BadFields;
        if (kind->str != "device" && kind->str != "accessory") return ParseResult::BadFields;
        r.appPkg = pkg->str;
        r.appLabel = cleanText(label->str, kMaxText);
        if (blank(r.appLabel)) r.appLabel = r.appPkg;   // an app may name itself with spaces
        r.device = cleanText(dev->str, kMaxText);
        r.accessory = kind->str == "accessory";
        r.audioWarning = args->getString("audio_warning") == "1";
    } else if (r.type == Type::BatterySaver) {
        // Settings' schedule ("Based on percentage") asks for its first confirmation with its level.
        const njson::Value* lv = args->find("level");
        if (lv) {
            int64_t n = 0;
            if (!lv->isString() || !number(lv->str, 2, &n) || n < 10 || n > 75) return ParseResult::BadFields;
            r.saverLevel = (int)n;
        }
    }
    const njson::Value* cb = v.find("checkbox");
    if (cb && !cb->isNull()) {
        // Only the debugging pop-ups have a box: USB permission's "Always" is left out (D21).
        if (r.type != Type::AdbWifi && r.type != Type::AdbUsb) return ParseResult::BadFields;
        if (!cb->isObject() || cb->getString("id") != "always") return ParseResult::BadFields;
        r.checkbox = true;   // never ticked at first, whatever the request says
    }
    const njson::Value* opts = v.find("options");
    if (!opts || !opts->isArray() || opts->arr.size() != 2 || opts->arr[0].asString() != "deny" ||
        opts->arr[1].asString() != "allow")
        return ParseResult::BadFields;
    if (v.getString("default") != "deny") return ParseResult::BadFields;
    *out = r;
    return ParseResult::Ok;
}

bool validPackage(const std::string& s) {
    if (s.empty() || s.size() > 255 || s[0] == '.') return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.'))
            return false;
    return true;
}

bool parseToastProp(const std::string& v, int64_t* gen, bool* hide) {
    std::string body = v;
    *hide = false;
    const size_t bar = v.find('|');
    if (bar != std::string::npos) {
        if (v.compare(bar, std::string::npos, "|hide") != 0) return false;
        body = v.substr(0, bar);
        *hide = true;
    }
    return number(body, 12, gen);
}

ParseResult parseToast(const std::string& json, int64_t expectGen, Banner* out) {
    if (json.size() > 8192) return ParseResult::BadJson;
    njson::Value v;
    if (!njson::parse(json, &v) || !v.isObject()) return ParseResult::BadJson;
    const njson::Value* ver = v.find("v");
    if (!ver || !ver->isNumber() || ver->num != (double)kSchema) return ParseResult::BadVersion;
    const njson::Value* gen = v.find("gen");
    if (!gen || !gen->isNumber() || gen->num != (double)expectGen) return ParseResult::WrongId;
    Banner b;
    b.gen = expectGen;
    const njson::Value* dur = v.find("duration_ms");
    if (!dur || !dur->isNumber() || dur->num < 500 || dur->num > 10000) return ParseResult::BadFields;
    b.durationMs = (int64_t)dur->num;
    const std::string kind = v.getString("kind");
    if (kind == "toast") {
        const njson::Value* text = v.find("text");
        if (!text || !text->isString()) return ParseResult::BadFields;
        b.text = cleanText(text->str, kMaxToast);
        if (blank(b.text)) return ParseResult::BadFields;
        b.pkg = cleanText(v.getString("pkg"), kMaxText);
    } else if (kind == "notice") {
        b.notice = true;
        b.key = v.getString("key");
        if (b.key.empty() || b.key.size() > 32) return ParseResult::BadFields;
        for (char c : b.key)
            if (!((c >= 'a' && c <= 'z') || c == '_')) return ParseResult::BadFields;
        b.arg = cleanText(v.getString("arg"), kMaxText);
    } else {
        return ParseResult::Unsupported;
    }
    *out = b;
    return ParseResult::Ok;
}

bool BannerSlot::offer(const Banner& b, int64_t now) {
    if (b.text.empty()) return false;
    if (up && b.text == cur.text) {
        // The same text again while it shows: the banner on screen is the newer one from now on. Its time
        // starts again, its own hide ends it, and a toast that waits is older than it (Cursor mode switched
        // on, off and on again must not end with "off"). A notice that waits is said once only (Battery low):
        // it still comes.
        cur = b;
        untilMs = std::max(untilMs, now + b.durationMs);
        if (!pending.notice) hasPending = false;
        return false;
    }
    pending = b;
    hasPending = true;
    return tick(now);
}

bool BannerSlot::hide(int64_t gen, int64_t now) {
    if (hasPending && pending.gen == gen) {
        hasPending = false;
        return false;
    }
    if (up && cur.gen == gen) {
        up = false;
        tick(now);
        return true;
    }
    return false;
}

bool BannerSlot::tick(int64_t now) {
    bool changed = false;
    if (up && now >= untilMs) {
        up = false;
        changed = true;
    }
    // The next one starts kBannerGapMs after the one before at the earliest, over it if it still
    // shows.
    if (hasPending && now - lastStartMs >= kBannerGapMs) {
        cur = pending;
        hasPending = false;
        up = true;
        startMs = lastStartMs = now;
        untilMs = now + cur.durationMs;
        changed = true;
    }
    return changed;
}

std::string replyState(int64_t id, int64_t seq, const char* state, int64_t shownMs) {
    char b[96];
    snprintf(b, sizeof(b), "%lld.%lld|-|%s|%lld", (long long)id, (long long)seq, state,
             (long long)std::max<int64_t>(0, shownMs));
    return b;
}

std::string replyAnswer(int64_t id, int64_t seq, const std::string& nonce, int64_t shownMs, bool allow,
                        int64_t pressMs, bool always) {
    char b[96];
    // The nonce goes with an allow only: a deny shows another process nothing it could reuse to
    // answer allow in its place.
    snprintf(b, sizeof(b), "%lld.%lld|%s|answer|%lld|%s|%lld|always=%d", (long long)id, (long long)seq,
             allow ? nonce.c_str() : "-", (long long)std::max<int64_t>(0, shownMs), allow ? "allow" : "deny",
             (long long)std::max<int64_t>(0, pressMs), allow && always ? 1 : 0);
    return b;
}

std::string readyValue(int pid, const char* mode) {
    char b[96];
    snprintf(b, sizeof(b), "%d|%d|%s|%s", pid, kSchema, kTypes, mode);
    return b;
}

int readyPid(const std::string& v, bool* handoff) {
    if (handoff) *handoff = false;
    const size_t bar = v.find('|');
    if (bar == std::string::npos) return 0;
    int64_t pid = 0;
    if (!number(v.substr(0, bar), 10, &pid) || pid > 0x7fffffff) return 0;
    const size_t last = v.rfind('|');
    if (handoff) *handoff = v.compare(last + 1, std::string::npos, "handoff") == 0;
    return (int)pid;
}

bool nanoCmdline(const std::string& cmdline) {
    static const std::string kName = "/gammaos-nano";
    const std::string arg0 = cmdline.substr(0, cmdline.find('\0'));
    return arg0.size() >= kName.size() && arg0.compare(arg0.size() - kName.size(), kName.size(), kName) == 0;
}

bool barHit(const Rect& bar, float px, float py) {
    if (bar.w <= 0.0f || bar.h <= 0.0f) return false;
    return px >= bar.x && px < bar.x + bar.w && py >= bar.y - bar.h && py < bar.y + 2.0f * bar.h;
}

int barLevel(const Rect& bar, float px) {
    if (bar.w <= 0.0f) return 1;
    const float f = std::min(1.0f, std::max(0.0f, (px - bar.x) / bar.w));
    const int step = (int)std::lround(f * 20.0f);   // 0 to 20: 5 % each
    return 1 + step * 254 / 20;
}

void Dialog::open(const Request& r, int64_t s) {
    *this = Dialog();
    req = r;
    seq = s;
}

float Dialog::armFraction(int64_t now) const {
    if (shownMs <= 0) return 0.0f;
    return std::min(1.0f, std::max(0.0f, (float)(now - shownMs) / (float)kArmMs));
}

int Dialog::secondsLeft(int64_t now) const {
    const int64_t used = shownMs > 0 ? now - shownMs : 0;
    const int64_t left = req.timeoutMs - used;
    return left <= 0 ? 0 : (int)((left + 999) / 1000);
}

void Dialog::answer(bool allow, int64_t now) {
    if (answered) return;
    answered = true;
    allowed = allow;
    pressMs = now;
}

bool Dialog::key(Key k, int code, int value, int64_t now) {
    if (req.type == Type::Brightness) {
        // The brightness bar grants nothing: Left and Right (held too) step the level, A, B or
        // Back closes it. No arming.
        if (answered || shownMs <= 0) return false;
        if ((k == Key::Left || k == Key::Right) && value != 0) {
            adjust += k == Key::Left ? -1 : 1;
            return false;
        }
        if ((k == Key::Confirm || k == Key::Cancel) && value == 1) {
            answer(false, now);
            return true;
        }
        return false;
    }
    if (answered || shownMs <= 0 || value == 2) return false;
    if (k == Key::Cancel) {
        if (value == 1) answer(false, now);
        return answered;
    }
    if (k == Key::Confirm) {
        if (value == 1) {
            allowCode = -1;
            if (focus == Focus::Checkbox) {
                if (hasCheckbox() && armed(now)) checked = !checked;   // as a touch: not before arming
            } else if (focus == Focus::Deny) {
                answer(false, now);
            } else if (mayAllow(now)) {
                allowCode = code;   // Allow on its release
            }
            return answered;
        }
        if (value == 0 && code == allowCode) {
            allowCode = -1;
            if (focus == Focus::Allow && mayAllow(now)) answer(true, now);
            return answered;
        }
        return false;
    }
    if (value != 1 || k == Key::None) return false;
    allowCode = -1;
    if (k == Key::Left && focus == Focus::Allow) focus = Focus::Deny;
    else if (k == Key::Right && focus == Focus::Deny) focus = Focus::Allow;
    else if (k == Key::Up && focus != Focus::Checkbox && hasCheckbox()) focus = Focus::Checkbox;
    else if (k == Key::Down && focus == Focus::Checkbox) focus = Focus::Deny;
    return false;
}

bool Dialog::touchDown(Target t, int64_t now) {
    if (answered) return false;
    touchTarget = armed(now) ? t : Target::None;   // a press before arming never counts
    return false;
}

bool Dialog::touchUp(Target t, int64_t now) {
    const Target was = touchTarget;
    touchTarget = Target::None;
    if (answered || was == Target::None || t != was || !armed(now)) return false;
    if (t == Target::Allow && !mayAllow(now)) return false;
    allowCode = -1;
    if (t == Target::Checkbox) {
        if (hasCheckbox()) {
            checked = !checked;
            focus = Focus::Checkbox;
        }
    } else {
        focus = t == Target::Allow ? Focus::Allow : Focus::Deny;
        answer(t == Target::Allow, now);
    }
    return answered;
}

Layout layout(const Texts& t, float screenW, float screenH, const MeasureAt& measure) {
    const float sc = std::min(screenW / 640.0f, screenH / 480.0f);
    const float panelW = std::min(screenW * 0.92f, 560.0f * sc);
    const float maxH = std::min(screenH * 0.80f, 420.0f * sc);
    Layout best;
    for (float f = 1.0f;; f -= 0.05f) {
        if (f < kMinScale) f = kMinScale;
        const bool last = f <= kMinScale + 0.001f;
        const float pad = 16.0f * sc * f, gap = 10.0f * sc * f;
        const float titleEm = 24.0f * sc * f, bodyEm = 18.0f * sc * f, btnEm = 19.0f * sc * f,
                    footEm = 14.0f * sc * f;
        const float innerW = panelW - 2.0f * pad;
        auto at = [&](float em) { return textwrap::Measure([&measure, em](const std::string& s) { return measure(s, em); }); };
        Layout L;
        L.scale = f;
        L.buttonEm = btnEm;
        bool fits = true;
        float y = 0.0f;
        std::vector<Line> lines;
        auto add = [&](const std::string& text, float em, int role, bool centre) {
            Line ln;
            ln.text = text;
            ln.em = em;
            ln.w = measure(text, em);
            ln.role = role;
            ln.y = y;
            ln.x = centre ? (innerW - ln.w) * 0.5f : 0.0f;
            lines.push_back(ln);
        };
        // The title: at most 2 lines.
        std::vector<std::string> tl = textwrap::wrap(t.title, innerW, at(titleEm));
        if (tl.size() > 2) {
            fits = false;
            tl = textwrap::clip(tl, 2, innerW, at(titleEm));
        }
        for (const auto& s : tl) { add(s, titleEm, kTitle, true); y += titleEm * 1.25f; }
        y += gap;
        // The rows: Nano's own wrap, an untrusted value is one line cut with "...".
        for (const auto& row : t.rows) {
            std::vector<std::string> rl = textwrap::wrap(row.first, innerW, at(bodyEm));
            if (row.second && rl.size() > 1) rl = textwrap::clip(rl, 1, innerW, at(bodyEm));
            for (const auto& s : rl) {
                add(s, bodyEm, row.second ? kValue : kLabel, false);
                if (!row.second && measure(s, bodyEm) > innerW + 0.5f) fits = false;
                y += bodyEm * 1.25f;
            }
        }
        y += gap;
        // A level bar (the brightness bar), the width of the panel.
        if (t.bar >= 0.0f) {
            L.bar = {0.0f, y, innerW, bodyEm * 0.9f};
            y += bodyEm * 0.9f + gap;
        }
        // The box and its label: at most 2 lines beside the box.
        const float box = bodyEm * 1.1f;
        if (!t.check.empty()) {
            const float labelW = innerW - box - gap;
            std::vector<std::string> cl = textwrap::wrap(t.check, labelW, at(bodyEm));
            if (cl.size() > 2) {
                fits = false;
                cl = textwrap::clip(cl, 2, labelW, at(bodyEm));
            }
            const float rowH = std::max(box, (float)cl.size() * bodyEm * 1.25f);
            L.checkRow = {0.0f, y, innerW, rowH};
            L.box = {0.0f, y + (rowH - box) * 0.5f, box, box};
            float ly = y + (rowH - (float)cl.size() * bodyEm * 1.25f) * 0.5f;
            for (const auto& s : cl) {
                Line ln;
                ln.text = s;
                ln.em = bodyEm;
                ln.w = measure(s, bodyEm);
                ln.role = kCheck;
                ln.x = box + gap;
                ln.y = ly + bodyEm * 0.1f;
                lines.push_back(ln);
                ly += bodyEm * 1.25f;
            }
            y += rowH + gap;
        }
        // The buttons, side by side; one alone (no allow text) in the middle.
        const float bh = btnEm * 1.9f;
        const float bw = std::max(measure(t.deny, btnEm), measure(t.allow, btnEm)) + 2.0f * pad * 1.5f;
        if (t.allow.empty()) {
            if (bw > innerW) fits = false;
            const float bwUsed = std::min(bw, innerW);
            L.deny = {(innerW - bwUsed) * 0.5f, y, bwUsed, bh};
            L.allow = {0.0f, y, 0.0f, 0.0f};
        } else {
            if (2.0f * bw + gap > innerW) fits = false;
            const float bwUsed = std::min(bw, (innerW - gap) * 0.5f);
            const float bx = (innerW - (2.0f * bwUsed + gap)) * 0.5f;
            L.deny = {bx, y, bwUsed, bh};
            L.allow = {bx + bwUsed + gap, y, bwUsed, bh};
        }
        y += bh + gap * 0.6f;
        if (!t.footer.empty()) {
            add(t.footer, footEm, kFooter, true);
            if (lines.back().w > innerW + 0.5f) fits = false;   // one line: a long one makes the dialog smaller
            y += footEm * 1.3f;
        }
        const float panelH = y + 2.0f * pad;
        if (panelH > maxH) fits = false;
        if (fits || last) {
            // Into screen coordinates, centred.
            const float px = (screenW - panelW) * 0.5f, py = (screenH - std::min(panelH, screenH)) * 0.5f;
            L.panel = {px, py, panelW, panelH};
            const float ox = px + pad, oy = py + pad;
            for (auto& ln : lines) { ln.x += ox; ln.y += oy; }
            for (Rect* r : {&L.box, &L.deny, &L.allow, &L.checkRow, &L.bar}) { r->x += ox; r->y += oy; }
            L.lines = std::move(lines);
            L.fits = fits;
            return L;
        }
    }
}

BannerLayout bannerLayout(const std::string& text, float screenW, float screenH, const MeasureAt& measure) {
    const float sc = std::min(screenW / 640.0f, screenH / 480.0f);
    const float em = 18.0f * sc, pad = 12.0f * sc, margin = 24.0f * sc, lineH = em * 1.25f;
    const float maxW = std::min(screenW * 0.9f, 600.0f * sc);
    const float innerMax = maxW - 2.0f * pad;
    const textwrap::Measure at = [&measure, em](const std::string& s) { return measure(s, em); };
    std::vector<std::string> ls = textwrap::wrap(text, innerMax, at);
    BannerLayout B;
    B.fits = !ls.empty() && ls.size() <= (size_t)kBannerLines;
    if (ls.size() > (size_t)kBannerLines) ls = textwrap::clip(ls, kBannerLines, innerMax, at);
    float w = 0.0f;
    for (const auto& s : ls) w = std::max(w, measure(s, em));
    if (w > innerMax + 0.5f) B.fits = false;
    const float boxW = std::min(maxW, w + 2.0f * pad);
    const float boxH = (float)ls.size() * lineH + 2.0f * pad;
    B.box = {(screenW - boxW) * 0.5f, screenH - margin - boxH, boxW, boxH};
    float y = B.box.y + pad;
    for (const auto& s : ls) {
        Line ln;
        ln.text = s;
        ln.em = em;
        ln.w = measure(s, em);
        ln.role = kLabel;
        ln.x = B.box.x + (boxW - ln.w) * 0.5f;
        ln.y = y + (lineH - em) * 0.5f;
        B.lines.push_back(ln);
        y += lineH;
    }
    return B;
}

}  // namespace nanoprompt
}  // namespace android
