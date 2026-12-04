#pragma once
#include <chrono>
#include <gyldan/files/names.h>
#include <gyldan/files/types.h>
#include <gyldan/fsmon/errors.h>
#include <memory>

namespace gyldan::fsmon {
// The outcome of one wait. Every outcome except `timeout` and `stopped` is a
// hint: it says only that something in the directory may have changed, never
// what, and the caller reconciles by reading the directory's contents itself.
enum class WaitResult {
    activity,   // an entry of the directory was created, removed, renamed or written
    rescan,     // the directory is still watched, but notifications were lost
    watch_lost, // the directory is no longer watched; verify it and open a new watch
    timeout,    // the deadline passed with nothing to report
    stopped     // request_stop() was called
};

namespace detail {
struct WatchState;
} // namespace detail

// A watch on one directory, not its subdirectories. A watch is armed when
// open() returns: a change made after that is reported. Changes are coalesced,
// so a burst may be reported once, and a report may be spurious.
//
// One consumer thread calls wait_until(). Any thread may call request_stop().
// Destroying the watch stops it, waits for a wait_until() already in progress
// on another thread to return, then drains native I/O or callbacks before
// releasing what they use. Starting a wait concurrently with destruction or a
// move is not allowed.
class DirectoryWatch {
  public:
    using clock = std::chrono::steady_clock;

    // Throws files::NotFound when the folder does not exist and
    // files::IoError (IoFault::open_folder) for any other native failure,
    // including a path that is not a directory. On macOS, a forked child
    // gets this error with ENOTSUP until it execs.
    static DirectoryWatch open(const files::FolderPath &folder);

    DirectoryWatch(DirectoryWatch &&other) noexcept;
    DirectoryWatch &operator=(DirectoryWatch &&other) noexcept;
    DirectoryWatch(const DirectoryWatch &) = delete;
    DirectoryWatch &operator=(const DirectoryWatch &) = delete;
    ~DirectoryWatch();

    // Waits until something is pending or the deadline passes. Pending
    // reports are combined: watch_lost outranks rescan, which outranks
    // activity, and a report is cleared when it is returned. Once stopped,
    // every call returns stopped; once lost, every later call returns
    // watch_lost unless the watch is stopped. A moved-from watch returns
    // stopped. A native failure throws files::IoError (IoFault::list). A
    // second concurrent call throws InvalidWatchUse (concurrent_wait), and a
    // call in a process that inherited the watch throws InvalidWatchUse
    // (inherited).
    WaitResult wait_until(clock::time_point deadline);

    // Wakes a blocked wait_until(); concurrent-safe and idempotent.
    void request_stop() noexcept;

    const files::FolderPath &folder() const noexcept {
        return folder_;
    }

    // The identity of the directory the watch was armed on.
    files::PhysicalFile identity() const noexcept {
        return identity_;
    }

  private:
    DirectoryWatch(std::unique_ptr<detail::WatchState> state, files::FolderPath folder,
                   files::PhysicalFile identity) noexcept;
    void close() noexcept;

    std::unique_ptr<detail::WatchState> state_;
    files::FolderPath folder_;
    files::PhysicalFile identity_;
};

// The identity of the directory now at this path, in the encoding gyldan-files
// uses for PhysicalFile. Compare it with DirectoryWatch::identity() to verify
// a directory before rearming. Throws files::NotFound when nothing is there
// and files::IoError (IoFault::open_folder) otherwise.
files::PhysicalFile directory_identity(const files::FolderPath &folder);
} // namespace gyldan::fsmon
