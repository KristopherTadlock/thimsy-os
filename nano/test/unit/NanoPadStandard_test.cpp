// The code families (NanoPadStandard.h, OA-76 Q10) on the shared driver table
// (test/fixtures/padcodes/drivers.json: each driver's code for each position, from the kernel driver's
// source, with the keycode AOSP 14's layout gives it). thimsy-padd's shared_cases_test runs the same
// rows through its hotkey layer and mirrors; tools/nano-tree/tests/test_padcodes.py holds the rows to
// the drivers' and SDL's own lines. Plain C++ and NanoJson: also built and run on the host.

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include "NanoJson.h"
#include "NanoPadStandard.h"
#include "nano_test_util.h"

using namespace android;
using namespace android::bmap;

namespace {

njson::Value driverTable() {
    std::ifstream f(nanotest::fixture("padcodes/drivers.json"), std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    njson::Value doc;
    EXPECT_TRUE(njson::parse(s.str(), &doc));
    return doc;
}

PadCodes familyNamed(const std::string& name) {
    if (name == "XInput") return PadCodes::XInput;
    if (name == "XboxBtLegacy") return PadCodes::XboxBtLegacy;
    if (name == "NintendoPrint") return PadCodes::NintendoPrint;
    if (name == "DirectInput") return PadCodes::DirectInput;
    EXPECT_EQ(name, "Standard");
    return PadCodes::Standard;
}

Phys physNamed(const std::string& name) {
    static const std::pair<const char*, Phys> kNames[] = {
        {"South", Phys::South}, {"East", Phys::East},   {"North", Phys::North}, {"West", Phys::West},
        {"L1", Phys::L1},       {"R1", Phys::R1},       {"L2", Phys::L2},       {"R2", Phys::R2},
        {"L3", Phys::L3},       {"R3", Phys::R3},       {"Start", Phys::Start}, {"Select", Phys::Select},
        {"Home", Phys::Home}};
    for (const auto& n : kNames)
        if (name == n.first) return n.second;
    ADD_FAILURE() << "no position " << name;
    return Phys::kCount;
}

const StandardButton* standardOf(Phys p) {
    for (const StandardButton& b : kStandardButtons)
        if (b.phys == p) return &b;
    return nullptr;
}

}  // namespace

TEST(PadStandard, EveryDriverRowByPosition) {
    const njson::Value doc = driverTable();
    const njson::Value* rows = doc.find("rows");
    ASSERT_TRUE(rows && rows->isArray());
    ASSERT_GE(rows->arr.size(), 10u);
    for (const njson::Value& row : rows->arr) {
        const std::string id = row.getString("id");
        SCOPED_TRACE(id);
        const int vendor = (int)strtol(row.getString("vendor").c_str(), nullptr, 16);
        const int product = (int)strtol(row.getString("product").c_str(), nullptr, 16);
        const PadCodes fam = familyNamed(row.getString("family"));
        EXPECT_EQ(padCodesFor(row.getInt("bus"), vendor, product, row.getString("driver"), row.getString("phys")), fam);
        const njson::Value* codes = row.find("codes");
        ASSERT_TRUE(codes && codes->isObject());
        const njson::Value* kl = row.find("kl");
        const njson::Value* klCodes = kl ? kl->find("keycodes") : nullptr;
        const njson::Value* klSkip = kl ? kl->find("skip") : nullptr;
        for (const auto& c : codes->obj) {
            const Phys p = physNamed(c.first);
            const int code = c.second.asInt(-1);
            SCOPED_TRACE(c.first);
            // The family names that code at that position, and sends it for it (its main or its
            // alternative code).
            EXPECT_EQ(physOf(fam, code), p);
            bool sends = evdevOf(fam, p) == code;
            for (int i = 0; i < kFamilyButtonCount; ++i) {
                const FamilyButton b = familyButton(fam, i);
                if (b.phys == p && b.alt == code) sends = true;
            }
            EXPECT_TRUE(sends) << code;
            // Read as gamepad.rst's code for the position (alternatives with alts only).
            const int standard = standardEvdevOf(p);
            EXPECT_EQ(toStandard(fam, code, /*alts=*/true), standard);
            // ABXY Swap: a face button becomes the code of the position it swaps with, in the family.
            if (p == Phys::South || p == Phys::East || p == Phys::North || p == Phys::West) {
                EXPECT_TRUE(isFaceCode(fam, code));
                EXPECT_EQ(physOf(fam, swappedCode(fam, code)), swappedPhys(p));
            } else {
                EXPECT_FALSE(isFaceCode(fam, code));
                EXPECT_EQ(swappedCode(fam, code), code);
            }
            // Android's layout names the keycode by position: the one NanoPadStandard.h gives it.
            if (klCodes && !(klSkip && klSkip->find(c.first))) {
                const StandardButton* sb = standardOf(p);
                ASSERT_NE(sb, nullptr);
                EXPECT_EQ(klCodes->getString(std::to_string(code)), sb->name) << kl->getString("file");
            }
        }
    }
}

TEST(PadStandard, TheFamiliesTopAndLeftButtons) {
    // xpad: X (the left button) is 307, the code BTN_NORTH has; Y (the top) 308.
    EXPECT_EQ(physOf(PadCodes::XInput, 307), Phys::West);
    EXPECT_EQ(physOf(PadCodes::XInput, 308), Phys::North);
    EXPECT_EQ(physOf(PadCodes::Standard, 307), Phys::North);
    EXPECT_EQ(physOf(PadCodes::Standard, 308), Phys::West);
    EXPECT_EQ(physOf(PadCodes::XboxBtLegacy, 306), Phys::West);
    EXPECT_EQ(physOf(PadCodes::XboxBtLegacy, 308), Phys::L1);
    EXPECT_EQ(physOf(PadCodes::Standard, 306), Phys::kCount);  // BTN_C: no position
    EXPECT_EQ(toStandard(PadCodes::XInput, 307), 308);
    EXPECT_EQ(toStandard(PadCodes::XInput, 308), 307);
    EXPECT_EQ(toStandard(PadCodes::XboxBtLegacy, 306), 308);
    EXPECT_EQ(toStandard(PadCodes::XboxBtLegacy, 308), 310);
    // Alternative codes only when asked: KEY_BACK means Back in Nano's menus.
    EXPECT_EQ(toStandard(PadCodes::XInput, 158), 158);
    EXPECT_EQ(toStandard(PadCodes::XInput, 158, true), 314);
    EXPECT_EQ(toStandard(PadCodes::XInput, 172, true), 316);
    // Codes the family does not send are left as they are; Standard changes nothing.
    EXPECT_EQ(toStandard(PadCodes::XInput, 306), 306);
    for (int c = 0; c < 0x300; ++c) EXPECT_EQ(toStandard(PadCodes::Standard, c, true), c);
    // ABXY Swap's codes: the same exchange on Standard and XInput; 306 with 307 on the legacy pad.
    EXPECT_EQ(swappedCode(PadCodes::Standard, 307), 308);
    EXPECT_EQ(swappedCode(PadCodes::XInput, 307), 308);
    EXPECT_EQ(swappedCode(PadCodes::XboxBtLegacy, 306), 307);
    EXPECT_EQ(swappedCode(PadCodes::XboxBtLegacy, 308), 308);
    EXPECT_EQ(swappedCode(PadCodes::XboxBtLegacy, 304), 305);
    // The legacy pad's triggers are axes only.
    EXPECT_EQ(evdevOf(PadCodes::XboxBtLegacy, Phys::L2), -1);
    // The old names stay gamepad.rst's.
    EXPECT_EQ(standardPhysOf(307), physOf(PadCodes::Standard, 307));
    EXPECT_EQ(standardEvdevOf(Phys::West), evdevOf(PadCodes::Standard, Phys::West));
}

// A pad with no driver of its own: its left button is 307 and its top 308, as on an Xbox pad and in
// Android's Generic.kl. Read as gamepad.rst's, its X and Y were crossed.
TEST(PadStandard, APadHidGenericDrivesIsReadAsGenericKlReadsIt) {
    const PadCodes c = padCodesFor(5, 0x0171, 0x0419, "hid-generic", "a0:b1:c2:d3:e4:f7");  // Amazon Luna
    EXPECT_EQ(c, PadCodes::XInput);
    EXPECT_EQ(toStandard(c, 307), standardEvdevOf(Phys::West));
    EXPECT_EQ(toStandard(c, 308), standardEvdevOf(Phys::North));
    // The 8BitDo Ultimate 2C, an Xbox print.
    EXPECT_EQ(padCodesFor(5, 0x2dc8, 0x301b, "hid-generic", ""), PadCodes::XInput);
    // The Xbox One S pad's first firmware keeps its own family.
    EXPECT_EQ(padCodesFor(5, 0x045e, 0x02e0, "hid-generic", ""), PadCodes::XboxBtLegacy);
    // Sony's and Nintendo's pads number their buttons their own way: without their drivers, as before.
    EXPECT_EQ(padCodesFor(5, 0x054c, 0x0ce6, "hid-generic", ""), PadCodes::Standard);
    EXPECT_EQ(padCodesFor(5, 0x057e, 0x2009, "hid-generic", ""), PadCodes::Standard);
    // A pad whose driver cannot be read, as before.
    EXPECT_EQ(padCodesFor(5, 0x2dc8, 0x301b, "", ""), PadCodes::Standard);
}

// 8BitDo numbers by its print, and the SN30 Pro's is Nintendo's: X, the top button, is 307 and Y, the left,
// 308; B, the bottom one, is 305 and A 304.
TEST(PadStandard, An8BitDoPadWithANintendoPrint) {
    const PadCodes c = padCodesFor(5, 0x2dc8, 0x6101, "hid-generic", "a0:b1:c2:d3:e4:f8");
    EXPECT_EQ(c, PadCodes::NintendoPrint);
    EXPECT_EQ(toStandard(c, 305), standardEvdevOf(Phys::South));
    EXPECT_EQ(toStandard(c, 304), standardEvdevOf(Phys::East));
    EXPECT_EQ(toStandard(c, 307), standardEvdevOf(Phys::North));
    EXPECT_EQ(toStandard(c, 308), standardEvdevOf(Phys::West));
    EXPECT_EQ(toStandard(c, 306), standardEvdevOf(Phys::Home));
    // One nobody has read (the Pro 2) stays as it was, gamepad.rst's.
    EXPECT_EQ(padCodesFor(5, 0x2dc8, 0x6006, "hid-generic", ""), PadCodes::Standard);
    // Over USB in X-input mode it is xpad's, like any other.
    EXPECT_EQ(padCodesFor(3, 0x2dc8, 0x6001, "xpad", ""), PadCodes::XInput);
}

// The left button first, then the bottom, right and top: L1 is 308, which is a face button elsewhere.
TEST(PadStandard, APadInDirectInputOrder) {
    static const int kPads[][2] = {
            {0x0f0d, 0x00c1}, {0x1532, 0x1004}, {0x1532, 0x1007}, {0x1532, 0x1009}, {0x1532, 0x100a},
            {0x2e95, 0x7725}};
    for (const auto& id : kPads) {
        SCOPED_TRACE(id[1]);
        const PadCodes c = padCodesFor(3, id[0], id[1], "hid-generic", "");
        EXPECT_EQ(c, PadCodes::DirectInput);
        EXPECT_EQ(toStandard(c, 304), standardEvdevOf(Phys::West));
        EXPECT_EQ(toStandard(c, 305), standardEvdevOf(Phys::South));
        EXPECT_EQ(toStandard(c, 306), standardEvdevOf(Phys::East));
        EXPECT_EQ(toStandard(c, 307), standardEvdevOf(Phys::North));
        EXPECT_EQ(toStandard(c, 308), standardEvdevOf(Phys::L1));
        EXPECT_EQ(toStandard(c, 313), standardEvdevOf(Phys::Start));
        EXPECT_EQ(swappedCode(c, 305), 306);
        EXPECT_EQ(swappedCode(c, 307), 304);
        EXPECT_EQ(swappedCode(c, 308), 308);
    }
    // The makers' other pads are read as Generic.kl reads them.
    EXPECT_EQ(padCodesFor(5, 0x1532, 0x0707, "hid-generic", ""), PadCodes::XInput);
}

TEST(PadStandard, FamiliesByNumberTokenAndPhys) {
    for (PadCodes c : {PadCodes::Standard, PadCodes::XInput, PadCodes::XboxBtLegacy, PadCodes::NintendoPrint,
                       PadCodes::DirectInput})
        EXPECT_EQ(padCodesFromNumber((int)c), c);
    EXPECT_EQ(padCodesFromNumber(kPadCodesCount), PadCodes::Standard);
    EXPECT_EQ(padCodesFromNumber(7), PadCodes::Standard);
    EXPECT_EQ(padCodesFromNumber(-1), PadCodes::Standard);
    PadCodes c = PadCodes::Standard;
    EXPECT_TRUE(padCodesFromPhys("gammapad-virtual", &c));
    EXPECT_EQ(c, PadCodes::XInput);
    c = PadCodes::Standard;
    EXPECT_TRUE(padCodesFromPhys("gammapad-virtual:p2", &c));  // a player's device (padmerge56)
    EXPECT_EQ(c, PadCodes::XInput);
    EXPECT_TRUE(padCodesFromPhys("thimsy-padd/p1", &c));
    EXPECT_EQ(c, PadCodes::Standard);
    EXPECT_TRUE(padCodesFromPhys("thimsy-padd/p12/x/usb-1/input0", &c));
    EXPECT_EQ(c, PadCodes::XInput);
    EXPECT_TRUE(padCodesFromPhys("thimsy-padd/p4/l", &c));
    EXPECT_EQ(c, PadCodes::XboxBtLegacy);
    EXPECT_TRUE(padCodesFromPhys("thimsy-padd/p3/xhci/input0", &c));  // a phys that starts with x: no token
    EXPECT_EQ(c, PadCodes::Standard);
    EXPECT_FALSE(padCodesFromPhys("usb-xhci-hcd.0.auto-1/input0", &c));
    EXPECT_FALSE(padCodesFromPhys("thimsy-padd/", &c));
    EXPECT_FALSE(padCodesFromPhys("", &c));
    // The phys wins over the ids and the driver.
    EXPECT_EQ(padCodesFor(3, 0x045e, 0x028e, "xpad", "thimsy-padd/p2"), PadCodes::Standard);
    EXPECT_EQ(padCodesFor(3, 0x054c, 0x0ce6, "", "thimsy-padd/p2/x/usb"), PadCodes::XInput);
    EXPECT_STREQ(padCodesToken(PadCodes::Standard), "");
    EXPECT_STREQ(padCodesToken(PadCodes::XInput), "x");
    EXPECT_STREQ(padCodesToken(PadCodes::XboxBtLegacy), "l");
}
