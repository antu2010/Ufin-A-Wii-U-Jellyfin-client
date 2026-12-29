#pragma once
#include <cstdint>
typedef int64_t OSTime;
struct OSCalendarTime { int32_t tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_msec, tm_usec; };
inline OSTime OSGetTime() { return 0; }
inline int64_t OSTicksToMilliseconds(OSTime t) { return t; }
inline OSTime OSMillisecondsToTicks(int64_t m) { return m; }
inline void OSTicksToCalendarTime(OSTime, OSCalendarTime* c) { *c = OSCalendarTime(); }
inline void OSSleepTicks(OSTime) {}
