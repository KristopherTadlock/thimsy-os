#include <gtest/gtest.h>

#include "NanoWizText.h"

using namespace android;
using namespace android::wiztext;

namespace {

// A stand-in for measureText: every character is half as wide as its size, and font is the user's Font
// Size, which the painters' line heights know nothing of.
Meas meas(float font = 1.0f) {
    return Meas{[font](const std::string& s, float px) { return (float)s.size() * px * 0.5f * font; }, font};
}

// The letters of a line at px end before the next line's start.
void expectApart(const Block& b) {
    for (size_t i = 0; i + 1 < b.lines.size(); i++) {
        if (b.lines[i].empty()) continue;
        EXPECT_GE(b.step(i), b.em);
    }
}

const std::string kAddress = "AA:BB:CC:DD:EE:FF";
const std::string kLongName = "Wireless Headphones of the Living Room and the Kitchen";

std::string all(const Strings& lines) {
    std::string s;
    for (const std::string& l : lines) s += l + "\n";
    return s;
}

// The DSi's list: rows of 24 between its prompt and 164.
const ItemSpec kDsi{170.0f, 24.0f, 16.0f, 16.4f, 11.0f, 12.0f};

}  // namespace

// ---- blocks ----

TEST(WizText, ATextThatFitsKeepsItsSizeAndPitch) {
    const Block b = fitBlock(meas(), "Select a setting method.", 24.0f, 32.0f, 1520.0f, 180.0f);
    EXPECT_EQ(b.lines, Strings{"Select a setting method."});
    EXPECT_FLOAT_EQ(b.px, 24.0f);
    EXPECT_FLOAT_EQ(b.lineH, 32.0f);
    EXPECT_TRUE(b.fits);
}

// The DSi's chooser: its text started at 30 with 14 a line, and the list at 46 whatever it had to say.
TEST(WizText, TheDsiListStartsUnderAPromptOfMoreLines) {
    const Block b = fitBlock(meas(), "Select the operation mode of the network device.\nIn most cases, select Auto-Detect.",
                             12.0f, 14.0f, 224.0f, 59.0f);
    ASSERT_EQ(b.lines.size(), 3u);
    EXPECT_FLOAT_EQ(30.0f + b.height(), 70.0f);
    List l;
    l.h = {24.0f, 24.0f};
    layoutButtons(l, 0, 30.0f + b.height() + 3.0f, 164.0f, 168.0f);
    EXPECT_GE(l.y(0), 30.0f + b.height());
    EXPECT_LE(l.bottom(), 164.0f);
}

TEST(WizText, ALargeFontSizeMovesTheLinesApart) {
    const Block b = fitBlock(meas(1.3f), "one two three four", 26.0f, 30.0f, 200.0f, 400.0f);
    ASSERT_EQ(b.lines.size(), 2u);
    EXPECT_FLOAT_EQ(b.px, 26.0f);
    EXPECT_GT(b.lineH, 30.0f);
    expectApart(b);
}

// First the empty lines, then the space between the lines, then the size.
TEST(WizText, ATallTextGivesUpItsEmptyLinesFirst) {
    const std::string t = "aaaa\n\nbbbb\n\ncccc";   // at 10, 15 a line: 70 high
    const Block all15 = fitBlock(meas(), t, 10.0f, 15.0f, 100.0f, 70.0f);
    EXPECT_FLOAT_EQ(all15.blankH, 15.0f);
    const Block half = fitBlock(meas(), t, 10.0f, 15.0f, 100.0f, 55.0f);
    EXPECT_FLOAT_EQ(half.lineH, 15.0f);
    EXPECT_FLOAT_EQ(half.blankH, 7.5f);
    EXPECT_FLOAT_EQ(half.height(), 55.0f);
    const Block tight = fitBlock(meas(), t, 10.0f, 15.0f, 100.0f, 44.0f);
    EXPECT_FLOAT_EQ(tight.px, 10.0f);
    EXPECT_FLOAT_EQ(tight.lineH, 11.0f);
    expectApart(tight);
    const Block small = fitBlock(meas(), t, 10.0f, 15.0f, 100.0f, 35.0f);
    EXPECT_LT(small.px, 10.0f);
    EXPECT_TRUE(small.fits);
    EXPECT_LE(small.height(), 35.0f);
    expectApart(small);
}

