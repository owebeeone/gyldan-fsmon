#pragma once
// How a ReadDirectoryChangesW completion maps to a report. Kept apart from the
// backend so tests can check the mapping without provoking each case.
#include <windows.h>
#include "pending.h"

namespace gyldan::fsmon::detail {
// The notify mask the specification asks for: entry names, sizes and
// last-write times.
inline constexpr DWORD notify_filter =
    FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;

enum class CompletionKind {
    activity,   // records were returned
    rescan,     // the change buffer overflowed, or the request was cancelled
    watch_lost, // the directory or its volume went away
    failed      // any other error, reported to the caller
};

// An error code that means the directory itself is gone, being deleted, or on
// a volume or share that is no longer there.
inline bool directory_gone(DWORD error) noexcept {
    switch (error) {
    case ERROR_ACCESS_DENIED:
    case ERROR_DELETE_PENDING:
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_NETNAME_DELETED:
    case ERROR_NOT_READY:
    case ERROR_DEVICE_NOT_CONNECTED:
    case ERROR_DEV_NOT_EXIST:
    case ERROR_BAD_NETPATH:
        return true;
    default:
        return false;
    }
}

enum class CompletionStatus { succeeded, failed };

// `bytes` counts the records returned on success; `error` is the
// GetOverlappedResult error on failure.
inline CompletionKind classify_completion(CompletionStatus status, DWORD bytes,
                                          DWORD error) noexcept {
    if (status == CompletionStatus::succeeded) {
        // Zero bytes on success is the documented overflow report.
        if (bytes == DWORD{}) {
            return CompletionKind::rescan;
        }
        return CompletionKind::activity;
    }
    if (error == ERROR_NOTIFY_ENUM_DIR) {
        return CompletionKind::rescan;
    }
    // Windows cancels a thread's I/O when that thread exits, so a request
    // issued by a thread that has since exited completes as aborted. It is
    // reissued, and changes that arrived meanwhile may be missing.
    if (error == ERROR_OPERATION_ABORTED) {
        return CompletionKind::rescan;
    }
    if (directory_gone(error)) {
        return CompletionKind::watch_lost;
    }
    return CompletionKind::failed;
}
} // namespace gyldan::fsmon::detail
