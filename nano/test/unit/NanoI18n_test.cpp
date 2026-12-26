#include "NanoI18n.h"
#include "NanoTextDirection.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include <gtest/gtest.h>

using android::i18nFormatSafe;
using android::i18nLoad;
using android::i18nReadFile;
using android::i18nLoadFromText;
using android::trDyn;

TEST(NanoI18n, FormatSafeTable) {
    struct Case { const char* key; const char* value; bool safe; };
    const Case cases[] = {
        {"Hello", "Hallo", true},
        {"50 % done", "50 % fertig", true},              // no conversions: '%' is literal
        {"%d files", "%d Dateien", true},
        {"%d files", "%s Dateien", false},               // type changed
        {"%d files", "Dateien", false},                  // conversion dropped
        {"Files", "%s Dateien", false},                  // conversion added to plain text
        {"%s of %s", "%s von %s", true},
        {"%s of %d", "%d von %s", false},                // order matters
        {"%1$s of %2$s", "%1$s von %2$s", true},
        {"%1$s of %2$s", "%2$s: %1$s", true},             // numbered: a translation may reorder them
        {"%2$s, then %1$s", "%1$s %1$s %2$s", false},     // but not add one
        {"%2$s, then %1$s %1$s", "%1$s %2$s %1$s", true},
        {"%1$s of %2$s", "%s von %s", false},              // numbered in the key only
        {"%1$s of %2$d", "%2$s von %1$d", false},          // a type moved to another argument
        {"%.1f MB", "%.1f Mo", true},
        {"%.1f MB", "%f Mo", false},
        {"%lld B", "%lld o", true},
        {"%lld B", "%d o", false},
        {"%d%%", "%d %%", true},
        {"%d%%", "%d%", true},                           // a lone '%' at the end is not a conversion
        {"% d", "% d", true},
        {"%d", "% d", false},                            // the space flag counts in a format
        {"%-5s|", "%-5s|", true},
    };
    for (const Case& c : cases) EXPECT_EQ(i18nFormatSafe(c.key, c.value), c.safe) << c.key << " -> " << c.value;
}

TEST(NanoI18n, EnglishAndMissingLocalesPassThrough) {
    const char* key = "Hello %s";
    i18nLoad("en");
    EXPECT_EQ(trDyn(key), key);
    i18nLoad(nullptr);
    EXPECT_EQ(trDyn(key), key);
    i18nLoad("xx-nonexistent");   // no file on the host: passthrough, not a crash
    EXPECT_EQ(trDyn(key), key);
    EXPECT_EQ(trDyn(nullptr), nullptr);
    EXPECT_STREQ(trDyn(""), "");
}

TEST(NanoI18n, LoadFromTextFiltersUnsafeTranslations) {
    i18nLoadFromText("t-filter", "{\"Hello\":\"Hallo\",\"%d files\":\"%s Dateien\",\"Empty\":\"\",\"Num\":3}");
    EXPECT_STREQ(trDyn("Hello"), "Hallo");
    EXPECT_STREQ(trDyn("%d files"), "%d files");
    EXPECT_STREQ(trDyn("Empty"), "Empty");
    EXPECT_STREQ(trDyn("Num"), "Num");
    i18nLoadFromText("t-broken", "{not json");
    EXPECT_STREQ(trDyn("Hello"), "Hello");
    i18nLoad("en");
}

TEST(NanoI18n, PointersStayValidAfterALocaleSwitch) {
    i18nLoadFromText("t-one", "{\"Back\":\"Zur\xC3\xBC" "ck\",\"Save\":\"Speichern\"}");
    const char* back = trDyn("Back");
    ASSERT_STREQ(back, "Zur\xC3\xBC" "ck");
    i18nLoadFromText("t-two", "{\"Back\":\"Retour\"}");
    EXPECT_STREQ(trDyn("Back"), "Retour");
    i18nLoad("en");
    EXPECT_STREQ(trDyn("Back"), "Back");
    EXPECT_STREQ(back, "Zur\xC3\xBC" "ck");
    // Even a language that is loaded again keeps the strings handed out before.
    i18nLoadFromText("t-one", "{\"Back\":\"Anders\"}");
    EXPECT_STREQ(trDyn("Back"), "Anders");
    EXPECT_STREQ(back, "Zur\xC3\xBC" "ck");
    i18nLoad("en");
}

// The /data override is in a tree Nano's user can write, and the rescue
// reads it at startup: a planted link or FIFO is not a translation file
// (and never waited on), and a huge file is not read into locked memory.
TEST(NanoI18n, APlantedNameIsNotATranslationFile) {
    char tmpl[] = "/tmp/nano-i18n-test.XXXXXX";
    const char* dir = mkdtemp(tmpl);
    ASSERT_NE(dir, nullptr);
    const std::string base = std::string(dir) + "/";
    std::string out;
    {
        FILE* f = fopen((base + "es.json").c_str(), "wb");
        ASSERT_NE(f, nullptr);
        fputs("{\"Hello\":\"Hola\"}", f);
        fclose(f);
    }
    EXPECT_TRUE(i18nReadFile((base + "es.json").c_str(), &out));
    EXPECT_EQ(out, "{\"Hello\":\"Hola\"}");
    ASSERT_EQ(symlink((base + "es.json").c_str(), (base + "link.json").c_str()), 0);
    EXPECT_FALSE(i18nReadFile((base + "link.json").c_str(), &out));
    ASSERT_EQ(mkfifo((base + "fifo.json").c_str(), 0644), 0);
    alarm(5);   // a blocking open would hang the rescue the same way
    EXPECT_FALSE(i18nReadFile((base + "fifo.json").c_str(), &out));
    alarm(0);
    {
        FILE* f = fopen((base + "huge.json").c_str(), "wb");
        ASSERT_NE(f, nullptr);
        const std::string chunk(8192, 'x');
        for (int i = 0; i < (1 << 20) / 8192 + 1; i++) fwrite(chunk.data(), 1, chunk.size(), f);
        fclose(f);
    }
    EXPECT_FALSE(i18nReadFile((base + "huge.json").c_str(), &out));
    EXPECT_FALSE(i18nReadFile((base + "missing.json").c_str(), &out));
    EXPECT_FALSE(i18nReadFile(dir, &out));   // a folder is not one either
    for (const char* n : {"es.json", "link.json", "fifo.json", "huge.json"})
        unlink((base + n).c_str());
    rmdir(dir);
    // A code that is a path names no file: English passthrough.
    const char* key = "Hello";
    i18nLoad("../../etc/passwd");
    EXPECT_EQ(trDyn(key), key);
}

// The Arabic and Hebrew texts say that Nano reads right to left; any other language, or a file
// without texts (Nano is in English then), takes it back.
TEST(NanoI18n, TheTextsSayWhichWayNanoReads) {
    const std::string texts = "{\"Hello\":\"\xd7\xa9\"}";
    for (const char* rtl : {"ar", "he"}) {
        android::i18nLoadFromText(rtl, texts);
        EXPECT_TRUE(android::nanoLanguageIsRtl()) << rtl;
        android::i18nLoadFromText("es", texts);
        EXPECT_FALSE(android::nanoLanguageIsRtl());
        android::i18nLoadFromText(rtl, texts);
        i18nLoad("en");
        EXPECT_FALSE(android::nanoLanguageIsRtl());
        android::i18nLoadFromText(rtl, texts);
        i18nLoad("../he");
        EXPECT_FALSE(android::nanoLanguageIsRtl());
        android::i18nLoadFromText(rtl, "{}");
        EXPECT_FALSE(android::nanoLanguageIsRtl()) << rtl;
    }
}
