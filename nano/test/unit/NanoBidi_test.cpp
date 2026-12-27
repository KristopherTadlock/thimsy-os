#include <gtest/gtest.h>

#include "NanoBidi.h"
#include "NanoTextDirection.h"

using namespace android;

// Hebrew letters: alef, bet; shalom = shin lamed vav final-mem.
#define ALEF "\xd7\x90"
#define BET "\xd7\x91"
#define SHALOM "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d"
// Arabic beh: as typed, and as drawn when it stands alone.
#define BEH "\xd8\xa8"
#define BEH_ISO "\xef\xba\x8f"

namespace {
// While it lives, Nano's own language is Arabic or Hebrew.
struct RtlNano {
  RtlNano() { nanoSetLanguageRtl(true); }
  ~RtlNano() { nanoSetLanguageRtl(false); }
};
}  // namespace

TEST(Bidi, LtrTextIsUnchanged) {
  EXPECT_EQ(nanoBidiVisual("Hello (World) 123"), "Hello (World) 123");
  EXPECT_EQ(nanoBidiVisual(""), "");
  EXPECT_EQ(nanoBidiVisual("caf\xc3\xa9"), "caf\xc3\xa9");
}

TEST(Bidi, Direction) {
  EXPECT_FALSE(nanoTextIsRtl(""));
  EXPECT_FALSE(nanoTextIsRtl("123 abc"));
  EXPECT_TRUE(nanoTextIsRtl("123 " SHALOM));     // digits are neutral: the first strong letter decides
  EXPECT_FALSE(nanoTextIsRtl("abc " ALEF));
  EXPECT_TRUE(nanoTextHasRtl("abc " ALEF));
  EXPECT_TRUE(nanoTextHasRtl("abc \xd8\xb3"));   // Arabic seen
  EXPECT_FALSE(nanoTextHasRtl("abc 123"));
}

TEST(Bidi, HebrewRunIsReversed) {
  EXPECT_EQ(nanoBidiVisual(SHALOM), "\xd7\x9d\xd7\x95\xd7\x9c\xd7\xa9");
}

TEST(Bidi, EmbeddedLatinAndDigitsKeepTheirOrder) {
  EXPECT_EQ(nanoBidiVisual(ALEF " 123 " BET), BET " 123 " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " abc " BET), BET " abc " ALEF);
}

TEST(Bidi, BracketsMirrorInsideRtl) {
  // Logical "alef(bet)" reads right to left, so the visual string opens with "(" again.
  EXPECT_EQ(nanoBidiVisual(ALEF "(" BET ")"), "(" BET ")" ALEF);
}

TEST(Bidi, ArabicJoiningForms) {
  // beh beh beh: final, medial, initial in visual (left-to-right) order.
  EXPECT_EQ(nanoBidiVisual("\xd8\xa8\xd8\xa8\xd8\xa8"), "\xef\xba\x90\xef\xba\x92\xef\xba\x91");
}

TEST(Bidi, LamAlefLigature) {
  EXPECT_EQ(nanoBidiVisual("\xd9\x84\xd8\xa7"), "\xef\xbb\xbb");
  // A zero-width non-joiner keeps them apart (isolated alef, isolated lam) and is itself dropped.
  EXPECT_EQ(nanoBidiVisual("\xd9\x84\xe2\x80\x8c\xd8\xa7"), "\xef\xba\x8d\xef\xbb\x9d");
}

TEST(Bidi, ZeroWidthAndDirectionMarksAreStripped) {
  EXPECT_EQ(nanoBidiVisual("a\xe2\x80\x8d" "b"), "ab");   // ZWJ
  EXPECT_EQ(nanoBidiVisual("a\xe2\x80\x8f" "b"), "ab");   // RLM
}

TEST(Bidi, MalformedInputDoesNotCrash) {
  for (const char* s : {"\xd7", "\xd8\xb3\xff", "\xe2\x80", "\xef\xbb", ALEF "\xc3", "\xf0\x9f", "\xff\xfe\xfd",
                        ALEF "\x80\x80\x80" BET}) {
    (void)nanoBidiVisual(s);
    (void)nanoTextIsRtl(s);
    (void)nanoTextHasRtl(s);
  }
}

// A stray lead byte ("\xc3" "A") or a truncated sequence at the end decodes as U+FFFD, so the
// character after it survives and no control character is produced.
TEST(Bidi, StrayLeadByteDoesNotEatTheNextCharacter) {
  const std::string v = nanoBidiVisual(ALEF "\xc3" "A");
  EXPECT_NE(v.find('A'), std::string::npos) << v;
  const std::string t = nanoBidiVisual(ALEF "\xc3");
  for (unsigned char c : t) EXPECT_GE(c, 0x20) << "control byte in output";
}

