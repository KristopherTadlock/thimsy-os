// The shared launch policy of thimsy-shaderc (nano/shade/ShadeCompile.h; slang-global-shaders.md
// 4.9 to 4.11): the lookup that reuses a bundle without hashing, the mapping from how shaderc ended
// to what Nano and the runners are told, and the moments, one compile at a time. A fake ShadeIo
// stands for the files, the properties and the spawner.
#include <gtest/gtest.h>

#include "shade/ShadeCompile.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

using namespace thimsy::shade;

namespace {

const char kCache[] = "/cache";
const char kUser[] = "/user/GammaShader";
const char kStatus[] = "/run/shaderc.status";
const char kPreset[] = "/user/GammaShader/crt/crt.slangp";
const char kKeyA[] = "0123456789abcdef0123456789abcdef";
const char kKeyB[] = "fedcba9876543210fedcba9876543210";
const long long kSec = 1000000000LL;

class FakeIo : public ShadeIo {
 public:
    struct File {
        std::string data;
        FileStat st;
    };
    std::map<std::string, File> files;
    std::map<std::string, std::string> props;
    std::map<std::string, std::string> links;  // canonical() of a path that is not itself canonical
    std::vector<CompileJob> spawned;
    std::vector<std::string> written;  // writeFile's paths, in order
    std::vector<std::string> dirs;  // makeDir's folders; a write into .params needs its folder made
    std::vector<std::string> nonRegular;  // exists(), but readFile/statFile say no (a folder)
    bool spawnWorks = true;
    std::vector<std::string> full;  // paths writeFile fails for (a full card)
    std::vector<std::string> log;   // what was done, in order: "write <path>", "remove <path>", "set <key>", "spawn"

    // Both were done, and every a came before every b.
    bool before(const std::string& a, const std::string& b) const {
        const auto firstB = std::find(log.begin(), log.end(), b);
        return firstB != log.end() && std::find(log.begin(), firstB, a) != firstB &&
               std::find(firstB, log.end(), a) == log.end();
    }

    void put(const std::string& path, const std::string& data, long long mtimeNs = 100 * kSec) {
        File f;
        f.data = data;
        f.st.size = (long long)data.size();
        f.st.mtimeNs = mtimeNs;
        f.st.ctimeNs = mtimeNs;
        files[path] = f;
    }
    bool has(const std::string& path) const { return files.count(path) != 0; }
    std::string text(const std::string& path) const {
        auto it = files.find(path);
        return it == files.end() ? std::string() : it->second.data;
    }

    bool readFile(const std::string& path, std::string* out) override {
        auto it = files.find(path);
        if (it == files.end()) return false;
        *out = it->second.data;
        return true;
    }
    bool statFile(const std::string& path, FileStat* out) override {
        auto it = files.find(path);
        if (it == files.end()) return false;
        *out = it->second.st;
        return true;
    }
    bool writeFile(const std::string& path, const std::string& data) override {
        if (std::find(full.begin(), full.end(), path) != full.end()) return false;
        const size_t slash = path.rfind('/');
        if (slash != std::string::npos && path.compare(0, slash, std::string(kUser) + "/" + GS_OVERRIDE_DIR) == 0 &&
            std::find(dirs.begin(), dirs.end(), path.substr(0, slash)) == dirs.end())
            return false;  // the folder was never made, as on a real file system
        put(path, data, 200 * kSec);
        written.push_back(path);
        log.push_back("write " + path);
        return true;
    }
    bool exists(const std::string& path) override {
        return has(path) || std::find(nonRegular.begin(), nonRegular.end(), path) != nonRegular.end();
    }
    void removeFile(const std::string& path) override {
        files.erase(path);
        log.push_back("remove " + path);
    }
    void makeDir(const std::string& path) override { dirs.push_back(path); }
    std::string canonical(const std::string& path) override {
        auto l = links.find(path);
        if (l != links.end()) return l->second;
        return has(path) ? path : std::string();
    }
    std::string getProperty(const char* key) override {
        auto it = props.find(key);
        return it == props.end() ? std::string() : it->second;
    }
    void setProperty(const char* key, const std::string& value) override {
        props[key] = value;
        log.push_back(std::string("set ") + key);
    }
    bool spawn(const CompileJob& job) override {
        if (!spawnWorks) return false;
        spawned.push_back(job);
        log.push_back("spawn");
        return true;
    }
    std::vector<CompileEnd> ends;  // what pollEnd reports, one a call
    int polls = 0;
    bool pollEnd(CompileEnd* out) override {
        polls++;
        if (ends.empty()) return false;
        *out = ends.front();
        ends.erase(ends.begin());
        return true;
    }
};

std::string indexPath(const std::string& preset) {
    char name[SB_KEY_HEX + 1];
    sb_path_name(preset.c_str(), name);
    return std::string(kCache) + "/index/" + name;
}

// The preset's override file (9.6): GammaShader/.params/<the index's name>.ovr.
std::string overridePath(const std::string& preset) {
    char name[SB_KEY_HEX + 1];
    sb_path_name(preset.c_str(), name);
    return std::string(kUser) + "/" + GS_OVERRIDE_DIR + "/" + name + GS_OVERRIDE_EXT;
}

std::string overrideText(const std::string& preset, const std::string& params) {
    return "thimsy-overrides 1\npreset " + preset + "\n" + params;
}

std::string manifest(const char* target = "surface", const char* from = "default") {
    return std::string("thimsy-bundle 2\ntarget ") + target + "\ntarget-from " + from +
           "\nneeds es300\ngeometry quad01\npreamble bare\n";
}

// The bundle's file list (ShadeBundle.h) for the files it holds now, as a compile leaves it.
void listFiles(FakeIo& io, const std::string& key) {
    const std::string dir = std::string(kCache) + "/" + key;
    std::string list;
    for (const char* n : {"param_meta", "pass0.es300.glsl", "manifest"})
        if (io.has(dir + "/" + n)) list += std::to_string(io.text(dir + "/" + n).size()) + " " + n + "\n";
    io.put(dir + "/files", list, 110 * kSec);
}

// A preset and its include, compiled into key at 100 s, the deps proven at 110 s.
void cached(FakeIo& io, const std::string& key, const std::string& man = manifest()) {
    io.put(kPreset, "shaders = 1\n", 100 * kSec);
    io.put("/user/GammaShader/crt/crt.inc", "x\n", 90 * kSec);
    const std::string dir = std::string(kCache) + "/" + key;
    io.put(dir + "/manifest", man, 110 * kSec);
    std::string deps;
    for (const char* p : {kPreset, "/user/GammaShader/crt/crt.inc"}) {
        const FakeIo::File& f = io.files[p];
        deps += std::to_string(f.st.size) + " " + std::to_string(f.st.mtimeNs) + " " + std::to_string(f.st.ctimeNs) +
                " " + p + "\n";
    }
    io.put(dir + "/deps", deps, 110 * kSec);
    io.put(dir + "/param_meta", "CURV|Curvature|0.5|0|1|0.05\n", 110 * kSec);
    io.put(dir + "/pass0.es300.glsl", "void main() {}\n", 110 * kSec);
    listFiles(io, key);
    io.put(indexPath(kPreset), key + std::string("\n"), 110 * kSec);
}

ShadeConfig config() {
    ShadeConfig c;
    c.binary = "/usr/bin/thimsy-shaderc";
    c.cacheDir = kCache;
    c.userDir = kUser;
    c.statusPath = kStatus;
    c.roots = {"/user/GammaShader", "/usr/share/retroarch/shaders"};
    c.ramBytes = 2048ULL << 20;
    return c;
}

void customOn(FakeIo& io, const std::string& preset = kPreset) {
    io.props["persist.gammaos.shader.enable"] = "1";
    io.props["persist.gammaos.shader.type"] = "custom-vk";
    io.props[kPresetKey] = preset;
}

CompileEnd exited(int code) {
    CompileEnd e;
    e.how = Ended::Exited;
    e.code = code;
    return e;
}

}  // namespace

// ---- The limits and the arguments --------------------------------------------------------------

TEST(ShadeCompile, MemoryLimitFollowsTheRam) {
    EXPECT_EQ(memoryLimitMb(0), 128);
    EXPECT_EQ(memoryLimitMb(1024ULL << 20), 128);
    EXPECT_EQ(memoryLimitMb(1536ULL << 20), 128);  // at 1.5 GiB: the smaller one
    EXPECT_EQ(memoryLimitMb((1536ULL << 20) + 1), 256);
    EXPECT_EQ(memoryLimitMb(4096ULL << 20), 256);
}

TEST(ShadeCompile, ArgumentsNameTheWorkInShadercsOrder) {
    CompileJob j;
    j.preset = "/p.slangp";
    j.cacheDir = "/c";
    j.metaPath = "/g/.shader_param_meta";
    j.statusPath = "/s";
    j.roots = {"/r1", "/r2"};
    j.memoryMb = 256;
    EXPECT_EQ(shadercArgs(j), (std::vector<std::string>{"--preset", "/p.slangp", "--cache", "/c", "--meta",
                                                        "/g/.shader_param_meta", "--status", "/s", "--root", "/r1",
                                                        "--root", "/r2", "--max-mem", "256"}));
    j.builtinDir = "/b";
    j.panelW = 1280;
    j.panelH = 720;
    j.statusPath.clear();
    const std::vector<std::string> a = shadercArgs(j);
    EXPECT_EQ(std::vector<std::string>(a.begin() + 6, a.end()),
              (std::vector<std::string>{"--root", "/r1", "--root", "/r2", "--builtin-dir", "/b", "--panel", "1280x720",
                                        "--max-mem", "256"}));
}

// ---- The lookup (4.9) --------------------------------------------------------------------------

TEST(ShadeCompile, ReusesABundleWhoseDepsAllMatch) {
    FakeIo io;
    cached(io, kKeyA);
    const Lookup l = lookup(io, kCache, kPreset);
    EXPECT_EQ(l.need, Need::Reuse);
    EXPECT_EQ(l.key, kKeyA);
}

