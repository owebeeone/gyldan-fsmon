// macOS backend: an FSEvents stream with WatchRoot on a private serial
// dispatch queue. Its callback records reports in state shared with the
// consumer, which waits on a condition variable.
#include "../posix/support.h"
#include "event_flags.h"
#include <condition_variable>
#include <dispatch/dispatch.h>
#include <iterator>
#include <mutex>
#include <sys/proc.h>
#include <sys/sysctl.h>

namespace gyldan::fsmon::detail {
namespace {
// Seconds FSEvents may hold later events to batch them. NoDefer delivers the
// first event after a quiet period at once.
constexpr CFTimeInterval latency = 0.05;

struct Shared {
    std::mutex mutex;
    std::condition_variable changed;
    Pending pending;
    bool stopping = false;
};

using SharedPtr = std::shared_ptr<Shared>;

// The stream's info is a heap-allocated reference to the shared state, which
// FSEvents releases when it deallocates the stream. The state therefore
// outlives every callback the stream can make, whatever order the owner
// releases things in. FSEvents keeps the info pointer it was given and does
// not need it retained.
void release_shared(const void *info) {
    delete static_cast<const SharedPtr *>(info);
}

void on_events(ConstFSEventStreamRef, void *info, std::size_t count, void *,
               const FSEventStreamEventFlags flags[], const FSEventStreamEventId[]) {
    auto &shared = **static_cast<SharedPtr *>(info);
    {
        const std::lock_guard guard(shared.mutex);
        for (std::size_t index = 0; index < count; ++index) {
            shared.pending.note(classify_flags(flags[index]));
        }
    }
    shared.changed.notify_all();
}

void drained(void *) {}

void require_executed_process(const std::filesystem::path &path) {
    // Darwin sets P_EXEC when it loads an executable image and clears it on
    // fork. Check before touching FSEvents, even if fsmon was loaded in the child.
    int query[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, ::getpid()};
    struct kinfo_proc process{};
    auto size = sizeof(process);
    if (::sysctl(query, std::size(query), &process, &size, nullptr, 0) != 0) {
        posix::fail(files::IoFault::open_folder, path);
    }
    if (size != sizeof(process)) {
        posix::fail(files::IoFault::open_folder, path, EIO);
    }
    if ((process.kp_proc.p_flag & P_EXEC) == 0) {
        posix::fail(files::IoFault::open_folder, path, ENOTSUP);
    }
}

std::filesystem::path canonical_folder(const std::filesystem::path &path) {
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    if (!error) {
        absolute = std::filesystem::canonical(absolute, error);
    }
    if (error) {
        if (error == std::errc::no_such_file_or_directory) {
            throw files::NotFound(files::IoSubject::folder(path));
        }
        throw files::IoError(files::IoFault::open_folder, error, files::IoSubject::folder(path));
    }
    return absolute;
}
} // namespace

struct NativeWatch {
    std::filesystem::path shown;
    std::filesystem::path path;
    files::PhysicalFile identity;
    posix::Owner owner;
    SharedPtr shared = std::make_shared<Shared>();
    dispatch_queue_t queue = nullptr;
    FSEventStreamRef stream = nullptr;
    bool started = false;
};

void NativeRelease::operator()(NativeWatch *watch) const noexcept {
    if (watch->owner.ownership() == Ownership::inherited) {
        // FSEvents and dispatch cannot be used in a forked child, and the
        // stream belongs to the parent. Abandon the child's copy.
        return;
    }
    if (watch->stream != nullptr) {
        if (watch->started) {
            ::FSEventStreamStop(watch->stream);
        }
        ::FSEventStreamInvalidate(watch->stream);
    }
    if (watch->queue != nullptr) {
        // No callback is scheduled after invalidation; wait out one that is
        // already queued or running.
        ::dispatch_sync_f(watch->queue, nullptr, drained);
    }
    if (watch->stream != nullptr) {
        ::FSEventStreamRelease(watch->stream);
    }
    if (watch->queue != nullptr) {
        ::dispatch_release(watch->queue);
    }
    delete watch;
}

NativeWatchPtr arm(const files::FolderPath &folder) {
    require_executed_process(folder.native());
    NativeWatchPtr watch(new NativeWatch);
    watch->shown = folder.native();
    watch->path = canonical_folder(watch->shown);
    watch->identity = posix::identify_path(watch->path, files::IoFault::open_folder);
    watch->queue = ::dispatch_queue_create("gyldan.fsmon", DISPATCH_QUEUE_SERIAL);
    if (watch->queue == nullptr) {
        posix::fail(files::IoFault::open_folder, watch->shown, ENOMEM);
    }
    const CFStringRef path =
        ::CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault, watch->path.c_str());
    if (path == nullptr) {
        posix::fail(files::IoFault::open_folder, watch->shown, ENOMEM);
    }
    const void *values[] = {path};
    const CFArrayRef paths =
        ::CFArrayCreate(kCFAllocatorDefault, values, 1, &kCFTypeArrayCallBacks);
    ::CFRelease(path);
    if (paths == nullptr) {
        posix::fail(files::IoFault::open_folder, watch->shown, ENOMEM);
    }
    auto reference = std::make_unique<SharedPtr>(watch->shared);
    FSEventStreamContext context{0, reference.get(), nullptr, release_shared, nullptr};
    watch->stream = ::FSEventStreamCreate(
        kCFAllocatorDefault, on_events, &context, paths, kFSEventStreamEventIdSinceNow, latency,
        kFSEventStreamCreateFlagWatchRoot | kFSEventStreamCreateFlagNoDefer);
    ::CFRelease(paths);
    if (watch->stream == nullptr) {
        posix::fail(files::IoFault::open_folder, watch->shown, EIO);
    }
    static_cast<void>(reference.release());
    ::FSEventStreamSetDispatchQueue(watch->stream, watch->queue);
    if (!::FSEventStreamStart(watch->stream)) {
        posix::fail(files::IoFault::open_folder, watch->shown, EIO);
    }
    watch->started = true;
    // FSEvents watches a path. If the path now names some other directory,
    // report the watch lost at once and let the caller verify and rearm.
    bool moved = false;
    try {
        moved = posix::identify_path(watch->path, files::IoFault::open_folder) != watch->identity;
    } catch (const files::NotFound &) {
        moved = true;
    }
    if (moved) {
        const std::lock_guard guard(watch->shared->mutex);
        watch->shared->pending.note(Observation::watch_lost);
    }
    return watch;
}

