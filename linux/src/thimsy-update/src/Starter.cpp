// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Starter.h"

#include <dirent.h>

#include <algorithm>
#include <memory>

#include "BlockMap.h"
#include "Card.h"
#include "Folder.h"
#include "Gpt.h"
#include "Hash.h"
#include "UpdateFile.h"

namespace thimsy {
namespace update {
namespace {

// Writing the new system may be cut short this often; then the old one goes back.
constexpr uint32_t kMostAttempts = 5;

class Starter {
 public:
    explicit Starter(const StartOptions& o) : o_(o) {}

    StartEnd run() {
        std::string err;
        RecordPair records;
        if (!card_.open(o_.disk, true, &err) || !gpt_.load(card_, &err) || !readShape(gpt_, &shape_, &err) ||
            !readRecords(card_, &records, &err)) {
            return cardBad(err);
        }
        r_ = records.value;
        log(std::string("step ") + stepName(r_.step) + ", " + r_.fromVersion + " to " + r_.version);
        if (r_.step == Step::Idle) return finish(r_.result, r_.reason);   // both copies say the same again
        show(Say::Checking, 0);
        if (shape_.runningHalf != r_.oldHalf) {
            // The new kernel is the card's already, so the update was kept: a system is never written here.
            return rootIs(r_.rootSha, r_.rootSize) ? finish(Result::Installed, Reason::None) : rescue();
        }
        openFiles();
        switch (r_.step) {
            case Step::Ready:
                if (canInstall() && (backup_ || !(r_.flags & kFlagBackup))) return install(*new_);
                return finish(Result::NotInstalled, Reason::FilesChanged);
            case Step::Writing:
                if (r_.attempts >= kMostAttempts && backup_) return restore(*backup_, Result::NotInstalled, Reason::WriteFailed);
                if (canInstall()) return install(*new_);
                if (backup_) return restore(*backup_, Result::NotInstalled, Reason::FilesChanged);
                if (rootIs(r_.rootSha, r_.rootSize) && newHalfGood()) return trial();
                break;
            case Step::Trial:
                if (backup_) return restore(*backup_, Result::RolledBack, Reason::TrialFailed);
                if (!(r_.flags & kFlagRetried) && rootIs(r_.rootSha, r_.rootSize)) {
                    r_.flags |= kFlagRetried;
                    return trial();
                }
                break;
            case Step::Restoring:
                if (backup_) return restore(*backup_, r_.result, r_.reason);
                break;
            case Step::Idle: break;
        }
        if (rootIs(r_.bakSha, r_.bakSize)) {   // Restoring says why the old system went back
            return r_.result == Result::None ? finish(Result::NotInstalled, Reason::FilesChanged) : finish(r_.result, r_.reason);
        }
        return rescue();
    }

 private:
    void log(const std::string& line) {
        if (o_.log) o_.log(line);
    }
    void show(Say what, int percent) {
        if (o_.say) o_.say(what, percent);
    }
    // Progress over total bytes.
    Moved meter(Say what, uint64_t total) {
        auto done = std::make_shared<uint64_t>(0);
        return [this, what, total, done](uint64_t n) {
            *done += n;
            show(what, total ? (int)std::min<uint64_t>(100, *done * 100 / total) : 100);
        };
    }

    StartEnd cardBad(const std::string& why) {
        log("the card: " + why);
        show(Say::CardBad, 0);
        return StartEnd{StartEnd::CardBad, ""};
    }

    bool save() {
        std::string err;
        if (writeRecords(card_, r_, &err)) return true;
        log(err);
        return false;
    }

    bool rootIs(const std::string& sha, uint64_t size) {
        std::string have;
        return !sha.empty() && size > 0 && size <= shape_.rootBytes() &&
               hashRange(card_, shape_.root * shape_.sectorSize, size, &have, meter(Say::Checking, size), nullptr) && have == sha;
    }

    bool newHalfGood() {
        std::string have;
        return hasBootNext(gpt_) && gpt_.entry(kBootNextEntry).firstLba == r_.newHalf && r_.bootSize > 0 &&
               r_.bootSize <= shape_.halfBytes() &&
               hashRange(card_, (uint64_t)r_.newHalf * shape_.sectorSize, r_.bootSize, &have, nullptr, nullptr) && have == r_.bootSha;
    }