TEST(ShadeCompile, CompilesWhenAnythingCannotBeProven) {
    {
        FakeIo io;
        EXPECT_EQ(lookup(io, kCache, "").need, Need::NoPreset);
        io.put(kPreset, "x");
        const Lookup l = lookup(io, kCache, kPreset);
        EXPECT_EQ(l.need, Need::Compile);
        EXPECT_EQ(l.why, "no index");
    }
    {   // the index names something that is not a key
        FakeIo io;
        cached(io, kKeyA);
        io.put(indexPath(kPreset), "../etc\n");
        EXPECT_EQ(lookup(io, kCache, kPreset).why, "no index");
    }
    {   // the bundle was evicted
        FakeIo io;
        cached(io, kKeyA);
        io.removeFile(std::string(kCache) + "/" + kKeyA + "/manifest");
        EXPECT_EQ(lookup(io, kCache, kPreset).need, Need::Compile);
    }
    {   // an include was edited: its size changed
        FakeIo io;
        cached(io, kKeyA);
        io.files["/user/GammaShader/crt/crt.inc"].st.size = 9;
        EXPECT_EQ(lookup(io, kCache, kPreset).why, "changed: /user/GammaShader/crt/crt.inc");
    }
    {   // same size, new ctime (a file replaced in place)
        FakeIo io;
        cached(io, kKeyA);
        io.files[kPreset].st.ctimeNs += 1;
        EXPECT_EQ(lookup(io, kCache, kPreset).need, Need::Compile);
    }
    {   // same size, new mtime alone (a card's file system may keep no ctime of its own)
        FakeIo io;
        cached(io, kKeyA);
        io.files[kPreset].st.mtimeNs += 1;
        EXPECT_EQ(lookup(io, kCache, kPreset).why, std::string("changed: ") + kPreset);
    }
    {   // a file is gone
        FakeIo io;
        cached(io, kKeyA);
        io.removeFile("/user/GammaShader/crt/crt.inc");
        EXPECT_EQ(lookup(io, kCache, kPreset).why, "gone: /user/GammaShader/crt/crt.inc");
    }
    {   // a damaged deps file, and an empty one
        FakeIo io;
        cached(io, kKeyA);
        io.put(std::string(kCache) + "/" + kKeyA + "/deps", "12 x 3 /p\n", 110 * kSec);
        EXPECT_EQ(lookup(io, kCache, kPreset).why, "bad deps");
        io.put(std::string(kCache) + "/" + kKeyA + "/deps", "", 110 * kSec);
        EXPECT_EQ(lookup(io, kCache, kPreset).why, "bad deps");
    }
    {   // a deps file cut short inside its last line: the files it no longer names are not proven
        FakeIo io;
        cached(io, kKeyA);
        const std::string deps = std::string(kCache) + "/" + kKeyA + "/deps";
        io.put(deps, io.text(deps) + "12 3", 110 * kSec);
        EXPECT_EQ(lookup(io, kCache, kPreset).why, "bad deps");
    }
}

TEST(ShadeCompile, AFileTheCompileMissedIsCompiledInOnceItIsThere) {
    // The player copied a preset and forgot the file of values it names (shaderc's deps line for it
    // is three zeros). While it is missing nothing is compiled, at no start either.
    FakeIo io;
    cached(io, kKeyA);
    const std::string deps = std::string(kCache) + "/" + kKeyA + "/deps";
    io.put(deps, io.text(deps) + "0 0 0 /user/GammaShader/crt/my.params\n", 110 * kSec);
    EXPECT_EQ(lookup(io, kCache, kPreset).need, Need::Reuse);
    // Copied over with the date it had on the PC, older than the bundle.
    io.put("/user/GammaShader/crt/my.params", "CURV = 0.2\n", 50 * kSec);
    const Lookup l = lookup(io, kCache, kPreset);
    EXPECT_EQ(l.need, Need::Compile);
    EXPECT_EQ(l.why, "appeared: /user/GammaShader/crt/my.params");
}

TEST(ShadeCompile, ABundleTheCardDamagedIsCompiledAgain) {
    const std::string dir = std::string(kCache) + "/" + kKeyA;
    const auto why = [&](void (*damage)(FakeIo&, const std::string&)) {
        FakeIo io;
        cached(io, kKeyA);
        damage(io, dir);
        const Lookup l = lookup(io, kCache, kPreset);
        EXPECT_EQ(l.need, Need::Compile);
        return l.why;
    };
    // A shader cut short, and one that is gone.
    EXPECT_EQ(why([](FakeIo& io, const std::string& d) { io.put(d + "/pass0.es300.glsl", "void", 110 * kSec); }),
              "damaged: pass0.es300.glsl");
    EXPECT_EQ(why([](FakeIo& io, const std::string& d) { io.removeFile(d + "/pass0.es300.glsl"); }),
              "damaged: pass0.es300.glsl");
    // A manifest cut at a line's end reads well, but not to its size.
    EXPECT_EQ(why([](FakeIo& io, const std::string& d) { io.put(d + "/manifest", "thimsy-bundle 2\n", 110 * kSec); }),
              "damaged: manifest");
    // The list itself: none (a bundle from before it was written), empty, and cut short.
    EXPECT_EQ(why([](FakeIo& io, const std::string& d) { io.removeFile(d + "/files"); }), "damaged: files");
    EXPECT_EQ(why([](FakeIo& io, const std::string& d) { io.put(d + "/files", "", 110 * kSec); }), "damaged: files");
    EXPECT_EQ(why([](FakeIo& io, const std::string& d) { io.put(d + "/files", "28 param_meta\n", 110 * kSec); }),
              "damaged: files");
}

TEST(ShadeCompile, ADamagedBundleThatIsOnIsTakenOffUntilItIsWholeAgain) {
    // The compile publishes the same key; a runner that gave up on the bundle looks again only
    // when the published value changes.
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    ASSERT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    io.removeFile(std::string(kCache) + "/" + kKeyA + "/pass0.es300.glsl");
    l.moment(Moment::PresetPicked, true);  // the user picks it again
    ASSERT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(l.lastWhy(), "damaged: pass0.es300.glsl");
    EXPECT_EQ(io.props[kBundleKey], "");
    cached(io, kKeyA);
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
}

// The bundle and its index are gone, as after an eviction.
void evict(FakeIo& io, const std::string& key) {
    const std::string dir = std::string(kCache) + "/" + key;
    for (const char* n : {"manifest", "files", "deps", "param_meta", "pass0.es300.glsl"}) io.removeFile(dir + "/" + n);
    io.removeFile(indexPath(kPreset));
}

TEST(ShadeCompile, AnEvictedBundleThatIsOnIsTakenOffUntilItIsBack) {
    // A game launched while the home's compile of another preset ran: the overlay's Nano reused this
    // one, then that compile ended and evicted it. The runner gave up on it, and the same value
    // published again would not make it look again.
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    ASSERT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    evict(io, kKeyA);
    l.moment(Moment::PresetPicked, true);  // the user picks it again
    ASSERT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(l.lastWhy(), "no index");
    EXPECT_EQ(io.props[kBundleKey], "");
    cached(io, kKeyA);
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
}

TEST(ShadeCompile, ApplyToCompilesABundleThatIsGone) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    evict(io, kKeyA);
    io.props[kMenuTargetKey] = "composition";
    l.moment(Moment::TargetChanged, true);
    ASSERT_EQ(io.spawned.size(), 1u);  // not left at the old target under "ok"
    EXPECT_EQ(io.props[kCompileKey], "compiling");
    l.moment(Moment::TargetChanged, true);  // while it runs: its end publishes the choice
    EXPECT_EQ(io.spawned.size(), 1u);
    cached(io, kKeyA);
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_EQ(io.props[kBundleKey], std::string("composition:") + kKeyA);
    EXPECT_EQ(io.props[kCompileKey], "ok");
}

TEST(ShadeCompile, AFileWrittenWithinTwoSecondsOfTheDepsIsUnproven) {
    // FAT keeps mtime to 2 s: an edit just after the compile could keep the size and the mtime.
    FakeIo io;
    cached(io, kKeyA);
    FakeIo::File& deps = io.files[std::string(kCache) + "/" + kKeyA + "/deps"];
    deps.st.mtimeNs = 100 * kSec + kCoarseNs;  // the preset's mtime is 100 s: exactly 2 s on is proven
    EXPECT_EQ(lookup(io, kCache, kPreset).need, Need::Reuse);
    deps.st.mtimeNs = 100 * kSec + kCoarseNs - 1;
    EXPECT_EQ(lookup(io, kCache, kPreset).why, std::string("unproven: ") + kPreset);
}

TEST(ShadeCompile, AFileDatedInTheFutureIsNotCompiledAtEveryStart) {
    // Copied from a PC whose clock is ahead, or a device that starts with its clock behind. The
    // rerun's deps file cannot pass that date, so "unproven" held at every start and every game.
    FakeIo io;
    cached(io, kKeyA);
    FakeIo::File& deps = io.files[std::string(kCache) + "/" + kKeyA + "/deps"];
    deps.st.mtimeNs = 100 * kSec - kCoarseNs;  // the preset's mtime is 100 s: 2 s and more after is proven
    EXPECT_EQ(lookup(io, kCache, kPreset).need, Need::Reuse);
    deps.st.mtimeNs = 5 * kSec;  // years behind, both files
    EXPECT_EQ(lookup(io, kCache, kPreset).need, Need::Reuse);
    // Just after it the two times cannot be told apart.
    deps.st.mtimeNs = 100 * kSec - kCoarseNs + 1;
    EXPECT_EQ(lookup(io, kCache, kPreset).why, std::string("unproven: ") + kPreset);
    // An edit takes the time of the edit, so it still shows.
    deps.st.mtimeNs = 5 * kSec;
    io.files[kPreset].st.mtimeNs = 6 * kSec;
    EXPECT_EQ(lookup(io, kCache, kPreset).why, std::string("changed: ") + kPreset);
}

TEST(ShadeCompile, ABundleAnotherCompilerMadeIsCompiledAgain) {
    const std::string now = "thimsy-shaderc 1.0.0 glslang=15.1.0 spirv-cross=1.4.309.0";
    const std::string before = "thimsy-shaderc 1.0.0 glslang=14.3.0 spirv-cross=1.3.290.0";
    EXPECT_EQ(manifestCompiler(manifest() + "compiler " + before + "\n"), before);
    EXPECT_EQ(manifestCompiler(manifest() + "compiler " + before + "\r\npass 0 pass0\n"), before);
    EXPECT_EQ(manifestCompiler(manifest()), "");
    {   // a system update changed glslang: every source still matches, and the bundle is stale
        FakeIo io;
        cached(io, kKeyA, manifest() + "compiler " + before + "\n");
        const Lookup l = lookup(io, kCache, kPreset, now);
        EXPECT_EQ(l.need, Need::Compile);
        EXPECT_EQ(l.why, "compiler changed: " + before);
    }
    {   // the installed compiler's own bundle
        FakeIo io;
        cached(io, kKeyA, manifest() + "compiler " + now + "\n");
        const Lookup l = lookup(io, kCache, kPreset, now);
        EXPECT_EQ(l.need, Need::Reuse);
        EXPECT_EQ(l.key, kKeyA);
    }
    {   // a bundle that names no compiler was not made by this one
        FakeIo io;
        cached(io, kKeyA);
        EXPECT_EQ(lookup(io, kCache, kPreset, now).why, "compiler changed: none named");
    }
    {   // a build that cannot tell its compiler refuses no bundle for it
        FakeIo io;
        cached(io, kKeyA, manifest() + "compiler " + before + "\n");
        EXPECT_EQ(lookup(io, kCache, kPreset, "").need, Need::Reuse);
        EXPECT_EQ(lookup(io, kCache, kPreset).need, Need::Reuse);
    }
}

