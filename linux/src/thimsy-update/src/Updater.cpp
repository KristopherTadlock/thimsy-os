// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Updater.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <sstream>

#include "Disk.h"
#include "Hash.h"

namespace thimsy {
namespace update {

const char* const kRegions[3] = {"uboot", "boot", "root"};

namespace {

const char* const kNextNames[3] = {"uboot_next", "boot_next", "root_next"};
const size_t kNextEntries[3] = {kUbootNextEntry, kBootNextEntry, kRootNextEntry};
const uint32_t kRegionFlags[3] = {kFlagUboot, kFlagBoot, kFlagRoot};

Outcome failed(const std::string& reason, const std::string& detail, const std::string& version = "") {
    Outcome o;
    o.ok = false;
    o.reason = reason;
    o.detail = detail;
    o.version = version;
    return o;
}

Outcome done(const std::string& reason, const std::string& detail, const std::string& version = "") {
    Outcome o;
    o.ok = true;
    o.reason = reason;
    o.detail = detail;
    o.version = version;
    return o;
}

std::string readSmall(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && out.size() < 65536) out.append(buf, n);
    fclose(f);
    return out;
}

std::string firstLine(const std::string& s) {
    std::string l = s.substr(0, s.find('\n'));
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    return l;
}

void say(const Options& o, const std::string& line) {
    if (o.log) o.log(line);
}

void report(const Options& o, const std::string& state, int pct) {
    if (o.progress) o.progress(state, pct);
}

// /run/thimsy/bootdisk (S00base, lib.sh's thimsy_save_bootdisk): KEY=VALUE lines.
std::map<std::string, std::string> bootdisk(const Options& o) {
    std::map<std::string, std::string> kv;
    std::istringstream in(readSmall(o.root + "/run/thimsy/bootdisk"));
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = firstLine(line.substr(eq + 1));
    }
    return kv;
}

bool safeName(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

// The whole-disk node, refusing an eMMC boot (the SD-only principle: Thimsy never writes internal
// storage) and a boot disk S00base did not find.
Outcome diskPath(const Options& o, std::string* path) {
    if (!o.disk.empty()) {
        *path = o.disk;
        return done("", "");
    }
    std::map<std::string, std::string> kv = bootdisk(o);
    if (kv["BOOT_EMMC"] == "1") return failed("emmc", "this system runs from internal storage, which Thimsy never writes");
    if (!safeName(kv["BOOT_DISK"])) return failed("nodisk", "no boot disk in /run/thimsy/bootdisk");
    *path = o.root + "/dev/" + kv["BOOT_DISK"];
    return done("", "");
}

// Where the running root starts, in 512-byte sectors (sysfs's unit); false when unknown.
bool runningRootStart(const Options& o, uint64_t* start) {
    std::map<std::string, std::string> kv = bootdisk(o);
    const std::string part = kv["ROOT_PART"];
    if (!safeName(part)) return false;
    const std::string text = firstLine(readSmall(o.root + "/sys/class/block/" + part + "/start"));
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const unsigned long long v = strtoull(text.c_str(), &end, 10);
    if (errno || !end || *end) return false;
    *start = v;
    return true;
}

std::string bootId(const Options& o) {
    return firstLine(readSmall(o.root + "/proc/sys/kernel/random/boot_id"));
}

bool readRecord(const Disk& d, Record* r, std::string* err) {
    std::vector<uint8_t> sec(kRecordBytes);
    if (!d.read(kRecordOffset, sec.data(), sec.size(), err)) return false;
    if (!Record::decode(sec.data(), sec.size(), r)) *r = Record();
    return true;
}

bool writeRecord(Disk& d, const Record& r, std::string* err) {
    const std::vector<uint8_t> sec = r.encode();
    return d.write(kRecordOffset, sec.data(), sec.size(), err) && d.flush(err);
}

// A random (version 4) GUID for a new entry.
Guid randomGuid() {
    uint8_t b[16] = {};
    const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        size_t got = 0;
        while (got < sizeof b) {
            const ssize_t n = read(fd, b + got, sizeof b - got);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            got += (size_t)n;
        }
        close(fd);
    }
    b[6] = (uint8_t)((b[6] & 0x0f) | 0x40);
    b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);
    static const char kHex[] = "0123456789ABCDEF";
    std::string t;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) t.push_back('-');
        t.push_back(kHex[b[i] >> 4]);
        t.push_back(kHex[b[i] & 0xf]);
    }
    Guid g{};
    guidFromText(t, &g);
    return g;
}

