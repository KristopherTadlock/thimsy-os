// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Kernel uevents: a NETLINK_KOBJECT_UEVENT socket on a device; on fake hardware a FIFO (and a
// replay file read once at start) carrying the same messages as text, one record per block:
//
//   add@/devices/platform/mmc1/block/mmcblk1/mmcblk1p5
//   ACTION=add
//   SUBSYSTEM=block
//   DEVNAME=mmcblk1p5
//   DEVTYPE=partition
//   PARTN=5
//   <blank line>
//
// Both are parsed by libthimsy's parseUevent (the text form is turned into the kernel's
// NUL-separated one first).
//
// The subsystem filter: the session wants block and input, and session modules (core/Module.h) add
// the subsystems they declare (drm, power_supply, extcon, udc ...). Events of any other subsystem
// are dropped as they are read, before libthimsy parses them (a netlink datagram's SUBSYSTEM field is
// found without parsing the rest), so a busy subsystem nobody asked for costs one scan per event.
// An empty filter passes everything.
#pragma once

#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

class SubsystemFilter {
 public:
    SubsystemFilter() = default;
    explicit SubsystemFilter(std::set<std::string> wanted) : wanted_(std::move(wanted)) {}
    void add(const std::string& subsystem) { wanted_.insert(subsystem); }
    bool empty() const { return wanted_.empty(); }
    // True when the filter is empty or names the subsystem.
    bool wants(std::string_view subsystem) const;
    const std::set<std::string>& wanted() const { return wanted_; }

 private:
    std::set<std::string> wanted_;
};

// The SUBSYSTEM value of a raw kernel message ("ACTION@DEVPATH\0KEY=VALUE\0..."), without parsing
// the rest; empty when it has none.
std::string_view rawSubsystem(const char* buf, size_t len);

class UeventSource {
 public:
    virtual ~UeventSource() = default;
    virtual int fd() const = 0;
    // Reads what is ready (non-blocking). False on an unrecoverable error. Events the filter does
    // not want are not returned.
    virtual bool read(std::vector<Uevent>* out) = 0;
    // How often the kernel said events were lost (a full receive buffer) since the last call.
    unsigned takeOverflows() { return std::exchange(overflows_, 0u); }
    void setFilter(SubsystemFilter f) { filter_ = std::move(f); }
    const SubsystemFilter& filter() const { return filter_; }

 protected:
    SubsystemFilter filter_;
    unsigned overflows_ = 0;
};

std::unique_ptr<UeventSource> openNetlink(std::string* err);
// fifoPath: created if missing.
std::unique_ptr<UeventSource> openUeventFifo(const std::string& fifoPath, std::string* err);

// The group udev's own listeners join: libudev-zero's monitor (UDEV_MONITOR_NLGRP in its
// udev_monitor.c), as a mask. The kernel sends to group 1 alone.
constexpr unsigned kUdevGroup = 0x4;

// Where the session repeats input uevents for the programs that run (core/InputRepeater.h).
class UeventSink {
 public:
    virtual ~UeventSink() = default;
    // One message in the kernel's form. Never waits. False with *err when it could not be sent; no
    // listener is not a failure.
    virtual bool send(const std::string& msg, std::string* err) = 0;
};
// Needs CAP_NET_ADMIN, which the kernel asks of whoever sends to a uevent group.
std::unique_ptr<UeventSink> openUdevSink(std::string* err);
// Fake hardware: each message is appended to the file as a text record (parseTextUevents reads it).
std::unique_ptr<UeventSink> openTextSink(const std::string& path);

// Parses text records (blank-line separated). Complete records go to *out; an unfinished tail is
// left in *buf. Malformed records are skipped.
void parseTextUevents(std::string* buf, std::vector<Uevent>* out, bool flush = false);

}  // namespace session
}  // namespace thimsy
