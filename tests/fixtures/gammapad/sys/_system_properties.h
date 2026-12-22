// bionic's internal <sys/_system_properties.h> (BASE bionic/libc/include/sys), reduced to the two serial
// functions gammapad uses: it refuses to be included unless the includer defines
// _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_, exactly as the real one does.
#ifndef _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_
#error you should #include <sys/system_properties.h> instead
#endif
#pragma once

#include <stdint.h>
#include <sys/system_properties.h>

uint32_t __system_property_area_serial(void);
uint32_t __system_property_serial(const prop_info* pi);
