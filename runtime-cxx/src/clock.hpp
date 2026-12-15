// The clock arithmetic the terms and the course share: wall milliseconds,
// a deadline that never wraps, and the time left until one
#pragma once

#include <cstdint>
#include <ctime>

namespace geas::rt {

// CLOCK_REALTIME in milliseconds, the default the host may replace
inline int64_t realtimeMs() {
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// start plus ms, held at the far end of time instead of wrapping, for any
// start a clock reads, a negative one included
inline int64_t msAfter(int64_t start, uint64_t ms) {
    if (ms > static_cast<uint64_t>(INT64_MAX)) return INT64_MAX;
    if (start > INT64_MAX - static_cast<int64_t>(ms)) return INT64_MAX;
    return start + static_cast<int64_t>(ms);
}

// The milliseconds from now until at, 0 when at is not after now
inline uint64_t msUntil(int64_t at, int64_t now) {
    if (at <= now) return 0;
    return static_cast<uint64_t>(at) - static_cast<uint64_t>(now);
}

}  // namespace geas::rt
