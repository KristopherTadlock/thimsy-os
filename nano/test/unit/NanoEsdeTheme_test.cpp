// NanoEsdeTheme: resolution of a small theme, the H6 limits (include and variable bombs), and path
// confinement. Every bomb has to be refused or defused in well under a second.
#include "NanoEsdeTheme.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoLocaleCode.h"
#include "nano_test_unzip.h"
#include "nano_test_util.h"

using nanoesde::Element;
using nanoesde::LoadStats;
using nanoesde::Theme;

namespace {

const std::map<std::string, std::string> kSnes = {
    {"system.theme", "snes"}, {"system.name", "snes"}, {"system.fullName", "Super Nintendo"}};

bool loadTheme(Theme& t, const std::string& dir, const std::string& variant = "default",
               float aspect = 1.7778f, double* seconds = nullptr) {
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = t.load(dir, "", variant, "", "automatic", "", aspect, kSnes);
    if (seconds) *seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return ok;
}

void writeFile(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

const char kCaps[] =
    "<themeCapabilities><variant name=\"default\"><selectable>true</selectable></variant>"
    "</themeCapabilities>";

std::string tempTheme(const char* tag) {
    const std::string dir = nanotest::makeTempDir(tag);
    writeFile(dir + "/capabilities.xml", kCaps);
    return dir;
}

void removeTree(const std::string& dir) {
    if (!dir.empty() && system(("rm -rf '" + dir + "'").c_str()) != 0) fprintf(stderr, "left behind: %s\n", dir.c_str());
}

}  // namespace

TEST(EsdeTheme, ResolvesIncludesVariablesVariantsAndAspect) {
    const std::string dir = nanotest::fixture("esde/basic");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    EXPECT_EQ(t.capabilities().themeName, "Basic");
    const Element* title = t.element("system", "text", "title");
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->getS("text", ""), "Hello");   // defined in the included file
    EXPECT_EQ(title->get("color")->rgba, 0xff8800ffu);
    const Element* logo = t.element("system", "image", "logo");
    ASSERT_NE(logo, nullptr);
    // ${system.*} stays raw in paths: the renderer fills it in per system.
    EXPECT_EQ(logo->getPath("path"), dir + "/logos/${system.theme}.svg");
    EXPECT_FLOAT_EQ(logo->getPair("pos", 1, 0), 0.25f);
    // A ./../ variable resolves against the file that defines it.
    const Element* bg = t.element("gamelist", "image", "bg");
    ASSERT_NE(bg, nullptr);
    EXPECT_EQ(bg->getPath("path"), dir + "/art/bg.png");
    EXPECT_EQ(t.stats().files, 2u);

    Theme alt;
    ASSERT_TRUE(loadTheme(alt, dir, "alt", 1.3333f));
    EXPECT_EQ(alt.element("system", "text", "title")->getS("text", ""), "Alt Hello");
    EXPECT_FLOAT_EQ(alt.element("system", "image", "logo")->getPair("pos", 1, 0), 0.3f);
}

TEST(EsdeTheme, SelfIncludeIsRefusedAndFast) {
    Theme t;
    double s = 0;
    ASSERT_TRUE(loadTheme(t, nanotest::fixture("esde/incbomb"), "default", 1.7778f, &s)) << t.error();
    EXPECT_LT(s, 1.0);
    EXPECT_EQ(t.stats().files, 3u);   // the theme, then each self-include read once and refused
    EXPECT_NE(t.element("system", "image", "bg"), nullptr);
}

TEST(EsdeTheme, IncludeFanOutStopsAtTheFileLimit) {
    // Each file includes the next twice: 2^20 loads without a cycle.
    const std::string dir = tempTheme("fanbomb");
    writeFile(dir + "/theme.xml", "<theme><include>./f1.xml</include><include>./f1.xml</include></theme>");
    for (int i = 1; i < 20; i++) {
        const std::string next = "./f" + std::to_string(i + 1) + ".xml";
        writeFile(dir + "/f" + std::to_string(i) + ".xml",
                  "<theme><include>" + next + "</include><include>" + next + "</include></theme>");
    }
    writeFile(dir + "/f20.xml", "<theme/>");
    Theme t;
    double s = 0;
    EXPECT_FALSE(loadTheme(t, dir, "default", 1.7778f, &s));
    EXPECT_LT(s, 1.0);
    EXPECT_NE(t.error().find("512"), std::string::npos) << t.error();
    EXPECT_LE(t.stats().files, nanoesde::kMaxThemeFiles);
    removeTree(dir);
}

