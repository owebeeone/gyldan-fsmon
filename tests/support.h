#pragma once
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <gyldan/files/files.h>
#include <gyldan/fsmon/directory_watch.h>
#include <random>
#include <string>
#include <string_view>

namespace gyldan::fsmon::testing {
using namespace std::chrono_literals;
using Clock = DirectoryWatch::clock;

// How long nothing must be reported before the directory counts as quiet.
inline constexpr auto quiet_period = 400ms;

// The longest a test waits for a report it expects.
inline constexpr auto report_limit = 10s;

// A fresh directory under the system temporary directory, removed with its
// contents at the end of the test. Declare it before any watch on it, so the
// watches close first.
class TempDir {
  public:
    TempDir() {
        std::random_device entropy;
        std::uniform_int_distribution<unsigned long long> draw;
        const auto name = "gyldan-fsmon-" + std::to_string(draw(entropy));
        root_ = std::filesystem::temp_directory_path() / name;
        std::filesystem::create_directories(root_);
    }

    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;

    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    const std::filesystem::path &path() const noexcept {
        return root_;
    }

    std::filesystem::path make(std::string_view name) const {
        auto result = root_ / name;
        std::filesystem::create_directory(result);
        return result;
    }

  private:
    std::filesystem::path root_;
};

inline files::FolderPath folder(const std::filesystem::path &path) {
    return files::FolderPath::from_native(path);
}

inline void write_file(const std::filesystem::path &path, std::string_view text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

// A file opened for writing through gyldan-files, as the Gyldan journal opens
// one, and kept open by the caller.
inline files::DiskFile open_journal(const std::filesystem::path &directory) {
    write_file(directory / "journal", "");
    files::DiskFolders folders;
    auto opened = folders.open(folder(directory));
    return opened.open(files::FileName::from_native("journal"));
}

// Appends a record and syncs it, as a journal commit does.
inline void commit(files::DiskFile &journal, std::string_view record) {
    journal.append(base::view_of(record));
    journal.sync();
}

// Consumes reports until the watch has been quiet for quiet_period, so a
// test starts from a known state. Setup can leave spurious hints behind.
inline void settle(DirectoryWatch &watch) {
    const auto limit = Clock::now() + report_limit;
    while (Clock::now() < limit) {
        const auto result = watch.wait_until(Clock::now() + quiet_period);
        if (result == WaitResult::timeout) {
            return;
        }
        if (result != WaitResult::activity && result != WaitResult::rescan) {
            ADD_FAILURE() << "watch ended while settling";
            return;
        }
    }
    ADD_FAILURE() << "watch never went quiet";
}

// The next report, waiting at most report_limit.
inline WaitResult next(DirectoryWatch &watch) {
    return watch.wait_until(Clock::now() + report_limit);
}

// Waits past activity and rescan reports for the watch to end; returns how
// it ended, or timeout.
inline WaitResult ending(DirectoryWatch &watch) {
    const auto limit = Clock::now() + report_limit;
    for (;;) {
        const auto result = watch.wait_until(limit);
        if (result != WaitResult::activity && result != WaitResult::rescan) {
            return result;
        }
    }
}
} // namespace gyldan::fsmon::testing
