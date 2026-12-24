// Reads a zip's members for the tests that look into a theme's: the zips this repository ships (one
// disk, no zip64). With zlib alone, so those tests run on every host, not only beside libziparchive.
#pragma once

#include <stdint.h>
#include <zlib.h>

#include <cstddef>
#include <fstream>
#include <string>
#include <vector>

namespace nanotest {

struct ZipEntry {
    std::string name;
    uint16_t method = 0;   // 0 stored, 8 deflated
    uint32_t crc = 0;
    size_t packed = 0, size = 0;
    size_t header = 0;     // where the member's own header is
};

inline uint16_t get16(const std::vector<uint8_t>& v, size_t at) { return (uint16_t)(v[at] | (v[at + 1] << 8)); }
inline uint32_t get32(const std::vector<uint8_t>& v, size_t at) {
    return (uint32_t)get16(v, at) | ((uint32_t)get16(v, at + 2) << 16);
}

// The whole file; empty when it cannot be read.
inline std::vector<uint8_t> readZipFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    std::vector<uint8_t> out((size_t)f.tellg());
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(out.data()), (std::streamsize)out.size())) return {};
    return out;
}

// The zip's directory; empty when it is not a whole zip.
inline std::vector<ZipEntry> zipEntries(const std::vector<uint8_t>& zip) {
    if (zip.size() < 22) return {};
    size_t end = zip.size() - 22;   // the end record; a comment may follow it
    while (end > 0 && get32(zip, end) != 0x06054b50) end--;
    if (get32(zip, end) != 0x06054b50) return {};
    std::vector<ZipEntry> out(get16(zip, end + 10));
    size_t at = get32(zip, end + 16);
    for (ZipEntry& e : out) {
        if (at + 46 > end || get32(zip, at) != 0x02014b50) return {};
        const size_t nameLen = get16(zip, at + 28);
        const size_t next = at + 46 + nameLen + get16(zip, at + 30) + get16(zip, at + 32);
        if (next > end) return {};
        e.method = get16(zip, at + 10);
        e.crc = get32(zip, at + 16);
        e.packed = get32(zip, at + 20);
        e.size = get32(zip, at + 24);
        e.header = get32(zip, at + 42);
        e.name.assign(reinterpret_cast<const char*>(zip.data()) + at + 46, nameLen);
        at = next;
    }
    return out;
}

// One member's bytes; false unless they are the size and have the checksum the directory says.
inline bool zipMember(const std::vector<uint8_t>& zip, const ZipEntry& e, std::vector<uint8_t>* out) {
    if (e.header + 30 > zip.size() || get32(zip, e.header) != 0x04034b50) return false;
    const size_t from = e.header + 30 + get16(zip, e.header + 26) + get16(zip, e.header + 28);
    if (from + e.packed > zip.size()) return false;
    if (e.method == 0) {
        out->assign(zip.begin() + (std::ptrdiff_t)from, zip.begin() + (std::ptrdiff_t)(from + e.packed));
    } else if (e.method == 8) {
        out->resize(e.size + 1);   // never empty: inflate() wants a place to write to
        z_stream zs{};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
        zs.next_in = const_cast<Bytef*>(zip.data() + from);
        zs.avail_in = (uInt)e.packed;
        zs.next_out = out->data();
        zs.avail_out = (uInt)out->size();
        const int r = inflate(&zs, Z_FINISH);
        out->resize(zs.total_out);
        inflateEnd(&zs);
        if (r != Z_STREAM_END) return false;
    } else {
        return false;
    }
    return out->size() == e.size && (uint32_t)crc32(0, out->data(), (uInt)out->size()) == e.crc;
}

}  // namespace nanotest
