#include "engine/d3d11/profile.hpp"
#include <algorithm>

namespace meridian::d3d {
FrameProfiler::FrameProfiler(const DeviceContext& context, int queueDepth) : dc(context.dc.Get()) {
    auto create = [&](D3D11_QUERY type, ComPtr<ID3D11Query>& query) {
        const D3D11_QUERY_DESC desc{type, 0};
        return SUCCEEDED(context.device->CreateQuery(&desc, query.GetAddressOf()));
    };
    intervals.reserve(queueDepth);
    for (int i = 0; i < queueDepth; ++i) {
        auto& q = intervals.emplace_back();
        if (!create(D3D11_QUERY_TIMESTAMP_DISJOINT, q.clock) || !create(D3D11_QUERY_TIMESTAMP, q.start) ||
            !create(D3D11_QUERY_TIMESTAMP, q.stop)) {
            intervals.pop_back();
            break; // Retain any complete sets. CPU measurements still work with none.
        }
    }
}

void FrameProfiler::poll() noexcept {
    auto query = [&](ID3D11Query* q, auto& result) {
        return dc->GetData(q, &result, sizeof(result), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    };
    // These ranges are ordered in one immediate context. Stop on the first
    // unfinished result rather than scanning an entire offline queue per draw.
    while (pending) {
        auto& q = intervals[first];
        // Check the enclosing interval first, once per poll. The timestamps
        // can still be outstanding even after the frequency is available.
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
        UINT64 a = 0, b = 0;
        HRESULT hr = query(q.clock.Get(), clock);
        if (hr == S_OK)
            hr = query(q.stop.Get(), b);
        if (hr == S_OK)
            hr = query(q.start.Get(), a);
        if (hr == S_FALSE)
            break;
        first = (first + 1) % intervals.size();
        --pending;
        if (!q.serial)
            continue; // A failed draw has no row.
        const auto i = (q.serial - 1) % profileCapacity;
        auto& row = history[i];
        if (row.serial != q.serial)
            continue; // The application has already overwritten this row.
        if (hr != S_OK)
            row.gpu = GpuTiming::Unavailable;
        else if (clock.Disjoint || !clock.Frequency || b < a)
            row.gpu = GpuTiming::Disjoint;
        else {
            row.gpu = GpuTiming::Ready;
            row.gpuMs = double(b - a) * 1000.0 / double(clock.Frequency);
        }
        history[i + profileCapacity] = row;
    }
}

void FrameProfiler::begin() noexcept {
    start = Clock::now();
    poll();
    if (pending < intervals.size()) {
        active = &intervals[(first + pending) % intervals.size()];
        dc->Begin(active->clock.Get());
        dc->End(active->start.Get());
    }
}

void FrameProfiler::prepared() noexcept {
    preparedAt = Clock::now();
}

void FrameProfiler::endQueries() noexcept {
    if (active) {
        dc->End(active->stop.Get());
        dc->End(active->clock.Get());
        ++pending;
        active = nullptr;
    }
}

void FrameProfiler::cancel() noexcept {
    if (active)
        active->serial = 0;
    endQueries();
}

void FrameProfiler::complete(const RenderStats& stats) noexcept {
    const auto i = count % profileCapacity;
    const bool submitted = active != nullptr;
    if (active)
        active->serial = count + 1;
    endQueries();
    using Milliseconds = std::chrono::duration<double, std::milli>;
    const auto end = Clock::now();
    auto gpu =
        submitted ? GpuTiming::Pending : (intervals.empty() ? GpuTiming::Unavailable : GpuTiming::Busy);
    history[i] = {
        ++count, Milliseconds(end - start).count(), Milliseconds(preparedAt - start).count(), 0, gpu, stats};
    history[i + profileCapacity] = history[i];
}

std::span<const FrameTiming> FrameProfiler::read() noexcept {
    poll();
    const auto size = std::min<uint64_t>(count, profileCapacity);
    return {history.data() + (count - size) % profileCapacity, size};
}
} // namespace meridian::d3d
