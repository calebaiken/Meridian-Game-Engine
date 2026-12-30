#include "editor/controls.hpp"
#include "engine/rig.hpp"
#include <cstdio>

namespace meridian {
using namespace controls;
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
    auto& a = e.animation;
    if (rigLabels.empty() && a.clip < 0)
        return;
    section("Model animation");
    auto item = [&](int i) {
        if (i < 0)
            return "Rest pose";
        if (size_t(i) >= rigLabels.size())
            return "Missing clip";
        return rigLabels[i].text.c_str();
    };
    label("Clip");
    if (I::BeginCombo("##model-clip", item(a.clip), ImGuiComboFlags_HeightLarge)) {
        for (int i = -1; i < int(rigLabels.size()); ++i) {
            I::PushID(i);
            if (I::Selectable(item(i), a.clip == i) && i != a.clip) {
                a.clip = i;
                commit(i < 0 ? "Model at rest" : "Animation clip changed");
            }
            if (a.clip == i)
                I::SetItemDefaultFocus();
            hint(item(i));
            I::PopID();
        }
        I::EndCombo();
    }
    hint(item(a.clip));
    if (a.clip < 0)
        return;
    if (size_t(a.clip) >= rigLabels.size()) {
        note("Choose another clip or return to the rest pose. Reload linked visuals after editing the GLB.");
        return;
    }
    changed(number("Speed", a.speed, .01f, -100, 100, "%.2f x"));
    hint("Use a negative speed for reverse playback. Zero holds the offset pose.");
    changed(number("Offset (s)", a.offset, .005f, -86400, 86400, "%.3f"));
    hint("Local time at the start of the scene, in seconds.");
    if (I::Checkbox("Loop clip", &a.loop))
        commit("Animation loop changed");
    const auto channels = rigLabels[a.clip].colorChannels;
    if (channels) {
        I::PushTextWrapPos(0);
        I::TextColored(color(e.material ? gold : success), "Base color animation  /  %u track%s", channels,
                       channels == 1 ? "" : "s");
        I::PopTextWrapPos();
        hint("Counts imported base color tracks, including materials outside the visible mesh.");
        if (e.material)
            note("A shared material overrides the clip color. Choose Original surface in Material library "
                 "to restore it.");
    }
    note("Scrub in Cinematic or press F5 to preview.");
}
} // namespace meridian