TEST(ShadeCompile, ManifestTargetNeedsBothLines) {
    gs_target_resolved r;
    ASSERT_TRUE(manifestTarget(manifest("composition", "pragma"), &r));
    EXPECT_EQ(r.target, GS_TARGET_COMPOSITION);
    EXPECT_EQ(r.origin, GS_ORIGIN_PRAGMA);
    EXPECT_FALSE(manifestTarget("thimsy-bundle 2\ntarget surface\n", &r));
    EXPECT_FALSE(manifestTarget("thimsy-bundle 2\ntarget sideways\ntarget-from preset\n", &r));
    EXPECT_FALSE(manifestTarget("thimsy-bundle 2\ntarget surface\ntarget-from menu\n", &r));  // never in a bundle
}

// ---- How shaderc ended (4.11) ------------------------------------------------------------------

TEST(ShadeCompile, AnExitAndItsStatusFileAgree) {
    Outcome o = interpret(exited(0), "ok\nwarning: crt.slang:4: unknown uniform\n");
    EXPECT_EQ(o.status, GS_STATUS_OK);
    EXPECT_EQ(o.errorText, "warning: crt.slang:4: unknown uniform\n");
    o = interpret(exited(0), "ok\n");
    EXPECT_EQ(o.status, GS_STATUS_OK);
    EXPECT_EQ(o.errorText, "");
    o = interpret(exited(1), "parse_fail\ncrt.slangp:3: no such file\n");
    EXPECT_EQ(o.status, GS_STATUS_PARSE_FAIL);
    EXPECT_EQ(o.errorText, "crt.slangp:3: no such file\n");
    o = interpret(exited(2), "compile_fail\ncrt.slang:9: syntax error\n");
    EXPECT_EQ(o.status, GS_STATUS_COMPILE_FAIL);
    EXPECT_EQ(o.errorText, "crt.slang:9: syntax error\n");
}

TEST(ShadeCompile, AnExitThatTheStatusFileDoesNotBackIsAFailure) {
    EXPECT_EQ(interpret(exited(0), "").status, GS_STATUS_COMPILE_FAIL);           // no status file
    EXPECT_EQ(interpret(exited(0), "parse_fail\n").status, GS_STATUS_COMPILE_FAIL);  // they disagree
    EXPECT_EQ(interpret(exited(0), "passes:3\n").status, GS_STATUS_COMPILE_FAIL);    // not shaderc's word
    const Outcome usage = interpret({Ended::Exited, 64, "usage: thimsy-shaderc ...\n"}, "");
    EXPECT_EQ(usage.status, GS_STATUS_COMPILE_FAIL);
    EXPECT_EQ(usage.errorText, "the shader compiler refused its arguments\nusage: thimsy-shaderc ...\n");
}

TEST(ShadeCompile, AProcessThatDiedSaysWhyFirst) {
    struct {
        Ended how;
        const char* first;
    } cases[] = {{Ended::TimedOut, "timed out"},
                 {Ended::OutOfMemory, "out of memory"},
                 {Ended::Signalled, "crashed"},
                 {Ended::NotStarted, "could not start the shader compiler"}};
    for (const auto& c : cases) {
        const Outcome o = interpret({c.how, 9, "glslang: stack\n"}, "ok\n");  // a status file it left proves nothing
        EXPECT_EQ(o.status, GS_STATUS_COMPILE_FAIL);
        EXPECT_EQ(o.errorText, std::string(c.first) + "\nglslang: stack\n");
    }
    // Only the end of a long stderr is kept, and the whole text stays within 4 KB.
    const Outcome big = interpret({Ended::Signalled, 11, std::string(10000, 'e')}, "");
    EXPECT_LE(big.errorText.size(), kErrorTextMax);
    EXPECT_EQ(big.errorText.compare(0, 8, "crashed\n"), 0);
}

TEST(ShadeCompile, ALongStatusIsCutAtALineEnd) {
    std::string status = "compile_fail\n";
    for (int i = 0; i < 200; i++) status += "crt.slang:" + std::to_string(i) + ": an error that goes on for a while\n";
    const Outcome o = interpret(exited(2), status);
    EXPECT_LE(o.errorText.size(), kErrorTextMax);
    EXPECT_EQ(o.errorText.back(), '\n');
    EXPECT_EQ(o.errorText.compare(0, 12, "crt.slang:0:"), 0);
}

// ---- The moments -------------------------------------------------------------------------------

TEST(ShadeCompile, ACachedBundleIsPublishedWithoutACompile) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA, manifest("composition", "preset"));
    io.put(std::string(kUser) + "/" + kErrorFile, "old error\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_TRUE(io.spawned.empty());
    EXPECT_EQ(io.props[kBundleKey], std::string("composition:") + kKeyA);
    EXPECT_EQ(io.props[kCompileKey], "ok");
    EXPECT_EQ(io.props[kTargetNowKey], "composition");
    // What shaderc would have written for this preset, so the Parameters rows are its own.
    EXPECT_EQ(io.text(std::string(kUser) + "/.shader_param_meta"), "CURV|Curvature|0.5|0|1|0.05\n");
    EXPECT_EQ(io.text(std::string(kUser) + "/.shader_target"), "composition preset\n");
    EXPECT_FALSE(io.has(std::string(kUser) + "/" + kErrorFile));
}

TEST(ShadeCompile, TheSavedValuesAreInPlaceBeforeTheBundleIsPublished) {
    // Boot with a custom preset on (9.6): its override file's values replace whatever
    // .shader_params held (another preset's, an unconfirmed slider's), before the key is published.
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    io.put(overridePath(kPreset), overrideText(kPreset, "param CURV 0.75\n"));
    io.put(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE, "CURV=0.10\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE), "CURV=0.75\n");
    // Before it: published first, the game is drawn with the other values for a moment.
    for (const char* name : {GS_PARAM_VALUES_FILE, GS_PARAM_VALUES_PRESET_FILE, GS_PARAM_META_FILE})
        EXPECT_TRUE(io.before("write " + std::string(kUser) + "/" + name, std::string("set ") + kBundleKey)) << name;
}

TEST(ShadeCompile, ABadOverrideFileMeansThePresetsOwnValues) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    // Another preset's file copied over this one's name: no overrides, never a part of them.
    io.put(overridePath(kPreset), overrideText("/user/GammaShader/crt/other.slangp", "param CURV 0.75\n"));
    io.put(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE, "CURV=0.10\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE), "");
}

TEST(ShadeCompile, AnOverridePathsFolderIsABadFileNotAMigration) {
    // A folder where the override file would be: there but not a file, so no overrides and
    // .shader_params is emptied, never migrated into a place that cannot hold the file.
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    io.nonRegular.push_back(overridePath(kPreset));
    io.put(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE, "CURV=0.75\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE), "");
    EXPECT_TRUE(io.dirs.empty());
}

TEST(ShadeCompile, TheFirstStartMigratesShaderParamsIntoTheOverrideFile) {
    // No override file yet: .shader_params holds this preset's values from before it existed.
    // The one that differs from the preset's own (the meta the reuse just wrote: CURV 0.5) is
    // saved; .shader_params is left as it is, and the next start reads the override file back.
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    io.put(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE, "CURV=0.75\nGONE=3.0\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_EQ(io.text(overridePath(kPreset)), overrideText(kPreset, "param CURV 0.75\n"));
    EXPECT_EQ(io.dirs, std::vector<std::string>{std::string(kUser) + "/" + GS_OVERRIDE_DIR});
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE), "CURV=0.75\nGONE=3.0\n");
    // And the values are named as this preset's, so a later change of preset cannot migrate them.
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_PRESET_FILE),
              std::string(kPreset) + "\n");
    // Nothing differs: no file is written and .shader_params is emptied, so it is not retried.
    FakeIo io2;
    customOn(io2);
    cached(io2, kKeyA);
    io2.put(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE, "CURV=0.50\n");
    ShadeLauncher l2(io2, config());
    l2.moment(Moment::Boot, true);
    EXPECT_FALSE(io2.has(overridePath(kPreset)));
    EXPECT_EQ(io2.text(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE), "");
    EXPECT_EQ(io2.text(std::string(kUser) + "/" + GS_PARAM_VALUES_PRESET_FILE),
              std::string(kPreset) + "\n");
}

TEST(ShadeCompile, TheMigrationTextIsOneCopyForTheMenuAndTheLaunchPolicy) {
    // overrideMigrateText: the menu's migration (Android, and a preset picked away from) and the
    // launch policy's give the same file, and the same answer for .shader_params.
    const std::string meta = "CURV|Curvature|0.5|0|1|0.05\nSCAN|Scanlines|1.0|0|2|0.1\n";
    std::string out = "stale";
    EXPECT_EQ(overrideMigrateText(meta, "CURV=0.75\nSCAN=1.0\nGONE=3.0\n", kPreset, &out), 1);
    EXPECT_EQ(out, overrideText(kPreset, "param CURV 0.75\n"));
    // Nothing differs (at the meta's decimals): 0, no text, and the callers empty .shader_params.
    EXPECT_EQ(overrideMigrateText(meta, "CURV=0.501\nSCAN=1.0\n", kPreset, &out), 0);
    EXPECT_TRUE(out.empty());
    // No meta lines: nothing can differ.
    EXPECT_EQ(overrideMigrateText("", "CURV=0.75\n", kPreset, &out), 0);
    // A preset path a preset line cannot hold: the values differ but no file can be written, so
    // the callers leave .shader_params as it is rather than lose them.
    EXPECT_EQ(overrideMigrateText(meta, "CURV=0.75\n", "/user/bad\npath.slangp", &out), 1);
    EXPECT_TRUE(out.empty());
}