TEST(WizText, ABlockIsCentredButStaysInItsRoom) {
    const Block one = fitBlock(meas(), "aa", 12.0f, 15.0f, 100.0f, 100.0f);
    EXPECT_FLOAT_EQ(placed(one, 80.0f, 26.0f, 127.0f), 80.0f);
    const Block three = fitBlock(meas(), "aa\nbb\ncc", 12.0f, 15.0f, 100.0f, 100.0f);
    EXPECT_FLOAT_EQ(placed(three, 80.0f, 26.0f, 127.0f), 65.0f);
    EXPECT_FLOAT_EQ(placed(three, 120.0f, 26.0f, 127.0f), 85.0f);   // over Yes / No
    EXPECT_FLOAT_EQ(placed(three, 30.0f, 26.0f, 127.0f), 26.0f);    // under the header
}

// "%s asks" pages: the other device's name may be cut, never its address or the pass key.
TEST(WizText, AConfirmPageKeepsTheAddressAndThePassKey) {
    auto question = [](const std::string& name) {
        return name + "  (" + kAddress + ")\nis requesting to register with this system.\n\nPass Key:  482913\n\nAccept this device?";
    };
    for (const float font : {0.85f, 1.0f, 1.3f}) {
        const std::string name = kLongName + " " + kLongName + " " + kLongName;
        const Block b = fitNamed(meas(font), question, name, 12.0f, 15.0f, 224.0f, 101.0f);
        EXPECT_TRUE(b.fits);
        EXPECT_LE(b.height(), 101.0f);
        const std::string text = all(b.lines);
        EXPECT_NE(text.find(kAddress), std::string::npos);
        EXPECT_NE(text.find("482913"), std::string::npos);
        EXPECT_NE(text.find("..."), std::string::npos);
        expectApart(b);
    }
}

// The pass key's line was drawn as one line, wider than the DSi's screen.
TEST(WizText, ThePassKeyLineWraps) {
    const Block b = fitBlock(meas(), "Pass Key:  482913  Enter this pass key on the device.", 11.0f, 13.0f, 232.0f, 40.0f);
    ASSERT_EQ(b.lines.size(), 2u);
    EXPECT_EQ(b.lines[0], "Pass Key: 482913 Enter this pass key on");
    EXPECT_EQ(b.lines[1], "the device.");
}

// ---- names and rows ----

TEST(WizText, ANameIsCutAtItsEndAndKeepsWhatFollowsIt) {
    const Meas m = meas();
    EXPECT_EQ(cutName(m, "Pad", "   (Connected)", 10.0f, 100.0f, 1), "Pad   (Connected)");
    EXPECT_EQ(cutName(m, "Wireless Controller", "", 10.0f, 60.0f, 1), "Wireless...");
    const std::string cut = cutName(m, kLongName, "   (Connected)", 16.0f, 170.0f, 3);
    EXPECT_NE(cut.find("...   (Connected)"), std::string::npos);
    EXPECT_LE(rowLines(m, cut, 16.0f, 170.0f).size(), 3u);
}

TEST(WizText, ANameIsNotCutInsideACharacter) {
    // Four times U+3042, three bytes each: 15 wide a character here, 15 the dots.
    const std::string a = "\xE3\x81\x82";
    EXPECT_EQ(cutName(meas(), a + a + a + a, "", 10.0f, 50.0f, 1), a + a + "...");
}

TEST(WizText, AMenuRowGrowsForItsName) {
    const std::vector<Pair> rows{{"Register New Device", ""}, {"Living Room Headphones", "   (Connected)"}};
    const std::vector<Item> items = fitLabels(meas(), rows, kDsi);
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[0].name, Strings{"Register New Device"});
    EXPECT_FLOAT_EQ(items[0].h, 24.0f);
    EXPECT_EQ(items[1].name, (Strings{"Living Room", "Headphones", "(Connected)"}));
    EXPECT_FLOAT_EQ(items[1].h, 24.0f + 2.0f * 16.4f);
}

