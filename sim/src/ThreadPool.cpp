#include "armor/ThreadPool.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace armor {

void lowerThreadPriority() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    // shortcut: no-op on Linux/macOS (Windows is the shipped build); use setpriority there if needed.
}

} // namespace armor