// The SHA-256 of len bytes of the disk from offset.
bool hashDisk(const Disk& d, uint64_t offset, uint64_t len, size_t chunk, std::string* hex,
              const std::function<void(uint64_t)>& step, std::string* err) {
    Sha256 sha;
    std::vector<uint8_t> buf(chunk);
    uint64_t doneBytes = 0;
    while (doneBytes < len) {
        const size_t n = (size_t)std::min<uint64_t>(chunk, len - doneBytes);
        if (!d.read(offset + doneBytes, buf.data(), n, err)) return false;
        sha.update(buf.data(), n);
        doneBytes += n;
        if (step) step(n);
    }
    *hex = sha.hex();
    return true;
}

bool hasOurName(const GptEntry& e, size_t i) { return e.used() && e.name == kNextNames[i]; }

// Entries 7 to 9 may be used only by an earlier apply.
bool nextEntriesFree(const Gpt& g, std::string* err) {
    if (g.count() < kRootNextEntry) {
        if (err) *err = "layout: the GPT has fewer than 9 entries";
        return false;
    }
    for (size_t i = 0; i < 3; i++) {
        const GptEntry& e = g.entry(kNextEntries[i]);
        if (e.used() && !hasOurName(e, i)) {
            if (err) *err = "layout: entry " + std::to_string(kNextEntries[i]) + " is in use (" + e.name + ")";
            return false;
        }
    }
    return true;
}

bool anyNextEntry(const Gpt& g) {
    if (g.count() < kRootNextEntry) return false;
    for (size_t i = 0; i < 3; i++) {
        if (hasOurName(g.entry(kNextEntries[i]), i)) return true;
    }
    return false;
}

void clearNextEntries(Gpt& g) {
    for (size_t i = 0; i < 3; i++) {
        if (g.count() >= kNextEntries[i] && hasOurName(g.entry(kNextEntries[i]), i)) {
            g.entry(kNextEntries[i]) = GptEntry();
        }
    }
}

// The table as it is now, read again just before it is changed and written back whole. D60firstboot
// writes it too (the games entry made, then typed basic data once it has its filesystem): an older
// copy written over that would undo it, and D60firstboot formats a games entry that is not typed
// basic data. False when an entry the update rests on (1 to 3, 7 to 9) is no longer what *gpt says.
bool rereadTable(const Disk& d, Gpt* gpt, std::string* err) {
    Gpt now;
    if (!now.load(d, err)) return false;
    bool same = now.count() == gpt->count();
    for (size_t n = 1; same && n <= kRootNextEntry; n++) {
        if (n > 3 && n < kUbootNextEntry) continue;
        const GptEntry& a = gpt->entry(n);
        const GptEntry& b = now.entry(n);
        if (!a.used() && !b.used()) continue;
        same = a.type == b.type && a.firstLba == b.firstLba && a.lastLba == b.lastLba && a.name == b.name;
    }
    if (!same) {
        *err = "layout: the system's entries changed meanwhile";
        return false;
    }
    *gpt = now;
    return true;
}

// Copies the new U-Boot over the running one. A copy left unfinished is a card that does not start,
// so the source is read whole before the first write, only what differs is written (nothing, when a
// power cut came after an earlier copy), and what does not read back right from the card is written
// again, three times at most.
bool copyUboot(Disk& disk, uint64_t from, uint64_t to, uint64_t bytes, size_t chunk, std::string* err) {
    std::vector<uint8_t> want((size_t)bytes), have(chunk);
    // False: what is read may be the kernel's copy of a write the card never got, here at first one
    // of an earlier commit in this boot that was cut short.
    bool flushed = disk.flush(err);
    if (!disk.read(from, want.data(), want.size(), err)) return false;
    for (int pass = 0; pass <= 3; pass++) {
        bool same = true;
        for (uint64_t off = 0; off < bytes; off += chunk) {
            const size_t n = (size_t)std::min<uint64_t>(chunk, bytes - off);
            if (flushed && disk.read(to + off, have.data(), n, err) && memcmp(have.data(), want.data() + off, n) == 0) {
                continue;
            }
            same = false;
            if (pass < 3) (void)disk.write(to + off, want.data() + off, n, err);
        }
        if (same) return true;
        if (pass < 3) flushed = disk.flush(err);
    }
    return false;
}

