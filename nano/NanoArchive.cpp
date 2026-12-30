#define LOG_TAG "NanoArchive"

#include "NanoArchive.h"
#include "NanoArchiveMem.h"
#include "NanoFfiCall.h"
#include "NanoLowMem.h"
#include "NanoSharedFiles.h"
#include "NanoZipCheck.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <utility>

#include <log/log.h>
#include <ziparchive/zip_archive.h>
#include <ziparchive/zip_writer.h>

#include <7z.h>
#include <7zCrc.h>
#include <7zFile.h>

// The rules are Rust: what an entry's name and kind mean, how much is taken of it, where it goes, what is refused and what
// is taken back (rust/crates/nano-core/src/archive.rs). Here are the libraries that know the formats: each lists an
// archive's entries, decodes one, or writes a zip, when the Rust asks. No name, size or kind that they read is judged here.
namespace nanoarc {

template <class W>
void wire(W& w, ExtractResult& r) {
    w(r.err, r.dest, r.detail, r.extracted, r.existing, r.unsafe, r.links, r.encrypted, r.unsupported, r.badNames,
      r.rolledBack, r.needBytes, r.freeBytes, r.fitsWhenFree);
}
template <class W>
void wire(W& w, CompressResult& r) { w(r.err, r.zipPath, r.detail, r.links); }

namespace {

namespace nanoffi = android::nanoffi;

// The questions, as rust/crates/nano-ffi/src/archive.rs has them.
enum Question : uint32_t {
    kList = 1, kRead, kTotalKb, kTotal, kMoved, kRoom, kZipOpen, kZipBegin, kZipBytes, kZipEnd, kZipFinish, kZipClose
};

// An entry the Rust wants: its place in the list, its declared size, its name for the log, and how much memory the
// decoder may use in all.
struct Wanted {
    size_t number = 0;
    uint64_t size = 0;
    std::string name;
    uint64_t memory = 0;
};
template <class W>
void wire(W& w, Wanted& e) { w(e.number, e.size, e.name, e.memory); }

// Gets an entry's bytes as they are decoded, and gives them to the Rust; false: it wants no more. Those that it takes are
// also kept in *keep, when given.
class Taker {
  public:
    Taker(const nanoffi::Reply& to, std::vector<uint8_t>* keep) : mTo(to), mKeep(keep) {}
    bool some(const uint8_t* data, size_t size) const {
        if (!mTo.piece(data, size)) return false;
        if (mKeep) mKeep->insert(mKeep->end(), data, data + size);
        return true;
    }
    void all(std::vector<uint8_t> data) const {
        if (mTo.piece(data.data(), data.size()) && mKeep) *mKeep = std::move(data);
    }

  private:
    const nanoffi::Reply& mTo;
    std::vector<uint8_t>* const mKeep;
};

// One archive in one format.
class Library {
  public:
    // stop (may be null) ends what takes long.
    Library(const std::string& path, const std::atomic<bool>* stop) : mPath(path), mStop(stop) {}
    virtual ~Library() = default;
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    // Opens the archive and gives each entry, as archive/library.rs's Listed, until the Rust wants no more.
    virtual Err list(const nanoffi::Reply& to) = 0;
    // 7z: the memory free when it was opened, in kB, -1 when not known.
    virtual std::optional<int64_t> freeKb() const { return std::nullopt; }
    virtual Err read(const Wanted& e, const Taker& take) = 0;

  protected:
    template <class... T>
    static bool give(const nanoffi::Reply& to, const T&... field) {
        nanoffi::Out entry;
        entry(field...);
        return to.piece(entry.data(), entry.size());
    }
    const std::string mPath;
    const std::atomic<bool>* const mStop;
};

class TakeWriter final : public zip_archive::Writer {
  public:
    explicit TakeWriter(const Taker& take) : mTake(take) {}
    bool Append(uint8_t* buf, size_t n) override { return mTake.some(buf, n); }

  private:
    const Taker& mTake;
};

class ZipLibrary final : public Library {
  public:
    using Library::Library;
    ~ZipLibrary() override { if (mHandle) CloseArchive(mHandle); }

