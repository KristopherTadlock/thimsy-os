// Nano mode's pop-ups (NanoPrompt): the request and its checks, the replies, the press rule and the
// 640x480 layout (nano_systemui_plan.md 5.2.4, 5.2.5).
#include <gtest/gtest.h>

#include <string>

#include "NanoPrompt.h"

using namespace android;
using namespace android::nanoprompt;

namespace {

const char* kFp = "AB:CD:EF:01:23:45:67:89:AB:CD:EF:01:23:45:67:89";

std::string wifiJson(int64_t id, const std::string& ssid = "Home", const std::string& extra = "") {
    return "{\"v\":1,\"id\":" + std::to_string(id) +
           ",\"nonce\":\"9c1f02e4a7b35d11\",\"type\":\"adb_wifi\",\"timeout_ms\":60000,\"display\":0,"
           "\"args\":{\"ssid\":\"" + ssid + "\",\"bssid\":\"aa:bb:cc:dd:ee:ff\"},\"requester\":null,"
           "\"checkbox\":{\"id\":\"always\",\"checked\":true},\"options\":[\"deny\",\"allow\"],"
           "\"default\":\"deny\"" + extra + "}";
}

std::string usbJson(int64_t id, const std::string& fp) {
    return "{\"v\":1,\"id\":" + std::to_string(id) +
           ",\"nonce\":\"0123456789abcdef\",\"type\":\"adb_usb\",\"timeout_ms\":60000,\"display\":0,"
           "\"args\":{\"fingerprint\":\"" + fp + "\"},\"requester\":null,"
           "\"checkbox\":{\"id\":\"always\",\"checked\":false},\"options\":[\"deny\",\"allow\"],"
           "\"default\":\"deny\"}";
}

// A dialog shown at t=1000.
Dialog shown(bool checkbox = true) {
    Request r;
    r.id = 7;
    r.nonce = "0123456789abcdef";
    r.type = Type::AdbUsb;
    r.timeoutMs = 60000;
    r.checkbox = checkbox;
    Dialog d;
    d.open(r, 1);
    d.shownMs = 1000;
    return d;
}

constexpr int A = 0x130, B = 0x131;

// 10 px an em-pixel per 18 px of em: a stand-in for measureText.
float measure(const std::string& s, float em) {
    size_t n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80;
    return (float)n * em * 0.55f;
}

}  // namespace

TEST(Prompt, ParsesTheRequestProperty) {
    EXPECT_EQ(parseReq("").kind, ReqValue::Empty);
    EXPECT_EQ(parseReq("cancel").kind, ReqValue::CancelAll);
    ReqValue r = parseReq("73104.2");
    EXPECT_EQ(r.kind, ReqValue::Show);
    EXPECT_EQ(r.id, 73104);
    EXPECT_EQ(r.seq, 2);
    r = parseReq("73104.2|cancel");
    EXPECT_EQ(r.kind, ReqValue::Cancel);
    EXPECT_EQ(r.id, 73104);
    for (const char* bad : {"73104", "73104.", ".2", "0.1", "1.0", "1.2|x", "1.2|cancelx", "a.1", "1.2.3",
                            "1234567890123.1"})
        EXPECT_EQ(parseReq(bad).kind, ReqValue::Bad);
}

TEST(Prompt, ReadsAValidRequest) {
    Request r;
    ASSERT_EQ(parseRequest(wifiJson(42), 42, &r), ParseResult::Ok);
    EXPECT_EQ(r.type, Type::AdbWifi);
    EXPECT_EQ(r.ssid, "Home");
    EXPECT_EQ(r.bssid, "aa:bb:cc:dd:ee:ff");
    EXPECT_EQ(r.timeoutMs, 60000);
    EXPECT_TRUE(r.checkbox);
    ASSERT_EQ(parseRequest(usbJson(43, "ab:cd:ef:01:23:45:67:89:ab:cd:ef:01:23:45:67:89"), 43, &r),
              ParseResult::Ok);
    EXPECT_EQ(r.type, Type::AdbUsb);
    EXPECT_EQ(r.fingerprint, kFp);
}

TEST(Prompt, RefusesABadRequest) {
    Request r;
    EXPECT_EQ(parseRequest("{", 1, &r), ParseResult::BadJson);
    EXPECT_EQ(parseRequest("[1]", 1, &r), ParseResult::BadJson);
    std::string v2 = wifiJson(1);
    v2.replace(v2.find("\"v\":1"), 5, "\"v\":2");
    EXPECT_EQ(parseRequest(v2, 1, &r), ParseResult::BadVersion);
    EXPECT_EQ(parseRequest(wifiJson(1), 2, &r), ParseResult::WrongId);
    std::string other = wifiJson(1);
    other.replace(other.find("adb_wifi"), 8, "usb_perm");
    EXPECT_EQ(parseRequest(other, 1, &r), ParseResult::Unsupported);
    EXPECT_EQ(parseRequest(usbJson(1, "AB:CD"), 1, &r), ParseResult::BadFields);
    std::string bssid = wifiJson(1);
    bssid.replace(bssid.find("aa:bb:cc:dd:ee:ff"), 17, "aa:bb:cc:dd:ee:f;");
    EXPECT_EQ(parseRequest(bssid, 1, &r), ParseResult::BadFields);
    std::string def = wifiJson(1);
    def.replace(def.find("\"default\":\"deny\""), 16, "\"default\":\"allow\"");
    EXPECT_EQ(parseRequest(def, 1, &r), ParseResult::BadFields);
    std::string opts = wifiJson(1);
    opts.replace(opts.find("[\"deny\",\"allow\"]"), 16, "[\"allow\",\"deny\"]");
    EXPECT_EQ(parseRequest(opts, 1, &r), ParseResult::BadFields);
    std::string nonce = wifiJson(1);
    nonce.replace(nonce.find("9c1f02e4a7b35d11"), 16, "9C1F02E4A7B35D11");
    EXPECT_EQ(parseRequest(nonce, 1, &r), ParseResult::BadFields);
}

