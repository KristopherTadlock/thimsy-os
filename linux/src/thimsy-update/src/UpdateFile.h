// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The update file (linux/docs/update.md, "The update file"): a POSIX ustar archive,
// thimsy-linux-<version>-<device>.update.tar, written by tools/mkupdate.py from the release build
// (board/<family>/post-image.d/50-update-file.sh). Its members, in this order:
//
//   manifest     key=value lines (below), UTF-8, '#' comments
//   uboot.itb    optional: the U-Boot the uboot entry holds
//   boot.img     the boot entry's contents (fit.py's header and FIT)
//   root.erofs   the root entry's EROFS
//
// The manifest:
//
//   format=1
//   device=<device id>          ro.thimsy.device.id of the units it installs on
//   family=<family>             ro.thimsy.family
//   version=<version>           ro.thimsy.version it installs
//   release=<release name>      optional ("test 48")
//   commit=<7 hex>              optional
//   signature=none              the slot the security audit fills; any other value is refused
//                               until thimsy-update knows that scheme
//   image.<name>.file=<member>  for name in uboot, boot, root (uboot optional)
//   image.<name>.size=<bytes>
//   image.<name>.sha256=<64 hex>
//
// Unknown keys are ignored, so a later format can add some. Nothing is unpacked: thimsy-update
// streams each image from the archive straight into its spare half, hashing it on the way.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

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
bool readTar(int fd, uint64_t fileSize, std::vector<TarMember>* out, std::string* err);

struct ImageSpec {
    std::string name;     // uboot, boot, root: the GPT entry it replaces
    std::string member;   // its archive member
    uint64_t size = 0;
    std::string sha256;
    uint64_t offset = 0;  // in the update file, from the archive
};

struct Manifest {
    int format = 0;
    std::string device, family, version, release, commit, signature;
    std::vector<ImageSpec> images;   // in the order uboot, boot, root (those present)

    const ImageSpec* image(const std::string& name) const;
};

// The manifest's text into *out. Checks the format, the required keys and every image's fields;
// false with *err (a short reason the docs list) otherwise.
bool parseManifest(const std::string& text, Manifest* out, std::string* err);

// The whole file: the member list, the manifest (the first member), and each image's member found
// with its size equal to the manifest's. The largest manifest read is 64 KiB.
bool openUpdateFile(const std::string& path, Manifest* out, std::string* err);

}  // namespace update
}  // namespace thimsy