    // system.bak and system.new, each only when it is exactly what the record says.
    void openFiles() {
        Folder folder;
        std::string err;
        if (o_.games.empty() || !folder.open(o_.games, kUpdateFolder, false, &err)) {
            log("no update folder: " + (o_.games.empty() ? std::string("no games drive") : err));
            return;
        }
        const Moved seen = meter(Say::Checking, r_.bakSize + r_.newSize);
        auto good = [&](const char* name, uint64_t size, const std::string& sha) -> std::unique_ptr<Disk> {
            std::string have;
            std::unique_ptr<Disk> f = folder.read(name, &err);
            if (f && f->size() == size && hashRange(*f, 0, size, &have, seen, &err) && have == sha) return f;
            log(std::string(name) + ": " + (f ? "not what was prepared" : err));
            return nullptr;
        };
        // Never longer than its entry, whatever the record says: the settings and the games lie behind it.
        if ((r_.flags & kFlagBackup) && r_.bakSize <= shape_.rootBytes()) bakFile_ = good(kBackupName, r_.bakSize, r_.bakSha);
        newFile_ = good(kNewName, r_.newSize, r_.newSha);
        if (bakFile_) {
            const Run all{0, blocksOf(r_.bakSize), true};
            backup_.reset(new SystemReader(BlockMap{all}, nullptr, bakFile_.get(), 0, r_.bakSize));
        }
        if (newFile_ && (bakFile_ || (r_.flags & kFlagWhole))) {
            BlockMap map;
            uint64_t size = 0, at = 0;
            if (readNewFileHead(*newFile_, bakFile_ ? r_.bakSize : 0, &map, &size, &at, &err) && size == r_.rootSize) {
                new_.reset(new SystemReader(map, bakFile_.get(), newFile_.get(), at, size));
            } else {
                log("system.new: " + err);
            }
        }
    }

    bool canInstall() { return new_ && new_->size() <= shape_.rootBytes() && newHalfGood(); }

    StartEnd install(const SystemReader& from) {
        if (o_.waitForPower) o_.waitForPower();
        const uint32_t attempts = r_.step == Step::Writing ? r_.attempts : 0;
        r_.enter(Step::Writing);
        r_.attempts = attempts + 1;
        r_.result = Result::None;
        if (!save()) return cardBad("the record cannot be written");
        std::string err;
        const Written w = writeSystem(card_, shape_.root * shape_.sectorSize, from, r_.rootSha, meter(Say::Installing, from.size()),
                                      meter(Say::Verifying, from.size()), &err);
        if (w == Written::Ok) return trial();
        log(err);
        if (w == Written::CardBad) return cardBad("the system was not written");
        // The files were good a moment ago: what they give now is not.
        return backup_ ? restore(*backup_, Result::NotInstalled, Reason::FilesChanged) : rescue();
    }

    StartEnd restore(const SystemReader& from, Result result, Reason reason) {
        if (o_.waitForPower) o_.waitForPower();
        const uint32_t attempts = r_.step == Step::Restoring ? r_.attempts : 0;
        r_.enter(Step::Restoring);
        r_.attempts = attempts + 1;
        r_.result = result;
        r_.reason = reason;
        if (!save()) return cardBad("the record cannot be written");
        std::string err;
        const Written w = writeSystem(card_, shape_.root * shape_.sectorSize, from, r_.bakSha, meter(Say::PuttingBack, from.size()),
                                      meter(Say::Verifying, from.size()), &err);
        if (w == Written::Ok) return finish(result, reason);
        log(err);
        return w == Written::CardBad ? cardBad("the old system was not written") : rescue();
    }

    StartEnd trial() {
        r_.enter(Step::Trial);
        r_.good = 0;
        return save() ? StartEnd() : cardBad("the record cannot be written");
    }

    StartEnd finish(Result result, Reason reason) {
        r_.enter(Step::Idle);
        r_.result = result;
        r_.reason = reason;
        return save() ? StartEnd() : cardBad("the record cannot be written");
    }