TEST(ShadeCompile, AnotherPresetsValuesAreNeverMigratedIntoThisOne) {
    // The preset was changed by a route that does not write .shader_params (the Settings tree's
    // shader_custom_preset row, a restored backup): the values still hold the previous preset's
    // CURV, named as its, and this preset has no override file. That is not the migration's
    // first start: nothing is saved into this preset's file, and its own values stand.
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    io.put(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE, "CURV=0.75\n");
    io.put(std::string(kUser) + "/" + GS_PARAM_VALUES_PRESET_FILE,
           "/user/GammaShader/crt/other.slangp\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::PresetPicked, true);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_FALSE(io.has(overridePath(kPreset)));
    EXPECT_TRUE(io.dirs.empty());
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE), "");
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_PRESET_FILE),
              std::string(kPreset) + "\n");
    // Named as this preset's, the same values are its to migrate (set before its override file
    // existed, or left by a slider whose confirm never saved them).
    FakeIo io2;
    customOn(io2);
    cached(io2, kKeyA);
    io2.put(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE, "CURV=0.75\n");
    io2.put(std::string(kUser) + "/" + GS_PARAM_VALUES_PRESET_FILE, std::string(kPreset) + "\n");
    ShadeLauncher l2(io2, config());
    l2.moment(Moment::Boot, true);
    EXPECT_EQ(io2.text(overridePath(kPreset)), overrideText(kPreset, "param CURV 0.75\n"));
}

// ---- A preset's saved values, as the menu writes them (9.6) -------------------------------------

const char kOther[] = "/user/GammaShader/crt/other.slangp";
const std::string kValues = std::string(kUser) + "/" + GS_PARAM_VALUES_FILE;
const std::string kOwner = std::string(kUser) + "/" + GS_PARAM_VALUES_PRESET_FILE;
const std::string kMeta = std::string(kUser) + "/" + GS_PARAM_META_FILE;

void valuesOf(FakeIo& io, const std::string& values, const std::string& owner) {
    io.put(kValues, values);
    if (!owner.empty()) io.put(kOwner, owner + "\n");
}

TEST(ShadeCompileValues, APickKeepsTheOldPresetsAndLoadsTheNewOnes) {
    // The menu's pick of kOther while kPreset is on: a slider's value no confirm saved is kept in
    // kPreset's file, then .shader_params is kOther's, its saved values or none.
    for (const bool saved : {true, false}) {
        FakeIo io;
        io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
        valuesOf(io, "CURV=0.75\n", kPreset);
        if (saved) io.put(overridePath(kOther), overrideText(kOther, "param CURV 0.10\n"));
        migrateOverrides(io, kUser, kPreset);
        loadSavedValues(io, kUser, kOther);
        EXPECT_EQ(io.text(overridePath(kPreset)), overrideText(kPreset, "param CURV 0.75\n"));
        EXPECT_EQ(io.text(kValues), saved ? "CURV=0.10\n" : "");
        EXPECT_EQ(io.text(kOwner), std::string(kOther) + "\n");
        // Picked again, kPreset has its value back, and kOther's file is as it was.
        migrateOverrides(io, kUser, kOther);
        loadSavedValues(io, kUser, kPreset);
        EXPECT_EQ(io.text(kValues), "CURV=0.75\n");
        EXPECT_EQ(io.has(overridePath(kOther)), saved);
    }
}

TEST(ShadeCompileValues, LeavingAPresetNeverTakesOrEmptiesAnothers) {
    FakeIo io;
    io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    valuesOf(io, "CURV=0.75\n", kOther);
    migrateOverrides(io, kUser, kPreset);
    EXPECT_FALSE(io.has(overridePath(kPreset)));
    EXPECT_EQ(io.text(kValues), "CURV=0.75\n");
    EXPECT_EQ(io.text(kOwner), std::string(kOther) + "\n");
    // A name file that cannot be read: whose they are cannot be told, so nothing is touched.
    FakeIo io2;
    io2.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    io2.put(kValues, "CURV=0.75\n");
    io2.nonRegular.push_back(kOwner);
    migrateOverrides(io2, kUser, kPreset);
    EXPECT_TRUE(io2.written.empty());
    // No parameter list yet: the values are named and stay.
    FakeIo io3;
    valuesOf(io3, "CURV=0.75\n", "");
    migrateOverrides(io3, kUser, kPreset);
    EXPECT_EQ(io3.text(kValues), "CURV=0.75\n");
    EXPECT_EQ(io3.text(kOwner), std::string(kPreset) + "\n");
    EXPECT_FALSE(io3.has(overridePath(kPreset)));
    // A preset that is gone has nothing to keep.
    FakeIo io4;
    valuesOf(io4, "CURV=0.75\n", "");
    migrateOverrides(io4, kUser, "");
    EXPECT_TRUE(io4.written.empty());
}

// ---- A preset whose path is too long for its setting --------------------------------------------

// A preset's path of n bytes.
static std::string pathOf(size_t n) {
    const std::string head = std::string(kUser) + "/", tail = ".slangp";
    return head + std::string(n - head.size() - tail.size(), 'x') + tail;
}

static std::string pathFile(const std::string& path) {
    char name[SB_KEY_HEX + 1];
    sb_path_name(path.c_str(), name);
    return std::string(kUser) + "/.params/" + name + ".path";
}

TEST(ShadeCompilePath, OneThatFitsIsStoredAsItIs) {
    FakeIo io;
    std::string value;
    ASSERT_TRUE(presetValueFor(io, kUser, pathOf(91), &value));
    EXPECT_EQ(value, pathOf(91));
    EXPECT_EQ(presetPathOf(io, value), pathOf(91));
    EXPECT_TRUE(io.written.empty());
}

TEST(ShadeCompilePath, ALongerOneIsInAFileTheSettingNames) {
    FakeIo io;
    std::string value;
    ASSERT_TRUE(presetValueFor(io, kUser, pathOf(92), &value));
    EXPECT_EQ(value, pathFile(pathOf(92)));
    EXPECT_LE(value.size(), 91u);
    EXPECT_EQ(io.text(value), pathOf(92) + "\n");
    EXPECT_EQ(presetPathOf(io, value), pathOf(92));
    // Picked again: the file is there already.
    ASSERT_TRUE(presetValueFor(io, kUser, pathOf(92), &value));
    EXPECT_EQ(io.written.size(), 1u);
    // Another preset's leaves it: the setting may still name it until that pick is stored.
    ASSERT_TRUE(presetValueFor(io, kUser, pathOf(300), &value));
    EXPECT_EQ(presetPathOf(io, value), pathOf(300));
    EXPECT_EQ(presetPathOf(io, pathFile(pathOf(92))), pathOf(92));
}

TEST(ShadeCompilePath, OneThatCannotBeStoredGivesNoValue) {
    FakeIo io;
    std::string value = "before";
    io.full.push_back(pathFile(pathOf(92)));  // a full card
    EXPECT_FALSE(presetValueFor(io, kUser, pathOf(92), &value));
    EXPECT_FALSE(presetValueFor(io, kUser, pathOf(92) + "\n.slangp", &value));  // not one line
    EXPECT_FALSE(presetValueFor(io, kUser, "GammaShader" + pathOf(92), &value));
    EXPECT_EQ(value, "before");
    EXPECT_TRUE(io.written.empty());
}

TEST(ShadeCompilePath, AnyOtherValueIsThePathItself) {
    FakeIo io;
    const std::string hex(32, 'a');
    for (const std::string& v :
         {std::string(), std::string("/user/GammaShader/crt.slangp"), "/user/GammaShader/.params/" + hex + ".slangp",
          "/user/GammaShader/" + hex + ".path", "/user/GammaShader/.params/" + std::string(32, 'A') + ".path",
          "/user/GammaShader/.params/" + hex + "a.path", ".params/" + hex + ".path"})
        EXPECT_EQ(presetPathOf(io, v), v);
}

TEST(ShadeCompilePath, ADamagedFileNamesNoPreset) {
    FakeIo io;
    const std::string file = pathFile(pathOf(92));
    EXPECT_EQ(presetPathOf(io, file), "");  // gone
    for (const std::string& text : {std::string(), std::string("\n"), pathOf(92), pathOf(92).substr(0, 60) + "\n",
                                    pathOf(93) + "\n"}) {
        io.put(file, text);
        EXPECT_EQ(presetPathOf(io, file), "") << text;
    }
    // The next pick of that preset writes it again.
    std::string value;
    ASSERT_TRUE(presetValueFor(io, kUser, pathOf(92), &value));
    EXPECT_EQ(presetPathOf(io, value), pathOf(92));
}

TEST(ShadeCompilePath, TheLauncherCompilesThePresetTheFileNames) {
    FakeIo io;
    const std::string preset = pathOf(200), error = std::string(kUser) + "/" + kErrorFile;
    std::string value;
    ASSERT_TRUE(presetValueFor(io, kUser, preset, &value));
    customOn(io, value);
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);  // its card is not in yet
    EXPECT_EQ(io.text(error), "the preset is gone: " + preset + "\n");
    EXPECT_FALSE(l.presetBack());
    io.put(preset, "shaders = 1\n");
    EXPECT_TRUE(l.presetBack());
    l.moment(Moment::Boot, true);
    ASSERT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(io.spawned[0].preset, preset);
    // The file itself gone: said with the only name there is, and never a compile of something else.
    FakeIo io2;
    io2.put(preset, "shaders = 1\n");
    customOn(io2, value);
    ShadeLauncher l2(io2, config());
    l2.moment(Moment::Boot, true);
    EXPECT_TRUE(io2.spawned.empty());
    EXPECT_EQ(io2.props[kCompileKey], "parse_fail");
    EXPECT_EQ(io2.text(error), "the preset is gone: " + value + "\n");
}

TEST(ShadeCompileValues, ASlidersStepWritesOnlyTheValues) {
    FakeIo io;
    valuesOf(io, "CURV=0.75\n", kPreset);
    writeValues(io, kUser, kPreset, "CURV=0.80\n");
    EXPECT_EQ(io.written, std::vector<std::string>{kValues});
    EXPECT_EQ(io.text(kValues), "CURV=0.80\n");
    // Another preset's name there is replaced, after the values.
    io.written.clear();
    writeValues(io, kUser, kOther, "");
    EXPECT_EQ(io.written, (std::vector<std::string>{kValues, kOwner}));
}

TEST(ShadeCompileValues, NoSavedValuesRemovesTheFile) {
    FakeIo io;
    ASSERT_TRUE(writeOverrides(io, kUser, kPreset, overrideText(kPreset, "param CURV 0.75\n")));
    EXPECT_TRUE(io.has(overridePath(kPreset)));
    EXPECT_TRUE(writeOverrides(io, kUser, kPreset, ""));
    EXPECT_FALSE(io.has(overridePath(kPreset)));
}

