// Independent editor regression. Drive the actual tools and compare their effect on
// each world-space basis vector, allowing equivalent Euler representations.
#include "editor/studio.hpp"
#include "imgui_impl_dx11.h"
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace meridian {
namespace {
int checks = 0;
const char* phase = "Startup";
const char* operation = "Setup";
void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
    ++checks;
}

// The three editable X values have mean 1 and bounds midpoint 2. Omitting
// the hidden second object would give the wrong Y and Z averages as well.
constexpr Vec3 center{1, 0, 0};
Scene fixture(Dimension dimension, CameraView view) {
    Scene s;
    s.dimension = dimension;
    s.style = Style::Clean;
    s.environment.shadows = false;
    s.camera.position = {1, 0, -20};
    s.camera.target = center;
    s.camera.span = 20;
    s.camera.fov = 53.130102f;
    s.camera.view = view;
    auto add = [&](uint32_t id, Vec3 p, Vec3 r, Vec3 size) -> Entity& {
        auto& e = s.entities.emplace_back();
        e.id = id;
        e.name = "Sample " + std::to_string(id);
        e.position = p;
        e.rotation = r;
        e.size = size;
        e.keys.push_back({.5f, {2, 3, 4}, r, size});
        return e;
    };
    add(71, {-4, -2, 1}, {0, 0, 385}, {1, 2, .5f});
    add(9, {-1, 3, 2}, {13, -27, 41}, {.5f, 1, 2}).enabled = false;
    add(28, {8, -1, -3}, {-34, 19, -71}, {2, .25f, 3});
    add(4, {7, 5, 1}, {4, 5, 6}, {1, 1, 1}).name = "Outside filter";
    add(83, {90, 10, 12}, {15, 20, 25}, {3, 4, 5}).locked = true;
    return s;
}

using Triple = std::array<double, 3>;
Triple rotate(Triple v, int axis, double degrees) {
    const double a = degrees * std::numbers::pi / 180;
    const int i = (axis + 1) % 3, j = (axis + 2) % 3;
    const auto x = v[i], y = v[j];
    v[i] = x * std::cos(a) - y * std::sin(a);
    v[j] = x * std::sin(a) + y * std::cos(a);
    return v;
}
Triple basis(Vec3 angles, int index) {
    Triple v{};
    v[index] = 1;
    return rotate(rotate(rotate(v, 2, angles.z), 0, angles.x), 1, angles.y);
}
bool nearPoint(Vec3 p, Vec3 q) {
    return std::hypot(p.x - q.x, p.y - q.y, p.z - q.z) < .0001;
}
void verify(const Scene& before, Scene after, bool individual, int turnAxis, Vec3 scale, Vec3 move) {
    for (int i = 0; i < 3; ++i) {
        const auto& a = before.entities.at(i);
        auto& b = after.entities.at(i);
        Vec3 expected = a.position, size = a.size;
        for (int j = 0; j < 3; ++j) {
            size[j] *= scale[j];
            if (!individual)
                expected[j] = center[j] + (expected[j] - center[j]) * scale[j];
            expected[j] += move[j];
        }
        if (turnAxis >= 0) {
            if (!individual) {
                // A positive quarter turn exchanges the two transverse offsets.
                int u = (turnAxis + 1) % 3, v = (turnAxis + 2) % 3;
                expected[u] = center[u] - (a.position[v] - center[v]);
                expected[v] = center[v] + (a.position[u] - center[u]);
            }
            for (int j = 0; j < 3; ++j) {
                const auto got = basis(b.rotation, j), want = rotate(basis(a.rotation, j), turnAxis, 90);
                expect(std::hypot(got[0] - want[0], got[1] - want[1], got[2] - want[2]) < .00002,
                       "A world quarter turn must rotate every local basis vector correctly");
            }
        } else
            expect(b.rotation == a.rotation, "Move and scale preserve the authored angles");
        expect(individual ? b.position == expected : nearPoint(b.position, expected),
               "Each origin follows the selected pivot and translation policy");
        expect(b.size == size, "Only the requested local size components may change");
        b.position = a.position;
        b.rotation = a.rotation;
        b.size = a.size;
    }
    expect(serializeScene(after) == serializeScene(before),
           "Preserve the locked active object, unselected object, visibility, tracks and camera");
}
} // namespace