// The DSi kept 48 clear for a device's type; "Audio Device  (Paired)" is wider and lay on the name.
TEST(WizText, ADevicesTypeGoesUnderTheNameWhenThereIsNoRoomBesideIt) {
    const std::vector<Pair> small{{"Pad", "Other"}, {"Mouse", "Mouse"}};
    EXPECT_TRUE(allBeside(meas(), small, 16.0f, 11.0f, 8.0f, 170.0f));
    const std::vector<Pair> rows{{"Pad", "Other"}, {"Headphones", "Audio Device  (Paired)"}};
    ASSERT_FALSE(allBeside(meas(), rows, 16.0f, 11.0f, 8.0f, 170.0f));   // 80 + 8 + 121
    const std::vector<Item> items = fitItems(meas(), rows, false, kDsi);
    EXPECT_EQ(items[0].detail, Strings{"Other"});   // every row the same way
    EXPECT_EQ(items[1].name, Strings{"Headphones"});
    EXPECT_EQ(items[1].detail, Strings{"Audio Device  (Paired)"});
    EXPECT_FLOAT_EQ(items[1].h, 36.0f);
}

// A network's name ran into its signal bars.
TEST(WizText, ANetworkNameStaysInItsColumn) {
    ItemSpec s = kDsi;
    s.w = 124.0f;
    const std::vector<Item> items = fitLabels(meas(), {{std::string(32, 'W'), ""}}, s);
    ASSERT_EQ(items[0].name.size(), 3u);
    for (const std::string& l : items[0].name) EXPECT_LE(meas().width(l, 16.0f), 124.0f);
}

// ---- lists ----

// Rows of one height scroll as they always did: the chosen one in the middle, within the ends.
TEST(WizText, RowsOfOneHeightScrollAsBefore) {
    for (const int vis : {3, 4, 7})
        for (const int n : {1, 3, 4, 7, 12})
            for (int sel = 0; sel < n; sel++) {
                List l;
                l.h.assign((size_t)n, 46.0f);
                l.avail = 46.0f * (float)vis + 20.0f;
                l.show(sel);
                const int first = n <= vis ? 0 : std::max(0, std::min(sel - vis / 2, n - vis));
                EXPECT_EQ(l.first, first) << vis << " of " << n << " at " << sel;
                EXPECT_EQ(l.last, std::min(n, first + vis) - 1);
            }
}

TEST(WizText, TheDsiListOfOneLineRowsStaysAsItWas) {
    List l;
    l.h.assign(3, 24.0f);
    layoutButtons(l, 0, 46.0f, 164.0f, 168.0f);   // 40 apart, in the middle
    EXPECT_FLOAT_EQ(l.y(0), 53.0f);
    EXPECT_FLOAT_EQ(l.y(1), 93.0f);
    l.h.assign(6, 24.0f);
    layoutButtons(l, 0, 46.0f, 164.0f, 168.0f);   // 32 apart, from the top, with a fourth row under the three
    EXPECT_FLOAT_EQ(l.y(0), 46.0f);
    EXPECT_FLOAT_EQ(l.y(1), 78.0f);
    EXPECT_EQ(l.last, 3);
    layoutButtons(l, 5, 46.0f, 164.0f, 168.0f);
    EXPECT_EQ(l.first, 3);
    EXPECT_EQ(l.last, 5);
}

TEST(WizText, TheChosenRowShowsAmongRowsOfMoreLines) {
    List l;
    l.h = {24.0f, 24.0f, 56.8f, 40.4f, 24.0f, 56.8f, 24.0f};
    for (int sel = 0; sel < l.count(); sel++) {
        layoutButtons(l, sel, 60.0f, 164.0f, 168.0f);
        EXPECT_LE(l.first, sel);
        EXPECT_GE(l.last, sel);
        EXPECT_LE(l.y(sel) + l.h[(size_t)sel], 164.0f);
        EXPECT_LE(l.bottom(), 168.0f);
    }
}

TEST(WizText, ATapFindsTheRowThatIsDrawnThere) {
    List l;
    l.h = {24.0f, 40.4f, 24.0f};
    layoutButtons(l, 0, 46.0f, 164.0f, 168.0f);
    for (int i = l.first; i <= l.last; i++) {
        EXPECT_EQ(l.at(l.y(i) + 1.0f), i);
        EXPECT_EQ(l.at(l.y(i) + l.h[(size_t)i] - 1.0f), i);   // the second line too
    }
    EXPECT_EQ(l.at(l.y(1) - 1.0f), -1);   // between two rows
    EXPECT_EQ(l.at(l.top - 1.0f), -1);
}