TEST(Prompt, UntrustedTextIsCleanedAndCut) {
    EXPECT_EQ(cleanText("a\nb\tc\x7f" "d", 64), "abcd");
    EXPECT_EQ(cleanText("x\xe2\x80\xae" "y\xe2\x81\xa6" "z", 64), "xyz");   // U+202E, U+2066
    EXPECT_EQ(cleanText("ok\xc0\xaf\xed\xa0\x80!", 64), "ok!");            // overlong '/', a surrogate
    EXPECT_EQ(cleanText(std::string(100, 'a'), 64).size(), 64u);
    EXPECT_EQ(cleanText("\xc3\xa9t\xc3\xa9", 2), "\xc3\xa9t");
    Request r;
    ASSERT_EQ(parseRequest(wifiJson(5, std::string(80, 'S')), 5, &r), ParseResult::Ok);
    EXPECT_EQ(r.ssid.size(), kMaxText);
    ASSERT_EQ(parseRequest(wifiJson(6, "a\\u000ab\\u202ec"), 6, &r), ParseResult::Ok);
    EXPECT_EQ(r.ssid, "abc");
}

TEST(Prompt, RepliesFitTheProperty) {
    EXPECT_EQ(replyState(73104, 2, "shown", 12345), "73104.2|-|shown|12345");
    EXPECT_EQ(replyState(73104, 3, "busy", 0), "73104.3|-|busy|0");
    EXPECT_EQ(replyAnswer(7, 1, "0123456789abcdef", 1000, true, 1700, true),
              "7.1|0123456789abcdef|answer|1000|allow|1700|always=1");
    // A deny carries no nonce.
    EXPECT_EQ(replyAnswer(7, 1, "0123456789abcdef", 1000, false, 1100, true),
              "7.1|-|answer|1000|deny|1100|always=0");
    const std::string longest =
            replyAnswer(999999999999LL, 999999999, "0123456789abcdef", 9999999999999LL, true, 9999999999999LL, true);
    EXPECT_LE(longest.size(), 91u);
    bool handoff = false;
    EXPECT_EQ(readyPid(readyValue(1234, "overlay"), &handoff), 1234);
    EXPECT_FALSE(handoff);
    EXPECT_EQ(readyPid(readyValue(77, "handoff"), &handoff), 77);
    EXPECT_TRUE(handoff);
    EXPECT_EQ(readyValue(77, "home"), "77|1|adb_wifi,adb_usb,usb_permission,battery_saver,brightness|home");
    EXPECT_LE(readyValue(4194304, "handoff").size(), 91u);
    EXPECT_EQ(readyPid("", &handoff), 0);
}

TEST(Prompt, FocusStartsOnDenyUnticked) {
    Dialog d = shown();
    EXPECT_EQ(d.focus, Focus::Deny);
    EXPECT_FALSE(d.checked);
    // A ticked box in the request is not honoured.
    Request r;
    ASSERT_EQ(parseRequest(wifiJson(9), 9, &r), ParseResult::Ok);
    d.open(r, 1);
    EXPECT_FALSE(d.checked);
    EXPECT_EQ(d.focus, Focus::Deny);
}

TEST(Prompt, NothingBeforeTheFirstFrame) {
    Dialog d = shown();
    d.shownMs = 0;
    EXPECT_FALSE(d.key(Key::Cancel, B, 1, 5000));
    EXPECT_FALSE(d.answered);
    EXPECT_FALSE(d.armed(5000));
}

TEST(Prompt, AllowNeedsAPressAndReleaseAfterArming) {
    Dialog d = shown();
    d.key(Key::Right, 0, 1, 1100);
    EXPECT_EQ(d.focus, Focus::Allow);
    // Pressed before arming (600 ms): its release does nothing.
    EXPECT_FALSE(d.key(Key::Confirm, A, 1, 1500));
    EXPECT_FALSE(d.key(Key::Confirm, A, 0, 1700));
    EXPECT_FALSE(d.answered);
    // A key held from before the dialog opened: only its release comes.
    EXPECT_FALSE(d.key(Key::Confirm, A, 0, 1800));
    EXPECT_FALSE(d.answered);
    // Repeats are not presses.
    EXPECT_FALSE(d.key(Key::Confirm, A, 2, 1900));
    // A fresh press and release after arming.
    EXPECT_FALSE(d.key(Key::Confirm, A, 1, 2000));
    EXPECT_FALSE(d.answered);
    EXPECT_TRUE(d.key(Key::Confirm, A, 0, 2100));
    EXPECT_TRUE(d.allowed);
    EXPECT_EQ(d.pressMs, 2100);
}

TEST(Prompt, MovingAwayDropsAPendingAllow) {
    Dialog d = shown();
    d.key(Key::Right, 0, 1, 1700);
    d.key(Key::Confirm, A, 1, 1800);
    d.key(Key::Left, 0, 1, 1850);
    EXPECT_FALSE(d.key(Key::Confirm, A, 0, 1900));
    EXPECT_FALSE(d.answered);
    // Another key's release does not complete it either.
    d.key(Key::Right, 0, 1, 2000);
    d.key(Key::Confirm, A, 1, 2100);
    EXPECT_FALSE(d.key(Key::Confirm, 0x1c, 0, 2200));
    EXPECT_FALSE(d.answered);
}

TEST(Prompt, BAndDenyAnswerAtOnce) {
    Dialog d = shown();
    EXPECT_TRUE(d.key(Key::Cancel, B, 1, 1010));
    EXPECT_FALSE(d.allowed);
    Dialog e = shown();
    EXPECT_TRUE(e.key(Key::Confirm, A, 1, 1020));   // focus on Deny
    EXPECT_FALSE(e.allowed);
    EXPECT_EQ(replyAnswer(7, 1, e.req.nonce, e.shownMs, e.allowed, e.pressMs, true).find("deny") != std::string::npos,
              true);
    EXPECT_EQ(replyAnswer(7, 1, e.req.nonce, e.shownMs, e.allowed, e.pressMs, true).find(e.req.nonce),
              std::string::npos);
}

TEST(Prompt, OnlyANanoProcessOwnsThePopUps) {
    using namespace std::string_literals;
    EXPECT_TRUE(nanoCmdline("/system/bin/gammaos-nano\0--overlay\0"s));
    EXPECT_TRUE(nanoCmdline("/system/bin/gammaos-nano"));
    EXPECT_FALSE(nanoCmdline("/system/bin/gammaos-nano-scrape\0"s));
    EXPECT_FALSE(nanoCmdline("sh\0/system/bin/gammaos-nano\0"s));
    EXPECT_FALSE(nanoCmdline("gammaos-nano"));
    EXPECT_FALSE(nanoCmdline(""));
}

