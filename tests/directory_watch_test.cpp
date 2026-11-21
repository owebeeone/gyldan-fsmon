#include "support.h"
#include <atomic>
#include <gyldan/testing/reason.h>
#include <optional>
#include <thread>
#include <vector>

namespace gyldan::fsmon::testing {
namespace {
TEST(DirectoryWatch, CreatingAFileReportsActivity) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    write_file(watched / "created", "x");

    EXPECT_EQ(next(watch), WaitResult::activity);
}

TEST(DirectoryWatch, RenamingAnEntryReportsActivity) {
    TempDir temp;
    const auto watched = temp.make("watched");
    write_file(watched / "before", "x");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    std::filesystem::rename(watched / "before", watched / "after");

    EXPECT_EQ(next(watch), WaitResult::activity);
}

TEST(DirectoryWatch, DeletingAnEntryReportsActivity) {
    TempDir temp;
    const auto watched = temp.make("watched");
    write_file(watched / "doomed", "x");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    std::filesystem::remove(watched / "doomed");

    EXPECT_EQ(next(watch), WaitResult::activity);
}

TEST(DirectoryWatch, SiblingDirectoriesAreQuiet) {
    TempDir temp;
    const auto watched = temp.make("watched");
    const auto sibling = temp.make("sibling");
    write_file(sibling / "existing", "x");
    std::ofstream held(sibling / "held", std::ios::binary);
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    write_file(sibling / "created", "x");
    held << "record";
    held.flush();
    std::filesystem::rename(sibling / "existing", sibling / "renamed");
    std::filesystem::remove(sibling / "created");
    std::filesystem::create_directory(sibling / "nested");

    EXPECT_EQ(watch.wait_until(Clock::now() + 1s), WaitResult::timeout);
}

TEST(DirectoryWatch, TimesOutWithoutActivity) {
    TempDir temp;
    auto watch = DirectoryWatch::open(folder(temp.make("watched")));
    settle(watch);

    const auto started = Clock::now();
    EXPECT_EQ(watch.wait_until(started + 200ms), WaitResult::timeout);
    EXPECT_GE(Clock::now() - started, 200ms);
}

TEST(DirectoryWatch, PastDeadlineReturnsAtOnce) {
    TempDir temp;
    auto watch = DirectoryWatch::open(folder(temp.make("watched")));
    settle(watch);

    const auto started = Clock::now();
    EXPECT_EQ(watch.wait_until(started - 1s), WaitResult::timeout);
    EXPECT_LT(Clock::now() - started, 2s);
}

TEST(DirectoryWatch, PendingActivityIsReportedWithoutBlocking) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    write_file(watched / "created", "x");
    std::this_thread::sleep_for(500ms);

    EXPECT_EQ(watch.wait_until(Clock::now()), WaitResult::activity);
}

TEST(DirectoryWatch, StopFromAnotherThreadWakesABlockedWait) {
    TempDir temp;
    auto watch = DirectoryWatch::open(folder(temp.make("watched")));
    settle(watch);

    std::optional<WaitResult> result;
    const auto started = Clock::now();
    std::thread consumer([&] { result = watch.wait_until(Clock::now() + 60s); });
    std::this_thread::sleep_for(200ms);
    watch.request_stop();
    consumer.join();

    EXPECT_EQ(result, WaitResult::stopped);
    EXPECT_LT(Clock::now() - started, 10s);
}

TEST(DirectoryWatch, StopIsIdempotentAndConcurrent) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));

    std::optional<WaitResult> result;
    std::thread consumer([&] { result = watch.wait_until(Clock::now() + 60s); });
    std::vector<std::thread> stoppers;
    for (int index = 0; index < 8; ++index) {
        stoppers.emplace_back([&] { watch.request_stop(); });
    }
    for (auto &stopper : stoppers) {
        stopper.join();
    }
    consumer.join();
    watch.request_stop();

    EXPECT_EQ(result, WaitResult::stopped);
    write_file(watched / "after-stop", "x");
    EXPECT_EQ(watch.wait_until(Clock::now() + 1s), WaitResult::stopped);
    EXPECT_EQ(watch.wait_until(Clock::now() + 1s), WaitResult::stopped);
}

TEST(DirectoryWatch, StopBeforeWaitReturnsStopped) {
    TempDir temp;
    auto watch = DirectoryWatch::open(folder(temp.make("watched")));

    watch.request_stop();

    const auto started = Clock::now();
    EXPECT_EQ(watch.wait_until(started + 60s), WaitResult::stopped);
    EXPECT_LT(Clock::now() - started, 10s);
}

TEST(DirectoryWatch, ASecondConcurrentWaitIsRefused) {
    TempDir temp;
    auto watch = DirectoryWatch::open(folder(temp.make("watched")));
    settle(watch);

    std::atomic<bool> waiting{false};
    std::optional<WaitResult> result;
    std::thread consumer([&] {
        waiting = true;
        result = watch.wait_until(Clock::now() + 60s);
    });
    while (!waiting) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(200ms);

    EXPECT_EQ(gyldan::testing::reason_of(&InvalidWatchUse::fault,
                                         [&] { watch.wait_until(Clock::now() + 1s); }),
              WatchUseFault::concurrent_wait);

    watch.request_stop();
    consumer.join();
    EXPECT_EQ(result, WaitResult::stopped);
}

TEST(DirectoryWatch, RepeatedOpenAndClose) {
    TempDir temp;
    const auto watched = temp.make("watched");
    for (int round = 0; round < 200; ++round) {
        auto watch = DirectoryWatch::open(folder(watched));
        if (round % 50 == 0) {
            write_file(watched / ("round-" + std::to_string(round)), "x");
            EXPECT_EQ(next(watch), WaitResult::activity);
        }
    }
    auto last = DirectoryWatch::open(folder(watched));
    settle(last);
    write_file(watched / "last", "x");
    EXPECT_EQ(next(last), WaitResult::activity);
}

