// The CPU Quick Menu's shared text (NanoRescueText.h): the locale rule and font choice both
// rescues load by, the bitmap fallback in English, and FreeType drawing a translation when a
// font is there to draw it with.

#include "NanoRescueText.h"

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoI18n.h"

using namespace android::nanorescuetext;

namespace {

// A font the host running the test is likely to have, for the FreeType path; the device paths
// (fontsFor) do not exist on a host.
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

int ink(const android::nanoraster::AlphaImage& img) {
    int n = 0;
    for (uint8_t a : img.a) n += a != 0;
    return n;
}

}  // namespace

TEST(RescueText, LocaleCodeIsNanoRescuesRule) {
    EXPECT_EQ(localeCode("en-US"), "en");
    EXPECT_EQ(localeCode(""), "en");
    EXPECT_EQ(localeCode("es-ES"), "es");
    EXPECT_EQ(localeCode("pt-BR"), "pt");
    EXPECT_EQ(localeCode("iw-IL"), "he");   // Android's older spellings
    EXPECT_EQ(localeCode("no-NO"), "nb");
    EXPECT_EQ(localeCode("zh-CN"), "zh-cn");
    EXPECT_EQ(localeCode("zh-TW"), "zh-tw");
    EXPECT_EQ(localeCode("zh-HK"), "zh-tw");
    EXPECT_EQ(localeCode("zh-Hant-TW"), "zh-tw");
    EXPECT_EQ(localeCode("JA-JP"), "ja");
    EXPECT_EQ(localeCode("es_ES"), "es");        // the POSIX spelling too
    EXPECT_EQ(localeCode("zh-Hans-CN"), "zh-cn");
    EXPECT_EQ(localeCode("zh-MO"), "zh-tw");
    EXPECT_EQ(localeCode("zh-Hant"), "zh-tw");
    // The code names a translation file: no path, no empty language.
    EXPECT_EQ(localeCode("../../etc/passwd"), "en");
    EXPECT_EQ(localeCode("-ES"), "en");
    EXPECT_EQ(localeCode("e-ES"), "en");
    EXPECT_EQ(localeCode("english-US"), "en");
}

TEST(RescueText, FontsForAddsTheLanguagesScriptFont) {
    const std::vector<Font> en = fontsFor("en");
    ASSERT_EQ(en.size(), 2u);
    EXPECT_EQ(en[0].path, "/system/etc/nano_xmb/fonts/ps3-rodin-regular.ttf");
    EXPECT_EQ(en[1].path, "/system/fonts/Roboto-Regular.ttf");

    // NotoSansCJK-Regular.ttc: 0 JP, 1 KR, 2 SC, 3 TC.
    EXPECT_EQ(fontsFor("ja").back().index, 0);
    EXPECT_EQ(fontsFor("ko").back().index, 1);
    EXPECT_EQ(fontsFor("zh-cn").back().index, 2);
    EXPECT_EQ(fontsFor("zh-tw").back().index, 3);
    EXPECT_EQ(fontsFor("ja").back().path, "/system/fonts/NotoSansCJK-Regular.ttc");
    EXPECT_EQ(fontsFor("ar").back().path, "/system/fonts/NotoNaskhArabic-Regular.ttf");
    EXPECT_EQ(fontsFor("he").back().path, "/system/fonts/NotoSansHebrew-Regular.ttf");
    EXPECT_EQ(fontsFor("th").back().path, "/system/fonts/NotoSansThai-Regular.ttf");
    EXPECT_EQ(fontsFor("es").size(), 2u);   // Latin scripts need no third face
    // The same answers however the caller spells the code.
    EXPECT_EQ(fontsFor("iw").back().path, "/system/fonts/NotoSansHebrew-Regular.ttf");
    EXPECT_EQ(fontsFor("ZH-TW").back().index, 3);
    EXPECT_EQ(fontsFor("zh-Hant").back().index, 3);
    EXPECT_EQ(fontsFor("").size(), 2u);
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

TEST(RescueText, LoadLocaleOnAHostWithoutTheDevicePathsFallsBack) {
    Text text;
    // Without the shipped fonts and translations at their device paths this is English bitmap
    // text, not a crash; with them (a device) it is Spanish FreeType. Either draws.
    EXPECT_EQ(loadLocale(text, "es-ES"), "es");
    EXPECT_FALSE(text.translate("Close Game").empty());
    EXPECT_GT(ink(text.render(text.translate("Close Game"), 32)), 0);
    android::i18nLoad("en");
}
