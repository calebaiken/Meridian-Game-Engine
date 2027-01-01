#include "editor/controls.hpp"
#include "engine/camera.hpp"
#include <limits>
#include <numbers>

namespace meridian {
using namespace controls;
namespace {
const char* viewLabel(CameraView view) {
    switch (view) {
    case CameraView::Isometric:
        return "Isometric";
    case CameraView::TopDown:
        return "Top-down";
    default:
        return "Perspective";
    }
}
const char* viewHint(Dimension dimension, CameraView view) {
    switch (view) {
    case CameraView::Isometric:
        return dimension == Dimension::Layered
                   ? "The XY grid forms diamonds. Moving toward negative Z brings objects up and closer."
                   : "View the XZ ground at an angle. All three axes share the same scale.";
    case CameraView::TopDown:
        return "Look straight down on the XZ ground, with +X to the right and +Z up.";
    default:
        return "Use the stored orbit angle. Right drag orbits and middle drag pans.";
    }
}
double orbitDistance(const Camera& c) {
    return std::hypot(double(c.position.x) - c.target.x, double(c.position.y) - c.target.y,
                      double(c.position.z) - c.target.z);
}
} // namespace

void Studio::setCameraView(CameraView view) {
    if (playing || simulating || writer || drag.mode || viewMoved || actionEdit.active || project.active ||
        spriteEdit.entity || (workspace == 2 && selection) || scene.dimension == Dimension::Flat ||
        !supportsView(scene.dimension, view))
        return;
    if (liveEdit)
        commit();
    auto& camera = workspace == 2 ? motion.camera : scene.camera;
    if (camera.view == view)
        return;

    Camera next = camera;
    next.view = view;
    const bool wasFree = activeView(scene.dimension, camera) == CameraView::Free;
    const double heightPerMeter = 2 * std::tan(camera.fov * std::numbers::pi / 360);
    const float height = float(std::clamp(orbitDistance(camera) * heightPerMeter, .01, 10000.));
    if (view != CameraView::Free) {
        if (wasFree)
            next.span = height;
    } else {
        // Leave the authored eye bit-exact for a round trip, including an orbit
        // outside the interactive zoom range. Only a changed span needs a dolly.
        const bool zoomed =
            !wasFree && std::abs(height - camera.span) > 4 * std::numeric_limits<float>::epsilon() * height;
        const bool vertical = !validCameraDirection(next);
        if (zoomed || vertical) {
            const auto orbit = vertical ? defaultCamera(scene.dimension) : camera;
            const double length = orbitDistance(orbit);
            const double distance = wasFree ? length : std::clamp(camera.span / heightPerMeter, .08, 3500.);
            Vec3 offset;
            for (int i = 0; i < 3; ++i)
                offset[i] = float((double(orbit.position[i]) - orbit.target[i]) * (distance / length));
            placeCamera(next, camera.target, offset, true);
        }
    }
    if (!validCameraDirection(next)) {
        status = "Reset the camera before changing its view";
        return;
    }
    camera = next;
    if (workspace == 2) {
        repaint = true;
        status = "Camera posed  •  Press K to store";
    } else
        commit("Camera view changed");
}

void Studio::cameraViewMenu(float available, bool shelf) {
    if (scene.dimension == Dimension::Flat)
        return;
    const auto& camera = workspace == 2 ? motion.camera : scene.camera;
    const auto current = activeView(scene.dimension, camera);
    const float height = shelf ? 32.f : 30.f;
    I::SetNextItemWidth(available);
    I::SetNextWindowSizeConstraints({180, 0}, {300, 280});
    I::PushStyleVar(ImGuiStyleVar_FramePadding, {7, (height - I::GetFontSize()) / 2});
    const bool open = I::BeginCombo("##cameraView", viewLabel(current));
    I::PopStyleVar();
    if (!open) {
        hint(viewHint(scene.dimension, current));
        return;
    }
    for (auto view : {CameraView::Free, CameraView::Isometric, CameraView::TopDown}) {
        if (!supportsView(scene.dimension, view))
            continue;
        const bool selected = current == view;
        if (I::MenuItem(viewLabel(view), nullptr, selected) && view != camera.view)
            setCameraView(view);
        if (selected)
            I::SetItemDefaultFocus();
        if (I::IsItemHovered() || (I::IsItemFocused() && I::GetIO().NavVisible))
            I::SetTooltip("%s", viewHint(scene.dimension, view));
    }
    I::EndCombo();
}

void Studio::resetCamera() {
    if (playing || simulating || writer || (workspace == 2 && selection))
        return;
    if (workspace == 2) {
        motion.camera = defaultCamera(scene.dimension);
        repaint = true;
    } else {
        scene.camera = defaultCamera(scene.dimension);
        commit("Camera reset");
    }
}

void Studio::cameraControls() {
    section("Camera");
    auto& c = workspace == 2 ? motion.camera : scene.camera;
    if (!usesOrthographic(scene.dimension, c)) {
        // Keep the camera and rendering rows in place while the lens is folded.
        constexpr float buttonWidth = 118;
        I::SameLine(I::GetCursorPosX() + width() - buttonWidth);
        I::PushFont(ui, 16);
        I::PushStyleVar(ImGuiStyleVar_FramePadding, {4, 0});
        const bool open = c.apertureMm > 0;
        if (button(open ? "    Lens   On###cameraLens" : "    Lens   Off###cameraLens", buttonWidth,
                   open || lensExpanded ? 1 : 3, 17))
            lensExpanded = !lensExpanded;
        I::PopStyleVar();
        I::PopFont();
        auto p = I::GetItemRectMin();
        p.x += 13;
        p.y += 8;
        auto* dl = I::GetWindowDrawList();
        if (lensExpanded)
            dl->AddTriangleFilled({p.x - 4, p.y - 2}, {p.x + 4, p.y - 2}, {p.x, p.y + 3}, ink(cream));
        else
            dl->AddTriangleFilled({p.x - 2, p.y - 4}, {p.x - 2, p.y + 4}, {p.x + 3, p.y}, ink(cream));
        hint("Adjust depth of field for PNG and movie exports. The editing viewport stays sharp.");
    }
    auto cameraEdit = [&](bool live) {
        if (workspace == 2)
            repaint |= live;
        else
            changed(live);
    };
    const auto flat = scene.dimension == Dimension::Flat;
    if (!flat) {
        const auto& style = I::GetStyle();
        const float padding = 2 * style.FramePadding.x + 2;
        const float fullWidth = std::max(112.f, I::CalcTextSize("Reset camera").x + padding);
        const float neededForView = I::CalcTextSize("Perspective").x + 30 + padding;
        const float available = width() - style.ItemSpacing.x;
        const bool compact = width() < 246 || available < fullWidth + neededForView;
        const float resetWidth = compact ? std::max(68.f, I::CalcTextSize("Reset").x + padding) : fullWidth;
        cameraViewMenu(available - resetWidth, false);
        I::SameLine();
        if (button(compact ? "Reset" : "Reset camera", -1, 3))
            resetCamera();
        hint("Reset the camera view, position, target and lens.");
    }
    const bool parallel = usesOrthographic(scene.dimension, c);
    auto& lens = parallel ? c.span : c.fov;
    const float before = lens;
    bool edited = parallel ? number(flat ? "View span" : "View span (m)", lens, .02f, .01f, 10000)
                           : number("Field of view", lens, .15f, 5, 145, "%.1f°");
    if (!std::isfinite(lens)) {
        lens = before;
        edited = false;
    }
    cameraEdit(edited);
    if (parallel)
        hint("Vertical height in meters. A smaller span zooms in.");

    if (activeView(scene.dimension, c) == CameraView::Free) {
        auto vector = [&](const char* title, Vec3& value) {
            const Vec3 saved = value;
            bool moved = vec(title, value, .025f, -1e6f, 1e6f);
            if (moved && (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z) ||
                          !validCameraDirection(c))) {
                value = saved;
                status = c.view == CameraView::Free ? "Position and Look at must differ on X or Z"
                                                    : "Position and Look at must differ";
                moved = false;
            }
            cameraEdit(moved);
        };
        vector("Position", c.position);
        vector("Look at", c.target);
    } else {
        // The fixed eye is derived. Translate the stored orbit with its target
        // so switching back to Perspective keeps the same viewing direction.
        Vec3 target = c.target;
        const Vec3 offset{c.position.x - c.target.x, c.position.y - c.target.y, c.position.z - c.target.z};
        auto next = c;
        const bool moved = vec("Look at", target, .025f, -1e6f, 1e6f) && placeCamera(next, target, offset) &&
                           validCameraDirection(next);
        if (moved)
            c = next;
        cameraEdit(moved);
        note("Right or middle drag pans. The wheel adjusts the view span.");
    }
    if (flat && button("Reset camera", -1, 3))
        resetCamera();
    if (!parallel && lensExpanded) {
        auto optical = [&](const char* name, float& value, float speed, float lo, float hi,
                           const char* format) {
            const float saved = value;
            bool moved = number(name, value, speed, lo, hi, format);
            if (!std::isfinite(value)) {
                value = saved;
                moved = false;
            }
            cameraEdit(moved);
        };
        optical("Aperture", c.apertureMm, .25f, float(minApertureMm), float(maxApertureMm),
                c.apertureMm > 0 && c.apertureMm < .01f ? "%.3g mm" : "%.2f mm");
        hint("Physical diameter. Larger openings blur more away from focus. Zero keeps every depth sharp.");
        optical("Focus", c.focusMeters, .01f, float(minFocusMeters), float(maxFocusMeters), "%.3f m");
        hint("Distance from the camera along its viewing axis to the sharp plane. Ctrl + click to type.");
        const double distance = orbitDistance(c);
        const float target = float(std::clamp(distance, minFocusMeters, maxFocusMeters));
        if (button("Focus on target", -1, 3) && c.focusMeters != target) {
            c.focusMeters = target;
            if (workspace == 2) {
                repaint = true;
                status = "Focus posed  •  Press K to store";
            } else
                commit("Camera focus set");
        }
        if (I::IsItemHovered())
            I::SetTooltip("Set focus once to %.3f m along the viewing axis.", target);
        if (distance < minFocusMeters || distance > maxFocusMeters)
            note("Target outside focus range. The button uses the nearest limit.");
        note(c.apertureMm > 0
                 ? "Depth of field appears in export previews and files. The viewport stays sharp."
                 : "Open the aperture above 0 mm to add depth of field to exports.");
    }
    if (!supportsView(scene.dimension, c.view))
        note(c.view == CameraView::TopDown ? "This pose keeps its top-down view for 3D."
                                           : "This pose keeps its isometric view for 2.5D or 3D.");
}
} // namespace meridian
