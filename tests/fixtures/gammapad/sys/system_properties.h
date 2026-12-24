// The part of bionic's PUBLIC <sys/system_properties.h> that gammapad's property-wait thread uses, as
// declarations, for compiling its sources on the host (tests/unit/test_gammapad.py, -fsyntax-only; nothing
// links them). It mirrors the real header's split on purpose (BASE bionic/libc/include/sys): the public
// header declares __system_property_find and __system_property_wait, and does NOT declare
// __system_property_serial or __system_property_area_serial; those are in the internal
// <sys/_system_properties.h> (next to this file), which stops the compile unless
// _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_ is defined. A source that calls them without a declaration of
// its own therefore fails here as it fails in the AOSP tree.
#pragma once

#include <stdint.h>
#include <time.h>

typedef struct prop_info prop_info;
const prop_info* __system_property_find(const char* name);
bool __system_property_wait(const prop_info* pi, uint32_t old_serial, uint32_t* new_serial_ptr,
                            const struct timespec* relative_timeout);