TEST(EsdeTheme, IncludesStopAtTheByteLimit) {
    const std::string dir = tempTheme("bytebomb");
    std::string big = "<theme><!--" + std::string(1 << 20, 'x') + "--></theme>";
    writeFile(dir + "/big.xml", big);
    std::string theme = "<theme>";
    for (int i = 0; i < 20; i++) theme += "<include>./big.xml</include>";
    writeFile(dir + "/theme.xml", theme + "</theme>");
    Theme t;
    EXPECT_FALSE(loadTheme(t, dir));
    EXPECT_NE(t.error().find("16 MB"), std::string::npos) << t.error();
    EXPECT_LE(t.stats().bytes, nanoesde::kMaxThemeBytes);
    removeTree(dir);
}

TEST(EsdeTheme, DoublingVariablesAreRefused) {
    Theme t;
    double s = 0;
    EXPECT_FALSE(loadTheme(t, nanotest::fixture("esde/varbomb"), "default", 1.7778f, &s));
    EXPECT_LT(s, 1.0);
    EXPECT_NE(t.error().find("64 KB"), std::string::npos) << t.error();
}

TEST(EsdeTheme, TotalExpansionIsCapped) {
    // Each value stays under 64 KB, but 400 uses of a 60 KB variable is 24 MB.
    const std::string dir = tempTheme("expand");
    std::string theme = "<theme><variables><v>" + std::string(60 * 1024, 'A') + "</v></variables>"
                        "<view name=\"system\">";
    for (int i = 0; i < 400; i++) theme += "<text name=\"t" + std::to_string(i) + "\"><text>${v}</text></text>";
    writeFile(dir + "/theme.xml", theme + "</view></theme>");
    Theme t;
    double s = 0;
    EXPECT_FALSE(loadTheme(t, dir, "default", 1.7778f, &s));
    EXPECT_LT(s, 2.0);
    EXPECT_NE(t.error().find("substitution"), std::string::npos) << t.error();
    removeTree(dir);
}

TEST(EsdeTheme, PathsOutsideTheThemeFolderAreDropped) {
    const std::string dir = nanotest::fixture("esde/escape");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    EXPECT_EQ(t.stats().files, 1u);   // neither /etc include was read
    const Element* bg = t.element("system", "image", "bg");
    ASSERT_NE(bg, nullptr);
    EXPECT_FALSE(bg->has("path"));
    const Element* text = t.element("system", "text", "t");
    ASSERT_NE(text, nullptr);
    EXPECT_FALSE(text->has("fontPath"));
}

TEST(EsdeTheme, SymlinkedIncludeLeavingTheFolderIsIgnored) {
    const std::string outside = nanotest::makeTempDir("outside");
    writeFile(outside + "/evil.xml", "<theme><view name=\"system\"><text name=\"x\"><text>evil</text></text></view></theme>");
    const std::string dir = tempTheme("symlink");
    ASSERT_EQ(symlink((outside + "/evil.xml").c_str(), (dir + "/inc.xml").c_str()), 0);
    writeFile(dir + "/theme.xml", "<theme><include>./inc.xml</include></theme>");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    EXPECT_EQ(t.element("system", "text", "x"), nullptr);
    removeTree(dir);
    removeTree(outside);
}

TEST(EsdeTheme, CancelStopsTheLoad) {
    std::atomic<bool> cancel{true};
    Theme t;
    t.setCancel(&cancel);
    EXPECT_FALSE(loadTheme(t, nanotest::fixture("esde/basic")));
    EXPECT_EQ(t.error(), "cancelled");
}

// ---- real themes: the limits and confinement must not change how they parse --------------------