uint64_t toSysfs(uint64_t lba, uint32_t ss) { return lba * (ss / 512); }

}  // namespace

bool bootedTrial(const std::string& cmdline) {
    std::istringstream in(cmdline);
    std::string word;
    while (in >> word) {
        if (word == "thimsy.slot=next") return true;
    }
    return false;
}

bool computeSlots(const Gpt& gpt, std::vector<Slot>* out, std::string* err) {
    out->clear();
    const uint32_t ss = gpt.sectorSize();
    uint64_t pair = kLayoutBaseBytes / ss;
    for (const char* name : kRegions) {
        const size_t n = gpt.find(name);
        if (n == 0 || n > 3) {
            if (err) *err = std::string("layout: no entry ") + name + " among entries 1 to 3";
            return false;
        }
        const GptEntry& e = gpt.entry(n);
        Slot s;
        s.name = name;
        s.entry = n;
        s.pairFirst = pair;
        s.sectors = e.sectors();
        s.activeFirst = e.firstLba;
        if (s.sectors == 0 || (e.firstLba != pair && e.firstLba != pair + s.sectors)) {
            if (err) *err = std::string("layout: ") + name + " is in neither half of its pair at LBA " + std::to_string(pair);
            return false;
        }
        s.spareFirst = e.firstLba == pair ? pair + s.sectors : pair;
        out->push_back(s);
        pair += 2 * s.sectors;
    }
    // Nothing else may sit in a pair (data starts right behind root's).
    for (size_t i = 1; i <= gpt.count(); i++) {
        const GptEntry& e = gpt.entry(i);
        if (!e.used() || i <= 3) continue;
        bool ours = false;
        for (size_t k = 0; k < 3; k++) ours = ours || (i == kNextEntries[k] && hasOurName(e, k));
        if (ours) continue;
        if (e.firstLba < pair && e.lastLba >= (*out)[0].pairFirst) {
            if (err) *err = "layout: entry " + std::to_string(i) + " (" + e.name + ") lies inside the A/B halves";
            return false;
        }
    }
    return true;
}

Outcome check(const Options& o, const std::string& file, bool hashImages, Manifest* manifest) {
    Manifest m;
    std::string err;
    if (!openUpdateFile(file, &m, &err)) {
        const std::string reason = err.substr(0, err.find(':'));
        return failed(reason.empty() ? "format" : reason, err);
    }
    if (o.device.empty() || m.device != o.device) {
        return failed("device", "the file is for " + m.device + ", this unit is " + (o.device.empty() ? "unknown" : o.device), m.version);
    }
    if (m.family != o.family) return failed("family", "the file is for family " + m.family, m.version);
    // The security audit's slot (TODO.md, "signed updates"): no scheme is known yet.
    if (m.signature != "none") return failed("signature", "signature scheme " + m.signature + " is not known here", m.version);
    if (hashImages) {
        const int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return failed("nofile", std::string("cannot open the file: ") + strerror(errno), m.version);
        std::vector<uint8_t> buf(o.chunk);
        for (const ImageSpec& s : m.images) {
            Sha256 sha;
            uint64_t got = 0;
            while (got < s.size) {
                const size_t want = (size_t)std::min<uint64_t>(o.chunk, s.size - got);
                const ssize_t n = pread(fd, buf.data(), want, (off_t)(s.offset + got));
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) {
                    close(fd);
                    return failed("damaged", "cannot read " + s.member, m.version);
                }
                sha.update(buf.data(), (size_t)n);
                got += (uint64_t)n;
            }
            if (sha.hex() != s.sha256) {
                close(fd);
                return failed("damaged", s.member + " does not match its SHA-256", m.version);
            }
        }
        close(fd);
    }
    if (manifest) *manifest = m;
    return done("", "the file is for this unit", m.version);
}

