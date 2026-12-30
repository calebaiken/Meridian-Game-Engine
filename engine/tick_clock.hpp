#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace meridian::detail {
// Value and low-order residual, in seconds. Both clocks add nonnegative
// intervals. FastTwoSum recovers addition error by subtracting the larger
// operand first, without a tolerance that could move an authored cut.
struct ClockSeconds {
    double value = 0, residual = 0;
};
inline ClockSeconds addSeconds(ClockSeconds a, ClockSeconds b) {
    const double sum = a.value + b.value;
    const double error = a.value >= b.value ? (a.value - sum) + b.value : (b.value - sum) + a.value;
    const double low = error + (a.residual + b.residual);
    const double next = std::max(a.value, sum + low);
    return {next, low - (next - sum)};
}

// Runtime and standalone Physics each own an elapsed clock. Constant rates
// take a single division. Once the rate changes carry both division and
// addition error across segments, so 1/24 + 8/48 lands on 5/24.
class TickClock {
  public:
    [[nodiscard]] double time() const { return time_; }

    void advance(int hz) {
        hz = std::clamp(hz, 1, 1000);
        if (rate_ != hz) {
            if (rate_)
                origin_ = endOfSegment();
            count_ = 0;
            rate_ = hz;
        }
        ++count_;
        time_ = origin_.value == 0 ? double(count_) / rate_ : endOfSegment().value;
    }

  private:
    ClockSeconds endOfSegment() const {
        const double ticks = double(count_), rate = double(rate_);
        const double seconds = ticks / rate;
        // A plain multiply could round seconds * rate back to ticks and
        // lose the division remainder before subtraction.
        const double residual = std::fma(-seconds, rate, ticks) / rate;
        return addSeconds(origin_, {seconds, residual});
    }
    ClockSeconds origin_;
    double time_ = 0;
    std::uint64_t count_ = 0;
    int rate_ = 0;
};
} // namespace meridian::detail
