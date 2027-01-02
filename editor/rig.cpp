#include "editor/controls.hpp"
#include "engine/rig.hpp"
#include <cstdio>

namespace meridian {
using namespace controls;
namespace {
void clipHint(const char* text, const char* name = nullptr) {
    if (!I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
        !(I::IsItemFocused() && I::GetIO().NavVisible))
        return;
    if (I::BeginTooltip()) {
        I::PushTextWrapPos(30 * I::GetFontSize());
        if (name)
            txt(rose, name);
        I::TextUnformatted(text);
        I::PopTextWrapPos();
        I::EndTooltip();
    }
}

void clearTransition(Animation& a) {
    const Animation defaults{};
    a.nextClip = defaults.nextClip;
    a.transitionStart = defaults.transitionStart;
    a.transitionDuration = defaults.transitionDuration;
    a.nextOffset = defaults.nextOffset;
}

void transitionTiming(const Animation& a, float duration) {
    const double end = double(a.transitionStart) + a.transitionDuration;
    I::PushTextWrapPos(0);
    I::TextColored(color(end > duration ? gold : muted),
                   a.transitionDuration == 0 ? "Cut at %.3f s" : "Fade ends at %.3f s", end);
    I::PopTextWrapPos();
    if (end > duration)
        note("Beyond the sequence length.");
}
} // namespace

std::vector<Studio::RigLabel> Studio::clipLabels(std::span<const ClipInfo> clips) {
    std::vector<RigLabel> labels;
    labels.reserve(clips.size());
    for (const auto& clip : clips) {
        auto name = clip.name;
        for (char& c : name)
            if (c == '#' || c == '\r' || c == '\n' || c == '\t')
                c = ' ';
        char seconds[48]{};
        std::snprintf(seconds, sizeof(seconds), "  (%.2f s)", clip.duration);
        labels.push_back({name + seconds, clip.colorChannels});
    }
    return labels;
}

void Studio::cacheImportedModel(const std::string& file, const Model& decoded) {
    auto path = file;
    auto labels = clipLabels(animationClips(decoded));
    // The renderer publishes only a complete upload. Failed reimports keep the
    // previous inspector metadata as well as the previously drawn mesh.
    renderer.primeModel(file, decoded);
    rigPath = std::move(path);
    rigLabels = std::move(labels);
}

void Studio::rigControls(Entity& e) {
    if (e.shape != Shape::Model)
        return;
    auto& a = e.animation;
    if (workspace == 2) {
        // Use the same sampled scene clock as the renderer, without reopening
        // the asset, changing the draft pose, or creating a history entry.
        if (a.clip >= 0 && a.nextClip >= 0) {
            const float weight = transitionWeight(a, motion.sampleTime);
            const auto start = I::GetCursorScreenPos();
            const float available = width(), right = I::GetCursorPosX() + available;

            // Reserve the widest percentage so scrubbing never moves the columns.
            char pair[40];
            std::snprintf(pair, sizeof(pair), "#%d to #%d", a.clip, a.nextClip);
            const bool compact =
                I::CalcTextSize(pair).x + 8 + I::CalcTextSize("Next clip  /  100.0%").x > available;
            if (compact)
                I::PushFont(ui, 16);
            txt(rose, pair);
            const float full = I::CalcTextSize("Next clip  /  100.0%").x;
            const bool brief = I::GetItemRectSize().x + 8 + full > available;
            I::SameLine(right - (brief ? I::CalcTextSize("100.0%").x : full));
            I::TextColored(color(cream), brief ? "%.1f%%" : "Next clip  /  %.1f%%", 100. * weight);
            if (compact)
                I::PopFont();

            // One focusable readout, with a constant ID and normal line height.
            I::SetCursorScreenPos(start);
            I::InvisibleButton("##clipBlend", {-1, I::GetTextLineHeight()}, ImGuiButtonFlags_EnableNav);
            if ((I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) ||
                 (I::IsItemFocused() && I::GetIO().NavVisible)) &&
                I::BeginTooltip()) {
                I::PushTextWrapPos(30 * I::GetFontSize());
                if (!e.path.empty() && rigPath == e.path) {
                    auto show = [&](int index) {
                        if (size_t(index) < rigLabels.size())
                            I::TextColored(color(rose), "#%d   %s", index, rigLabels[index].text.c_str());
                    };
                    show(a.clip);
                    if (a.nextClip != a.clip)
                        show(a.nextClip);
                }
                I::TextUnformatted(
                    "The next clip's contribution at the playhead. Edit the transition in Scene.");
                I::PopTextWrapPos();
                I::EndTooltip();
            }

            I::ProgressBar(weight, {-1, 4}, "");
            transitionTiming(a, scene.duration);
        }
        return;
    }
    // Only inspect clip metadata on selection or a linked-asset refresh.
    if (e.path.empty()) {
        rigPath.clear();
        rigLabels.clear();
    } else if (rigPath != e.path) {
        rigPath = e.path;
        try {
            rigLabels = clipLabels(animationClips(e.path));
        } catch (const std::exception&) {
            // A missing link already surfaces through the viewport warning.
            // An old clip selection must remain removable even in this state.
            rigLabels.clear();
        }
    }
    if (rigLabels.empty() && a.clip < 0)
        return;
    section("Model animation");
    auto item = [&](int i, bool next = false) {
        if (i < 0)
            return next ? "None" : "Rest pose";
        if (size_t(i) >= rigLabels.size())
            return "Missing clip";
        return rigLabels[i].text.c_str();
    };
    auto chooseClip = [&](int& index, bool next) {
        const int before = index;
        if (I::BeginCombo(next ? "##model-next" : "##model-clip", next ? "Next clip" : item(index),
                          ImGuiComboFlags_HeightLarge)) {
            for (int i = -1; i < int(rigLabels.size()); ++i) {
                I::PushID(i);
                // GLB clip names need not be unique. Match the source indices.
                if (i >= 0) {
                    I::TextDisabled("#%d", i);
                    I::SameLine();
                }
                if (I::Selectable(item(i, next), index == i))
                    index = i;
                if (index == i)
                    I::SetItemDefaultFocus();
                clipHint(next && i < 0 ? "Remove the transition and reset its timing." : item(i, next));
                I::PopID();
            }
            I::EndCombo();
        }
        return index != before;
    };
    label("Clip");
    if (chooseClip(a.clip, false)) {
        if (a.clip < 0)
            clearTransition(a);
        commit(a.clip < 0 ? "Model at rest" : "Animation clip changed");
    }
    clipHint(item(a.clip));
    if (a.clip < 0)
        return;
    const bool missing = size_t(a.clip) >= rigLabels.size();
    if (missing) {
        note("Choose another clip or return to the rest pose. Reload linked visuals after editing the GLB.");
        if (a.nextClip < 0)
            return;
    } else {
        changed(number("Speed", a.speed, .01f, -100, 100, "%.2f x"));
        clipHint("Speed applies to both clips. Negative reverses playback. Zero holds their offset poses.");
        changed(number("Offset (s)", a.offset, .005f, -86400, 86400, "%.3f"));
        clipHint("Local time of the first clip at the start of the scene, in seconds.");
        const float row = I::GetCursorPosX(), available = width();
        if (I::Checkbox("Loop clip", &a.loop))
            commit("Animation loop changed");
        const float occupied = I::GetItemRectSize().x + 12;
        const float needed = std::max(110.f, I::CalcTextSize("Next clip").x + I::GetFrameHeight() +
                                                 2 * I::GetStyle().FramePadding.x);
        if (available - occupied >= needed)
            I::SameLine(row + std::min(available - needed, std::max(available * .38f, occupied)));
    }
    // Keep the removal option reachable even if a linked GLB lost both clips.
    const bool wasOff = a.nextClip < 0;
    I::SetNextItemWidth(-1);
    if (chooseClip(a.nextClip, true)) {
        if (a.nextClip < 0)
            clearTransition(a);
        commit(a.nextClip < 0 ? "Transition removed" : "Next clip changed");
    }
    clipHint("Choose a second clip or retime the same one. Both use Speed and Loop clip. "
             "Choose None to clear the transition.",
             a.nextClip < 0 ? nullptr : item(a.nextClip));
    if (missing)
        return;
    if (a.nextClip >= 0) {
        if (size_t(a.nextClip) >= rigLabels.size()) {
            txt(gold, "Missing next clip");
            note(
                "Choose a replacement or None under Next clip. Reload linked visuals after editing the GLB.");
            return;
        }
        const auto& name = rigLabels[a.nextClip].text;
        I::TextColored(color(muted), "#%d to #%d", a.clip, a.nextClip);
        I::SameLine();
        const auto p = I::GetCursorScreenPos();
        const float available = width();
        I::Dummy({available, I::GetTextLineHeight()});
        if (fittedText(p, available, rose, name))
            clipHint(name.c_str());
        changed(number("Start (s)", a.transitionStart, .005f, 0, 86400, "%.3f"));
        clipHint("Scene time when the next clip starts. Speed does not move the transition.");
        changed(number("Fade (s)", a.transitionDuration, .005f, 0, 86400, "%.3f"));
        clipHint("Crossfade in scene seconds with a smooth start and finish. Zero cuts at Start.");
        changed(number("Next offset (s)", a.nextOffset, .005f, -86400, 86400, "%.3f"));
        clipHint("Local time of the next clip at Start. Both clips share the same speed and loop setting.");
        transitionTiming(a, scene.duration);
        if (wasOff && I::GetCursorScreenPos().y > I::GetWindowPos().y + I::GetWindowHeight() - 12)
            I::SetScrollHereY(.78f);
    }
    const auto channels = rigLabels[a.clip].colorChannels;
    const auto nextChannels = a.nextClip < 0 ? 0u : rigLabels[a.nextClip].colorChannels;
    if (channels || nextChannels) {
        I::PushTextWrapPos(0);
        const auto tint = color(e.material ? gold : success);
        if (a.nextClip < 0)
            I::TextColored(tint, "Base color animation  /  %u track%s", channels, channels == 1 ? "" : "s");
        else
            I::TextColored(tint, "Base color tracks  /  %u to %u", channels, nextChannels);
        I::PopTextWrapPos();
        hint("Counts imported base color tracks, including materials outside the visible mesh.");
        if (e.material)
            note("A shared material overrides the clip color. Choose Original surface in Material library "
                 "to restore it.");
    }
    note("Scrub in Cinematic or press F5 to preview.");
}
} // namespace meridian
