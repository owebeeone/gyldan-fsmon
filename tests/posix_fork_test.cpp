// A child that inherits a watch through fork can dispose of it, cannot use
// it, and leaves the parent's watch working.
#include "support.h"
#include <sys/wait.h>
#include <unistd.h>

namespace gyldan::fsmon::testing {
namespace {
enum class ChildOutcome : int {
    disposed = 0,
    wait_allowed = 1,
    wrong_refusal = 2,
    other_error = 3
};

ChildOutcome dispose_inherited(DirectoryWatch &watch) noexcept {
    auto outcome = ChildOutcome::disposed;
    try {
        watch.wait_until(Clock::now());
        outcome = ChildOutcome::wait_allowed;
    } catch (const InvalidWatchUse &refusal) {
        if (refusal.fault() != WatchUseFault::inherited) {
            outcome = ChildOutcome::wrong_refusal;
        }
    } catch (...) {
        outcome = ChildOutcome::other_error;
    }
    watch.request_stop();
    {
        const DirectoryWatch disposed(std::move(watch));
    }
    return outcome;
}

TEST(PosixWatch, AForkedChildDisposesOfAnInheritedWatch) {
    TempDir temp;
    const auto watched = temp.make("watched");
    auto watch = DirectoryWatch::open(folder(watched));
    settle(watch);

    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::_exit(static_cast<int>(dispose_inherited(watch)));
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(static_cast<ChildOutcome>(WEXITSTATUS(status)), ChildOutcome::disposed);

    write_file(watched / "after-fork", "x");
    EXPECT_EQ(next(watch), WaitResult::activity);
}
} // namespace
} // namespace gyldan::fsmon::testing
