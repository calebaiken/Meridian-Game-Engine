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
constexpr wchar_t sceneFilter[] = L"Meridian scene\0*.meridian;*.json\0\0";
constexpr wchar_t assetFilter[] =
    L"Models, sprites and audio\0*.glb;*.png;*.jpg;*.jpeg;*.bmp;*.wav;*.mp3;*.flac;*.m4a\0\0";
constexpr wchar_t audioFilter[] = L"Audio exports\0*.wav;*.mp3;*.flac;*.m4a\0\0";
constexpr wchar_t movieFilter[] = L"MPEG-4 movie\0*.mp4\0\0";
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
inline void section(const char* title) {
    I::Spacing();
    I::Separator();
    I::Spacing();
    I::PushFont(nullptr, 14);
    txt(gold, title);
    I::PopFont();
}
inline void label(const char* t, float fraction = .38f) {
    auto x = I::GetCursorPosX() + width() * fraction;
    I::AlignTextToFramePadding();
    txt(muted, t);
    I::SameLine(x);
    I::SetNextItemWidth(-1);
}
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
    bool edit = I::DragFloat("##value", &value, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    I::PopID();
    return edit;
}
inline bool integer(const char* t, int& value, int min, int max) {
    I::PushID(t);
    label(t);
    bool edit = I::DragInt("##value", &value, 1, min, max, "%d", ImGuiSliderFlags_AlwaysClamp);
    I::PopID();
    return edit;
}
inline bool vec(const char* t, Vec3& value, float speed = .025f, float lo = -100000, float hi = 100000) {
    I::PushID(t);
    txt(muted, t);
    constexpr const char* axes[] = {"X", "Y", "Z"};
    constexpr int colors[] = {0xf99baa, 0x8bddaf, 0x97bfff};
    const float start = I::GetCursorPosX();
    const float cell = std::floor((width() - 8) / 3.f);
    const float fieldWidth = std::max(1.f, cell - 14);
    bool live = false;
    // Preserve one deactivation event for undo, like ImGui's DragFloat3.
    I::BeginGroup();
    I::PushStyleVar(ImGuiStyleVar_FramePadding, {3, I::GetStyle().FramePadding.y});
    I::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    I::PushStyleColor(ImGuiCol_Border, color(0x716677));
    for (int i = 0; i < 3; ++i) {
        const float x = start + i * (cell + 4);
        if (i)
            I::SameLine(x);
        I::AlignTextToFramePadding();
        txt(colors[i], axes[i]);
        I::SameLine(x + 14);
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
    I::PopStyleColor();
    I::PopStyleVar(2);
    I::EndGroup();
    I::PopID();
    return live;
}
inline bool tint(const char* t, Vec3& value) {
    I::PushID(t);
    label(t);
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
    I::SetNextItemWidth(-1);
    const bool result = I::InputTextWithHint(id, placeholder, buf, sizeof(buf),
                                             accepted ? ImGuiInputTextFlags_EnterReturnsTrue : 0);
    if (accepted)
        *accepted = result;
    if (accepted ? text != buf : result) {
        text = buf;
        return true;
    }
    return false;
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
