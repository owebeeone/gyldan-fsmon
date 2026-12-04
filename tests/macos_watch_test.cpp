// macOS backend: event-flag mapping, and when writes are reported. FSEvents
// drops or coalesces events only under conditions a test cannot cause on
// demand, so rescan is checked through the mapping rather than provoked.
#include "event_flags.h"
#include "support.h"
#include <cerrno>
#include <optional>
#include <sys/wait.h>
#include <unistd.h>

namespace gyldan::fsmon::testing {
namespace {
using detail::classify_flags;
using detail::Observation;

TEST(MacEvents, OrdinaryChangesAreActivity) {
    EXPECT_EQ(classify_flags(kFSEventStreamEventFlagNone), Observation::activity);
    EXPECT_EQ(
        classify_flags(kFSEventStreamEventFlagItemCreated | kFSEventStreamEventFlagItemIsFile),
        Observation::activity);
    EXPECT_EQ(classify_flags(kFSEventStreamEventFlagMount), Observation::activity);
}

TEST(MacEvents, DroppedOrCoalescedEventsAreRescan) {
    EXPECT_EQ(classify_flags(kFSEventStreamEventFlagMustScanSubDirs), Observation::rescan);
    EXPECT_EQ(
        classify_flags(kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped),
        Observation::rescan);
    EXPECT_EQ(classify_flags(kFSEventStreamEventFlagMustScanSubDirs |
                             kFSEventStreamEventFlagKernelDropped),
              Observation::rescan);
}

TEST(MacEvents, AChangedRootIsWatchLost) {
    EXPECT_EQ(classify_flags(kFSEventStreamEventFlagRootChanged), Observation::watch_lost);
    EXPECT_EQ(classify_flags(kFSEventStreamEventFlagUnmount), Observation::watch_lost);
    EXPECT_EQ(
        classify_flags(kFSEventStreamEventFlagRootChanged | kFSEventStreamEventFlagMustScanSubDirs),
        Observation::watch_lost);
}

TEST(MacWatch, ChildCannotArmAfterForkEvenIfTheParentNeverArmed) {
    TempDir temp;
    const auto watched = folder(temp.make("watched"));

    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::alarm(5);
        try {
            const auto watch = DirectoryWatch::open(watched);
        } catch (const files::IoError &error) {
            ::_exit(error.fault() == files::IoFault::open_folder && error.code().value() == ENOTSUP
                        ? 0 : 1);
        } catch (...) {
            ::_exit(2);
        }
        ::_exit(3);
    }

    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

// The kernel posts a content change to FSEvents when a written file is
// closed, not when it is written or synced, so writes through a handle that
// stays open are reported only once it closes.
TEST(MacWatch, WritesThroughALongLivedHandleAreReportedWhenItCloses) {
    TempDir temp;
    const auto watched = temp.make("watched");
    std::optional<files::DiskFile> journal = open_journal(watched);
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    commit(*journal, "first record");
    commit(*journal, "second record");
    journal.reset();

    EXPECT_EQ(next(watch), WaitResult::activity);
}
} // namespace
} // namespace gyldan::fsmon::testing
