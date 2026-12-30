// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The update file, format 2 (linux/docs/update.md, "The update file"): a POSIX ustar archive written by
// tools/mkupdate.py. One of two kinds:
//
//   thimsy-linux-<from>-to-<to>-<device>.update.tar    a step: the blocks that changed since <from>
//   thimsy-linux-<version>-full-<device>.update.tar    whole: every block, from any version
//
// Its members, in this order:
//
//   manifest     key=value lines (below), UTF-8, '#' comments
//   programs.json   the new system's list of its programs on the games drive, as it is in that system; not
//                there when it has none (docs/programs.md)
//   root.map     what the new system is made of (BlockMap.h)
//   boot.img     the boot half: the start system and the kernel (tools/fit.py). A step whose boot half
//                did not change leaves it out: the running one is copied
//   root.blocks  the update's own blocks of the system, 4 KiB each
//   programs/<folder>/<file>   the programs' files: all of them, or in a step those the old release did not have
//
// The manifest:
//
//   format=2
//   kind=step | whole
//   layout=<name>               the card layout it is for (/usr/share/thimsy/card-layout)
//   device=, family=, version=  as ro.thimsy.*; release= and commit= optional
//   needs=<words>               what the updater must know to install it; "programs" is the one word known
//                               here, any other is refused
//   programs.size=, programs.sha256=    of programs.json
//   loader=<number>             the lowest U-Boot (thimsy.loader=N) it runs with; optional
//   signature=none              the slot the security audit fills; any other value is refused
//   from.version=, from.root.size=, from.root.sha256=     a step's: the system it starts from
//   root.size=, root.sha256=    the new system
//   root.map.sha256=, root.blocks.sha256=
//   boot.size=, boot.sha256=    the new boot half's image, whether boot.img is there or not
//
// Other keys are ignored. Format 1 (two whole images, for cards with two systems) is refused.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "BlockMap.h"
#include "Disk.h"

namespace thimsy {
namespace update {

// A member of the archive: where its data starts in the file, and its size.
struct TarMember {
    std::string name;
    uint64_t offset = 0;
    uint64_t size = 0;
};

// Reads the archive's member list (ustar headers with their checksums; regular files only; stops at
// the end-of-archive block). False with *err for anything else.
bool readTar(const Disk& file, std::vector<TarMember>* out, std::string* err);

struct Manifest {
    bool whole = false;
    std::string layout, device, family, version, release, commit, signature;
    uint32_t loader = 0;
    std::string fromVersion, fromSha;
    uint64_t fromSize = 0;
    uint64_t rootSize = 0, bootSize = 0;
    std::string rootSha, mapSha, blocksSha, bootSha;
    uint64_t programsSize = 0;   // 0: the new system has no list of programs
    std::string programsSha;
};

// The manifest's text into *out. False with *err, whose first word is the reason (docs/update.md,
// "Reasons"): format, layout (format 1), needs.
bool parseManifest(const std::string& text, Manifest* out, std::string* err);

struct UpdateFile {
    std::string path;
    Manifest m;
    std::unique_ptr<Disk> file;
    BlockMap map;
    uint64_t blocksOffset = 0, blocksBytes = 0;
    bool hasBoot = false;
    uint64_t bootOffset = 0;
    std::string programList;            // programs.json, "" when there is none
    std::vector<TarMember> programs;    // named as below Linux/opt, <folder>/<file>
    const TarMember* program(const std::string& path, uint64_t size) const;   // nullptr: not in this file
};

// Opens the file and checks its shape: the member list, the manifest, the block map and every size.
// The blocks and boot.img are not read. False with *err as above, or nofile, or damaged.
bool openUpdateFile(const std::string& path, UpdateFile* out, std::string* err);
// The same for a file that is open already.
bool openUpdateFile(std::unique_ptr<Disk> file, UpdateFile* out, std::string* err);

}  // namespace update
}  // namespace thimsy
