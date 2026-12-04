// Linux backend: one inotify watch, waited on with poll() beside an eventfd
// that request_stop() writes.
#include "../posix/support.h"
#include "event_mask.h"
#include <array>
#include <atomic>
#include <climits>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>

namespace gyldan::fsmon::detail {
namespace {
constexpr std::size_t buffer_bytes = 64 * 1024;
constexpr std::size_t max_drain_reads = 16;

class Descriptor {
  public:
    Descriptor() noexcept = default;

    Descriptor(const Descriptor &) = delete;
    Descriptor &operator=(const Descriptor &) = delete;

    ~Descriptor() {
        reset(-1);
    }

    void reset(int value) noexcept {
        if (value_ >= 0) {
            ::close(value_);
        }
        value_ = value;
    }

    bool is_open() const noexcept {
        return value_ >= 0;
    }

    int get() const noexcept {
        return value_;
    }

  private:
    int value_ = -1;
};
} // namespace

struct NativeWatch {
    std::filesystem::path path;
    files::PhysicalFile identity;
    posix::Owner owner;
    Descriptor notify;
    Descriptor stop;
    std::atomic<bool> stopping{false};
    Pending pending;
    alignas(struct inotify_event) std::array<char, buffer_bytes> buffer{};
};

namespace {
// Coalesce events across a bounded burst of reads. The first read can still
// report pending events to a caller polling with a deadline of now.
void drain(NativeWatch &watch, std::chrono::steady_clock::time_point deadline) {
    for (std::size_t attempt = 0; attempt < max_drain_reads; ++attempt) {
        if (watch.stopping.load() || watch.pending.is_lost() ||
            (attempt != 0 && std::chrono::steady_clock::now() >= deadline)) {
            return;
        }

        const auto count = ::read(watch.notify.get(), watch.buffer.data(), watch.buffer.size());
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            posix::fail(files::IoFault::list, watch.path);
        }
        const auto end = static_cast<std::size_t>(count);
        if (end == std::size_t{}) {
            return;
        }
        std::size_t offset = 0;
        while (offset + sizeof(struct inotify_event) <= end) {
            struct inotify_event event{};
            std::memcpy(&event, watch.buffer.data() + offset, sizeof(event));
            watch.pending.note(classify_mask(event.mask));
            offset += sizeof(event) + event.len;
        }
    }
}

int milliseconds_until(std::chrono::steady_clock::time_point now,
                       std::chrono::steady_clock::time_point deadline) {
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
    return remaining > INT_MAX ? INT_MAX : static_cast<int>(remaining);
}
} // namespace

void NativeRelease::operator()(NativeWatch *watch) const noexcept {
    // Closing the inotify descriptor removes the watch. Nothing reads into
    // the buffer outside wait(), which has returned before this runs. In a
    // child that inherited the watch, closing only drops its own references.
    delete watch;
}

NativeWatchPtr arm(const files::FolderPath &folder) {
    NativeWatchPtr watch(new NativeWatch);
    watch->path = folder.native();
    watch->notify.reset(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    if (!watch->notify.is_open()) {
        posix::fail(files::IoFault::open_folder, watch->path);
    }
    watch->stop.reset(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    if (!watch->stop.is_open()) {
        posix::fail(files::IoFault::open_folder, watch->path);
    }
    watch->identity = posix::identify_path(watch->path, files::IoFault::open_folder);
    if (::inotify_add_watch(watch->notify.get(), watch->path.c_str(), watch_mask) < 0) {
        if (errno == ENOENT) {
            throw files::NotFound(files::IoSubject::folder(watch->path));
        }
        posix::fail(files::IoFault::open_folder, watch->path);
    }
    // The path is resolved again by inotify_add_watch. If it now names some
    // other directory, the watch is not on the one identified, so report it
    // lost at once and let the caller verify and rearm.
    try {
        if (posix::identify_path(watch->path, files::IoFault::open_folder) != watch->identity) {
            watch->pending.note(Observation::watch_lost);
        }
    } catch (const files::NotFound &) {
        watch->pending.note(Observation::watch_lost);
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
    for (;;) {
        drain(watch, deadline);
        if (watch.stopping.load()) {
            return WaitResult::stopped;
        }
        if (const auto report = watch.pending.take()) {
            return *report;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return WaitResult::timeout;
        }
        std::array<struct pollfd, 2> descriptors{
            {{watch.notify.get(), POLLIN, 0}, {watch.stop.get(), POLLIN, 0}}};
        if (::poll(descriptors.data(), descriptors.size(), milliseconds_until(now, deadline)) < 0) {
            if (errno == EINTR) {
                continue;
            }
            posix::fail(files::IoFault::list, watch.path);
        }
    }
}

void stop(NativeWatch &watch) noexcept {
    if (watch.owner.ownership() == Ownership::inherited) {
        // The eventfd is shared with the parent; writing it would wake the
        // parent's wait.
        return;
    }
    if (!watch.stopping.exchange(true)) {
        const std::uint64_t one = 1;
        // Nothing useful can be done if the write fails: the flag is already set
        // and the next wait sees it.
        const auto written = ::write(watch.stop.get(), &one, sizeof(one));
        static_cast<void>(written);
    }
}

files::PhysicalFile identify(const files::FolderPath &folder) {
    return posix::identify_path(folder.native(), files::IoFault::open_folder);
}
} // namespace gyldan::fsmon::detail