TEST(Prompt, TheBoxTogglesAndCountsOnlyWithAllow) {
    Dialog d = shown();
    d.key(Key::Up, 0, 1, 1100);
    EXPECT_EQ(d.focus, Focus::Checkbox);
    d.key(Key::Confirm, A, 1, 1700);
    d.key(Key::Confirm, A, 0, 1750);
    EXPECT_TRUE(d.checked);
    EXPECT_FALSE(d.answered);
    d.key(Key::Down, 0, 1, 1800);
    EXPECT_EQ(d.focus, Focus::Deny);
    d.key(Key::Confirm, A, 1, 1900);
    EXPECT_TRUE(d.answered);
    EXPECT_FALSE(d.allowed);
    EXPECT_NE(replyAnswer(7, 1, d.req.nonce, d.shownMs, d.allowed, d.pressMs, d.checked).find("always=0"),
              std::string::npos);
    // No box: Up stays on the buttons.
    Dialog n = shown(false);
    n.key(Key::Up, 0, 1, 1100);
    EXPECT_EQ(n.focus, Focus::Deny);
}

TEST(Prompt, TouchNeedsPressAndLiftAfterArming) {
    Dialog d = shown();
    d.touchDown(Target::Allow, 1500);   // before arming
    EXPECT_FALSE(d.touchUp(Target::Allow, 1700));
    EXPECT_FALSE(d.answered);
    d.touchDown(Target::Allow, 1700);
    EXPECT_FALSE(d.touchUp(Target::Deny, 1800));   // lifted outside
    EXPECT_FALSE(d.answered);
    d.touchDown(Target::Checkbox, 1900);
    d.touchUp(Target::Checkbox, 1950);
    EXPECT_TRUE(d.checked);
    d.touchDown(Target::Allow, 2000);
    EXPECT_TRUE(d.touchUp(Target::Allow, 2050));
    EXPECT_TRUE(d.allowed);
}

TEST(Prompt, ArmingAndExpiry) {
    Dialog d = shown();
    EXPECT_FALSE(d.armed(1599));
    EXPECT_TRUE(d.armed(1600));
    EXPECT_NEAR(d.armFraction(1300), 0.5f, 0.001f);
    EXPECT_EQ(d.secondsLeft(1000), 60);
    EXPECT_EQ(d.secondsLeft(31500), 30);
    EXPECT_EQ(d.secondsLeft(61000), 0);
    EXPECT_FALSE(d.expired(62999));
    EXPECT_TRUE(d.expired(63000));   // the timeout plus 2 s after the first frame
}

TEST(Prompt, LayoutFits640x480WithLongestValues) {
    Texts t;
    t.title = "Allow wireless debugging on this network?";
    t.rows = {{"Network name (SSID)", false}, {std::string(32, 'W'), true},
              {"Wi-Fi address (BSSID)", false}, {"aa:bb:cc:dd:ee:ff", true}};
    t.check = "Always allow on this network";
    t.deny = "Deny";
    t.allow = "Allow";
    t.footer = "60 s left";
    for (auto wh : {std::make_pair(640.0f, 480.0f), std::make_pair(720.0f, 720.0f), std::make_pair(1920.0f, 1080.0f),
                    std::make_pair(480.0f, 640.0f)}) {
        const Layout L = layout(t, wh.first, wh.second, measure);
        EXPECT_TRUE(L.fits);
        EXPECT_GE(L.panel.x, 0.0f);
        EXPECT_GE(L.panel.y, 0.0f);
        EXPECT_LE(L.panel.x + L.panel.w, wh.first);
        EXPECT_LE(L.panel.y + L.panel.h, wh.second);
        for (const auto& ln : L.lines) {
            EXPECT_GE(ln.x, L.panel.x);
            EXPECT_LE(ln.x + ln.w, L.panel.x + L.panel.w + 0.5f);
            EXPECT_LE(ln.y + ln.em, L.panel.y + L.panel.h);
        }
        for (const Rect* r : {&L.deny, &L.allow, &L.box}) {
            EXPECT_GE(r->x, L.panel.x);
            EXPECT_LE(r->x + r->w, L.panel.x + L.panel.w);
            EXPECT_LE(r->y + r->h, L.panel.y + L.panel.h);
        }
        EXPECT_LT(L.deny.x + L.deny.w, L.allow.x);
        int checkLines = 0;
        for (const auto& ln : L.lines) checkLines += ln.role == kCheck;
        EXPECT_LE(checkLines, 2);
    }
}

TEST(Prompt, LongValuesAreCutFirst) {
    Texts t;
    t.title = "Allow USB debugging?";
    t.rows = {{"The computer's RSA key fingerprint is:", false}, {std::string(200, 'X'), true}};
    t.check = "Always allow from this computer";
    t.deny = "Deny";
    t.allow = "Allow";
    const Layout L = layout(t, 640, 480, measure);
    EXPECT_TRUE(L.fits);
    EXPECT_EQ(L.scale, 1.0f);   // a value never makes the dialog smaller
    int values = 0;
    for (const auto& ln : L.lines) {
        if (ln.role != kValue) continue;
        values++;
        EXPECT_NE(ln.text.find("..."), std::string::npos);
    }
    EXPECT_EQ(values, 1);
}

TEST(Prompt, TooMuchTextShrinksThenClips) {
    Texts t;
    t.title = std::string(400, 'T');
    t.rows = {{std::string(2000, 'b'), false}};
    t.check = "c";
    t.deny = "Deny";
    t.allow = "Allow";
    const Layout L = layout(t, 640, 480, measure);
    EXPECT_FALSE(L.fits);
    EXPECT_NEAR(L.scale, kMinScale, 0.001f);
    int titles = 0;
    for (const auto& ln : L.lines) titles += ln.role == kTitle;
    EXPECT_EQ(titles, 2);
}

// ---- Phases 2-5 (nano_systemui_plan.md): USB permission, Battery Saver, the brightness bar, banners ----

