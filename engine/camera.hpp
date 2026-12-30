#pragma once
#include "engine/scene.hpp"
#include <string_view>

namespace meridian {
// Named views override the direction and projection at evaluation time.
// Switching back to Free recovers the authored orbit. Dimension changes
// never erase a view stored in a keyframe.
[[nodiscard]] bool supportsView(Dimension, CameraView) noexcept;
[[nodiscard]] bool validCameraDirection(const Camera&) noexcept;
[[nodiscard]] CameraView activeView(Dimension, const Camera&) noexcept;
[[nodiscard]] bool usesOrthographic(Dimension, const Camera&) noexcept;
[[nodiscard]] bool usesAperture(Dimension, const Camera&) noexcept;
// A camera track replaces the base camera even before its first key.
[[nodiscard]] bool hasAperture(const Scene&) noexcept;
[[nodiscard]] Vec3 fixedForward(Dimension, CameraView) noexcept;
[[nodiscard]] Vec3 fixedUp(Dimension, CameraView) noexcept;
// Shared reference axis for rendering, viewport gestures and face picking.
[[nodiscard]] Vec3 cameraUp(Dimension, const Camera&) noexcept;
[[nodiscard]] Camera effectiveCamera(Dimension, const Camera&) noexcept;
[[nodiscard]] CameraView parseView(std::string_view);
[[nodiscard]] std::string_view viewName(CameraView);
// An explicit command-line override affects the whole shot. Retain implicit
// cuts when converting adjacent keys to the same view.
void overrideView(Scene&, CameraView);
} // namespace meridian
