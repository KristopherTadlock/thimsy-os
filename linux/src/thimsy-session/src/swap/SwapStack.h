// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Compressed memory with a file on the games drive behind it (DECISIONS.md CU-MEMORY;
// linux/docs/session.md "Compressed memory and the swap file"):
//
//   /dev/zram0                    the swap area, compressed, as large as the memory
//    -> dm "thimsy-swap"          encrypts, with a key nobody keeps
//    -> dm "thimsy-swap-room"     the start goes to the file, the rest is an error
//    -> /dev/loopN                without the page cache
//    -> <drive>/.thimsy-swap/pages
//
// zram writes to the lowest free block, so the file only needs to be as long as what is in it. It
// grows and shrinks by changing the room's table; everything above keeps its size.
//
// Each command first asks the kernel how things stand and finishes or takes back what an earlier run
// left half done, so the program may be killed at any moment.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include "swap/SwapSys.h"

namespace thimsy {
namespace swap {

constexpr const char* kCryptName = "thimsy-swap";
constexpr const char* kRoomName = "thimsy-swap-room";

struct Status {
    bool on = false;          // the swap area is in use
    bool backing = false;     // old pages can go to a card
    int64_t area = 0;         // bytes
    int64_t file = 0;         // bytes the room gives to the file
    int64_t usedBlocks = 0;
    int64_t peakBlocks = 0;
    int64_t wroteBlocks = 0;  // since the area was made
    int64_t stored = 0;       // bytes of pages in the area, on the card or not
    int64_t mem = 0;          // bytes of memory the compressed part takes
    unsigned loop = 0;
    std::string drive;
    bool gaveBack = false;    // the file was cut because the drive was short
};

struct WriteOrder {
    int64_t budget = 0;              // bytes, for levels 1 and 2
    int64_t urgent = 0;              // bytes, for level 3
    std::vector<int64_t> ages;       // what to ask the kernel for, one for each of swapplan::kAges; 0: skip
    int64_t maxMs = 60 * 1000;
};

class SwapStack {
 public:
    explicit SwapStack(SwapSys& sys) : sys_(sys) {}

    // Each returns false with why(). result() is the one line main prints.
    bool start();
    // The drive that may hold the file: its folder and the cover. No file yet.
    bool place(const std::string& drive);
    // Old pages to the card, a step at a time, until there is enough memory or nothing more to do.
    bool writeOld(const WriteOrder& order);
    // Cuts the file to what is in use; an empty one goes.
    bool trim(bool driveShort);
    // Reads everything back, deletes the file and starts afresh with a new key.
    bool fold();
    // As fold, and lets the drive go: the cover and the folder too.
    bool release();
    // The end of the system: nothing of it is left on the games drive, so that can be closed. Everything
    // is read back and taken down when a file is in use; an area in memory alone stays for the reset.
    bool off();
    bool status();

    const std::string& why() const { return why_; }
    std::string result(bool ok) const;
    const Status& now() const { return now_; }

 private:
    enum class Step { Wrote, Nothing, Failed, Unknown };   // Unknown: the kernel does not know the order

    bool fail(const std::string& what, int e);
    bool look();             // now_ from the kernel
    bool mend();             // after look(): half-done work
    void readNote();
    bool writeNote();
    int64_t freeMemory();
    bool readStats();
    bool build();            // the area, from nothing
    bool buildBacking(int64_t area);
    bool tearDown();         // the area is not in use: zram, the devices, the file
    bool tearDownDevices();
    bool deleteFile();       // the one on the drive, if there is a drive and a file
    bool onlyInMemory();     // after look(): the kernel says that nothing holds a file
    bool setRoom(int64_t file, unsigned loop);
    bool grow(int64_t file);
    bool shrink(int64_t file);
    bool openDrive();
    bool makeRoomFor(int64_t blocks);
    Step writeStep(const std::string& what, int64_t blocks, int64_t* wrote);
    bool swapOff();
    int patient(int (SwapStack::*call)());   // tries again while it says EBUSY
    int resetZram();
    int removeCrypt();
    int removeRoom();

    SwapSys& sys_;
    Status now_;
    std::string why_;
    std::string note_;       // why the card is not used, or what ended the writing
    int64_t wrote_ = 0;      // bytes, by this run
    bool driveOpen_ = false;
};

}  // namespace swap
}  // namespace thimsy
