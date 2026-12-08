// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Test 12.2 (docs/linux/slang-global-shaders.md): thimsy-shaderc over every .slangp of the slang
// shaders the image ships with its RetroArch (OA-75 Q7: RetroArch's own shader folder, as RA-PATCH
// installs it; no second copy), compared with a committed expectation list. Each line of the list
// is "<preset path relative to the corpus>\t<ok|parse_fail|compile_fail>\tes100=<0|1>": the result
// and whether every pass has a GLSL ES 1.00 variant (4.7's coverage figure). A regression shows as a
// changed line.
//
//   THIMSY_SHADERC_CORPUS        the shader folder (the slang-shaders tree of the pinned RetroArch);
//                                the test is skipped without it
//   THIMSY_SHADERC_CORPUS_LIST   the expectation list (default: corpus/expected.tsv next to this file,
//                                from NANO_TEST_FIXTURES's parent or the source tree)
//   THIMSY_SHADERC_CORPUS_WRITE  write the actual list there instead of comparing (to make the list)
//
// The oracle for a new list is librashader's preprocess and reflection over the same commit (12.2):
// what it accepts, shaderc must accept too, or the line carries a reason in corpus/README.md.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>

#include <gtest/gtest.h>

#include "shaderc/Compiler.h"

using namespace thimsy::shaderc;

namespace {

void findPresets(const std::string& dir, const std::string& rel, std::vector<std::string>* out) {
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return;
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        names.push_back(n);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        const std::string path = dir + "/" + n;
        struct stat st;
        if (lstat(path.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) findPresets(path, rel.empty() ? n : rel + "/" + n, out);
        else if (S_ISREG(st.st_mode) && extLower(n) == "slangp") out->push_back(rel.empty() ? n : rel + "/" + n);
    }
}

std::string listPath() {
    if (const char* p = getenv("THIMSY_SHADERC_CORPUS_LIST")) return p;
    if (const char* f = getenv("NANO_TEST_FIXTURES")) return std::string(f) + "/../unit/shaderc/corpus/expected.tsv";
#ifdef THIMSY_SHADERC_TEST_DIR
    return std::string(THIMSY_SHADERC_TEST_DIR) + "/corpus/expected.tsv";
#else
    return "corpus/expected.tsv";
#endif
}

// The list's rows (comment lines start with '#').
std::map<std::string, std::string> readList(const std::string& path, bool* found) {
    std::map<std::string, std::string> rows;
    FILE* f = fopen(path.c_str(), "r");
    *found = f != nullptr;
    if (f == nullptr) return rows;
    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        std::string l = line;
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        const size_t tab = l.find('\t');
        if (tab == std::string::npos) continue;
        rows[l.substr(0, tab)] = l.substr(tab + 1);
    }
    fclose(f);
    return rows;
}

}  // namespace

TEST(ShadercCorpus, MatchesTheCommittedList) {
    const char* corpus = getenv("THIMSY_SHADERC_CORPUS");
    if (corpus == nullptr || corpus[0] == '\0') GTEST_SKIP() << "THIMSY_SHADERC_CORPUS is not set";
    std::vector<std::string> presets;
    findPresets(corpus, "", &presets);
    ASSERT_FALSE(presets.empty()) << "no .slangp under " << corpus;

    static SlangBackend backend;
    DiskFs fs(64u << 20);
    std::map<std::string, std::string> actual;
    int es100 = 0;
    for (const std::string& rel : presets) {
        CompileOptions o;
        o.preset = std::string(corpus) + "/" + rel;
        o.roots = {corpus};
        o.dryRun = true;
        const CompileOutcome out = compilePreset(fs, backend, o);
        char status[32];
        gs_status_format(out.status, 0, 0, status, sizeof(status));
        actual[rel] = std::string(status) + "\tes100=" + (out.everyPassEs100 ? "1" : "0");
        if (out.status == GS_STATUS_OK && out.everyPassEs100) es100++;
    }
    printf("corpus: %zu presets, %d with GLSL ES 1.00 in every pass\n", presets.size(), es100);

    if (const char* w = getenv("THIMSY_SHADERC_CORPUS_WRITE")) {
        FILE* f = fopen(w, "w");
        ASSERT_NE(nullptr, f) << w;
        fprintf(f, "# thimsy-shaderc corpus list (slang-global-shaders.md 12.2): preset\\tresult\\tes100\n");
        for (const auto& kv : actual) fprintf(f, "%s\t%s\n", kv.first.c_str(), kv.second.c_str());
        fclose(f);
        GTEST_SKIP() << "wrote " << w;
    }

    bool found = false;
    const std::string path = listPath();
    const std::map<std::string, std::string> expected = readList(path, &found);
    ASSERT_TRUE(found) << "no list at " << path;
    ASSERT_FALSE(expected.empty()) << path << " has no rows yet: make it with THIMSY_SHADERC_CORPUS_WRITE "
                                   << "and check it against librashader (TODO(SL1))";
    for (const auto& kv : actual) {
        auto it = expected.find(kv.first);
        if (it == expected.end()) {
            ADD_FAILURE() << kv.first << ": not in the list (" << kv.second << ")";
            continue;
        }
        EXPECT_EQ(it->second, kv.second) << kv.first;
    }
    for (const auto& kv : expected)
        if (!actual.count(kv.first)) ADD_FAILURE() << kv.first << ": in the list, not in the corpus";
}
