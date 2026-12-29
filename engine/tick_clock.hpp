#pragma once
#include <algorithm>
#include <cstdint>

namespace meridian::detail {
// Derive elapsed time from the tick count at each rate. Carry the rounding
// error between segments so repeated switches do not accumulate one error
// per tick. Runtime and standalone Physics each own their elapsed time.
class TickClock {
  public:
    [[nodiscard]] double time() const { return time_; }

    void advance(int hz) {
        hz = std::clamp(hz, 1, 1000);
        if (rate_ != hz) {
            if (rate_) {
                const double elapsed = double(count_) / rate_ - error_;
                error_ = (time_ - start_) - elapsed;
            }
            start_ = time_;
            count_ = 0;
            rate_ = hz;
        }
        ++count_;
        time_ = start_ + (double(count_) / rate_ - error_);
    }

  private:
    double time_ = 0, start_ = 0, error_ = 0;
    std::uint64_t count_ = 0;
    int rate_ = 0;
};
} // namespace meridian::detail
