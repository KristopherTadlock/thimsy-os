// Host shim: LOG and PLOG to stderr.
#pragma once
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <iostream>
#include <sstream>
namespace android { namespace base {
struct ShimLog {
    std::ostringstream s; const char* sev; int err; bool p;
    ShimLog(const char* sv, bool pl) : sev(sv), err(errno), p(pl) {}
    ~ShimLog() { if (p) s << ": " << strerror(err); std::cerr << sev << " " << s.str() << "\n"; errno = err; }
    std::ostream& stream() { return s; }
};
}}
#define LOG(sev) ::android::base::ShimLog(#sev, false).stream()
#define PLOG(sev) ::android::base::ShimLog(#sev, true).stream()
#define CHECK(c) do { if (!(c)) { std::cerr << "CHECK failed: " #c "\n"; abort(); } } while (0)
