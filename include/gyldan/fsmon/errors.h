#pragma once
#include <gyldan/files/types.h>

namespace gyldan::fsmon {
// Why a call on a watch was refused. Native failures are files::IoError and
// files::NotFound; these are uses of the watch that its contract excludes.
enum class WatchUseFault {
    concurrent_wait, // a second wait_until while another is in progress
    inherited        // a watch used in a process that inherited it through fork
};

using InvalidWatchUse = files::Refused<WatchUseFault>;
} // namespace gyldan::fsmon