    Err list(const nanoffi::Reply& to) override {
        if (zipFileListMissing(mPath)) {   // libziparchive would end Nano
            ALOGW("zip: %s has files but no list of them", mPath.c_str());
            return Err::Corrupt;
        }
        // The handle exists even when opening fails, and must still be closed.
        const int32_t r0 = OpenArchive(mPath.c_str(), &mHandle);
        if (r0 == -10) return Err::NameEncoding;   // kInvalidEntryName (zip_error.h, not exported)
        if (r0 != 0) return access(mPath.c_str(), R_OK) == 0 ? Err::Corrupt : Err::Open;
        void* cookie = nullptr;
        if (StartIteration(mHandle, &cookie) != 0) return Err::Corrupt;
        ZipEntry64 ze;
        std::string name;
        int32_t r;
        while ((r = Next(cookie, &ze, &name)) == 0) {
            mEntries.push_back(ze);
            if (!give(to, Format::Zip, name, ze.uncompressed_length, ze.version_made_by, ze.unix_mode, ze.gpbf, ze.method,
                      ze.crc32)) break;
        }
        EndIteration(cookie);
        return r == -1 ? Err::None : Err::Corrupt;
    }

    // Does not compare the checksum.
    Err read(const Wanted& e, const Taker& take) override {
        TakeWriter writer(take);
        return ExtractToWriter(mHandle, &mEntries[e.number], &writer) == 0 ? Err::None : Err::Corrupt;
    }

  private:
    ZipArchiveHandle mHandle = nullptr;
    std::vector<ZipEntry64> mEntries;
};

// Every allocation the 7z decoder makes goes through here, and the live total is capped, so a header
// that declares absurd sizes (or a BCJ2 folder's extra buffers on top of a big block) gets a clean
// SZ_ERROR_MEM instead of an out-of-memory kill. The cap sits above the block's (solidBlockCap) so
// a block that passes the up-front check still has room for the file list and the decoder state. While
// the list is read there is no block yet, and the cap is far lower: the list is packed too, so a small
// file can declare a huge one.
constexpr uint64_t kSzOpenCap = 128ull << 20;
constexpr size_t kSzHeader = 16;   // keeps malloc's 16-byte alignment for the caller
struct SzMem {
    ISzAlloc vt;
    mutable uint64_t live = 0;
    uint64_t cap = kSzOpenCap;
};
void* szAlloc(ISzAllocPtr p, size_t size) {
    const SzMem* m = reinterpret_cast<const SzMem*>(p);
    if (size == 0 || size > m->cap - m->live) return nullptr;
    uint8_t* b = static_cast<uint8_t*>(malloc(size + kSzHeader));
    if (!b) return nullptr;
    memcpy(b, &size, sizeof(size));
    m->live += size;
    return b + kSzHeader;
}
void szFree(ISzAllocPtr p, void* addr) {
    if (!addr) return;
    uint8_t* b = static_cast<uint8_t*>(addr) - kSzHeader;
    size_t size;
    memcpy(&size, b, sizeof(size));
    reinterpret_cast<const SzMem*>(p)->live -= size;
    free(b);
}

// The start of /proc/meminfo (MemTotal is its first line, MemAvailable the third), "" when unreadable.
std::string meminfo() {
    FILE* f = fopen("/proc/meminfo", "re");
    if (!f) return std::string();
    char buf[1024];
    const size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    return std::string(buf, n);
}
// In kB, -1 when not known.
long memAvailableNow() {
    const long test = testMemAvailableKb().load(std::memory_order_relaxed);
    return test >= 0 ? test : android::lowmem::memAvailableKb(meminfo());
}
long memTotalNow() {
    const long test = testMemTotalKb().load(std::memory_order_relaxed);
    return test >= 0 ? test : android::lowmem::memTotalKb(meminfo());
}

// Sits under the look-ahead buffer so Cancel also stops a solid block mid-decode, which for a
// large block is many seconds of work with no other point to check.
struct CancelStream {
    ISeekInStream vt;
    const ISeekInStream* inner;
    const std::atomic<bool>* cancel;
};
SRes cancelRead(const ISeekInStream* p, void* buf, size_t* size) {
    const CancelStream* s = reinterpret_cast<const CancelStream*>(p);
    if (s->cancel && s->cancel->load(std::memory_order_relaxed)) return SZ_ERROR_PROGRESS;
    return s->inner->Read(s->inner, buf, size);
}
SRes cancelSeek(const ISeekInStream* p, Int64* pos, ESzSeek origin) {
    const CancelStream* s = reinterpret_cast<const CancelStream*>(p);
    return s->inner->Seek(s->inner, pos, origin);
}

// The SDK's checksum table, made once.
void needCrcTable() {
    static std::once_flag once;
    std::call_once(once, CrcGenerateTable);
}

class SevenZLibrary final : public Library {
  public:
    using Library::Library;
    ~SevenZLibrary() override {
        szFree(&mMem.vt, mBlock);
        if (mDbOpen) SzArEx_Free(&mDb, &mMem.vt);
        if (mFileOpen) File_Close(&mFile.file);
    }

