// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/logging.h, for building AOSP libziparchive outside
// Android (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2). Written from the documented
// behaviour of LOG, PLOG, CHECK and DCHECK, not copied from libbase:
//   LOG(severity) << ...     one line on stderr at WARNING and above; FATAL aborts after it
//   PLOG(severity) << ...    the same, with ": <strerror(errno)>" added
//   CHECK(cond) << ...       aborts with the condition's text when cond is false
//   CHECK_EQ(a, b) << ...    and _NE, _LT, _LE, _GT, _GE: each side evaluated once, both values in the
//                            message (a type with no operator<< prints "?")
//   DCHECK...                the same when NDEBUG is not defined; otherwise compiled, never run
// errno is the same after a log line as before it: ZipWriter's callers read it after a failure.

#pragma once

#include <errno.h>

#include <functional>
#include <memory>
#include <ostream>
#include <sstream>
#include <type_traits>
#include <utility>

#include "android-base/macros.h"

namespace thimsy_zipshim {

enum LogSeverity { VERBOSE, DEBUG, INFO, WARNING, ERROR, FATAL_WITHOUT_ABORT, FATAL };

// One log line: written (or dropped, below WARNING) when the object dies at the end of the
// statement that made it.
class LogMessage {
  public:
    LogMessage(const char* file, unsigned line, LogSeverity severity, int error);
    ~LogMessage();
    std::ostream& stream() { return mBuffer; }

  private:
    std::ostringstream mBuffer;
    const char* mFile;
    unsigned mLine;
    LogSeverity mSeverity;
    int mError;   // PLOG's errno; -1 for LOG and CHECK
    DISALLOW_COPY_AND_ASSIGN(LogMessage);
};

template <typename T, typename = void>
struct Streamable : std::false_type {};
template <typename T>
struct Streamable<T, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<const T&>())>>
    : std::true_type {};

// A CHECK_xx operand in its message.
template <typename T>
struct Shown {
    const T& value;
};
template <typename T>
Shown<T> show(const T& value) {
    return Shown<T>{value};
}
template <typename T>
std::ostream& operator<<(std::ostream& os, const Shown<T>& s) {
    if constexpr (Streamable<T>::value) {
        os << s.value;
    } else {
        os << "?";
    }
    return os;
}

// CHECK_xx's two operands, each evaluated once.
template <typename A, typename B>
struct CheckPair {
    A lhs;
    B rhs;
};
template <typename A, typename B>
CheckPair<std::decay_t<A>, std::decay_t<B>> checkPair(const A& a, const B& b) {
    return CheckPair<std::decay_t<A>, std::decay_t<B>>{a, b};
}

}  // namespace thimsy_zipshim

#define LOG(severity) \
    ::thimsy_zipshim::LogMessage(__FILE__, __LINE__, ::thimsy_zipshim::severity, -1).stream()
#define PLOG(severity) \
    ::thimsy_zipshim::LogMessage(__FILE__, __LINE__, ::thimsy_zipshim::severity, errno).stream()

// The loop body runs at most once: a FATAL line aborts when its statement ends.
#define CHECK(cond)                                                                        \
    while (__builtin_expect(!(cond), 0))                                                   \
    ::thimsy_zipshim::LogMessage(__FILE__, __LINE__, ::thimsy_zipshim::FATAL, -1).stream() \
        << "Check failed: " #cond " "

#define THIMSY_ZIPSHIM_CHECK_OP(a, b, op)                                                              \
    for (auto _thimsy_v = ::thimsy_zipshim::checkPair((a), (b));                                       \
         __builtin_expect(!(_thimsy_v.lhs op _thimsy_v.rhs), 0);)                                      \
    ::thimsy_zipshim::LogMessage(__FILE__, __LINE__, ::thimsy_zipshim::FATAL, -1).stream()             \
        << "Check failed: " #a " " #op " " #b " (" #a "=" << ::thimsy_zipshim::show(_thimsy_v.lhs)     \
        << ", " #b "=" << ::thimsy_zipshim::show(_thimsy_v.rhs) << ") "

#define CHECK_EQ(a, b) THIMSY_ZIPSHIM_CHECK_OP(a, b, ==)
#define CHECK_NE(a, b) THIMSY_ZIPSHIM_CHECK_OP(a, b, !=)
#define CHECK_LT(a, b) THIMSY_ZIPSHIM_CHECK_OP(a, b, <)
#define CHECK_LE(a, b) THIMSY_ZIPSHIM_CHECK_OP(a, b, <=)
#define CHECK_GT(a, b) THIMSY_ZIPSHIM_CHECK_OP(a, b, >)
#define CHECK_GE(a, b) THIMSY_ZIPSHIM_CHECK_OP(a, b, >=)

#ifdef NDEBUG
// Compiled, so the operands stay used and type-checked, but never run.
#define DCHECK(cond) while (false) CHECK(cond)
#define DCHECK_EQ(a, b) while (false) CHECK_EQ(a, b)
#define DCHECK_NE(a, b) while (false) CHECK_NE(a, b)
#define DCHECK_LT(a, b) while (false) CHECK_LT(a, b)
#define DCHECK_LE(a, b) while (false) CHECK_LE(a, b)
#define DCHECK_GT(a, b) while (false) CHECK_GT(a, b)
#define DCHECK_GE(a, b) while (false) CHECK_GE(a, b)
#else
#define DCHECK(cond) CHECK(cond)
#define DCHECK_EQ(a, b) CHECK_EQ(a, b)
#define DCHECK_NE(a, b) CHECK_NE(a, b)
#define DCHECK_LT(a, b) CHECK_LT(a, b)
#define DCHECK_LE(a, b) CHECK_LE(a, b)
#define DCHECK_GT(a, b) CHECK_GT(a, b)
#define DCHECK_GE(a, b) CHECK_GE(a, b)
#endif
