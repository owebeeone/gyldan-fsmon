#pragma once
// How an inotify event maps to a report. Kept apart from the backend so tests
// can check the mapping without provoking each case.
#include <cstdint>
#include <sys/inotify.h>
#include "pending.h"

namespace gyldan::fsmon::detail {
// Writes through long-lived handles, and entries created, deleted or moved.
// The watch's own deletion, move and removal are always reported with it.
inline constexpr std::uint32_t watch_mask = IN_MODIFY | IN_CREATE | IN_DELETE | IN_MOVED_FROM |
                                            IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF |
                                            IN_ONLYDIR;

inline bool has(std::uint32_t mask, std::uint32_t bit) noexcept {
    return (mask & bit) == bit;
}

inline Observation classify_mask(std::uint32_t mask) noexcept {
    if (has(mask, IN_Q_OVERFLOW)) {
        return Observation::rescan;
    }
    if (has(mask, IN_DELETE_SELF) || has(mask, IN_MOVE_SELF) || has(mask, IN_IGNORED) ||
        has(mask, IN_UNMOUNT)) {
        return Observation::watch_lost;
    }
    return Observation::activity;
}
} // namespace gyldan::fsmon::detail
