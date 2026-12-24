/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// A driver for a libFuzzer target without libFuzzer (the host suite builds with g++, which has none;
// the catch-up's ARCHIVE package, docs/linux/DECISIONS.md CU-ARCHIVE-4). It feeds
// LLVMFuzzerTestOneInput every corpus file named (a folder: each regular file in it), a few zips made
// here (the checked-in corpus is all 7z), and then -runs=N mutations of each input from a fixed seed:
// bit flips, byte overwrites with boundary values, truncations, cut-outs, repeated chunks and
// splices with another input. No coverage guidance: it is a smoke run under ASan and UBSan, which
// abort the program on the first fault. Android's coverage-guided runs stay Soong's
// (gammaos_nano_archive_fuzzer).
//
//   nano_archive_fuzz [-runs=N] [-seed=S] [-max_total_time=SECONDS] CORPUS...
//
// The last line is "archive fuzz replay: <inputs> inputs, <runs> runs, no crash".

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <zlib.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

namespace {

using Bytes = std::vector<uint8_t>;

// xorshift64*: the same mutations for the same seed, on every machine.
struct Rng {
    uint64_t s;
    uint64_t next() {
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        return s * 2685821657736338717ull;
    }
    size_t below(size_t n) { return n == 0 ? 0 : static_cast<size_t>(next() % n); }
};

bool readFile(const std::string& path, Bytes* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (f == nullptr) return false;
    out->clear();
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out->insert(out->end(), buf, buf + n);
    const bool ok = ferror(f) == 0;
    fclose(f);
    return ok;
}

// The regular files of a corpus argument: the file itself, or a folder's files in name order.
void collect(const std::string& path, std::vector<std::string>* out) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        fprintf(stderr, "archive fuzz replay: %s: %s\n", path.c_str(), strerror(errno));
        return;
    }
    if (S_ISREG(st.st_mode)) {
        out->push_back(path);
        return;
    }
    if (!S_ISDIR(st.st_mode)) return;
    std::vector<std::string> names;
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            names.push_back(e->d_name);
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        const std::string p = path + "/" + n;
        if (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) out->push_back(p);
    }
}

void put16(Bytes& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>(v >> 8));
}
void put32(Bytes& b, uint32_t v) {
    put16(b, static_cast<uint16_t>(v & 0xFFFF));
    put16(b, static_cast<uint16_t>(v >> 16));
}

struct ZipFile {
    std::string name;
    std::string data;
    uint32_t mode;   // unix mode for the external attributes (0: none)
};

// A stored (uncompressed) zip with UTF-8 names: local headers, the central directory and its end.
Bytes storedZip(const std::vector<ZipFile>& files) {
    Bytes out;
    Bytes central;
    for (const ZipFile& f : files) {
        const uint32_t offset = static_cast<uint32_t>(out.size());
        const uint32_t crc = static_cast<uint32_t>(
            crc32(0L, reinterpret_cast<const Bytef*>(f.data.data()), static_cast<uInt>(f.data.size())));
        const uint32_t size = static_cast<uint32_t>(f.data.size());
        put32(out, 0x04034b50);
        put16(out, 20);       // version needed
        put16(out, 0x0800);   // flags: UTF-8 names
        put16(out, 0);        // method: stored
        put16(out, 0);        // time
        put16(out, 0x21);     // date: 1980-01-01
        put32(out, crc);
        put32(out, size);
        put32(out, size);
        put16(out, static_cast<uint16_t>(f.name.size()));
        put16(out, 0);
        out.insert(out.end(), f.name.begin(), f.name.end());
        out.insert(out.end(), f.data.begin(), f.data.end());

        put32(central, 0x02014b50);
        put16(central, static_cast<uint16_t>(f.mode != 0 ? (3 << 8) | 20 : 20));   // made by: unix if a mode
        put16(central, 20);
        put16(central, 0x0800);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0x21);
        put32(central, crc);
        put32(central, size);
        put32(central, size);
        put16(central, static_cast<uint16_t>(f.name.size()));
        put16(central, 0);    // extra
        put16(central, 0);    // comment
        put16(central, 0);    // disk
        put16(central, 0);    // internal attributes
        put32(central, f.mode << 16);
        put32(central, offset);
        central.insert(central.end(), f.name.begin(), f.name.end());
    }
    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    out.insert(out.end(), central.begin(), central.end());
    put32(out, 0x06054b50);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<uint16_t>(files.size()));
    put16(out, static_cast<uint16_t>(files.size()));
    put32(out, static_cast<uint32_t>(central.size()));
    put32(out, cdOffset);
    put16(out, 0);
    return out;
}

// `zip` (storedZip's) with its files' list said to have no bytes, in the old end record or in a zip64 one:
// opening it ended Nano in libziparchive (NanoZipCheck.h; found by this program's mutations).
Bytes withoutList(Bytes zip, bool zip64) {
    Bytes end(zip.end() - 22, zip.end());
    std::fill(end.begin() + 12, end.begin() + 20, uint8_t{0});   // the list's size and place
    if (zip64) {
        zip.resize(zip.size() - end.size());
        const uint32_t at = static_cast<uint32_t>(zip.size());
        put32(zip, 0x06064b50);
        put32(zip, 44);       // this record's size after this field, 64 bits
        put32(zip, 0);
        put16(zip, 45);       // made by, version needed
        put16(zip, 45);
        put32(zip, 0);        // disks
        put32(zip, 0);
        for (int i = 0; i < 2; ++i) {   // files on this disk, files
            put32(zip, 1);
            put32(zip, 0);
        }
        for (int i = 0; i < 4; ++i) put32(zip, 0);   // the list's size and place
        put32(zip, 0x07064b50);
        put32(zip, 0);
        put32(zip, at);
        put32(zip, 0);
        put32(zip, 1);        // disks
        std::fill(end.begin() + 8, end.begin() + 12, uint8_t{0xFF});   // both counts: look in the zip64 record
        zip.insert(zip.end(), end.begin(), end.end());
        return zip;
    }
    std::copy(end.begin(), end.end(), zip.end() - 22);
    return zip;
}

