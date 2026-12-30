#include "engine/camera.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>

namespace meridian {
bool validCameraDirection(const Camera& c) noexcept {
    const float horizontal = std::hypot(c.position.x - c.target.x, c.position.z - c.target.z);
    const float dy = c.position.y - c.target.y;
    const float distance = c.view == CameraView::Free ? horizontal : std::hypot(horizontal, dy);
    return std::isfinite(dy) && std::isfinite(distance) && distance > .0001f;
}

bool supportsView(Dimension dim, CameraView view) noexcept {
    switch (view) {
    case CameraView::Free:
        return true;
    case CameraView::Isometric:
        return dim == Dimension::Layered || dim == Dimension::Space;
    case CameraView::TopDown:
        return dim == Dimension::Space;
    }
    return false;
}

CameraView activeView(Dimension dim, const Camera& cam) noexcept {
    return supportsView(dim, cam.view) ? cam.view : CameraView::Free;
}

bool usesOrthographic(Dimension dim, const Camera& cam) noexcept {
    return dim == Dimension::Flat || activeView(dim, cam) != CameraView::Free;
}

bool usesAperture(Dimension dim, const Camera& cam) noexcept {
    return cam.apertureMm > 0 && !usesOrthographic(dim, cam);
}

bool hasAperture(const Scene& scene) noexcept {
    if (scene.keys.empty())
        return usesAperture(scene.dimension, scene.camera);
    for (const auto& key : scene.keys)
        if (usesAperture(scene.dimension, key.camera))
            return true;
    return false;
}

Vec3 fixedForward(Dimension dim, CameraView view) noexcept {
    if (view == CameraView::TopDown)
        return {0, -1, 0};
    if (view == CameraView::Isometric) {
        constexpr float axis = .57735026918962576451f; // 1 / sqrt(3)
        if (dim == Dimension::Layered)
            return {axis, axis, axis};
        return {-axis, -axis, axis};
    }
    return {};
}

Vec3 fixedUp(Dimension dim, CameraView view) noexcept {
    // Reference up for a left-handed view basis. In 2.5D the editable
    // ground plane is XY. In 3D it is XZ.
    // Sprites face -Z. A foreground layer rises above its XY footprint.
    if (dim == Dimension::Layered && view == CameraView::Isometric)
        return {0, 0, -1};
    if (view == CameraView::TopDown)
        return {0, 0, 1};
    return {0, 1, 0};
}

Vec3 cameraUp(Dimension dim, const Camera& c) noexcept {
    const auto view = activeView(dim, c);
    // Free cameras always have a horizontal component, however steep the
    // pitch. Changing axes near the pole would suddenly roll the image.
    // An incompatible named view can retain an orbit with too little
    // horizontal offset for Free. Keep its +Z reference in that case.
    if (view == CameraView::Free && c.view != CameraView::Free) {
        auto orbit = c;
        orbit.view = CameraView::Free;
        if (!validCameraDirection(orbit))
            return {0, 0, 1};
    }
    return fixedUp(dim, view);
}

Camera effectiveCamera(Dimension dim, const Camera& camera) noexcept {
    Camera result = camera;
    const auto view = activeView(dim, camera);
    if (view == CameraView::Free)
        return result;
    const auto& p = camera.position;
    const auto& t = camera.target;
    const double distance = std::hypot(double(p.x) - t.x, double(p.y) - t.y, double(p.z) - t.z);
    const auto direction = fixedForward(dim, view);
    for (int i = 0; i < 3; ++i)
        result.position[i] = float(t[i] - distance * direction[i]);
    // At large coordinates the offset can fall below a float ULP on the
    // new axis. Never return a coincident eye for a valid stored camera.
    if (result.position == t && distance > 0) {
        constexpr float infinity = std::numeric_limits<float>::infinity();
        for (int i = 0; i < 3; ++i)
            if (direction[i] != 0)
                result.position[i] = std::nextafter(t[i], -std::copysign(infinity, direction[i]));
    }
    return result;
}

std::string_view viewName(CameraView view) {
    switch (view) {
    case CameraView::Free:
        return "free";
    case CameraView::Isometric:
        return "isometric";
    case CameraView::TopDown:
        return "topDown";
    }
    throw std::runtime_error("Invalid camera view");
}

CameraView parseView(std::string_view name) {
    for (auto view : {CameraView::Free, CameraView::Isometric, CameraView::TopDown})
        if (viewName(view) == name)
            return view;
    throw std::runtime_error("Choose free, isometric or topDown for the camera view");
}

void overrideView(Scene& scene, CameraView view) {
    if (!supportsView(scene.dimension, view))
        throw std::runtime_error(
            "That view is unavailable in this dimension. Isometric needs 2.5D or 3D. Top-down needs 3D.");
    if (view == CameraView::Free) {
        auto check = [](Camera c) {
            c.view = CameraView::Free;
            if (!validCameraDirection(c))
                throw std::runtime_error("The stored camera looks straight up or down. Offset its eye on X "
                                         "or Z before selecting free.");
        };
        check(scene.camera);
        for (const auto& key : scene.keys)
            check(key.camera);
    }
    scene.camera.view = view;
    CameraView previous{};
    bool first = true;
    for (auto& key : scene.keys) {
        if (!first && previous != key.camera.view)
            key.cut = true;
        previous = key.camera.view;
        first = false;
        key.camera.view = view;
    }
}
} // namespace meridian
