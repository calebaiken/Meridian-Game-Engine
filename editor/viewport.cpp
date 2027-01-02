#include "editor/controls.hpp"
#include "engine/camera.hpp"
#include "imgui_internal.h"
#include <DirectXMath.h>
#include <numbers>
namespace meridian {
using namespace controls;
using namespace DirectX;
namespace {
constexpr float rad = std::numbers::pi_v<float> / 180;
constexpr int moveField = 5;
bool movieInputPending() {
    constexpr ImGuiKey keys[] = {ImGuiKey_Escape, ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space,
                                 ImGuiKey_GamepadFaceDown};
    if (I::IsAnyItemActive() || I::IsMouseDown(0) || I::IsMouseReleased(0))
        return true;
    for (auto key : keys)
        if (I::IsKeyPressed(key, false))
            return true;
    // ImGui can defer a press behind an earlier wheel or button event. Its
    // public IO contains only this frame's inputs. Never wait on pointer motion.
    for (const auto& event : I::GetCurrentContext()->InputEventsQueue) {
        if (event.Type == ImGuiInputEventType_MouseButton && event.MouseButton.Button == 0)
            return true;
        if (event.Type == ImGuiInputEventType_Key && event.Key.Down &&
            std::find(std::begin(keys), std::end(keys), event.Key.Key) != std::end(keys))
            return true;
    }
    return false;
}
XMVECTOR as(Vec3 p) {
    return XMVectorSet(p.x, p.y, p.z, 0);
}
Vec3 v3(FXMVECTOR v) {
    XMFLOAT3 f;
    XMStoreFloat3(&f, v);
    return {f.x, f.y, f.z};
}
float length(FXMVECTOR a) {
    return XMVectorGetX(XMVector3Length(a));
}
float dot(FXMVECTOR a, FXMVECTOR b) {
    return XMVectorGetX(XMVector3Dot(a, b));
}
float dist(ImVec2 a, ImVec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
float segmentDistance(ImVec2 point, ImVec2 a, ImVec2 b) {
    float x = b.x - a.x, y = b.y - a.y;
    float along =
        std::clamp(((point.x - a.x) * x + (point.y - a.y) * y) / std::max(1e-8f, x * x + y * y), 0.f, 1.f);
    return dist(point, {a.x + along * x, a.y + along * y});
}
// Match DirectXMath's row-vector Rz * Rx * Ry convention after a world-axis
// rotation. Pick the Euler representation nearest the last frame to preserve
// continuous edits through the branch cut and authored turn counts.
Vec3 worldAngles(Vec3 initial, Vec3 previous, int axis, float degrees, FXMMATRIX delta) {
    if (axis == 1 || (axis == 2 && initial.x == 0 && initial.y == 0) || (axis == 0 && initial.y == 0)) {
        initial[axis] = std::clamp(initial[axis] + degrees, -1e6f, 1e6f);
        return initial;
    }
    auto original = XMMatrixRotationRollPitchYaw(initial.x * rad, initial.y * rad, initial.z * rad);
    XMFLOAT4X4 m;
    XMStoreFloat4x4(&m, original * delta);
    float pitch = std::atan2(-m._32, std::hypot(m._31, m._33));
    float yaw = std::atan2(m._31, m._33), roll = std::atan2(m._12, m._22);
    if (std::hypot(m._31, m._33) < 1e-5f) {
        roll = previous.z * rad;
        yaw = std::atan2(-m._13, m._11) + (pitch < 0 ? -roll : roll);
    }
    auto nearest = [&](Vec3 e) {
        for (int i = 0; i < 3; ++i)
            e[i] = std::clamp(previous[i] + std::remainder(e[i] - previous[i], 360.f), -1e6f, 1e6f);
        return e;
    };
    auto a = nearest({pitch / rad, yaw / rad, roll / rad});
    auto b = nearest({180 - pitch / rad, 180 + yaw / rad, 180 + roll / rad});
    return length(as(a) - as(previous)) <= length(as(b) - as(previous)) ? a : b;
}
bool ringAngle(ImVec2 p, ImVec2 center, ImVec2 a, ImVec2 b, float& angle) {
    float det = a.x * b.y - a.y * b.x;
    if (std::abs(det) < 100 || dist(p, center) < 2)
        return false;
    float dx = p.x - center.x, dy = p.y - center.y;
    angle = std::atan2((dy * a.x - dx * a.y) / det, (dx * b.y - dy * b.x) / det);
    return true;
}
enum class ToolGlyph { Scale, Snap, Frame };
bool vectorTool(const char* id, ToolGlyph glyph, const char* tip, bool active) {
    const bool pressed = button(id, 32, active ? 1 : 3, 32);
    const auto p = I::GetItemRectMin();
    const float x = p.x + 16, y = p.y + 16;
    const ImU32 color = ink(active ? 0xffc9d4 : cream);
    auto* dl = I::GetWindowDrawList();
    if (glyph == ToolGlyph::Scale) {
        dl->PathLineTo({x + 1, y - 4});
        dl->PathLineTo({x - 7, y - 4});
        dl->PathLineTo({x - 7, y + 7});
        dl->PathLineTo({x + 4, y + 7});
        dl->PathLineTo({x + 4, y - 1});
        dl->PathStroke(color, 0, 1.6f);
        dl->AddRectFilled({x + 1, y - 7}, {x + 7, y - 1}, color, 1);
    } else if (glyph == ToolGlyph::Snap) {
        dl->PathLineTo({x + 5.5f, y - 3});
        dl->PathArcTo({x, y + 1}, 5.5f, 0, XM_PI, 18);
        dl->PathLineTo({x - 5.5f, y - 3});
        dl->PathStroke(color, 0, 2.2f);
        for (float dx : {-5.5f, 5.5f})
            dl->AddRectFilled({x + dx - 1.1f, y - 8}, {x + dx + 1.1f, y - 5}, color);
    } else {
        for (float dx : {-1.f, 1.f})
            for (float dy : {-1.f, 1.f}) {
                float corner = active ? 2.f : 7.f;
                float extent = active ? 7.f : 2.f;
                dl->PathLineTo({x + dx * extent, y + dy * corner});
                dl->PathLineTo({x + dx * corner, y + dy * corner});
                dl->PathLineTo({x + dx * corner, y + dy * extent});
                dl->PathStroke(color, 0, 1.8f);
            }
    }
    hint(tip);
    return pressed;
}
} // namespace
void Studio::beginTransform(int mode, int axis, ImVec2 mouse) {
    drag = {};
    firstPick = {};
    if (liveEdit)
        commit();
    drag.wasDirty = dirty;
    drag.mode = mode;
    drag.axis = axis;
    drag.start = mouse;
    if (mode == moveField) {
        if (auto* source = selectedField())
            drag.pivot = source->center;
        else
            drag = {};
        return;
    }
    if (mode == 4)
        return;
    // The shared handle stays at the mean for hit testing, snapping and pointer angles.
    drag.individualOrigins = individualOrigins;
    drag.targets.reserve(chosen.size());
    double sum[3]{};
    for (size_t i = 0; i < scene.entities.size(); i++) {
        const auto& e = scene.entities[i];
        if (e.locked || !chosen.contains(e.id))
            continue;
        drag.targets.push_back({i, e.id, e.position, e.rotation, e.size});
        for (int j = 0; j < 3; ++j)
            sum[j] += e.position[j];
    }
    if (drag.targets.empty()) {
        drag = {};
        return;
    }
    for (int j = 0; j < 3; ++j)
        drag.pivot[j] = float(sum[j] / drag.targets.size());
}
void Studio::applyTransform(Vec3 offset, float angle, Vec3 resize) {
    if (drag.mode < 1 || drag.mode > 3)
        return;
    auto center = as(drag.pivot);
    Vec3 axis{};
    int rotationAxis = drag.axis >= 0 ? drag.axis : (scene.dimension == Dimension::Space ? 1 : 2);
    axis[rotationAxis] = 1;
    auto rotation = XMMatrixRotationNormal(as(axis), angle * rad);
    bool changed = false;
    for (auto& t : drag.targets) {
        if (t.index >= scene.entities.size())
            continue;
        auto& e = scene.entities[t.index];
        if (e.id != t.id || e.locked)
            continue;
        auto position = t.position, angles = t.rotation, size = t.size;
        if (drag.mode == 1)
            position = v3(as(t.position) + as(offset));
        if (drag.mode == 2 && angle != 0) {
            if (!drag.individualOrigins) {
                auto local = as(t.position) - center;
                position = v3(center + XMVector3TransformNormal(local, rotation));
            }
            angles = worldAngles(t.rotation, e.rotation, rotationAxis, angle, rotation);
        }
        if (drag.mode == 3) {
            for (int j = 0; j < 3; ++j) {
                if (resize[j] == 1)
                    continue;
                size[j] = std::clamp(t.size[j] * resize[j], .0001f, 100000.f);
                if (!drag.individualOrigins)
                    position[j] = drag.pivot[j] + (t.position[j] - drag.pivot[j]) * resize[j];
            }
        }
        for (int j = 0; j < 3; ++j) {
            position[j] = std::clamp(position[j], -1e6f, 1e6f);
            changed |= position[j] != t.position[j] || angles[j] != t.rotation[j] || size[j] != t.size[j];
        }
        e.position = position;
        e.rotation = angles;
        e.size = size;
    }
    repaint = true;
    drag.changed = changed;
    dirty = drag.wasDirty || changed;
}
void Studio::endTransform() {
    if (drag.changed)
        commit(drag.mode == moveField    ? "Field moved"
               : drag.targets.size() > 1 ? "Selection transformed"
                                         : "Transform edited");
    drag = {};
}
void Studio::cancelGesture() {
    if (viewMoved) {
        scene.camera = initialView;
        dirty = wasDirty;
        viewMoved = false;
    }
    if (drag.mode) {
        if (drag.mode == moveField)
            if (auto* source = selectedField())
                source->center = drag.pivot;
        for (auto& t : drag.targets)
            if (t.index < scene.entities.size()) {
                auto& e = scene.entities[t.index];
                if (e.id == t.id) {
                    e.position = t.position;
                    e.rotation = t.rotation;
                    e.size = t.size;
                }
            }
        dirty = drag.wasDirty;
        drag = {};
    }
    status = "Edit canceled";
    repaint = true;
}
void Studio::snapOptions() {
    if (!I::BeginPopupContextItem("Snap settings"))
        return;
    I::Checkbox("Snap transforms", &snap);
    I::PushItemWidth(92);
    I::DragFloat("Move (m)", &translationSnap, .01f, .001f, 1000.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    I::DragFloat("Rotate (°)", &angleSnap, .5f, .1f, 180.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    I::DragFloat("Scale step", &scaleSnap, .01f, .001f, 2.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    I::PopItemWidth();
    I::TextDisabled("Ctrl while dragging inverts snap");
    I::EndPopup();
}
void Studio::viewportFailed(const char* reason) {
    taperEdit.picking = false;
    taperEdit.hover.reset();
    if (playing || simulating)
        endPlay();
    // A gesture loses its viewport on failure. Finish once so Undo remains available.
    if (drag.mode)
        endTransform();
    if (viewMoved) {
        commit("Camera moved");
        viewMoved = false;
    }
    wideView = false;
    viewportError = reason && *reason ? reason : "The renderer could not finish this frame.";
    repaint = false;
}
void Studio::drawViewport(int w, int h) {
    const bool film = workspace == 2;
    const bool editing = !playing && !simulating && !film;
    try {
        taperEdit.pixel = {-1, -1};
        taperEdit.hover.reset();
        renderer.draw(simulating ? preview
                      : film     ? motion
                                 : scene,
                      w, h, grid && !film && !simulating, editing ? selection : 0,
                      editing && chosen.size() > 1 ? &chosen : nullptr, editing ? previewTaper() : nullptr,
                      stylePreview);
        viewportError.clear();
        repaint = false;
    } catch (const std::exception& e) {
        viewportFailed(e.what());
    }
}
void Studio::retryPanel(ImVec2 origin, int width, int height) {
    const float w = std::clamp(width - 24.f, 1.f, 450.f);
    const float h = std::clamp(height - 24.f, 1.f, 174.f);
    const ImVec2 p{origin.x + (width - w) * .5f, origin.y + (height - h) * .5f};
    auto* dl = I::GetWindowDrawList();
    dl->AddRectFilled(p, {p.x + w, p.y + h}, ink(panel), 8);
    dl->AddRect(p, {p.x + w, p.y + h}, ink(edge), 8);
    I::SetCursorScreenPos({p.x + 16, p.y + 18});
    I::PushFont(bold, 17);
    txt(rose, "Viewport unavailable");
    I::PopFont();
    I::SetCursorScreenPos({p.x + w - 114, p.y + 12});
    if (button("Retry", 98, 1, 30))
        repaint = true;
    I::SetCursorScreenPos({p.x + 16, p.y + 54});
    if (I::BeginChild("Render issue", {std::max(1.f, w - 32), std::max(1.f, h - 68)})) {
        I::PushTextWrapPos(0);
        I::TextUnformatted(viewportError.c_str());
        I::PopTextWrapPos();
        note("You can save, undo or edit the scene. The viewport retries after an edit.");
    }
    I::EndChild();
}
void Studio::styleSelector(float width) {
    const bool blocked = simulating || playing || writer || liveEdit || drag.mode || viewMoved;
    const auto current = int(scene.style);
    const char* label = styles[current];
    const float room = width - I::GetFrameHeight() - I::GetStyle().FramePadding.x;
    if (I::CalcTextSize(label).x > room) {
        if (scene.style == Style::Pixel16)
            label = "Pixel 16";
        else if (scene.style == Style::Pixel32)
            label = "Pixel 32";
        else if (scene.style == Style::Cinematic)
            label = "Cinema";
    }
    I::BeginDisabled(blocked);
    I::SetNextItemWidth(width);
    I::SetNextWindowSizeConstraints({348, 0}, {348, 430});
    I::PushStyleVar(ImGuiStyleVar_WindowPadding, {10, 10});
    const bool wasOpen = styleMenuOpen;
    styleMenuOpen = I::BeginCombo("##style", label);
    I::PopStyleVar();
    std::optional<Style> candidate;
    if (!styleMenuOpen) {
        hint("Visual style   •   Hover or use arrow keys to preview");
    } else {
        const bool flat = scene.dimension == Dimension::Flat;
        const char* details[] = {
            "180 rows   /   16 levels",
            "360 rows   /   64 levels",
            flat ? "Unlit colors" : "Smooth lighting",
            flat ? "Ink outlines" : "Banded light and ink",
            flat ? "Unlit in 2D" : "Physical lighting and HDR",
            flat ? "Unlit at 1.5× scale" : "Physical light at 1.5× scale",
        };
        static_assert(std::size(details) == std::size(styles));
        const bool cancel = blocked || I::GetIO().AppFocusLost || I::IsKeyPressed(ImGuiKey_Escape, false);
        // Mouse movement can leave the keyboard focus on a different row. Reserve
        // activation keys so Enter always accepts the preview the user sees.
        const auto owner = I::GetID("##compareStyle");
        I::SetKeyOwner(ImGuiKey_Space, owner);
        I::SetKeyOwner(ImGuiKey_Enter, owner);
        I::SetKeyOwner(ImGuiKey_KeypadEnter, owner);
        const bool original = I::IsKeyDown(ImGuiKey_Space);
        const bool enter = wasOpen && (I::IsKeyPressed(ImGuiKey_Enter, false) ||
                                       I::IsKeyPressed(ImGuiKey_KeypadEnter, false));
        std::optional<Style> apply;
        I::PushFont(ui, 16);
        I::PushStyleVar(ImGuiStyleVar_ItemSpacing, {7, 4});
        I::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, {0, .5f});
        I::TextColored(color(gold), "Visual style    /    %s", dimensions[int(scene.dimension)]);
        I::Separator();
        // Only the preview gets a filled row. Keep the applied style marked
        // even when the adjacent row is being compared.
        I::PushStyleColor(ImGuiCol_Header, color(panel, 0));
        // After a pointer move, resume arrow navigation from the visible preview.
        constexpr ImGuiSelectableFlags rowFlags = ImGuiSelectableFlags_NoAutoClosePopups |
                                                  ImGuiSelectableFlags(ImGuiSelectableFlags_SetNavIdOnHover);
        for (int i = 0; i < int(std::size(styles)); ++i) {
            const auto row = I::GetCursorScreenPos();
            const float available = I::GetContentRegionAvail().x;
            const bool pressed = I::Selectable(styles[i], i == current, rowFlags, {0, 28});
            if (i == current)
                I::SetItemDefaultFocus();
            const bool previewing = I::IsItemHovered() && !original;
            if (previewing && i != current)
                candidate = Style(i);
            if (previewing && (pressed || enter))
                apply = Style(i);
            float left = I::CalcTextSize(styles[i]).x + 12;
            if (i == current) {
                I::RenderCheckMark(I::GetWindowDrawList(), {row.x + left - 5, row.y + 7}, ink(gold), 14);
                left += 18;
            }
            const float right = available - I::CalcTextSize(details[i]).x;
            if (right >= left)
                I::GetWindowDrawList()->AddText({row.x + right, row.y + 6}, ink(previewing ? cream : muted),
                                                details[i]);
            else if (fittedText({row.x + left, row.y + 6}, available - left, muted, details[i]) && previewing)
                I::SetTooltip("%s", details[i]);
        }
        I::PopStyleColor();
        I::Separator();
        note("Row limits at 1×. Levels per RGB channel.");
        txt(original ? gold : cream, original ? "Original    /    Release Space to preview"
                                              : "Hold Space for original    /    Esc cancels");
        I::PopStyleVar(2);
        I::PopFont();
        if (cancel || apply) {
            I::CloseCurrentPopup();
            styleMenuOpen = false;
            candidate.reset();
        }
        I::EndCombo();
        if (apply && !cancel)
            commit("Shading changed", *apply);
    }
    I::EndDisabled();
    if (candidate != stylePreview) {
        stylePreview = candidate;
        repaint = true;
    }
}

void Studio::screen() {
    if (!wideView) {
        I::SetCursorPos({10, 8});
        const char* tabs[] = {"Scene", "Physics", "Cinematic"};
        const bool narrow = I::GetWindowWidth() < 570;
        // Anchor the style selector at its usual right inset. Give the longest
        // dimension label enough room on both Segoe UI and wider system fonts.
        const auto padding = I::GetStyle().FramePadding;
        const float gap = I::GetStyle().ItemSpacing.x;
        const float styleWidth = narrow ? 116.f : 127.f;
        const float dimensionWidth =
            std::max(narrow ? 62.f : 70.f, I::CalcTextSize(dimensions[int(Dimension::Layered)]).x +
                                               I::GetFrameHeight() + padding.x + 4);
        const float dimensionX =
            I::GetWindowWidth() - (narrow ? 10.f : 11.f) - styleWidth - gap - dimensionWidth;
        I::BeginDisabled(simulating || playing || writer);
        if (narrow) {
            float tabRoom = dimensionX - I::GetCursorPosX() - gap - 4; // Two 2 px gaps between tabs.
            for (auto tab : tabs)
                tabRoom -= I::CalcTextSize(tab).x;
            I::PushStyleVar(ImGuiStyleVar_FramePadding,
                            {std::clamp(std::floor(tabRoom / 6), 0.f, padding.x), padding.y});
        }
        for (int i = 0; i < 3; i++) {
            if (i)
                I::SameLine(0, 2);
            if (button(tabs[i], narrow ? 0 : 86, i == workspace ? 1 : 0, 29))
                switchWorkspace(i);
        }
        if (narrow)
            I::PopStyleVar();
        I::SameLine(dimensionX);
        auto d = scene.dimension;
        if (choice("##dimension", d, dimensions, dimensionWidth))
            changeDimension(d);
        hint("Dimension   •   XY, layered XY or full XYZ");
        I::SameLine();
        styleSelector(styleWidth);
        I::EndDisabled();
    }
    const auto pos = I::GetWindowPos();
    const float top = wideView ? 0 : 45;
    const bool film = workspace == 2;
    auto w = I::GetWindowWidth(), h = I::GetWindowHeight() - top - (!wideView && film ? 158 : 0);
    if (w < 1 || h < 1)
        return;
    auto origin = ImVec2{pos.x, pos.y + top};
    int rw = int(w), rh = int(h);
    if (film || writer) {
        rw = int(std::min(w, h * 16 / 9));
        rh = int(rw * 9 / 16);
        origin.x += (w - rw) * .5f;
        origin.y += (h - rh) * .5f;
    }
    const bool editing = !playing && !simulating && !writer;
    const auto density = I::GetIO().DisplayFramebufferScale;
    const int pixelWidth = std::max(1, int(std::lround(rw * density.x)));
    const int pixelHeight = std::max(1, int(std::lround(rh * density.y)));
    if ((shot.pending || lightingShot.pending) && !writer && pendingPNG.empty())
        renderShotPreview(lightingShot.pending);
    if (!writer && (pixelWidth != viewWidth || pixelHeight != viewHeight || repaint)) {
        viewWidth = pixelWidth;
        viewHeight = pixelHeight;
        drawViewport(pixelWidth, pixelHeight);
    }
    auto dl = I::GetWindowDrawList();
    ImVec2 end = {origin.x + rw, origin.y + rh};
    // A failed frame may leave a stale or partially allocated color and ID buffer.
    if (!viewportError.empty() && !writer) {
        retryPanel(origin, rw, rh);
        if (!wideView && film) {
            I::SetCursorPos({12, I::GetWindowHeight() - 150});
            timeline();
        }
        return;
    }
    if (renderer.view())
        dl->AddImage((ImTextureID)renderer.view(), origin, end);
    // A bright sky or emissive surface can be lighter than the UI text.
    // Back just the message, keeping the rest of the shot unobstructed.
    auto overlay = [&](ImVec2 p, int tint, const char* text) {
        const float available = std::max(1.f, end.x - p.x - 15);
        const auto size = I::CalcTextSize(text);
        const ImVec2 a{p.x - 6, p.y - 3};
        const ImVec2 b{p.x + std::min(available, size.x) + 6, p.y + I::GetTextLineHeight() + 3};
        dl->AddRectFilled(a, b, ink(bg, .86f), 4);
        if (size.x <= available && size.y <= I::GetTextLineHeight())
            dl->AddText(p, ink(tint), text);
        else {
            fittedText(p, available, tint, text);
            if (I::IsMouseHoveringRect(a, b))
                I::SetTooltip("%s", text);
        }
    };
    // Reserve a strip above the navigation area for the tools.
    float shelf = film || !editing ? 0 : 52;
    if (editing && !film) {
        I::SetCursorScreenPos({origin.x + 12, origin.y + 12});
        auto symbol = [&](const char* code, const char* title, bool active) {
            I::PushFont(symbols, 15);
            auto yes = button(code, 32, active ? 1 : 3, 32);
            I::PopFont();
            hint(title);
            return yes;
        };
        const char* modes[] = {"\uE7C9", "\uE759", "\uE7AD"};
        const char* moveTip = "Move in the view plane  •  W";
        if (activeView(scene.dimension, scene.camera) != CameraView::Free)
            moveTip = scene.dimension == Dimension::Space
                          ? "Move on the XZ ground  •  W   /   Shift for Y"
                          : "Move on the XY layer  •  W   /   Z handle for depth";
        const char* tips[] = {"Select  •  Q", moveTip, "Rotate  •  E"};
        for (int i = 0; i < 3; i++) {
            if (i)
                I::SameLine(0, 3);
            if (symbol(modes[i], tips[i], i == tool))
                tool = i;
        }
        I::SameLine(0, 3);
        if (vectorTool("##scale", ToolGlyph::Scale, "Scale  •  R", tool == 3))
            tool = 3;
        auto corner = I::GetItemRectMax();
        dl->AddLine({corner.x + 8, corner.y - 26}, {corner.x + 8, corner.y - 6}, ink(muted, .38f));
        I::SameLine(0, 16);
        if (symbol("\uE9A6", "Frame selected  •  F", false))
            focus();
        I::SameLine(0, 3);
        if (symbol("\uE80A", "Grid  •  G", grid)) {
            grid = !grid;
            repaint = true;
        }
        if (w > 365) {
            I::SameLine(0, 3);
            if (vectorTool("##snap", ToolGlyph::Snap,
                           "Snap transforms  •  X   /   Right click for step sizes", snap))
                snap = !snap;
            snapOptions();
        }
        if (scene.dimension != Dimension::Flat && w >= 450) {
            I::SameLine(w - 178);
            cameraViewMenu(126, true);
        }
        I::SameLine(w - 44);
        if (vectorTool("##full", ToolGlyph::Frame,
                       wideView ? "Restore panels  •  F11" : "Maximize viewport  •  F11", wideView))
            wideView = !wideView;
    }
    if (editing && rh > shelf) {
        I::SetCursorScreenPos({origin.x, origin.y + shelf});
        I::InvisibleButton("Viewport", {float(rw), float(rh) - shelf},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle |
                               ImGuiButtonFlags_MouseButtonRight);
        const bool hover = I::IsItemHovered(), active = I::IsItemActive(), released = I::IsItemDeactivated();
        auto& io = I::GetIO();
        auto& c = film ? motion.camera : scene.camera;
        auto mouse = io.MousePos, d = io.MouseDelta;
        float u = (mouse.x - origin.x) / rw, v = (mouse.y - origin.y) / rh;
        const bool flat = scene.dimension == Dimension::Flat;
        const auto view = activeView(scene.dimension, c);
        const bool fixed = view != CameraView::Free;
        const bool ortho = usesOrthographic(scene.dimension, c);
        const auto eye = as(effectiveCamera(scene.dimension, c).position);
        auto offset = as(c.position) - as(c.target);
        const float distance = std::max(.0001f, length(offset));
        const auto forward = fixed ? as(fixedForward(scene.dimension, view)) : -offset / distance;
        const auto vertical = as(cameraUp(scene.dimension, c));
        auto side = XMVector3Normalize(XMVector3Cross(vertical, forward));
        auto up = XMVector3Cross(forward, side);
        const float span = ortho ? c.span : distance * 2 * std::tan(c.fov * rad * .5f);
        // Move along the viewing ray until the delta lies in XZ (3D) or
        // XY (layered). This preserves both the pixel displacement and height.
        auto onGround = [&](FXMVECTOR screen) {
            if (!fixed)
                return XMVECTOR(screen);
            if (scene.dimension == Dimension::Space)
                return XMVectorSetY(screen - forward * (XMVectorGetY(screen) / XMVectorGetY(forward)), 0.f);
            return XMVectorSetZ(screen - forward * (XMVectorGetZ(screen) / XMVectorGetZ(forward)), 0.f);
        };
        auto delta = onGround((side * d.x - up * d.y) * (span / rh));
        auto project = [&](Vec3 point, ImVec2& out) {
            auto rel = as(point) - eye;
            float depth = dot(rel, forward);
            if (depth < .025f || depth > 4000.f)
                return false;
            float units = span / rh * (ortho ? 1 : depth / distance);
            out = {origin.x + .5f * rw + dot(rel, side) / units, origin.y + .5f * rh - dot(rel, up) / units};
            return true;
        };
        int hit = -1;
        float units = span / rh;
        ImVec2 pivotPixel{}, axes[3]{};
        int colors[] = {0xf6778d, 0x8bddaf, 0x87bcfa};
        Vec3 pivot{};
        size_t editable = 0;
        dl->PushClipRect({origin.x, origin.y + shelf}, end, true);
        // Consume the entire press, including the frame that accepts a face. Camera navigation
        // remains available, but this click must never also start a transform or change selection.
        const bool facePicking = taperEdit.picking;
        if (facePicking) {
            try {
                if (auto corners = taperPointer(u, v, hover)) {
                    ImVec2 outline[4]{};
                    bool visible = true;
                    for (int i = 0; i < 4; ++i)
                        visible &= project((*corners)[i], outline[i]) && std::abs(outline[i].x) < 1e6f &&
                                   std::abs(outline[i].y) < 1e6f;
                    if (visible) {
                        dl->AddPolyline(outline, 4, ink(bg, .85f), ImDrawFlags_Closed, 4);
                        dl->AddPolyline(outline, 4, ink(gold), ImDrawFlags_Closed, 1.7f);
                    }
                }
            } catch (const std::exception& e) {
                dl->PopClipRect();
                viewportFailed(e.what());
                return;
            }
        }
        // Field guides live entirely in the editor. Their IDs never enter the
        // entity picking buffer and may numerically coincide with an object.
        uint32_t fieldHit = 0;
        if (workspace == 1) {
            const bool spatial = scene.dimension == Dimension::Space;
            float best = 12;
            for (const auto& source : scene.fields) {
                const auto tint = source.enabled && source.mask ? success : muted;
                const bool selected = source.id == fieldSelection;
                // Planar fields span every layer. Draw and pick their XY cross-section
                // at the camera target even when the stored 3D source is behind us.
                auto center = source.center;
                if (!spatial)
                    center.z = c.target.z;
                auto drawRing = [&](int a, int b, float radius, float opacity) {
                    if (radius <= 0)
                        return;
                    ImVec2 last{};
                    bool prev = false;
                    for (int i = 0; i <= 80; ++i) {
                        const float angle = i * (XM_2PI / 80);
                        auto q = center;
                        q[a] += radius * std::cos(angle);
                        q[b] += radius * std::sin(angle);
                        ImVec2 pixel{};
                        const bool visible =
                            project(q, pixel) && std::abs(pixel.x) < 1e6f && std::abs(pixel.y) < 1e6f;
                        if (visible && prev)
                            dl->AddLine(last, pixel, ink(tint, opacity), 1.5f);
                        prev = visible;
                        last = pixel;
                    }
                };
                if (selected) {
                    for (int i = 0; i < (spatial ? 3 : 1); ++i) {
                        drawRing(i, (i + 1) % 3, source.radius, .91f);
                        if (source.feather > 0)
                            drawRing(i, (i + 1) % 3, source.radius - source.feather, .4f);
                    }
                }
                ImVec2 p{};
                if (!project(center, p) || p.x < origin.x - 12 || p.x > end.x + 12 ||
                    p.y < origin.y + shelf - 12 || p.y > end.y + 12)
                    continue;
                const float d = dist(p, mouse);
                if (hover && d < 12 && (d < best || (d == best && selected))) {
                    best = d;
                    fieldHit = source.id;
                }
                if (selected && source.kind == FieldKind::Directional && source.strength != 0) {
                    auto dir = source.direction;
                    if (!spatial)
                        dir.z = 0;
                    const auto mag = std::hypot(double(dir.x), double(dir.y), double(dir.z));
                    Vec3 q = center;
                    if (mag > 0)
                        for (int i = 0; i < 3; ++i)
                            q[i] +=
                                float(dir[i] / mag * std::copysign(.75f * source.radius, source.strength));
                    ImVec2 tip{};
                    if (project(q, tip) && dist(p, tip) > 20) {
                        const auto len = dist(p, tip);
                        const float dx = (tip.x - p.x) / len, dy = (tip.y - p.y) / len;
                        dl->AddLine(p, tip, ink(tint), 2);
                        dl->AddTriangleFilled(tip, {tip.x - 10 * dx + 5 * dy, tip.y - 10 * dy - 5 * dx},
                                              {tip.x - 10 * dx - 5 * dy, tip.y - 10 * dy + 5 * dx},
                                              ink(tint));
                    }
                }
                dl->AddCircleFilled(p, 12, ink(bg, .9f), 24);
                dl->AddCircle(p, 10, ink(selected || d < 12 ? gold : tint), 24, 1.6f);
                dl->AddCircle(p, 5, ink(tint), 16, 1.4f);
                if (!source.enabled || !source.mask)
                    dl->AddLine({p.x - 8, p.y + 8}, {p.x + 8, p.y - 8}, ink(muted), 1.5f);
                if (hover && fieldHit == source.id && !drag.mode) {
                    I::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    I::SetTooltip("Field #%u   /   %.5g m radius\nDrag the center to move", source.id,
                                  source.radius);
                }
            }
        }
        // Light-only entities have no ID-buffer geometry. Draw editor-only
        // pick targets, with a projected cone for the selected spot axis.
        uint32_t lightHit = 0;
        if (!film && !facePicking) {
            float best = 12;
            for (const auto& e : scene.entities) {
                if (!e.enabled || !lightOnly(e))
                    continue;
                ImVec2 p;
                if (!project(e.position, p) || p.x < origin.x - 13 || p.y < origin.y + shelf - 13 ||
                    p.x > end.x + 13 || p.y > end.y + 13)
                    continue;
                float d = dist(p, mouse);
                if (hover && d < best) {
                    best = d;
                    lightHit = e.id;
                }
                bool selected = chosen.contains(e.id);
                const auto& t = e.light.color;
                auto color = I::ColorConvertFloat4ToU32({t.x, t.y, t.z, 1});
                auto outline = ink(selected ? gold : cream, selected || d < 12 ? 1 : .8f);
                bool spot = e.light.kind == LightKind::Spot;
                if (spot && selected) {
                    auto point = as(e.position);
                    auto r = e.rotation;
                    auto rotation = XMMatrixRotationRollPitchYaw(r.x * rad, r.y * rad, r.z * rad);
                    float length = std::min(e.light.range, 2.2f);
                    float radius = length * std::tan(std::clamp(e.light.outer, 1.f, 80.f) * rad);
                    ImVec2 last{};
                    bool prev = false;
                    for (int i = 0; i <= 32; ++i) {
                        float t = XM_2PI * i / 32;
                        auto cone = XMVectorSet(radius * std::cos(t), radius * std::sin(t), length, 0);
                        ImVec2 b;
                        bool visible = project(v3(point + XMVector3TransformNormal(cone, rotation)), b);
                        if (visible && prev)
                            dl->AddLine(last, b, ink(gold, .57f));
                        if (visible && i < 32 && i % 8 == 0)
                            dl->AddLine(p, b, ink(gold, .52f));
                        if (visible)
                            last = b;
                        prev = visible;
                    }
                }
                dl->AddCircleFilled(p, 12, ink(field, .86f), 20);
                if (spot) {
                    dl->AddTriangle({p.x, p.y - 7}, {p.x - 7, p.y + 5}, {p.x + 7, p.y + 5}, outline, 1.4f);
                } else {
                    for (int i = 0; i < 8; ++i) {
                        float t = XM_2PI * i / 8, x = std::cos(t), y = std::sin(t);
                        dl->AddLine({p.x + x * 6, p.y + y * 6}, {p.x + x * 9, p.y + y * 9}, outline, 1.4f);
                    }
                }
                dl->AddCircleFilled(p, 3.5f, color, 14);
                if (selected || d < 12)
                    dl->AddCircle(p, 12, outline, 24, 1.3f);
            }
        }
        if (!film && !facePicking && selection && (tool || chosen.size() > 1)) {
            const bool inPlace = (tool == 2 || tool == 3) &&
                                 (drag.mode ? drag.individualOrigins : individualOrigins);
            double sum[3]{};
            size_t shown = 0;
            for (const auto& e : scene.entities) {
                if (!chosen.contains(e.id))
                    continue;
                if (e.enabled && chosen.size() > 1 && shown < 256) {
                    ImVec2 p;
                    if (project(e.position, p) && p.x >= origin.x && p.x <= end.x &&
                        p.y >= origin.y + shelf && p.y <= end.y) {
                        dl->AddCircle(p, 5, ink(bg, .9f), 16, 3.f);
                        dl->AddCircle(p, 5, ink(e.locked ? muted : gold), 16, 1.3f);
                        if (inPlace && !e.locked)
                            dl->AddCircleFilled(p, 3, ink(gold), 16);
                        ++shown;
                    }
                }
                if (e.locked)
                    continue;
                ++editable;
                for (int i = 0; i < 3; ++i)
                    sum[i] += e.position[i];
            }
            if (editable)
                for (int i = 0; i < 3; ++i)
                    pivot[i] = float(sum[i] / editable);
        }
        if (editable && tool && project(pivot, pivotPixel)) {
            auto rel = as(pivot) - eye;
            float depth = dot(rel, forward);
            units = span / rh * (ortho ? 1 : depth / distance);
            float dx = dot(rel, side), dy = dot(rel, up);
            for (int i = 0; i < 3; ++i) {
                float dz = ortho ? 0 : v3(forward)[i] / depth;
                axes[i] = {v3(side)[i] - dx * dz, -v3(up)[i] + dy * dz};
            }
            auto p = pivotPixel;
            float best = 7.f;
            bool central = hover && dist(p, mouse) < 9;
            auto candidate = [&](int i, float d) {
                if (!central && hover && d < best) {
                    hit = i;
                    best = d;
                }
            };
            constexpr int segments = 56;
            ImVec2 circles[3][segments + 1]{};
            bool visibleRing[3]{};
            for (int i = 0; i < 3; ++i) {
                if (tool == 2) {
                    if (flat && i != 2)
                        continue;
                    auto a = axes[(i + 1) % 3], b = axes[(i + 2) % 3];
                    if (fixed && std::abs(a.x * b.y - a.y * b.x) < 1e-5f)
                        continue;
                    visibleRing[i] = true;
                    for (int j = 0; j <= segments; ++j) {
                        float theta = 2 * XM_PI * j / segments;
                        auto& q = circles[i][j];
                        q = {p.x + 62 * (a.x * std::cos(theta) + b.x * std::sin(theta)),
                             p.y + 62 * (a.y * std::cos(theta) + b.y * std::sin(theta))};
                        if (j)
                            candidate(i, segmentDistance(mouse, circles[i][j - 1], q));
                    }
                } else {
                    if (flat && i == 2)
                        continue;
                    auto a = axes[i];
                    float m = std::hypot(a.x, a.y);
                    if (m < .1f)
                        continue;
                    ImVec2 q{p.x + a.x * 70 / m, p.y + a.y * 70 / m};
                    candidate(i, segmentDistance(mouse, p, q));
                    if (dist(mouse, q) < 10)
                        candidate(i, 0);
                }
            }
            if (central)
                hit = 3;
            for (int i = 0; i < 3; ++i) {
                auto col = ink((drag.mode ? drag.axis : hit) == i ? gold : colors[i]);
                ImVec2 q;
                if (tool == 2) {
                    if (!visibleRing[i])
                        continue;
                    dl->AddPolyline(circles[i], segments + 1, ink(bg, .65f), 0, 4);
                    dl->AddPolyline(circles[i], segments + 1, col, 0, 2);
                    q = circles[i][i == 0 ? 4 : i == 1 ? 36 : 49];
                    if (dist(p, q) < 17)
                        continue;
                } else {
                    if (flat && i == 2)
                        continue;
                    auto a = axes[i];
                    float m = std::hypot(a.x, a.y);
                    if (m < .1f)
                        continue;
                    q = {p.x + a.x * 70 / m, p.y + a.y * 70 / m};
                    dl->AddLine(p, q, ink(bg, .6f), 5);
                    dl->AddLine(p, q, col, 2.5f);
                }
                if (tool == 3) {
                    dl->AddRectFilled({q.x - 9, q.y - 9}, {q.x + 9, q.y + 9}, ink(bg), 2);
                    dl->AddRect({q.x - 9, q.y - 9}, {q.x + 9, q.y + 9}, col, 2);
                } else {
                    dl->AddCircleFilled(q, 10, ink(bg));
                    dl->AddCircle(q, 10, col);
                }
                auto letter = i == 0 ? "X" : i == 1 ? "Y" : "Z";
                dl->AddText({q.x - 4.5f, q.y - 9}, col, letter);
            }
            dl->AddCircleFilled(p, 6, ink(bg));
            dl->AddCircleFilled(p, 4, ink(hit == 3 ? gold : cream));
            if (hit >= 0)
                I::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (hover && I::IsMouseClicked(0) && !drag.mode && fieldHit && hit < 0 && !io.KeyCtrl &&
            !io.KeyShift) {
            selectField(fieldHit);
            beginTransform(moveField, -1, mouse);
            if (scene.dimension == Dimension::Space)
                drag.units = span / rh * (ortho ? 1 : dot(as(drag.pivot) - eye, forward) / distance);
        } else if (hover && I::IsMouseClicked(0) && !film && !drag.mode && !facePicking) {
            uint32_t picked = hit < 0 ? lightHit : selection;
            if (hit < 0 && !lightHit) {
                try {
                    picked = renderer.pick(scene, u, v);
                } catch (const std::exception& e) {
                    dl->PopClipRect();
                    viewportFailed(e.what());
                    return;
                }
            }
            const bool toggle = io.KeyCtrl && hit < 0;
            const bool append = io.KeyShift && !tool;
            if (!picked && !tool) {
                if (!io.KeyCtrl && !append)
                    select(0);
                beginTransform(4, -1, mouse);
                drag.append = io.KeyCtrl || append;
            } else {
                if (hit < 0 && (toggle || append || !tool || !chosen.contains(picked))) {
                    select(picked, toggle || append);
                    scrollToSelection = selection != 0;
                }
                if (!tool && !toggle && !append && I::IsMouseDoubleClicked(0) && firstPick.viewport == picked)
                    focus();
                firstPick.viewport = !tool && !toggle && !append ? picked : 0;
                if (tool && !toggle && selection && picked) {
                    beginTransform(tool, hit == 3 ? -1 : hit, mouse);
                    if (drag.mode) {
                        auto depth = dot(as(drag.pivot) - eye, forward);
                        drag.units = span / rh * (ortho ? 1 : std::max(.025f, depth) / distance);
                        drag.side = v3(side);
                        drag.up = v3(up);
                        drag.center = pivotPixel;
                        if (drag.axis >= 0 && tool == 2) {
                            auto a = axes[(hit + 1) % 3], b = axes[(hit + 2) % 3];
                            drag.ringX = {62 * a.x, 62 * a.y};
                            drag.ringY = {62 * b.x, 62 * b.y};
                            if (!ringAngle(mouse, pivotPixel, drag.ringX, drag.ringY, drag.previous))
                                drag.ringX = {};
                        } else if (drag.axis >= 0) {
                            float mag = std::max(.1f, std::hypot(axes[hit].x, axes[hit].y));
                            drag.direction = {axes[hit].x / mag, axes[hit].y / mag};
                            drag.units /= mag;
                        }
                    }
                }
            }
        }
        if (hover && io.MouseWheel != 0 && !drag.mode && !active) {
            float factor = std::exp(-io.MouseWheel * .135f);
            if (ortho) {
                c.span = std::clamp(c.span * factor, .01f, 10000.f);
                factor = c.span / span;
            } else
                factor = std::clamp(distance * factor, .08f, 3500.f) / distance;
            // Keep the point under the cursor on the target plane fixed.
            auto anchor = onGround((side * ((u - .5f) * rw) - up * ((v - .5f) * rh)) * (span / rh));
            auto target = v3(as(c.target) + anchor * (1 - factor));
            if (placeCamera(c, target, v3(offset * (ortho ? 1 : factor))) || (ortho && c.span != span)) {
                repaint = true;
                if (!film)
                    zoomChanged();
            }
        }
        if (active && !drag.mode && (d.x || d.y) && (I::IsMouseDragging(2, 0) || I::IsMouseDragging(1, 0))) {
            const Camera before = c;
            bool moved;
            if (I::IsMouseDragging(2, 0) || ortho) {
                moved = placeCamera(c, v3(as(c.target) - delta), v3(offset));
            } else {
                auto v0 = v3(offset);
                float yaw = std::atan2(v0.x, -v0.z) - d.x * .006f;
                float pitch = std::clamp(std::asin(std::clamp(v0.y / distance, -1.f, 1.f)) + d.y * .006f,
                                         -1.54f, 1.54f);
                auto direction = XMVectorSet(std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                                             -std::cos(yaw) * std::cos(pitch), 0);
                moved = placeCamera(c, c.target, v3(direction * distance));
            }
            if (moved && !film && !viewMoved) {
                initialView = before;
                wasDirty = dirty;
                viewMoved = dirty = true;
            }
            repaint |= moved;
        }
        if (drag.mode && (active || released || !io.MouseDown[0])) {
            bool closing = released || !io.MouseDown[0];
            if (drag.mode == 4) {
                ImVec2 a{std::min(mouse.x, drag.start.x), std::min(mouse.y, drag.start.y)};
                ImVec2 b{std::max(mouse.x, drag.start.x), std::max(mouse.y, drag.start.y)};
                if (dist(a, b) > 3) {
                    dl->AddRectFilled(a, b, ink(rose, .1f), 2);
                    dl->AddRect(a, b, ink(rose), 2);
                    if (closing) {
                        fieldSelection = 0;
                        if (!drag.append)
                            select(0);
                        for (const auto& e : scene.entities) {
                            ImVec2 p;
                            if (!e.enabled || !project(e.position, p))
                                continue;
                            if (p.x >= std::max(a.x, origin.x) && p.x <= std::min(b.x, end.x) &&
                                p.y >= std::max(a.y, origin.y + shelf) && p.y <= std::min(b.y, end.y))
                                chosen.insert(selection = e.id);
                        }
                        anchor = selection;
                        status = std::to_string(chosen.size()) + " selected";
                        repaint = true;
                    }
                }
            } else if (dist(mouse, drag.start) > 2 || drag.changed) {
                auto snapped = [&](float value, float step) {
                    return (snap != io.KeyCtrl) && step > 0 ? std::round(value / step) * step : value;
                };
                float dx = mouse.x - drag.start.x, dy = mouse.y - drag.start.y;
                float along = dx * drag.direction.x + dy * drag.direction.y;
                auto axis = drag.axis;
                Vec3 move{}, resize{1, 1, 1};
                float degrees = 0;
                char info[128]{};
                if (drag.mode == moveField) {
                    I::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    const bool spatial = scene.dimension == Dimension::Space;
                    bool valid = true;
                    if (spatial)
                        move = v3(onGround((side * dx - up * dy) * drag.units));
                    else {
                        // Intersect both pixel rays with z = camera.target.z. Working
                        // relative to the target keeps precision near world limits.
                        auto onPlane = [&](ImVec2 pixel, Vec3& point) {
                            const auto offset = (side * (pixel.x - origin.x - .5f * rw) -
                                                 up * (pixel.y - origin.y - .5f * rh)) *
                                                (span / rh);
                            const auto ray = ortho ? forward : forward + offset / distance;
                            const float z = XMVectorGetZ(ray);
                            if (std::abs(z) < 1e-5f)
                                return false;
                            const float t = -XMVectorGetZ(offset) / z;
                            if (distance + t < .025f || distance + t > 4000)
                                return false;
                            point = v3(offset + ray * t);
                            return std::isfinite(point.x) && std::isfinite(point.y);
                        };
                        Vec3 start, now;
                        valid = onPlane(drag.start, start) && onPlane(mouse, now);
                        if (valid)
                            move = {now.x - start.x, now.y - start.y, 0};
                    }
                    if (auto* source = selectedField(); source && valid) {
                        auto pos = drag.pivot;
                        for (int i = 0; i < (spatial ? 3 : 2); ++i)
                            if (move[i] != 0)
                                pos[i] = std::clamp(snapped(pos[i] + move[i], translationSnap), -1e6f, 1e6f);
                        source->center = pos;
                        drag.changed = pos != drag.pivot;
                        dirty = drag.wasDirty || drag.changed;
                        if (spatial)
                            std::snprintf(info, sizeof(info), "Center   %.4g   %.4g   %.4g m", pos.x, pos.y,
                                          pos.z);
                        else
                            std::snprintf(info, sizeof(info), "Center   %.4g   %.4g m", pos.x, pos.y);
                    } else
                        std::snprintf(info, sizeof(info), "Move inside the visible XY plane");
                } else if (drag.mode == 1) {
                    if (axis >= 0)
                        move[axis] = along * drag.units;
                    else if (!flat && io.KeyShift && (!fixed || scene.dimension == Dimension::Space))
                        move.y = -dy * drag.units;
                    else
                        move = v3(onGround((as(drag.side) * dx - as(drag.up) * dy) * drag.units));
                    if (snap != io.KeyCtrl)
                        for (int i = 0; i < 3; ++i)
                            if (move[i] != 0)
                                move[i] = snapped(drag.pivot[i] + move[i], translationSnap) - drag.pivot[i];
                    std::snprintf(info, sizeof(info), "Move   %.3f    %.3f    %.3f m", move.x, move.y,
                                  move.z);
                } else if (drag.mode == 2) {
                    float angle;
                    if (axis >= 0 && ringAngle(mouse, drag.center, drag.ringX, drag.ringY, angle)) {
                        drag.angle += std::remainder(angle - drag.previous, 2 * XM_PI);
                        drag.previous = angle;
                        degrees = drag.angle / rad;
                    } else
                        degrees = dx * .7f;
                    degrees = snapped(degrees, angleSnap);
                    std::snprintf(info, sizeof(info), "Rotate   %.1f°", degrees);
                } else {
                    float factor = std::exp(std::clamp((axis >= 0 ? along : dx - dy) * .01f, -9.f, 9.f));
                    factor = std::max(.0001f, 1.f + snapped(factor - 1.f, scaleSnap));
                    if (axis >= 0)
                        resize[axis] = factor;
                    else
                        resize = {factor, factor, flat ? 1.f : factor};
                    std::snprintf(info, sizeof(info), "Scale   %.3f ×", factor);
                }
                if (drag.mode != moveField)
                    applyTransform(move, degrees, resize);
                overlay({origin.x + 15, end.y - 55}, gold, info);
            }
            if (closing)
                endTransform();
        }
        dl->PopClipRect();
        if (viewMoved && (released || (!io.MouseDown[1] && !io.MouseDown[2]))) {
            commit("Camera moved");
            viewMoved = false;
        }
        if (!film && rh > 160) {
            auto text = ortho ? "Right drag to pan    /    Wheel to zoom"
                              : "Right drag to orbit    /    Middle drag to pan    /    Wheel to zoom";
            if (taperEdit.picking)
                text = "Pick a visible face    /    Esc to stop";
            I::PushFont(ui, 17);
            if (I::CalcTextSize(text).x < rw - 36)
                overlay({origin.x + 15, end.y - 28}, cream, text);
            I::PopFont();
        }
    }
    if (simulating) {
        char data[128];
        const size_t contacts = runtime.contactCount();
        std::snprintf(data, sizeof(data), "%s    %.2f s    /    %zu contact%s",
                      paused ? "Paused" : "Simulating", runtime.time(), contacts, contacts == 1 ? "" : "s");
        overlay({origin.x + 15, origin.y + 13}, gold, data);
        if (rh > 160) {
            const auto key = simulationBound("Space") ? "F6" : "Space or F6";
            std::snprintf(data, sizeof(data),
                          paused ? "%s to resume    /    F7 to step    /    F5 to stop"
                                 : "%s to pause    /    F5 to stop",
                          key);
            I::PushFont(ui, 17);
            overlay({origin.x + 15, end.y - 28}, cream, data);
            I::PopFont();
        }
        dl->AddRect(origin, end, ink(rose), 0, 0, 2);
    }
    if (!renderer.warning().empty()) {
        overlay({origin.x + 15, origin.y + 64}, rose, renderer.warning().c_str());
    }
    if (!wideView && film) {
        I::SetCursorPos({12, I::GetWindowHeight() - 150});
        timeline();
    }
}

void Studio::timeline() {
    auto* selected = find(scene, selection);
    auto track = [&](auto f) {
        if (selected)
            f(selected->keys);
        else
            f(scene.keys);
    };
    float w = I::GetWindowWidth();
    I::BeginDisabled(simulating || writer);
    if (button(playing ? "Pause" : "Play", 62, 1, 28))
        toggleMovie();
    I::BeginDisabled(playing);
    I::SameLine();
    if (button("|<", 32, 3, 28))
        seek(0);
    I::SameLine();
    I::SetNextItemWidth(76);
    double t = time;
    const double first = 0, last = scene.duration;
    if (I::DragScalar("##seconds", ImGuiDataType_Double, &t, .01f, &first, &last, "%.3f s",
                      ImGuiSliderFlags_AlwaysClamp))
        seek(t);
    I::SameLine();
    I::BeginDisabled(selected && selected->locked);
    if (button("+ Key", 57, 3, 28))
        key(false);
    I::SameLine();
    if (button("Cut", 43, 3, 28))
        key(true);
    I::EndDisabled();
    I::SameLine();
    if (button("Audio", 59, 3, 28))
        import(choose(false, audioFilter));
    if (w > 490) {
        I::SameLine();
        I::BeginDisabled(selected && selected->locked);
        if (button("Delete key", 87, 0, 28))
            deleteKey();
        hint("Remove the closest key within 25 ms of the playhead  •  Delete");
        I::EndDisabled();
    }
    auto p = I::GetCursorScreenPos();
    auto dl = I::GetWindowDrawList();
    float start = p.x + 67, len = w - 100;
    I::PushFont(ui, 15);
    dl->AddText({p.x + 8, p.y + 26}, ink(muted), selected ? "Object" : "Camera");
    dl->AddText({p.x + 8, p.y + 59}, ink(muted), "Audio");
    dl->AddRectFilled({start, p.y + 20}, {start + len, p.y + 49}, ink(field), 4);
    dl->AddRectFilled({start, p.y + 53}, {start + len, p.y + 82}, ink(field), 4);
    const auto digits = scene.duration < 100 ? "99.000" : scene.duration < 1000 ? "999.000" : "3600.000";
    const int divisions = len < 8 * (I::CalcTextSize(digits).x + 8) ? 4 : 8;
    for (int i = 0; i <= divisions; i++) {
        float x = start + i * len / divisions;
        char s[32];
        auto count = std::snprintf(s, sizeof(s), "%.3f", scene.duration * i / divisions);
        while (count > 0 && s[count - 1] == '0')
            s[--count] = 0;
        if (count > 0 && s[count - 1] == '.')
            s[--count] = 0;
        dl->AddText({x - I::CalcTextSize(s).x / 2, p.y}, ink(muted), s);
        dl->AddLine({x, p.y + 19}, {x, p.y + 82}, ink(edge));
    }
    auto x = [&](double t) { return start + float(std::clamp(t / scene.duration, 0., 1.)) * len; };
    track([&](auto& keys) {
        CameraView previous{};
        bool first = true;
        for (auto& key : keys) {
            float a = x(key.time);
            bool cut = key.cut;
            if constexpr (requires { key.camera; }) {
                cut |= !first && previous != key.camera.view;
                previous = key.camera.view;
                first = false;
            }
            dl->AddQuadFilled({a, p.y + 27}, {a + 6, p.y + 34}, {a, p.y + 41}, {a - 6, p.y + 34},
                              ink(cut ? rose : gold));
        }
    });
    for (auto& clip : scene.audio) {
        if (clip.start >= scene.duration)
            continue;
        dl->AddRectFilled({x(clip.start), p.y + 55}, {x(clip.start + clip.duration), p.y + 80},
                          ink(0x34635e, .82f), 3);
        dl->PushClipRect({x(clip.start), p.y + 55}, {x(clip.start + clip.duration), p.y + 80}, true);
        dl->AddText({x(clip.start) + 5, p.y + 60}, ink(cream),
                    utf8(nativePath(clip.path).filename().native()).c_str());
        dl->PopClipRect();
    }
    dl->AddLine({x(time), p.y + 15}, {x(time), p.y + 86}, ink(rose), 2);
    I::PopFont();
    I::SetCursorScreenPos({start - 6, p.y});
    I::InvisibleButton("Scrub", {len + 12, 88});
    if (I::IsItemActive()) {
        auto m = I::GetMousePos();
        double value = double(m.x - start) * scene.duration / len;
        if (m.y - p.y < 52) {
            float best = 6;
            track([&](auto& keys) {
                for (auto& k : keys) {
                    float distance = std::abs(x(k.time) - m.x);
                    if (distance < best) {
                        value = k.time;
                        best = distance;
                    }
                }
            });
        }
        seek(value);
    }
    I::EndDisabled();
    I::EndDisabled();
}

float Studio::footerControl(float w) {
    const auto corner = I::GetWindowPos();
    I::PushFont(ui, 17);
    constexpr auto profileLabel = "Performance";
    const float controlWidth = I::CalcTextSize(profileLabel).x + 22;
    const float controlX = corner.x + w - 10 - controlWidth;
    I::SetCursorScreenPos({controlX, corner.y + 3});
    const bool active = renderer.profiling();
    const bool available = canProfile();
    I::BeginDisabled(!available);
    if (button(profileLabel, controlWidth, active ? 1 : 3, foot - 6))
        togglePerformance();
    I::EndDisabled();
    hint(!available ? "Finish the current edit or export first."
         : active   ? "Close performance and release the timing history."
                    : "Inspect draw times, geometry and animation work.");
    I::PopFont();
    return controlWidth;
}

void Studio::footer(float w, float controlWidth) {
    const auto corner = I::GetWindowPos();
    const float y = corner.y + (foot - 17) * .5f;
    float x = corner.x + 16;
    I::PushFont(bold, 17);
    auto* state = dirty ? "Modified" : "Ready";
    I::GetWindowDrawList()->AddText({x, y}, ink(dirty ? gold : success), state);
    x += I::CalcTextSize(state).x + 18;
    I::PopFont();

    I::PushFont(ui, 17);
    const float controlX = corner.x + w - 10 - controlWidth;
    auto stats = renderer.stats();
    const auto full = viewportError.empty() ? renderSummary(stats, scene.physics.hz, false)
                                            : std::string("Viewport unavailable");
    const auto summary = viewportError.empty() && I::CalcTextSize(full.c_str()).x > w * .53f
                             ? renderSummary(stats, scene.physics.hz, true)
                             : full;
    const float span = std::min(I::CalcTextSize(summary.c_str()).x, (w - controlWidth) * .62f);
    const float right = controlX - 14 - span;
    const bool clipped = fittedText({right, y}, span, viewportError.empty() ? muted : rose, summary);
    if ((clipped || summary != full) && I::IsMouseHoveringRect({right, y}, {right + span, y + 17}))
        I::SetTooltip("%s", full.c_str());

    // Allocate the remaining row by measured text width. Keep the status readable
    // even for long scene names and expose the full strings on hover.
    // A routine numeric edit already reads "Modified" at the left of this row.
    const bool message = !status.empty() && status != state;
    const float room = std::max(0.f, right - x - (message ? 40.f : 22.f));
    const float name = message ? std::min(I::CalcTextSize(scene.name.c_str()).x,
                                          std::max(room * .48f, room - I::CalcTextSize(status.c_str()).x))
                               : room;
    bool shortened = fittedText({x, y}, name, cream, scene.name);
    if (message)
        shortened |= fittedText({x + name + 18, y}, room - name, muted, status);
    if (shortened && I::IsMouseHoveringRect({x, y}, {right - 12, y + 17}))
        I::SetTooltip("%s%s%s", scene.name.c_str(), message ? "\n" : "", message ? status.c_str() : "");
    I::PopFont();
}

void Studio::frame(double dt) {
    // Any sheet texture submitted in the last ImGui frame is now safe to release.
    spriteAtlas.Reset();
    // ImGui counts clicks globally, even across a scene reload or a focus change.
    // Only a plain pick in the same view can start a double-click to frame.
    const auto& io = I::GetIO();
    if (io.AppFocusLost || I::IsMouseClicked(1) || I::IsMouseClicked(2) ||
        (I::IsMouseClicked(0) && !I::IsMouseDoubleClicked(0)))
        firstPick = {};
    if (io.AppFocusLost && (drag.mode || viewMoved))
        cancelGesture();
    if (io.AppFocusLost) {
        taperEdit.picking = false;
        taperEdit.hover.reset();
    }
    if (!pendingPNG.empty())
        exportPNG();
    if (simulating)
        sampleDevices();
    actions();
    if (taperEdit.entity)
        previewTaper();
    if (simulating && !paused) {
        int ticks = runtime.advance(preview, dt);
        repaint |= ticks > 0;
    } else if (playing) {
        seek(I::GetTime() - playStart);
        if (time >= scene.duration)
            endPlay();
    }
    if (writer) {
        // Process input queued during the last draw before replacing the destination.
        // A Cancel press and its release can arrive on different ImGui frames.
        if (exportIndex < frameCount || savingMovie)
            exportFrame();
        else if (!movieInputPending())
            savingMovie = true;
    }
    auto size = I::GetIO().DisplaySize;
    float w = size.x, h = size.y;
    if (w < 2 || h < 2)
        return;
    float left = std::clamp(w * .177f, 194.f, 305.f), right = std::clamp(w * .217f, 253.f, 354.f);
    auto centerW = w - left - right - 2;
    const bool showPanels = !wideView;
    const auto beginFooter = [&] { box("Footer", 0, h - foot, w, foot, 0x18161c); };
    float controlWidth = 0;
    if (showPanels) {
        box("Header", 0, 0, w, bar, 0x19171d);
        header(w);
        I::End();
        bool lock = simulating || playing || writer;
        box("Hierarchy", 0, bar + 1, left, h - bar - foot - 2);
        I::BeginDisabled(lock);
        sidebar(left);
        I::EndDisabled();
        I::End();
        // Choose the inspector before it receives input on this frame.
        beginFooter();
        controlWidth = footerControl(w);
        I::End();
        if (!renderer.profiling()) {
            box("Properties", w - right, bar + 1, right, h - bar - foot - 2, panel, true);
            I::BeginDisabled(lock);
            inspector();
            I::EndDisabled();
            I::End();
        }
    }
    I::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    box("Viewport", wideView ? 0 : left + 1, wideView ? 0 : bar + 1, wideView ? w : centerW,
        wideView ? h : h - bar - foot - 2, bg);
    screen();
    I::End();
    I::PopStyleVar();
    // Append the readout to the same footer window after the current viewport draw.
    if (showPanels) {
        beginFooter();
        footer(w, controlWidth);
        I::End();
    }
    if (!wideView && renderer.profiling()) {
        box("Performance", w - right, bar + 1, right, h - bar - foot - 2);
        performancePanel();
        I::End();
    }
    modals();
}
} // namespace meridian
