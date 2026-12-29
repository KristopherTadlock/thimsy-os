// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Blkid.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>

namespace thimsy {
namespace session {
namespace {

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t le64(const uint8_t* p) { return static_cast<uint64_t>(le32(p)) | (static_cast<uint64_t>(le32(p + 4)) << 32); }

void appendUtf8(std::string* out, uint32_t cp) {
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// UTF-16LE code units (stopping at a NUL) to UTF-8; lone surrogates become U+FFFD.
std::string utf16le(const uint8_t* p, size_t units) {
    std::string out;
    for (size_t i = 0; i < units; ++i) {
        uint32_t u = le16(p + 2 * i);
        if (u == 0) break;
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < units) {
            uint32_t lo = le16(p + 2 * (i + 1));
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                appendUtf8(&out, 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
                ++i;
                continue;
            }
        }
        if (u >= 0xD800 && u <= 0xDFFF) u = 0xFFFD;
        appendUtf8(&out, u);
    }
    return out;
}

// An 8.3 directory-entry label: trailing spaces cut, bytes above 0x7F read as Latin-1.
std::string fatLabel(const uint8_t* p) {
    size_t n = 11;
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == 0)) --n;
    std::string out;
    for (size_t i = 0; i < n; ++i) appendUtf8(&out, p[i]);
    if (out == "NO NAME") out.clear();
    return out;
}

std::string serial4x4(uint32_t s) {
    char buf[16];
    snprintf(buf, sizeof buf, "%04X-%04X", static_cast<unsigned>(s >> 16), static_cast<unsigned>(s & 0xFFFF));
    return buf;
}

bool probeExfat(const Reader& r, FsInfo* fs) {
    uint8_t b[512];
    if (!r(0, b, sizeof b) || memcmp(b + 3, "EXFAT   ", 8) != 0) return false;
    unsigned bpsShift = b[108], spcShift = b[109];
    if (bpsShift < 9 || bpsShift > 12 || spcShift > 25 - bpsShift) return false;
    fs->type = "exfat";
    fs->serial = serial4x4(le32(b + 100));
    fs->dirty = (le16(b + 106) & 0x0002) != 0;
    fs->label.clear();
    uint64_t bps = 1ull << bpsShift;
    uint64_t clusterSize = bps << spcShift;
    uint32_t heap = le32(b + 88);
    uint32_t rootClus = le32(b + 96);
    if (rootClus < 2) return true;
    uint64_t off = heap * bps + (rootClus - 2) * clusterSize;
    size_t len = static_cast<size_t>(std::min<uint64_t>(clusterSize, 4096));
    std::vector<uint8_t> dir(len);
    if (!r(off, dir.data(), len)) return true;
    for (size_t i = 0; i + 32 <= len; i += 32) {
        uint8_t type = dir[i];
        if (type == 0x00) break;
        if (type == 0x83) {
            size_t count = std::min<size_t>(dir[i + 1], 11);
            fs->label = utf16le(&dir[i + 2], count);
            break;
        }
    }
    return true;
}

// BitLocker's boot sector: "-FVE-FS-" where a filesystem has its name (a fixed drive), or a FAT32 one's fields
// with BitLocker's GUID after them (To Go; the second GUID is of a drive encrypted only where it was in use).
bool probeBitlocker(const Reader& r, FsInfo* fs) {
    static const uint8_t kGuid[16] = {0x3b, 0xd6, 0x67, 0x49, 0x29, 0x2e, 0xd8, 0x4a,
                                      0x83, 0x99, 0xf6, 0xa3, 0x39, 0xe3, 0xd0, 0x01};
    static const uint8_t kGuidUsedOnly[16] = {0x3b, 0x4d, 0xa8, 0x92, 0x80, 0xdd, 0x0e, 0x4d,
                                              0x9e, 0x4e, 0xb1, 0xe3, 0x28, 0x4e, 0xae, 0xd8};
    uint8_t b[512];
    if (!r(0, b, sizeof b)) return false;
    const bool fixed = memcmp(b + 3, "-FVE-FS-", 8) == 0;
    const bool toGo = memcmp(b + 3, "MSWIN4.1", 8) == 0 &&
                      (memcmp(b + 424, kGuid, 16) == 0 || memcmp(b + 424, kGuidUsedOnly, 16) == 0);
    if (!fixed && !toGo) return false;
    fs->type = "bitlocker";
    return true;
}

// NTFS, read as fs/ntfs reads it (super.c, layout.h, logfile.c). Every number comes from the drive: each is
// checked before it is used as a place, a length or a count.
struct Ntfs {
    uint32_t clusterSize = 0;
    uint64_t clusters = 0;
    uint64_t mftLcn = 0;
    uint32_t recordSize = 0;
};

// The last two bytes of each 512-byte block are kept in the record's head and a counter stands in their
// place, so that a record written half can be told (multi sector transfer protection).
bool ntfsFixup(std::vector<uint8_t>* rec) {
    const size_t blocks = rec->size() / 512;
    const size_t at = le16(&(*rec)[4]), count = le16(&(*rec)[6]);
    if (blocks == 0 || count != blocks + 1 || at % 2 != 0 || at < 8 || at + 2 * count > 510) return false;
    for (size_t i = 0; i < blocks; ++i) {
        uint8_t* end = &(*rec)[512 * (i + 1) - 2];
        if (memcmp(end, &(*rec)[at], 2) != 0) return false;
        memcpy(end, &(*rec)[at + 2 * (i + 1)], 2);
    }
    return true;
}

// Record n of the MFT. The first four (which also have a mirror) are in its first extent.
bool ntfsRecord(const Reader& r, const Ntfs& v, uint32_t n, std::vector<uint8_t>* rec) {
    rec->assign(v.recordSize, 0);
    if (!r(v.mftLcn * v.clusterSize + static_cast<uint64_t>(n) * v.recordSize, rec->data(), rec->size())) return false;
    if (memcmp(rec->data(), "FILE", 4) != 0 || !ntfsFixup(rec)) return false;
    return (le16(&(*rec)[22]) & 0x0001) != 0;   // in use
}

// The record's attribute of that type without a name, whole; {nullptr, 0} when there is none.
struct NtfsAttr {
    const uint8_t* p = nullptr;
    size_t len = 0;
};
NtfsAttr ntfsAttr(const std::vector<uint8_t>& rec, uint32_t type) {
    size_t at = le16(&rec[20]);
    const size_t used = std::min<size_t>(le32(&rec[24]), rec.size());
    if (at % 8 != 0 || at < 42) return {};
    while (at + 24 <= used) {
        const uint8_t* a = &rec[at];
        const uint32_t t = le32(a), len = le32(a + 4);
        if (t == 0xFFFFFFFFu) break;
        if (len < 24 || len % 8 != 0 || len > used - at) break;
        if (t == type && a[9] == 0) return {a, len};
        at += len;
    }
    return {};
}

// A small attribute's value, which is in the record itself.
bool ntfsValue(const NtfsAttr& a, const uint8_t** value, size_t* len) {
    if (!a.p || a.p[8] != 0) return false;
    const size_t n = le32(a.p + 16), off = le16(a.p + 20);
    if (off < 24 || off > a.len || n > a.len - off) return false;
    *value = a.p + off;
    *len = n;
    return true;
}

// The first want bytes of a file whose data has places of its own (its "runs"), all of it on the drive.
bool ntfsReadHead(const Reader& r, const Ntfs& v, const NtfsAttr& a, size_t want, std::vector<uint8_t>* out) {
    if (!a.p || a.p[8] != 1 || a.len < 64 || le16(a.p + 12) != 0) return false;   // compressed, sparse, encrypted
    if (le64(a.p + 16) != 0) return false;                                       // not from the file's start
    if (le64(a.p + 48) < want || le64(a.p + 56) < want) return false;             // its size; what was written
    size_t at = le16(a.p + 32);
    if (at < 64) return false;
    out->clear();
    uint64_t lcn = 0;
    while (out->size() < want) {
        if (at >= a.len || a.p[at] == 0) return false;
        const size_t nLen = a.p[at] & 0x0F, nOff = a.p[at] >> 4;
        ++at;
        if (nLen == 0 || nLen > 8 || nOff == 0 || nOff > 8 || a.len - at < nLen + nOff) return false;
        uint64_t length = 0, delta = (a.p[at + nLen + nOff - 1] & 0x80) ? ~0ull : 0;
        for (size_t i = nLen; i-- > 0;) length = (length << 8) | a.p[at + i];
        for (size_t i = nOff; i-- > 0;) delta = (delta << 8) | a.p[at + nLen + i];
        at += nLen + nOff;
        lcn += delta;   // from the run before, backwards too
        if (length == 0 || lcn >= v.clusters || length > v.clusters - lcn) return false;
        const uint64_t here = std::min<uint64_t>(length * v.clusterSize, want - out->size());
        const size_t from = out->size();
        out->resize(from + static_cast<size_t>(here));
        if (!r(lcn * v.clusterSize, &(*out)[from], static_cast<size_t>(here))) return false;
    }
    return true;
}

// What one of the journal's two restart pages says. Empty: it was never written since the journal was made
// or emptied (all 0xFF). Unknown: torn, or not understood.
enum class NtfsLog { Empty, Clean, Open, Unknown };
NtfsLog ntfsRestartPage(const std::vector<uint8_t>& log, size_t at, uint32_t pageSize, uint64_t* lsn) {
    const uint8_t* h = &log[at];
    *lsn = 0;
    if (le32(h) == 0xFFFFFFFFu) return NtfsLog::Empty;
    const bool checked = memcmp(h, "CHKD", 4) == 0;
    if (!checked && memcmp(h, "RSTR", 4) != 0) return NtfsLog::Unknown;
    if (le32(h + 16) != pageSize) return NtfsLog::Unknown;
    std::vector<uint8_t> page(log.begin() + static_cast<std::ptrdiff_t>(at),
                              log.begin() + static_cast<std::ptrdiff_t>(at + pageSize));
    if (!(checked && le16(h + 6) == 0) && !ntfsFixup(&page)) return NtfsLog::Unknown;
    const size_t area = le16(&page[24]);
    if (area % 8 != 0 || area < 30 || area > 512 - 48) return NtfsLog::Unknown;
    const uint8_t* a = &page[area];
    *lsn = le64(a);
    // Windows 8 and later keeps version 2.0 while it uses the volume and puts 1.1 back when it is done.
    if (le16(&page[28]) != 1 || le16(&page[26]) != 1) return NtfsLog::Open;
    const bool nobody = le16(a + 12) == 0xFFFF, saysClean = (le16(a + 14) & 0x0002) != 0;
    return nobody || saysClean ? NtfsLog::Clean : NtfsLog::Open;
}

constexpr uint64_t kNtfsLogMax = 256ull << 20;

// Whether the journal has nothing left to do. The newer of the two pages counts. One that is unknown may be
// the newer.
bool ntfsLogClean(const Reader& r, const Ntfs& v) {
    std::vector<uint8_t> rec, log;
    if (!ntfsRecord(r, v, 2, &rec) || ntfsAttr(rec, 0x20).p) return false;   // 0x20: its attributes are elsewhere
    const NtfsAttr data = ntfsAttr(rec, 0x80);
    if (!ntfsReadHead(r, v, data, 8192, &log)) return false;
    // A mount for writing fills all of it. Windows makes it 64 MB at most; one far larger was made by hand or
    // is damaged, and would keep the mount busy for minutes.
    for (size_t size : {40, 48, 56}) {   // the room it has, its size, what was written
        if (le64(data.p + size) > kNtfsLogMax) return false;
    }
    uint32_t pageSize = 4096;
    if (le32(&log[0]) != 0xFFFFFFFFu) {
        pageSize = le32(&log[16]);
        if (pageSize < 4096 || pageSize > 65536 || (pageSize & (pageSize - 1)) != 0) return false;
    }
    if (pageSize != 4096 && !ntfsReadHead(r, v, data, 2 * static_cast<size_t>(pageSize), &log)) return false;
    uint64_t lsn1 = 0, lsn2 = 0;
    const NtfsLog first = ntfsRestartPage(log, 0, pageSize, &lsn1);
    const NtfsLog second = ntfsRestartPage(log, pageSize, pageSize, &lsn2);
    if (first == NtfsLog::Unknown || second == NtfsLog::Unknown) return false;
    if (first == NtfsLog::Empty && second == NtfsLog::Empty) {
        return std::all_of(log.begin(), log.end(), [](uint8_t b) { return b == 0xFF; });
    }
    if (first == NtfsLog::Empty) return second == NtfsLog::Clean;
    if (second == NtfsLog::Empty) return first == NtfsLog::Clean;
    if (lsn1 == lsn2) return first == NtfsLog::Clean && second == NtfsLog::Clean;
    return (lsn1 > lsn2 ? first : second) == NtfsLog::Clean;
}

bool probeNtfs(const Reader& r, FsInfo* fs, bool* named) {
    uint8_t b[512];
    *named = r(0, b, sizeof b) && memcmp(b + 3, "NTFS    ", 8) == 0;
    if (!*named) return false;
    if (b[510] != 0x55 || b[511] != 0xAA) return false;
    const uint32_t bps = le16(b + 11);
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return false;
    // Reserved sectors, FATs, root entries, both sector counts and the FAT's size: FAT's fields, zero here.
    for (int i : {14, 15, 16, 17, 18, 19, 20, 22, 23, 32, 33, 34, 35}) {
        if (b[i] != 0) return false;
    }
    // Sectors per cluster, or from 0xF4 on a power of two below zero.
    const uint32_t spc = b[13] >= 0xF4 ? 1u << (256 - b[13]) : b[13];
    if (spc == 0 || (spc & (spc - 1)) != 0 || static_cast<uint64_t>(spc) * bps > 2 * 1024 * 1024) return false;
    Ntfs v;
    v.clusterSize = spc * bps;
    v.clusters = le64(b + 40) / spc;
    v.mftLcn = le64(b + 48);
    const uint64_t mirrorLcn = le64(b + 56);
    if (v.clusters == 0 || v.clusters >> 32 != 0) return false;
    if (v.mftLcn == 0 || v.mftLcn >= v.clusters || mirrorLcn >= v.clusters) return false;
    // An MFT record's and an index block's size: clusters, or a power of two below zero.
    auto recordBytes = [&v](uint8_t c) -> uint64_t {
        if (c >= 0xE1 && c <= 0xF7) return 1ull << (256 - c);
        if (c == 0 || c > 64 || (c & (c - 1)) != 0) return 0;
        return static_cast<uint64_t>(c) * v.clusterSize;
    };
    const uint64_t record = recordBytes(b[64]), index = recordBytes(b[68]);
    if (record < 512 || record > 4096 || index < bps) return false;   // the driver takes no larger record
    v.recordSize = static_cast<uint32_t>(record);

    fs->type = "ntfs";
    char serial[20];
    snprintf(serial, sizeof serial, "%016llX", static_cast<unsigned long long>(le64(b + 72)));
    fs->serial = serial;
    fs->label.clear();
    fs->dirty = true;   // until all three say otherwise
    std::vector<uint8_t> rec;
    if (!ntfsRecord(r, v, 3, &rec)) return true;   // $Volume
    const uint8_t* value = nullptr;
    size_t len = 0;
    if (ntfsValue(ntfsAttr(rec, 0x60), &value, &len)) fs->label = utf16le(value, std::min<size_t>(len / 2, 128));
    if (!ntfsValue(ntfsAttr(rec, 0x70), &value, &len) || len < 12) return true;
    // VOLUME_MUST_MOUNT_RO_MASK: dirty, the journal's or the volume's format to change, chkdsk at work.
    if ((le16(value + 10) & 0xC027) != 0) return true;
    fs->dirty = !ntfsLogClean(r, v);
    return true;
}

bool probeFat(const Reader& r, FsInfo* fs) {
    uint8_t b[512];
    if (!r(0, b, sizeof b)) return false;
    if (b[510] != 0x55 || b[511] != 0xAA) return false;
    if (b[0] != 0xEB && b[0] != 0xE9) return false;
    uint32_t bps = le16(b + 11);
    uint32_t spc = b[13];
    uint32_t reserved = le16(b + 14);
    uint32_t numFats = b[16];
    uint32_t rootEnt = le16(b + 17);
    uint32_t tot16 = le16(b + 19);
    uint32_t fatSz16 = le16(b + 22);
    uint32_t tot32 = le32(b + 32);
    uint32_t fatSz32 = le32(b + 36);
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return false;
    if (spc == 0 || (spc & (spc - 1)) != 0) return false;
    if (reserved == 0 || numFats == 0 || numFats > 2) return false;
    uint32_t fatSz = fatSz16 ? fatSz16 : fatSz32;
    uint32_t total = tot16 ? tot16 : tot32;
    if (fatSz == 0 || total == 0) return false;
    uint32_t rootDirSectors = (rootEnt * 32 + bps - 1) / bps;
    uint64_t meta = reserved + static_cast<uint64_t>(numFats) * fatSz + rootDirSectors;
    if (meta >= total) return false;
    uint64_t clusters = (total - meta) / spc;
    bool fat32 = fatSz16 == 0;
    bool fat12 = !fat32 && clusters < 4085;

    const uint8_t* ext = fat32 ? b + 64 : b + 36;  // drive number, state, signature, serial, label
    fs->type = "vfat";
    fs->serial.clear();
    fs->label.clear();
    if (ext[2] == 0x29 || ext[2] == 0x28) fs->serial = serial4x4(le32(ext + 3));
    if (ext[2] == 0x29) fs->label = fatLabel(ext + 7);
    fs->dirty = (ext[1] & 0x01) != 0;

    // FAT[1]'s clean-shutdown bit, as dosfstools reads it.
    uint64_t fatOff = static_cast<uint64_t>(reserved) * bps;
    uint8_t f[8];
    if (!fat12 && r(fatOff, f, sizeof f)) {
        if (fat32) {
            if ((le32(f + 4) & 0x08000000u) == 0) fs->dirty = true;
        } else if ((le16(f + 2) & 0x8000u) == 0) {
            fs->dirty = true;
        }
    }

    // The root directory's volume-label entry wins over the boot sector's, as in util-linux.
    uint64_t dirOff = 0;
    size_t dirLen = 0;
    if (fat32) {
        uint32_t rootClus = le32(b + 44);
        if (rootClus >= 2) {
            uint64_t data = (reserved + static_cast<uint64_t>(numFats) * fatSz32) * bps;
            dirOff = data + static_cast<uint64_t>(rootClus - 2) * spc * bps;
            dirLen = static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(spc) * bps, 16384));
        }
    } else {
        dirOff = (reserved + static_cast<uint64_t>(numFats) * fatSz16) * bps;
        dirLen = std::min<size_t>(rootEnt * 32u, 16384);
    }
    if (dirLen >= 32) {
        std::vector<uint8_t> dir(dirLen);
        if (r(dirOff, dir.data(), dirLen)) {
            for (size_t i = 0; i + 32 <= dirLen; i += 32) {
                const uint8_t* e = &dir[i];
                if (e[0] == 0x00) break;
                if (e[0] == 0xE5) continue;
                uint8_t attr = e[11];
                if (attr == 0x0F) continue;  // a long-name entry
                if ((attr & 0x08) && !(attr & 0x10)) {
                    uint8_t name[11];
                    memcpy(name, e, 11);
                    if (name[0] == 0x05) name[0] = 0xE5;
                    fs->label = fatLabel(name);
                    break;
                }
            }
        }
    }
    return true;
}

