#pragma once
#include "engine/d3d11/device.hpp"
#include "engine/renderer.hpp"
#include <array>
#include <chrono>
#include <vector>

namespace meridian::d3d {
// Lives on the same immediate-context thread as the renderer. A full GPU
// queue must never force CPU submission to wait for a timing measurement.
class FrameProfiler {
  public:
    FrameProfiler(const DeviceContext& context, int queueDepth);
    void begin() noexcept;
    void prepared() noexcept;
    void complete(const RenderStats& stats) noexcept;
    void cancel() noexcept;
    std::span<const FrameTiming> read() noexcept;

  private:
    using Clock = std::chrono::steady_clock;
    struct Interval {
        ComPtr<ID3D11Query> clock, start, stop;
        uint64_t serial = 0;
    };
    void endQueries() noexcept;
    void poll() noexcept;
    ID3D11DeviceContext* dc;
    Clock::time_point start, preparedAt;
    std::vector<Interval> intervals;
    size_t first = 0, pending = 0;
    Interval* active = nullptr;
    uint64_t count = 0;
    // Mirror the ring so the UI can borrow a contiguous range, even at wrap.
    std::array<FrameTiming, 2 * profileCapacity> history;
};
} // namespace meridian::d3d