    Err list(const nanoffi::Reply& to) override {
        needCrcTable();
        File_Construct(&mFile.file);
        if (InFile_Open(&mFile.file, mPath.c_str()) != 0) return Err::Open;
        mFileOpen = true;
        FileInStream_CreateVTable(&mFile);
        mCancel.vt.Read = cancelRead;
        mCancel.vt.Seek = cancelSeek;
        mCancel.inner = &mFile.vt;
        mCancel.cancel = mStop;
        LookToRead2_CreateVTable(&mLook, False);
        mLookBuf.resize(1 << 18);
        mLook.buf = mLookBuf.data();
        mLook.bufSize = mLookBuf.size();
        mLook.realStream = &mCancel.vt;
        LookToRead2_Init(&mLook);
        SzArEx_Init(&mDb);
        const SRes r = SzArEx_Open(&mDb, &mLook.vt, &mMem.vt, &mMem.vt);   // frees itself on failure
        if (r != SZ_OK) {
            ALOGW("7z: open %s failed: %d", mPath.c_str(), r);
            return r == SZ_ERROR_UNSUPPORTED ? Err::Unsupported
                 : r == SZ_ERROR_PROGRESS    ? Err::Cancelled
                 : r == SZ_ERROR_READ        ? Err::Open
                 : r == SZ_ERROR_MEM         ? Err::TooBig
                                             : Err::Corrupt;
        }
        mDbOpen = true;
        mFreeKb = memAvailableNow();
        std::vector<UInt16> name;
        for (UInt32 i = 0; i < mDb.NumFiles; i++) {
            name.assign(1, 0);
            if (mDb.FileNameOffsets) {   // null for an archive without names, where the SDK would read there
                name.resize(SzArEx_GetFileNameUtf16(&mDb, i, nullptr) + 1);
                SzArEx_GetFileNameUtf16(&mDb, i, name.data());
            }
            const std::string utf16(reinterpret_cast<const char*>(name.data()), name.size() * sizeof(UInt16));
            std::optional<UInt32> attributes;
            if (SzBitWithVals_Check(&mDb.Attribs, i)) attributes = mDb.Attribs.Vals[i];
            std::optional<Block> block;
            if (mDb.FileToFolder[i] != kNoFolder) block = blockOf(mDb.FileToFolder[i]);
            if (!give(to, Format::SevenZip, utf16, SzArEx_GetFileSize(&mDb, i), SzArEx_IsDir(&mDb, i) != 0, attributes,
                      block)) break;
        }
        return Err::None;
    }

    std::optional<int64_t> freeKb() const override { return mFreeKb; }