Outcome apply(const Options& o, const std::string& file) {
    report(o, "checking", 0);
    Manifest m;
    Outcome c = check(o, file, false, &m);
    if (!c.ok) return c;
    if (bootedTrial(readSmall(o.root + "/proc/cmdline"))) {
        return failed("busy", "this boot is the trial of an update that is not yet the card's", m.version);
    }
    std::string path;
    Outcome dp = diskPath(o, &path);
    if (!dp.ok) return failed(dp.reason, dp.detail, m.version);
    Disk disk;
    std::string err;
    if (!disk.open(path, true, &err)) return failed("io", err, m.version);
    // An apply whose session ended goes on writing, and the new session knows nothing of it.
    if (!disk.lock()) return failed("busy", "another thimsy-update is writing the card", m.version);
    Gpt gpt;
    if (!gpt.load(disk, &err)) return failed("layout", err, m.version);
    std::vector<Slot> slots;
    if (!computeSlots(gpt, &slots, &err) || !nextEntriesFree(gpt, &err)) return failed("layout", err, m.version);
    const uint32_t ss = gpt.sectorSize();

    // Never write the halves the running root is in.
    uint64_t rootStart = 0;
    if (!runningRootStart(o, &rootStart)) return failed("layout", "cannot tell where the running root starts", m.version);
    for (const Slot& s : slots) {
        const uint64_t a = toSysfs(s.spareFirst, ss), b = toSysfs(s.spareFirst + s.sectors, ss);
        if (rootStart >= a && rootStart < b) {
            return failed("busy", "the running root is in " + s.name + "'s spare half", m.version);
        }
    }

    // What to write: each image into its region's spare; U-Boot only when it changed.
    struct Job {
        const ImageSpec* spec;
        const Slot* slot;
        size_t index;
    };
    std::vector<Job> jobs;
    for (size_t i = 0; i < 3; i++) {
        const ImageSpec* spec = m.image(kRegions[i]);
        if (!spec) continue;
        const Slot& s = slots[i];
        if (spec->size > s.sectors * ss) {
            return failed("space", spec->member + " is larger than the " + s.name + " entry", m.version);
        }
        if (i == 0) {
            std::string have;
            if (!hashDisk(disk, s.activeFirst * ss, spec->size, o.chunk, &have, nullptr, &err)) {
                return failed("io", err, m.version);
            }
            if (have == spec->sha256) {
                say(o, "U-Boot is unchanged; not written");
                continue;
            }
        }
        jobs.push_back(Job{spec, &s, i});
    }
    uint64_t total = 0;
    for (const Job& j : jobs) total += 2 * j.spec->size;

    // Before the first write: a file that went away with its drive costs no waiting trial.
    const int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return failed("nofile", std::string("cannot open the file: ") + strerror(errno), m.version);
    std::unique_ptr<int, void (*)(int*)> closer(new int(fd), [](int* p) {
        close(*p);
        delete p;
    });

    // An earlier trial that never booted goes first, so a power cut from here on leaves a card that
    // boots its current system: the record, then the entries.
    Record old;
    if (!readRecord(disk, &old, &err)) return failed("io", err, m.version);
    if (old.state != RecordState::None || anyNextEntry(gpt)) {
        Record none;
        none.version = old.version;
        if (!writeRecord(disk, none, &err)) return failed("io", err, m.version);
        if (!rereadTable(disk, &gpt, &err)) return failed("layout", err, m.version);
        clearNextEntries(gpt);
        if (!gpt.save(disk, &err)) return failed("io", err, m.version);
        say(o, "an earlier update that had not been started was dropped");
    }

    uint64_t progressed = 0;
    int lastPct = -1;
    auto step = [&](uint64_t n, const char* state) {
        progressed += n;
        const int pct = total ? (int)std::min<uint64_t>(99, progressed * 100 / total) : 99;
        if (pct != lastPct) {
            lastPct = pct;
            report(o, state, pct);
        }
    };
    std::vector<uint8_t> buf(o.chunk);
    for (const Job& j : jobs) {
        say(o, "writing " + j.spec->member + " into " + j.slot->name + "'s spare half at LBA " + std::to_string(j.slot->spareFirst));
        Sha256 sha;
        uint64_t got = 0;
        while (got < j.spec->size) {
            const size_t want = (size_t)std::min<uint64_t>(o.chunk, j.spec->size - got);
            const ssize_t n = pread(fd, buf.data(), want, (off_t)(j.spec->offset + got));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return failed("damaged", "cannot read " + j.spec->member, m.version);
            sha.update(buf.data(), (size_t)n);
            if (!disk.write(j.slot->spareFirst * ss + got, buf.data(), (size_t)n, &err)) return failed("io", err, m.version);
            got += (uint64_t)n;
            step((uint64_t)n, "writing");
        }
        if (sha.hex() != j.spec->sha256) {
            return failed("damaged", j.spec->member + " does not match its SHA-256", m.version);
        }
    }
    if (!disk.flush(&err)) return failed("io", err, m.version);
    for (const Job& j : jobs) {
        std::string back;
        if (!hashDisk(disk, j.slot->spareFirst * ss, j.spec->size, o.chunk, &back,
                      [&](uint64_t n) { step(n, "verifying"); }, &err)) {
            return failed("io", err, m.version);
        }
        if (back != j.spec->sha256) return failed("readback", j.slot->name + "'s spare half reads back different", m.version);
    }

    // Name the new halves in the table as it is after these minutes, then start the trial.
    if (!rereadTable(disk, &gpt, &err)) return failed("layout", err, m.version);
    uint32_t flags = 0;
    for (const Job& j : jobs) {
        const GptEntry& active = gpt.entry(j.slot->entry);
        GptEntry e;
        e.type = active.type;
        e.unique = randomGuid();
        e.firstLba = j.slot->spareFirst;
        e.lastLba = j.slot->spareFirst + j.slot->sectors - 1;
        e.name = kNextNames[j.index];
        gpt.entry(kNextEntries[j.index]) = e;
        flags |= kRegionFlags[j.index];
    }
    if (!(flags & kFlagBoot) || !(flags & kFlagRoot)) return failed("format", "boot and root were not both written", m.version);
    if (!gpt.save(disk, &err)) return failed("io", err, m.version);
    Record r;
    r.state = RecordState::Trial;
    r.tries = kTrialBoots;
    r.flags = flags;
    r.version = m.version;
    r.bootId = bootId(o);
    if (!writeRecord(disk, r, &err)) return failed("io", err, m.version);
    say(o, "update " + m.version + " is ready: the next boot tries it");
    report(o, "ready", 100);
    return done("ready", "written and read back", m.version);
}

