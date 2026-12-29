// The CPU Quick Menu's shared text (NanoRescueText.h): the locale rule and font choice both
// rescues load by, the bitmap fallback in English, and FreeType drawing a translation when a
// font is there to draw it with.

#include "NanoRescueText.h"

#include <stdlib.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoI18n.h"

using namespace android::nanorescuetext;

namespace {

// The folders a program gives (its platform's); these exist nowhere.
const FontDirs kDirs = {"/xmb", "/sys"};

// A font the host running the test is likely to have, for the FreeType path.
std::string hostFont() {
    for (const char* path : {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                             "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                             "/usr/share/fonts/TTF/DejaVuSans.ttf",
                             "/System/Library/Fonts/Helvetica.ttc"}) {
        Text text;
        if (text.loadFonts({{path, 0}})) return path;
    }
    return "";
}

// The Thai font of the images, where the tests are given their fonts (nano/CMakeLists.txt).
std::string thaiFont() {
    const char* dir = getenv("NANO_TEST_FONTS");
    const std::string path = std::string(dir ? dir : "") + "/NotoSansThai-Regular.ttf";
    Text text;
    return dir && *dir && text.loadFonts({{path, 0}}) ? path : "";
}

// The heights of the bands of rows with ink in them, from the top.
std::vector<int> bands(const android::nanoraster::AlphaImage& img) {
    std::vector<int> out;
    bool in = false;
    for (int y = 0; y < img.h; y++) {
        bool any = false;
        for (int x = 0; x < img.w; x++) any = any || img.at(x, y) >= 64;
        if (any && !in) out.push_back(0);
        if (any) out.back()++;
        in = any;
    }
    return out;
}

int ink(const android::nanoraster::AlphaImage& img) {
    int n = 0;
    for (uint8_t a : img.a) n += a != 0;
    return n;
}

}  // namespace

TEST(RescueText, FontsForAddsTheLanguagesScriptFont) {
    const std::vector<Font> en = fontsFor("en", kDirs);
    ASSERT_EQ(en.size(), 2u);
    EXPECT_EQ(en[0].path, "/xmb/ps3-rodin-regular.ttf");
    EXPECT_EQ(en[1].path, "/sys/Roboto-Regular.ttf");

    // NotoSansCJK-Regular.ttc: 0 JP, 1 KR, 2 SC, 3 TC.
    EXPECT_EQ(fontsFor("ja", kDirs).back().index, 0);
    EXPECT_EQ(fontsFor("ko", kDirs).back().index, 1);
    EXPECT_EQ(fontsFor("zh-cn", kDirs).back().index, 2);
    EXPECT_EQ(fontsFor("zh-tw", kDirs).back().index, 3);
    EXPECT_EQ(fontsFor("ja", kDirs).back().path, "/sys/NotoSansCJK-Regular.ttc");
    EXPECT_EQ(fontsFor("ar", kDirs).back().path, "/sys/NotoNaskhArabic-Regular.ttf");
    EXPECT_EQ(fontsFor("he", kDirs).back().path, "/sys/NotoSansHebrew-Regular.ttf");
    EXPECT_EQ(fontsFor("th", kDirs).back().path, "/sys/NotoSansThai-Regular.ttf");
    EXPECT_EQ(fontsFor("es", kDirs).size(), 2u);   // Latin scripts need no third face
    // The same answers however the caller spells the code.
    EXPECT_EQ(fontsFor("iw", kDirs).back().path, "/sys/NotoSansHebrew-Regular.ttf");
    EXPECT_EQ(fontsFor("ZH-TW", kDirs).back().index, 3);
    EXPECT_EQ(fontsFor("zh-Hant", kDirs).back().index, 3);
    EXPECT_EQ(fontsFor("zh-Hans-HK", kDirs).back().index, 2);   // the script wins over the region
    EXPECT_EQ(fontsFor("", kDirs).size(), 2u);
}

