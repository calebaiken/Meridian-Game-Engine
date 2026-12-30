#pragma once
#include "editor/studio.hpp"
#include "engine/files.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace meridian::controls {
namespace I = ImGui;
constexpr float bar = 58, foot = 29;
constexpr const char* dimensions[] = {"2D", "2.5D", "3D"};
constexpr const char* styles[] = {"Pixel 16-bit", "Pixel 32-bit", "High res",
                                  "Cartoon",      "Realistic",    "Cinematic"};
constexpr const char* labels[] = {"Box", "Sphere", "Cylinder", "Plane", "Sprite", "Model"};
inline bool lightOnly(const Entity& e) {
    return e.light.hideMesh && e.light.kind != LightKind::Off;
}
inline const char* objectKind(const Entity& e) {
    if (lightOnly(e))
        return e.light.kind == LightKind::Spot ? "Spot light" : "Point light";
    return labels[int(e.shape)];
}
constexpr const char* bodyNames[] = {"None", "Static", "Dynamic", "Kinematic"};
constexpr const char* colliders[] = {"Box", "Sphere"};
constexpr desktop::FileFilter sceneFilter{"Meridian scene", "*.meridian;*.json", "meridian"};
constexpr desktop::FileFilter assetFilter{"Models, sprites and audio",
                                          "*.glb;*.png;*.jpg;*.jpeg;*.bmp;*.wav;*.mp3;*.flac;*.m4a"};
constexpr desktop::FileFilter audioFilter{"Audio files", "*.wav;*.mp3;*.flac;*.m4a"};
constexpr desktop::FileFilter movieFilter{"MPEG-4 movie", "*.mp4", "mp4"};
constexpr desktop::FileFilter stillFilter{"PNG image", "*.png", "png"};
constexpr auto bg = 0x121115, panel = 0x1e1b23, raised = 0x29242d, field = 0x151319, muted = 0xbeb3b4,
               gold = 0xe0ba76, rose = 0xe19bad, cream = 0xf3eee6, edge = 0x3c3541, success = 0x83bea0;
