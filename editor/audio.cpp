#include "editor/controls.hpp"

namespace meridian {
using namespace controls;
namespace {
// Continuous clip time, after trimming. The mixer evaluates the same ramps
// on discrete samples. The display never decodes or estimates source audio.
struct Envelope {
    double duration, attack, release, peak, ceiling;

    explicit Envelope(const AudioClip& c)
        : duration(c.duration), attack(c.fadeIn), release(duration - c.fadeOut), peak(c.gain),
          ceiling(std::max(1.f, c.gain)) {
        if (attack > release) {
            // The minimum of the two ramps peaks at their intersection.
            const double fraction = duration / (double(c.fadeIn) + c.fadeOut);
            attack = release = fraction * c.fadeIn;
            peak *= fraction;
        }
    }
    double gain(double t) const {
        if (t < attack)
            return peak * t / attack;
        if (t > release)
            return peak * (duration - t) / (duration - release);
        return peak;
    }
    void draw(ImVec2 baseline, float span, float height, double visible) const {
        if (span < 1 || visible <= 0)
            return;
        // Clip at the sequence boundary without squeezing the tail to fit.
        ImVec2 points[6];
        int n = 0;
        double previous = -1;
        for (double t : {0., attack, release, visible}) {
            if (t <= previous || t > visible)
                continue;
            points[n++] = {baseline.x + span * float(t / visible),
                           baseline.y - height * float(gain(t) / ceiling)};
            previous = t;
        }
        auto* dl = I::GetWindowDrawList();
        if (peak > 0) {
            int count = n;
            if (points[n - 1].y < baseline.y)
                points[count++] = {baseline.x + span, baseline.y};
            if (points[0].y < baseline.y)
                points[count++] = baseline;
            dl->AddConvexPolyFilled(points, count, ink(success, .23f));
        }
        dl->AddPolyline(points, n, ink(success), 0, 1.6f);
    }
};

bool reading() {
    return I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) ||
           (I::IsItemFocused() && I::GetIO().NavVisible);
}
std::string fileName(const AudioClip& c) {
    return utf8(nativePath(c.path).filename().native());
}
std::string title(const AudioClip& c, int index) {
    return std::to_string(index + 1) + "   " + fileName(c);
}
void pathHint(const AudioClip& c) {
    if (reading() && I::BeginTooltip()) {
        I::PushTextWrapPos(28 * I::GetFontSize());
        I::TextUnformatted(c.path.c_str());
        I::TextDisabled("Start %.3f s   /   Duration %.3f s", c.start, c.duration);
        I::PopTextWrapPos();
        I::EndTooltip();
    }
}

void clipList(const std::vector<AudioClip>& clips, int& index) {
    const auto p = I::GetCursorScreenPos();
    const auto pad = I::GetStyle().FramePadding;
    const float room = width() - I::GetFrameHeight() - 2 * pad.x;
    I::SetNextWindowSizeConstraints({360, 0}, {360, 288});
    I::SetNextItemWidth(-1);
    // A literal '##' is legal in a filename. Use only the clip index as its ID.
    if (I::BeginCombo("##sound-clip", "")) {
        ImGuiListClipper rows;
        rows.Begin(int(clips.size()), 24 + I::GetStyle().ItemSpacing.y);
        if (index >= 0)
            rows.IncludeItemByIndex(index);
        while (rows.Step())
            for (int i = rows.DisplayStart; i < rows.DisplayEnd; i++) {
                const auto& c = clips[i];
                I::PushID(i);
                const auto at = I::GetCursorScreenPos();
                const float right = at.x + width();
                if (I::Selectable("##clip", index == i, 0, {0, 24}))
                    index = i;
                if (index == i)
                    I::SetItemDefaultFocus();
                if (I::IsItemVisible()) {
                    char start[32];
                    std::snprintf(start, sizeof(start), "%.3f s", c.start);
                    const float x = right - I::CalcTextSize(start).x - 4;
                    fittedText({at.x + 4, at.y + 3}, x - at.x - 14, cream, title(c, i));
                    I::GetWindowDrawList()->AddText({x, at.y + 3}, ink(muted), start);
                    pathHint(c);
                }
                I::PopID();
            }
        I::EndCombo();
    }
    if (I::IsItemVisible()) {
        fittedText({p.x + pad.x, p.y + pad.y}, room, cream,
                   index >= 0 ? title(clips[index], index) : "Select a clip");
        if (index >= 0)
            pathHint(clips[index]);
    }
}

void gainPlot(const AudioClip& c, double time, ImFont* font) {
    const Envelope env(c);
    I::PushFont(font, 16);
    I::PushStyleVar(ImGuiStyleVar_ItemSpacing, {I::GetStyle().ItemSpacing.x, 3});
    char peak[36];
    std::snprintf(peak, sizeof(peak), "Peak %.3f×", env.peak);
    const float end = I::GetCursorPosX() + width();
    txt(muted, "Clip gain");
    I::SameLine(end - I::CalcTextSize(peak).x);
    txt(success, peak);
    I::PopStyleVar();
    I::PopFont();
    auto p = I::GetCursorScreenPos();
    const float w = width();
    I::Dummy({w, 36});
    if (!I::IsItemVisible())
        return;
    auto* dl = I::GetWindowDrawList();
    dl->AddRectFilled(p, {p.x + w, p.y + 36}, I::GetColorU32(color(field)), 4);
    const float left = p.x + 4, span = w - 8;
    if (env.ceiling > 1) {
        const float y = p.y + 32 - 28 / float(env.ceiling);
        dl->AddLine({left, y}, {left + span, y}, I::GetColorU32(color(muted, .45f)));
    }
    env.draw({left, p.y + 32}, span, 28, env.duration);
    const double local = time - c.start;
    if (local >= 0 && local <= env.duration) {
        const float x = left + span * float(local / env.duration);
        dl->AddLine({x, p.y + 2}, {x, p.y + 34}, I::GetColorU32(color(rose)), 1.5f);
    }
    if (I::IsItemHovered()) {
        const double t = std::clamp((I::GetMousePos().x - left) / span, 0.f, 1.f) * env.duration;
        I::SetTooltip("Clip %.3f s   /   Gain %.3f× before balance\n"
                      "Full clip shown. Full height %.3f×.\nOverlapping fades use the lower gain.",
                      t, env.gain(t), env.ceiling);
    }
}
} // namespace