Outcome commit(const Options& o) {
    if (!bootedTrial(readSmall(o.root + "/proc/cmdline"))) return done("none", "not a trial boot");
    std::string path;
    Outcome dp = diskPath(o, &path);
    if (!dp.ok) return dp;
    Disk disk;
    std::string err;
    if (!disk.open(path, true, &err)) return failed("io", err);
    if (!disk.lock()) return done("none", "another thimsy-update is at work");
    Gpt gpt;
    if (!gpt.load(disk, &err)) return failed("layout", err);
    std::vector<Slot> slots;
    if (!computeSlots(gpt, &slots, &err)) return failed("layout", err);
    if (gpt.count() < kRootNextEntry || !hasOurName(gpt.entry(kBootNextEntry), 1) ||
        !hasOurName(gpt.entry(kRootNextEntry), 2)) {
        return done("none", "no boot_next and root_next: already committed");
    }
    const uint32_t ss = gpt.sectorSize();
    uint64_t rootStart = 0;
    if (!runningRootStart(o, &rootStart) || rootStart != toSysfs(gpt.entry(kRootNextEntry).firstLba, ss)) {
        return failed("busy", "the running root is not root_next");
    }
    Record r;
    if (!readRecord(disk, &r, &err)) return failed("io", err);
    report(o, "committing", 0);

    // U-Boot's entry moves only where the SPL follows it (linux/docs/update.md, check U1).
    // Otherwise a changed U-Boot is copied over the running one first, before the table changes,
    // the one step with no way back: a copy that fails leaves the trial and uboot_next in place, so
    // the next trial boot's first frame tries it again; a power cut after the copy and before the
    // table is saved gives another trial boot, whose commit finds nothing left to copy.
    const bool newUboot = hasOurName(gpt.entry(kUbootNextEntry), 0);
    const GptEntry ubootNext = gpt.entry(kUbootNextEntry);
    const Slot& ub = slots[0];
    if (newUboot && !o.splFollowsUbootEntry) {
        say(o, "copying the new U-Boot over the running one");
        err.clear();
        if (!copyUboot(disk, ubootNext.firstLba * ss, ub.activeFirst * ss, ub.sectors * ss, o.chunk, &err)) {
            if (!err.empty()) return failed("io", err, r.version);
            return failed("readback", "the copied U-Boot reads back different", r.version);
        }
    }

    // Then the table: from now on the card boots the new system by its plain names.
    if (!rereadTable(disk, &gpt, &err)) return failed("layout", err, r.version);
    for (size_t i = 1; i < 3; i++) {
        GptEntry& active = gpt.entry(slots[i].entry);
        const GptEntry& next = gpt.entry(kNextEntries[i]);
        active.firstLba = next.firstLba;
        active.lastLba = next.lastLba;
    }
    if (newUboot && o.splFollowsUbootEntry) {
        GptEntry& active = gpt.entry(ub.entry);
        active.firstLba = ubootNext.firstLba;
        active.lastLba = ubootNext.lastLba;
    }
    clearNextEntries(gpt);
    if (!gpt.save(disk, &err)) return failed("io", err, r.version);
    Record none;
    none.version = r.version;
    if (!writeRecord(disk, none, &err)) return failed("io", err, r.version);
    say(o, "update " + r.version + " is now the card's system");
    report(o, "installed", 100);
    return done("installed", "committed", r.version);
}