// "HDMI (PCM)", "Final Fantasy VII (USA)": the closing bracket stays with the opening one.
TEST(Bidi, BracketsAfterALatinNameStayAPair) {
  EXPECT_EQ(nanoBidiVisual(ALEF " HDMI (PCM)"), "HDMI (PCM) " ALEF);
  EXPECT_EQ(nanoBidiVisual(BEH " HDMI (PCM)"), "HDMI (PCM) " BEH_ISO);
  EXPECT_EQ(nanoBidiVisual(ALEF " VII (USA) (Disc 2) " BET), BET " VII (USA) (Disc 2) " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " a ({b.c})"), "a ({b.c}) " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " nano:<mode>."), ".nano:<mode> " ALEF);
  // Fullwidth brackets, as in a Japanese title.
  EXPECT_EQ(nanoBidiVisual(ALEF " A\xef\xbc\x88" "B\xef\xbc\x89"), "A\xef\xbc\x88" "B\xef\xbc\x89 " ALEF);
}

// "KiB/s (0 = no limit)" and "25 / 25   (25 found)": a bracket with the line's own language inside.
TEST(Bidi, BracketsAroundRtlTextAfterALatinName) {
  EXPECT_EQ(nanoBidiVisual(ALEF " KiB/s (0 = " BET ")"), "(" BET " = 0) KiB/s " ALEF);
  EXPECT_EQ(nanoBidiVisual(BEH " KiB/s (0 = " BEH ")"), "(" BEH_ISO " = 0) KiB/s " BEH_ISO);
  EXPECT_EQ(nanoBidiVisual("25 / 25   (25 " ALEF ")"), "(" ALEF " 25)   25 / 25");
  // Mirrored in a reversed run: guillemets and Japanese quotes too.
  EXPECT_EQ(nanoBidiVisual("\xc2\xab" BEH "\xc2\xbb"), "\xc2\xab" BEH_ISO "\xc2\xbb");
  EXPECT_EQ(nanoBidiVisual("\xe3\x80\x8c" ALEF "\xe3\x80\x8d"), "\xe3\x80\x8c" ALEF "\xe3\x80\x8d");
}

TEST(Bidi, UnpairedBracketsAreNeutral) {
  EXPECT_EQ(nanoBidiVisual(ALEF " (a"), "a) " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " a)"), "(a " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " () " BET), BET " () " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " (a]"), "[a) " ALEF);
}

// The battery's "25%", prices and temperatures: the sign stays on its side of the number.
TEST(Bidi, SignsStayWithTheirNumber) {
  EXPECT_EQ(nanoBidiVisual(ALEF " 100%"), "100% " ALEF);
  EXPECT_EQ(nanoBidiVisual(BEH " 25%."), ".25% " BEH_ISO);
  EXPECT_EQ(nanoBidiVisual(ALEF " (" BET " 50%)"), "(50% " BET ") " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " $12"), "$12 " ALEF);
  EXPECT_EQ(nanoBidiVisual("10\xe2\x82\xac " BEH), BEH_ISO " 10\xe2\x82\xac");             // euro
  EXPECT_EQ(nanoBidiVisual(ALEF " 45\xc2\xb0"), "45\xc2\xb0 " ALEF);                          // degrees
  EXPECT_EQ(nanoBidiVisual(BEH " \xd9\xa5\xd9\xaa"), "\xd9\xa5\xd9\xaa " BEH_ISO);          // Arabic 5 and percent sign
  EXPECT_EQ(nanoBidiVisual(BEH " \xd9\xa3\xd9\xab\xd9\xa5"), "\xd9\xa3\xd9\xab\xd9\xa5 " BEH_ISO);   // 3.5
  EXPECT_EQ(nanoBidiVisual(ALEF " % " BET), BET " % " ALEF);                                   // no number: neutral
}

TEST(Bidi, SignedNumbersFileTypesAndPathsKeepTheirStart) {
  EXPECT_EQ(nanoBidiVisual(ALEF ": -5"), "-5 :" ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " (.m3u)"), "(.m3u) " ALEF);
  EXPECT_EQ(nanoBidiVisual(BEH " .zip " BEH), BEH_ISO " .zip " BEH_ISO);
  EXPECT_EQ(nanoBidiVisual(ALEF " /volume1/media"), "/volume1/media " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF "-5"), "5-" ALEF);   // a prefix with a hyphen, not a minus
  EXPECT_EQ(nanoBidiVisual(ALEF "..."), "..." ALEF);
}