inline ImVec4 color(int c, float alpha = 1) {
    return {float((c >> 16) & 255) / 255, float((c >> 8) & 255) / 255, float(c & 255) / 255, alpha};
}
inline ImU32 ink(int c, float alpha = 1) {
    return I::ColorConvertFloat4ToU32(color(c, alpha));
}
inline void hint(const char* s) {
    if (I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        I::SetTooltip("%s", s);
}
inline float width() {
    return I::GetContentRegionAvail().x;
}
inline bool button(const char* label, float w = 0, int kind = 0, float h = 30) {
    I::PushStyleColor(ImGuiCol_Button, kind == 2   ? color(rose)
                                       : kind == 1 ? color(0x50323f)
                                       : kind == 3 ? color(raised)
                                                   : color(0, 0));
    I::PushStyleColor(ImGuiCol_ButtonHovered, color(kind == 2 ? 0xf0b6c3 : 0x463948));
    I::PushStyleColor(ImGuiCol_ButtonActive, color(kind == 2 ? 0xd78098 : 0x64384b));
    I::PushStyleColor(ImGuiCol_Text, color(kind == 2   ? 0x28131c
                                           : kind == 1 ? 0xffc9d4
                                           : kind == 0 ? muted
                                                       : cream));
    bool result = I::Button(label, {w, h});
    I::PopStyleColor(4);
    return result;
}
inline void txt(int tint, const char* s) {
    I::TextColored(color(tint), "%s", s);
}
inline void pad(float px = 4) {
    I::Dummy({0, px});
}
inline void note(const char* t) {
    I::PushStyleColor(ImGuiCol_Text, color(muted));
    I::PushTextWrapPos(0);
    I::TextUnformatted(t);
    I::PopTextWrapPos();
    I::PopStyleColor();
}
// ImFont measures complete UTF-8 glyphs, so a compact label never ends mid-character.
inline bool fittedText(ImVec2 p, float limit, int tint, const std::string& text) {
    const char* begin = text.c_str();
    const auto* end = begin + std::strcspn(begin, "\r\n");
    auto* dl = I::GetWindowDrawList();
    auto fg = I::GetColorU32(color(tint));
    if (!*end && I::CalcTextSize(begin, end).x <= limit) {
        dl->AddText(p, fg, begin, end);
        return false;
    }
    const float available = limit - I::CalcTextSize("…").x;
    if (available >= 0) {
        const char* tail = begin;
        float offset = I::GetFont()->CalcTextSizeA(I::GetFontSize(), available, 0, begin, end, &tail).x;
        dl->AddText(p, fg, begin, tail);
        dl->AddText({p.x + offset, p.y}, fg, "…");
    }
    return true;
}
inline std::string renderSummary(const RenderStats& stats, int hz, bool compact) {
    char text[180];
    std::snprintf(text, sizeof(text),
                  compact ? "%u visible  /  %u %s  /  %llu %s  /  %d × %d  /  %d Hz"
                          : "%u visible    /    %u %s    /    %llu %s    /    %d × %d    /    %d Hz physics",
                  stats.visible, stats.draws, stats.draws == 1 ? "draw" : "draws",
                  static_cast<unsigned long long>(stats.triangles), stats.triangles == 1 ? "tri" : "tris",
                  stats.width, stats.height, hz);
    return text;
}
inline void lightStats(const RenderStats& stats) {
    I::TextColored(color(muted), "%u light%s  /  %u shadow face%s", stats.localLights,
                   stats.localLights == 1 ? "" : "s", stats.shadowFaces, stats.shadowFaces == 1 ? "" : "s");
    hint("Visible local lights in this view. A spot light uses one shadow face and a point light uses six.");
    if (stats.unshadowedByBudget) {
        I::TextColored(color(rose), "%u shadow%s skipped", stats.unshadowedByBudget,
                       stats.unshadowedByBudget == 1 ? "" : "s");
        hint("The shadow budget favors nearer lights. Skipped lights still illuminate surfaces.");
    }
}
inline void label(const char* t, float fraction = .38f) {
    const float available = width();
    const float name = std::max(available * fraction, I::CalcTextSize(t).x + 8);
    const auto x = I::GetCursorPosX() + name;
    I::AlignTextToFramePadding();
    txt(muted, t);
    if (available - name >= 92)
        I::SameLine(x);
    I::SetNextItemWidth(-1);
}
struct FieldBorder {
    FieldBorder() {
        I::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
        I::PushStyleColor(ImGuiCol_Border, color(0x716677));
    }
    ~FieldBorder() {
        I::PopStyleColor();
        I::PopStyleVar();
    }
};
template <class E, size_t N>
bool choice(const char* id, E& value, const char* const (&options)[N], float w = -1) {
    int x = int(value);
    I::SetNextItemWidth(w);
    if (I::Combo(id, &x, options, int(N))) {
        value = E(x);
        return true;
    }
    return false;
}
inline bool number(const char* t, float& value, float speed, float min, float max,
                   const char* format = "%.2f") {
    I::PushID(t);
    label(t);
    FieldBorder border;
    bool edit = I::DragFloat("##value", &value, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    I::PopID();
    return edit;
}
inline bool integer(const char* t, int& value, int min, int max) {
    I::PushID(t);
    label(t);
    FieldBorder border;
    bool edit = I::DragInt("##value", &value, 1, min, max, "%d", ImGuiSliderFlags_AlwaysClamp);
    I::PopID();
    return edit;
}
inline bool vec(const char* t, Vec3& value, float speed = .025f, float lo = -100000, float hi = 100000,
                int components = 3) {
    components = std::clamp(components, 2, 3);
    I::PushID(t);
    txt(muted, t);
    if (components == 2 && I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        I::SetTooltip("2D and 2.5D physics use X and Y. Returning to 3D restores Z = %.9g.", value.z);
    constexpr const char* axes[] = {"X", "Y", "Z"};
    constexpr int colors[] = {0xf99baa, 0x8bddaf, 0x97bfff};
    const float cell = std::floor((width() - (components - 1) * 6) / components);
    const float fieldWidth = std::max(1.f, cell - 15);
    bool live = false;
    // Preserve one deactivation event for undo, like ImGui's DragFloat3.
    FieldBorder border;
    I::BeginGroup();
    I::PushStyleVar(ImGuiStyleVar_FramePadding, {3, I::GetStyle().FramePadding.y});
    for (int i = 0; i < components; ++i) {
        // SameLine offsets are relative to the group, which already includes panel padding.
        const float x = i * (cell + 6);
        if (i)
            I::SameLine(x);
        I::AlignTextToFramePadding();
        txt(colors[i], axes[i]);
        I::SameLine(x + 15);
        // Compact long signed or scientific values without rounding the stored coordinate.
        const char* format = "%.4g";
        for (auto candidate : {"%.4g", "%.3g", "%.2g", "%.1g"}) {
            char display[32];
            std::snprintf(display, sizeof(display), candidate, value[i]);
            format = candidate;
            if (I::CalcTextSize(display).x <= fieldWidth - 4)
                break;
        }
        I::PushID(i);
        I::SetNextItemWidth(fieldWidth);
        live |= I::DragFloat("##axis", &value[i], speed, lo, hi, format,
                             ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat);
        if (I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            I::SetTooltip("%s   %.9g\nDrag to adjust or Ctrl + click to type", axes[i], value[i]);
        I::PopID();
    }
    I::PopStyleVar();
    I::EndGroup();
    I::PopID();
    return live;
}
inline bool tint(const char* t, Vec3& value) {
    I::PushID(t);
    label(t);
    FieldBorder border;
    float a[3] = {value.x, value.y, value.z};
    bool live = I::ColorEdit3("##rgb", a, ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoOptions);
    if (live)
        value = {a[0], a[1], a[2]};
    I::PopID();
    return live;
}
inline bool edit(const char* id, std::string& text, const char* placeholder, bool* accepted = nullptr) {
    char buf[161]{};
    memcpy(buf, text.data(), std::min(text.size(), sizeof(buf) - 1));
    FieldBorder border;
    I::SetNextItemWidth(-1);
    const bool result = I::InputTextWithHint(id, placeholder, buf, sizeof(buf),
                                             accepted ? ImGuiInputTextFlags_EnterReturnsTrue : 0);
    if (accepted)
        *accepted = result;
    const bool changed = accepted ? text != buf : result;
    if (changed)
        text = buf;
    // Keep the complete string in the native input, including on first click.
    // Only its idle presentation is shortened. Active fields scroll to the caret.
    const auto padding = I::GetStyle().FramePadding;
    const float space = I::GetItemRectSize().x - 2 * padding.x;
    if (!accepted && !I::IsItemActive() && I::IsItemVisible() && I::CalcTextSize(buf).x > space) {
        const auto p = I::GetItemRectMin(), q = I::GetItemRectMax();
        const float radius = I::GetStyle().FrameRounding;
        auto* dl = I::GetWindowDrawList();
        dl->AddRectFilled(p, q, ink(field), radius);
        dl->AddRect(p, q, I::GetColorU32(ImGuiCol_Border), radius);
        fittedText({p.x + padding.x, p.y + padding.y}, space, cream, text);
        if (I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
            I::SetTooltip("%s", text.c_str());
    }
    return changed;
}
inline void box(const char* id, float x, float y, float w, float h, int tint = panel, bool scroll = false) {
    I::SetNextWindowPos({x, y});
    I::SetNextWindowSize({w, h});
    I::PushStyleColor(ImGuiCol_WindowBg, color(tint));
    I::Begin(id, nullptr,
             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                 (scroll ? 0 : ImGuiWindowFlags_NoScrollbar) | ImGuiWindowFlags_NoBringToFrontOnFocus |
                 (scroll ? 0 : ImGuiWindowFlags_NoScrollWithMouse));
    I::PopStyleColor();
}
inline void mark(ImDrawList* dl, ImVec2 p, float radius) {
    dl->AddCircle(p, radius, ink(gold), 48, 1.25f);
    dl->AddEllipse(p, {radius * .49f, radius}, ink(gold), .57f, 40, 1);
    dl->AddLine({p.x - radius - 3, p.y}, {p.x + radius + 3, p.y}, ink(gold), 1);
    dl->AddCircleFilled({p.x, p.y - radius}, 2.6f, ink(0xd86785));
    dl->AddQuadFilled({p.x, p.y - 9}, {p.x + 3, p.y}, {p.x, p.y + 9}, {p.x - 3, p.y}, ink(gold));
}
} // namespace meridian::controls