TEST(WizText, TheScrollbarReachesEveryPlace) {
    List l;
    l.h = {24.0f, 56.8f, 24.0f, 40.4f, 24.0f, 24.0f, 24.0f};
    l.gap = 8.0f;
    l.avail = 118.0f;
    int sel = 0, steps = 0;
    for (int s = l.scrolledBy(sel, 1); s >= 0; s = l.scrolledBy(sel, 1)) {
        EXPECT_GT(l.window(s).first, l.window(sel).first);
        sel = s;
        steps++;
    }
    EXPECT_GT(steps, 0);
    EXPECT_EQ(l.window(sel).second, l.count() - 1);
    EXPECT_EQ(l.scrolledBy(0, -1), -1);
    EXPECT_EQ(l.choiceFor(0), 0);
    EXPECT_EQ(l.window(l.choiceFor(2)).first, 2);
}

// ---- label / value pages ----

TEST(WizText, InformationRowsStayAsTheyWereWhenTheyFit) {
    const Pairs p = fitPairs(meas(), {{"Device Name", "Pad"}, {"Bluetooth Address", kAddress}}, 11.0f, 26.0f, 208.0f, 8.0f, 104.0f);
    EXPECT_FALSE(p.stacked);
    EXPECT_FLOAT_EQ(p.px, 11.0f);
    EXPECT_FLOAT_EQ(p.rows[1].y, 26.0f);
    EXPECT_FLOAT_EQ(p.rows[1].valueY, 26.0f);
}

TEST(WizText, AnInformationValueGoesUnderItsLabel) {
    const Pairs p = fitPairs(meas(), {{"Device Name", kLongName}, {"Bluetooth Address", kAddress}, {"Type", "Audio Device"}},
                             11.0f, 26.0f, 208.0f, 8.0f, 140.0f);
    EXPECT_TRUE(p.stacked);
    EXPECT_TRUE(p.fits);
    EXPECT_FLOAT_EQ(p.px, 11.0f);
    EXPECT_EQ(p.rows[0].value, (Strings{"Wireless Headphones of the Living", "Room and the Kitchen"}));
    EXPECT_FLOAT_EQ(p.rows[0].valueY, p.lineH);
    EXPECT_GE(p.rows[1].y, p.rows[0].valueY + (float)p.rows[0].value.size() * p.lineH - 0.01f);
    EXPECT_EQ(p.rows[1].value, Strings{kAddress});
    EXPECT_LE(p.height, 140.0f);
}

TEST(WizText, TheSettingsListGetsSmallerOnlyWhenItsLinesDoNotFit) {
    std::vector<Pair> rows(12, Pair{"Connection Method", "Wireless"});
    const Pairs closer = fitPairs(meas(), rows, 11.0f, 20.0f, 216.0f, 8.0f, 140.0f);
    EXPECT_FLOAT_EQ(closer.px, 11.0f);
    EXPECT_LE(closer.height, 140.0f);
    const Pairs smaller = fitPairs(meas(1.3f), rows, 11.0f, 20.0f, 216.0f, 8.0f, 140.0f);
    EXPECT_LT(smaller.px, 11.0f);
    EXPECT_TRUE(smaller.fits);
    EXPECT_LE(smaller.height, 140.0f);
}

// ---- the text field ----

namespace {
// The DSi's: the label at 44, the box at 56..80, the error at 92.
FieldSpec dsiField(float keyboard) { return {25.0f, keyboard, 208.0f, 12.0f, 14.0f, 0.0f, 56.0f, 24.0f, 11.0f, 13.0f, 12.0f}; }
}  // namespace

TEST(WizText, AFieldStaysAsItWasWithAOneLineLabel) {
    const Field f = fitField(meas(), "WPA Key", "Wrong", dsiField(110.0f));
    EXPECT_FLOAT_EQ(f.labelY, 44.0f);
    EXPECT_FLOAT_EQ(f.boxY, 56.0f);
    EXPECT_FLOAT_EQ(f.errorY, 92.0f);
    EXPECT_FLOAT_EQ(f.k, 1.0f);
}

TEST(WizText, ALongFieldLabelWrapsOverItsBox) {
    const Field f = fitField(meas(), "The device asks for a PIN (see its manual; leave blank for 0000)", "", dsiField(110.0f));
    ASSERT_EQ(f.label.size(), 2u);
    EXPECT_GE(f.labelY, 25.0f);
    EXPECT_LE(f.labelY + 12.0f + f.labelLine, f.boxY + 0.01f);
}