namespace {

std::string usbPermJson(int64_t id, const std::string& pkg, const std::string& extra = "") {
    return "{\"v\":1,\"id\":" + std::to_string(id) +
           ",\"nonce\":\"0123456789abcdef\",\"type\":\"usb_permission\",\"timeout_ms\":30000,\"display\":0,"
           "\"args\":{\"app_label\":\"Dolphin\\u000a\\u202eEmu\",\"app_pkg\":\"" + pkg +
           "\",\"kind\":\"device\",\"device\":\"WUP-028\",\"audio_warning\":\"1\"},\"requester\":null" + extra +
           ",\"options\":[\"deny\",\"allow\"],\"default\":\"deny\"}";
}

std::string plainJson(int64_t id, const char* type) {
    return "{\"v\":1,\"id\":" + std::to_string(id) + ",\"nonce\":\"0123456789abcdef\",\"type\":\"" + type +
           "\",\"timeout_ms\":30000,\"display\":0,\"args\":{},\"requester\":null,"
           "\"options\":[\"deny\",\"allow\"],\"default\":\"deny\"}";
}

Dialog shownOf(Type type) {
    Dialog d = shown(false);
    d.req.type = type;
    return d;
}

}  // namespace

TEST(Prompt, ReadsAUsbPermissionRequest) {
    Request r;
    ASSERT_EQ(parseRequest(usbPermJson(50, "org.dolphinemu.dolphinemu"), 50, &r), ParseResult::Ok);
    EXPECT_EQ(r.type, Type::UsbPermission);
    EXPECT_EQ(r.appLabel, "DolphinEmu");   // the line break and the bidi override are gone
    EXPECT_EQ(r.appPkg, "org.dolphinemu.dolphinemu");
    EXPECT_EQ(r.device, "WUP-028");
    EXPECT_FALSE(r.accessory);
    EXPECT_TRUE(r.audioWarning);
    EXPECT_FALSE(r.checkbox);
    EXPECT_EQ(r.timeoutMs, 30000);
    // The package is shown whole under the label: it must be a package name.
    EXPECT_EQ(parseRequest(usbPermJson(51, "org.evil app"), 51, &r), ParseResult::BadFields);
    EXPECT_EQ(parseRequest(usbPermJson(52, ""), 52, &r), ParseResult::BadFields);
    EXPECT_EQ(parseRequest(usbPermJson(53, std::string(300, 'a')), 53, &r), ParseResult::BadFields);
    // No "Always" box for USB permission in Nano mode (D21).
    EXPECT_EQ(parseRequest(usbPermJson(54, "a.b", ",\"checkbox\":{\"id\":\"always\",\"checked\":false}"), 54, &r),
              ParseResult::BadFields);
    std::string acc = usbPermJson(55, "a.b");
    acc.replace(acc.find("\"device\",\"device\""), 17, "\"accessory\",\"device\"");
    ASSERT_EQ(parseRequest(acc, 55, &r), ParseResult::Ok);
    EXPECT_TRUE(r.accessory);
    std::string kind = usbPermJson(56, "a.b");
    kind.replace(kind.find("\"device\",\"device\""), 17, "\"printer\",\"device\"");
    EXPECT_EQ(parseRequest(kind, 56, &r), ParseResult::BadFields);
    EXPECT_TRUE(validPackage("com.android.settings"));
    EXPECT_FALSE(validPackage(".x"));
    EXPECT_FALSE(validPackage("a/b"));
}

TEST(Prompt, ReadsBatterySaverAndBrightness) {
    Request r;
    ASSERT_EQ(parseRequest(plainJson(60, "battery_saver"), 60, &r), ParseResult::Ok);
    EXPECT_EQ(r.type, Type::BatterySaver);
    EXPECT_EQ(r.saverLevel, 0);   // turn on now
    ASSERT_EQ(parseRequest(plainJson(61, "brightness"), 61, &r), ParseResult::Ok);
    EXPECT_EQ(r.type, Type::Brightness);
}

TEST(Prompt, ReadsTheBatterySaverSchedule) {
    // Settings' "Based on percentage", the first time: the level it sets, 10 to 75 %.
    auto schedule = [](int64_t id, const std::string& level) {
        std::string j = plainJson(id, "battery_saver");
        j.replace(j.find("\"args\":{}"), 9, "\"args\":{\"level\":" + level + "}");
        return j;
    };
    Request r;
    ASSERT_EQ(parseRequest(schedule(62, "\"20\""), 62, &r), ParseResult::Ok);
    EXPECT_EQ(r.type, Type::BatterySaver);
    EXPECT_EQ(r.saverLevel, 20);
    for (const char* bad : {"\"5\"", "\"80\"", "\"020\"", "\"2x\"", "\"\"", "20"})
        EXPECT_EQ(parseRequest(schedule(63, bad), 63, &r), ParseResult::BadFields);
}

TEST(Prompt, TheBrightnessBarByTouch) {
    Rect bar;
    bar.x = 100; bar.y = 200; bar.w = 200; bar.h = 10;
    EXPECT_EQ(barLevel(bar, 100), 1);      // the left end: the lowest level, never off
    EXPECT_EQ(barLevel(bar, 300), 255);    // the right end
    EXPECT_EQ(barLevel(bar, 50), 1);       // past the ends: the end
    EXPECT_EQ(barLevel(bar, 400), 255);
    EXPECT_EQ(barLevel(bar, 200), 128);    // the middle
    EXPECT_EQ(barLevel(bar, 201), 128);    // 5 % steps: a small move changes nothing
    EXPECT_EQ(barLevel(bar, 210), 1 + 11 * 254 / 20);
    EXPECT_TRUE(barHit(bar, 150, 205));
    EXPECT_TRUE(barHit(bar, 150, 192));    // its own height above and below
    EXPECT_TRUE(barHit(bar, 150, 219));
    EXPECT_FALSE(barHit(bar, 150, 221));
    EXPECT_FALSE(barHit(bar, 99, 205));
    EXPECT_FALSE(barHit(Rect(), 0, 0));    // no bar
    Dialog d = shownOf(Type::Brightness);
    d.barDrag = true;
    d.open(d.req, 2);
    EXPECT_FALSE(d.barDrag);               // a new pop-up starts without a drag
}