// Numbers are finite and within +-10000, whatever the file says.
TEST(EsdeThemeLimits, NumbersAreFiniteAndBounded) {
    const std::string dir = tempTheme("numbers");
    writeFile(dir + "/theme.xml",
              "<theme><view name=\"system\"><text name=\"t\"><pos>nan 1e30</pos><size>0.5 -inf</size>"
              "<fontSize>inf</fontSize><lineSpacing>1.5</lineSpacing></text></view></theme>");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    const Element* e = t.element("system", "text", "t");
    ASSERT_NE(e, nullptr);
    EXPECT_FLOAT_EQ(e->getPair("pos", 0, 7), 0.0f);
    EXPECT_FLOAT_EQ(e->getPair("pos", 1, 7), 10000.0f);
    EXPECT_FLOAT_EQ(e->getPair("size", 0, 7), 0.5f);
    EXPECT_FLOAT_EQ(e->getPair("size", 1, 7), 0.0f);
    ASSERT_NE(e->get("fontSize"), nullptr);
    EXPECT_FLOAT_EQ(e->get("fontSize")->f, 0.0f);
    EXPECT_FLOAT_EQ(e->get("lineSpacing")->f, 1.5f);
    removeTree(dir);
}

// One view keeps its first 2000 elements; a later rule for one of those still applies.
TEST(EsdeThemeLimits, AViewKeepsTwoThousandElements) {
    const std::string dir = tempTheme("elements");
    std::string xml = "<theme><view name=\"system\">";
    for (int i = 0; i < 2100; i++) xml += "<text name=\"t" + std::to_string(i) + "\"><text>a</text></text>";
    xml += "<text name=\"t0\"><text>b</text></text></view></theme>";
    writeFile(dir + "/theme.xml", xml);
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    EXPECT_NE(t.element("system", "text", "t1999"), nullptr);
    EXPECT_EQ(t.element("system", "text", "t2000"), nullptr);
    ASSERT_NE(t.element("system", "text", "t0"), nullptr);
    EXPECT_EQ(t.element("system", "text", "t0")->getS("text", ""), "b");
    removeTree(dir);
}