TEST(RescueText, NoFontIsTheBitmapFontInEnglish) {
    android::i18nLoadFromText("es", "{\"Close Game\":\"Cerrar juego\"}");
    Text text;
    EXPECT_FALSE(text.loadFonts({{"/nonexistent/font.ttf", 0}}));
    EXPECT_EQ(text.faceCount(), 0u);
    EXPECT_FALSE(text.translatable());
    // Latin-1 only, so the English key even with Spanish loaded.
    EXPECT_EQ(text.translate("Close Game"), "Close Game");
    const auto img = text.render("Close Game", 32);
    EXPECT_GT(img.w, 0);
    EXPECT_GT(ink(img), 0);
    EXPECT_EQ(text.measure("Close Game", 32), img.w);
    android::i18nLoad("en");
}

TEST(RescueText, FreeTypeDrawsTheTranslation) {
    const std::string font = hostFont();
    if (font.empty()) GTEST_SKIP() << "no host font for the FreeType path";
    android::i18nLoadFromText("es", "{\"Close Game\":\"Cerrar juego\"}");
    Text text;
    ASSERT_TRUE(text.loadFonts({{font, 0}}));
    EXPECT_EQ(text.faceCount(), 1u);
    EXPECT_TRUE(text.translatable());
    EXPECT_EQ(text.translate("Close Game"), "Cerrar juego");
    EXPECT_EQ(text.translate("Resume"), "Resume");   // no entry: the key itself
    const std::string label = text.translate("Close Game");
    const auto img = text.render(label, 32);
    EXPECT_EQ(img.h, 32);
    EXPECT_GT(img.w, 0);
    EXPECT_GT(ink(img), 0);
    EXPECT_EQ(text.measure(label, 32), img.w);
    // A code point the face lacks still measures and draws (the .notdef box), never crashes.
    EXPECT_GT(text.measure("\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0", 32), 0);
    android::i18nLoad("en");
}

// A plain font where the CJK collection is expected does not have the face asked for: its first draws.
TEST(RescueText, AFileWithoutTheLanguagesFaceDrawsWithItsFirst) {
    const std::string font = hostFont();
    if (font.empty()) GTEST_SKIP() << "no host font for the FreeType path";
    Text first, absent;
    ASSERT_TRUE(first.loadFonts({{font, 0}}));
    ASSERT_TRUE(absent.loadFonts({{font, 200}}));
    EXPECT_EQ(absent.faceCount(), 1u);
    EXPECT_EQ(absent.render("Close Game", 32).a, first.render("Close Game", 32).a);
}

TEST(RescueText, EdgesDoNotCrashOrRunAway) {
    Text text;
    EXPECT_EQ(text.translate(nullptr), "");
    EXPECT_FALSE(text.loadFonts({}));
    EXPECT_EQ(text.faceCount(), 0u);
    EXPECT_FALSE(text.loadFonts({{"/nonexistent/font.ttf", -1}}));
    EXPECT_EQ(text.measure("", 32), 0);
    EXPECT_EQ(text.render("", 32).w, 0);   // the bitmap font's empty image
    // A height no screen asks for is clamped, not allocated.
    const auto img = text.render("Close Game", 1 << 24);
    EXPECT_LE(img.h, 16 * (512 / 16));
    EXPECT_LE(text.measure("Close Game", 1 << 24), text.measure("Close Game", 512));
}

TEST(RescueText, LoadLocaleWithoutTheFontsFallsBackToEnglishBitmapText) {
    Text text;
    EXPECT_EQ(loadLocale(text, "es-ES", kDirs), "es");
    EXPECT_EQ(text.faceCount(), 0u);
    EXPECT_FALSE(text.translatable());
    EXPECT_EQ(text.translate("Close Game"), "Close Game");
    EXPECT_GT(ink(text.render(text.translate("Close Game"), 32)), 0);
    android::i18nLoad("en");
}