TEST(Prompt, TurnOnNeedsTheSamePressAsAllow) {
    // Battery Saver's "Turn on" is the Allow button: arming, a press and its release, focus first.
    Dialog d = shownOf(Type::BatterySaver);
    EXPECT_TRUE(d.key(Key::Confirm, A, 1, 1700));   // focus on Cancel: answered, not allowed
    EXPECT_FALSE(d.allowed);
    Dialog e = shownOf(Type::BatterySaver);
    e.key(Key::Right, 0, 1, 1100);
    EXPECT_FALSE(e.key(Key::Confirm, A, 1, 1500));   // before arming
    EXPECT_FALSE(e.key(Key::Confirm, A, 0, 1550));
    EXPECT_FALSE(e.answered);
    e.key(Key::Confirm, A, 1, 1700);
    EXPECT_TRUE(e.key(Key::Confirm, A, 0, 1750));
    EXPECT_TRUE(e.allowed);
}

TEST(Prompt, TheBrightnessBarStepsAndCloses) {
    Dialog d = shownOf(Type::Brightness);
    EXPECT_FALSE(d.key(Key::Left, 0, 1, 1010));      // no arming: it grants nothing
    EXPECT_FALSE(d.key(Key::Left, 0, 2, 1100));      // held: repeats step too
    EXPECT_FALSE(d.key(Key::Right, 0, 1, 1200));
    EXPECT_EQ(d.adjust, -1);
    EXPECT_FALSE(d.key(Key::Left, 0, 0, 1300));      // a release is no step
    EXPECT_EQ(d.adjust, -1);
    EXPECT_FALSE(d.key(Key::Up, 0, 1, 1400));
    EXPECT_FALSE(d.answered);
    EXPECT_TRUE(d.key(Key::Cancel, B, 1, 1500));
    EXPECT_FALSE(d.allowed);
    Dialog e = shownOf(Type::Brightness);
    EXPECT_TRUE(e.key(Key::Confirm, A, 1, 1010));    // A on Done
    EXPECT_FALSE(e.allowed);
    Dialog f = shownOf(Type::Brightness);
    f.shownMs = 0;
    EXPECT_FALSE(f.key(Key::Left, 0, 1, 1000));      // not before its first frame
    EXPECT_EQ(f.adjust, 0);
}

TEST(Prompt, OneButtonAndABar) {
    Texts t;
    t.title = "Brightness";
    t.bar = 0.5f;
    t.deny = "Done";
    t.footer = "Left and Right change it";
    for (auto wh : {std::make_pair(640.0f, 480.0f), std::make_pair(480.0f, 640.0f), std::make_pair(1920.0f, 1080.0f)}) {
        const Layout L = layout(t, wh.first, wh.second, measure);
        EXPECT_TRUE(L.fits);
        EXPECT_GT(L.bar.w, 0.0f);
        EXPECT_GE(L.bar.x, L.panel.x);
        EXPECT_LE(L.bar.x + L.bar.w, L.panel.x + L.panel.w);
        EXPECT_LE(L.bar.y + L.bar.h, L.deny.y);
        EXPECT_EQ(L.allow.w, 0.0f);                  // no Allow to tap
        EXPECT_NEAR(L.deny.x + L.deny.w * 0.5f, L.panel.x + L.panel.w * 0.5f, 1.0f);   // centred
        EXPECT_FALSE(L.allow.contains(L.allow.x, L.allow.y));
    }
}

TEST(Prompt, UsbPermissionFits640x480WithLongestValues) {
    Texts t;
    t.title = "Allow an app to use a USB device?";
    t.rows = {{"App", false}, {std::string(64, 'W'), true}, {"org.example." + std::string(60, 'w'), true},
              {"USB device", false}, {std::string(64, 'W'), true}, {"It could record audio through this device.", false}};
    t.deny = "Deny";
    t.allow = "Allow";
    t.footer = "30 s left";
    const Layout L = layout(t, 640, 480, measure);
    EXPECT_TRUE(L.fits);
    EXPECT_LE(L.panel.y + L.panel.h, 480.0f);
}

TEST(Prompt, ReadsBanners) {
    int64_t gen = 0;
    bool hide = false;
    EXPECT_TRUE(parseToastProp("77", &gen, &hide));
    EXPECT_EQ(gen, 77);
    EXPECT_FALSE(hide);
    EXPECT_TRUE(parseToastProp("77|hide", &gen, &hide));
    EXPECT_TRUE(hide);
    for (const char* bad : {"", "0", "77|", "77|show", "x", "1234567890123"}) EXPECT_FALSE(parseToastProp(bad, &gen, &hide));
    Banner b;
    ASSERT_EQ(parseToast("{\"v\":1,\"gen\":77,\"kind\":\"toast\",\"text\":\"Hi\\u000a\\u202ethere\",\"pkg\":\"com.x\","
                         "\"duration_ms\":2000}", 77, &b), ParseResult::Ok);
    EXPECT_FALSE(b.notice);
    EXPECT_EQ(b.text, "Hithere");
    EXPECT_EQ(b.durationMs, 2000);
    EXPECT_EQ(parseToast("{\"v\":1,\"gen\":77,\"kind\":\"toast\",\"text\":\"a\",\"duration_ms\":2000}", 78, &b),
              ParseResult::WrongId);
    EXPECT_EQ(parseToast("{\"v\":1,\"gen\":77,\"kind\":\"toast\",\"text\":\"\",\"duration_ms\":2000}", 77, &b),
              ParseResult::BadFields);
    EXPECT_EQ(parseToast("{\"v\":1,\"gen\":77,\"kind\":\"toast\",\"text\":\"a\",\"duration_ms\":60000}", 77, &b),
              ParseResult::BadFields);
    EXPECT_EQ(parseToast("{\"v\":1,\"gen\":77,\"kind\":\"modal\",\"text\":\"a\",\"duration_ms\":2000}", 77, &b),
              ParseResult::Unsupported);
    ASSERT_EQ(parseToast("{\"v\":1,\"gen\":78,\"kind\":\"notice\",\"key\":\"battery_low\",\"arg\":\"15\","
                         "\"duration_ms\":4000}", 78, &b), ParseResult::Ok);
    EXPECT_TRUE(b.notice);
    EXPECT_EQ(b.key, "battery_low");
    EXPECT_EQ(b.arg, "15");
    EXPECT_EQ(parseToast("{\"v\":1,\"gen\":78,\"kind\":\"notice\",\"key\":\"%s\",\"duration_ms\":4000}", 78, &b),
              ParseResult::BadFields);   // a key, never a format
    std::string longText = "{\"v\":1,\"gen\":79,\"kind\":\"toast\",\"text\":\"" + std::string(500, 'x') +
                           "\",\"duration_ms\":2000}";
    ASSERT_EQ(parseToast(longText, 79, &b), ParseResult::Ok);
    EXPECT_EQ(b.text.size(), kMaxToast);
}

