// Game manuals (NanoManual): which file is a manual and how it is read, and the order and choice of a
// comic book manual's pages (OA-42).

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoManual.h"

using nanoarc::Entry;
using nanoarc::Err;
using nanoarc::Format;
using nanomanual::Kind;

namespace {

Entry file(const std::string& path, uint64_t size = 100) {
    Entry e;
    e.path = path;
    e.size = size;
    return e;
}

Entry linkEntry(const std::string& path) {
    Entry e = file(path);
    e.isLink = true;
    return e;
}

Entry folder(const std::string& path) {
    Entry e;
    e.path = path;
    e.isDir = true;
    return e;
}

}  // namespace

TEST(Manual, ExtensionsPdfFirstThenComics) {
    std::vector<std::string> exts;
    for (const char* const* e = nanomanual::kManualExts; *e; e++) exts.push_back(*e);
    EXPECT_EQ(exts, (std::vector<std::string>{".pdf", ".cbz", ".cb7", ".cbr"}));
}

TEST(Manual, KindByExtension) {
    EXPECT_EQ(nanomanual::kindOf("/m/manuals/Game.pdf"), Kind::Pdf);
    EXPECT_EQ(nanomanual::kindOf("/m/manuals/Game.PDF"), Kind::Pdf);
    EXPECT_EQ(nanomanual::kindOf("/m/manuals/Game.cbz"), Kind::Comic);
    EXPECT_EQ(nanomanual::kindOf("/m/manuals/Game.CB7"), Kind::Comic);
    EXPECT_EQ(nanomanual::kindOf("/m/manuals/Game.cbr"), Kind::Comic);
    EXPECT_EQ(nanomanual::kindOf("/m/manuals/Game.zip"), Kind::None);
    EXPECT_EQ(nanomanual::kindOf("/m/manuals/Game.txt"), Kind::None);
    EXPECT_EQ(nanomanual::kindOf(".pdf"), Kind::None);   // a name, not only an extension
    EXPECT_EQ(nanomanual::kindOf(""), Kind::None);
}

TEST(Manual, ComicFormatByExtension) {
    EXPECT_EQ(nanomanual::comicFormat("a.cbz"), Format::Zip);
    EXPECT_EQ(nanomanual::comicFormat("a.CBZ"), Format::Zip);
    EXPECT_EQ(nanomanual::comicFormat("a.cb7"), Format::SevenZip);
    EXPECT_EQ(nanomanual::comicFormat("a.cbr"), Format::Rar);
    EXPECT_EQ(nanomanual::comicFormat("a.pdf"), Format::None);
    EXPECT_EQ(nanomanual::comicFormat("a.zip"), Format::None);   // only a manual's names
}

TEST(Manual, ComicFormatByContentFirst) {
    // What the first bytes announce wins: a .cbz that is really a RAR is read (and refused) as a RAR,
    // and a .cbr that is really a zip or a 7z opens.
    EXPECT_EQ(nanomanual::comicFormat("a.cbz", Format::Rar), Format::Rar);
    EXPECT_EQ(nanomanual::comicFormat("a.cbr", Format::Zip), Format::Zip);
    EXPECT_EQ(nanomanual::comicFormat("a.CBR", Format::SevenZip), Format::SevenZip);
    EXPECT_EQ(nanomanual::comicFormat("a.cb7", Format::SevenZip), Format::SevenZip);
    // Content that announces no format: the extension decides.
    EXPECT_EQ(nanomanual::comicFormat("a.cbz", Format::None), Format::Zip);
    EXPECT_EQ(nanomanual::comicFormat("a.cb7", Format::None), Format::SevenZip);
    EXPECT_EQ(nanomanual::comicFormat("a.cbr", Format::None), Format::Rar);
    // Not a comic book manual's name: none, whatever the content.
    EXPECT_EQ(nanomanual::comicFormat("a.zip", Format::Zip), Format::None);
    EXPECT_EQ(nanomanual::comicFormat("a.pdf", Format::Zip), Format::None);
    EXPECT_EQ(nanomanual::comicFormat("", Format::Rar), Format::None);
}

