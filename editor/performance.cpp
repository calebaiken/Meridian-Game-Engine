#include "editor/controls.hpp"

namespace meridian {
using namespace controls;
namespace {
constexpr int gpuColor = 0x82c9c0;
constexpr const char* windows[] = {"Last 60", "Last 240"};
constexpr const char* scales[] = {"2 ms",    "4 ms",    "8.3 ms", "16.7 ms",
                                  "33.3 ms", "66.7 ms", "125 ms", "250 ms"};
constexpr double limits[] = {2, 4, 1000. / 120, 1000. / 60, 1000. / 30, 1000. / 15, 125, 250};
static_assert(std::size(scales) == std::size(limits));

std::string bytes(uint64_t n) {
    constexpr const char* units[] = {"B", "KiB", "MiB", "GiB"};
    double amount = double(n);
    int unit = 0;
    while (amount >= 1024 && unit < 3) {
        amount /= 1024;
        ++unit;
    }
    char value[48];
    std::snprintf(value, sizeof(value), unit ? "%.2f %s" : "%.0f %s", amount, units[unit]);
    return value;
}

std::string milliseconds(double value) {
    char text[48];
    std::snprintf(text, sizeof(text), value < 1 ? "%.3f ms" : "%.2f ms", value);
    return text;
}

const char* gpuState(GpuTiming state) {
    switch (state) {
    case GpuTiming::Pending:
        return "Pending";
    case GpuTiming::Busy:
        return "Busy (no query slot)";
    case GpuTiming::Disjoint:
        return "Disjoint";
    default:
        return "Unavailable";
    }
}

void metric(const char* label, const std::string& value, const char* detail, int tint = cream) {
    const float space = width();
    const float x = I::GetCursorPosX();
    const float right = I::CalcTextSize(value.c_str()).x;
    txt(tint == cream ? muted : tint, label);
    if (I::GetItemRectSize().x + right + 4 < space)
        I::SameLine(x + space - right);
    txt(tint, value.c_str());
    const auto p = I::GetItemRectMin();
    if (I::IsWindowHovered() && I::IsMouseHoveringRect({I::GetWindowPos().x + x, p.y}, I::GetItemRectMax()))
        I::SetTooltip("%s", detail);
}

// One fixed horizontal interval per viewport draw. Missing GPU timestamps
// break the trace. Never bridge them with a false zero or an interpolated line.
const FrameTiming* chart(std::span<const FrameTiming> frames, int count, double limit, float height,
                         uint64_t& pin) {
    const auto p = I::GetCursorScreenPos();
    const float w = width();
    const float top = p.y + 10, bottom = p.y + height - 10;
    const float left = p.x + 40, right = p.x + w - 5;
    const float step = (right - left) / (count - 1);
    const float start = right - (int(frames.size()) - 1) * step;
    I::InvisibleButton("##frameHistory", {w, height});
    const bool hover = I::IsItemHovered();
    auto* dl = I::GetWindowDrawList();
    dl->AddRectFilled(p, {p.x + w, p.y + height}, ink(bg), 4);
    auto y = [&](double ms) { return bottom - float(std::clamp(ms / limit, 0., 1.)) * (bottom - top); };
    for (double tick : {0., limit * .5, limit}) {
        char value[20];
        std::snprintf(value, sizeof(value), tick == std::floor(tick) ? "%.0f" : "%.1f", tick);
        dl->AddText({left - 6 - I::CalcTextSize(value).x, y(tick) - I::GetFontSize() / 2}, ink(muted), value);
        dl->AddLine({left, y(tick)}, {right, y(tick)}, ink(edge));
    }
    if (frames.empty()) {
        pin = 0;
        const char* text = "No draws yet";
        const auto size = I::CalcTextSize(text);
        const ImVec2 a{(left + right - size.x) / 2, (top + bottom - size.y) / 2};
        dl->AddRectFilled({a.x - 5, a.y}, {a.x + size.x + 5, a.y + size.y}, ink(bg));
        dl->AddText(a, ink(muted), text);
        return nullptr;
    }
    const int last = int(frames.size()) - 1;
    const int cursor =
        hover ? std::clamp(int(std::round((I::GetMousePos().x - start) / step)), 0, last) : last;
    if (I::IsItemClicked())
        pin = pin ? 0 : frames[cursor].serial;
    int at = cursor;
    if (pin) {
        auto item = std::lower_bound(frames.begin(), frames.end(), pin,
                                     [](const FrameTiming& f, uint64_t id) { return f.serial < id; });
        if (item == frames.end() || item->serial != pin)
            pin = 0;
        else
            at = int(item - frames.begin());
    }
    // At compact sizes 240 intervals can be narrower than a logical pixel.
    // Allow the user to reach every draw without moving the scene camera.
    I::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const float wheel = I::GetIO().MouseWheel;
    if (hover && wheel != 0) {
        at = std::clamp(at + (wheel > 0 ? -1 : 1), 0, last);
        pin = frames[at].serial;
    }
    const float line = start + at * step;
    dl->AddLine({line, top - 4}, {line, bottom + 4}, ink(pin ? rose : cream, .65f));
    for (bool gpu : {false, true}) {
        const auto color = ink(gpu ? gpuColor : gold);
        bool connect = false;
        ImVec2 previous{};
        for (int i = 0; i <= last; ++i) {
            const auto& f = frames[i];
            if (gpu && f.gpu != GpuTiming::Ready) {
                connect = false;
                continue;
            }
            const double ms = gpu ? f.gpuMs : f.cpuMs;
            const ImVec2 point{start + i * step, y(ms)};
            if (connect)
                dl->AddLine(previous, point, color, 1.6f);
            if (!connect || i == at)
                dl->AddCircleFilled(point, i == at ? 3.2f : 1.5f, color);
            if (ms > limit)
                dl->AddTriangleFilled({point.x, top - 7}, {point.x - 3, top - 2}, {point.x + 3, top - 2},
                                      color);
            previous = point;
            connect = true;
        }
    }
    return &frames[at];
}
} // namespace

bool Studio::canProfile() const {
    return !drag.mode && !viewMoved && !liveEdit && !taperEdit.entity && !writer;
}

void Studio::togglePerformance(bool restart) {
    if (!canProfile())
        return;
    const bool wasOpen = renderer.profiling();
    profilePin = 0;
    profileSerial = 0;
    profilePolls = 0;
    try {
        if (wasOpen)
            renderer.setProfiling(false);
        if (!wasOpen || restart)
            renderer.setProfiling(true);
        if (!wasOpen)
            wideView = false;
    } catch (const std::exception& e) {
        alert(e.what());
    }
}

void Studio::performancePanel() {
    const bool compact = I::GetWindowHeight() < 625;
    const float actionX = I::GetCursorPosX() + width() - 64;
    I::PushFont(bold, 19);
    I::AlignTextToFramePadding();
    txt(cream, "Performance");
    I::PopFont();
    I::SameLine(actionX);
    I::BeginDisabled(!canProfile());
    const bool close = button("Close", 64, 3, 29);
    hint("Stop profiling and return to the inspector. This releases the history.");
    I::EndDisabled();
    if (close) {
        togglePerformance();
        return;
    }

    // profile() checks available queries without a GPU wait. Do not retain its
    // borrowed storage, even for pinned draws. A serial follows the rolling window.
    const auto history = renderer.profile();
    // Presentation can make timestamps readable just after the last UI pass.
    // Allow three more UI passes per new query, including normal settle frames.
    // Neither a stuck query nor a full queue can keep an idle editor awake.
    const auto pending = std::find_if(history.rbegin(), history.rend(), [](const FrameTiming& frame) {
        return frame.gpu == GpuTiming::Pending;
    });
    if (pending == history.rend())
        profilePolls = 0;
    else if (pending->serial > profileSerial) {
        profileSerial = pending->serial;
        profilePolls = 3;
    } else if (profilePolls > 0)
        --profilePolls;
    I::PushFont(ui, 16);
    I::AlignTextToFramePadding();
    I::TextColored(color(muted), "%zu / %d frames", history.size(), profileCapacity);
    hint("Successful viewport draws held in memory. Idle time and exports add no samples.");
    I::SameLine(actionX);
    I::BeginDisabled(history.empty() || !canProfile());
    const bool clear = button("Clear", 64, 0, 27);
    hint("Discard the timing history and resume on the next viewport draw.");
    I::EndDisabled();
    if (clear) {
        I::PopFont();
        togglePerformance(true);
        return;
    }
    I::PushStyleVar(ImGuiStyleVar_ItemSpacing, {6, compact ? 4.f : 6.f});
    I::PushStyleVar(ImGuiStyleVar_FramePadding, {6, 4});
    const float half = std::floor((width() - 6) * .5f);
    choice("##historyRange", profileWindow, windows, half);
    hint("Horizontal range in viewport draws, newest at the right.");
    I::SameLine();
    choice("##historyScale", profileScale, scales);
    hint("CPU and GPU share one vertical scale. Triangles flag values above the scale.");
    I::PopStyleVar();
    const int count = profileWindow ? profileCapacity : 60;
    const auto frames = history.last(std::min(history.size(), size_t(count)));
    const auto* selected = chart(frames, count, limits[profileScale], compact ? 92.f : 126.f, profilePin);
    if (!selected) {
        note("Move the camera or start playback to record viewport draws.");
        note("Idle scenes stay idle. Exports and the editor interface are excluded.");
        I::PopStyleVar();
        I::PopFont();
        return;
    }
    const bool inspecting = I::IsItemHovered();
    I::TextColored(color(profilePin ? rose : muted), "%s #%llu",
                   profilePin   ? "Pinned"
                   : inspecting ? "Draw"
                                : "Latest",
                   static_cast<unsigned long long>(selected->serial));
    const char* action = profilePin ? "Release pin" : "Pin latest";
    const float at = I::GetCursorPosX() + width() - 94;
    if (I::GetItemRectMax().x + 6 <= I::GetWindowPos().x + at) {
        I::SameLine(at);
        I::PushStyleVar(ImGuiStyleVar_FramePadding, {3, 1});
        if (button(action, 94, profilePin ? 1 : 3, 20))
            profilePin = profilePin ? 0 : frames.back().serial;
        I::PopStyleVar();
        hint("Hover the graph to inspect a draw. Click to pin or release it. Scroll to step through draws.");
    }
    const auto& f = *selected;
    metric("CPU draw", milliseconds(f.cpuMs), "Renderer work including preparation and driver waits.", gold);
    metric("Preparation", milliseconds(f.prepareMs),
           "Part of CPU draw. Includes culling, animation, draw setup and uploads.");
    metric("GPU", f.gpu == GpuTiming::Ready ? milliseconds(f.gpuMs) : gpuState(f.gpu),
           f.gpu == GpuTiming::Busy
               ? "The timestamp query queue was full. This draw has no GPU measurement."
               : "GPU timestamp interval. May include queue gaps. Missing data leaves gaps in the graph.",
           gpuColor);
    I::Separator();
    if (I::BeginChild("Workload", {0, 0})) {
        const auto& s = f.stats;
        I::TextColored(color(gold), "Workload    /    %d × %d", s.width, s.height);
        metric("Triangles", std::to_string(s.triangles),
               "Geometry submitted for the camera before clipping.");
        metric("Draws", std::to_string(s.draws), "Camera geometry batches, excluding full-screen passes.");
        metric("Shadow draws", std::to_string(uint64_t(s.shadowDraws) + s.shadowFaceDraws),
               "Sun and local shadow batches across all active faces.");
        metric("Poses", std::to_string(s.posesEvaluated), "Animation poses evaluated for this draw.");
        metric("Vertex upload", bytes(s.animatedBytes), "Animated vertex data transferred in this draw.");
        metric("Pose scratch", bytes(s.poseScratchBytes), "Reusable pose workspace retained after the draw.");
        metric("Rig data", bytes(s.rigBytes), "Retained rig data for resident models.");
        metric("Instance upload", bytes(s.uploadBytes), "Instance records for camera and shadow draws.");
        metric("Visible mesh objects", std::to_string(s.visible),
               "Enabled objects with mesh bounds touching the camera view. A hidden light mesh is excluded.");
        metric("Culled mesh objects", std::to_string(s.culled),
               "Enabled objects with mesh bounds outside the camera view. They can still cast shadows.");
        I::Separator();
        txt(gold, "Displayed history");
        int ready = 0;
        double cpu = 0, gpu = 0;
        for (const auto& sample : frames) {
            cpu += sample.cpuMs;
            if (sample.gpu == GpuTiming::Ready) {
                ++ready;
                gpu += sample.gpuMs;
            }
        }
        metric("CPU mean", milliseconds(cpu / frames.size()), "Mean CPU draw time in the displayed range.");
        metric("GPU mean", ready ? milliseconds(gpu / ready) : "No readings",
               "Only completed, valid GPU measurements enter this mean.");
        metric("GPU ready", std::to_string(ready) + " / " + std::to_string(frames.size()),
               "Valid GPU readings in the displayed range.");
    }
    I::EndChild();
    I::PopStyleVar();
    I::PopFont();
}
} // namespace meridian