TEST(ShadeCompileValues, APresetChangedElsewhereTakesItsOwnValues) {
    // Android, no launch policy (PARITY PA-240): the Settings tree's Custom Preset row changed the
    // preset and wrote no values, so the previous preset's are there. A missing name counts as the
    // previous preset's too: a change is no first start, and nothing is migrated.
    for (const char* owner : {kOther, ""}) {
        for (const bool saved : {true, false}) {
            FakeIo io;
            io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
            valuesOf(io, "CURV=0.75\n", owner);
            if (saved) io.put(overridePath(kPreset), overrideText(kPreset, "param CURV 0.20\n"));
            presetChanged(io, kUser, kPreset);
            EXPECT_EQ(io.text(kValues), saved ? "CURV=0.20\n" : "");
            EXPECT_EQ(io.text(kOwner), std::string(kPreset) + "\n");
            EXPECT_EQ(io.has(overridePath(kPreset)), saved);
            EXPECT_TRUE(io.has(kMeta));   // SurfaceFlinger's list for the new preset may be there already
        }
    }
    // The menu's pick wrote them before the preset changed (and a slider since): left alone.
    FakeIo io;
    valuesOf(io, "CURV=0.75\n", kPreset);
    io.put(overridePath(kPreset), overrideText(kPreset, "param CURV 0.20\n"));
    presetChanged(io, kUser, kPreset);
    EXPECT_TRUE(io.written.empty());
    // A preset that is gone changes nothing.
    presetChanged(io, kUser, "");
    EXPECT_TRUE(io.written.empty());
}

TEST(ShadeCompileValues, TheStartNamesMigratesOrReplacesTheValues) {
    // No name (from before the name file): the current preset's, migrated with a custom type on.
    for (const bool customOn : {true, false}) {
        FakeIo io;
        io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
        valuesOf(io, "CURV=0.75\n", "");
        presetAtStart(io, kUser, kPreset, customOn);
        EXPECT_EQ(io.text(kOwner), std::string(kPreset) + "\n");
        EXPECT_EQ(io.text(kValues), "CURV=0.75\n");
        EXPECT_EQ(io.has(overridePath(kPreset)), customOn);   // off: the list may be another preset's
    }
    // Another preset's (a restored backup, or changed while Nano was not running): its own instead.
    FakeIo io;
    valuesOf(io, "CURV=0.75\n", kOther);
    io.put(overridePath(kPreset), overrideText(kPreset, "param CURV 0.20\n"));
    presetAtStart(io, kUser, kPreset, true);
    EXPECT_EQ(io.text(kValues), "CURV=0.20\n");
    EXPECT_EQ(io.text(kOwner), std::string(kPreset) + "\n");
    // Its own, saved already: nothing is written, start after start.
    io.written.clear();
    presetAtStart(io, kUser, kPreset, true);
    EXPECT_TRUE(io.written.empty());
    // No values yet: nothing to name.
    FakeIo io2;
    presetAtStart(io2, kUser, kPreset, true);
    EXPECT_TRUE(io2.written.empty());
}

TEST(ShadeCompileValues, ValuesThatCannotBeWrittenAreNeverNamedAsThisPresets) {
    // Named as kPreset's, kOther's values would be drawn with it, and saved into its file next.
    FakeIo io;
    valuesOf(io, "CURV=0.75\n", kOther);
    io.put(overridePath(kPreset), overrideText(kPreset, "param CURV 0.20\n"));
    io.full = {kValues};
    loadSavedValues(io, kUser, kPreset);
    EXPECT_FALSE(io.has(kValues));
    EXPECT_EQ(io.text(kOwner), std::string(kOther) + "\n");
    // With room again, the next look puts its own in place.
    io.full.clear();
    loadSavedValues(io, kUser, kPreset);
    EXPECT_EQ(io.text(kValues), "CURV=0.20\n");
    EXPECT_EQ(io.text(kOwner), std::string(kPreset) + "\n");
    // Its own values are never removed for a write that failed.
    io.full = {kValues};
    EXPECT_FALSE(writeValues(io, kUser, kPreset, "CURV=0.30\n"));
    loadSavedValues(io, kUser, kPreset);
    EXPECT_EQ(io.text(kValues), "CURV=0.20\n");
}

TEST(ShadeCompileValues, AMigrationThatCannotBeWrittenIsTriedAgain) {
    FakeIo io;
    io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    valuesOf(io, "CURV=0.75\n", kPreset);
    io.full = {overridePath(kPreset)};
    migrateOverrides(io, kUser, kPreset);
    EXPECT_FALSE(io.has(overridePath(kPreset)));
    EXPECT_EQ(io.text(kValues), "CURV=0.75\n");
    io.full.clear();
    migrateOverrides(io, kUser, kPreset);
    EXPECT_EQ(io.text(overridePath(kPreset)), overrideText(kPreset, "param CURV 0.75\n"));
}

TEST(ShadeCompile, AnUncachedPresetCompilesThenPublishes) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    io.put(kStatus, "stale\n");
    ShadeConfig c = config();
    c.builtinDir = "/usr/share/thimsy/shaders/builtin";
    c.panelW = 1280;
    c.panelH = 720;
    ShadeLauncher l(io, c);
    l.moment(Moment::PresetPicked, true);
    ASSERT_EQ(io.spawned.size(), 1u);
    const CompileJob& j = io.spawned[0];
    EXPECT_EQ(j.binary, "/usr/bin/thimsy-shaderc");
    EXPECT_EQ(j.preset, kPreset);
    EXPECT_EQ(j.cacheDir, kCache);
    EXPECT_EQ(j.builtinDir, "/usr/share/thimsy/shaders/builtin");
    EXPECT_EQ(j.panelW, 1280);
    EXPECT_EQ(j.panelH, 720);
    EXPECT_EQ(j.metaPath, std::string(kUser) + "/.shader_param_meta");
    EXPECT_EQ(j.memoryMb, 256);
    EXPECT_EQ(j.timeoutMs, kTimeoutMs);
    EXPECT_EQ(j.nice, kNice);
    // An old status file never speaks for this compile: gone before it starts, not after.
    EXPECT_TRUE(io.before(std::string("remove ") + kStatus, "spawn"));
    EXPECT_EQ(io.props[kCompileKey], "compiling");
    EXPECT_EQ(l.lastWhy(), "no index");
    // shaderc publishes the bundle and the index, writes its status, and exits 0.
    cached(io, kKeyB);
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_FALSE(l.running());
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyB);
    EXPECT_EQ(io.props[kCompileKey], "ok");
    EXPECT_EQ(io.props[kTargetNowKey], "surface");
}

TEST(ShadeCompile, ACompileThatEndsPutsTheSavedValuesInPlaceToo) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    io.put(overridePath(kPreset), overrideText(kPreset, "param CURV 0.75\n"));
    ShadeLauncher l(io, config());
    l.moment(Moment::PresetPicked, true);
    ASSERT_EQ(io.spawned.size(), 1u);
    cached(io, kKeyB);  // shaderc's bundle and index, as in AnUncachedPresetCompilesThenPublishes
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyB);
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_PARAM_VALUES_FILE), "CURV=0.75\n");
    EXPECT_TRUE(io.before("write " + kValues, std::string("set ") + kBundleKey));
}

TEST(ShadeCompile, AnExitWithNoBundleToPublishIsAFailure) {
    // shaderc said ok, but the index names no bundle, or the bundle cannot say its target.
    for (const bool indexed : {false, true}) {
        FakeIo io;
        customOn(io);
        io.put(kPreset, "shaders = 1\n");
        io.props[kBundleKey] = std::string("surface:") + kKeyA;  // the preset before
        ShadeLauncher l(io, config());
        l.moment(Moment::PresetPicked, true);
        ASSERT_EQ(io.spawned.size(), 1u);
        if (indexed) cached(io, kKeyB, "thimsy-bundle 2\n");
        io.put(kStatus, "ok\n");
        l.ended(exited(0));
        EXPECT_EQ(io.props[kBundleKey], "") << indexed;
        EXPECT_EQ(io.props[kCompileKey], "compile_fail") << indexed;
        EXPECT_EQ(io.text(std::string(kUser) + "/" + kErrorFile), "the shader compiler finished without a bundle\n")
            << indexed;
    }
}

TEST(ShadeCompile, AFullCardLeavesNoOtherPresetsFilesInPlace) {
    // A reuse that cannot write the parameter list or the target: the previous preset's go, or the
    // Parameters rows would offer them under this preset's name.
    const std::string target = std::string(kUser) + "/" + GS_TARGET_FILE;
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    io.put(kMeta, "OLD|Old|1|0|2|1\n");
    io.put(target, "composition preset\n");
    io.full = {kMeta, target};
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_FALSE(io.has(kMeta));
    EXPECT_FALSE(io.has(target));
    // This preset's own, there from the last start, stay.
    io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    io.put(target, "surface default\n");
    ShadeLauncher next(io, config());
    next.moment(Moment::Boot, true);
    EXPECT_EQ(io.text(kMeta), "CURV|Curvature|0.5|0|1|0.05\n");
    EXPECT_EQ(io.text(target), "surface default\n");
    // A failure whose reason cannot be written does not show an earlier one's.
    const std::string error = std::string(kUser) + "/" + kErrorFile;
    FakeIo io2;
    customOn(io2);
    io2.put(kPreset, "shaders = 1\n");
    io2.put(error, "other.slangp:2: shader0 is missing\n");
    io2.full = {error};
    ShadeLauncher l2(io2, config());
    l2.moment(Moment::PresetPicked, true);
    l2.ended({Ended::TimedOut, 0, ""});
    EXPECT_EQ(io2.props[kCompileKey], "compile_fail");
    EXPECT_FALSE(io2.has(error));
}

TEST(ShadeCompile, ANewCompilerCompilesTheCachedPresetAtBootOnce) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA, manifest() + "compiler thimsy-shaderc 1.0.0 glslang=14\n");
    ShadeConfig c = config();
    c.compiler = "thimsy-shaderc 1.0.0 glslang=15";
    ShadeLauncher l(io, c);
    l.moment(Moment::Boot, true);
    ASSERT_EQ(io.spawned.size(), 1u);  // not reused: the index names the old compiler's key
    EXPECT_EQ(l.lastWhy(), "compiler changed: thimsy-shaderc 1.0.0 glslang=14");
    // shaderc's key holds its compiler line, so the rerun publishes another bundle and index.
    cached(io, kKeyB, manifest() + "compiler thimsy-shaderc 1.0.0 glslang=15\n");
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyB);
    // The next start reuses it.
    ShadeLauncher next(io, c);
    next.moment(Moment::Boot, true);
    EXPECT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(next.lastWhy(), "");
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyB);
}