TEST(Prompt, OneBannerAtATime) {
    BannerSlot s;
    Banner a;
    a.gen = 1;
    a.text = "first";
    a.durationMs = 2000;
    EXPECT_TRUE(s.offer(a, 1000));
    EXPECT_TRUE(s.up);
    Banner dup = a;
    dup.gen = 2;
    EXPECT_FALSE(s.offer(dup, 1100));                // the same text again: no second banner
    EXPECT_FALSE(s.hasPending);
    Banner b = a;
    b.gen = 3;
    b.text = "second";
    EXPECT_FALSE(s.offer(b, 1500));                  // waits for the 2 s gap
    EXPECT_TRUE(s.hasPending);
    Banner c = b;
    c.gen = 4;
    c.text = "third";
    s.offer(c, 1600);                                // the newest waiting one wins
    EXPECT_EQ(s.pending.gen, 4);
    EXPECT_FALSE(s.tick(2999));
    EXPECT_TRUE(s.tick(3000));                       // 2 s after the first started
    EXPECT_EQ(s.cur.text, "third");
    EXPECT_EQ(s.untilMs, 5000);
    EXPECT_FALSE(s.hide(1, 3100));                   // an old one's hide changes nothing
    EXPECT_TRUE(s.up);
    EXPECT_TRUE(s.hide(4, 3200));                    // the app cancelled it
    EXPECT_FALSE(s.up);
    Banner d = a;
    d.gen = 5;
    d.text = "fourth";
    d.durationMs = 500;
    EXPECT_FALSE(s.offer(d, 3300));                  // still within 2 s of the last start
    EXPECT_TRUE(s.tick(5000));
    EXPECT_TRUE(s.up);
    EXPECT_TRUE(s.tick(5500));                       // its time is up
    EXPECT_FALSE(s.up);
}

TEST(Prompt, BannersFitAndLongToastsAreCut) {
    for (auto wh : {std::make_pair(640.0f, 480.0f), std::make_pair(480.0f, 640.0f), std::make_pair(720.0f, 720.0f),
                    std::make_pair(1920.0f, 1080.0f)}) {
        const BannerLayout B = bannerLayout("Screen capture isn't available in Nano mode", wh.first, wh.second, measure);
        EXPECT_TRUE(B.fits);
        EXPECT_GE(B.box.x, 0.0f);
        EXPECT_LE(B.box.x + B.box.w, wh.first);
        EXPECT_LE(B.box.y + B.box.h, wh.second);
        for (const auto& ln : B.lines) {
            EXPECT_GE(ln.x, B.box.x);
            EXPECT_LE(ln.x + ln.w, B.box.x + B.box.w + 0.5f);
        }
    }
    const BannerLayout L = bannerLayout(std::string(150, 'x') + " " + std::string(150, 'y'), 640, 480, measure);
    EXPECT_FALSE(L.fits);
    ASSERT_EQ(L.lines.size(), (size_t)kBannerLines);
    EXPECT_NE(L.lines.back().text.find("..."), std::string::npos);
    EXPECT_TRUE(bannerLayout("", 640, 480, measure).lines.empty());
}

// A banner already there at a start is from before, except the one written for that start: the notice that
// the game a switch was to start never did, which the home says once.
TEST(Prompt, TheLaunchFailedNoticeIsShownAtTheHomesStartOnce) {
    Banner b;
    b.gen = 7;
    b.notice = true;
    b.key = kLaunchFailedKey;
    EXPECT_TRUE(shownAtStart(b, /*overlay=*/false, ""));
    EXPECT_TRUE(shownAtStart(b, false, "6"));      // an older one was shown
    EXPECT_FALSE(shownAtStart(b, false, "7"));     // shown by the last start
    EXPECT_FALSE(shownAtStart(b, true, ""));       // the overlay is not the home
    b.key = "saved";
    EXPECT_FALSE(shownAtStart(b, false, ""));      // another notice, from before
    b.key = kLaunchFailedKey;
    b.notice = false;
    EXPECT_FALSE(shownAtStart(b, false, ""));      // an app's toast
}

// PortMaster's image file on the card has its own words in the same notice (thimsy-session's PortsImage).
TEST(Prompt, TheLaunchFailedNoticeSaysWhatIsWrongWithPortMastersFiles) {
    Banner b;
    b.notice = true;
    b.key = kLaunchFailedKey;
    EXPECT_EQ(portsFilesText(b), nullptr);         // "The game did not start"
    b.arg = "app";
    EXPECT_EQ(portsFilesText(b), nullptr);
    b.arg = "ports_room";
    EXPECT_STREQ(portsFilesText(b), "PortMaster needs at least 1 GB of free space on the card");
    b.arg = "ports_damaged";
    EXPECT_STREQ(portsFilesText(b), "PortMaster's files on the card could not be repaired");
    b.key = "battery_low";
    EXPECT_EQ(portsFilesText(b), nullptr);
}

// The three notices of the saves on the card (CU-CARD-FILES): shown at the home's start, each with room for the
// emulator's name; no other notice has their words.
TEST(Prompt, TheNoticesAboutSavesOnTheCard) {
    for (const char* key : {kFilesOnDeviceKey, kFilesCardFullKey, kFilesTwoCopiesKey}) {
        Banner b;
        b.gen = 7;
        b.notice = true;
        b.key = key;
        b.arg = "PPSSPP";
        const char* text = cardFilesText(b);
        ASSERT_TRUE(text != nullptr) << key;
        const std::string s = text;
        EXPECT_NE(s.find("%s"), std::string::npos) << key;
        EXPECT_EQ(s.find('%'), s.rfind('%')) << key;   // the one value it is given
        EXPECT_TRUE(shownAtStart(b, /*overlay=*/false, "")) << key;
        EXPECT_FALSE(shownAtStart(b, true, "")) << key;
    }
    Banner b;
    b.notice = true;
    b.key = "saved";
    EXPECT_EQ(cardFilesText(b), nullptr);
}