// The fonts come from the folders the program names: a face put under the system folder's name for
// the language is the one that draws, and it is the only one there.
TEST(RescueText, LoadLocaleTakesTheFontsFromTheFoldersItIsGiven) {
    const std::string font = hostFont();
    if (font.empty()) GTEST_SKIP() << "no host font for the FreeType path";
    char dir[] = "/tmp/rescuefontsXXXXXX";
    ASSERT_TRUE(mkdtemp(dir) != nullptr);
    const std::string face = std::string(dir) + "/NotoSansThai-Regular.ttf";
    ASSERT_EQ(symlink(font.c_str(), face.c_str()), 0);
    Text text;
    EXPECT_EQ(loadLocale(text, "th-TH", {"/xmb", dir}), "th");
    EXPECT_EQ(text.faceCount(), 1u);
    EXPECT_EQ(loadLocale(text, "ja-JP", {"/xmb", dir}), "ja");   // the Thai face is not Japanese's
    EXPECT_EQ(text.faceCount(), 0u);
    unlink(face.c_str());
    rmdir(dir);
    android::i18nLoad("en");
}

TEST(RescueText, AThaiToneMarkIsWholeAndClearOfTheVowelUnderIt) {
    const std::string font = thaiFont();
    if (font.empty()) GTEST_SKIP() << "no Thai font (NANO_TEST_FONTS)";
    Text text;
    ASSERT_TRUE(text.loadFonts({{font, 0}}));
    const struct { const char *with, *without, *alone; } cases[] = {
        {"ที่", "ที", "  ่"}, {"ขึ้", "ขึ", "  ้"}, {"น้ำ", "นำ", "  ้"}};
    for (int px : {32, 48, 64})
        for (const auto& k : cases) {
            SCOPED_TRACE(std::string(k.with) + " at " + std::to_string(px));
            const auto img = text.render(k.with, px);
            const std::vector<int> with = bands(img), without = bands(text.render(k.without, px)),
                                   alone = bands(text.render(k.alone, px));
            ASSERT_EQ(alone.size(), 1u);
            ASSERT_EQ(with.size(), without.size() + 1);   // an empty row between the mark and what is under it
            EXPECT_EQ(with[0], alone[0]);                 // no row of the mark is cut
            EXPECT_EQ(img.w, text.measure(k.with, px));
            EXPECT_EQ(img.h - img.above, px);
            EXPECT_LE(img.above, px / 4);
        }
    // Every Thai line stands on the same height; another line has no rows above its own.
    EXPECT_EQ(text.render("ปิด", 32).above, text.render("เครื่อง", 32).above);
    EXPECT_EQ(text.render("Power Off", 32).above, 0);
    EXPECT_EQ(text.render("Power Off", 32).h, 32);
}

TEST(RescueText, AThaiVowelMovedOffAStemIsWholeAtTheLinesStart) {
    const std::string font = thaiFont();
    if (font.empty()) GTEST_SKIP() << "no Thai font (NANO_TEST_FONTS)";
    Text text;
    ASSERT_TRUE(text.loadFonts({{font, 0}}));
    for (int px : {16, 32, 48, 64})   // the text scales 1 to 4
        for (const char* word : {"ปิด", "ปี่", "ปืน", "ฝึก"}) {
            SCOPED_TRACE(std::string(word) + " at " + std::to_string(px));
            const auto img = text.render(word, px);
            EXPECT_EQ(ink(img), ink(text.render(std::string(" ") + word, px)));   // there it has room
            EXPECT_EQ(img.w - img.left, text.measure(word, px));
            EXPECT_LE(img.left, px / 4);   // the row's inset
        }
    EXPECT_GT(text.render("ปิด", 64).left, 0);
    EXPECT_EQ(text.render("ที่", 64).left, 0);
    EXPECT_EQ(text.render("Power Off", 64).left, 0);
}

TEST(RescueText, KnowsWhatItsFontsCanDraw) {
    Text bitmap;   // no font: Latin-1
    EXPECT_TRUE(bitmap.covers("Super Mario World (USA)"));
    EXPECT_FALSE(bitmap.covers("ゼルダの伝説"));
    const std::string font = hostFont();
    if (font.empty()) GTEST_SKIP() << "no host font for the FreeType path";
    Text text;
    ASSERT_TRUE(text.loadFonts({{font, 0}}));
    EXPECT_TRUE(text.covers("Super Mario World (USA)"));
    EXPECT_TRUE(text.covers("Pokémon"));
    EXPECT_FALSE(text.covers("ゼルダの伝説"));
    EXPECT_FALSE(text.covers("Zelda ゼルダ"));
}
