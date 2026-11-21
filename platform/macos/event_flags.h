#pragma once
// How an FSEvents event maps to a report. Kept apart from the backend so tests
// can check the mapping without provoking each case.
#include <CoreServices/CoreServices.h>
#include "pending.h"

namespace gyldan::fsmon::detail {
inline bool has(FSEventStreamEventFlags flags, FSEventStreamEventFlags bit) noexcept {
    return (flags & bit) == bit;
}

inline Observation classify_flags(FSEventStreamEventFlags flags) noexcept {
    // WatchRoot reports a rename, deletion or replacement of the watched
    // path, or of a directory above it, as RootChanged.
    if (has(flags, kFSEventStreamEventFlagRootChanged) ||
        has(flags, kFSEventStreamEventFlagUnmount)) {
        return Observation::watch_lost;
    }
    // Events were coalesced or dropped, by this process or by the kernel.
    if (has(flags, kFSEventStreamEventFlagMustScanSubDirs) ||
        has(flags, kFSEventStreamEventFlagUserDropped) ||
        has(flags, kFSEventStreamEventFlagKernelDropped)) {
        return Observation::rescan;
    }
    return Observation::activity;
}
} // namespace gyldan::fsmon::detail