TEST(Manual, UnsupportedFormatIsRarOrAnUndecodableFileList) {
    EXPECT_TRUE(nanomanual::unsupportedFormat(Err::Rar));
    EXPECT_TRUE(nanomanual::unsupportedFormat(Err::Unsupported));
    EXPECT_FALSE(nanomanual::unsupportedFormat(Err::None));
    EXPECT_FALSE(nanomanual::unsupportedFormat(Err::Corrupt));
    EXPECT_FALSE(nanomanual::unsupportedFormat(Err::Open));
}

TEST(Manual, PageNames) {
    EXPECT_TRUE(nanomanual::isPageName("p1.jpg"));
    EXPECT_TRUE(nanomanual::isPageName("Scans/P1.JPEG"));
    EXPECT_TRUE(nanomanual::isPageName("p1.png"));
    EXPECT_TRUE(nanomanual::isPageName("p1.webp"));
    EXPECT_TRUE(nanomanual::isPageName("p1.gif"));
    EXPECT_FALSE(nanomanual::isPageName("ComicInfo.xml"));
    EXPECT_FALSE(nanomanual::isPageName("notes.txt"));
    EXPECT_FALSE(nanomanual::isPageName("p1.heic"));
    EXPECT_FALSE(nanomanual::isPageName("._p1.jpg"));           // macOS's resource fork
    EXPECT_FALSE(nanomanual::isPageName("scans/.thumb.jpg"));   // hidden
    EXPECT_FALSE(nanomanual::isPageName("__MACOSX/p1.jpg"));
    EXPECT_FALSE(nanomanual::isPageName("scans/__MACOSX/p1.jpg"));
    EXPECT_FALSE(nanomanual::isPageName(".jpg"));
    EXPECT_FALSE(nanomanual::isPageName("scans/"));
}

TEST(Manual, NaturalOrderNumbersAsNumbers) {
    EXPECT_TRUE(nanomanual::naturalLess("p2.jpg", "p10.jpg"));
    EXPECT_FALSE(nanomanual::naturalLess("p10.jpg", "p2.jpg"));
    EXPECT_TRUE(nanomanual::naturalLess("p9", "p10"));
    EXPECT_TRUE(nanomanual::naturalLess("page 1", "page 1a"));
    // Leading zeros do not change the number; equal names fall back to plain order, so the order
    // is still strict.
    EXPECT_TRUE(nanomanual::naturalLess("p007", "p8"));
    EXPECT_TRUE(nanomanual::naturalLess("p01", "p1"));
    EXPECT_FALSE(nanomanual::naturalLess("p1", "p01"));
    EXPECT_FALSE(nanomanual::naturalLess("p1", "p1"));
    // Numbers longer than any integer type still compare by value.
    EXPECT_TRUE(nanomanual::naturalLess("p99999999999999999999", "p100000000000000000000"));
}

TEST(Manual, NaturalOrderIgnoresCaseAndKeepsFoldersTogether) {
    EXPECT_TRUE(nanomanual::naturalLess("a.jpg", "B.jpg"));
    EXPECT_TRUE(nanomanual::naturalLess("B.jpg", "c.jpg"));
    // A folder's pages before a longer name that shares its start.
    EXPECT_TRUE(nanomanual::naturalLess("ch1/p9.jpg", "ch1 extra.jpg"));
    EXPECT_TRUE(nanomanual::naturalLess("ch2/p10.jpg", "ch10/p1.jpg"));
}

TEST(Manual, ComicPagesInNaturalOrderImagesOnly) {
    const std::vector<Entry> entries = {
        file("p10.jpg"), file("p2.jpg"), file("P1.png"), file("ComicInfo.xml"), folder("extra"),
        file("._p3.jpg"), file("__MACOSX/p3.jpg"), file("p3.webp"), file("empty.jpg", 0),
        file("p2.jpg"),   // a second entry of the same name is one page
        linkEntry("p4.jpg"),
    };
    EXPECT_EQ(nanomanual::comicPages(entries),
              (std::vector<std::string>{"P1.png", "p2.jpg", "p3.webp", "p10.jpg"}));
}

TEST(Manual, ComicPagesAcrossFolders) {
    const std::vector<Entry> entries = {
        file("Manual/ch10/001.jpg"), file("Manual/ch2/010.jpg"), file("Manual/ch2/002.jpg"),
        file("Manual/cover.jpg"), file("Manual/ch1/1.jpg"),
    };
    EXPECT_EQ(nanomanual::comicPages(entries),
              (std::vector<std::string>{"Manual/ch1/1.jpg", "Manual/ch2/002.jpg", "Manual/ch2/010.jpg",
                                        "Manual/ch10/001.jpg", "Manual/cover.jpg"}));
}