TEST(WizText, AFieldAndItsErrorStayOverTheKeyboard) {
    for (const float font : {1.0f, 1.3f})
        for (const float keyboard : {65.0f, 74.0f, 85.0f, 113.0f}) {
            const Meas m = meas(font);
            const Field f = fitField(m, "The device asks for a 16-character PIN (see its manual)",
                                     "Enter the device's 16-character PIN", dsiField(keyboard));
            EXPECT_TRUE(f.fits) << keyboard;
            EXPECT_GE(f.labelY, 24.9f);
            EXPECT_GE(f.errorY, f.boxY + f.boxH);
            EXPECT_LE(f.errorY + f.errorPx * font + (float)(f.error.size() - 1) * f.errorLine, keyboard + 0.01f);
        }
}

// The keyboard's "Touch keyboard" button stands over it, at the right.
TEST(WizText, AFieldStaysClearOfTheKeyboardsButton) {
    const std::string label = "The device asks for a PIN (see its manual; leave blank for 0000)";
    const Field over = fitFieldBeside(meas(), "MTU", "", dsiField(110.0f), 24.0f, 180.0f, 95.0f, 3.0f);
    EXPECT_FLOAT_EQ(over.w, 208.0f);
    EXPECT_LE(over.boxY + over.boxH, 92.0f);
    const Field beside = fitFieldBeside(meas(), label, "", dsiField(85.0f), 24.0f, 180.0f, 60.0f, 3.0f);
    EXPECT_FLOAT_EQ(beside.w, 153.0f);
    EXPECT_LE(beside.boxY + beside.boxH, 85.0f);
}

// ---- the button hints ----

TEST(WizText, HintsStayInTheirPlacesWhileTheyAreApart) {
    const Slots s = spread({340.0f, 500.0f, 660.0f}, {90.0f, 100.0f, 110.0f}, 20.0f, 980.0f, 20.0f);
    EXPECT_TRUE(s.c == (std::vector<float>{340.0f, 500.0f, 660.0f}));
    EXPECT_FLOAT_EQ(s.k, 1.0f);
}

TEST(WizText, LongHintsMoveApartThenGetSmaller) {
    const std::vector<float> want{298.0f, 438.0f, 579.0f};
    for (const float w : {180.0f, 260.0f, 400.0f}) {
        const Slots s = spread(want, {w, w, w}, 20.0f, 857.0f, 20.0f);
        EXPECT_GE(s.c[0] - w * s.k * 0.5f, 19.9f);
        EXPECT_GE(s.c[1] - s.c[0], w * s.k + 19.9f);
        EXPECT_GE(s.c[2] - s.c[1], w * s.k + 19.9f);
        EXPECT_LE(s.c[2] + w * s.k * 0.5f, 857.1f);
        EXPECT_EQ(s.k < 1.0f, w > 265.0f);
    }
}

TEST(WizText, TheBarsWordsGetSmallerBeforeTheyMeet) {
    EXPECT_FLOAT_EQ(barScale(128.0f, 16.0f, 30.0f, 40.0f), 1.0f);
    const float k = barScale(128.0f, 16.0f, 90.0f, 80.0f);
    EXPECT_LT(k, 1.0f);
    EXPECT_NEAR(8.0f + 90.0f * k + 8.0f, 128.0f - 40.0f * k, 0.01f);
}

// ---- keeping a layout ----

TEST(WizText, ALayoutIsMadeAgainOnlyWhenSomethingChanged) {
    Kept<int> kept;
    int made = 0;
    auto get = [&](const std::string& text, float w) {
        Key k;
        k << text << w;
        return kept.get(k, [&]() { return ++made; });
    };
    EXPECT_EQ(get("a", 1.0f), 1);
    EXPECT_EQ(get("a", 1.0f), 1);
    EXPECT_EQ(get("b", 1.0f), 2);
    EXPECT_EQ(get("b", 2.0f), 3);
    Key ab, a_b;
    ab << std::string("ab") << std::string("c");
    a_b << std::string("a") << std::string("bc");
    EXPECT_NE(ab.s, a_b.s);
}