    // The last way out. A whole update file is taken only when the system its blocks give is, by its
    // SHA-256, the record's old or new one: the drive is anyone's. After a trial that failed the old one is
    // looked for first and the new one written once more at most: the file it was installed from usually lies
    // there still, and would be tried for ever while the old version's lies beside it.
    StartEnd rescue() {
        rescues_++;
        const bool wantOld = r_.step == Step::Trial || r_.step == Step::Restoring;
        const bool leave = shape_.runningHalf != r_.oldHalf;   // the new kernel stays: only the new system fits it
        std::vector<std::string> files;
        for (const char* sub : {"", "/Download", "/Linux/var/update"}) {
            if (o_.games.empty() || rescues_ > 1) break;   // a file that reads well once and not again
            for (const std::string& path : updateFilesIn(o_.games + sub)) files.push_back(path);
        }
        for (const bool old : {wantOld, !wantOld}) {
            if (!old && wantOld && !leave && (r_.flags & kFlagRewritten)) break;
            for (const std::string& path : files) {
                UpdateFile u;
                std::string err;
                if (!openUpdateFile(path, &u, &err)) {
                    log(path + ": " + err);
                    continue;
                }
                const bool isOld = u.m.rootSha == r_.bakSha && !leave, isNew = u.m.rootSha == r_.rootSha;
                if (!u.m.whole || (!isOld && !isNew) || u.m.device != o_.device || u.m.layout != o_.layout ||
                    u.m.rootSize > shape_.rootBytes()) {
                    log(path + ": not one that helps");
                    continue;
                }
                if (isOld != old) continue;   // the other round's
                const SystemReader from(u.map, nullptr, u.file.get(), u.blocksOffset, u.m.rootSize);
                if (!gives(from, u.m.rootSha)) {
                    log(path + ": damaged");
                    continue;
                }
                log("from " + path);
                if (isOld) return restore(from, r_.result == Result::None ? Result::RolledBack : r_.result, r_.reason);
                if (leave) {
                    const Written w = writeSystem(card_, shape_.root * shape_.sectorSize, from, r_.rootSha,
                                                  meter(Say::Installing, from.size()), meter(Say::Verifying, from.size()), &err);
                    return w == Written::Ok ? finish(Result::Installed, Reason::None) : cardBad(err);
                }
                if (!newHalfGood() && !fillNewHalf(u)) continue;
                r_.flags |= kFlagRetried;
                if (wantOld) r_.flags |= kFlagRewritten;
                return install(from);
            }
        }
        StartEnd e;
        e.what = StartEnd::NeedFile;
        e.file = "thimsy-linux-" + (wantOld && !leave ? r_.fromVersion : r_.version) + "-full-" + o_.device + ".update.tar";
        log("needs " + e.file);
        show(Say::NeedFile, 0);
        return e;
    }

    bool gives(const SystemReader& from, const std::string& sha) {
        Sha256 h;
        std::vector<uint8_t> buf(1u << 20);
        const Moved seen = meter(Say::Checking, from.size());
        for (uint64_t at = 0; at < from.size(); at += buf.size()) {
            const size_t n = (size_t)std::min<uint64_t>(buf.size(), from.size() - at);
            if (!from.read(at, buf.data(), n, nullptr)) return false;
            h.update(buf.data(), n);
            seen(n);
        }
        return h.hex() == sha;
    }

    bool fillNewHalf(const UpdateFile& u) {
        std::string err;
        return hasBootNext(gpt_) && u.m.bootSha == r_.bootSha && u.m.bootSize <= shape_.halfBytes() &&
               copyToCard(card_, shape_.otherHalf * shape_.sectorSize, *u.file, u.bootOffset, u.m.bootSize, u.m.bootSha, nullptr, &err);
    }

    static std::vector<std::string> updateFilesIn(const std::string& dir) {
        std::vector<std::string> out;
        const std::string suffix = ".update.tar";
        if (DIR* d = opendir(dir.c_str())) {
            while (const struct dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if (n[0] != '.' && n.size() > suffix.size() && n.compare(n.size() - suffix.size(), suffix.size(), suffix) == 0) {
                    out.push_back(dir + "/" + n);
                }
            }
            closedir(d);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    const StartOptions& o_;
    Disk card_;
    Gpt gpt_;
    Shape shape_;
    Record r_;
    int rescues_ = 0;
    std::unique_ptr<Disk> bakFile_, newFile_;
    std::unique_ptr<SystemReader> backup_, new_;
};

}  // namespace

StartEnd startSystem(const StartOptions& o) { return Starter(o).run(); }

std::vector<std::string> cardsOf(const std::vector<std::string>& paths, uint32_t nonce, std::string* language) {
    std::vector<std::string> out;
    for (const std::string& path : paths) {
        Disk d;
        RecordPair p;
        if (!d.open(path, false, nullptr) || d.size() < kLayoutBaseBytes || !readRecords(d, &p, nullptr) || !p.any()) continue;
        if (p.value.step == Step::Idle || p.value.nonce != nonce) continue;
        if (language) *language = p.value.language;
        out.push_back(path);
    }
    return out;
}

}  // namespace update
}  // namespace thimsy