// Each editor QA executable owns a separate StudioChecks fixture.
struct StudioChecks {
    Studio app;
    ImGuiIO& io = ImGui::GetIO();
    // The editable mean is the camera target at the exact center of a maximized
    // 960 by 600 logical viewport, independent of projection and display scale.
    static constexpr int cx = 480, cy = 300;
    void frame() {
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        app.frame(io.DeltaTime);
        ImGui::Render();
        if (!app.error.empty() || !app.viewportError.empty() || !app.renderer.warning().empty())
            throw std::runtime_error(app.error + app.viewportError + app.renderer.warning());
    }
    void key(ImGuiKey key, bool ctrl = false) {
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            frame();
        }
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();
        }
    }
    void pointer(int dx, int dy) {
        io.AddMousePosEvent(float(cx + dx), float(cy + dy));
        frame();
    }
    void press(bool down) {
        io.AddMouseButtonEvent(0, down);
        frame();
    }
    bool popup() {
        return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    }
    bool selected() const {
        return app.selection == 83 && app.chosen.size() == 4 && app.chosen.contains(71) &&
               app.chosen.contains(9) && app.chosen.contains(28) && app.chosen.contains(83);
    }
    void load(const Scene& scene, float density = 1) {
        operation = "Selection";
        io.DisplaySize = {2.f * cx, 2.f * cy};
        io.DisplayFramebufferScale = {density, density};
        const auto preference = app.individualOrigins;
        app.loaded(scene, {});
        expect(app.individualOrigins == preference, "Loading another scene preserves the editor pivot");
        app.filter = "Sample";
        frame();
        if (!app.wideView)
            key(ImGuiKey_F11);
        if (!app.snap)
            key(ImGuiKey_X);
        key(ImGuiKey_G);
        key(ImGuiKey_A, true);
        expect(app.wideView && app.snap && !app.grid && selected() && !app.dirty &&
                   app.viewWidth == io.DisplaySize.x * density &&
                   app.viewHeight == io.DisplaySize.y * density,
               "Ctrl+A selects all matching objects, including the hidden member and active lock");
    }
    void palette(bool individual, bool available = true) {
        operation = "Command palette";
        const auto source = serializeScene(app.scene);
        const auto revision = app.revision;
        const auto past = app.history.size(), future = app.future.size();
        const bool dirty = app.dirty, prior = app.individualOrigins;
        key(ImGuiKey_P, true);
        frame();
        expect(popup(), "Ctrl+P opens the command palette");
        io.AddInputCharactersUTF8(individual ? "individual origins" : "selection center");
        frame();
        key(ImGuiKey_Enter);
        frame();
        if (!available) {
            expect(popup() && app.individualOrigins == prior, "Cinematic excludes the pivot commands");
            key(ImGuiKey_Escape);
            frame();
        }
        expect(!popup() && app.individualOrigins == (available ? individual : prior),
               "The requested pivot is an editor preference");
        expect(app.revision == revision && app.history.size() == past && app.future.size() == future &&
                   app.dirty == dirty && serializeScene(app.scene) == source,
               "Changing pivot cannot rewrite a document or discard a redo branch");
    }
    void start(ImGuiKey tool, int x, int y, int mode, int axis) {
        key(tool);
        pointer(x, y);
        press(true);
        expect(app.drag.mode == mode && app.drag.axis == axis && selected(),
               "The intended gizmo starts the selected group gesture");
        expect(app.drag.pivot == center && app.drag.targets.size() == 3 &&
                   app.drag.individualOrigins == app.individualOrigins,
               "Both modes use the editable mean and capture the pivot policy on press");
    }
    void finish(bool individual, int axis, Vec3 scale, Vec3 move = {}) {
        const auto original = app.base;
        const auto revision = app.revision;
        expect(app.drag.changed && app.history.empty() && app.dirty, "A live edit has no undo record yet");
        press(false);
        frame();
        expect(!app.drag.mode && app.history.size() == 1 && app.future.empty() && app.revision != revision &&
                   app.individualOrigins == individual && selected(),
               "Release creates one undo record for the whole group");
        verify(original, app.scene, individual, axis, scale, move);
        const auto changed = serializeScene(app.scene);
        const auto changedRevision = app.revision;
        key(ImGuiKey_Z, true);
        expect(!app.dirty && app.history.empty() && app.future.size() == 1 && app.revision == revision &&
                   app.individualOrigins == individual && selected() &&
                   serializeScene(app.scene) == serializeScene(original),
               "Ctrl+Z restores every member, including the hidden member, in one step");
        key(ImGuiKey_Y, true);
        expect(app.dirty && app.history.size() == 1 && app.future.empty() &&
                   app.revision == changedRevision && app.individualOrigins == individual && selected() &&
                   serializeScene(app.scene) == changed,
               "Ctrl+Y restores the committed geometry and preserves the active selection");
        key(ImGuiKey_Z, true);
    }
    void rotateGroup(bool individual) {
        operation = individual ? "Rotate individually" : "Rotate about mean";
        const auto dim = app.scene.dimension;
        const auto view = app.scene.camera.view;
        int axis = dim == Dimension::Space ? 1 : 2;
        if (dim == Dimension::Flat) {
            start(ImGuiKey_E, 62, 0, 2, 2);
            pointer(44, -44);
            pointer(0, -62);
        } else if (view == CameraView::TopDown) {
            start(ImGuiKey_E, 0, -62, 2, 1);
            pointer(44, -44);
            pointer(62, 0);
        } else if (view == CameraView::Isometric && dim == Dimension::Layered) {
            // On XY, (X-Y)/sqrt(2) is screen right and (X+Y)/sqrt(2)
            // projects vertically with a 1/sqrt(3) foreshortening.
            start(ImGuiKey_E, 62, 0, 2, 2);
            pointer(0, -36);
        } else if (view == CameraView::Isometric) {
            // X ring, from (Y+Z)/sqrt(2) to (Z-Y)/sqrt(2).
            axis = 0;
            start(ImGuiKey_E, 31, -54, 2, 0);
            pointer(31, 18);
        } else {
            start(ImGuiKey_E, 0, 0, 2, -1);
            pointer(129, 0); // 90.3 degrees, snapped to 90.
        }
        finish(individual, axis, {1, 1, 1});
    }
    void scaleGroup(bool individual, bool axisOnly) {
        operation = individual ? "Scale individually" : "Scale about mean";
        int x = axisOnly ? 70 : 0;
        start(ImGuiKey_R, x, 0, 3, axisOnly ? 0 : -1);
        pointer(x + 35, 0);
        pointer(x + 69, 0); // exp(0.69) rounds to 2 with a 0.1 step.
        const bool flat = app.scene.dimension == Dimension::Flat;
        finish(individual, -1, {2, axisOnly ? 1.f : 2.f, flat || axisOnly ? 1.f : 2.f});
    }
    void gestures(Dimension dim, CameraView view) {
        load(fixture(dim, view), view == CameraView::Isometric ? 1.5f : 1.f);
        for (bool individual : {false, true}) {
            palette(individual);
            rotateGroup(individual);
            scaleGroup(individual, false);
            if (dim == Dimension::Flat || view == CameraView::TopDown)
                scaleGroup(individual, true);
            operation = "Move with either pivot";
            start(ImGuiKey_W, 0, 0, 1, -1);
            pointer(30, -30);
            // At 30 px/m, an orthogonal view moves by one metre along each
            // screen axis. Invert the isometric projection and snap to 0.25 m.
            Vec3 move = {1, 1, 0};
            if (view == CameraView::TopDown)
                move = {1, 0, 1};
            if (view == CameraView::Isometric)
                move = dim == Dimension::Space ? Vec3{-.5f, 0, 2} : Vec3{2, .5f, 0};
            finish(individual, -1, {1, 1, 1}, move);
        }
    }
    void cancellation() {
        phase = "Rollback";
        auto s = fixture(Dimension::Flat, CameraView::Free);
        load(s);
        palette(true);
        operation = "Escape while dirty";
        start(ImGuiKey_R, 0, 0, 3, -1);
        pointer(69, 0);
        press(false);
        const auto dirtyScene = serializeScene(app.scene);
        const auto revision = app.revision;
        start(ImGuiKey_E, 62, 0, 2, 2);
        pointer(0, -62);
        expect(app.drag.changed && serializeScene(app.scene) != dirtyScene, "Preview a second edit");
        key(ImGuiKey_P, true);
        expect(!popup() && app.drag.mode == 2, "Ctrl+P cannot interrupt an active drag");
        key(ImGuiKey_Escape);
        press(false);
        expect(!app.drag.mode && app.dirty && app.revision == revision && app.history.size() == 1 &&
                   selected() && app.wideView && serializeScene(app.scene) == dirtyScene,
               "Escape restores the dirty document and keeps the previous committed edit");
        key(ImGuiKey_Z, true);
        palette(false);
        operation = "Focus loss";
        start(ImGuiKey_R, 0, 0, 3, -1);
        pointer(69, 0);
        expect(app.drag.changed && app.dirty, "Focus loss scenario has a live scale");
        io.AddFocusEvent(false);
        frame();
        io.AddFocusEvent(true);
        frame();
        press(false);
        expect(!app.drag.mode && !app.dirty && app.future.size() == 1 && app.history.empty() && selected() &&
                   serializeScene(app.scene) == serializeScene(s),
               "Losing focus cancels the edit and keeps the redo branch");
        operation = "Return to drag origin";
        start(ImGuiKey_R, 0, 0, 3, -1);
        pointer(69, 0);
        pointer(0, 0);
        press(false);
        expect(!app.dirty && app.history.empty() && app.future.size() == 1 &&
                   serializeScene(app.scene) == serializeScene(s),
               "Returning to the same scale makes no edit");
        key(ImGuiKey_Y, true);
        expect(!app.individualOrigins && app.revision == revision && serializeScene(app.scene) == dirtyScene,
               "Redo uses stored individual geometry even after selecting the center pivot");
    }
    void availability() {
        phase = "Permissions";
        auto s = fixture(Dimension::Flat, CameraView::Free);
        load(s);
        app.switchWorkspace(1);
        frame();
        palette(true);
        scaleGroup(true, false);
        app.switchWorkspace(2);
        frame();
        palette(false, false);
        for (auto& e : s.entities)
            e.locked = true;
        load(s);
        operation = "Locked selection";
        key(ImGuiKey_E);
        pointer(-150, 60); // Center of the first visible object.
        expect(app.renderer.pick(app.scene, 330.f / 960, 360.f / 600) == 71 &&
                   !app.renderer.pick(app.scene, 420.f / 960, 210.f / 600),
               "The locked object is pickable and the hidden selected member has no pick target");
        press(true);
        pointer(-120, 45);
        expect(!app.drag.mode && selected(), "An entirely locked selection cannot start a gesture");
        press(false);
        expect(!app.dirty && app.history.empty() && serializeScene(app.scene) == serializeScene(s),
               "An attempted drag on locked geometry is read-only");
    }
    void run(ID3D11Device* device, ID3D11DeviceContext* context) {
        app.init(nullptr, device, context);
        io.IniFilename = io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DeltaTime = 1.f / 60;
        expect(!app.individualOrigins, "Selection center is the default");
        phase = "2D";
        gestures(Dimension::Flat, CameraView::Free);
        phase = "2.5D isometric";
        gestures(Dimension::Layered, CameraView::Isometric);
        phase = "3D perspective";
        gestures(Dimension::Space, CameraView::Free);
        phase = "3D isometric";
        gestures(Dimension::Space, CameraView::Isometric);
        phase = "3D top-down";
        gestures(Dimension::Space, CameraView::TopDown);
        cancellation();
        availability();
    }
};
} // namespace meridian

int main() {
    using Microsoft::WRL::ComPtr;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                 &device, nullptr, &context))) {
        CoUninitialize();
        return 2;
    }
    int result = 0;
    ImGui::CreateContext();
    ImGui_ImplDX11_Init(device.Get(), context.Get());
    try {
        meridian::StudioChecks{}.run(device.Get(), context.Get());
        std::cout << meridian::checks << " independent pivot editor checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << meridian::phase << " / " << meridian::operation << " pivot check "
                  << meridian::checks + 1 << " failed. " << e.what() << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
