// Stand-in for libutils's.
#pragma once
#include <errno.h>
#include <stdint.h>
namespace android {
typedef int32_t status_t;
enum : status_t { OK = 0, PERMISSION_DENIED = -EPERM };
}  // namespace android