    // Decodes the entry's solid block, or keeps the one already decoded, and gives the entry's bytes in it at once.
    Err read(const Wanted& e, const Taker& take) override {
        mMem.cap = e.memory;
        size_t offset = 0, got = 0;
        const SRes r = SzArEx_Extract(&mDb, &mLook.vt, (UInt32)e.number, &mBlockIndex, &mBlock, &mBlockSize, &offset,
                                      &got, &mMem.vt, &mMem.vt);
        if (r != SZ_OK) {
            // A failed decode leaves a half-filled block marked as cached.
            szFree(&mMem.vt, mBlock);
            mBlock = nullptr;
            mBlockIndex = kNoFolder;
            if (r == SZ_ERROR_PROGRESS) return Err::Cancelled;
            if (r == SZ_ERROR_UNSUPPORTED) return Err::Method;
            if (r == SZ_ERROR_MEM) return Err::NoMemory;
            ALOGW("7z: extracting %s failed: %d", e.name.c_str(), r);
            return Err::Corrupt;
        }
        take.some(mBlock + offset, got);
        return Err::None;
    }

  private:
    static constexpr UInt32 kNoFolder = 0xFFFFFFFFu;
    // Its number (a "folder" to the SDK), its size, and its coders' methods where they can be read.
    using Block = std::tuple<UInt32, UInt64, std::optional<std::vector<UInt64>>>;

    Block blockOf(UInt32 number) const {
        CSzFolder f;
        CSzData sd;
        sd.Data = mDb.db.CodersData + mDb.db.FoCodersOffsets[number];
        sd.Size = mDb.db.FoCodersOffsets[number + 1] - mDb.db.FoCodersOffsets[number];
        std::optional<std::vector<UInt64>> methods;
        if (SzGetNextFolderItem(&f, &sd) == SZ_OK) {
            methods.emplace();
            for (UInt32 c = 0; c < f.NumCoders; c++) methods->push_back(f.Coders[c].MethodID);
        }
        return {number, SzAr_GetFolderUnpackSize(&mDb.db, number), std::move(methods)};
    }

    SzMem mMem{{szAlloc, szFree}};
    CFileInStream mFile;
    CLookToRead2 mLook;
    CSzArEx mDb;
    CancelStream mCancel;
    std::vector<Byte> mLookBuf;
    bool mFileOpen = false, mDbOpen = false;
    int64_t mFreeKb = -1;
    UInt32 mBlockIndex = kNoFolder;
    Byte* mBlock = nullptr;
    size_t mBlockSize = 0;
};

#ifdef NANO_FEATURE_ARCHIVE_RAR
// RAR through the build's RAR reader (NanoArchive.h, nanoarc::rar), for comic book manuals: entries into memory only.
class RarLibrary final : public Library {
  public:
    using Library::Library;
    ~RarLibrary() override { rar::close(mReader); }

    Err list(const nanoffi::Reply& to) override {
        std::vector<rar::Item> items;
        Err err = Err::Open;
        mReader = rar::open(mPath, &items, &err, mStop);
        if (!mReader) return err == Err::None ? Err::Open : err;
        for (const rar::Item& i : items)
            if (!give(to, Format::Rar, i.name, i.size, i.isDir, i.isLink, i.encrypted, i.unsupported)) break;
        return Err::None;
    }

    Err read(const Wanted& e, const Taker& take) override {
        std::vector<uint8_t> data;
        const Err err = rar::load(mReader, e.number, e.size, &data);
        if (err == Err::None) take.all(std::move(data));
        return err;
    }