files::PhysicalFile armed_identity(const NativeWatch &watch) noexcept {
    return watch.identity;
}

Ownership ownership(const NativeWatch &watch) noexcept {
    return watch.owner.ownership();
}

WaitResult wait(NativeWatch &watch, std::chrono::steady_clock::time_point deadline) {
    auto &shared = *watch.shared;
    std::unique_lock lock(shared.mutex);
    for (;;) {
        if (shared.stopping) {
            return WaitResult::stopped;
        }
        if (const auto report = shared.pending.take()) {
            return *report;
        }
        if (shared.changed.wait_until(lock, deadline) == std::cv_status::timeout) {
            if (shared.stopping) {
                return WaitResult::stopped;
            }
            if (const auto report = shared.pending.take()) {
                return *report;
            }
            return WaitResult::timeout;
        }
    }
}

void stop(NativeWatch &watch) noexcept {
    if (watch.owner.ownership() == Ownership::inherited) {
        return;
    }
    {
        const std::lock_guard guard(watch.shared->mutex);
        watch.shared->stopping = true;
    }
    watch.shared->changed.notify_all();
}

files::PhysicalFile identify(const files::FolderPath &folder) {
    return posix::identify_path(folder.native(), files::IoFault::open_folder);
}
} // namespace gyldan::fsmon::detail