// What Nano writes with Latin units is not turned round, as the full algorithm would.
TEST(Bidi, NumbersWithLatinUnitsStayTogether) {
  EXPECT_EQ(nanoBidiVisual(ALEF " 1.5 GB " BET), BET " 1.5 GB " ALEF);
  EXPECT_EQ(nanoBidiVisual(BEH " 60 FPS."), ".60 FPS " BEH_ISO);
  EXPECT_EQ(nanoBidiVisual(ALEF "-1920 x 1080 " BET), BET " 1920 x 1080-" ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " 1 / 3"), "1 / 3 " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " 22/12/2026, 14:30"), "22/12/2026, 14:30 " ALEF);
}

// The fields of a legend or a row, two spaces or '|' apart, run in the line's direction.
TEST(Bidi, FieldsKeepTheLinesOrder) {
  EXPECT_EQ(nanoBidiVisual(ALEF "  Cross  Enter  " BET), BET "  Enter  Cross  " ALEF);
  EXPECT_EQ(nanoBidiVisual(ALEF " | L1: XMB | R1: QR"), "R1: QR | L1: XMB | " ALEF);
  EXPECT_EQ(nanoBidiVisual(BEH " IP  192.168.1.10"), "192.168.1.10  IP " BEH_ISO);
}

// In an English Nano a game or a network can have a Hebrew or Arabic name.
TEST(Bidi, RtlNameInALatinLine) {
  EXPECT_EQ(nanoBidiVisual("abc " ALEF BET " 12"), "abc 12 " BET ALEF);
  EXPECT_EQ(nanoBidiVisual("abc " BEH " 12"), "abc 12 " BEH_ISO);
  EXPECT_EQ(nanoBidiVisual("Join " ALEF " (5)?"), "Join (5) " ALEF "?");
  EXPECT_EQ(nanoBidiVisual("Play " ALEF BET ", 3 discs"), "Play " BET ALEF ", 3 discs");
}

// "Radio <name> 91.8 FM", "10:30 AM": the unit keeps all of the number before it, not its last digits.
TEST(Bidi, NumberWithASeparatorAndAUnitAfterAnRtlName) {
  EXPECT_EQ(nanoBidiVisual("Radio " ALEF BET " 91.8 FM"), "Radio " BET ALEF " 91.8 FM");
  EXPECT_EQ(nanoBidiVisual("Radio " BEH " 91.8 FM"), "Radio " BEH_ISO " 91.8 FM");
  EXPECT_EQ(nanoBidiVisual("TP-Link " ALEF BET " 2.4GHz"), "TP-Link " BET ALEF " 2.4GHz");
  EXPECT_EQ(nanoBidiVisual("a " ALEF BET " 10:30 AM"), "a " BET ALEF " 10:30 AM");
  EXPECT_EQ(nanoBidiVisual("a " ALEF BET " 1,234.5 MB"), "a " BET ALEF " 1,234.5 MB");
  EXPECT_EQ(nanoBidiVisual("a " ALEF BET " 2-4 Players"), "a " BET ALEF " 2-4 Players");
  EXPECT_EQ(nanoBidiVisual("/ROMs/" ALEF BET " 1.5b.zip"), "/ROMs/" BET ALEF " 1.5b.zip");
  // Without a unit the number is the name's, as in "Name 12".
  EXPECT_EQ(nanoBidiVisual("abc " ALEF BET " 1.5"), "abc 1.5 " BET ALEF);
}

// In an Arabic or Hebrew Nano a line that starts with a size, a name or a button is still a line of
// that language: "1.5 GB free of 100 GB" read the other way round before.
TEST(Bidi, LatinStartInAnRtlNano) {
  EXPECT_FALSE(nanoTextIsRtl("1.5 GB " ALEF " 100 GB"));
  const RtlNano rtl;
  EXPECT_TRUE(nanoTextIsRtl("1.5 GB " ALEF " 100 GB"));
  EXPECT_TRUE(nanoTextIsRtl("Zelda " BEH));
  EXPECT_FALSE(nanoTextIsRtl("Zelda 2"));
  EXPECT_EQ(nanoBidiVisual("1.5 GB " ALEF " 100 GB"), "100 GB " ALEF " 1.5 GB");
  EXPECT_EQ(nanoBidiVisual("1.5 GB " BEH " 100 GB"), "100 GB " BEH_ISO " 1.5 GB");
  EXPECT_EQ(nanoBidiVisual("Enter: " ALEF "    Back: " BET), BET " :Back    " ALEF " :Enter");
  EXPECT_EQ(nanoBidiVisual("Zelda (USA)"), "Zelda (USA)");
}