  private:
    rar::Reader* mReader = nullptr;
};
#endif

// Null, with *err: nothing here reads the format.
std::unique_ptr<Library> libraryFor(Format fmt, const std::string& path, const std::atomic<bool>* stop, Err* err) {
    *err = Err::None;
    switch (fmt) {
        case Format::Zip:      return std::make_unique<ZipLibrary>(path, stop);
        case Format::SevenZip: return std::make_unique<SevenZLibrary>(path, stop);
#ifdef NANO_FEATURE_ARCHIVE_RAR
        case Format::Rar:      return std::make_unique<RarLibrary>(path, stop);
#else
        case Format::Rar:      *err = Err::Rar; return nullptr;
#endif
        case Format::None:     break;
    }
    *err = Err::Open;
    return nullptr;
}

// Answers a question about an archive; false for another one. What is read is also kept in *keep, when given.
bool answerArchive(Library& library, uint32_t which, nanoffi::In& in, nanoffi::Reply& out,
                   std::vector<uint8_t>* keep = nullptr) {
    switch (which) {
        case kList: {
            const Err err = library.list(out);
            out(err, library.freeKb());
            return true;
        }
        case kRead: {
            const Wanted wanted = in.take<Wanted>();
            if (keep) keep->reserve((size_t)std::min<uint64_t>(wanted.size, 64 << 20));
            out(library.read(wanted, Taker(out, keep)));
            return true;
        }
        case kTotalKb: out((int64_t)memTotalNow()); return true;
        default: return false;
    }
}

// Answers a question about how far something is.
void answerProgress(Progress& prog, uint32_t which, nanoffi::In& in) {
    const uint64_t bytes = in.take<uint64_t>();
    if (which == kTotal) prog.total.store(bytes, std::memory_order_relaxed);
    else prog.done.fetch_add(bytes, std::memory_order_relaxed);
    if (prog.notify) prog.notify();
}

// The zip that Compress writes. Each step answers the error number of what failed, or nothing.
class ZipOut {
  public:
    ~ZipOut() { close(false); }

    // The descriptor is this object's from here on.
    std::optional<int> open(int fd) {
        mFile = fdopen(fd, "wb");
        if (!mFile) {
            const int e = errno;
            ::close(fd);
            return e;
        }
        mWriter = std::make_unique<ZipWriter>(mFile);
        return std::nullopt;
    }
    std::optional<int> begin(const std::string& name, bool folder, time_t modified) {
        // Level 6 rather than ZipWriter's default 9: far faster on these cores for a few percent.
        const size_t flags = folder ? 0 : ZipWriter::kCompress | ZipWriter::kDefaultCompression;
        return done(mWriter->StartEntryWithTime(name, flags, modified));
    }
    std::optional<int> bytes(const std::vector<uint8_t>& data) { return done(mWriter->WriteBytes(data.data(), data.size())); }
    std::optional<int> end() { return done(mWriter->FinishEntry()); }
    std::optional<int> finish() { return done(mWriter->Finish()); }
    std::optional<int> close(bool keep) {
        mWriter.reset();
        if (!mFile) return std::nullopt;
        std::optional<int> error;
        // On its drive before it is called done: the player may delete the source next.
        if (keep && (fflush(mFile) != 0 || fsync(fileno(mFile)) != 0)) error = errno;
        if (fclose(std::exchange(mFile, nullptr)) != 0 && !error) error = errno;
        return error;
    }

  private:
    // ZipWriter fails with errno still set by the fwrite that failed.
    static std::optional<int> done(int32_t result) { return result == 0 ? std::nullopt : std::optional<int>(errno); }

    FILE* mFile = nullptr;
    std::unique_ptr<ZipWriter> mWriter;
};

}  // namespace

struct Archive {
    Archive(std::unique_ptr<Library> l, Format fmt)
        : library(std::move(l)),
          host([this](uint32_t which, nanoffi::In& in, nanoffi::Reply& out) {
              answerArchive(*library, which, in, out, keep);
          }),
          self(nano_ffi_archive_open, nano_ffi_archive_close, &host, fmt) {}