bool probeExt(const Reader& r, FsInfo* fs) {
    uint8_t sb[256];
    if (!r(1024, sb, sizeof sb)) return false;
    if (le16(sb + 56) != 0xEF53) return false;
    fs->type = "ext4";
    // ext's UUID is stored big-endian (RFC 4122 order), unlike GPT's mixed-endian GUIDs.
    char buf[40];
    const uint8_t* u = sb + 104;
    snprintf(buf, sizeof buf, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", u[0], u[1], u[2],
             u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    fs->serial = buf;
    size_t n = 0;
    while (n < 16 && sb[120 + n]) ++n;
    fs->label.assign(reinterpret_cast<const char*>(sb + 120), n);
    fs->dirty = (le16(sb + 58) & 0x0001) == 0;
    return true;
}

// The GPT whose header is at sector lba, both CRCs checked. False (with *why) when there is none.
bool readGpt(const Reader& r, uint32_t sectorSize, uint64_t lba, PartTable* out, const char** why) {
    auto fail = [why](const char* w) {
        *why = w;
        return false;
    };
    std::vector<uint8_t> hdr(sectorSize);
    if (!r(lba * sectorSize, hdr.data(), sectorSize) || memcmp(hdr.data(), "EFI PART", 8) != 0) {
        return fail("a protective MBR without a readable GPT");
    }
    uint32_t hsize = le32(&hdr[12]);
    if (hsize < 92 || hsize > sectorSize) return fail("GPT header size");
    uint32_t want = le32(&hdr[16]);
    std::vector<uint8_t> h(hdr.begin(), hdr.begin() + hsize);
    memset(&h[16], 0, 4);
    if (crc32(h.data(), h.size()) != want) return fail("GPT header CRC");
    uint64_t entLba = le64(&hdr[72]);
    uint32_t count = le32(&hdr[80]);
    uint32_t esize = le32(&hdr[84]);
    uint32_t ecrc = le32(&hdr[88]);
    if (count == 0 || count > 1024 || esize < 128 || esize > 4096 || esize % 8 != 0) return fail("GPT entry array");
    std::vector<uint8_t> arr(static_cast<size_t>(count) * esize);
    if (!r(entLba * sectorSize, arr.data(), arr.size())) return fail("GPT entry array unreadable");
    if (crc32(arr.data(), arr.size()) != ecrc) return fail("GPT entry array CRC");
    out->scheme = "gpt";
    static const uint8_t kZero[16] = {0};
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* e = &arr[static_cast<size_t>(i) * esize];
        if (memcmp(e, kZero, 16) == 0) continue;
        PartEntry pe;
        pe.index = static_cast<int>(i + 1);
        pe.type = guidToString(e, true);
        pe.partUuid = guidToString(e + 16, false);
        pe.firstLba = le64(e + 32);
        pe.lastLba = le64(e + 40);
        pe.name = utf16le(e + 56, 36);
        out->entries.push_back(pe);
    }
    return true;
}

