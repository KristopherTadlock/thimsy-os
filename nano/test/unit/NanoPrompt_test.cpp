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
    EXPECT_EQ(readyValue(77, "home"), "77|1|adb_wifi,adb_usb|home");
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
    d.key(Key::Confirm, A, 1, 1200);
    d.key(Key::Confirm, A, 0, 1250);
    EXPECT_TRUE(d.checked);
    EXPECT_FALSE(d.answered);
    d.key(Key::Down, 0, 1, 1300);
    EXPECT_EQ(d.focus, Focus::Deny);
    d.key(Key::Confirm, A, 1, 1400);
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