    std::unique_ptr<Library> library;
    std::vector<uint8_t>* keep = nullptr;   // where readEntry wants the bytes
    nanoffi::Host host;
    nanoffi::Object self;
};

Format formatFromName(const std::string& name) { return nanoffi::call<Format>(nano_ffi_archive_format_of_name, name); }

Format formatFromMagic(const uint8_t* p, size_t n) {
    // The longest one is 6 bytes.
    return nanoffi::call<Format>(nano_ffi_archive_format_of_start, std::vector<uint8_t>(p, p + std::min<size_t>(n, 8)));
}

Format formatFromContent(const std::string& path) {
    return nanoffi::call<Format>(nano_ffi_archive_format_of_file, path);
}

// The formats libraryFor has a Library for.
bool canRead(Format fmt) {
#ifdef NANO_FEATURE_ARCHIVE_RAR
    if (fmt == Format::Rar) return true;
#endif
    return fmt == Format::Zip || fmt == Format::SevenZip;
}

Index readIndex(const std::string& archive) { return readIndex(archive, formatFromName(archive)); }

Index readIndex(const std::string& archive, Format fmt) {
    Index idx;
    closeArchive(openArchive(archive, fmt, &idx));
    return idx;
}

Archive* openArchive(const std::string& archive, Format fmt, Index* idx, const std::atomic<bool>* stop) {
    *idx = Index();
    std::unique_ptr<Library> library = libraryFor(fmt, archive, stop, &idx->err);
    if (!library) return nullptr;
    auto a = std::make_unique<Archive>(std::move(library), fmt);
    std::tie(idx->err, idx->entries) = a->self.call<std::pair<Err, std::vector<Entry>>>(nano_ffi_archive_list);
    return idx->err == Err::None ? a.release() : nullptr;
}

void closeArchive(Archive* a) { delete a; }

EntryData readEntry(Archive* a, const std::string& inner, uint64_t maxBytes, uint64_t maxBlock) {
    EntryData res;
    if (!a) {
        res.err = Err::Open;
        return res;
    }
    a->keep = &res.data;
    std::tie(res.err, res.lowMemory) =
        a->self.call<std::pair<Err, bool>>(nano_ffi_archive_read, inner, maxBytes, maxBlock);
    a->keep = nullptr;
    if (res.err != Err::None) res.data.clear();
    return res;
}

EntryData readEntry(const std::string& archive, Format fmt, const std::string& inner, uint64_t maxBytes,
                    uint64_t maxBlock) {
    Index idx;
    const ArchivePtr a(openArchive(archive, fmt, &idx));
    if (!a) {
        EntryData res;
        res.err = idx.err;
        return res;
    }
    return readEntry(a.get(), inner, maxBytes, maxBlock);
}

ExtractResult extract(const std::string& archive, const std::string& inner, const std::string& dest,
                      bool newFolder, Progress& prog) {
    ExtractResult res;
    const Format fmt = formatFromName(archive);
    // The File Explorer refuses RAR on every build, also on one that reads it into memory.
    std::unique_ptr<Library> library = fmt == Format::Rar ? nullptr : libraryFor(fmt, archive, &prog.cancel, &res.err);
    if (!library) {
        if (fmt == Format::Rar) res.err = Err::Rar;
        return res;
    }
    const nanoffi::Host host(
        [&](uint32_t which, nanoffi::In& in, nanoffi::Reply& out) {
            if (answerArchive(*library, which, in, out)) return;
            if (which == kRoom) {
                const uint64_t need = in.take<uint64_t>(), free = in.take<uint64_t>();
                ALOGI("extract %s: %llu bytes needed, %llu free", archive.c_str(), (unsigned long long)need,
                      (unsigned long long)free);
                return;
            }
            answerProgress(prog, which, in);
        },
        &prog.cancel);
    return nanoffi::call<ExtractResult>(nano_ffi_archive_extract, host, nanoshared::Places(), fmt, inner, dest, newFolder);
}

CompressResult compressToZip(const std::string& src, Progress& prog) {
    ZipOut zip;
    const nanoffi::Host host(
        [&](uint32_t which, nanoffi::In& in, nanoffi::Reply& out) {
            switch (which) {
                case kZipOpen: out(zip.open(in.take<int>())); break;
                case kZipBegin: {
                    const auto [name, folder, modified] = in.take<std::tuple<std::string, bool, int64_t>>();
                    out(zip.begin(name, folder, (time_t)modified));
                    break;
                }
                case kZipBytes: out(zip.bytes(in.take<std::vector<uint8_t>>())); break;
                case kZipEnd: out(zip.end()); break;
                case kZipFinish: out(zip.finish()); break;
                case kZipClose: out(zip.close(in.take<bool>())); break;
                default: answerProgress(prog, which, in);
            }
        },
        &prog.cancel);
    return nanoffi::call<CompressResult>(nano_ffi_archive_compress, host, src);
}

}  // namespace nanoarc
