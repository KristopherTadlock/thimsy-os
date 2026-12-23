// Stand-in for libbinder's: who called, as clearCallingIdentity() and restoreCallingIdentity() set it.
#pragma once
#include <stdint.h>
#include <sys/types.h>
namespace android {
class IPCThreadState {
public:
    static IPCThreadState* self() {
        static IPCThreadState state;
        return &state;
    }
    uid_t getCallingUid() const { return static_cast<uid_t>(mToken >> 32); }
    int64_t clearCallingIdentity() {
        const int64_t before = mToken;
        mToken = 0;
        return before;
    }
    void restoreCallingIdentity(int64_t token) { mToken = token; }

private:
    int64_t mToken = 0;
};
}  // namespace android