TEST(Manual, NoPages) {
    EXPECT_TRUE(nanomanual::comicPages({}).empty());
    EXPECT_TRUE(nanomanual::comicPages({file("readme.txt"), folder("scans")}).empty());
}

TEST(Manual, PageDecodable) {
    EXPECT_TRUE(nanomanual::pageDecodable(2000, 3000));
    EXPECT_TRUE(nanomanual::pageDecodable(4000, 6000));    // 24 Mpx, the cap
    EXPECT_FALSE(nanomanual::pageDecodable(4001, 6000));
    EXPECT_FALSE(nanomanual::pageDecodable(0, 100));
    EXPECT_FALSE(nanomanual::pageDecodable(100, -1));
    EXPECT_FALSE(nanomanual::pageDecodable(100000, 100000));   // no int overflow
}

TEST(Manual, PageSizeFitsTheBox) {
    int w = 0, h = 0;
    nanomanual::pageSize(2000, 3000, 0, 640, 450, &w, &h);   // tall: fits the height
    EXPECT_EQ(w, 300);
    EXPECT_EQ(h, 450);
    nanomanual::pageSize(3000, 1000, 0, 640, 450, &w, &h);   // wide: fits the width
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 213);
    nanomanual::pageSize(320, 480, 0, 640, 450, &w, &h);     // small: scaled up as a PDF page is
    EXPECT_EQ(w, 300);
    EXPECT_EQ(h, 450);
}

TEST(Manual, PageSizeZooms) {
    int w = 0, h = 0;
    nanomanual::pageSize(2000, 3000, 1, 640, 450, &w, &h);   // fit width
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 960);
    nanomanual::pageSize(2000, 3000, 2, 640, 450, &w, &h);   // twice the width
    EXPECT_EQ(w, 1280);
    EXPECT_EQ(h, 1920);
}

TEST(Manual, PageSizeNeverOverTheCap) {
    int w = 0, h = 0;
    nanomanual::pageSize(1000, 10000, 2, 1920, 1080, &w, &h);   // 3840 x 38400 wanted
    EXPECT_LE(w, nanomanual::kMaxPageDim);
    EXPECT_LE(h, nanomanual::kMaxPageDim);
    EXPECT_EQ(h, nanomanual::kMaxPageDim);
    EXPECT_GE(w, 1);
    nanomanual::pageSize(1, 1, 0, 0, 0, &w, &h);   // no box yet: still a pixel
    EXPECT_EQ(w, 1);
    EXPECT_EQ(h, 1);
}

// A picture made for a zoom and a box is drawn pixel for pixel there, also where the size limit or the
// rounding decided its size.
TEST(Manual, APagesOwnPictureIsDrawnAsItIs) {
    const int pages[][2] = {{612, 792}, {2000, 3000}, {3000, 1000}, {333, 777}, {1000, 10000}, {10000, 1000}, {7, 5}};
    const int boxes[][2] = {{640, 446}, {720, 669}, {1280, 893}, {1920, 1004}, {446, 595}};
    for (const auto& p : pages)
        for (const auto& b : boxes)
            for (int zoom = 0; zoom < 3; zoom++) {
                int w = 0, h = 0, dw = 0, dh = 0;
                nanomanual::pageSize(p[0], p[1], zoom, b[0], b[1], &w, &h);
                nanomanual::pageSize(w, h, zoom, b[0], b[1], &dw, &dh);
                EXPECT_EQ(dw, w) << p[0] << "x" << p[1] << " in " << b[0] << "x" << b[1] << " zoom " << zoom;
                EXPECT_EQ(dh, h) << p[0] << "x" << p[1] << " in " << b[0] << "x" << b[1] << " zoom " << zoom;
            }
}

// A GIF page on Linux comes at its own size, whatever was asked: every zoom still shows it at its own.
TEST(Manual, APictureOfAnotherSizeIsDrawnAtTheZooms) {
    int w = 0, h = 0;
    nanomanual::pageSize(1600, 2400, 0, 640, 446, &w, &h);
    EXPECT_EQ(h, 446);
    EXPECT_EQ(w, 297);
    nanomanual::pageSize(1600, 2400, 1, 640, 446, &w, &h);
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 960);
}