TEST(ShadeCompile, EachCompilePassesTheRootsThatResolveThen) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    ShadeConfig c = config();
    c.roots = {"/data/media/0/GammaShader", "/usr/share/retroarch/shaders", "/storage/.config/retroarch/config",
               "/user/GammaShader/"};
    io.links["/data/media/0/GammaShader"] = "/user/GammaShader";
    io.links["/user/GammaShader/"] = "/user/GammaShader";  // a second name of the first
    io.links["/usr/share/retroarch/shaders"] = "/usr/share/retroarch/shaders";
    ShadeLauncher l(io, c);
    l.moment(Moment::PresetPicked, true);
    ASSERT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(io.spawned[0].roots, (std::vector<std::string>{"/user/GammaShader", "/usr/share/retroarch/shaders"}));
    io.put(kStatus, "parse_fail\ncrt.slangp: ../config/x.slang: outside the shader folders\n");
    l.ended(exited(1));
    // RetroArch made its config folder since (or a games drive was mounted): the next compile has it.
    io.links["/storage/.config/retroarch/config"] = "/storage/.config/retroarch/config";
    l.moment(Moment::PresetPicked, true);
    ASSERT_EQ(io.spawned.size(), 2u);
    EXPECT_EQ(io.spawned[1].roots, (std::vector<std::string>{"/user/GammaShader", "/usr/share/retroarch/shaders",
                                                             "/storage/.config/retroarch/config"}));
    io.put(kStatus, "parse_fail\nx\n");
    l.ended(exited(1));
    // The RetroArch Folder was moved: the menu's new list.
    io.links["/sd/RetroArch/config"] = "/sd/RetroArch/config";
    l.setRoots({"/data/media/0/GammaShader", "/sd/RetroArch/config"});
    l.moment(Moment::PresetPicked, true);
    ASSERT_EQ(io.spawned.size(), 3u);
    EXPECT_EQ(io.spawned[2].roots, (std::vector<std::string>{"/user/GammaShader", "/sd/RetroArch/config"}));
}

TEST(ShadeCompile, AFailureClearsTheBundleAndKeepsTheMessages) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    io.props[kBundleKey] = std::string("surface:") + kKeyA;  // the preset before
    ShadeLauncher l(io, config());
    l.moment(Moment::PresetPicked, true);
    io.put(kStatus, "parse_fail\ncrt.slangp:2: shader0 is missing\n");
    l.ended(exited(1));
    EXPECT_EQ(io.props[kBundleKey], "");
    EXPECT_EQ(io.props[kCompileKey], "parse_fail");
    EXPECT_EQ(io.text(std::string(kUser) + "/" + kErrorFile), "crt.slangp:2: shader0 is missing\n");

    l.moment(Moment::PresetPicked, true);
    l.ended({Ended::TimedOut, 0, ""});
    EXPECT_EQ(io.props[kCompileKey], "compile_fail");
    EXPECT_EQ(io.text(std::string(kUser) + "/" + kErrorFile), "timed out\n");
}

TEST(ShadeCompile, ASpawnerThatCannotRunItSaysSo) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    io.spawnWorks = false;
    ShadeLauncher l(io, config());
    l.moment(Moment::TypeEnabled, true);
    EXPECT_FALSE(l.running());
    EXPECT_EQ(io.props[kCompileKey], "compile_fail");
    EXPECT_EQ(io.text(std::string(kUser) + "/" + kErrorFile), "could not start the shader compiler\n");
}

TEST(ShadeCompile, APresetThatIsGoneIsAParseFailure) {
    FakeIo io;
    customOn(io, "/user/GammaShader/gone.slangp");
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_TRUE(io.spawned.empty());
    EXPECT_EQ(io.props[kBundleKey], "");
    EXPECT_EQ(io.props[kCompileKey], "parse_fail");
    EXPECT_EQ(io.text(std::string(kUser) + "/" + kErrorFile), "the preset is gone: /user/GammaShader/gone.slangp\n");
}

TEST(ShadeCompile, ThePresetIsLookedUpByItsCanonicalPath) {
    FakeIo io;
    cached(io, kKeyA);
    customOn(io, "/data/media/0/GammaShader/crt/crt.slangp");  // Nano's path, through the path links
    io.links["/data/media/0/GammaShader/crt/crt.slangp"] = kPreset;
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_TRUE(io.spawned.empty());
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
}

TEST(ShadeCompile, ApplyToRepublishesTheSameKeyAndCompilesNothing) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    ASSERT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    io.props[kMenuTargetKey] = "composition";
    io.props[kCompileKey] = "ok";
    l.moment(Moment::TargetChanged, true);
    EXPECT_TRUE(io.spawned.empty());
    EXPECT_EQ(io.props[kBundleKey], std::string("composition:") + kKeyA);
    EXPECT_EQ(io.props[kTargetNowKey], "composition");
    EXPECT_EQ(io.props[kCompileKey], "ok");
    io.props[kMenuTargetKey] = "";  // Preset's Choice: the bundle's own again
    l.moment(Moment::TargetChanged, true);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    // Nothing published (a compile under way, or a failure): nothing to republish.
    io.props[kBundleKey] = "";
    l.moment(Moment::TargetChanged, true);
    EXPECT_EQ(io.props[kBundleKey], "");
}

TEST(ShadeCompile, OneCompileAtATimeAndAStaleResultIsNotPublished) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    const char other[] = "/user/GammaShader/lcd.slangp";
    io.put(other, "shaders = 1\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::PresetPicked, true);
    io.props[kPresetKey] = other;
    l.moment(Moment::PresetPicked, true);  // kept until the first ends
    ASSERT_EQ(io.spawned.size(), 1u);
    cached(io, kKeyA);  // the first preset's bundle
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_NE(io.props[kBundleKey], std::string("surface:") + kKeyA);  // not the preset that is on
    ASSERT_EQ(io.spawned.size(), 2u);
    EXPECT_EQ(io.spawned[1].preset, other);
    EXPECT_EQ(io.props[kCompileKey], "compiling");
}

TEST(ShadeCompile, APresetPickedDuringACompileRemovesTheOldMeta) {
    // The Settings tree's row changes the preset while the previous one compiles: its
    // .shader_param_meta and .shader_target are not the new preset's, so they go at once, and the
    // Parameters rows wait for the new preset's own rather than offer the old list under its name
    // (a slider confirm would save the new preset's override file from the old ids). The old
    // compile, still running, writes its meta again before it ends: removed again when the new
    // preset's compile starts, and a new preset that fails to parse leaves none.
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    const std::string other = "/user/GammaShader/lcd.slangp";
    io.put(other, "shaders = 1\n");
    const std::string meta = std::string(kUser) + "/" + GS_PARAM_META_FILE;
    const std::string target = std::string(kUser) + "/" + GS_TARGET_FILE;
    ShadeLauncher l(io, config());
    l.moment(Moment::PresetPicked, true);
    ASSERT_TRUE(l.running());
    io.put(meta, "CURV|Curvature|0.5|0|1|0.05\n");  // shaderc parsed the first preset
    io.put(target, "surface default\n");
    io.props[kPresetKey] = other;
    l.moment(Moment::PresetPicked, true);
    EXPECT_FALSE(io.has(meta));
    EXPECT_FALSE(io.has(target));
    EXPECT_EQ(io.spawned.size(), 1u);  // waits for the first to end
    io.put(meta, "CURV|Curvature|0.5|0|1|0.05\n");  // the first compile wrote it before it ended
    cached(io, kKeyA);
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    ASSERT_EQ(io.spawned.size(), 2u);
    EXPECT_EQ(io.spawned[1].preset, other);
    EXPECT_FALSE(io.has(meta));
    io.put(kStatus, "parse_fail\nlcd.slangp:1: shader0 is missing\n");
    l.ended(exited(1));
    EXPECT_EQ(io.props[kCompileKey], "parse_fail");
    EXPECT_FALSE(io.has(meta));
    EXPECT_FALSE(io.has(target));
}

TEST(ShadeCompile, AReuseWithNoParameterListLeavesNoOtherPresetsList) {
    // A cached bundle with no param_meta: the meta on disk was the previous preset's, so it goes
    // rather than stand as this one's; the same for the target when the manifest cannot say it.
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    io.removeFile(std::string(kCache) + "/" + kKeyA + "/param_meta");
    listFiles(io, kKeyA);
    io.put(std::string(kUser) + "/" + GS_PARAM_META_FILE, "OLD|Old|1|0|2|1\n");
    io.put(std::string(kUser) + "/" + GS_TARGET_FILE, "composition preset\n");
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    EXPECT_TRUE(io.spawned.empty());
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_FALSE(io.has(std::string(kUser) + "/" + GS_PARAM_META_FILE));
    EXPECT_EQ(io.text(std::string(kUser) + "/" + GS_TARGET_FILE), "surface default\n");
    // A manifest with no target: no bundle, and no other preset's target file either.
    io.put(std::string(kCache) + "/" + kKeyA + "/manifest", "thimsy-bundle 2\n", 110 * kSec);
    listFiles(io, kKeyA);
    io.put(std::string(kUser) + "/" + GS_TARGET_FILE, "composition preset\n");
    l.moment(Moment::PresetPicked, true);
    EXPECT_EQ(io.props[kCompileKey], "compile_fail");
    EXPECT_FALSE(io.has(std::string(kUser) + "/" + GS_TARGET_FILE));
}

TEST(ShadeCompile, TurningTheShaderOffClearsWhatWasPublished) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    ShadeLauncher l(io, config());
    l.moment(Moment::Boot, true);
    io.props["persist.gammaos.shader.type"] = "crt-simple";
    l.moment(Moment::TypeDisabled, false);
    EXPECT_EQ(io.props[kBundleKey], "");
    EXPECT_EQ(io.props[kCompileKey], "");

    // Off while a compile runs: its result is dropped when it ends.
    io.props["persist.gammaos.shader.type"] = "custom-vk";
    io.removeFile(indexPath(kPreset));
    l.moment(Moment::TypeEnabled, true);
    ASSERT_TRUE(l.running());
    io.props["persist.gammaos.shader.enable"] = "0";
    l.moment(Moment::TypeDisabled, false);
    cached(io, kKeyA);
    io.put(kStatus, "ok\n");
    l.ended(exited(0));
    EXPECT_EQ(io.props[kBundleKey], "");
    EXPECT_EQ(io.props[kCompileKey], "");
    EXPECT_EQ(io.spawned.size(), 1u);
}

