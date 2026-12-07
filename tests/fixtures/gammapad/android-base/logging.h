// android-base's LOG(), for building gammapad's sources on the host (tests/unit/test_gammapad.py):
// to stderr. VERBOSE is dropped, as on the device by default.
#pragma once

#include <iostream>
#include <sstream>
#include <utility>

namespace android {
namespace base {

enum LogSeverity { VERBOSE, DEBUG, INFO, WARNING, ERROR, FATAL_WITHOUT_ABORT, FATAL };

class LogMessage {
public:
    explicit LogMessage(LogSeverity severity) : severity_(severity) {}
    ~LogMessage() {
        if (severity_ >= INFO) std::cerr << "gammapad: " << stream_.str() << "\n";
    }
    std::ostream& stream() { return stream_; }

private:
    LogSeverity severity_;
    std::ostringstream stream_;
};

class LogdLogger {};

template <class Logger>
inline void InitLogging(char** /* argv */, Logger&& /* logger */) {}

}  // namespace base
}  // namespace android

#define LOG(severity) ::android::base::LogMessage(::android::base::severity).stream()
#define PLOG(severity) LOG(severity)