namespace {

struct ParseHash {
    size_t loads = 0, fails = 0, elements = 0;
    uint64_t hash = 1469598103934665603ull;
    void mix(const void* p, size_t n) {
        for (size_t i = 0; i < n; i++) { hash ^= static_cast<const unsigned char*>(p)[i]; hash *= 1099511628211ull; }
    }
    // Paths are hashed relative to the theme folder, so the hash does not depend on where it is.
    void mixs(std::string s, const std::string& root) {
        if (s.compare(0, root.size(), root) == 0) s = "<root>" + s.substr(root.size());
        mix(s.data(), s.size() + 1);
    }
};

// Which variant a system without pictures gets (variantForMedia).
std::vector<nanoesde::Capability> coverVariants() {
    nanoesde::Capability cover, list, video;
    cover.name = "cover";
    cover.triggerNoMedia = "list";
    cover.triggerNoMediaTypes = {"cover", "screenshot"};
    list.name = "list";
    video.name = "video";
    video.triggerNoVideos = "cover";
    return {cover, list, video};
}

TEST(EsdeVariantForMedia, WithNoneChosenASystemWithoutPicturesGetsTheFirstVariantsLayoutForIt) {
    std::vector<std::string> asked;
    const auto none = [&](const std::vector<std::string>& types) { asked = types; return false; };
    EXPECT_EQ("list", nanoesde::variantForMedia("", coverVariants(), none));
    EXPECT_EQ((std::vector<std::string>{"cover", "screenshot"}), asked);
    EXPECT_EQ("list", nanoesde::variantForMedia("of another theme", coverVariants(), none));
    EXPECT_EQ("list", nanoesde::variantForMedia("cover", coverVariants(), none));
}

TEST(EsdeVariantForMedia, WithPicturesTheChoiceStaysAsItIs) {
    const auto all = [](const std::vector<std::string>&) { return true; };
    EXPECT_EQ("", nanoesde::variantForMedia("", coverVariants(), all));   // the key of the load before it
    EXPECT_EQ("cover", nanoesde::variantForMedia("cover", coverVariants(), all));
    EXPECT_EQ("video", nanoesde::variantForMedia("video", coverVariants(), all));
}

TEST(EsdeVariantForMedia, AVariantWithoutTriggersIsNotAskedAbout) {
    int asked = 0;
    const auto none = [&](const std::vector<std::string>&) { asked++; return false; };
    EXPECT_EQ("list", nanoesde::variantForMedia("list", coverVariants(), none));
    EXPECT_EQ("", nanoesde::variantForMedia("", {}, none));
    EXPECT_EQ(0, asked);
}

TEST(EsdeVariantForMedia, NoVideosCountsOnlyWithoutANoMediaThatFires) {
    const auto onlyCovers = [](const std::vector<std::string>& types) { return types.front() != "video"; };
    EXPECT_EQ("cover", nanoesde::variantForMedia("video", coverVariants(), onlyCovers));
    std::vector<nanoesde::Capability> both = coverVariants();
    both[0].triggerNoVideos = "video";
    EXPECT_EQ("video", nanoesde::variantForMedia("", both, onlyCovers));
    EXPECT_EQ("list", nanoesde::variantForMedia("", both, [](const std::vector<std::string>&) { return false; }));
}

// Every variant x colour scheme x aspect x system, as test/README.md describes; the expected
// values were recorded with the parser before the H6 limits were added. Slate's hash is newer: its
// game video's <delay> (1.7 s) is kept since the parser's table has it, and nothing else changed.
ParseHash hashThemeSet(const std::string& dir) {
    ParseHash h;
    const nanoesde::Capabilities caps = Theme::parseCapabilities(dir);
    std::vector<std::string> vars, schemes;
    for (const auto& v : caps.variants) vars.push_back(v.name);
    for (const auto& c : caps.colorSchemes) schemes.push_back(c.name);
    if (vars.empty()) vars.push_back("");
    if (schemes.empty()) schemes.push_back("");
    for (const auto& v : vars)
        for (const auto& c : schemes)
            for (float a : {1.7778f, 1.3333f})
                for (const char* sys : {"snes", "n64", "psx", "nds", "gba", "default"}) {
                    Theme t;
                    const std::map<std::string, std::string> sv{
                        {"system.theme", sys}, {"system.name", sys}, {"system.fullName", sys}};
                    const bool ok = t.load(dir, "", v, c, "automatic", "", a, sv);
                    h.loads++;
                    h.mix(&ok, 1);
                    if (!ok) { h.fails++; h.mixs(t.error(), dir); continue; }
                    for (const char* vn : {"system", "gamelist"}) {
                        const nanoesde::View* w = t.view(vn);
                        if (!w) continue;
                        for (const Element* e : w->drawOrder) {
                            h.elements++;
                            h.mixs(e->type, dir);
                            h.mixs(e->name, dir);
                            for (const auto& p : e->props) {
                                h.mixs(p.first, dir);
                                const int type = p.second.type;
                                h.mix(&type, sizeof(type));
                                h.mix(p.second.v, sizeof(p.second.v));
                                h.mixs(p.second.s, dir);
                                h.mix(&p.second.u, sizeof(p.second.u));
                                h.mix(&p.second.f, sizeof(p.second.f));
                                h.mix(&p.second.b, sizeof(p.second.b));
                                h.mix(&p.second.rgba, sizeof(p.second.rgba));
                            }
                        }
                    }
                }
    return h;
}

// Unzip into dest; returns the folder holding capabilities.xml ("" on failure).
std::string unzipTheme(const std::string& zip, const std::string& dest) {
    const std::vector<uint8_t> bytes = nanotest::readZipFile(zip);
    std::string root;
    std::vector<uint8_t> data;
    for (const nanotest::ZipEntry& e : nanotest::zipEntries(bytes)) {
        if (e.name.empty() || e.name.find("..") != std::string::npos) continue;
        const std::string out = dest + "/" + e.name;
        for (size_t sl = out.find('/', dest.size() + 1); sl != std::string::npos; sl = out.find('/', sl + 1))
            mkdir(out.substr(0, sl).c_str(), 0755);
        if (e.name.back() == '/') continue;
        if (!nanotest::zipMember(bytes, e, &data)) return "";
        std::ofstream f(out, std::ios::binary);
        f.write(reinterpret_cast<const char*>(data.data()), (std::streamsize)data.size());
        if (!f.flush()) return "";
        const size_t cap = e.name.rfind("capabilities.xml");
        if (cap != std::string::npos && cap + 16 == e.name.size() &&
            (root.empty() || out.size() < root.size() + 17))
            root = out.substr(0, out.size() - 17);
    }
    return root;
}

struct RealTheme {
    const char* label;
    std::string zip;
    size_t loads, elements;
    uint64_t hash;
};

void checkRealTheme(const RealTheme& rt) {
    const std::string tmp = nanotest::makeTempDir("realtheme");
    const std::string dir = unzipTheme(rt.zip, tmp);
    ASSERT_FALSE(dir.empty()) << rt.zip;
    const ParseHash h = hashThemeSet(dir);
    EXPECT_EQ(h.fails, 0u);
    EXPECT_EQ(h.loads, rt.loads);
    EXPECT_EQ(h.elements, rt.elements);
    EXPECT_EQ(h.hash, rt.hash) << rt.label << ": the parse result changed";
    removeTree(tmp);
}

}  // namespace

