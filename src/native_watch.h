#pragma once
// The boundary between the portable DirectoryWatch and the one native backend
// the build compiles from platform/<system>/. Private to this repository.
#include <chrono>
#include <gyldan/fsmon/directory_watch.h>
#include <memory>

namespace gyldan::fsmon::detail {
struct NativeWatch;

// Drains pending native I/O or callbacks, then releases the native watch.
struct NativeRelease {
    void operator()(NativeWatch *watch) const noexcept;
};

using NativeWatchPtr = std::unique_ptr<NativeWatch, NativeRelease>;

// Whether the calling process armed the watch or inherited it through fork.
enum class Ownership { armed_here, inherited };

NativeWatchPtr arm(const files::FolderPath &folder);
files::PhysicalFile armed_identity(const NativeWatch &watch) noexcept;
Ownership ownership(const NativeWatch &watch) noexcept;
WaitResult wait(NativeWatch &watch, std::chrono::steady_clock::time_point deadline);
void stop(NativeWatch &watch) noexcept;
files::PhysicalFile identify(const files::FolderPath &folder);
} // namespace gyldan::fsmon::detail