// Zips the checked-in corpus lacks (it is all 7z): files and a folder, an empty one, a hostile name
// and a link, so the mutations start from the zip reader's paths too; and the two that ended Nano.
std::vector<Bytes> builtInZips() {
    std::vector<Bytes> out;
    out.push_back(storedZip({{"a.txt", "hello", 0100644}, {"dir/", "", 040755}, {"dir/b.bin", std::string(300, 'x'), 0100644}}));
    out.push_back(storedZip({}));
    out.push_back(storedZip({{"../up.txt", "no", 0100644}, {"link", "a.txt", 0120777}, {"ok", "", 0100644}}));
    const Bytes one = storedZip({{"a.txt", "hello", 0100644}});
    out.push_back(withoutList(one, false));
    out.push_back(withoutList(one, true));
    return out;
}

const uint8_t kBoundary[] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF};

Bytes mutate(const Bytes& in, const std::vector<Bytes>& all, Rng& r) {
    Bytes b = in;
    const int steps = 1 + static_cast<int>(r.below(4));
    for (int i = 0; i < steps; ++i) {
        switch (r.below(6)) {
        case 0:   // flip a bit
            if (!b.empty()) b[r.below(b.size())] ^= static_cast<uint8_t>(1u << r.below(8));
            break;
        case 1:   // a boundary value; four in a row reach a 32-bit size or offset
            if (!b.empty()) {
                const size_t at = r.below(b.size());
                const size_t n = std::min<size_t>(1 + r.below(4), b.size() - at);
                const uint8_t v = kBoundary[r.below(sizeof kBoundary)];
                for (size_t k = 0; k < n; ++k) b[at + k] = v;
            }
            break;
        case 2:   // truncate
            b.resize(r.below(b.size() + 1));
            break;
        case 3:   // cut a piece out
            if (!b.empty()) {
                const size_t at = r.below(b.size());
                const size_t n = std::min<size_t>(1 + r.below(64), b.size() - at);
                b.erase(b.begin() + static_cast<long>(at), b.begin() + static_cast<long>(at + n));
            }
            break;
        case 4:   // repeat a piece
            if (!b.empty() && b.size() < (1u << 20)) {
                const size_t at = r.below(b.size());
                const size_t n = std::min<size_t>(1 + r.below(64), b.size() - at);
                const Bytes piece(b.begin() + static_cast<long>(at), b.begin() + static_cast<long>(at + n));
                b.insert(b.begin() + static_cast<long>(r.below(b.size() + 1)), piece.begin(), piece.end());
            }
            break;
        default:   // splice: this input's head, another's tail
            if (!all.empty()) {
                const Bytes& other = all[r.below(all.size())];
                const size_t head = r.below(b.size() + 1);
                const size_t tail = r.below(other.size() + 1);
                b.resize(head);
                b.insert(b.end(), other.begin() + static_cast<long>(tail), other.end());
            }
            break;
        }
    }
    return b;
}

bool startsWith(const char* s, const char* prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

}  // namespace

int main(int argc, char** argv) {
    long runs = 1000;
    uint64_t seed = 0x5EED5EED5EEDull;
    long maxSeconds = 0;   // 0: no limit
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (startsWith(a, "-runs=")) {
            runs = strtol(a + 6, nullptr, 10);
        } else if (startsWith(a, "-seed=")) {
            seed = strtoull(a + 6, nullptr, 0);
        } else if (startsWith(a, "-max_total_time=")) {
            maxSeconds = strtol(a + 16, nullptr, 10);
        } else if (a[0] == '-') {
            fprintf(stderr, "archive fuzz replay: unknown option %s\n", a);
            return 2;
        } else {
            collect(a, &files);
        }
    }
    if (runs < 0) runs = 0;
    if (seed == 0) seed = 1;   // xorshift stays at 0 for ever

    std::vector<Bytes> inputs;
    for (const std::string& f : files) {
        Bytes b;
        if (readFile(f, &b)) inputs.push_back(std::move(b));
        else fprintf(stderr, "archive fuzz replay: cannot read %s\n", f.c_str());
    }
    for (Bytes& z : builtInZips()) inputs.push_back(std::move(z));

    const time_t start = time(nullptr);
    long total = 0;
    for (const Bytes& in : inputs) {
        LLVMFuzzerTestOneInput(in.data(), in.size());
        ++total;
    }
    Rng rng{seed};
    bool outOfTime = false;
    for (long n = 0; n < runs && !outOfTime; ++n) {
        for (const Bytes& in : inputs) {
            const Bytes m = mutate(in, inputs, rng);
            LLVMFuzzerTestOneInput(m.data(), m.size());
            ++total;
            if (maxSeconds > 0 && time(nullptr) - start >= maxSeconds) {
                outOfTime = true;
                break;
            }
        }
    }
    printf("archive fuzz replay: %zu inputs, %ld runs%s, no crash\n", inputs.size(), total,
           outOfTime ? " (stopped at the time limit)" : "");
    return 0;
}
