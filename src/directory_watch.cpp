// Portable part of DirectoryWatch: the single-consumer guard, ordered
// teardown and moved-from behavior. Native work is in platform/<system>/.
#include "native_watch.h"
#include <mutex>

namespace gyldan::fsmon {
namespace detail {
struct WatchState {
    explicit WatchState(NativeWatchPtr watch) noexcept : native(std::move(watch)) {}

    // Held for the whole of a wait, so teardown can wait for it to return.
    std::mutex waiting;
    NativeWatchPtr native;
};
} // namespace detail

DirectoryWatch::DirectoryWatch(std::unique_ptr<detail::WatchState> state, files::FolderPath folder,
                               files::PhysicalFile identity) noexcept
    : state_(std::move(state)), folder_(std::move(folder)), identity_(identity) {}

DirectoryWatch DirectoryWatch::open(const files::FolderPath &folder) {
    auto native = detail::arm(folder);
    const auto identity = detail::armed_identity(*native);
    return DirectoryWatch(std::make_unique<detail::WatchState>(std::move(native)), folder,
                          identity);
}

DirectoryWatch::DirectoryWatch(DirectoryWatch &&other) noexcept
    : state_(std::move(other.state_)), folder_(std::move(other.folder_)),
      identity_(other.identity_) {}

DirectoryWatch &DirectoryWatch::operator=(DirectoryWatch &&other) noexcept {
    if (this != &other) {
        close();
        state_ = std::move(other.state_);
        folder_ = std::move(other.folder_);
        identity_ = other.identity_;
    }
    return *this;
}

DirectoryWatch::~DirectoryWatch() {
    close();
}

void DirectoryWatch::close() noexcept {
    if (!state_) {
        return;
    }
    if (detail::ownership(*state_->native) == detail::Ownership::inherited) {
        // The parent's threads may have held the wait guard at fork, and they
        // do not exist here. Release only what the backend can dispose of in
        // a child, and leave the guard alone.
        state_->native.reset();
        static_cast<void>(state_.release());
        return;
    }
    detail::stop(*state_->native);
    {
        const std::lock_guard drained(state_->waiting);
    }
    state_.reset();
}

WaitResult DirectoryWatch::wait_until(clock::time_point deadline) {
    if (!state_) {
        return WaitResult::stopped;
    }
    if (detail::ownership(*state_->native) == detail::Ownership::inherited) {
        throw InvalidWatchUse(WatchUseFault::inherited);
    }
    const std::unique_lock guard(state_->waiting, std::try_to_lock);
    if (!guard.owns_lock()) {
        throw InvalidWatchUse(WatchUseFault::concurrent_wait);
    }
    return detail::wait(*state_->native, deadline);
}

void DirectoryWatch::request_stop() noexcept {
    if (state_) {
        detail::stop(*state_->native);
    }
}

files::PhysicalFile directory_identity(const files::FolderPath &folder) {
    return detail::identify(folder);
}
} // namespace gyldan::fsmon
