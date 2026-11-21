#pragma once
#include <gyldan/fsmon/directory_watch.h>
#include <optional>

namespace gyldan::fsmon::detail {
// What one native event or completion says about the watched directory.
enum class Observation { activity, rescan, watch_lost };

// Reports seen by a backend and not yet returned by wait_until(). The
// strongest report wins; watch_lost is never cleared, because the native
// watch it describes cannot recover.
class Pending {
  public:
    void note(Observation observation) noexcept {
        const auto level = level_of(observation);
        if (level > level_) {
            level_ = level;
        }
    }

    bool is_empty() const noexcept {
        return level_ == Level::none;
    }

    bool is_lost() const noexcept {
        return level_ == Level::lost;
    }

    // The strongest pending report, cleared unless the watch is lost.
    std::optional<WaitResult> take() noexcept {
        switch (level_) {
        case Level::none:
            return std::nullopt;
        case Level::activity:
            level_ = Level::none;
            return WaitResult::activity;
        case Level::rescan:
            level_ = Level::none;
            return WaitResult::rescan;
        case Level::lost:
            return WaitResult::watch_lost;
        }
        return std::nullopt;
    }

  private:
    enum class Level { none, activity, rescan, lost };

    static Level level_of(Observation observation) noexcept {
        switch (observation) {
        case Observation::activity:
            return Level::activity;
        case Observation::rescan:
            return Level::rescan;
        case Observation::watch_lost:
            return Level::lost;
        }
        return Level::lost;
    }

    Level level_ = Level::none;
};
} // namespace gyldan::fsmon::detail
