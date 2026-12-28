// Whatever points at a game by its place in a list follows the game when the list changes (NanoListMove.h):
// the lists open in the home, those kept behind the Quick Menu, the option menu. What NanoMenu does with it
// is played by the host scenarios games_moved_*.jsonl.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoListMove.h"

using android::listmove::DeletedFiles;
using android::listmove::FilePlaces;
using android::listmove::followFiles;
using android::listmove::gained;
using android::listmove::highlightedRow;
using android::listmove::keepsList;
using android::listmove::Moved;

namespace {

using List = std::vector<std::string>;

TEST(ListMove, AGameFoundLaterMovesTheOnesAfterIt) {
    const List before = {"b", "c"}, now = {"a", "b", "c"};
    const Moved m(before, now);
    EXPECT_EQ(1, m.of(0));
    EXPECT_EQ(2, m.of(1));
    EXPECT_EQ(2, m.highlight(1));
}

TEST(ListMove, AGameThatLeftIsNoOther) {
    const List before = {"a", "b", "c"}, now = {"a", "c"};
    const Moved m(before, now);
    EXPECT_EQ(0, m.of(0));
    EXPECT_EQ(-1, m.of(1));   // not "c", which has its place now
    EXPECT_EQ(1, m.of(2));
    EXPECT_EQ(1, m.highlight(1));
}

TEST(ListMove, TheHighlightStaysInAListThatGotShorter) {
    const List before = {"a", "b", "c"}, one = {"a"}, none;
    EXPECT_EQ(0, Moved(before, one).highlight(2));
    EXPECT_EQ(0, Moved(before, none).highlight(2));
    EXPECT_EQ(-1, Moved(before, none).of(2));
}

TEST(ListMove, APlaceOutsideTheListIsNoGame) {
    const List same = {"a", "b"};
    const Moved m(same, same);
    EXPECT_EQ(1, m.of(1));
    EXPECT_EQ(-1, m.of(-1));
    EXPECT_EQ(-1, m.of(2));
    EXPECT_EQ(1, m.highlight(7));
}

TEST(ListMove, ANewOrderMovesEveryGame) {
    const List before = {"a", "b", "c"}, now = {"c", "a", "b"};   // "c" was starred
    const Moved m(before, now);
    EXPECT_EQ(1, m.of(0));
    EXPECT_EQ(2, m.of(1));
    EXPECT_EQ(0, m.of(2));
}

TEST(ListMove, TheRowOfARebuiltList) {
    const auto self = [](const std::string& row) { return row; };
    bool found = false;
    EXPECT_EQ(2, highlightedRow(List{"a", "b", "c"}, self, "c", 1, &found));
    EXPECT_TRUE(found);
    EXPECT_EQ(1, highlightedRow(List{"a", "b"}, self, "c", 1, &found));   // gone: as near as it was
    EXPECT_FALSE(found);
    EXPECT_EQ(0, highlightedRow(List{"a"}, self, "c", 1));
    EXPECT_EQ(0, highlightedRow(List{}, self, "c", 1));
    EXPECT_EQ(1, highlightedRow(List{"", "b"}, self, "", 1, &found));     // a row that names no game
    EXPECT_FALSE(found);
}

// Rows that look the same (the parts of a list of radio stations that all have one name).
TEST(ListMove, TheHighlightStaysOnItsOwnOfSeveralSameRows) {
    const auto self = [](const std::string& row) { return row; };
    bool found = false;
    EXPECT_EQ(2, highlightedRow(List{"a", "a", "a"}, self, "a", 2, &found));
    EXPECT_TRUE(found);
    EXPECT_EQ(1, highlightedRow(List{"b", "a", "a"}, self, "a", 0, &found));   // another row is there now
    EXPECT_TRUE(found);
}

// Two videos titled "01": the one the highlight is on got its poster, or a card's videos came in before it.
TEST(ListMove, TheHighlightStaysOnItsVideoAmongTwoOfOneTitle) {
    struct Row { std::string title, file; };
    using Rows = std::vector<Row>;
    const auto file = [](const Row& r) { return r.file; };
    const Row stub = {"Media Folders", ""}, one = {"01", "/a/Season 1/01.mkv"}, two = {"01", "/a/Season 2/01.mkv"};
    bool found = false;
    EXPECT_EQ(2, highlightedRow(Rows{stub, one, two}, file, two.file, 2, &found));
    EXPECT_TRUE(found);
    EXPECT_EQ(3, highlightedRow(Rows{stub, {"00", "/b/00.mkv"}, one, two}, file, two.file, 2, &found));
    EXPECT_TRUE(found);
}

struct Film { std::string file; };
using Films = std::vector<Film>;
struct FilmRow { int kind, a; std::string payloadStr; };
constexpr int kFilm = 7, kStream = 8;

// Review round 2: the Options menu of film B was open when a card's films came in before it, and Delete took
// the film that had B's place by then.
TEST(ListMove, AMenuKeepsItsFilmWhenACardsFilmsComeInBeforeIt) {
    const Films now = {{"/card/X.mkv"}, {"/card/Y.mkv"}, {"/int/A.mkv"}, {"/int/B.mkv"}};
    FilePlaces<Films> places(now);
    EXPECT_EQ(3, places.of(1, "/int/B.mkv"));
    EXPECT_EQ(2, places.of(0, "/int/A.mkv"));
    EXPECT_EQ(0, places.of(0, "/card/X.mkv"));   // did not move
}

TEST(ListMove, AFileThatLeftTheListIsNoOther) {
    const Films now = {{"/a"}, {"/c"}}, none;
    FilePlaces<Films> places(now), empty(none);
    EXPECT_EQ(-1, places.of(1, "/b"));   // not "/c", which has its place now
    EXPECT_EQ(-1, places.of(9, "/b"));
    EXPECT_EQ(1, places.of(9, "/c"));
    EXPECT_EQ(-1, empty.of(0, "/a"));
}

// The search's own rows have no path: their place was looked up just before.
TEST(ListMove, ARowWithoutAPathKeepsItsPlace) {
    const Films now = {{"/a"}, {"/b"}};
    FilePlaces<Films> places(now);
    EXPECT_EQ(1, places.of(1, ""));
    EXPECT_EQ(-1, places.of(2, ""));
    EXPECT_EQ(-1, places.of(-1, ""));
}

// A film deleted from an open playlist or folder: the rows after it named the film after their own.
TEST(ListMove, TheRowsOfAnOpenListFollowADelete) {
    const Films now = {{"/a"}, {"/c"}, {"/d"}};   // "/b" was deleted
    std::vector<FilmRow> rows = {{kFilm, 0, "/a"}, {kFilm, 1, "/b"}, {kFilm, 2, "/c"}, {kFilm, 3, "/d"},
                                 {kStream, -1, "http://tv"}};
    int sel = 1;
    FilePlaces<Films> places(now);
    followFiles(&rows, &sel, kFilm, &places);
    ASSERT_EQ(4u, rows.size());
    EXPECT_EQ("/c", rows[1].payloadStr);
    EXPECT_EQ(1, rows[1].a);
    EXPECT_EQ(2, rows[2].a);
    EXPECT_EQ(-1, rows[3].a);   // a channel of the playlist: no file, it stays
    EXPECT_EQ(1, sel);          // the film after the deleted one
}

TEST(ListMove, TheHighlightStaysOnItsRowWhenAFileBeforeItGoes) {
    const Films now = {{"/b"}, {"/c"}};
    std::vector<FilmRow> rows = {{kFilm, 0, "/a"}, {kFilm, 1, "/b"}, {kFilm, 2, "/c"}};
    int sel = 2;
    FilePlaces<Films> places(now);
    followFiles(&rows, &sel, kFilm, &places);
    ASSERT_EQ(2u, rows.size());
    EXPECT_EQ(1, sel);
    EXPECT_EQ("/c", rows[1].payloadStr);

    const Films none;
    FilePlaces<Films> gone(none);
    followFiles(&rows, &sel, kFilm, &gone);
    EXPECT_TRUE(rows.empty());
    EXPECT_EQ(0, sel);
}

std::vector<std::string> filesOf(const Films& films) {
    std::vector<std::string> out;
    for (const Film& f : films) out.push_back(f.file);
    return out;
}

// Review round 2: a song deleted while a share was scanned was back in its album until the next scan had ended.
TEST(ListMove, AScanDoesNotBringBackWhatWasDeletedMeanwhile) {
    DeletedFiles gone;
    const uint64_t began = gone.count();
    gone.add("/share/b");
    Films found = {{"/share/a"}, {"/share/b"}, {"/share/c"}};
    std::vector<std::string> playlist = {"/share/b", "/share/c"};
    gone.takeOut(&found, began);
    gone.takeOut(&playlist, began);
    EXPECT_EQ((std::vector<std::string>{"/share/a", "/share/c"}), filesOf(found));
    EXPECT_EQ((std::vector<std::string>{"/share/c"}), playlist);
}

// Deleted, then copied back: the scan that began after the delete saw the new file.
TEST(ListMove, ALaterScanBringsBackAFileThatIsThereAgain) {
    DeletedFiles gone;
    const uint64_t first = gone.count();
    gone.add("/a");
    const uint64_t second = gone.count();
    gone.add("/b");
    Films late = {{"/a"}, {"/b"}, {"/c"}}, early = late;
    gone.takeOut(&late, second);
    EXPECT_EQ((std::vector<std::string>{"/a", "/c"}), filesOf(late));
    gone.takeOut(&early, first);   // the first scan's result, taken only now
    EXPECT_EQ((std::vector<std::string>{"/c"}), filesOf(early));

    gone.forget();
    const uint64_t third = gone.count();
    gone.add("/c");   // counted on, though the ones before are forgotten
    Films last = {{"/a"}, {"/c"}};
    gone.takeOut(&last, third);
    EXPECT_EQ((std::vector<std::string>{"/a"}), filesOf(last));
}

// A system's folders with games after a scan: one more is news, the same or fewer (a card taken out) are not.
TEST(ListMove, OneMoreFolder) {
    const std::string in = "/storage/emulated/0/ROMs/ps2", card = "/storage/1A2B-3C4D/ROMs/ps2";
    EXPECT_TRUE(gained({}, {in}));
    EXPECT_TRUE(gained({in}, {in, card}));
    EXPECT_TRUE(gained({in}, {card}));
    EXPECT_FALSE(gained({in, card}, {card, in}));
    EXPECT_FALSE(gained({in, card}, {in}));
    EXPECT_FALSE(gained({in}, {}));
    EXPECT_FALSE(gained({}, {}));
}

// Fewer games than the list has. A card not there yet keeps its games; a game deleted from a folder that has
// others goes. PR 160 (comment 8125436898): the only game removed in ScummVM stayed, and could not start.
TEST(ListMove, AShorterListIsTakenOrNot) {
    EXPECT_TRUE(keepsList(2, 1, false, false, false));    // the card's folder is not there
    EXPECT_TRUE(keepsList(1, 0, false, true, false));
    EXPECT_FALSE(keepsList(1, 1, false, false, false));   // one game fewer in the same folder
    EXPECT_FALSE(keepsList(1, 1, true, false, false));
    EXPECT_TRUE(keepsList(0, 0, true, true, false));      // the first moments: nothing is up yet
    EXPECT_FALSE(keepsList(1, 0, false, true, true));     // ScummVM's last game removed there
    EXPECT_FALSE(keepsList(1, 0, true, true, true));
}

}  // namespace
