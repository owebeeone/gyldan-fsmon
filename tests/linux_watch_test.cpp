// Linux backend: event mapping, and a queue overflow provoked for real.
#include "event_mask.h"
#include "support.h"

namespace gyldan::fsmon::testing {
namespace {
using detail::classify_mask;
using detail::Observation;

TEST(LinuxEvents, EntryChangesAreActivity) {
    for (const std::uint32_t mask :
         {std::uint32_t{IN_MODIFY}, std::uint32_t{IN_CREATE}, std::uint32_t{IN_DELETE},
          std::uint32_t{IN_MOVED_FROM}, std::uint32_t{IN_MOVED_TO},
          std::uint32_t{IN_CREATE | IN_ISDIR}}) {
        EXPECT_EQ(classify_mask(mask), Observation::activity) << mask;
    }
}

TEST(LinuxEvents, QueueOverflowIsRescan) {
    EXPECT_EQ(classify_mask(IN_Q_OVERFLOW), Observation::rescan);
}

TEST(LinuxEvents, LosingTheWatchedDirectoryIsWatchLost) {
    for (const std::uint32_t mask : {std::uint32_t{IN_DELETE_SELF}, std::uint32_t{IN_MOVE_SELF},
                                     std::uint32_t{IN_IGNORED}, std::uint32_t{IN_UNMOUNT}}) {
        EXPECT_EQ(classify_mask(mask), Observation::watch_lost) << mask;
    }
}

TEST(LinuxEvents, TheMaskCoversWritesAndEntries) {
    for (const std::uint32_t bit :
         {std::uint32_t{IN_MODIFY}, std::uint32_t{IN_CREATE}, std::uint32_t{IN_DELETE},
          std::uint32_t{IN_MOVED_FROM}, std::uint32_t{IN_MOVED_TO}, std::uint32_t{IN_DELETE_SELF},
          std::uint32_t{IN_MOVE_SELF}, std::uint32_t{IN_ONLYDIR}}) {
        EXPECT_TRUE(detail::has(detail::watch_mask, bit)) << bit;
    }
}

// inotify reports IN_MODIFY for every write, synced or not, through a handle
// that stays open.
TEST(LinuxWatch, UnsyncedWritesThroughALongLivedHandleReportActivity) {
    TempDir temp;
    const auto watched = temp.make("watched");
    std::ofstream journal(watched / "journal", std::ios::binary);
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    journal << "first record";
    journal.flush();
    EXPECT_EQ(next(watch), WaitResult::activity);
    settle(watch);

    journal << "second record";
    journal.flush();
    EXPECT_EQ(next(watch), WaitResult::activity);
}

TEST(LinuxWatch, SyncedAppendsThroughALongLivedHandleReportActivity) {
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

// Two events per round (create, delete) that differ, so inotify cannot
// coalesce them; one more round than the queue limit holds overflows it.
TEST(LinuxWatch, AnOverflowedQueueReportsRescan) {
    std::ifstream limit_file("/proc/sys/fs/inotify/max_queued_events");
    long long limit = 0;
    limit_file >> limit;
    ASSERT_GT(limit, 0);

    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    const auto entry = watched / "churn";
    for (long long round = 0; round <= limit / 2 + 16; ++round) {
        write_file(entry, "");
        std::filesystem::remove(entry);
    }

    // A larger kernel queue can span multiple bounded drains before the
    // overflow report is read.
    const auto deadline = Clock::now() + report_limit;
    auto result = watch.wait_until(deadline);
    while (result == WaitResult::activity && Clock::now() < deadline) {
        result = watch.wait_until(deadline);
    }
    EXPECT_EQ(result, WaitResult::rescan);
    write_file(entry, "x");
    EXPECT_EQ(next(watch), WaitResult::activity);
}
} // namespace
} // namespace gyldan::fsmon::testing
