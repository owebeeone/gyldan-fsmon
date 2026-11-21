// Windows backend: completion mapping, and an overflow provoked for real.
#include "completion.h"
#include "support.h"

namespace gyldan::fsmon::testing {
namespace {
using detail::classify_completion;
using detail::CompletionKind;
using detail::CompletionStatus;

TEST(WindowsCompletion, RecordsAreActivity) {
    EXPECT_EQ(classify_completion(CompletionStatus::succeeded, 64, ERROR_SUCCESS),
              CompletionKind::activity);
}

TEST(WindowsCompletion, OverflowIsRescan) {
    EXPECT_EQ(classify_completion(CompletionStatus::succeeded, 0, ERROR_SUCCESS),
              CompletionKind::rescan);
    EXPECT_EQ(classify_completion(CompletionStatus::failed, 0, ERROR_NOTIFY_ENUM_DIR),
              CompletionKind::rescan);
}

TEST(WindowsCompletion, AnAbortedRequestIsRescan) {
    EXPECT_EQ(classify_completion(CompletionStatus::failed, 0, ERROR_OPERATION_ABORTED),
              CompletionKind::rescan);
}

TEST(WindowsCompletion, AVanishedDirectoryIsWatchLost) {
    for (const DWORD error :
         {ERROR_ACCESS_DENIED, ERROR_DELETE_PENDING, ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND,
          ERROR_NETNAME_DELETED, ERROR_NOT_READY, ERROR_DEVICE_NOT_CONNECTED}) {
        EXPECT_EQ(classify_completion(CompletionStatus::failed, 0, error),
                  CompletionKind::watch_lost)
            << error;
    }
}

TEST(WindowsCompletion, OtherErrorsFail) {
    EXPECT_EQ(classify_completion(CompletionStatus::failed, 0, ERROR_INVALID_PARAMETER),
              CompletionKind::failed);
    EXPECT_EQ(classify_completion(CompletionStatus::failed, 0, ERROR_INVALID_FUNCTION),
              CompletionKind::failed);
}

TEST(WindowsCompletion, TheFilterIsNamesSizesAndWrites) {
    EXPECT_EQ(detail::notify_filter,
              static_cast<DWORD>(FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE |
                                 FILE_NOTIFY_CHANGE_LAST_WRITE));
}

// Windows defers size and last-write notifications for a file that stays
// open until its metadata is flushed, so an unsynced write may go unreported
// until the handle closes. A synced append, as a journal commit makes, is
// reported at once.
TEST(WindowsWatch, SyncedAppendsThroughALongLivedHandleReportActivity) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto journal = open_journal(watched);
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    commit(journal, "first record");
    EXPECT_EQ(next(watch), WaitResult::activity);
    settle(watch);

    commit(journal, "second record");
    EXPECT_EQ(next(watch), WaitResult::activity);
}

// The system keeps one 64 KiB change buffer for the handle between requests.
// Creating far more than 64 KiB of records while the first completion is
// unread overflows it, which the next request reports.
TEST(WindowsWatch, AnOverflowedBufferReportsRescan) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    const std::string stem(120, 'n');
    for (int index = 0; index < 800; ++index) {
        write_file(watched / (stem + std::to_string(index)), "");
    }

    bool rescanned = false;
    for (int attempt = 0; attempt < 10 && !rescanned; ++attempt) {
        const auto result = watch.wait_until(Clock::now() + 2s);
        if (result == WaitResult::rescan) {
            rescanned = true;
        }
        if (result == WaitResult::timeout) {
            break;
        }
    }
    EXPECT_TRUE(rescanned);
}
} // namespace
} // namespace gyldan::fsmon::testing