namespace {

// A page the viewer keeps, as NanoMenu::PdfTex has it.
struct Slot {
    nanomanual::PageView view;
    unsigned tex = 0;
    uint64_t used = 0;
};

const nanomanual::PageView kPanel{5, 0, 640, 446};       // page 5, whole, on the handheld's screen
const nanomanual::PageView kMonitor{5, 0, 1920, 1004};   // the same on a monitor

nanomanual::PageView at(int page, int zoom = 0) { return {page, zoom, kPanel.boxW, kPanel.boxH}; }

}  // namespace

// A monitor plugged in: the panel's picture is shown until the monitor's comes, which is asked for.
TEST(ManualPages, AnotherScreenAsksForThePageAgain) {
    std::vector<Slot> slots = {{at(4), 1, 1}, {at(5), 2, 9}, {at(6), 3, 2}};
    EXPECT_EQ(nanomanual::findPage(slots, kPanel), 1);
    EXPECT_EQ(nanomanual::findPage(slots, kMonitor), -1);
    EXPECT_EQ(nanomanual::pageToShow(slots, kMonitor), 1);
    slots.push_back({kMonitor, 4, 10});
    EXPECT_EQ(nanomanual::pageToShow(slots, kMonitor), 3);
    EXPECT_EQ(nanomanual::pageToShow(slots, kPanel), 1);   // and back
}

// A zoom that could not be drawn (no memory for it) leaves the page on screen as it was.
TEST(ManualPages, AFailedZoomKeepsThePicture) {
    std::vector<Slot> slots = {{at(5, 0), 1, 3}, {at(5, 1), 2, 7}, {at(5, 2), 0, 8}, {at(6, 2), 3, 9}};
    EXPECT_EQ(nanomanual::findPage(slots, at(5, 2)), 2);     // not asked for each frame
    EXPECT_EQ(nanomanual::pageToShow(slots, at(5, 2)), 1);   // the last one shown
    EXPECT_EQ(nanomanual::pageToShow(slots, at(7)), -1);
    slots = {{at(5), 0, 1}};
    EXPECT_EQ(nanomanual::pageToShow(slots, at(5)), -1);     // nothing to show: the viewer says so
}

TEST(ManualPages, TurningToAFailedPageAsksForItAgain) {
    std::vector<Slot> slots = {{at(4), 1, 1}, {at(5), 0, 2}, {at(6), 0, 3}, {at(5, 1), 2, 4}};
    nanomanual::forgetFailed(&slots, 5);
    ASSERT_EQ(slots.size(), 3u);
    EXPECT_EQ(nanomanual::findPage(slots, at(5)), -1);
    EXPECT_EQ(nanomanual::findPage(slots, at(5, 1)), 2);   // a picture stays
    EXPECT_EQ(nanomanual::findPage(slots, at(6)), 1);      // and another page's failure
}

TEST(ManualPages, DropsWhatIsNeitherShownNorNext) {
    // At page 5: page 3 goes, though the neighbours were not used for longer.
    std::vector<Slot> slots = {{at(4), 1, 1}, {at(5), 2, 9}, {at(6), 3, 2}, {at(3), 4, 8}};
    EXPECT_EQ(nanomanual::pageToDrop(slots, at(5)), 3);
    // Zoomed: the picture shown meanwhile stays, the longest unused of the old zoom goes.
    EXPECT_EQ(nanomanual::pageToDrop(slots, at(5, 1)), 0);
    // Shown and all just as old as it, as when several pages come in one frame: not the one on screen.
    slots = {{at(5), 1, 9}, {at(5, 1), 0, 9}, {at(6, 1), 2, 9}, {at(3, 1), 3, 9}};
    EXPECT_EQ(nanomanual::pageToDrop(slots, at(5, 1)), 3);
    // Only the page and its neighbours: a neighbour, never the picture on screen.
    slots = {{at(5), 1, 1}, {at(6), 2, 2}};
    EXPECT_EQ(nanomanual::pageToDrop(slots, at(5)), 1);
    slots = {{at(5), 1, 1}};
    EXPECT_EQ(nanomanual::pageToDrop(slots, at(5)), -1);
}