TEST(Bidi, PathsReadFromTheirFirstLetterInAnRtlNano) {
  const RtlNano rtl;
  EXPECT_FALSE(nanoTextIsRtl("/storage/" ALEF BET "/a.zip"));
  EXPECT_FALSE(nanoTextIsRtl("smb://nas/" BEH));
  EXPECT_EQ(nanoBidiVisual("/storage/" ALEF BET "/a.zip"), "/storage/" BET ALEF "/a.zip");
  EXPECT_EQ(nanoBidiVisual("smb://nas/" BEH), "smb://nas/" BEH_ISO);
}

// A game's place in its system folder, whole or cut at the front, and the end of a long address in
// the keyboard's preview: their callers say that they are paths. Nano's own texts can start alike.
TEST(Bidi, PathsWithoutTheirStartAreStatedByTheCaller) {
  const RtlNano rtl;
  const std::string loc = nanoBidiLtr("Action/" ALEF BET ".zip [PSX]");
  EXPECT_FALSE(nanoTextIsRtl(loc.c_str()));
  EXPECT_EQ(nanoBidiVisual(loc), "Action/" BET ALEF ".zip [PSX]");
  EXPECT_EQ(nanoBidiVisual(nanoBidiLtr("Role Playing/" BEH ".zip [PSX]")), "Role Playing/" BEH_ISO ".zip [PSX]");
  EXPECT_EQ(nanoBidiVisual(nanoBidiLtr("...ion/" ALEF BET ".zip [PSX]")), "...ion/" BET ALEF ".zip [PSX]");
  EXPECT_EQ(nanoBidiVisual(nanoBidiLtr(ALEF BET ".zip [PSX]")), BET ALEF ".zip [PSX]");
  EXPECT_EQ(nanoBidiLtr("Action/Game.zip [PSX]"), "Action/Game.zip [PSX]");   // nothing to reorder: as it is
  EXPECT_TRUE(nanoTextIsRtl("BD/DVD - " ALEF BET));
  EXPECT_EQ(nanoBidiVisual("L/R: " ALEF BET), BET ALEF " :L/R");
}

// Tatweel, as in Nano's own Arabic texts, joins the letters on both its sides.
TEST(Bidi, TatweelJoins) {
  EXPECT_EQ(nanoBidiVisual("\xd9\x84\xd9\x80"), "\xd9\x80\xef\xbb\x9f");                       // lam: initial
  EXPECT_EQ(nanoBidiVisual(BEH "\xd9\x80" BEH), "\xef\xba\x90\xd9\x80\xef\xba\x91");           // final, initial
}

// Lam, tanwin, alef ("awwalan"): the ligature, with the mark after it.
TEST(Bidi, LamAlefLigatureThroughAMark) {
  EXPECT_EQ(nanoBidiVisual("\xd9\x84\xd9\x8b\xd8\xa7"), "\xef\xbb\xbb\xd9\x8b");
  EXPECT_EQ(nanoBidiVisual(BEH "\xd9\x84\xd9\x8b\xd8\xa7"), "\xef\xbb\xbc\xd9\x8b\xef\xba\x91");
  EXPECT_EQ(nanoBidiVisual("\xd9\x84\xd9\x8b" BEH), "\xef\xba\x90\xef\xbb\x9f\xd9\x8b");   // no alef: no ligature
}

// The flag of England is a black flag and tag characters, which no font on the device has.
TEST(Bidi, TagCharactersAreStripped) {
  EXPECT_EQ(nanoBidiVisual("BBC \xf0\x9f\x8f\xb4\xf3\xa0\x81\xa7\xf3\xa0\x81\xbf"), "BBC \xf0\x9f\x8f\xb4");
}

// Bytes that are no character (NUL written in two bytes, a surrogate, a value past the last one)
// become U+FFFD each; the text after them stays.
TEST(Bidi, OverlongAndOutOfRangeBytes) {
#define BAD "\xef\xbf\xbd"
  EXPECT_EQ(nanoBidiVisual("\xc0\x80" ALEF), BAD BAD ALEF);
  EXPECT_EQ(nanoBidiVisual("\xed\xa0\x80" ALEF), BAD BAD BAD ALEF);
  EXPECT_EQ(nanoBidiVisual("\xf4\x90\x80\x80" ALEF), BAD BAD BAD BAD ALEF);
  EXPECT_FALSE(nanoTextHasRtl("\xe0\x97\x90"));   // not alef: two bytes are enough for it
#undef BAD
}