Reader fileReader(int fd) {
    return [fd](uint64_t off, void* buf, size_t len) {
        size_t done = 0;
        while (done < len) {
            ssize_t n = pread(fd, static_cast<char*>(buf) + done, len - done, static_cast<off_t>(off + done));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            done += static_cast<size_t>(n);
        }
        return true;
    };
}

}  // namespace

uint32_t crc32(const void* data, size_t len, uint32_t crc) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

std::string guidToString(const uint8_t* b, bool upper) {
    char buf[40];
    const char* fmt = upper ? "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X"
                            : "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x";
    snprintf(buf, sizeof buf, fmt, b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12],
             b[13], b[14], b[15]);
    return buf;
}

const PartEntry* PartTable::entry(int index) const {
    for (const PartEntry& e : entries) {
        if (e.index == index) return &e;
    }
    return nullptr;
}

bool readPartTable(const Reader& r, uint32_t sectorSize, PartTable* out, std::string* err, uint64_t diskBytes) {
    auto fail = [err](const char* why) {
        if (err) *err = why;
        return false;
    };
    *out = PartTable();
    if (sectorSize < 512 || sectorSize > 4096) return fail("bad sector size");
    const char* why = "no GPT";
    uint8_t mbr[512];
    const bool sector0 = r(0, mbr, sizeof mbr);
    if (!sector0 || mbr[510] != 0x55 || mbr[511] != 0xAA) {
        if (readGpt(r, sectorSize, 1, out, &why)) return true;
        return fail(sector0 ? "no partition table" : "unreadable");
    }
    bool ordinary = true, protective = false;
    for (int i = 0; i < 4; ++i) {
        const uint8_t* e = mbr + 446 + 16 * i;
        if (e[0] != 0x00 && e[0] != 0x80) ordinary = false;
        if (e[4] == 0xEE) protective = true;
    }
    if (protective) {
        if (readGpt(r, sectorSize, 1, out, &why)) return true;
        const uint64_t sectors = diskBytes / sectorSize;
        const char* backupWhy = why;   // not said: the primary's fault is the one to know
        if (sectors > 2 && readGpt(r, sectorSize, sectors - 1, out, &backupWhy)) return true;
        return fail(why);
    }
    if (!ordinary) return fail("not an MBR");
    out->scheme = "mbr";
    for (int i = 0; i < 4; ++i) {
        const uint8_t* e = mbr + 446 + 16 * i;
        // Type 00 with a length is a partition to the kernel too: an installer's ISO written to a stick has one.
        if (e[4] == 0 && le32(e + 12) == 0) continue;
        PartEntry pe;
        pe.index = i + 1;
        char t[4];
        snprintf(t, sizeof t, "%02x", e[4]);
        pe.type = t;
        pe.firstLba = le32(e + 8);
        pe.lastLba = pe.firstLba + le32(e + 12) - 1;
        // Some cameras write an entry past the card's end; the kernel cuts the partition there.
        const uint64_t lbas = diskBytes / sectorSize;
        if (lbas > pe.firstLba) pe.lastLba = std::min(pe.lastLba, lbas - 1);
        out->entries.push_back(pe);
    }
    return true;
}