TEST(EsdeRealThemes, BundledSlateParsesUnchanged) {
    checkRealTheme({"slate", nanotest::fixtureDir() + "/../../nano_esde_themes/slate-es-de.zip", 72, 5184,
                    0xde7094b348eeade7ull});
}

// Colorful ships in the thimsy build repo, not this tree: checked when the build cache is present
// (or NANO_TEST_COLORFUL_ZIP names the zip).
TEST(EsdeRealThemes, ColorfulParsesUnchanged) {
    std::string zip;
    if (const char* env = getenv("NANO_TEST_COLORFUL_ZIP")) zip = env;
    else if (const char* home = getenv("HOME"))
        zip = std::string(home) +
              "/thimsy/work/cache/nano/colorful-simplified-es-de-669e7f6a2de57c5ab69fd865e70d1cd357dbabbb.zip";
    if (access(zip.c_str(), R_OK) != 0) GTEST_SKIP() << zip << " is not on this host";
    checkRealTheme({"colorful", zip, 864, 43968, 0x7dc094d5f6c78b3full});
}

// ---- ES-DE's own rules --------------------------------------------------------------------------

// Properties NanoThemeEngine.cpp draws by, once missing from the parser's table and so ignored.
TEST(EsdeThemeRules, EveryPropertyTheRendererReadsIsKept) {
    const std::string dir = tempTheme("properties");
    writeFile(dir + "/theme.xml",
              "<theme><view name=\"gamelist\">"
              "<textlist name=\"l\"><textHorizontalScrolling>false</textHorizontalScrolling>"
              "<textHorizontalScrollSpeed>2</textHorizontalScrollSpeed>"
              "<textHorizontalScrollDelay>1</textHorizontalScrollDelay>"
              "<textHorizontalScrollGap>3</textHorizontalScrollGap></textlist>"
              "<text name=\"t\"><rotationOrigin>0.5 1</rotationOrigin></text>"
              "<datetime name=\"d\"><lineSpacing>1.1</lineSpacing></datetime>"
              "<video name=\"v\"><delay>4</delay></video></view>"
              "<view name=\"system\"><carousel name=\"c\"><gradientType>vertical</gradientType></carousel></view>"
              "</theme>");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    const Element* list = t.element("gamelist", "textlist", "l");
    ASSERT_NE(list, nullptr);
    EXPECT_FALSE(list->getB("textHorizontalScrolling", true));
    EXPECT_FLOAT_EQ(list->getF("textHorizontalScrollSpeed", 0), 2.0f);
    EXPECT_FLOAT_EQ(list->getF("textHorizontalScrollDelay", 0), 1.0f);
    EXPECT_FLOAT_EQ(list->getF("textHorizontalScrollGap", 0), 3.0f);
    const Element* text = t.element("gamelist", "text", "t");
    ASSERT_NE(text, nullptr);
    EXPECT_FLOAT_EQ(text->getPair("rotationOrigin", 0, 0), 0.5f);
    EXPECT_FLOAT_EQ(text->getPair("rotationOrigin", 1, 0), 1.0f);
    const Element* date = t.element("gamelist", "datetime", "d");
    ASSERT_NE(date, nullptr);
    EXPECT_FLOAT_EQ(date->getF("lineSpacing", 0), 1.1f);
    const Element* video = t.element("gamelist", "video", "v");
    ASSERT_NE(video, nullptr);
    EXPECT_FLOAT_EQ(video->getF("delay", 0), 4.0f);
    const Element* carousel = t.element("system", "carousel", "c");
    ASSERT_NE(carousel, nullptr);
    EXPECT_EQ(carousel->getS("gradientType", ""), "vertical");
    removeTree(dir);
}