TEST(DirectoryWatch, DestroyingWhileAWaitIsBlockedStopsIt) {
    TempDir temp;
    std::optional<DirectoryWatch> watch = DirectoryWatch::open(folder(temp.make("watched")));
    settle(*watch);

    std::atomic<bool> waiting{false};
    std::optional<WaitResult> result;
    std::thread consumer([&] {
        waiting = true;
        result = watch->wait_until(Clock::now() + 60s);
    });
    while (!waiting) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(200ms);
    watch.reset();
    consumer.join();

    EXPECT_EQ(result, WaitResult::stopped);
}

TEST(DirectoryWatch, DestroyingWithUnreadChangesIsSafe) {
    TempDir temp;
    const auto watched = temp.make("watched");
    for (int round = 0; round < 20; ++round) {
        auto watch = DirectoryWatch::open(folder(watched));
        for (int index = 0; index < 20; ++index) {
            write_file(watched / ("entry-" + std::to_string(index)), "x");
        }
        if (round % 2 == 0) {
            std::this_thread::sleep_for(20ms);
        }
    }
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);
    std::filesystem::remove(watched / "entry-0");
    EXPECT_EQ(next(watch), WaitResult::activity);
}

TEST(DirectoryWatch, MovingTransfersTheWatch) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto first = DirectoryWatch::open(folder(watched));
    settle(first);
    const auto identity = first.identity();

    DirectoryWatch second(std::move(first));
    EXPECT_EQ(second.identity(), identity);
    EXPECT_EQ(first.wait_until(Clock::now() + 1s), WaitResult::stopped);
    first.request_stop();

    write_file(watched / "created", "x");
    EXPECT_EQ(next(second), WaitResult::activity);

    auto other = DirectoryWatch::open(folder(temp.make("other")));
    other = std::move(second);
    EXPECT_EQ(other.identity(), identity);
    write_file(watched / "again", "x");
    EXPECT_EQ(next(other), WaitResult::activity);
}

TEST(DirectoryWatch, AWatchOpenedOnAnotherThreadKeepsWorking) {
    TempDir temp;
    const auto watched = temp.make("watched");
    std::optional<DirectoryWatch> watch;
    std::thread opener([&] { watch.emplace(DirectoryWatch::open(folder(watched))); });
    opener.join();

    write_file(watched / "created", "x");

    // Windows cancels a thread's I/O when the thread exits, so the request
    // issued by the opener may surface as rescan before activity is seen.
    const auto first = next(*watch);
    EXPECT_TRUE(first == WaitResult::activity || first == WaitResult::rescan);
    settle(*watch);
    write_file(watched / "again", "x");
    EXPECT_EQ(next(*watch), WaitResult::activity);
}

TEST(DirectoryWatch, DeletingTheDirectoryReportsWatchLost) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    std::filesystem::remove(watched);

    EXPECT_EQ(ending(watch), WaitResult::watch_lost);
    EXPECT_EQ(watch.wait_until(Clock::now()), WaitResult::watch_lost);
    watch.request_stop();
    EXPECT_EQ(watch.wait_until(Clock::now()), WaitResult::stopped);
}

TEST(DirectoryWatch, RenamingTheDirectoryReportsWatchLost) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    std::filesystem::rename(watched, temp.path() / "moved");

    EXPECT_EQ(ending(watch), WaitResult::watch_lost);
    EXPECT_THROW(directory_identity(folder(watched)), files::NotFound);
}

TEST(DirectoryWatch, ReplacingTheDirectoryReportsWatchLost) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    std::filesystem::rename(watched, temp.path() / "previous");
    std::filesystem::create_directory(watched);

    EXPECT_EQ(ending(watch), WaitResult::watch_lost);
    EXPECT_NE(directory_identity(folder(watched)), watch.identity());

    auto rearmed = DirectoryWatch::open(folder(watched));
    EXPECT_EQ(rearmed.identity(), directory_identity(folder(watched)));
    settle(rearmed);
    write_file(watched / "created", "x");
    EXPECT_EQ(next(rearmed), WaitResult::activity);
}

TEST(DirectoryWatch, IdentityNamesTheArmedDirectory) {
    TempDir temp;
    const auto watched = temp.make("watched");
    const auto other = temp.make("other");
    auto watch = DirectoryWatch::open(folder(watched));

    EXPECT_EQ(watch.identity(), directory_identity(folder(watched)));
    EXPECT_NE(watch.identity(), directory_identity(folder(other)));
    EXPECT_EQ(watch.folder(), folder(watched));
}

TEST(DirectoryWatch, AMissingFolderIsNotFound) {
    TempDir temp;
    EXPECT_THROW(DirectoryWatch::open(folder(temp.path() / "missing")), files::NotFound);
    EXPECT_THROW(directory_identity(folder(temp.path() / "missing")), files::NotFound);
}

TEST(DirectoryWatch, AFileIsNotAFolder) {
    TempDir temp;
    write_file(temp.path() / "plain", "x");
    EXPECT_EQ(
        gyldan::testing::reason_of(&files::IoError::fault,
                                   [&] { DirectoryWatch::open(folder(temp.path() / "plain")); }),
        files::IoFault::open_folder);
    EXPECT_EQ(
        gyldan::testing::reason_of(&files::IoError::fault,
                                   [&] { directory_identity(folder(temp.path() / "plain")); }),
        files::IoFault::open_folder);
}
} // namespace
} // namespace gyldan::fsmon::testing