void Studio::soundControls() {
    auto& clips = scene.audio;
    if (clips.empty())
        return;
    if (clipIndex >= int(clips.size()))
        clipIndex = -1;
    const float right = I::GetCursorPosX() + width();
    section("Sound");
    I::PushFont(ui, 16);
    const float removeWidth = I::CalcTextSize("Remove clip").x + 18;
    I::SameLine(right - removeWidth);
    I::BeginDisabled(clipIndex < 0);
    const bool remove = button("Remove clip", removeWidth, 0, 25);
    I::EndDisabled();
    I::PopFont();
    hint("Remove the selected clip from this sequence. The source file is kept.");
    if (remove) {
        clips.erase(clips.begin() + clipIndex);
        clipIndex = -1;
        commit("Clip removed");
        if (clips.empty())
            return;
    }
    clipList(clips, clipIndex);
    if (clipIndex < 0)
        return;
    auto& c = clips[clipIndex];
    const auto spacing = I::GetStyle().ItemSpacing;
    const float cell = std::floor((width() - spacing.x) * .5f);
    auto captions = [&](const char* first, const char* second) {
        const float x = I::GetCursorPosX() + cell + spacing.x;
        I::PushStyleVar(ImGuiStyleVar_ItemSpacing, {spacing.x, 3});
        I::PushFont(ui, 16);
        txt(muted, first);
        I::SameLine(x);
        txt(muted, second);
        I::PopFont();
        I::PopStyleVar();
    };
    auto input = [&](const char* id, float& value, float speed, float lo, float hi, const char* tip,
                     const char* format = "%.3f") {
        I::PushID(id);
        I::SetNextItemWidth(cell);
        FieldBorder border;
        const bool edited =
            I::DragFloat("##value", &value, speed, lo, hi, format, ImGuiSliderFlags_AlwaysClamp);
        if (reading())
            I::SetTooltip("%s", tip);
        I::PopID();
        return edited;
    };
    captions("Start (s)", "Trim in (s)");
    changed(input("Start (s)", c.start, .02f, 0, 3600, "Start on the scene timeline."));
    I::SameLine();
    changed(input("Trim in", c.trim, .02f, 0, 86400, "Skip this much of the original recording."));
    captions("Duration (s)", "Gain");
    const bool durationEdited = input("Duration", c.duration, .02f, .001f, 86400,
                                      "Shortening the clip limits both fades to the new duration.");
    if (durationEdited) {
        // Always start from the values before this gesture. A transient prefix
        // typed into Duration must not permanently shorten either ramp.
        const auto& before = clipIndex < int(base.audio.size()) ? base.audio[clipIndex] : c;
        c.fadeIn = std::min(before.fadeIn, c.duration);
        c.fadeOut = std::min(before.fadeOut, c.duration);
    }
    changed(durationEdited);
    I::SameLine();
    changed(input("Gain", c.gain, .01f, 0, 8, "1× keeps the original level. 0× mutes this clip.", "%.2f×"));
    const float step = std::min(.01f, c.duration / 100);
    captions("Fade in (s)", "Fade out (s)");
    changed(input("Fade in (s)", c.fadeIn, step, 0, c.duration,
                  "Rise from silence at the start of the trimmed clip. Zero starts at full gain."));
    I::SameLine();
    changed(input("Fade out (s)", c.fadeOut, step, 0, c.duration,
                  "Reach silence at the clip end. When fades overlap, the lower gain wins."));
    changed(number("Balance", c.balance, .01f, -1, 1,
                   c.balance < 0   ? "L  %.3f"
                   : c.balance > 0 ? "R  %+.3f"
                                   : "Center  %.3f"));
    if (reading())
        I::SetTooltip("−1 keeps only the left channel. 0 keeps both. +1 keeps only the right.\n"
                      "Ctrl + click to type a value.");
    gainPlot(c, time, ui);
}

