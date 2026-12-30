// Editor camera QA. Project points analytically instead of calling the production camera helpers.
#include "editor/studio.hpp"
#include "imgui_impl_dx11.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <wrl/client.h>

namespace meridian {
namespace {
int checks = 0;
const char* phase = "Startup";
void expect(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
    ++checks;
}
using View = CameraView;
Vec3 add(Vec3 a, Vec3 b, float scale = 1) {
    for (int i = 0; i < 3; ++i)
        a[i] += scale * b[i];
    return a;
}
float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
bool nearPoint(Vec3 a, Vec3 b, float eps = .0001f) {
    auto d = add(a, b, -1);
    return dot(d, d) <= eps * eps;
}
struct Axes {
    Vec3 right, up, forward;
};
Axes axes(View mode) {
    if (mode == View::TopDown)
        return {{1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
    const float x = 1 / std::sqrt(2.f), y = 1 / std::sqrt(6.f), z = 1 / std::sqrt(3.f);
    return {{x, 0, x}, {-y, 2 * y, y}, {-z, -z, z}};
}
// Invert the two signed screen components on the ground, in metres.
// In 3D these are (X+Z)/sqrt(2) and (Z-X)/sqrt(6). In 2.5D they
// are (X-Y)/sqrt(2) and (X+Y)/sqrt(6). The height component stays zero.
Vec3 ground(View mode, Dimension dimension, float right, float up) {
    if (mode == View::TopDown)
        return {right, 0, up};
    const float a = right / std::sqrt(2.f), b = up * std::sqrt(1.5f);
    return dimension == Dimension::Space ? Vec3{a - b, 0, a + b} : Vec3{a + b, b - a, 0};
}
Scene fixture(View mode) {
    Scene scene;
    scene.dimension = Dimension::Space;
    scene.style = Style::Realistic;
    scene.environment.shadows = false;
    scene.environment.background = {};
    scene.physics.gravity = {};
    scene.physics.damping = 0;
    scene.physics.hz = 120;
    auto& c = scene.camera;
    c.target = {1, -2, 3};
    c.position = add(c.target, {6, 0, -8});
    c.fov = 53.130102f; // At distance 10, a 10 m vertical field at the target.
    c.span = 10;
    c.view = mode;
    const auto [right, up, forward] = axes(mode);
    auto marker = [&](uint32_t id, Vec3 center, Shape shape, Vec3 color) {
        auto& e = scene.entities.emplace_back();
        e.id = id;
        e.name = "Sample " + std::to_string(id);
        e.shape = shape;
        e.position = center;
        e.color = color;
        e.mask = 0;
    };
    // The blue box is submitted last on this ray. It must remain behind the red one.
    marker(1, add(c.target, forward, -2), Shape::Box, {1, .01f, .01f});
    marker(2, add(c.target, forward, 2), Shape::Box, {.01f, .01f, 1});
    marker(3, add(c.target, {2.7f, 0, 0}), Shape::Sphere, {.15f, 1, .3f});
    marker(4, add(c.target, {0, 0, 2.7f}), Shape::Sphere, {1, .8f, .1f});
    const auto left = add(c.target, right, -2.5f);
    marker(5, add(add(left, up, 1.5f), forward, -3.5f), Shape::Sphere, {1, 1, 1});
    marker(6, add(add(left, up, -1.5f), forward, 3.5f), Shape::Sphere, {1, 1, 1});
    if (mode == View::Isometric)
        marker(7, add(c.target, {0, 2.7f, 0}), Shape::Sphere, {.8f, .3f, 1});
    return scene;
}
} // namespace

// This executable has its own StudioChecks fixture and no other editor test source.
struct StudioChecks {
    Studio app;
    ImGuiIO& io = ImGui::GetIO();
    void frame() {
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        app.frame(io.DeltaTime);
        ImGui::Render();
        if (!app.error.empty() || !app.viewportError.empty() || !app.renderer.warning().empty())
            throw std::runtime_error(app.error + app.viewportError + app.renderer.warning());
    }
    void key(ImGuiKey k, bool ctrl = false) {
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            frame();
        }
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        frame();
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();
        }
    }
    void command(const char* query) {
        key(ImGuiKey_P, true);
        frame();
        io.AddInputCharactersUTF8(query);
        frame();
        key(ImGuiKey_Enter);
        frame();
        frame();
    }
    void mouse(ImVec2 p) {
        io.AddMousePosEvent(std::round(p.x), std::round(p.y));
        frame();
    }
    void button(int index, bool down) {
        io.AddMouseButtonEvent(index, down);
        frame();
    }
    void click(ImVec2 p) {
        mouse(p);
        button(0, true);
        button(0, false);
        frame();
    }
    void load(const Scene& scene, bool wide = false) {
        if (app.wideView)
            key(ImGuiKey_F11);
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        app.loaded(scene, {});
        frame();
        if (app.grid)
            key(ImGuiKey_G);
        if (wide)
            key(ImGuiKey_F11);
        frame();
        expect(app.wideView == wide && !app.grid && !app.dirty, "Initialize a clean viewport");
    }
    // Scene-space probes use a maximized viewport and logical display units.
    ImVec2 point(Vec3 position) const {
        const auto& c = app.scene.camera;
        const auto basis = axes(c.view);
        const auto d = add(position, c.target, -1);
        const float scale = io.DisplaySize.y / c.span;
        return {.5f * io.DisplaySize.x + dot(basis.right, d) * scale,
                .5f * io.DisplaySize.y - dot(basis.up, d) * scale};
    }
    uint32_t pick(ImVec2 p) const {
        return app.renderer.pick(app.scene, p.x / io.DisplaySize.x, p.y / io.DisplaySize.y);
    }
    void undoTo(const std::string& saved) {
        key(ImGuiKey_Z, true);
        expect(!app.dirty && app.history.empty() && serializeScene(app.scene) == saved,
               "One Undo must restore the complete original document");
    }
    void transitions(View mode) {
        auto scene = fixture(mode);
        auto& c = scene.camera;
        c.view = View::Free;
        c.span = 3; // Stale orthographic span differs deliberately from the 10 m perspective height.
        load(scene);
        const auto saved = serializeScene(scene);
        app.select(3);
        command(mode == View::TopDown ? "Top-down" : "Isometric");
        const auto& current = app.scene.camera;
        expect(current.view == mode && app.scene.dimension == Dimension::Space && app.selection == 3 &&
                   app.history.size() == 1 && nearPoint(current.target, c.target) &&
                   std::abs(current.span - 10) < .001f,
               "Switch the camera without changing selection, target, dimension or visible height");
        const auto fixed = serializeScene(app.scene);
        undoTo(saved);
        key(ImGuiKey_Y, true);
        expect(serializeScene(app.scene) == fixed, "Redo the full camera transition");
        command("Perspective");
        expect(current.view == View::Free && nearPoint(current.target, c.target) &&
                   nearPoint(current.position, c.position, .001f) && app.history.size() == 2,
               "Return to the authored orbit and original framing");
    }
    void rendering(View mode) {
        const auto scene = fixture(mode);
        load(scene, true);
        const auto& entities = scene.entities;
        const ImVec2 center = point(scene.camera.target);
        auto centerColor = [&](int stronger, int weaker) {
            const auto rgba = app.renderer.pixels();
            const auto i = size_t((app.viewHeight / 2) * app.viewWidth + app.viewWidth / 2) * 4;
            return rgba.at(i + stronger) > rgba.at(i + weaker) + 20;
        };
        expect(pick(center) == 1 && centerColor(0, 2),
               "The nearer red box wins both color and ID even with the blue box submitted later");
        for (size_t i = 2; i < entities.size(); ++i)
            expect(pick(point(entities[i].position)) == entities[i].id,
                   "World-axis and depth-offset probes project to their analytic pixels");
        for (int index : {4, 5}) {
            const auto p = point(entities[index].position);
            float unit = io.DisplaySize.y / scene.camera.span;
            for (float sign : {-1.f, 1.f})
                expect(pick({p.x + sign * .42f * unit, p.y}) == entities[index].id &&
                           !pick({p.x + sign * .58f * unit, p.y}),
                       "Near and far spheres have the same half-metre projected radius");
        }
        const auto lit = app.renderer.pixels();
        auto dark = scene;
        dark.environment.intensity = 0;
        app.renderer.draw(dark, app.viewWidth, app.viewHeight, false);
        const auto unlit = app.renderer.pixels();
        size_t changed = 0;
        for (size_t i = 0; i < lit.size(); i += 4)
            if (std::abs(int(lit[i]) - unlit.at(i)) > 8)
                ++changed;
        expect(changed > 200, "Fixed projection still responds to directional lighting");
        app.repaint = true;
        frame();
        click(center);
        expect(app.selection == 1 && !app.dirty, "The actual viewport click selects the visible front box");
        key(ImGuiKey_H);
        expect(pick(center) == 2 && centerColor(2, 0), "Hiding the front object exposes the blue rear box");
        undoTo(serializeScene(scene));

        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        frame();
        frame();
        expect(app.viewWidth == 1356 && app.viewHeight == 858, "Use a compact 150 percent viewport");
        click(point(entities[3].position));
        expect(app.selection == 4 && !app.dirty, "Positive world Z remains selectable after a DPI change");
    }
    void navigation(View mode) {
        const auto scene = fixture(mode);
        const auto saved = serializeScene(scene);
        load(scene, true);
        const auto& c = scene.camera;
        const auto& current = app.scene.camera;
        const auto& sample = scene.entities.at(4); // Offset toward the camera by 3.5 m.
        const auto initial = point(sample.position);
        mouse(initial);
        io.AddMouseWheelEvent(0, 1);
        frame();
        frame();
        const auto after = point(sample.position);
        expect(current.view == mode && current.span < c.span && current.target.y == c.target.y &&
                   current.position.y == c.position.y && pick(initial) == sample.id &&
                   std::hypot(after.x - initial.x, after.y - initial.y) < 1.25f,
               "Wheel zoom preserves height and the off-center world point under the pointer");
        undoTo(saved);
        constexpr float dx = 44, dy = -23;
        const float unit = c.span / io.DisplaySize.y;
        const auto delta = ground(mode, scene.dimension, dx * unit, -dy * unit);
        const ImVec2 end{std::round(initial.x) + dx, std::round(initial.y) + dy};
        auto drag = [&](int which, bool cancel = false) {
            mouse(initial);
            button(which, true);
            mouse(end);
            if (cancel)
                key(ImGuiKey_Escape);
            button(which, false);
            frame();
        };
        for (int which : {1, 2}) {
            drag(which);
            expect(current.view == mode && nearPoint(current.target, add(c.target, delta, -1)) &&
                       nearPoint(current.position, add(c.position, delta, -1)) && pick(end) == sample.id,
                   "Right and middle drags pan on XZ without orbiting or changing height");
            undoTo(saved);
        }
        app.select(sample.id);
        key(ImGuiKey_W);
        drag(0);
        expect(nearPoint(app.scene.entities.at(4).position, add(sample.position, delta)) &&
                   pick(end) == sample.id && app.history.size() == 1,
               "A move drag projects onto XZ at constant height even away from the camera target plane");
        undoTo(saved);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        frame();
        drag(0);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        frame();
        expect(nearPoint(app.scene.entities.at(4).position, add(sample.position, {0, -dy * unit, 0})),
               "Shift-drag changes height alone in either fixed 3D view");
        undoTo(saved);
        drag(0, true);
        expect(!app.drag.mode && !app.dirty && serializeScene(app.scene) == saved,
               "Escape restores the entire fixed-view move");
        key(ImGuiKey_F);
        expect(current.view == mode && nearPoint(current.target, sample.position) &&
                   pick(point(current.target)) == sample.id,
               "Frame selection centers the chosen object without changing view mode");
        undoTo(saved);
    }
    void fieldDrag(const Scene& scene, ImVec2 start) {
        const auto& field = scene.fields.front();
        app.switchWorkspace(1);
        frame();
        mouse(start);
        button(0, true);
        expect(app.fieldSelection == field.id && !app.selection && app.drag.mode,
               "The field guide takes the pointer at its projected center");
        constexpr float dx = 28, dy = -16;
        mouse({start.x + dx, start.y + dy});
        button(0, false);
        frame();
        const float unit = scene.camera.span / io.DisplaySize.y;
        const auto delta = ground(scene.camera.view, scene.dimension, dx * unit, -dy * unit);
        auto moved = app.scene.fields.at(0).center;
        const int height = scene.dimension == Dimension::Space ? 1 : 2;
        expect(nearPoint(moved, add(field.center, delta)) && moved[height] == field.center[height] &&
                   app.history.size() == 1,
               "Field translation follows the ground inverse and preserves stored height exactly");
        auto expected = scene;
        expected.fields.front().center = moved;
        expect(serializeScene(app.scene) == serializeScene(expected), "A field drag edits only its center");
        undoTo(serializeScene(scene));
    }
    void overlays(View mode) {
        auto scene = fixture(mode);
        auto& c = scene.camera;
        c.position = add(c.target, {0, 10, 0});
        auto& field = scene.fields.emplace_back();
        field.id = scene.entities[4].id;
        field.center = scene.entities[4].position;
        auto& lamp = scene.entities[5];
        lamp.light.kind = LightKind::Point;
        lamp.light.hideMesh = true;
        load(scene, true);
        mouse({500, 380});
        button(2, true);
        mouse({533, 399});
        button(2, false);
        frame();
        const float unit = c.span / io.DisplaySize.y;
        const auto target = add(c.target, ground(mode, scene.dimension, -33 * unit, 19 * unit));
        const auto& panned = app.scene.camera;
        expect(nearPoint(panned.target, target) && nearPoint(panned.position, add(target, {0, 10, 0})) &&
                   panned.position.x == panned.target.x && panned.position.z == panned.target.z,
               "Panning keeps an exactly vertical stored orbit vertical");
        undoTo(serializeScene(scene));
        const auto light = point(lamp.position);
        expect(!pick(light), "The hidden light mesh contributes no ID to the viewport");
        click(light);
        expect(app.selection == lamp.id && !app.dirty,
               "A light-only handle remains selectable away from target depth");
        fieldDrag(scene, point(field.center));
    }
    void motion(View mode) {
        auto scene = fixture(mode);
        scene.entities.resize(1);
        auto& e = scene.entities.front();
        e.position = scene.camera.target;
        e.body = Body::Dynamic;
        e.velocity = {3, -6, 9};
        const auto saved = serializeScene(scene);
        load(scene, true);
        key(ImGuiKey_F5);
        for (int i = 2; i < 10; ++i)
            frame();
        key(ImGuiKey_F6);
        const auto expected = add(e.position, {.5f, -1, 1.5f});
        expect(app.simulating && app.paused && app.runtime.ticks() == 20 &&
                   app.preview.dimension == Dimension::Space && app.preview.camera.view == mode &&
                   nearPoint(app.preview.entities.at(0).position, expected) && pick(point(expected)) == 1,
               "Twenty ticks advance all world axes and move the rendered 3D body to its projected center");
        key(ImGuiKey_F5);
        expect(!app.simulating && !app.dirty && app.history.empty() && serializeScene(app.scene) == saved,
               "Simulation never changes the authored camera or body");
    }
    void layered() {
        auto scene = fixture(View::Isometric);
        scene.dimension = Dimension::Layered;
        scene.entities.resize(6);
        auto& target = scene.camera.target;
        scene.entities.at(0).position = add(target, {0, 0, -2.6f});
        scene.entities.at(1).position = add(target, {0, 0, 2.6f});
        scene.entities.at(2).position = add(target, {2.6f, 0, 0});
        scene.entities.at(3).position = add(target, {0, 2.6f, 0});
        scene.entities.at(4).position = add(target, {-1, -1, -1});
        scene.entities.at(5).position = add(target, {1, 1, 1});
        auto& field = scene.fields.emplace_back();
        field.id = 8;
        field.center = {target.x - 1.3f, target.y - 1.3f, -250000};
        load(scene, true);
        // Layered uses right (1,-1,0)/sqrt(2) and up (1,1,-2)/sqrt(6).
        const float scale = io.DisplaySize.y / scene.camera.span;
        const float dx = 2.6f * scale / std::sqrt(2.f), dy = 2.6f * scale / std::sqrt(6.f);
        const auto x = io.DisplaySize.x * .5f, y = io.DisplaySize.y * .5f;
        expect(pick({x + dx, y - dy}) == 3 && pick({x - dx, y - dy}) == 4,
               "Both positive XY axes rise, with positive X to the right and positive Y to the left");
        const ImVec2 foreground{x, y - 2 * dy};
        expect(pick(foreground) == 1 && pick({x, y + 2 * dy}) == 2,
               "Negative Z rises above the target and positive Z falls below it");
        expect(pick({x, y}) == 5, "The nearer sphere wins along the positive XYZ sight line");
        click(foreground);
        expect(app.selection == 1 && !app.dirty,
               "Clicking the elevated foreground selects the negative Z marker");
        const auto start = ImVec2{x + dx, y - dy};
        const auto end = ImVec2{start.x + 35, start.y + 18};
        const auto delta = ground(scene.camera.view, scene.dimension, 35 / scale, -18 / scale);
        mouse(start);
        button(1, true);
        mouse(end);
        button(1, false);
        frame();
        expect(nearPoint(app.scene.camera.target, add(target, delta, -1)) &&
                   app.scene.camera.target.z == target.z && pick(end) == 3,
               "Layered pan inverts the diamond projection on XY");
        undoTo(serializeScene(scene));
        app.select(3);
        key(ImGuiKey_W);
        mouse(start);
        button(0, true);
        mouse(end);
        button(0, false);
        frame();
        const auto& moved = app.scene.entities.at(2).position;
        expect(moved.z == target.z && nearPoint(moved, add(scene.entities.at(2).position, delta)) &&
                   pick(end) == 3,
               "Moving a layered object stays on XY and reaches the pointer");
        undoTo(serializeScene(scene));
        key(ImGuiKey_Q);
        fieldDrag(scene, {x, y + dy});
    }
    void dormantOrbit() {
        for (float x : {0.f, .000003f}) {
            Scene scene;
            auto& c = scene.camera;
            c.view = View::TopDown;
            c.position = {x, .0005f, 0};
            c.target = {};
            c.fov = 53.130102f;
            c.span = 18;
            load(scene, true);
            const auto saved = serializeScene(scene);
            app.changeDimension(Dimension::Layered);
            frame();
            auto layered = scene;
            layered.dimension = Dimension::Layered;
            expect(serializeScene(app.scene) == serializeScene(layered),
                   "Switching dimensions keeps a short vertical or near-vertical stored Top-down pose");
            // Dormant Top-down uses perspective here. At this FOV the span at
            // target depth equals the distance d. Right is (y,-x,0)/d and up
            // is +Z. The target itself lies inside the near clip, so test the
            // camera numbers rather than expecting geometry at its center.
            mouse({500, 380});
            button(2, true);
            mouse({580, 343});
            button(2, false);
            frame();
            const auto& now = app.scene.camera;
            const float d = std::hypot(x, c.position.y);
            const Vec3 delta{-80 * c.position.y / io.DisplaySize.y, 80 * x / io.DisplaySize.y,
                             -37 * d / io.DisplaySize.y};
            expect(now.view == View::TopDown && nearPoint(now.target, delta, 5e-9f) &&
                       nearPoint(now.position, add(c.position, delta), 5e-9f) && now.span == c.span &&
                       app.history.size() == 2,
                   "The dormant orbit pans with its true short distance and a normalized screen basis");
            const auto panned = now;
            app.changeDimension(Dimension::Space);
            frame();
            scene.camera = panned;
            expect(serializeScene(app.scene) == serializeScene(scene),
                   "Returning to 3D restores Top-down with the updated short orbit intact");
            key(ImGuiKey_Z, true);
            key(ImGuiKey_Z, true);
            undoTo(saved);
        }
        auto free = fixture(View::TopDown);
        free.camera.view = View::Free;
        load(free);
        app.changeDimension(Dimension::Layered);
        const auto saved = serializeScene(free);
        free.dimension = Dimension::Layered;
        free.camera = defaultCamera(Dimension::Layered);
        expect(serializeScene(app.scene) == serializeScene(free),
               "A free camera still adopts the new dimension's default pose");
        undoTo(saved);
    }
    void compactControls() {
        auto scene = fixture(View::TopDown);
        scene.camera.view = View::Free;
        load(scene);
        const auto saved = serializeScene(scene);
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        frame();
        frame();
        mouse({785, 318});
        io.AddMouseWheelEvent(0, 60);
        frame();
        frame();
        auto open = [] {
            return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        };
        click({550, 132});
        frame();
        expect(open(), "The compact camera shelf opens with a mouse at 150 percent scale");
        click({550, 208});
        frame();
        expect(!open() && app.scene.camera.view == View::TopDown && app.history.size() == 1 &&
                   !app.selection && !app.wideView,
               "Clicking Top-down in the compact menu changes only the view");
        const auto fixed = serializeScene(app.scene);
        const auto before = app.scene.camera;
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        click({850, 302});
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        io.AddInputCharactersUTF8("-4.25");
        frame();
        key(ImGuiKey_Enter);
        frame();
        const auto& now = app.scene.camera;
        expect(now.view == View::TopDown && now.target == Vec3{1, -2, -4.25f} &&
                   nearPoint(now.position, add(before.position, {0, 0, -7.25f})) && now.span == before.span &&
                   app.history.size() == 2,
               "A signed Look at Z entry translates the stored eye by the same amount in one edit");
        key(ImGuiKey_Z, true);
        expect(serializeScene(app.scene) == fixed, "Undoing the numeric entry retains the fixed view");
        undoTo(saved);
    }
    void sequence() {
        auto scene = fixture(View::Isometric);
        scene.camera.view = View::Free;
        load(scene);
        app.switchWorkspace(2);
        app.seek(0);
        frame();
        command("Isometric");
        expect(app.motion.camera.view == View::Isometric && app.scene.camera.view == View::Free &&
                   !app.dirty && app.history.empty() && app.scene.keys.empty(),
               "Changing an unrecorded pose leaves the authored scene and history untouched");
        key(ImGuiKey_K);
        app.seek(1);
        frame();
        command("Top-down");
        expect(app.motion.camera.view == View::TopDown && app.scene.keys.size() == 1 &&
                   app.scene.keys.front().camera.view == View::Isometric,
               "An unrecorded second view cannot alter the previous key");
        key(ImGuiKey_K);
        expect(app.history.size() == 2 && app.scene.keys.size() == 2 && app.scene.camera.view == View::Free,
               "Only K records each camera change");
        const auto saved = serializeScene(app.scene);
        key(ImGuiKey_Z, true);
        expect(app.scene.keys.size() == 1 && app.motion.camera.view == View::Isometric,
               "Undo restores the first camera at the same playhead time");
        key(ImGuiKey_Y, true);
        expect(serializeScene(app.scene) == saved, "Redo restores the complete track");
        app.loaded(parseScene(saved), {});
        app.switchWorkspace(2);
        app.seek(std::nextafter(1., 0.));
        expect(app.motion.camera.view == View::Isometric, "Hold isometric until one double before the cut");
        app.seek(1);
        expect(app.motion.camera.view == View::TopDown, "Apply top-down on the exact incoming key");
    }
    void run(ID3D11Device* device, ID3D11DeviceContext* context) {
        app.init(nullptr, device, context);
        io.IniFilename = io.LogFilename = nullptr;
        io.DeltaTime = 1.f / 60;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        for (auto view : {View::Isometric, View::TopDown}) {
            phase = view == View::Isometric ? "Isometric" : "Top-down";
            transitions(view);
            rendering(view);
            navigation(view);
            overlays(view);
            motion(view);
        }
        phase = "Layered";
        layered();
        phase = "Dormant camera";
        dormantOrbit();
        phase = "Compact camera controls";
        compactControls();
        phase = "Cinematic";
        sequence();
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
        std::cout << meridian::checks << " independent camera editor checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << meridian::phase << " editor check " << meridian::checks + 1 << " failed. " << e.what()
                  << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