bool partitionIsWhereListed(const PartTable& table, int partn, uint64_t startSector, uint64_t sectors,
                            uint32_t sectorSize, const std::string& partUuid) {
    const uint64_t perLba = sectorSize / 512;
    if (const PartEntry* e = table.entry(partn)) {
        if (startSector == 0) return true;
        if (e->firstLba * perLba != startSector) return false;
        // On a GPT card the kernel has read the same entry.
        return table.scheme != "mbr" || sectors == 0 || (e->lastLba + 1) * perLba == startSector + sectors;
    }
    if (table.scheme != "mbr" || partn < 5) return false;
    // The kernel gives a GPT's partition a GUID (36 characters) and an MBR's "xxxxxxxx-nn". The four primary
    // entries need no such look: an old partition with today's very start and length is today's.
    if (partUuid.size() == 36) return false;
    for (const PartEntry& e : table.entries) {
        if (e.type != "05" && e.type != "0f" && e.type != "85") continue;
        if (startSector == 0) return true;
        const uint64_t end = startSector + std::max<uint64_t>(sectors, 1);
        if (startSector > e.firstLba * perLba && end <= (e.lastLba + 1) * perLba) return true;
    }
    return false;
}

bool readPartTableFile(const std::string& node, uint32_t sectorSize, PartTable* out, std::string* err) {
    int fd = open(node.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err) *err = std::string("open: ") + strerror(errno);
        *out = PartTable();
        out->unread = true;
        return false;
    }
    const off_t size = lseek(fd, 0, SEEK_END);   // a block device's too
    const uint64_t bytes = size > 0 ? static_cast<uint64_t>(size) : 0;
    const Reader read = fileReader(fd);
    // A read past the card's end is a table that says so; any other that fails is the card's fault.
    bool unread = bytes == 0;
    const Reader noting = [&read, &unread, bytes](uint64_t off, void* buf, size_t len) {
        if (read(off, buf, len)) return true;
        if (off <= bytes && len <= bytes - off) unread = true;
        return false;
    };
    bool ok = readPartTable(noting, sectorSize, out, err, bytes);
    out->unread = !ok && unread;
    close(fd);
    return ok;
}