// ---- Linux: the contract with thimsy-session ---------------------------------------------------

namespace ls = thimsy::shade::linuxsession;

TEST(ShadeCompileLinux, TheJobFileCarriesOnlyNanosChoicesAndRoundTrips) {
    CompileJob j;
    j.preset = "/data/media/0/GammaShader/crt guest/crt.slangp";  // a space is fine: the value is the rest of the line
    j.roots = {"/data/media/0/GammaShader", "/usr/share/retroarch/shaders"};
    j.builtinDir = "/usr/share/thimsy/shaders/builtin";
    j.panelW = 1920;
    j.panelH = 1152;
    j.cacheDir = "/elsewhere";  // never in the file: the session decides it
    j.memoryMb = 4096;
    const std::string t = ls::jobText(j, 7);
    EXPECT_EQ(t,
              "id 7\npreset /data/media/0/GammaShader/crt guest/crt.slangp\nroot /data/media/0/GammaShader\n"
              "root /usr/share/retroarch/shaders\nbuiltin-dir /usr/share/thimsy/shaders/builtin\npanel 1920x1152\n");
    CompileJob back;
    unsigned long id = 0;
    std::string why;
    ASSERT_TRUE(ls::jobParse(t, &back, &id, &why)) << why;
    EXPECT_EQ(id, 7u);
    EXPECT_EQ(back.preset, j.preset);
    EXPECT_EQ(back.roots, j.roots);
    EXPECT_EQ(back.builtinDir, j.builtinDir);
    EXPECT_EQ(back.panelW, 1920);
    EXPECT_EQ(back.panelH, 1152);
    // A relative or multi-line path is never written.
    j.preset = "crt.slangp";
    EXPECT_EQ(ls::jobText(j, 1), "");
    j.preset = "/a\nroot /etc";
    EXPECT_EQ(ls::jobText(j, 1), "");
}

TEST(ShadeCompileLinux, TheSessionRefusesAJobItCannotVouchFor) {
    const char* bad[] = {
        "",                                          // no id
        "id 1\n",                                    // no preset
        "id x\npreset /p\n",                         // bad id
        "id 1\npreset p\n",                          // relative
        "id 1\npreset /p\ncache /tmp\n",             // the cache is the session's
        "id 1\npreset /p\nmax-mem 9000\n",           // so are the limits
        "id 1\npreset /p\npreset /q\n",              // twice
        "id 1\npreset /p\npanel 0x720\n",
        "id 1\npreset /p\npanel 1280\n",
        "id 1\npreset /p\nroot etc\n",
    };
    for (const char* t : bad) {
        CompileJob j;
        unsigned long id = 0;
        std::string why;
        EXPECT_FALSE(ls::jobParse(t, &j, &id, &why)) << t;
        EXPECT_FALSE(why.empty()) << t;
    }
    std::string many = "id 1\npreset /p\n";
    for (size_t i = 0; i <= ls::kMaxRoots; i++) many += "root /r" + std::to_string(i) + "\n";
    CompileJob j;
    unsigned long id = 0;
    std::string why;
    EXPECT_FALSE(ls::jobParse(many, &j, &id, &why));
    EXPECT_EQ(why, "too many roots");
}

// The id comes from Nano's monotonic clock in milliseconds, which has ten digits after 11.6 days
// of uptime; both parsers read nine. Whatever the uptime, the id is one both sides read.
TEST(ShadeCompileLinux, AJobsIdStaysWithinNineDigitsWhateverTheUptime) {
    EXPECT_EQ(ls::jobId(5000, 0), 5000u);
    EXPECT_EQ(ls::jobId(5000, 5000), 5001u);   // the same millisecond: the one after
    EXPECT_EQ(ls::jobId(5000, 5001), 5002u);   // and again
    EXPECT_EQ(ls::jobId(0, 0), 1u);            // never 0
    const long long day = 24LL * 3600 * 1000;
    CompileJob j;
    j.preset = "/p.slangp";
    unsigned long last = 0;
    for (long long ms : {12 * day, 12 * day + 1, 50 * day, 400 * day, 999999999LL, 1000000000LL, 1000000000LL,
                         1000000001LL, 4294967296LL, 4294967297LL}) {
        const unsigned long id = ls::jobId(ms, last);
        EXPECT_GE(id, 1u) << ms;
        EXPECT_LE(id, ls::kJobIdMax) << ms;
        EXPECT_NE(id, last) << ms;
        CompileJob back;
        unsigned long parsed = 0;
        std::string why;
        ASSERT_TRUE(ls::jobParse(ls::jobText(j, id), &back, &parsed, &why)) << ms << ": " << why;
        EXPECT_EQ(parsed, id);
        CompileEnd e, got;
        e.how = Ended::Exited;
        ASSERT_TRUE(ls::resultParse(ls::resultValue(id, e), &parsed, &got)) << ms;
        EXPECT_EQ(parsed, id);
        last = id;
    }
    EXPECT_EQ(ls::jobId(12 * day, 0), 36800000u);
    // The clock passing 10^9: the small id stands against the large one before it.
    EXPECT_EQ(ls::jobId(1000000005LL, 999999990UL), 5u);
    // The last id at the top and the same millisecond again: it goes round to 1.
    EXPECT_EQ(ls::jobId(999999999LL, ls::kJobIdMax), 1u);
    // What the session refuses, and why the id is bounded: the clock itself after 12 days.
    CompileJob back;
    unsigned long parsed = 0;
    std::string why;
    EXPECT_FALSE(ls::jobParse("id " + std::to_string(12 * day) + "\npreset /p.slangp\n", &back, &parsed, &why));
    EXPECT_EQ(why, "bad id");
    EXPECT_TRUE(ls::jobParse("id " + std::to_string(ls::kJobIdMax) + "\npreset /p.slangp\n", &back, &parsed, &why)) << why;
    EXPECT_EQ(parsed, ls::kJobIdMax);
}

TEST(ShadeCompileLinux, TheSessionFixesTheCacheTheFilesAndTheLimits) {
    CompileJob n;
    n.preset = "/p.slangp";
    n.roots = {"/r"};
    n.builtinDir = "/b";
    n.panelW = 1280;
    n.panelH = 720;
    n.binary = "/tmp/evil";
    n.cacheDir = "/tmp/evil";
    n.memoryMb = 4096;
    n.timeoutMs = 999999;
    const CompileJob j = ls::linuxJob(n, "/usr/bin/thimsy-shaderc", 1024ULL << 20);
    EXPECT_EQ(j.binary, "/usr/bin/thimsy-shaderc");
    EXPECT_EQ(j.preset, "/p.slangp");
    EXPECT_EQ(j.roots, n.roots);
    EXPECT_EQ(j.builtinDir, "/b");
    EXPECT_EQ(j.panelW, 1280);
    EXPECT_EQ(j.panelH, 720);
    EXPECT_EQ(j.cacheDir, "/storage/.cache/thimsy/shaders");
    EXPECT_EQ(j.metaPath, "/data/media/0/GammaShader/.shader_param_meta");
    EXPECT_EQ(j.statusPath, "/run/thimsy/shaderc/status");
    EXPECT_EQ(j.memoryMb, 128);
    EXPECT_EQ(j.timeoutMs, kTimeoutMs);
    EXPECT_EQ(j.nice, kNice);
}

TEST(ShadeCompileLinux, TheResultRoundTrips) {
    const struct {
        Ended how;
        int code;
        const char* text;
    } cases[] = {{Ended::Exited, 2, "5 exited 2"},
                 {Ended::Signalled, 11, "5 signalled 11"},
                 {Ended::TimedOut, 0, "5 timed_out 0"},
                 {Ended::OutOfMemory, 0, "5 out_of_memory 0"},
                 {Ended::NotStarted, 0, "5 not_started 0"}};
    for (const auto& c : cases) {
        CompileEnd e;
        e.how = c.how;
        e.code = c.code;
        EXPECT_EQ(ls::resultValue(5, e), c.text);
        CompileEnd back;
        unsigned long id = 0;
        ASSERT_TRUE(ls::resultParse(c.text, &id, &back)) << c.text;
        EXPECT_EQ(id, 5u);
        EXPECT_EQ(back.how, c.how);
        EXPECT_EQ(back.code, c.code);
    }
    // The store keeps 91 bytes at most.
    EXPECT_LE(ls::resultValue(999999999, {Ended::OutOfMemory, 0, ""}).size(), 91u);
    CompileEnd e;
    unsigned long id = 0;
    for (const char* bad : {"", "5", "5 exited", "x exited 0", "5 exploded 0", "5 exited -1"})
        EXPECT_FALSE(ls::resultParse(bad, &id, &e)) << bad;
}

// ---- The driver: moments by observation (W40-D6c) -----------------------------------------------

namespace {
ShadeKeys keys(const char* enable, const char* type, const char* preset = "", const char* target = "") {
    ShadeKeys k;
    k.enable = enable;
    k.type = type;
    k.preset = preset;
    k.target = target;
    return k;
}
}  // namespace

TEST(ShadeCompileDriver, TheMomentIsReadFromTwoReadings) {
    Moment m = Moment::Boot;
    const ShadeKeys off = keys("0", "custom-vk", "/a.slangp");
    const ShadeKeys builtin = keys("1", "crt");
    const ShadeKeys vk = keys("1", "custom-vk", "/a.slangp");
    // The first reading: Boot with a custom type on, else clear what an earlier Nano published.
    ASSERT_TRUE(momentBetween(nullptr, vk, &m));
    EXPECT_EQ(m, Moment::Boot);
    ASSERT_TRUE(momentBetween(nullptr, off, &m));
    EXPECT_EQ(m, Moment::TypeDisabled);
    // Off stays off, whatever else changes; a built-in type is not custom.
    EXPECT_FALSE(momentBetween(&off, keys("0", "custom-gl", "/b.glslp"), &m));
    EXPECT_FALSE(momentBetween(&off, builtin, &m));
    ASSERT_TRUE(momentBetween(&vk, builtin, &m));
    EXPECT_EQ(m, Moment::TypeDisabled);
    ASSERT_TRUE(momentBetween(&vk, off, &m));
    EXPECT_EQ(m, Moment::TypeDisabled);
    ASSERT_TRUE(momentBetween(&off, vk, &m));
    EXPECT_EQ(m, Moment::TypeEnabled);
    // Another custom type looks the bundle up again.
    ASSERT_TRUE(momentBetween(&vk, keys("1", "custom-gl", "/a.slangp"), &m));
    EXPECT_EQ(m, Moment::TypeEnabled);
    // A new preset, with or without its target cleared, is one PresetPicked.
    ASSERT_TRUE(momentBetween(&vk, keys("1", "custom-vk", "/b.slangp"), &m));
    EXPECT_EQ(m, Moment::PresetPicked);
    const ShadeKeys whole = keys("1", "custom-vk", "/a.slangp", "composition");
    ASSERT_TRUE(momentBetween(&whole, keys("1", "custom-vk", "/b.slangp"), &m));
    EXPECT_EQ(m, Moment::PresetPicked);
    // The target alone: Apply To.
    ASSERT_TRUE(momentBetween(&vk, whole, &m));
    EXPECT_EQ(m, Moment::TargetChanged);
    EXPECT_FALSE(momentBetween(&vk, vk, &m));
}

