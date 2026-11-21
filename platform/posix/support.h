#pragma once
// POSIX helpers shared by the Linux and macOS backends. No conditional
// compilation and nothing specific to either system lives here.
#include <cerrno>
#include <gyldan/files/names.h>
#include <gyldan/files/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include "native_watch.h"

namespace gyldan::fsmon::detail::posix {
[[noreturn]] inline void fail(files::IoFault fault, const std::filesystem::path &path,
                              int code = errno) {
    throw files::IoError(fault, std::error_code(code, std::generic_category()),
                         files::IoSubject::folder(path));
}

// The same encoding gyldan-files gives a PhysicalFile on POSIX systems.
inline files::PhysicalFile identity_of(const struct stat &status) noexcept {
    return files::detail::IdentityAccess::physical({1, static_cast<std::uint64_t>(status.st_dev),
                                                    static_cast<std::uint64_t>(status.st_ino), 0});
}

// The identity of the directory at `path`. Throws files::NotFound when nothing
// is there and files::IoError with `fault` otherwise, including ENOTDIR for
// something that is not a directory.
inline files::PhysicalFile identify_path(const std::filesystem::path &path, files::IoFault fault) {
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0) {
        if (errno == ENOENT) {
            throw files::NotFound(files::IoSubject::folder(path));
        }
        fail(fault, path);
    }
    if (!S_ISDIR(status.st_mode)) {
        fail(fault, path, ENOTDIR);
    }
    return identity_of(status);
}

// Records the process that armed a watch, so a forked child can tell that it
// only inherited the watch's descriptors.
class Owner {
  public:
    Ownership ownership() const noexcept {
        return ::getpid() == process_ ? Ownership::armed_here : Ownership::inherited;
    }

  private:
    pid_t process_ = ::getpid();
};
} // namespace gyldan::fsmon::detail::posix
