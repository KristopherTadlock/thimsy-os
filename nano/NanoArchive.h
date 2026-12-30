// Archive reading, extraction and zip creation for the File Explorer.
//
// Zip goes through libziparchive (read) and ZipWriter (create, deflate); 7z through the LZMA SDK
// decoder in liblzma: those are asked from NanoArchive.cpp. The rules below are Rust,
// rust/crates/nano-core/src/archive.rs. Everything here is self-contained and touches no NanoMenu state, so it can
// run on a detached worker: the caller shares a Progress block with it and nothing else.
//
// Archives are untrusted input. Entry names that are absolute or contain ".." are skipped, links
// are skipped, files are only ever created (O_CREAT|O_EXCL|O_NOFOLLOW) through directories opened
// without following links, an entry is never written past its declared size, and a 7z solid block
// (which the SDK decodes whole into memory) larger than the memory free at the opening allows
// (NanoArchiveMem.h) is refused up front, and the decoder's memory as a whole is capped just above that.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace nanoarc {

enum class Format { None, Zip, SevenZip, Rar };
Format formatFromName(const std::string& name);   // by extension
// The format an archive's first bytes announce: zip ("PK\3\4", or "PK\5\6" for an empty one), 7z
// ("7z\xBC\xAF\x27\x1C") or RAR ("Rar!\x1A\x07", RAR 4 and 5); None for anything else, or too few bytes.
Format formatFromMagic(const uint8_t* p, size_t n);
// The same for a file's first bytes; None when it is not a regular file or can't be read.
Format formatFromContent(const std::string& path);
// Whether this back end reads the format: zip and 7z, and RAR only where the build has a RAR reader
// (NANO_FEATURE_ARCHIVE_RAR: Linux, for comic book manuals; see nanoarc::rar below). Without one, RAR
// is refused (Err::Rar), as on Android.
bool canRead(Format fmt);

enum class Err {
    None,
    Open,          // the archive or a source could not be opened; readEntry: no such file in it
    Corrupt,       // damaged, not a valid archive, or an entry did not match its declared size or (when
                   // extracted) its checksum
    NameEncoding,  // a zip whose names are not UTF-8 (CP437, Shift-JIS...), which libziparchive refuses
    Unsupported,   // a 7z whose file list needs a method the decoder lacks (usually encrypted names)
    Rar,
    Encrypted,     // every selected file is password-protected
    Method,        // every selected file uses an unsupported compression method
    BlockTooBig,   // a 7z solid block over what the free memory allows; nothing was written
    NoMemory,      // the 7z decoder hit its overall memory cap part way
    NoSpaceCheck,  // the free-space pre-check failed; nothing was written
    NoSpace,       // the destination filled up part way
    Write,
    Read,
    NoFreeName,
    TooBig,        // Compress: over ZipWriter's limits (no zip64), 4 GB or 65,535 entries; readEntry:
                   // over maxBytes; opening or extracting: a list longer than is held in memory
    BadName,       // a name ZipWriter cannot store (not valid UTF-8)
    TmpfsDest,     // the zip would land on a RAM-backed folder (a storage root or a share's parent)
    Link,          // Compress was asked to zip a link
    Cancelled,
    Nothing,       // extract: no file or folder of the selection could be extracted, or none is there
};

// Shared between the worker and the UI. total stays 0 until the work is sized.
struct Progress {
    std::atomic<uint64_t> done{0};
    std::atomic<uint64_t> total{0};
    std::atomic<bool> cancel{false};
    void (*notify)() = nullptr;   // called from the worker whenever done moves
};

struct Entry { std::string path; uint64_t size = 0; bool isDir = false; bool isLink = false; };
template <class W>
void wire(W& w, Entry& e) { w(e.path, e.size, e.isDir, e.isLink); }   // NanoFfiWire.h
struct Index { Err err = Err::None; std::vector<Entry> entries; };

// The archive's entries with cleaned names ("a/b", no trailing slash). Unsafe names are left out.
Index readIndex(const std::string& archive);
// The same for an archive whose name does not give its format (a comic book's .cbz is a zip).
Index readIndex(const std::string& archive, Format fmt);

// One file entry (a path as readIndex gives it) read into memory, for a caller that shows it rather
// than extracting it: a comic book manual's page. Nothing is read when the entry is over maxBytes
// (TooBig) or a 7z would decode a solid block over maxBlock to reach it, or over what the memory free
// when the archive was opened allows (BlockTooBig; lowMemory tells the second, or a decoder that ran out
// of memory, where closing games can help). Link for a link, Encrypted or Method for an entry the
// decoder can't read, Open when there is no such file, Corrupt when it does not match its declared
// size; data is empty then.
struct EntryData {
    Err err = Err::None;
    std::vector<uint8_t> data;
    bool lowMemory = false;
};
EntryData readEntry(const std::string& archive, Format fmt, const std::string& inner, uint64_t maxBytes,
                    uint64_t maxBlock);