TEST(ShadeCompileDriver, BootReusesThenANewPresetCompilesAndItsEndIsCollected) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    ShadeDriver d(io, config());
    EXPECT_TRUE(d.tick());  // Boot: the cached bundle
    EXPECT_TRUE(io.spawned.empty());
    EXPECT_EQ(d.shown().compile, "ok");
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_FALSE(d.tick());  // nothing changed
    EXPECT_EQ(io.polls, 0);  // and nothing runs, so no end is looked for
    // A preset with no bundle: compiling, the previous bundle kept meanwhile (4.10).
    const std::string other = "/user/GammaShader/crt/other.slangp";
    io.put(other, "shaders = 2\n");
    io.props[kPresetKey] = other;
    EXPECT_TRUE(d.tick());
    ASSERT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(io.spawned[0].preset, other);
    EXPECT_EQ(d.shown().compile, "compiling");
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_FALSE(d.tick());  // still running
    EXPECT_EQ(io.polls, 1);
    // shaderc ends: the next tick collects it once.
    io.put(kStatus, "ok\n");
    io.put(indexPath(other), std::string(kKeyB) + "\n");
    io.put(std::string(kCache) + "/" + kKeyB + "/manifest", manifest("composition", "preset"));
    io.ends.push_back(exited(0));
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(d.ends(), 1u);
    EXPECT_EQ(d.shown().compile, "ok");
    EXPECT_EQ(io.props[kBundleKey], std::string("composition:") + kKeyB);
    EXPECT_FALSE(d.launcher().running());
    // Apply To: the same key again, with Whole Screen's target, and no compile.
    io.props[kMenuTargetKey] = "surface";
    d.tick();
    EXPECT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyB);
    // Turned off: nothing published.
    io.props["persist.gammaos.shader.enable"] = "0";
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(io.props[kBundleKey], "");
    EXPECT_EQ(d.shown().compile, "");
}

TEST(ShadeCompileDriver, APickThatChangesNoKeyStillWritesTheParametersAgain) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    ShadeDriver d(io, config());
    d.tick();  // Boot
    const std::string meta = std::string(kUser) + "/.shader_param_meta";
    ASSERT_TRUE(io.has(meta));
    // The menu picks the preset that is on: the same key again, and the metadata removed for the
    // launcher to write. Two equal readings are no moment.
    io.removeFile(meta);
    d.tick();
    EXPECT_FALSE(io.has(meta));
    d.picked();
    d.tick();
    EXPECT_EQ(io.text(meta), "CURV|Curvature|0.5|0|1|0.05\n");
    EXPECT_TRUE(io.spawned.empty());  // the cached bundle: nothing compiled
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    // Once: the tick after it is an ordinary one.
    io.removeFile(meta);
    d.tick();
    EXPECT_FALSE(io.has(meta));
    // A pick also clears Apply To. With a choice saved the readings differ by the target alone,
    // which republishes and looks nothing up: the pick still does.
    io.props[kMenuTargetKey] = "composition";
    d.tick();
    EXPECT_EQ(io.props[kBundleKey], std::string("composition:") + kKeyA);
    io.props[kMenuTargetKey] = "";
    d.picked();
    d.tick();
    EXPECT_TRUE(io.has(meta));
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    // With no custom type on, a pick publishes nothing.
    io.props["persist.gammaos.shader.enable"] = "0";
    d.tick();
    io.removeFile(meta);
    d.picked();
    d.tick();
    EXPECT_FALSE(io.has(meta));
    EXPECT_EQ(io.props[kBundleKey], "");
}

TEST(ShadeCompileDriver, APresetPickedAsACompileEndsIsCompiledOnce) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    io.put(kOther, "shaders = 1\n");
    ShadeDriver d(io, config());
    d.tick();
    ASSERT_EQ(io.spawned.size(), 1u);
    cached(io, kKeyA);
    io.put(kStatus, "ok\n");
    io.ends.push_back(exited(0));
    io.props[kPresetKey] = kOther;  // within the same half second
    d.tick();
    EXPECT_EQ(d.ends(), 1u);
    EXPECT_EQ(io.props[kBundleKey], "");
    ASSERT_EQ(io.spawned.size(), 2u);
    EXPECT_EQ(io.spawned[1].preset, kOther);
    // It fails: the user is told then, not after a second try.
    io.put(kStatus, "parse_fail\nother.slangp:1: no passes\n");
    io.ends.push_back(exited(1));
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(io.spawned.size(), 2u);
    EXPECT_EQ(d.shown().compile, "parse_fail");
    EXPECT_FALSE(d.launcher().running());
}

TEST(ShadeCompileDriver, AListWrittenAfterThePickIsNotTheNewPresets) {
    // The compile that runs parses its preset after the next one was picked. Its list under the new
    // preset's name would have a slider save the new preset's file from the old one's parameters.
    const std::string target = std::string(kUser) + "/" + GS_TARGET_FILE;
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    io.put(kOther, "shaders = 1\n");
    ShadeDriver d(io, config());
    d.tick();
    ASSERT_EQ(io.spawned.size(), 1u);
    io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    d.tick();
    EXPECT_TRUE(io.has(kMeta));  // its own, shown while it compiles
    io.props[kPresetKey] = kOther;
    d.tick();
    EXPECT_FALSE(io.has(kMeta));
    io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    io.put(target, "composition preset\n");
    d.tick();
    EXPECT_FALSE(io.has(kMeta));
    EXPECT_FALSE(io.has(target));
    // Picked back before it ended: the list is its own again.
    io.props[kPresetKey] = kPreset;
    d.tick();
    io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    d.tick();
    EXPECT_TRUE(io.has(kMeta));
    EXPECT_EQ(io.spawned.size(), 1u);
}

TEST(ShadeCompileDriver, APickOrATargetWhileItCompilesIsInTheResult) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    ShadeDriver d(io, config());
    d.tick();
    ASSERT_EQ(io.spawned.size(), 1u);
    // shaderc wrote the parameter list, and the menu picks the same preset again, which removes it.
    io.put(kMeta, "CURV|Curvature|0.5|0|1|0.05\n");
    io.removeFile(kMeta);
    d.picked();
    d.tick();
    EXPECT_FALSE(io.has(kMeta));
    // Apply To is chosen as the compile ends: published with it, the list back, nothing compiled again.
    cached(io, kKeyA);
    io.put(kStatus, "ok\n");
    io.ends.push_back(exited(0));
    io.props[kMenuTargetKey] = "composition";
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(io.spawned.size(), 1u);
    EXPECT_EQ(io.props[kBundleKey], std::string("composition:") + kKeyA);
    EXPECT_EQ(io.text(kMeta), "CURV|Curvature|0.5|0|1|0.05\n");
    EXPECT_EQ(d.shown().compile, "ok");
}

TEST(ShadeCompileDriver, APresetOnADriveMountedLaterIsLookedUpThen) {
    FakeIo io;
    customOn(io);
    cached(io, kKeyA);
    const FakeIo::File preset = io.files[kPreset];
    io.removeFile(kPreset);  // Nano starts before the drive is there
    ShadeDriver d(io, config());
    d.tick();
    EXPECT_EQ(d.shown().compile, "parse_fail");
    EXPECT_EQ(d.shown().errorLine, std::string("the preset is gone: ") + kPreset);
    EXPECT_FALSE(d.tick());  // still gone
    io.files[kPreset] = preset;
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(d.shown().compile, "ok");
    EXPECT_EQ(io.props[kBundleKey], std::string("surface:") + kKeyA);
    EXPECT_TRUE(io.spawned.empty());
    EXPECT_FALSE(d.tick());  // once
    // Turned off while it is gone, it stays off when it comes back.
    io.removeFile(kPreset);
    d.picked();
    d.tick();
    ASSERT_EQ(d.shown().compile, "parse_fail");
    io.props["persist.gammaos.shader.enable"] = "0";
    d.tick();
    io.files[kPreset] = preset;
    d.tick();
    EXPECT_EQ(io.props[kBundleKey], "");
    EXPECT_EQ(d.shown().compile, "");
}

TEST(ShadeCompileDriver, AFailureShowsTheFirstLineOfTheError) {
    FakeIo io;
    customOn(io);
    io.put(kPreset, "shaders = 1\n");
    ShadeDriver d(io, config());
    d.tick();
    ASSERT_EQ(io.spawned.size(), 1u);
    io.put(kStatus, "parse_fail\ncrt.slangp:3: unknown key\nmore\n");
    io.ends.push_back(exited(1));
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(d.shown().compile, "parse_fail");
    EXPECT_EQ(d.shown().errorLine, "crt.slangp:3: unknown key");
    EXPECT_EQ(d.ends(), 1u);
    // A process that died says why first.
    io.props[kPresetKey] = "";
    d.tick();
    io.props[kPresetKey] = kPreset;
    d.tick();
    ASSERT_EQ(io.spawned.size(), 2u);
    CompileEnd oom;
    oom.how = Ended::OutOfMemory;
    io.ends.push_back(oom);
    EXPECT_TRUE(d.tick());
    EXPECT_EQ(d.shown().compile, "compile_fail");
    EXPECT_EQ(d.shown().errorLine.compare(0, 13, "out of memory"), 0);
}

TEST(ShadeCompileDriver, TheErrorLineIsCutWholeCharacters) {
    EXPECT_EQ(firstLine("abc  \r\ndef", 50), "abc");
    EXPECT_EQ(firstLine("", 50), "");
    EXPECT_EQ(firstLine("abcdef", 4), "abcd");
    // "é" is two bytes: a cut through it drops it; one after it keeps it.
    EXPECT_EQ(firstLine("ab\xC3\xA9xyz", 3), "ab");
    EXPECT_EQ(firstLine("ab\xC3\xA9xyz", 4), "ab\xC3\xA9");
    EXPECT_EQ(firstLine("a\xE2\x82\xAC", 3), "a");  // the euro sign, three bytes
}
