// The Bluetooth remote's side of Nano's player (NanoMediaKeys.h): a button's command is taken once and
// none is lost, a song without tags has a title, and the metadata file is valid JSON whatever a tag holds.

#include <gtest/gtest.h>

#include <functional>
#include <string>

#include "NanoJson.h"
#include "NanoMediaKeys.h"

using namespace android;

namespace {

// The command key as Linux's store has it: writing the value it already holds is no change.
struct Key {
    std::string value;
    uint32_t serial = 1;
    std::function<void()> onClear;   // what happens while Nano clears the key
    void set(const std::string& v) {
        if (v == value) return;
        value = v;
        serial++;
    }
    std::string take(uint32_t& seen) {
        return mediakeys::takeCommand(seen, [this] { return serial; }, [this] { return value; }, [this] {
            set("");
            const std::function<void()> then = onClear;
            onClear = nullptr;   // once
            if (then) then();
        });
    }
};

}  // namespace

TEST(MediaKeys, ACommandIsTakenOnce) {
    Key k;
    uint32_t seen = 0;
    EXPECT_EQ(k.take(seen), "");
    k.set("next");
    EXPECT_EQ(k.take(seen), "next");
    EXPECT_EQ(k.value, "");
    EXPECT_EQ(k.take(seen), "");
    k.set("next");
    EXPECT_EQ(k.take(seen), "next");
}

// The press was left in the key, counted as seen, and Next did nothing until another button was pressed.
TEST(MediaKeys, APressWhileTheKeyIsClearedIsTheNextCommand) {
    Key k;
    uint32_t seen = 0;
    k.set("next");
    k.onClear = [&k] { k.set("next"); };
    EXPECT_EQ(k.take(seen), "next");
    EXPECT_EQ(k.take(seen), "next");
    EXPECT_EQ(k.take(seen), "");
    k.set("next");
    EXPECT_EQ(k.take(seen), "next");
}

TEST(MediaKeys, ASongWithoutTagsHasATitle) {
    EXPECT_EQ(mediakeys::songTitle("Tag", "Library", "/sdcard/Music/a.mp3"), "Tag");
    EXPECT_EQ(mediakeys::songTitle("", "Library", "/sdcard/Music/a.mp3"), "Library");
    EXPECT_EQ(mediakeys::songTitle("", "", "/sdcard/Music/01. Intro.mp3"), "01. Intro");
    EXPECT_EQ(mediakeys::songTitle("", "", "noext"), "noext");
    EXPECT_EQ(mediakeys::songTitle("", "", ""), "");
}

TEST(MediaKeys, TheMetadataFileIsValidWhateverATagHolds) {
    const std::string text = mediakeys::metaJson("A \"B\" \\ C\x01", "Beyonc\xe9", "Line\none", "music", 61.4);
    njson::Value v;
    ASSERT_TRUE(njson::parse(text, &v)) << text;
    EXPECT_EQ(v.getString("title"), "A \"B\" \\ C\x01");
    EXPECT_NE(text.find("C\\u0001"), std::string::npos) << text;   // never raw: Linux's reader refuses it
    EXPECT_EQ(v.getString("artist"), "Beyonc\xEF\xBF\xBD");
    EXPECT_EQ(v.getString("album"), "Line one");
    EXPECT_EQ(v.getString("kind"), "music");
    EXPECT_NE(text.find("\"dur\":61"), std::string::npos) << text;
}
