#include "pending.h"
#include <gtest/gtest.h>

namespace gyldan::fsmon::detail {
namespace {
TEST(Pending, StartsEmpty) {
    Pending pending;
    EXPECT_TRUE(pending.is_empty());
    EXPECT_FALSE(pending.is_lost());
    EXPECT_EQ(pending.take(), std::nullopt);
}

TEST(Pending, ActivityIsReportedOnce) {
    Pending pending;
    pending.note(Observation::activity);
    pending.note(Observation::activity);
    EXPECT_EQ(pending.take(), WaitResult::activity);
    EXPECT_TRUE(pending.is_empty());
    EXPECT_EQ(pending.take(), std::nullopt);
}

TEST(Pending, RescanOutranksActivityInEitherOrder) {
    Pending before;
    before.note(Observation::activity);
    before.note(Observation::rescan);
    EXPECT_EQ(before.take(), WaitResult::rescan);
    EXPECT_EQ(before.take(), std::nullopt);

    Pending after;
    after.note(Observation::rescan);
    after.note(Observation::activity);
    EXPECT_EQ(after.take(), WaitResult::rescan);
}

TEST(Pending, WatchLostOutranksEverythingAndStays) {
    Pending pending;
    pending.note(Observation::rescan);
    pending.note(Observation::watch_lost);
    pending.note(Observation::activity);
    EXPECT_TRUE(pending.is_lost());
    EXPECT_EQ(pending.take(), WaitResult::watch_lost);
    EXPECT_EQ(pending.take(), WaitResult::watch_lost);
    EXPECT_TRUE(pending.is_lost());
}
} // namespace
} // namespace gyldan::fsmon::detail