bool probeFs(const Reader& r, FsInfo* fs) {
    *fs = FsInfo();
    if (probeBitlocker(r, fs)) return true;
    if (probeExfat(r, fs)) return true;
    *fs = FsInfo();
    bool named = false;
    if (probeNtfs(r, fs, &named)) return true;
    // It calls itself NTFS and is a broken one: what an older filesystem left further in is not looked for.
    if (named) return false;
    *fs = FsInfo();
    if (probeFat(r, fs)) return true;
    *fs = FsInfo();
    if (probeExt(r, fs)) return true;
    *fs = FsInfo();
    return false;
}

bool probeFsFile(const std::string& node, FsInfo* fs) {
    int fd = open(node.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        *fs = FsInfo();
        return false;
    }
    bool ok = probeFs(fileReader(fd), fs);
    close(fd);
    return ok;
}

bool windowsHibernated(const std::string& root) {
    const int fd = open((root + "/hiberfil.sys").c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    std::vector<uint8_t> head(4096);
    bool asleep = false;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        asleep = st.st_size < static_cast<off_t>(head.size()) || !fileReader(fd)(0, head.data(), head.size()) ||
                 std::any_of(head.begin(), head.end(), [](uint8_t b) { return b != 0; });
    }
    close(fd);
    return asleep;
}

DeviceHold deviceHold(const std::string& node) {
    int fd = open(node.c_str(), O_RDONLY | O_EXCL | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        close(fd);
        return DeviceHold::Free;
    }
    switch (errno) {
        case EBUSY: return DeviceHold::Held;
        case ENOENT:
        case ENXIO:
        case ENODEV:
        case ENOMEDIUM: return DeviceHold::Free;
        default: return DeviceHold::Unknown;
    }
}

}  // namespace session
}  // namespace thimsy