// A system is never an ES-DE collection here: the .noCollections form is the plain variable, and a
// property (or a variable) made for collections is left out instead of drawn over the system's own.
TEST(EsdeThemeRules, CollectionVariablesDoNotApply) {
    const std::string dir = tempTheme("collections");
    writeFile(dir + "/theme.xml",
              "<theme><variables><label>${system.fullName.autoCollections}</label></variables>"
              "<view name=\"system\"><image name=\"logo\">"
              "<path>./logos/${system.theme.noCollections}.svg</path>"
              "<path>./logos/auto-${system.theme.autoCollections}.svg</path></image>"
              "<text name=\"plain\"><text>${system.fullName.noCollections}</text></text>"
              "<text name=\"auto\"><text>${system.fullName.autoCollections}</text></text>"
              "<text name=\"custom\"><text>${system.name.customCollections}</text></text>"
              "<text name=\"label\"><text>${label}</text></text></view></theme>");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    ASSERT_NE(t.element("system", "image", "logo"), nullptr);
    EXPECT_EQ(t.element("system", "image", "logo")->getPath("path"), dir + "/logos/${system.theme}.svg");
    ASSERT_NE(t.element("system", "text", "plain"), nullptr);
    EXPECT_EQ(t.element("system", "text", "plain")->getS("text", ""), "Super Nintendo");
    for (const char* name : {"auto", "custom", "label"}) {
        const Element* e = t.element("system", "text", name);
        ASSERT_NE(e, nullptr) << name;
        EXPECT_FALSE(e->has("text")) << name;
    }
    removeTree(dir);
}

TEST(EsdeThemeRules, YesAndNoGoByTheFirstLetter) {
    const std::string dir = tempTheme("bools");
    writeFile(dir + "/capabilities.xml",
              "<themeCapabilities><variant name=\"default\"><selectable>True</selectable></variant>"
              "<variant name=\"one\"><selectable>1</selectable></variant>"
              "<variant name=\"hidden\"><selectable>False</selectable></variant></themeCapabilities>");
    writeFile(dir + "/theme.xml",
              "<theme><view name=\"gamelist\"><rating name=\"r\"><hideIfZero>Yes</hideIfZero>"
              "<overlay>False</overlay></rating></view></theme>");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    ASSERT_EQ(t.capabilities().variants.size(), 3u);
    EXPECT_TRUE(t.capabilities().variants[0].selectable);
    EXPECT_TRUE(t.capabilities().variants[1].selectable);
    EXPECT_FALSE(t.capabilities().variants[2].selectable);
    const Element* r = t.element("gamelist", "rating", "r");
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(r->getB("hideIfZero", false));
    EXPECT_FALSE(r->getB("overlay", true));
    removeTree(dir);
}

TEST(EsdeThemeRules, NamesAreSplitAtLineBreaksToo) {
    const std::string dir = tempTheme("names");
    writeFile(dir + "/theme.xml",
              "<theme><view name=\"system\n\tgamelist\"><text name=\"a\nb,,c\"><text>x</text></text>"
              "</view></theme>");
    Theme t;
    ASSERT_TRUE(loadTheme(t, dir)) << t.error();
    for (const char* view : {"system", "gamelist"})
        for (const char* name : {"a", "b", "c"}) EXPECT_NE(t.element(view, "text", name), nullptr) << view << name;
    removeTree(dir);
}

TEST(EsdeThemeRules, AVariantPicksItsTransitions) {
    const std::string dir = tempTheme("transitions");
    writeFile(dir + "/capabilities.xml",
              "<themeCapabilities><variant name=\"default\"/><variant name=\"calm\"/><variant name=\"odd\"/>"
              "<transitions name=\"moving\"><systemToGamelist>slide</systemToGamelist>"
              "<gamelistToSystem>slide</gamelistToSystem></transitions>"
              "<transitions name=\"soft\"><systemToGamelist>fade</systemToGamelist></transitions>"
              "</themeCapabilities>");
    writeFile(dir + "/theme.xml",
              "<theme><variant name=\"calm\"><transitions>soft</transitions></variant>"
              "<variant name=\"odd\"><transitions>unknown</transitions></variant></theme>");
    Theme first, calm, odd;
    ASSERT_TRUE(loadTheme(first, dir)) << first.error();
    EXPECT_EQ(first.xsSystemToGamelist(), nanoesde::XsAnim::SLIDE);
    ASSERT_TRUE(loadTheme(calm, dir, "calm")) << calm.error();
    EXPECT_EQ(calm.xsSystemToGamelist(), nanoesde::XsAnim::FADE);
    EXPECT_EQ(calm.xsGamelistToSystem(), nanoesde::XsAnim::INSTANT);
    ASSERT_TRUE(loadTheme(odd, dir, "odd")) << odd.error();
    EXPECT_EQ(odd.xsGamelistToSystem(), nanoesde::XsAnim::SLIDE);
    removeTree(dir);
}