Outcome settle(const Options& o) {
    if (bootedTrial(readSmall(o.root + "/proc/cmdline"))) return done("none", "a trial boot: commit's work");
    std::string path;
    Outcome dp = diskPath(o, &path);
    if (!dp.ok) return dp;
    Disk disk;
    std::string err;
    if (!disk.open(path, true, &err)) return failed("io", err);
    if (!disk.lock()) return done("none", "another thimsy-update is at work");
    Record r;
    if (!readRecord(disk, &r, &err)) return failed("io", err);
    Gpt gpt;
    if (!gpt.load(disk, &err)) return failed("layout", err);
    const bool entries = anyNextEntry(gpt);
    if (r.state == RecordState::None && !entries) return done("none", "no update pending");
    // A trial written in this boot is waiting for the reboot that starts it.
    if (r.state == RecordState::Trial && !r.bootId.empty() && r.bootId == bootId(o)) {
        return done("none", "an update waits for the next boot");
    }
    const bool tried = r.state == RecordState::Failed || (r.state == RecordState::Trial && entries);
    Record none;
    none.version = r.version;
    if (r.state != RecordState::None && !writeRecord(disk, none, &err)) return failed("io", err, r.version);
    if (entries) {
        if (!rereadTable(disk, &gpt, &err)) return failed("layout", err, r.version);
        clearNextEntries(gpt);
        if (!gpt.save(disk, &err)) return failed("io", err, r.version);
    }
    if (!tried) return done("none", "a stale record or stale entries were cleared", r.version);
    say(o, "update " + r.version + " did not start; the card keeps its system");
    return done("rolled-back", r.state == RecordState::Failed ? "three boots failed" : "the trial was never booted", r.version);
}

std::string status(const Options& o) {
    std::ostringstream out;
    std::string path;
    Outcome dp = diskPath(o, &path);
    if (!dp.ok) {
        out << "error=" << dp.reason << "\n";
        return out.str();
    }
    Disk disk;
    std::string err;
    Gpt gpt;
    if (!disk.open(path, false, &err) || !gpt.load(disk, &err)) {
        out << "error=" << err << "\n";
        return out.str();
    }
    out << "disk=" << path << "\n";
    std::vector<Slot> slots;
    if (computeSlots(gpt, &slots, &err)) {
        for (const Slot& s : slots) {
            out << s.name << ".half=" << (s.activeIsSecond() ? "b" : "a") << "\n";
            out << s.name << ".active_lba=" << s.activeFirst << "\n";
            out << s.name << ".spare_lba=" << s.spareFirst << "\n";
        }
    } else {
        out << "layout=" << err << "\n";
    }
    for (size_t i = 0; i < 3; i++) {
        if (gpt.count() >= kNextEntries[i] && hasOurName(gpt.entry(kNextEntries[i]), i)) {
            out << kNextNames[i] << "_lba=" << gpt.entry(kNextEntries[i]).firstLba << "\n";
        }
    }
    Record r;
    if (readRecord(disk, &r, &err)) {
        static const char* const kStates[] = {"none", "trial", "failed"};
        out << "record.state=" << kStates[(int)r.state] << "\n";
        out << "record.tries=" << r.tries << "\n";
        out << "record.version=" << r.version << "\n";
    }
    out << "trial_boot=" << (bootedTrial(readSmall(o.root + "/proc/cmdline")) ? 1 : 0) << "\n";
    return out.str();
}

}  // namespace update
}  // namespace thimsy
