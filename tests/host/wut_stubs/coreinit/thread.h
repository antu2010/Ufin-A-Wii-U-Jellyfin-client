#pragma once
#include <cstdint>
struct OSThread { int x; };
#define OS_THREAD_ATTRIB_AFFINITY_ANY 0
inline bool OSCreateThread(OSThread*, int (*)(int, const char**), int, char*, void*, uint32_t, int32_t, int) { return true; }
inline void OSResumeThread(OSThread*) {}
inline bool OSJoinThread(OSThread*, int*) { return true; }