void Studio::soundLane(ImVec2 origin, float length) {
    auto* dl = I::GetWindowDrawList();
    const auto& clips = scene.audio;
    auto faded = [](const AudioClip& c) { return c.fadeIn > 0 || c.fadeOut > 0; };
    auto draw = [&](const AudioClip& c, bool selected) {
        if (c.start >= scene.duration)
            return;
        const double visible = std::min(double(c.duration), double(scene.duration) - c.start);
        const float left = origin.x + length * (c.start / scene.duration);
        const float right = origin.x + length * float((c.start + visible) / scene.duration);
        const ImVec2 p{left, origin.y}, q{right, origin.y + 25};
        dl->AddRectFilled(p, q, ink(0x34635e, selected ? 1.f : .82f), 3);
        dl->PushClipRect(p, q, true);
        if (faded(c)) {
            dl->AddRectFilled({left, p.y + 16}, q, ink(field, .88f));
            Envelope(c).draw({left, p.y + 23}, right - left, 6, visible);
        }
        const float room = right - left - 10;
        if (room > 0) {
            const auto name = fileName(c);
            if (room >= I::GetFontSize() + I::CalcTextSize("…").x || I::CalcTextSize(name.c_str()).x <= room)
                fittedText({left + 5, p.y + (faded(c) ? 1 : 5)}, room, cream, name);
        }
        dl->PopClipRect();
        if (selected)
            dl->AddRect(p, q, ink(cream), 3, 0, 1.5f);
    };
    // Keep the selected interval legible through overlaps, including when
    // both fades are cleared. Plain, isolated clips keep their original style.
    const auto* front = clipIndex >= 0 && clipIndex < int(clips.size()) ? &clips[clipIndex] : nullptr;
    bool overlap = false;
    for (const auto& c : clips) {
        if (&c == front || c.start >= scene.duration)
            continue;
        if (front && c.start < double(front->start) + front->duration &&
            front->start < double(c.start) + c.duration)
            overlap = true;
        draw(c, false);
    }
    if (front)
        draw(*front, overlap || faded(*front));
}
} // namespace meridian