// A theme that names Simplified Chinese first (Slate does) is still in Traditional for every tag that
// means it, as Nano's own texts are.
TEST(EsdeThemeRules, ChineseIsInTheScriptOfTheSystemLanguage) {
    const std::string dir = tempTheme("chinese");
    writeFile(dir + "/capabilities.xml",
              "<themeCapabilities><language>en_US</language><language>zh_CN</language>"
              "<language>zh_TW</language></themeCapabilities>");
    std::string theme = "<theme>";
    for (const char* l : {"en_US", "zh_CN", "zh_TW"})
        theme += std::string("<language name=\"") + l + "\"><variables><word>" + l + "</word></variables></language>";
    writeFile(dir + "/theme.xml",
              theme + "<view name=\"system\"><text name=\"t\"><text>${word}</text></text></view></theme>");
    auto shown = [&dir](const char* systemLocale) {
        Theme t;
        t.setLocale(android::nanolocale::themeLocale(systemLocale));
        EXPECT_TRUE(loadTheme(t, dir)) << t.error();
        const Element* e = t.element("system", "text", "t");
        return e ? e->getS("text", "") : std::string();
    };
    for (const char* l : {"zh-TW", "zh-Hant-TW", "zh-Hant-HK", "zh-HK"}) EXPECT_EQ(shown(l), "zh_TW") << l;
    for (const char* l : {"zh-CN", "zh-Hans-CN", "zh-SG"}) EXPECT_EQ(shown(l), "zh_CN") << l;
    EXPECT_EQ(shown("en-GB"), "en_US");
    removeTree(dir);
}

TEST(EsdeThemeLimits, AValueOver64KBIsRefused) {
    const std::string dir = tempTheme("bigvalue");
    writeFile(dir + "/theme.xml", "<theme><view name=\"system\"><text name=\"t\"><text>" +
                                      std::string(nanoesde::kMaxThemeValue + 1, 'a') + "</text></text></view></theme>");
    Theme t;
    EXPECT_FALSE(loadTheme(t, dir));
    EXPECT_NE(t.error().find("64 KB"), std::string::npos) << t.error();
    removeTree(dir);
}

// 600 elements in one name list, with 900 properties to read for each: 540,000 from a 20 KB file.
TEST(EsdeThemeLimits, NameListsCannotRepeatAFileForever) {
    const std::string dir = tempTheme("namebomb");
    std::string names, props;
    for (int i = 0; i < 600; i++) names += "t" + std::to_string(i) + ",";
    for (int i = 0; i < 900; i++) props += "<text>a</text>";
    writeFile(dir + "/theme.xml",
              "<theme><view name=\"system\"><text name=\"" + names + "\">" + props + "</text></view></theme>");
    Theme t;
    EXPECT_FALSE(loadTheme(t, dir));
    EXPECT_NE(t.error().find("200000"), std::string::npos) << t.error();
    removeTree(dir);

    // The same name again and again is that name once.
    const std::string same = tempTheme("samename");
    names.clear();
    for (int i = 0; i < 100000; i++) names += "all,";
    writeFile(same + "/theme.xml", "<theme><variant name=\"" + names + "\"><view name=\"system\">"
                                   "<text name=\"t\"><text>a</text></text></view></variant></theme>");
    Theme once;
    ASSERT_TRUE(loadTheme(once, same)) << once.error();
    EXPECT_EQ(once.stats().values, 2u);   // the element and its one property
    removeTree(same);
}

// tinyxml2 refuses tags nested hundreds deep; without that the parse would run out of stack.
TEST(EsdeThemeLimits, DeeplyNestedTagsAreRefused) {
    const std::string dir = tempTheme("nested");
    std::string xml = "<theme>";
    for (int i = 0; i < 50000; i++) xml += "<a>";
    for (int i = 0; i < 50000; i++) xml += "</a>";
    writeFile(dir + "/theme.xml", xml + "</theme>");
    Theme t;
    EXPECT_FALSE(loadTheme(t, dir));
    writeFile(dir + "/theme.xml", "<theme/>");
    writeFile(dir + "/capabilities.xml", "<themeCapabilities>" + xml.substr(7) + "</themeCapabilities>");
    EXPECT_FALSE(loadTheme(t, dir));
    removeTree(dir);
}