// An archive kept open to read its entries one at a time, for as long as the caller shows them (a
// comic book manual's pages), so a read does not open the archive again: a 7z keeps the last solid
// block it decoded, and the next entry in that block is read without decoding it again. Opaque; used
// by one thread at a time.
struct Archive;
// Opens the archive as fmt and lists its entries in *idx as readIndex does; nullptr, with idx->err
// set, when it can't be opened. stop (may be null) outlives the archive: once it is true, opening it and
// reading from it end early with Cancelled where they would take long (a 7z's solid block, a RAR).
Archive* openArchive(const std::string& archive, Format fmt, Index* idx,
                     const std::atomic<bool>* stop = nullptr);
// One file entry of an open archive into memory, by the rules of readEntry above; Open for a null one.
EntryData readEntry(Archive* a, const std::string& inner, uint64_t maxBytes, uint64_t maxBlock);
// Closes the archive and frees what it holds (a 7z's decoded block). A null one is fine.
void closeArchive(Archive* a);
struct ArchiveCloser {
    void operator()(Archive* a) const { closeArchive(a); }
};
using ArchivePtr = std::unique_ptr<Archive, ArchiveCloser>;

struct ExtractResult {
    Err err = Err::None;
    std::string dest;     // where it went: the created folder when newFolder was set
    std::string detail;   // for Write: the file and the reason
    int extracted = 0, existing = 0, unsafe = 0, links = 0, encrypted = 0, unsupported = 0;
    int badNames = 0;          // names the destination refuses (exFAT "a:b"), or too long for a path
    bool rolledBack = false;   // newFolder: a failure or cancel removed everything this run wrote
    uint64_t needBytes = 0, freeBytes = 0;   // NoSpaceCheck; BlockTooBig: the block's size, and the limit
    bool fitsWhenFree = false;   // BlockTooBig: with games and apps closed this device might unpack it
};

// Extracts `inner` (an entry path from readIndex, file or folder; "" = everything) from the archive.
// A selected file or folder lands under its own name, so "a/b" extracts as dest/b. With newFolder,
// dest is created, taking the first free name of "dest", "dest (2)", ...; if that extraction then
// fails or is cancelled, the folder and everything this run put in it are removed again. Otherwise
// dest must exist and existing files in it are skipped, never overwritten. The files are on their drive
// when it returns with None.
ExtractResult extract(const std::string& archive, const std::string& inner, const std::string& dest,
                      bool newFolder, Progress& prog);

struct CompressResult {
    Err err = Err::None;
    std::string zipPath;
    std::string detail;   // the file a Read / BadName / Write error is about
    int links = 0;        // links inside a folder are skipped: ZipWriter cannot store them
};

// Zips a file or folder (deflate) to "<name>.zip" beside it, or "<name> (2).zip", ... if taken. A file
// that changes its size meanwhile fails it (Read). The zip is on its drive when it returns with None.
CompressResult compressToZip(const std::string& src, Progress& prog);

// A RAR reader from outside this file, for .cbr comic book manuals (OA-42; CU-PDF). A build defines
// NANO_FEATURE_ARCHIVE_RAR when it links one: Linux's, on libarchive (nano/platform/linux/
// ArchiveRar.cpp, built with NANO_WITH_PDF). Android has none and never defines it, so RAR stays
// refused there. NanoArchive.cpp wraps the reader in its RAR Source, so the rules above hold for RAR
// as for zip and 7z: names are cleaned, links are left out, readEntry's caps apply. RAR is read into
// memory only: extract() refuses it (Err::Rar) on every build, so the File Explorer's RAR refusal
// stays the same on both (OA-42: RAR in the explorer is not part of the alpha).
namespace rar {

// One entry as the archive lists it (its raw name; NanoArchive.cpp cleans it).
struct Item {
    std::string name;
    uint64_t size = 0;
    bool isDir = false;
    bool isLink = false;       // a link or any other file that is not a regular one
    bool encrypted = false;
    bool unsupported = false;  // the size is not known up front, so it can't be read safely
};

// An open RAR. Opaque; used by one thread at a time.
struct Reader;

// Opens path as a RAR (4 or 5) and lists its entries, in archive order, into *items. nullptr, with
// *err set (Open, Corrupt, Encrypted for a RAR whose headers are encrypted, TooBig for a list past
// the reader's caps), when it can't be read. stop as openArchive's.
Reader* open(const std::string& path, std::vector<Item>* items, Err* err,
             const std::atomic<bool>* stop = nullptr);
// Entry `index` of open's list into *out: never more than `size` bytes (its listed size), Corrupt
// when it is not exactly that size, Encrypted or Method when the decoder can't read it.
Err load(Reader* r, size_t index, uint64_t size, std::vector<uint8_t>* out);
// Closes the reader. A null one is fine.
void close(Reader* r);

}  // namespace rar

}  // namespace nanoarc
