// Centralized verbose-logging gate for the OPlus URCC HAL.
//
// Strictly Treble-compliant: reads ONLY vendor-scoped properties
// (`persist.vendor.oplus.urcc.debug` / `persist.vendor.rianixia.debug`),
// never platform `persist.sys.*` properties.
#pragma once

#include <cstring>

#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

namespace urcc_debug {

inline bool debug_enabled() {
#if defined(__ANDROID__)
    char value[PROP_VALUE_MAX] = {};
    int len = __system_property_get("persist.vendor.oplus.urcc.debug", value);
    if (len <= 0) {
        len = __system_property_get("persist.vendor.rianixia.debug", value);
    }
    if (len <= 0) {
        return false;
    }
    return std::strcmp(value, "1") == 0 || std::strcmp(value, "true") == 0;
#else
    return false;
#endif
}

}  // namespace urcc_debug
