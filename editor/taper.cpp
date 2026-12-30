#include "editor/controls.hpp"
#include "engine/box.hpp"
#include "engine/camera.hpp"
#include <DirectXMath.h>
#include <array>

namespace meridian {
using namespace controls;
using namespace DirectX;
namespace {
constexpr const char* faceLabels[] = {"-X", "+X", "-Y", "+Y", "-Z", "+Z"};

XMVECTOR vectorOf(Vec3 p) {
    return XMVectorSet(p.x, p.y, p.z, 0);
}
Vec3 coordinates(FXMVECTOR p) {
    return {XMVectorGetX(p), XMVectorGetY(p), XMVectorGetZ(p)};
}
XMMATRIX orientation(Vec3 degrees) {
    return XMMatrixRotationRollPitchYaw(XMConvertToRadians(degrees.x), XMConvertToRadians(degrees.y),
                                        XMConvertToRadians(degrees.z));
}
} // namespace

Entity* Studio::taperBox() {
    if (workspace != 0 || scene.dimension != Dimension::Space || simulating || playing || writer ||
        fieldSelection || !selection || chosen.size() != 1 || !chosen.contains(selection))
        return nullptr;
    auto* box = taperEdit.index < scene.entities.size() && scene.entities[taperEdit.index].id == selection
                    ? &scene.entities[taperEdit.index]
                    : find(scene, selection);
    if (!box || box->shape != Shape::Box || box->locked || !box->enabled || lightOnly(*box))
        return nullptr;
    return box;
}

bool Studio::beginTaper() {
    auto* box = taperBox();
    if (!box || drag.mode || viewMoved || liveEdit)
        return false;
    if (taperEdit.entity != box->id || taperEdit.original != box->taper) {
        cancelTaper();
        taperEdit.entity = box->id;
        taperEdit.index = size_t(box - scene.entities.data());
        taperEdit.original = taperEdit.draft = box->taper;
    }
    wideView = false;
    taperEdit.reveal = true;
    return true;
}

void Studio::cancelTaper() {
    if (taperEdit.entity) {
        taperEdit = {};
        firstPick = {};
        repaint = true;
    }
}

const BoxTaper* Studio::previewTaper() {
    if (!taperEdit.entity)
        return nullptr;
    auto* box = taperBox();
    if (!box || box->id != taperEdit.entity || box->taper != taperEdit.original ||
        !validBoxTaper(taperEdit.draft)) {
        cancelTaper();
        return nullptr;
    }
    return &taperEdit.draft;
}

bool Studio::applyTaper() {
    if (drag.mode || viewMoved || liveEdit || !previewTaper())
        return false;
    auto* box = taperBox();
    const bool changed = box->taper != taperEdit.draft;
    box->taper = taperEdit.draft;
    cancelTaper();
    if (changed)
        commit(box->taper == BoxTaper{} ? "Face taper reset" : "Face taper applied");
    return true;
}

void Studio::taperControls(Entity& box) {
    if (box.shape != Shape::Box || scene.dimension != Dimension::Space)
        return;
    const bool active = taperEdit.entity == box.id;
    I::SetNextItemOpen(active, ImGuiCond_Always);
    I::BeginDisabled(!box.enabled || drag.mode || viewMoved);
    const bool open = I::CollapsingHeader("Face taper");
    const float heading = I::GetItemRectMin().y;
    hint(box.enabled ? "Scale one local face while keeping the opposite face fixed."
                     : "Show this box in the hierarchy to edit a face.");
    if (!open && active)
        cancelTaper();
    if (open && (active || beginTaper())) {
        I::PushID("Taper");
        auto& draft = taperEdit.draft;
        I::AlignTextToFramePadding();
        txt(muted, "Local face");
        I::SameLine();
        const float pickWidth = I::CalcTextSize("Pick face").x + 18;
        const float gap = I::GetStyle().ItemSpacing.x;
        if (choice("##face", draft.face, faceLabels, width() - gap - pickWidth)) {
            taperEdit.picking = false;
            repaint = true;
        }
        I::SameLine();
        if (button(taperEdit.picking ? "Picking###pick" : "Pick face###pick", pickWidth,
                   taperEdit.picking ? 1 : 3)) {
            firstPick = {};
            taperEdit.picking = !taperEdit.picking;
            taperEdit.hover.reset();
            taperEdit.pixel = {-1, -1};
        }
        hint("Choose a visible face of this box in the viewport. Esc stops picking.");
        float percent = draft.scale * 100;
        if (number("Face scale", percent, .25f, minimumBoxScale * 100, 100, "%.1f %%") &&
            std::isfinite(percent)) {
            draft.scale = std::clamp(percent / 100, minimumBoxScale, 1.f);
            repaint = true;
        }
        hint("5 to 100 percent of the original face. Ctrl + click to type.");
        const float third = std::floor((width() - 2 * gap) / 3);
        I::BeginDisabled(draft == BoxTaper{});
        if (button("Reset", third, 3)) {
            draft = {};
            taperEdit.picking = false;
            repaint = true;
        }
        I::EndDisabled();
        I::SameLine();
        const bool cancel = button("Cancel", third, 3);
        I::SameLine();
        const bool changed = draft != taperEdit.original;
        I::BeginDisabled(!changed);
        const bool apply = button("Apply", -1, changed ? 2 : 3);
        I::EndDisabled();
        note("Preview only. Apply before saving or exporting.");
        if (box.body != Body::None)
            note("The physics collider stays unchanged.");
        if (taperEdit.reveal) {
            const float top = I::GetWindowPos().y;
            if (I::GetCursorScreenPos().y > top + I::GetWindowHeight() - 12 || heading < top + 8)
                I::SetScrollHereY(.75f);
            taperEdit.reveal = false;
        }
        I::PopID();
        if (cancel)
            cancelTaper();
        else if (apply)
            applyTaper();
    }
    I::EndDisabled();
}

std::optional<BoxFace> Studio::taperHit(float u, float v) {
    if (!(u >= 0 && u < 1 && v >= 0 && v < 1) || !viewportError.empty() || !previewTaper())
        return {};
    const auto stats = renderer.stats();
    if (stats.width < 1 || stats.height < 1 || renderer.pick(scene, u, v) != taperEdit.entity)
        return {};

    // Use the center of the ID texel, even at fractional display density or render scale.
    const auto cam = effectiveCamera(scene.dimension, scene.camera);
    const auto view = activeView(scene.dimension, scene.camera);
    const bool fixed = view != CameraView::Free;
    const auto eye = vectorOf(cam.position);
    const auto forward = fixed ? vectorOf(fixedForward(scene.dimension, view))
                               : XMVector3Normalize(vectorOf(cam.target) - eye);
    const auto vertical = fixed                                     ? vectorOf(fixedUp(scene.dimension, view))
                          : std::abs(XMVectorGetY(forward)) > .999f ? XMVectorSet(0, 0, 1, 0)
                                                                    : XMVectorSet(0, 1, 0, 0);
    const auto right = XMVector3Normalize(XMVector3Cross(vertical, forward));
    const auto up = XMVector3Cross(forward, right);
    const float span = fixed ? std::max(.001f, cam.span) : 2 * std::tan(.5f * XMConvertToRadians(cam.fov));
    const float aspect = float(viewWidth) / std::max(1, viewHeight);
    const float x = (std::floor(u * stats.width) + .5f) / stats.width - .5f;
    const float y = .5f - (std::floor(v * stats.height) + .5f) / stats.height;
    const auto offset = (right * (x * aspect) + up * y) * span;
    const auto direction = fixed ? forward : forward + offset;
    const auto& box = *taperBox();
    auto origin = eye - vectorOf(box.position);
    if (fixed)
        origin += offset;
    // A clipped front face cannot be picked. Start at the same near plane as the renderer.
    origin += direction * .025f;
    const auto inverse = XMMatrixTranspose(orientation(box.rotation));
    const auto size = XMVectorSetW(vectorOf(box.size), 1);
    auto local = [&](FXMVECTOR ray) { return coordinates(XMVector3TransformNormal(ray, inverse) / size); };
    return boxFaceHit(taperEdit.draft, local(origin), local(direction));
}

std::optional<std::array<Vec3, 4>> Studio::taperPointer(float u, float v, bool hover) {
    auto& edit = taperEdit;
    const auto& io = I::GetIO();
    if (!hover || viewMoved || io.AppFocusLost || io.MouseDown[1] || io.MouseDown[2]) {
        edit.hover.reset();
        edit.pixel = {-1, -1};
        return {};
    }
    // Only a new texel or a fresh draw needs a GPU readback.
    const auto stats = renderer.stats();
    const ImVec2 pixel{std::floor(u * stats.width), std::floor(v * stats.height)};
    if (pixel.x != edit.pixel.x || pixel.y != edit.pixel.y) {
        edit.hover = taperHit(u, v);
        edit.pixel = pixel;
    }
    if (!edit.picking)
        return {};
    const auto mouse = io.MousePos;
    I::SetMouseCursor(ImGuiMouseCursor_None);
    auto* dl = I::GetWindowDrawList();
    const auto tint = edit.hover ? gold : cream;
    auto stroke = [&](float dx, float dy) {
        const ImVec2 a{mouse.x + 3 * dx, mouse.y + 3 * dy};
        const ImVec2 b{mouse.x + 11 * dx, mouse.y + 11 * dy};
        dl->AddLine(a, b, ink(bg), 3.5f);
        dl->AddLine(a, b, ink(tint), 1.5f);
    };
    stroke(1, 0);
    stroke(-1, 0);
    stroke(0, 1);
    stroke(0, -1);
    if (!edit.hover)
        return {};
    const auto face = *edit.hover;
    if (I::IsMouseClicked(0)) {
        edit.draft.face = face;
        edit.picking = false;
        edit.hover.reset();
        firstPick = {};
        repaint = true;
        return {};
    }
    const auto* box = taperBox();
    if (!box)
        return {};
    auto corners = boxFaceCorners(edit.draft, face);
    const auto rotation = orientation(box->rotation);
    for (auto& point : corners) {
        const auto local = vectorOf(point) * vectorOf(box->size);
        point = coordinates(XMVector3TransformNormal(local, rotation) + vectorOf(box->position));
    }
    return corners;
}
} // namespace meridian
