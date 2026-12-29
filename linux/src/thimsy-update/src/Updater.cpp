// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Updater.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <sstream>
#include <utility>

#include "BlockMap.h"
#include "Disk.h"
#include "Folder.h"
#include "Hash.h"
#include "Power.h"
#include "Text.h"

namespace thimsy {
namespace update {
namespace {

constexpr size_t kChunk = 1u << 20;

Outcome outcome(bool ok, const std::string& reason, const std::string& detail, const std::string& version) {
    Outcome o;
    o.ok = ok;
    o.reason = reason;
    o.detail = detail;
    o.version = version;
    return o;
}
Outcome failed(const std::string& reason, const std::string& detail, const std::string& version = "") {
    return outcome(false, reason, detail, version);
}
Outcome done(const std::string& reason, const std::string& detail, const std::string& version = "") {
    return outcome(true, reason, detail, version);
}

void say(const Options& o, const std::string& line) {
    if (o.log) o.log(line);
}

void report(const Options& o, const std::string& state, int pct) {
    if (o.progress) o.progress(state, pct);
}

// /run/thimsy/bootdisk (S00base, lib.sh's thimsy_save_bootdisk): KEY=VALUE lines.
std::string bootdisk(const Options& o, const char* key) { return valueOf(readSmall(o.root + "/run/thimsy/bootdisk"), key); }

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
    if (bootdisk(o, "BOOT_EMMC") == "1") return failed("emmc", "this system runs from internal storage, which Thimsy never writes");
    const std::string disk = bootdisk(o, "BOOT_DISK");
    if (!safeName(disk)) return failed("nodisk", "no boot disk in /run/thimsy/bootdisk");
    *path = o.root + "/dev/" + disk;
    return done("", "");
}

// The boot card, open and locked, with its table. An apply whose session ended goes on writing, and the
// new session knows nothing of it: the lock says so.
struct OpenCard {
    Disk disk;
    Gpt gpt;
    Shape shape;
};

Outcome openCard(const Options& o, OpenCard* c) {
    std::string path, err;
    Outcome dp = diskPath(o, &path);
    if (!dp.ok) return dp;
    if (!c->disk.open(path, true, &err)) return failed("io", err);
    if (!c->disk.lock()) return failed("busy", "another thimsy-update is writing the card");
    if (!c->gpt.load(c->disk, &err) || !readShape(c->gpt, &c->shape, &err)) return failed("layout", err);
    return done("", "");
}

// Whether the running system is the card's system entry (sysfs counts in 512-byte sectors).
bool runningRootIs(const Options& o, const Shape& s) {
    const std::string part = bootdisk(o, "ROOT_PART");
    if (!safeName(part)) return false;
    const std::string text = firstLine(readSmall(o.root + "/sys/class/block/" + part + "/start"));
    return text == std::to_string(s.root * (s.sectorSize / 512));
}

std::string bootId(const Options& o) { return firstLine(readSmall(o.root + "/proc/sys/kernel/random/boot_id")); }

std::string cmdline(const Options& o) { return firstLine(readSmall(o.root + "/proc/cmdline")); }

// A folder of /proc/self/mountinfo, whose spaces and such are \040.
std::string unescaped(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 3 < s.size()) {
            out.push_back((char)strtol(s.substr(i + 1, 3).c_str(), nullptr, 8));
            i += 3;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// The boot card's games drive: where its partition is mounted, writable and with a filesystem the start
// system can read. "" when it is not. Several mounts of it (the launch views): the first of the whole drive.
std::string gamesFolder(const Options& o) {
    if (!o.games.empty()) return o.games;
    const std::string disk = bootdisk(o, "BOOT_DISK");
    if (!safeName(disk)) return "";
    const bool digit = disk.back() >= '0' && disk.back() <= '9';
    const std::string part = disk + (digit ? "p" : "") + std::to_string(kGamesEntry);
    const std::string dev = firstLine(readSmall(o.root + "/sys/class/block/" + part + "/dev"));
    if (dev.empty()) return "";
    std::istringstream in(readSmall(o.root + "/proc/self/mountinfo"));
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        std::string id, parent, majmin, from, at, opts, word, type;
        f >> id >> parent >> majmin >> from >> at >> opts;
        if (majmin != dev || from != "/") continue;
        while (f >> word && word != "-") {
        }
        f >> type;
        const bool readable = type == "exfat" || type == "vfat" || type == "ext4";
        if (readable && ("," + opts + ",").find(",rw,") != std::string::npos) return o.root + unescaped(at);
    }
    return "";
}

uint32_t randomWord() {
    uint32_t v = 0;
    const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (read(fd, &v, sizeof v) != (ssize_t)sizeof v) v = 0;
        close(fd);
    }
    return v ? v : 1;   // 0 is what an idle record has
}

// A random (version 4) GUID for boot_next.
Guid randomGuid() {
    Guid g{};
    for (int i = 0; i < 4; i++) {
        const uint32_t w = randomWord();
        memcpy(&g[4 * i], &w, 4);
    }
    g[7] = (uint8_t)((g[7] & 0x0f) | 0x40);   // the version is in the third field, low byte first
    g[8] = (uint8_t)((g[8] & 0x3f) | 0x80);
    return g;
}

// D60firstboot is at work on the card's table (its lock).
bool firstStartAtWork(const Options& o) {
    struct stat st;
    return lstat((o.root + "/run/thimsy/boot/firstboot.lock").c_str(), &st) == 0;
}

// The start system has work to do, by the record: a normal start then only came about because the loader
// could not read the record. Everything the way on needs stays as it is.
bool startSystemsTurn(const Record& r, const Gpt& g) {
    return r.step == Step::Writing || r.step == Step::Restoring || (r.step == Step::Trial && hasBootNext(g));
}

// Clears what an update leaves: the record, boot_next, two tables that differ, and the drive's files. The
// record says that there may be files until they are deleted, as the games drive is often not mounted yet
// when the menu shows. Outcome::filesLeft then says so too.
Outcome tidy(const Options& o, OpenCard* c, const RecordPair& have) {
    std::string err;
    const std::vector<uint8_t> blank = Record().encode();
    const bool update = have.value.encode() != blank;
    Record rest;
    if (update) rest.flags = kFlagFilesLeft;
    if (!have.same || have.value.encode() != rest.encode()) {
        if (!writeRecords(c->disk, rest, &err)) return failed("io", err);
    }
    const bool torn = c->gpt.fromBackup() || !c->gpt.otherCopySame(c->disk);
    if (hasBootNext(c->gpt) || (torn && firstStartDone(c->gpt))) {
        if (!rereadTable(c->disk, &c->gpt, &err)) return failed("layout", err);
        clearBootNext(&c->gpt);
        if (!c->gpt.save(c->disk, &err)) return failed("io", err);
    }
    Outcome out = done("", "");
    const std::string games = gamesFolder(o);
    if (games.empty()) {
        out.filesLeft = update;
        return out;
    }
    Folder folder;
    if (folder.open(games, false, nullptr)) {
        folder.remove(kBackupName);
        folder.remove(kNewName);
        if (update && !folder.sync(&err)) return failed("io", err);
    }
    if (update && !writeRecords(c->disk, Record(), &err)) return failed("io", err);
    return out;
}

// The files that lead from the running system to `last`, the first one first: last itself when it is
// whole or starts from the running system, else the steps in between that lie beside it.
bool chainTo(const std::string& runningSha, const Options& o, std::unique_ptr<UpdateFile> last,
             std::vector<std::unique_ptr<UpdateFile>>* chain) {
    chain->clear();
    const std::string dir = last->path.substr(0, last->path.rfind('/') + 1);
    chain->push_back(std::move(last));
    std::vector<std::unique_ptr<UpdateFile>> beside;
    bool listed = false;
    while (!chain->front()->m.whole && chain->front()->m.fromSha != runningSha) {
        if (!listed) {
            listed = true;
            const std::string suffix = ".update.tar";
            if (DIR* d = opendir(dir.c_str())) {
                while (const struct dirent* e = readdir(d)) {
                    const std::string n = e->d_name;
                    if (n[0] == '.' || n.size() <= suffix.size() || n.compare(n.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
                    std::unique_ptr<UpdateFile> u(new UpdateFile);
                    if (openUpdateFile(dir + n, u.get(), nullptr) && !u->m.whole && u->m.device == o.device &&
                        u->m.layout == chain->back()->m.layout) {
                        beside.push_back(std::move(u));
                    }
                }
                closedir(d);
            }
        }
        const Manifest& want = chain->front()->m;
        auto it = std::find_if(beside.begin(), beside.end(), [&](const std::unique_ptr<UpdateFile>& u) {
            return u && u->m.rootSha == want.fromSha && u->m.rootSize == want.fromSize;
        });
        if (it == beside.end()) return false;
        std::unique_ptr<UpdateFile> u = std::move(*it);   // each at most once, so this ends
        chain->insert(chain->begin(), std::move(u));
    }
    return true;
}

}  // namespace

bool bootedTrial(const std::string& cmdline) { return wordOf(cmdline, "thimsy.slot") == "next"; }

Outcome check(const Options& o, const std::string& file, bool hashImages, UpdateFile* out) {
    UpdateFile u;
    std::string err;
    if (!openUpdateFile(file, &u, &err)) {
        const std::string reason = err.substr(0, err.find(':'));
        return failed(reason.empty() ? "format" : reason, err);
    }
    const Manifest& m = u.m;
    if (o.device.empty() || m.device != o.device) {
        return failed("device", "the file is for " + m.device + ", this unit is " + (o.device.empty() ? "unknown" : o.device), m.version);
    }
    if (m.family != o.family) return failed("family", "the file is for family " + m.family, m.version);
    // The security audit's slot (TODO.md, "signed updates"): no scheme is known yet.
    if (m.signature != "none") return failed("signature", "signature scheme " + m.signature + " is not known here", m.version);
    const std::string layout = valueOf(readSmall(o.root + "/usr/share/thimsy/card-layout"), "layout");
    if (layout.empty() || m.layout != layout) {
        return failed("layout", "the file is for the card layout " + m.layout + ", this card has " + (layout.empty() ? "an unknown one" : layout), m.version);
    }
    const std::string loader = wordOf(cmdline(o), "thimsy.loader");
    if (m.loader > 0 && (uint32_t)atoi(loader.c_str()) < m.loader) {
        return failed("loader", "the update needs loader " + std::to_string(m.loader) + ", this card has " + (loader.empty() ? "an unknown one" : loader), m.version);
    }
    if (hashImages) {
        std::string sha;
        if (!hashRange(*u.file, u.blocksOffset, u.blocksBytes, &sha, nullptr, &err) || sha != m.blocksSha) {
            return failed("damaged", "the blocks do not match their SHA-256", m.version);
        }
        if (u.hasBoot && (!hashRange(*u.file, u.bootOffset, m.bootSize, &sha, nullptr, &err) || sha != m.bootSha)) {
            return failed("damaged", "boot.img does not match its SHA-256", m.version);
        }
    }
    const std::string version = m.version;
    if (out) *out = std::move(u);
    return done("", "the file is for this unit", version);
}

Outcome apply(const Options& o, const std::string& file) {
    report(o, "checking", 0);
    std::unique_ptr<UpdateFile> last(new UpdateFile);
    const Outcome c = check(o, file, false, last.get());
    if (!c.ok) return c;
    const std::string v = c.version;
    std::string err;
    OpenCard card;
    const Outcome oc = openCard(o, &card);
    if (!oc.ok) return failed(oc.reason, oc.detail, v);
    const Shape& s = card.shape;
    if (!runningRootIs(o, s)) return failed("layout", "the running system is not the card's system entry", v);
    if (last->m.rootSize > s.rootBytes() || last->m.bootSize > s.halfBytes()) return failed("layout", "the update is larger than the card's entries", v);

    // An update that is still open, by the card's own word: this start may well not be its trial.
    RecordPair records;
    if (!readRecords(card.disk, &records, &err)) return failed("io", err, v);
    if (records.value.step == Step::Trial && bootedTrial(cmdline(o))) return failed("busy", "this start is the trial of an update", v);
    if (startSystemsTurn(records.value, card.gpt)) return failed("busy", "an update is being written", v);
    if (firstStartAtWork(o)) return failed("busy", "the card's first start is still being finished", v);
    struct stat st;
    if (lstat((o.root + "/storage/.factory-reset").c_str(), &st) == 0) return failed("reset", "a reset waits for the next start", v);
    if (readPower(o.root).tooLow(kApplyBattery)) return failed("battery", "the battery is under 30 % and no charger is there", v);
    const std::string games = gamesFolder(o);
    if (games.empty()) return failed("nodrive", "the card's games drive is not there to write to", v);

    // The running system: its length is the EROFS's own (the card's record of it), and its SHA-256.
    const Disk& disk = card.disk;
    const uint64_t rootAt = s.root * s.sectorSize;
    uint8_t super[128];
    if (!disk.read(rootAt + 1024, super, sizeof super, &err)) return failed("io", err, v);
    const auto le32 = [&](size_t at) { return (uint32_t)super[at] | (uint32_t)super[at + 1] << 8 | (uint32_t)super[at + 2] << 16 | (uint32_t)super[at + 3] << 24; };
    if (le32(0) != 0xe0f5e1e2u || super[12] != 12) return failed("layout", "the system entry holds no EROFS with 4 KiB blocks", v);
    const uint64_t oldSize = (uint64_t)le32(36) * kBlockBytes;
    if (oldSize == 0 || oldSize > s.rootBytes()) return failed("layout", "the system's length", v);

    uint64_t total = oldSize, moved = 0;
    int lastPct = -1;
    const auto step = [&](const char* state) {
        return [&, state](uint64_t n) {
            moved += n;
            const int pct = (int)std::min<uint64_t>(99, moved * 100 / total);
            if (pct != lastPct) {
                lastPct = pct;
                report(o, state, pct);
            }
        };
    };
    // What the files say of themselves before anything is made: the bar's length needs it.
    total = 3 * oldSize + 2 * last->m.rootSize + 2 * last->m.bootSize;
    std::string oldSha;
    if (!hashRange(disk, rootAt, oldSize, &oldSha, step("checking"), &err)) return failed("io", err, v);
    const std::string newest = last->m.fromVersion;
    std::vector<std::unique_ptr<UpdateFile>> chain;
    if (!chainTo(oldSha, o, std::move(last), &chain)) {
        return failed("start:" + newest, "no way from the running system (" + oldSha + ") to the update", v);
    }
    const Manifest& to = chain.back()->m;
    const bool whole = chain.front()->m.whole;
    if (!whole && chain.front()->m.fromSize != oldSize) return failed("start:" + newest, "the running system has another length", v);
    if (to.rootSha == oldSha) say(o, "the update is the running version: its files are written again");
    for (size_t i = 0; i < chain.size(); i++) {
        const UpdateFile& u = *chain[i];
        std::string sha;
        if (!hashRange(*u.file, u.blocksOffset, u.blocksBytes, &sha, nullptr, &err) || sha != u.m.blocksSha) {
            return failed("damaged", u.path + ": the blocks do not match their SHA-256", v);
        }
    }

    // The boot half: the newest file that has one, else the running one, which then must be the one meant.
    const UpdateFile* boot = nullptr;
    for (const auto& u : chain) {
        if (u->hasBoot) boot = u.get();
    }
    const Disk& bootFrom = boot ? *boot->file : disk;
    const uint64_t bootAt = boot ? boot->bootOffset : s.runningHalf * s.sectorSize;
    std::string bootSha;
    if (!boot && bootImageBytes(disk, s.runningHalf, s.halfBytes(), s.sectorSize) != to.bootSize) {
        return failed("start:" + newest, "the running boot half is not the one the update starts from", v);
    }
    if (!hashRange(bootFrom, bootAt, to.bootSize, &bootSha, nullptr, &err) || bootSha != to.bootSha) {
        return boot ? failed("damaged", "boot.img does not match its SHA-256", v)
                    : failed("start:" + newest, "the running boot half is not the one the update starts from", v);
    }

    // The new system's map over the old one and the blocks of every file, renumbered.
    std::vector<BlockMap> maps;
    for (const auto& u : chain) maps.push_back(u->map);
    const std::vector<Origin> origins = mergeMaps(maps);
    BlockMap map;
    uint32_t own = 0;
    for (const Origin& at : origins) {
        const bool isOwn = at.file >= 0;
        const uint32_t block = isOwn ? own++ : at.block;
        if (!map.empty() && map.back().own == isOwn && map.back().first + map.back().count == block) map.back().count++;
        else map.push_back(Run{block, 1, isOwn});
    }
    const std::vector<uint8_t> head = newFileHead(map, own, to.rootSize);
    const uint64_t newSize = head.size() + (uint64_t)own * kBlockBytes;
    const bool backup = !o.withoutBackup;
    if (!backup && !whole) return failed("start:" + newest, "without a backup only a whole update can be installed", v);

    // From here on the card is written. What an earlier update left goes first, so a power cut leaves a
    // card that starts its system, with nothing waiting.
    const Outcome t = tidy(o, &card, records);
    if (!t.ok) return failed(t.reason, t.detail, v);
    Folder folder;
    uint64_t room = 0;
    if (!folder.open(games, true, &err) || !folder.freeBytes(&room)) return failed("nodrive", err, v);
    const uint64_t need = newSize + (backup ? oldSize : 0) + kDriveSpare;
    if (room < need) {
        const auto mb = [](uint64_t n) { return std::to_string((n + 999999) / 1000000); };
        // Room for the update alone: the user may do without the way back.
        if (whole && backup && room >= newSize + kDriveSpare) return failed("nobackup", "room for the update and not for the old system", v);
        return failed("space:" + mb(need) + ":" + mb(need - room), "the games drive is too full", v);
    }

    // With the files begun and no more, a later settle has to delete them.
    Record begun;
    begun.flags = kFlagFilesLeft;
    if (!writeRecords(card.disk, begun, &err)) return failed("io", err, v);
    Record r;
    std::vector<uint8_t> buf(kChunk);
    if (backup) {
        const std::unique_ptr<Disk> bak = folder.make(kBackupName, &err);
        if (!bak) return failed("io", err, v);
        for (uint64_t at = 0; at < oldSize;) {
            const size_t n = (size_t)std::min<uint64_t>(kChunk, oldSize - at);
            if (!disk.read(rootAt + at, buf.data(), n, &err) || !bak->write(at, buf.data(), n, &err)) return failed("io", err, v);
            at += n;
            step("writing")(n);
        }
        if (!bak->flush(&err)) return failed("io", err, v);
        r.flags |= kFlagBackup;
    }
    const std::unique_ptr<Disk> made = folder.make(kNewName, &err);
    if (!made || !made->write(0, head.data(), head.size(), &err)) return failed("io", err, v);
    Sha256 newSha;
    newSha.update(head.data(), head.size());
    uint64_t at = head.size();
    for (size_t i = 0; i < origins.size();) {
        if (origins[i].file < 0) {
            i++;
            continue;
        }
        size_t n = 1;
        while (i + n < origins.size() && n < kChunk / kBlockBytes && origins[i + n].file == origins[i].file &&
               origins[i + n].block == origins[i].block + n) {
            n++;
        }
        const UpdateFile& u = *chain[(size_t)origins[i].file];
        if (!u.file->read(u.blocksOffset + (uint64_t)origins[i].block * kBlockBytes, buf.data(), n * kBlockBytes, &err)) {
            return failed("damaged", err, v);
        }
        if (!made->write(at, buf.data(), n * kBlockBytes, &err)) return failed("io", err, v);
        newSha.update(buf.data(), n * kBlockBytes);
        at += n * kBlockBytes;
        i += n;
        step("writing")(n * kBlockBytes);
    }
    if (!made->flush(&err) || !folder.sync(&err)) return failed("io", err, v);

    // Read both back from the card, and build the new system once without writing it.
    std::string sha;
    std::unique_ptr<Disk> bakBack, newBack;
    if (backup) {
        bakBack = folder.read(kBackupName, &err);
        if (!bakBack || !hashRange(*bakBack, 0, oldSize, &sha, step("verifying"), &err)) return failed("io", err, v);
        if (sha != oldSha) return failed("readback", "system.bak reads back different", v);
    }
    newBack = folder.read(kNewName, &err);
    if (!newBack) return failed("io", err, v);
    const std::string newHex = newSha.hex();
    if (!hashRange(*newBack, 0, newSize, &sha, nullptr, &err)) return failed("io", err, v);
    if (sha != newHex) return failed("readback", "system.new reads back different", v);
    const SystemReader built(map, bakBack.get(), newBack.get(), head.size(), to.rootSize);
    Sha256 all;
    for (uint64_t off = 0; off < to.rootSize;) {
        const size_t n = (size_t)std::min<uint64_t>(kChunk, to.rootSize - off);
        if (!built.read(off, buf.data(), n, &err)) return failed("io", err, v);
        all.update(buf.data(), n);
        off += n;
        step("verifying")(n);
    }
    if (all.hex() != to.rootSha) return failed("damaged", "the new system is not the manifest's", v);

    // The boot half that is not in use, and its name in the table as it is after these minutes.
    if (!copyToCard(card.disk, s.otherHalf * s.sectorSize, bootFrom, bootAt, to.bootSize, to.bootSha, step("verifying"), &err)) {
        return failed("readback", err, v);
    }
    if (firstStartAtWork(o)) return failed("busy", "the card's first start is still being finished", v);
    if (!rereadTable(card.disk, &card.gpt, &err)) return failed("layout", err, v);
    GptEntry next;
    next.type = card.gpt.entry(kBootEntry).type;
    next.unique = randomGuid();
    next.firstLba = s.otherHalf;
    next.lastLba = s.otherHalf + s.halfSectors - 1;
    next.name = kBootNextName;
    card.gpt.entry(kBootNextEntry) = next;
    if (!card.gpt.save(card.disk, &err)) return failed("io", err, v);

    r.enter(Step::Ready);
    r.nonce = randomWord();
    if (whole) r.flags |= kFlagWhole;
    r.oldHalf = (uint32_t)s.runningHalf;
    r.newHalf = (uint32_t)s.otherHalf;
    r.bakSize = oldSize;
    r.bakSha = oldSha;
    r.newSize = newSize;
    r.newSha = newHex;
    r.rootSize = to.rootSize;
    r.rootSha = to.rootSha;
    r.bootSize = to.bootSize;
    r.bootSha = to.bootSha;
    r.fromVersion = o.version;
    r.version = v;
    r.language = o.language;
    r.bootId = bootId(o);
    if (!writeRecords(card.disk, r, &err)) return failed("io", err, v);
    say(o, "update " + v + " is prepared: the next start installs it");
    report(o, "ready", 100);
    return done("ready", "prepared and read back", v);
}

Outcome commit(const Options& o) {
    if (!bootedTrial(cmdline(o))) return done("none", "not a start on trial");
    OpenCard c;
    const Outcome oc = openCard(o, &c);
    if (!oc.ok) return oc;
    std::string err;
    RecordPair records;
    if (!readRecords(c.disk, &records, &err)) return failed("io", err);
    Record r = records.value;
    if (r.step != Step::Trial) return done("none", "no update on trial: already kept");
    if (!runningRootIs(o, c.shape)) return failed("busy", "the running system is not the card's");
    report(o, "committing", 0);
    if (++r.good < kGoodStarts) {
        r.tries = kTrialBoots;
        if (!writeRecords(c.disk, r, &err)) return failed("io", err, r.version);
        return done("none", "one more good start is needed", r.version);
    }
    // The table first: with boot_next gone the loader starts the card's system whatever the record says.
    if (hasBootNext(c.gpt)) {
        if (!rereadTable(c.disk, &c.gpt, &err)) return failed("layout", err, r.version);
        const GptEntry next = c.gpt.entry(kBootNextEntry);
        c.gpt.entry(kBootEntry).firstLba = next.firstLba;
        c.gpt.entry(kBootEntry).lastLba = next.lastLba;
        clearBootNext(&c.gpt);
        if (!c.gpt.save(c.disk, &err)) return failed("io", err, r.version);
    }
    const Outcome t = tidy(o, &c, records);
    if (!t.ok) return failed(t.reason, t.detail, r.version);
    say(o, "update " + r.version + " is now the card's system");
    report(o, "installed", 100);
    Outcome kept = done("installed", "kept", r.version);
    kept.filesLeft = t.filesLeft;
    return kept;
}

Outcome settle(const Options& o) {
    OpenCard c;
    const Outcome oc = openCard(o, &c);
    if (!oc.ok) return oc.reason == "busy" ? done("none", oc.detail) : oc;
    std::string err;
    RecordPair records;
    if (!readRecords(c.disk, &records, &err)) return failed("io", err);
    const Record& r = records.value;
    if (bootedTrial(cmdline(o)) && r.step != Step::Idle) return done("none", "a start on trial: commit's work");
    if (startSystemsTurn(r, c.gpt)) return done("none", "the start system goes on at the next start", r.version);
    // An update prepared in this start waits for the restart that installs it.
    if (r.step == Step::Ready && !r.bootId.empty() && r.bootId == bootId(o)) return done("none", "an update waits for the next start", r.version);
    Result result = r.step == Step::Idle ? r.result : Result::None;
    const bool unstarted = r.step == Step::Ready;   // its three starts went by before the start system wrote anything
    if (unstarted) result = Result::NotInstalled;
    if (r.step == Step::Trial) result = Result::Installed;   // kept, and cut before the record
    const std::string version = r.version;
    const Outcome t = tidy(o, &c, records);
    if (!t.ok) return failed(t.reason, t.detail, version);
    Outcome out = done("none", "nothing to say", version);
    switch (result) {
        case Result::Installed: out = done("installed", "kept", version); break;
        case Result::RolledBack: out = done("rolled-back", "it did not start", version); break;
        case Result::NotInstalled: // No version: Nano then says that it could not start, not that its files were changed.
            out = done("not-installed", "it was not installed", unstarted ? "" : version);
            break;
        case Result::None: break;
    }
    out.filesLeft = t.filesLeft;
    return out;
}

std::string status(const Options& o) {
    std::ostringstream out;
    std::string path, err;
    const Outcome dp = diskPath(o, &path);
    if (!dp.ok) return "error=" + dp.reason + "\n";
    Disk disk;
    Gpt gpt;
    if (!disk.open(path, false, &err) || !gpt.load(disk, &err)) return "error=" + err + "\n";
    out << "disk=" << path << "\n";
    Shape s;
    if (readShape(gpt, &s, &err)) {
        out << "boot.half=" << (s.runningHalf < s.otherHalf ? "a" : "b") << "\nboot.lba=" << s.runningHalf << "\nroot.lba=" << s.root
            << "\nroot.mib=" << (s.rootBytes() >> 20) << "\n";
    } else {
        out << "layout=" << err << "\n";
    }
    out << "boot_next=" << (hasBootNext(gpt) ? 1 : 0) << "\ntables=" << (gpt.otherCopySame(disk) ? "same" : "differ") << "\n";
    RecordPair p;
    if (readRecords(disk, &p, &err)) {
        out << "record.copies=" << (p.same ? "same" : p.goodA && p.goodB ? "differ" : p.any() ? "one" : "none") << "\n"
            << "record.step=" << stepName(p.value.step) << "\nrecord.go=" << p.value.go << "\nrecord.tries=" << p.value.tries
            << "\nrecord.version=" << p.value.version << "\n";
    }
    out << "trial_boot=" << (bootedTrial(cmdline(o)) ? 1 : 0) << "\n";
    return out.str();
}

}  // namespace update
}  // namespace thimsy