// Internal storage did not mount: said before the boot's first Nano starts, so that however long the home
// takes to its first look, and if it ends before it, the home that looks first says it, once.
TEST(Prompt, TheStorageNoticeWaitsForTheHomesFirstLook) {
    Banner b;
    ASSERT_EQ(parseToast("{\"v\":1,\"gen\":1,\"kind\":\"notice\",\"key\":\"storage_volatile\",\"arg\":\"\","
                         "\"duration_ms\":10000}", 1, &b), ParseResult::Ok);
    EXPECT_TRUE(shownAtStart(b, /*overlay=*/false, ""));
    EXPECT_FALSE(shownAtStart(b, false, "1"));     // shown by the last start
    EXPECT_FALSE(shownAtStart(b, true, ""));       // the overlay is not the home
}

// A card whose partition table is wrong, in at boot: found about when the home first looks, so the home
// shows it either way, once; one put in later comes as any notice.
TEST(Prompt, TheCardNoticeOfABootIsShownAtTheHomesFirstLook) {
    Banner b;
    ASSERT_EQ(parseToast("{\"v\":1,\"gen\":3,\"kind\":\"notice\",\"key\":\"wrong_table\",\"arg\":\"\","
                         "\"duration_ms\":10000}", 3, &b), ParseResult::Ok);
    EXPECT_EQ(b.key, kWrongTableKey);
    EXPECT_TRUE(shownAtStart(b, /*overlay=*/false, ""));
    EXPECT_FALSE(shownAtStart(b, false, "3"));     // shown by the last start
    EXPECT_FALSE(shownAtStart(b, true, ""));       // the overlay is not the home
}

// The same for an NTFS drive that is read-only for what Windows left on it.
TEST(Prompt, TheReadOnlyDriveNoticesOfABootAreShownAtTheHomesFirstLook) {
    for (const char* key : {"drive_unclean", "drive_hibernated"}) {
        Banner b;
        ASSERT_EQ(parseToast(std::string("{\"v\":1,\"gen\":5,\"kind\":\"notice\",\"key\":\"") + key +
                             "\",\"arg\":\"\",\"duration_ms\":10000}", 5, &b), ParseResult::Ok);
        EXPECT_TRUE(shownAtStart(b, /*overlay=*/false, "4")) << key;
        EXPECT_FALSE(shownAtStart(b, false, "5")) << key;
        EXPECT_FALSE(shownAtStart(b, true, "")) << key;
    }
}

// The start after a deep sleep that did not wake: written before the boot's first home looks.
TEST(Prompt, TheDeepSleepNoticeWaitsForTheHomesFirstLook) {
    Banner b;
    ASSERT_EQ(parseToast("{\"v\":1,\"gen\":1,\"kind\":\"notice\",\"key\":\"deep_sleep_failed\",\"arg\":\"\","
                         "\"duration_ms\":10000}", 1, &b), ParseResult::Ok);
    EXPECT_EQ(b.key, kDeepSleepFailedKey);
    EXPECT_TRUE(shownAtStart(b, /*overlay=*/false, ""));
    EXPECT_FALSE(shownAtStart(b, false, "1"));     // shown by the last start
    EXPECT_FALSE(shownAtStart(b, true, ""));       // the overlay is not the home
}

// Internal storage that runs out may be found before the first home, or as a game ends.
TEST(Prompt, TheStorageRoomNoticesAreShownAtTheHomesFirstLook) {
    for (const char* key : {kStorageLowKey, kStorageFullKey}) {
        Banner b;
        ASSERT_EQ(parseToast(std::string("{\"v\":1,\"gen\":4,\"kind\":\"notice\",\"key\":\"") + key +
                             "\",\"arg\":\"\",\"duration_ms\":10000}", 4, &b), ParseResult::Ok);
        EXPECT_TRUE(shownAtStart(b, /*overlay=*/false, "3"));
        EXPECT_FALSE(shownAtStart(b, false, "4"));   // shown by the last start
        EXPECT_FALSE(shownAtStart(b, true, ""));     // the overlay is not the home
    }
}

// A pop-up whose first frame never comes (the presentation stalled) still ends, as a deny: its time
// counts from its opening. Its first frame starts the time anew.
TEST(Prompt, OneThatIsNeverShownExpiresToo) {
    Dialog d = shown();
    d.shownMs = 0;
    EXPECT_FALSE(d.expired(1000000));   // not opened through Nano (no time known)
    d.openedMs = 1000;
    EXPECT_FALSE(d.expired(62999));
    EXPECT_TRUE(d.expired(63000));
    d.answer(false, 63000);
    EXPECT_FALSE(d.allowed);
    d.shownMs = 31000;
    EXPECT_FALSE(d.expired(92999));
    EXPECT_TRUE(d.expired(93000));
    const Request again = d.req;
    d.open(again, 2);                   // opened again: nothing left of the last time
    EXPECT_EQ(d.openedMs, 0);
}

// Keys hammered in a game as the pop-up comes up: Up and A within the arming time must not leave
// "Always allow" ticked for the Allow that follows.
TEST(Prompt, TheBoxTakesNoKeyBeforeArming) {
    Dialog d = shown();
    d.key(Key::Up, 0, 1, 1050);
    d.key(Key::Confirm, A, 1, 1100);
    d.key(Key::Confirm, A, 0, 1150);
    EXPECT_EQ(d.focus, Focus::Checkbox);
    EXPECT_FALSE(d.checked);
    d.key(Key::Confirm, A, 1, 1600);   // armed
    EXPECT_TRUE(d.checked);
}

// At "0 s left" what asked may have given up: Allow no longer answers, by key or touch, though Nano takes
// the pop-up down only 2 s later. A deny still counts.
TEST(Prompt, AllowDoesNothingOnceItsTimeIsUp) {
    Dialog d = shown();   // from 1000, for 60 s
    d.key(Key::Right, 0, 1, 2000);
    d.key(Key::Confirm, A, 1, 60999);
    EXPECT_FALSE(d.key(Key::Confirm, A, 0, 61000));   // pressed in time, released too late
    EXPECT_FALSE(d.key(Key::Confirm, A, 1, 61100));
    EXPECT_FALSE(d.key(Key::Confirm, A, 0, 61200));
    d.touchDown(Target::Allow, 61300);
    EXPECT_FALSE(d.touchUp(Target::Allow, 61400));
    EXPECT_FALSE(d.answered);
    EXPECT_FALSE(d.expired(61400));
    d.touchDown(Target::Deny, 61500);
    EXPECT_TRUE(d.touchUp(Target::Deny, 61600));
    EXPECT_FALSE(d.allowed);
    Dialog e = shown();
    e.key(Key::Right, 0, 1, 2000);
    e.key(Key::Confirm, A, 1, 60900);
    EXPECT_TRUE(e.key(Key::Confirm, A, 0, 60999));    // the last moment
    EXPECT_TRUE(e.allowed);
}

// An app may name itself with spaces or characters that show nothing: its package stands in, as for no name.
TEST(Prompt, AnAppWithABlankNameIsNamedByItsPackage) {
    auto labelled = [](const std::string& label) {
        std::string j = usbPermJson(57, "a.b");
        const std::string old = "Dolphin\\u000a\\u202eEmu";
        j.replace(j.find(old), old.size(), label);
        Request r;
        EXPECT_EQ(parseRequest(j, 57, &r), ParseResult::Ok);
        return r.appLabel;
    };
    EXPECT_EQ(labelled(""), "a.b");
    EXPECT_EQ(labelled("   "), "a.b");
    EXPECT_EQ(labelled("\\u3164"), "a.b");          // the Hangul filler, the usual "invisible name"
    EXPECT_EQ(labelled(" \\u200b\\u00a0"), "a.b");
    EXPECT_EQ(labelled("\\u200bX"), "\xe2\x80\x8bX");
    EXPECT_EQ(labelled("\\u00e9"), "\xc3\xa9");
}

// Cursor mode switched on, off and on again within two seconds: "on" is what is true, so "off", which still
// waited, must not come up after it.
TEST(Prompt, AWaitingBannerGoesWhenTheOneOnScreenIsSaidAgain) {
    BannerSlot s;
    Banner on;
    on.gen = 1;
    on.text = "Cursor mode ON";
    on.durationMs = 2000;
    EXPECT_TRUE(s.offer(on, 1000));
    Banner off = on;
    off.gen = 2;
    off.text = "Cursor mode OFF";
    EXPECT_FALSE(s.offer(off, 1500));
    on.gen = 3;
    EXPECT_FALSE(s.offer(on, 2000));
    EXPECT_FALSE(s.tick(3000));
    EXPECT_TRUE(s.up);
    EXPECT_EQ(s.cur.text, "Cursor mode ON");
    EXPECT_TRUE(s.tick(4000));        // its own 2 s after it was said again
    EXPECT_FALSE(s.up);
    EXPECT_FALSE(s.hasPending);
}

// An app cancels its toast and shows the same text again: the banner is the new toast's, so its hide ends it,
// on screen or still waiting, and a shorter one cuts nothing.
TEST(Prompt, TheSameTextAgainIsHiddenByItsNewerNumber) {
    BannerSlot s;
    Banner a;
    a.gen = 1;
    a.text = "Saved";
    a.durationMs = 3500;
    s.offer(a, 1000);
    a.gen = 2;
    a.durationMs = 2000;
    s.offer(a, 1200);
    EXPECT_EQ(s.untilMs, 4500);
    EXPECT_FALSE(s.hide(1, 1300));
    EXPECT_TRUE(s.hide(2, 1400));
    EXPECT_FALSE(s.up);
    a.gen = 3;
    s.offer(a, 1500);                 // waits for the 2 s gap
    a.gen = 4;
    s.offer(a, 1600);
    s.hide(4, 1700);
    EXPECT_FALSE(s.tick(3000));
    EXPECT_FALSE(s.up);
}

// The line under the buttons is never cut or wrapped: a long translation of it makes the dialog smaller, and
// one that is too long even so is reported (tests/unit/test_thimsy_prompt.py measures every language).
TEST(Prompt, ALongFooterCountsInTheFit) {
    Texts t;
    t.title = "Brightness";
    t.deny = "Done";
    t.footer = std::string(80, 'f');
    const Layout L = layout(t, 640, 480, measure);
    EXPECT_TRUE(L.fits);
    EXPECT_NEAR(L.scale, 0.85f, 0.001f);
    t.footer = std::string(200, 'f');
    EXPECT_FALSE(layout(t, 640, 480, measure).fits);
}

// An app says its toast again while Nano's own notice waits (Battery low, said once): the notice still comes,
// 2 s after the banner on screen started, also when the app takes its toast back.
TEST(Prompt, AWaitingNoticeComesThoughTheToastIsSaidAgain) {
    for (const bool takenBack : {false, true}) {
        BannerSlot s;
        Banner toast;
        toast.gen = 1;
        toast.text = "Press back again to exit";
        toast.durationMs = 2000;
        EXPECT_TRUE(s.offer(toast, 1000));
        Banner low;
        low.gen = 2;
        low.notice = true;
        low.key = "battery_low";
        low.text = "Battery low: 15% left";
        low.durationMs = 4000;
        EXPECT_FALSE(s.offer(low, 1500));
        toast.gen = 3;
        EXPECT_FALSE(s.offer(toast, 2000));
        EXPECT_EQ(s.cur.gen, 3);
        if (takenBack) {
            EXPECT_TRUE(s.hide(3, 2500));
            EXPECT_FALSE(s.up);
        }
        EXPECT_FALSE(s.tick(2999));
        EXPECT_TRUE(s.tick(3000));
        EXPECT_TRUE(s.up);
        EXPECT_EQ(s.cur.text, "Battery low: 15% left");
        EXPECT_EQ(s.untilMs, 7000);
        EXPECT_FALSE(s.hasPending);
    }
}
