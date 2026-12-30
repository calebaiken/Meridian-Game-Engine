// Editor QA. Independent of the builder's checks and captured images.
#include "editor/studio.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "engine/playback.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_internal.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <d3d11.h>
#include <future>
#include <iostream>
#include <numbers>
#include <wrl/client.h>
#include <Xinput.h>

namespace meridian {
namespace {
int checks = 0;
void expect(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
    ++checks;
}
Scene fixture(Dimension dimension) {
    Scene scene;
    scene.style = Style::Clean;
    scene.dimension = dimension;
    scene.camera = defaultCamera(dimension);
    scene.environment.shadows = false;
    for (int i = 0; i < 4; ++i) {
        auto& obj = scene.entities.emplace_back();
        obj.id = i + 1;
        obj.name = (i == 1 ? "Pin " : "Part ") + std::to_string(i + 1);
        obj.position = {float(i * 2 - 3), float(i - 1), dimension == Dimension::Flat ? 0.f : float(i)};
        obj.rotation = {21.f + i, -54.f, 397.f};
        obj.size = {.5f, 1.5f, 2.f};
        obj.locked = i == 1;
        obj.enabled = i != 3;
        setTransformKey(obj, 0);
        setTransformKey(obj, 1, true);
    }
    return scene;
}
using Vector = std::array<double, 3>;
// Rotate the three basis vectors by successive plane turns. Compare the
// resulting orientations instead of requiring one particular Euler branch.
Vector turn(Vector v, int axis, double degrees) {
    int i = (axis + 1) % 3, j = (axis + 2) % 3;
    double a = degrees * std::numbers::pi / 180, c = std::cos(a), s = std::sin(a);
    double x = v[i], y = v[j];
    v[i] = x * c - y * s;
    v[j] = x * s + y * c;
    return v;
}
Vector basis(Vec3 degrees, int column) {
    Vector unit{};
    unit[column] = 1;
    return turn(turn(turn(unit, 2, degrees.z), 0, degrees.x), 1, degrees.y);
}
bool same(Vector a, Vector b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]) < .00002;
}
struct Files {
    static fs::path testFolder(size_t minimum) {
        auto path = fs::current_path() / (L"qa-editor-" + std::to_wstring(GetCurrentProcessId()));
        if (path.native().size() < minimum)
            path += std::wstring(minimum - path.native().size(), L'q');
        return path;
    }
    fs::path folder;
    fs::path scene = folder / L"Editor Δ.meridian";
    fs::path sky = folder / L"Sunset Ω.hdr";
    fs::path sheet = folder / L"Grid Σ.png";
    fs::path linked = folder / L"Link Ω.png";
    explicit Files(size_t minimum = 0) : folder(testFolder(minimum)) {
        expect(fs::create_directory(folder), "Fresh destination for the save checks");
    }
    ~Files() {
        std::error_code ec;
        fs::remove(scene, ec);
        fs::remove(sky, ec);
        fs::remove(sheet, ec);
        fs::remove(linked, ec);
        fs::remove(folder, ec);
    }
};
struct ProjectFiles : Files {
    // The former GUID staging path took the first license to 262 UTF-16 units for this parent.
    // The requested project and all its final files fit well within the ordinary Windows path limit.
    static constexpr size_t minimumParent = 181;
    ProjectFiles() : Files(minimumParent) {}
    const fs::path output = folder / L"Project Ω";
    const fs::path offline = folder / L"Offline.png";
    const fs::path held = folder / L"Held.png";
    ~ProjectFiles() {
        // Files creates a fresh process-specific folder. Clean up only this test's outputs.
        std::error_code ec;
        fs::remove(offline, ec);
        fs::remove(held, ec);
        fs::remove_all(output, ec);
    }
};
Scene actionFixture() {
    Scene scene;
    scene.style = Style::Clean;
    scene.dimension = Dimension::Flat;
    scene.camera = defaultCamera(scene.dimension);
    scene.environment.shadows = false;
    scene.physics.gravity = {};
    scene.physics.damping = 0;
    scene.physics.hz = 120;
    auto& body = scene.entities.emplace_back();
    body.id = 11;
    body.name = "Probe";
    body.mask = 0;
    body.body = Body::Dynamic;
    return scene;
}
Scene spriteFixture(const std::string& path) {
    // Two 8 by 8 cells. Bits 0, 1 and 2 switch red, green and blue on independently.
    // Each quadrant has a different color so a mirror or a stale cell is observable.
    Image image{16, 8, {}};
    constexpr int ink[2][4] = {{1, 2, 4, 3}, {6, 5, 0, 7}};
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 16; ++x) {
            const auto color = ink[x / 8][2 * (y / 4) + (x % 8) / 4];
            for (int bit : {1, 2, 4})
                image.rgba.push_back(color & bit ? 255 : 0);
            image.rgba.push_back(255);
        }
    savePNG(image, path);
    Scene scene;
    scene.dimension = Dimension::Flat;
    scene.camera = defaultCamera(scene.dimension);
    scene.style = Style::Clean;
    scene.environment.shadows = false;
    scene.spriteClips = {{42, "Two cells Δ", 2, 1, 4, {{0, 1}, {1, 1}}}};
    for (uint32_t id : {7u, 8u}) {
        auto& e = scene.entities.emplace_back();
        e.id = id;
        e.name = id == 7 ? "Left" : "Right";
        e.shape = Shape::Sprite;
        e.spriteClip = 42;
        e.path = path;
        e.position.x = id == 7 ? -1.5f : 1.5f;
        e.size = {2, 2, .1f};
        e.color = {1, 1, 1};
    }
    return scene;
}
} // namespace

struct StudioChecks {
    Studio app;
    ImGuiIO& io = ImGui::GetIO();
    void frame() {
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        app.frame(io.DeltaTime);
        ImGui::Render();
        if (!app.error.empty())
            throw std::runtime_error(app.error);
    }
    void key(ImGuiKey key) {
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
    }
    void control(ImGuiKey k) {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        key(k);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
    }
    void mouse(int x, int y) {
        io.AddMousePosEvent(float(x), float(y));
        frame();
    }
    void button(int index, bool down) {
        io.AddMouseButtonEvent(index, down);
        frame();
    }
    void click(int x, int y) {
        mouse(x, y);
        button(0, true);
        button(0, false);
        frame();
    }
    void typeNumber(int x, int y, const char* value) {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        click(x, y);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        io.AddInputCharactersUTF8(value);
        frame();
        key(ImGuiKey_Enter);
        frame();
    }
    void transforms() {
        for (Dimension d : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
            auto initial = fixture(d);
            const auto saved = serializeScene(initial);
            app.loaded(initial, {});
            app.selectAll();
            // IDs 1, 3 and 4 are editable, including hidden ID 4. ID 2 stays fixed.
            Vector pivot{1. / 3, 2. / 3, d == Dimension::Flat ? 0. : 5. / 3};
            for (int axis = d == Dimension::Flat ? 2 : 0; axis < 3; ++axis) {
                app.beginTransform(2, axis, {});
                for (float angle : {-157.f, -4.f, 24.f, 178.f, 273.f, 392.f}) {
                    app.applyTransform({}, angle, {1, 1, 1});
                    for (size_t n = 0; n < initial.entities.size(); ++n) {
                        const auto& original = initial.entities[n];
                        const auto& edited = app.scene.entities[n];
                        double change = original.locked ? 0 : angle;
                        Vector start{}, end{};
                        for (int i = 0; i < 3; ++i) {
                            start[i] = original.position[i] - pivot[i];
                            end[i] = edited.position[i] - pivot[i];
                            expect(same(basis(edited.rotation, i),
                                        turn(basis(original.rotation, i), axis, change)),
                                   "World-axis rotation changed the wrong basis");
                        }
                        expect(same(end, turn(start, axis, change)),
                               "Group rotation changed pivot or spacing");
                    }
                }
                app.cancelGesture();
                expect(!app.dirty && app.history.empty() && serializeScene(app.scene) == saved,
                       "Cancel changed the saved revision");
            }
            app.beginTransform(3, 0, {});
            app.applyTransform({}, 0, {2, 1, 1});
            app.endTransform();
            const auto& entities = app.scene.entities;
            expect(entities[0].size.x == 1 && entities[1].size.x == .5f && entities[3].size.z == 2 &&
                       std::abs(entities[3].position.x - 17. / 3) < .00001,
                   "Axis scale or hidden and locked membership");
            expect(app.history.size() == 1 && app.dirty, "One scale edit must create one undo");
            app.undo(false);
            expect(!app.dirty && serializeScene(app.scene) == saved, "Undo group scale");
            app.duplicate();
            expect(app.scene.entities.size() == 7 && app.chosen.size() == 3 && app.future.empty(),
                   "Duplicate unlocked members and discard the old redo branch");
            for (size_t n = 4; n < 7; ++n) {
                auto& copy = app.scene.entities[n];
                expect(copy.keys.size() == 2 && copy.keys[1].cut &&
                           copy.keys[1].position.x == copy.position.x && !copy.locked,
                       "Duplicate preserves cut and translates both key and base");
            }
            app.undo(false);
            expect(serializeScene(app.scene) == saved && app.selection == 0 && app.chosen.empty(),
                   "Undo removed all duplicate IDs from the selection");
        }
    }
    void history() {
        app.loaded(fixture(Dimension::Layered), {});
        for (int i = 1; i <= 72; ++i) {
            app.scene.entities[0].position.x = float(i);
            app.commit();
        }
        expect(app.history.size() == 64, "History depth");
        for (int i = 0; i < 64; ++i)
            app.undo(false);
        expect(app.history.empty() && app.future.size() == 64 && app.dirty &&
                   app.scene.entities[0].position.x == 8,
               "Oldest retained revision");
        for (int i = 0; i < 64; ++i)
            app.undo(true);
        expect(app.future.empty() && app.scene.entities[0].position.x == 72, "Full redo chain");
    }
    void fileSafety() {
        Files files;
        auto path = utf8(files.scene.wstring());
        auto scene = fixture(Dimension::Space);
        saveScene(scene, path, false);
        app.loaded(loadScene(path), path);
        app.select(1);
        app.setLocked(1);
        app.save(false);
        expect(app.error.empty() && !app.dirty && loadScene(path).entities[0].locked, "Save locked object");
        app.undo(false);
        expect(app.dirty && !app.scene.entities[0].locked, "Undo crosses the saved revision");
        app.undo(true);
        expect(!app.dirty && app.scene.entities[0].locked, "Redo returns to the saved revision");
        app.setLocked(1);
        const auto bytes = readBytes(path, 65536);
        const auto stamp = fs::last_write_time(files.scene);
        fs::last_write_time(files.scene, stamp - std::chrono::seconds(10));
        app.save(false);
        expect(!app.error.empty() && app.dirty && bytes == readBytes(path, 65536),
               "A same-length file with a new modification time must survive a stale save");
        app.error.clear();
        fs::last_write_time(files.scene, stamp);
        std::ofstream(files.scene, std::ios::binary | std::ios::app) << "  ";
        fs::last_write_time(files.scene, stamp);
        app.save(false);
        expect(!app.error.empty() && app.dirty && fs::file_size(files.scene) == bytes.size() + 2,
               "An unchanged timestamp must not defeat the file size check");
        app.error.clear();
        fs::remove(files.scene);
        app.save(false);
        expect(!app.error.empty() && app.dirty && !fs::exists(files.scene),
               "A missing source requires Save As");
        app.error.clear();
    }
    void interactions() {
        auto initial = fixture(Dimension::Flat);
        app.loaded(initial, {});
        frame();
        frame();
        // The first field of the group inspector at the 1422 by 853 reference size.
        app.selectAll();
        frame();
        mouse(1170, 290);
        button(0, true);
        mouse(1190, 290);
        mouse(1220, 290);
        button(0, false);
        frame();
        const auto& a = app.scene.entities;
        expect(a[0].position.x > -3 && a[1].position.x == -1 &&
                   std::abs(a[3].position.x - a[0].position.x - 6) < .0001f,
               "Group inspector drag must skip the locked member");
        expect(app.history.size() == 1 && app.dirty && !app.liveEdit, "End group inspector edit");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == serializeScene(initial), "Undo inspector drag");
        key(ImGuiKey_F11);
        expect(app.wideView && app.viewWidth == 1422 && app.viewHeight == 853, "Enlarge viewport");
        key(ImGuiKey_Escape);
        expect(!app.wideView && app.chosen.size() == 4 && !app.dirty,
               "Restore panels without clearing selection");
        mouse(600, 400);
        button(1, true);
        mouse(640, 400);
        expect(app.viewMoved && app.scene.camera.position.x != 0, "Pan the flat camera");
        key(ImGuiKey_Escape);
        button(1, false);
        expect(!app.viewMoved && !app.dirty && app.scene.camera.position.x == 0, "Cancel camera motion");
        key(ImGuiKey_Escape);
        expect(app.chosen.empty(), "Escape clears selection after the viewport is restored");
        control(ImGuiKey_P);
        io.AddInputCharactersUTF8("add");
        frame();
        frame();
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        frame();
        expect(app.scene.entities.size() == 5 && app.scene.entities.back().shape == Shape::Sphere,
               "Command palette arrow navigation and activation");
        control(ImGuiKey_Z);
        app.switchWorkspace(2);
        app.select(2);
        app.seek(1);
        key(ImGuiKey_Delete);
        app.motion.entities[1].position.x = 90;
        key(ImGuiKey_K);
        expect(!app.dirty && serializeScene(app.scene) == serializeScene(initial),
               "Locked track accepted a delete or replacement key");
        io.DisplaySize = {904, 571};
        frame();
        frame();
        expect(app.viewWidth >= 430 && app.viewHeight >= 240 &&
                   std::abs(app.viewWidth * 9 - app.viewHeight * 16) < 16,
               "Client area of a compact cinematic window");
    }
    void navigation() {
        io.DisplaySize = {1422, 853};
        auto scene = fixture(Dimension::Flat);
        auto load = [&]() {
            validate(scene);
            app.loaded(scene, {});
            frame();
            frame();
        };
        load();
        control(ImGuiKey_F);
        io.AddInputCharactersUTF8("#3");
        frame();
        frame();
        key(ImGuiKey_Enter);
        frame();
        expect(app.matches.size() == 1 && app.filter == "#3", "Exact ID filter");
        std::string issues;
        if (app.selection != 3 || app.chosen.size() != 1)
            issues += " Enter did not select the first matching row.";
        auto checkCamera = [&](const char* operation) {
            try {
                validate(app.scene);
            } catch (const std::exception& e) {
                issues += std::string(" ") + operation + " left an unsavable scene. " + e.what() + ".";
            }
        };
        scene.camera.position.x = scene.camera.target.x = 999999;
        load();
        mouse(600, 400);
        button(1, true);
        mouse(400, 400);
        button(1, false);
        frame();
        checkCamera("Pan");
        scene.camera.position.x = scene.camera.target.x = 1000000;
        scene.camera.span = 10000;
        load();
        mouse(950, 400);
        io.AddMouseWheelEvent(0, 1);
        frame();
        frame();
        checkCamera("Zoom");
        scene.camera = defaultCamera(Dimension::Flat);
        scene.camera.target.z = -999999;
        scene.camera.position.z = -1000000;
        scene.entities.front().position.z = -1000000;
        load();
        app.select(1);
        key(ImGuiKey_F);
        checkCamera("Frame selection");
        expect(issues.empty(), issues.c_str());
    }
    void displayTransitions() {
        // Keep a single document open across monitor changes. Exercise off-center
        // surfaces and an undo stack with an unsaved edit.
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.camera = defaultCamera(scene.dimension);
        scene.style = Style::Clean;
        for (unsigned id : {1u, 2u}) {
            auto& obj = scene.entities.emplace_back();
            obj.id = id;
            obj.position.x = id == 1 ? -2.f : 2.f;
        }
        const auto saved = serializeScene(scene);
        app.loaded(scene, {});
        auto display = [&](unsigned dpi, int width, int height) {
            auto scale = DisplayScale::fit(dpi, width, height);
            io.DisplaySize = {float(width), float(height)};
            scale.apply(io);
            frame();
            frame();
            expect(io.DisplaySize.x == 904 && io.DisplaySize.y == 572 && app.viewportError.empty(),
                   "Resizing should preserve the compact logical layout");
            if (app.wideView)
                expect(app.viewWidth == width && app.viewHeight == height,
                       "A maximized viewport must follow the physical client without an edit");
            return scale;
        };
        display(96, 904, 572);
        key(ImGuiKey_F11);
        auto scale = display(144, 1356, 858);
        auto point = [&](float x, float y) {
            auto p = scale.logical({x, y});
            io.AddMousePosEvent(p.x, p.y);
            frame();
        };
        auto physicalClick = [&](float x, float y) {
            point(x, y);
            button(0, true);
            button(0, false);
            frame();
        };
        // Span 10 at 858 physical pixels gives centers 171.6 px left and right of 678.
        physicalClick(506, 429);
        expect(app.selection == 1, "Pick the left object after switching to 150 percent");
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        physicalClick(850, 429);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        expect(app.selection == 2 && app.chosen.size() == 2 && !app.dirty, "Scaled Ctrl-click selection");
        key(ImGuiKey_W);
        point(678, 429);
        button(0, true);
        point(762, 429);
        button(0, false);
        frame();
        const auto edited = serializeScene(app.scene);
        const double offset = 84. * 10 / 858;
        expect(app.history.size() == 1 && app.dirty &&
                   std::abs(app.scene.entities[0].position.x + 2 - offset) < .0001 &&
                   std::abs(app.scene.entities[1].position.x - 2 - offset) < .0001,
               "A scaled group drag must move each object by the same world distance");
        scale = display(192, 1130, 715);
        expect(scale.density == 1.25f && app.chosen.size() == 2 && app.selection == 2 && app.dirty &&
                   serializeScene(app.scene) == edited,
               "A small high-DPI work area should retain the live revision and selection");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == saved, "Undo after a constrained DPI transition");
        scale = display(192, 1808, 1144);
        control(ImGuiKey_Y);
        expect(app.dirty && serializeScene(app.scene) == edited, "Redo after expanding to 200 percent");
        point(1016, 572);
        button(0, true);
        point(1072, 572);
        expect(app.drag.mode == 1 && app.drag.changed, "Begin a second group move at 200 percent");
        io.AddFocusEvent(false);
        frame();
        expect(!app.drag.mode && app.dirty && app.history.size() == 1 && serializeScene(app.scene) == edited,
               "Losing focus must cancel just the incomplete move");
        io.AddFocusEvent(true);
        frame();
        display(96, 904, 572);
        key(ImGuiKey_F11);
        expect(!app.wideView && app.selection == 2 && app.chosen.size() == 2 && app.viewWidth == 455 &&
                   app.viewHeight == 438 && serializeScene(app.scene) == edited,
               "Restore panels at 100 percent without changing selection or authored data");
    }
    void viewportClicks() {
        // Windows can deliver the second press at the same logical point after a
        // monitor or document change. Only two intentional picks should frame.
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.camera = defaultCamera(scene.dimension);
        scene.style = Style::Clean;
        scene.entities.emplace_back().id = 7;
        auto load = [&](unsigned dpi, int w, int h) {
            io.DisplaySize = {float(w), float(h)};
            DisplayScale::fit(dpi, w, h).apply(io);
            app.loaded(scene, {});
            frame();
            frame();
        };
        auto press = [&](int x = 424, int y = 324) {
            mouse(x, y);
            button(0, true);
            const double time = ImGui::GetTime();
            button(0, false);
            frame();
            return time;
        };
        auto separatePair = [&]() {
            const float step = io.DeltaTime;
            io.DeltaTime = io.MouseDoubleClickTime + .01f;
            frame();
            io.DeltaTime = step;
        };
        auto cleanPick = [&](const char* message) {
            expect(app.selection == 7 && app.chosen.size() == 1, "Center click should select object 7");
            expect(!app.dirty && app.history.empty() && app.scene.camera.span == 10, message);
        };
        load(120, 1130, 715);
        separatePair();
        const double first = press();
        cleanPick("The first pick changed the initial document");
        scene.name = "Second document";
        load(144, 1356, 858);
        const double second = press();
        expect(second - first < io.MouseDoubleClickTime, "Exercise the ImGui double-click interval");
        cleanPick("The first pick inherited a click from the previous document");
        separatePair();
        press();
        cleanPick("A single pick should not frame the object");
        press();
        expect(app.selection == 7 && app.dirty && app.history.size() == 1 && app.scene.camera.span < 10,
               "A genuine same-document double click must still frame the object exactly once");
        control(ImGuiKey_Z);
        cleanPick("Undo the framing without clearing the selected object");
        separatePair();
        press();
        io.AddFocusEvent(false);
        frame();
        io.AddFocusEvent(true);
        frame();
        press();
        cleanPick("A click after a focus change must not frame the old selection");
        separatePair();
        press(65, 189);
        scene.name = "Third document";
        load(120, 1130, 715);
        press(65, 189);
        cleanPick("The first hierarchy pick inherited a click from another document");
        separatePair();
        press(65, 189);
        press(65, 189);
        expect(app.selection == 7 && app.dirty && app.history.size() == 1 && app.scene.camera.span < 10,
               "A genuine hierarchy double click must frame the selected object exactly once");
    }
    void materialInspector() {
        Files files;
        const auto path = utf8(files.scene.wstring());
        Scene scene;
        scene.style = Style::Clean;
        scene.environment.shadows = false;
        auto& material = scene.materials.emplace_back();
        material.id = 42;
        material.name = "Glaze Δ";
        auto& box = scene.entities.emplace_back();
        box.id = 7;
        box.material = material.id;
        saveScene(scene, path, false);
        io.DisplayFramebufferScale = {1, 1};
        io.DisplaySize = {1422, 1100};
        app.loaded(loadScene(path), path);
        app.select(box.id);
        frame();
        frame();
        const auto before = serializeScene(app.scene);
        // Probe near the usual rows, then alternate above and below them. The
        // inspector can gain sections. Only click the intended ImGui control.
        const auto* inspector = ImGui::FindWindowByName("Properties");
        if (!inspector)
            throw std::runtime_error("The material inspector is absent");
        auto clickRow = [&](const char* id, ImGuiID scope, float fraction) {
            const auto target = ImHashStr(id, 0, scope);
            const auto bounds = inspector->InnerRect;
            const int x = int(bounds.GetCenter().x);
            const int start = int(bounds.Min.y + fraction * bounds.GetHeight());
            for (int i = 0; i < 25; ++i) {
                const int y = start + (i % 2 ? -13 : 13) * ((i + 1) / 2);
                mouse(x, y);
                if (ImGui::GetCurrentContext()->HoveredId == target) {
                    click(x, y);
                    return;
                }
            }
            throw std::runtime_error(std::string("Cannot locate material control ") + id);
        };
        clickRow("Material library", inspector->ID, .65f);
        clickRow("##materialName", ImHashStr("library", 0, inspector->ID), .79f);
        control(ImGuiKey_A);
        key(ImGuiKey_Backspace);
        expect(app.scene.materials.at(0).name.empty() && app.liveEdit,
               "Erase the material name while editing its field");
        key(ImGuiKey_Enter);
        frame();
        expect(app.scene.materials.at(0).name == "Material 42" && app.dirty && !app.liveEdit &&
                   app.history.size() == 1 && app.scene.entities.at(0).material == 42,
               "A blank name must acquire the material ID as a fallback in one edit");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == before, "Undo restores the Unicode name");
        control(ImGuiKey_Y);
        control(ImGuiKey_S);
        const auto saved = loadScene(path);
        expect(!app.dirty && saved.materials.at(0).name == "Material 42" &&
                   saved.entities.at(0).material == 42,
               "Redo and save the fallback name without breaking its reference");
    }
    void environmentInspector() {
        Files files;
        // Identical rows keep the probe insensitive to vertical pixel-center rounding.
        // A +Z ray initially splits the red and blue halves evenly. Negative yaw
        // moves that ray into the blue half. Green is constant in every texel.
        {
            std::ofstream out(files.sky, std::ios::binary);
            out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n";
            const unsigned char row[] = {192, 24, 24,  128, 192, 24, 24,  128,
                                         24,  24, 192, 128, 24,  24, 192, 128};
            for (int y = 0; y < 2; ++y)
                out.write(reinterpret_cast<const char*>(row), sizeof(row));
            out.close();
            expect(out.good(), "Create the local HDR test map");
        }
        const auto sky = utf8(files.sky.wstring()), path = utf8(files.scene.wstring());
        const auto original = readBytes(sky, 1024);
        Scene scene;
        scene.environment.sky = sky;
        scene.environment.shadows = false;
        scene.environment.background = {.12f, .4f, .14f};
        scene.camera.position = {0, 0, -10};
        saveScene(scene, path, false);
        io.DisplayFramebufferScale = {1, 1};
        io.DisplaySize = {1422, 1100};
        app.loaded(loadScene(path), path);
        frame();
        frame();
        key(ImGuiKey_G);
        expect(!app.grid && !app.dirty, "Hide the grid without modifying the authored scene");
        auto sample = [&]() {
            if (!app.viewportError.empty() || !app.renderer.warning().empty())
                throw std::runtime_error("Sky viewport failed. " + app.viewportError +
                                         app.renderer.warning());
            const auto rgba = app.renderer.pixels();
            const auto index = 4 * (size_t(app.viewHeight / 2) * app.viewWidth + app.viewWidth / 2);
            return std::array<int, 3>{rgba.at(index), rgba.at(index + 1), rgba.at(index + 2)};
        };
        const auto baseline = sample();
        const auto before = serializeScene(app.scene);
        click(1240, 800);
        expect(!app.dirty && app.history.empty() && app.viewportError.empty(),
               "Expanding the environment inspector must leave the document clean");
        mouse(1278, 900);
        button(0, true);
        mouse(1296, 900);
        mouse(1316, 900);
        button(0, false);
        frame();
        const float gain = app.scene.environment.skyGain;
        const auto brighter = sample();
        expect(gain > 1 && app.history.size() == 1 && app.dirty && !app.liveEdit,
               "The complete sky gain drag should make one history entry");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == before, "Undo a sky gain edit");
        expect(sample() == baseline, "Undo the sky gain in the rendered viewport");
        control(ImGuiKey_Y);
        expect(app.scene.environment.skyGain == gain && app.dirty, "Redo a sky gain edit");
        expect(sample() == brighter, "Redo the sky gain in the rendered viewport");
        typeNumber(1280, 937, "-37.5");
        expect(app.scene.environment.skyYaw == -37.5f && app.history.size() == 2 && !app.liveEdit,
               "Type and commit a signed sky angle with Enter");
        const auto rotated = sample();
        click(1141, 974);
        expect(!app.scene.environment.showSky && app.scene.environment.sky == sky &&
                   app.scene.environment.skyGain == gain && app.history.size() == 3,
               "Hiding the sky must leave the map and its lighting controls linked");
        const auto hidden = sample();
        const auto configured = serializeScene(app.scene);
        control(ImGuiKey_S);
        expect(!app.dirty && app.sourceRecorded && serializeScene(loadScene(path)) == configured,
               "Keyboard save should round-trip the complete environment and Unicode path");
        click(1350, 863);
        expect(app.scene.environment.sky.empty() && app.dirty && app.history.size() == 4,
               "Clear the HDR link through the inspector");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == configured, "Undo Clear to the saved state");
        control(ImGuiKey_Y);
        expect(app.dirty && app.scene.environment.sky.empty(), "Redo Clear");
        control(ImGuiKey_Z);
        control(ImGuiKey_Z);
        expect(app.scene.environment.showSky && app.scene.environment.skyYaw == -37.5f && app.dirty,
               "Undo Clear and Show sky independently");
        expect(sample() == rotated, "Undo Show sky restores the rotated panorama on screen");
        control(ImGuiKey_Y);
        expect(!app.dirty && serializeScene(app.scene) == configured && readBytes(sky, 1024) == original,
               "Redo returns to the saved environment without modifying the HDR asset");
        expect(sample() == hidden, "Redo Show sky restores the backdrop on screen");
        std::cout << "WARP sky RGB at the viewport center";
        for (const auto& color : {baseline, brighter, rotated, hidden})
            std::cout << "  (" << color[0] << ", " << color[1] << ", " << color[2] << ")";
        std::cout << '\n';
        expect(std::abs(baseline[0] - baseline[2]) <= 2 && baseline[0] > baseline[1] + 30,
               "The central +Z view must blend both panorama halves");
        for (int i = 0; i < 3; ++i)
            expect(brighter[i] >= baseline[i] + 5, "Increasing gain must brighten every channel");
        expect(rotated[0] + 20 < brighter[0] && rotated[2] >= brighter[2] + 5 &&
                   std::abs(rotated[1] - brighter[1]) <= 2,
               "Negative yaw should favor blue over red without changing green");
        expect(hidden[1] > hidden[0] + 35 && hidden[1] > hidden[2] + 35,
               "Hiding the sky must reveal the green backdrop");
        app.loaded({}, {});
    }
    struct PreviewProbe {
        ID3D11Device* device;
        ID3D11DeviceContext* context;
        Renderer reference;
        PreviewProbe(ID3D11Device* gpu, ID3D11DeviceContext* ctx) : device(gpu), context(ctx) {
            reference.init(device, context);
        }
        void compare(ID3D11ShaderResourceView* texture, int w, int h, const Scene& scene, unsigned visible) {
            using Microsoft::WRL::ComPtr;
            bool shown = false;
            for (const auto* list : ImGui::GetDrawData()->CmdLists)
                for (const auto& cmd : list->CmdBuffer)
                    if (cmd.TexRef._TexID == reinterpret_cast<ImTextureID>(texture) && cmd.ElemCount >= 6)
                        shown = true;
            expect(shown, "The dialog must draw the preview texture");
            ComPtr<ID3D11Resource> resource;
            ComPtr<ID3D11Texture2D> source, staging;
            texture->GetResource(&resource);
            expect(SUCCEEDED(resource.As(&source)), "Preview texture resource");
            D3D11_TEXTURE2D_DESC desc{};
            source->GetDesc(&desc);
            expect(desc.Width == UINT(w) && desc.Height == UINT(h) &&
                       desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM,
                   "The preview shader resource must have the expected pixel dimensions");
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = desc.MiscFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            expect(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "Preview readback texture");
            context->CopyResource(staging.Get(), source.Get());
            reference.draw(scene, w, h, false);
            const auto clean = reference.pixels();
            expect(reference.stats().visible == visible && clean.size() == size_t(w) * h * 4,
                   "Clean reference dimensions and visible geometry");
            D3D11_MAPPED_SUBRESOURCE raw{};
            expect(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &raw)), "Read preview pixels");
            bool match = true;
            for (int y = 0; y < h; ++y) {
                const auto* row = static_cast<const uint8_t*>(raw.pData) + size_t(y) * raw.RowPitch;
                match &= std::memcmp(row, clean.data() + size_t(y) * w * 4, size_t(w) * 4) == 0;
            }
            context->Unmap(staging.Get(), 0);
            expect(match, "Preview differs from a clean draw at the same framing");
        }
    };
    void stillPreview(PreviewProbe& probe) {
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.style = Style::Clean;
        scene.camera = defaultCamera(scene.dimension);
        scene.camera.span = 8;
        scene.entities.resize(2);
        scene.entities[0].id = 1;
        scene.entities[0].position = {-1, 1, 0};
        scene.entities[0].color = {1, 0, 0};
        scene.entities[1].id = 2;
        scene.entities[1].position = {4, -1, 0};
        scene.entities[1].color = {0, 1, 0};
        io.DisplaySize = {1422, 853};
        app.loaded(scene, {});
        app.select(1);
        frame();
        frame();
        const auto initial = app.renderer.pixels();
        const auto before = serializeScene(app.scene);
        const auto revision = app.revision;
        auto inspect = [&](int w, int h) {
            frame();
            frame();
            const auto& shot = app.shot;
            expect(!shot.pending && shot.error.empty() && shot.texture && shot.width == w && shot.height == h,
                   "The PNG preview must settle at the requested aspect");
            // Span eight shows both boxes in landscape. Portrait crops the box at X = 4.
            probe.compare(shot.texture.Get(), w, h, scene, w > h ? 2u : 1u);
            expect(app.renderer.pixels() == initial, "The preview must not replace the selected viewport");
        };
        control(ImGuiKey_E);
        inspect(320, 180);
        typeNumber(785, 295, "1080");
        typeNumber(785, 332, "1920");
        expect(app.stillWidth == 1080 && app.stillHeight == 1920, "Enter a portrait resolution");
        inspect(99, 176);
        key(ImGuiKey_Escape);
        frame();
        expect(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                   !app.shot.pending && app.pendingPNG.empty(),
               "Cancel the preview without scheduling an export");
        expect(app.renderer.pixels() == initial && app.grid && app.selection == 1 && !app.dirty &&
                   app.revision == revision && app.history.empty() && serializeScene(app.scene) == before,
               "Cancel restores the original viewport, selection and authored document");
    }
    void lightInspector(PreviewProbe& probe) {
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.style = Style::Clean;
        scene.camera = {{2, -1, -11}, {2, -1, 0}, 39, 8};
        setKey(scene, 0, scene.camera);
        auto next = scene.camera;
        next.position.x += 1;
        next.target.x += 1;
        setKey(scene, 2, next, true);
        scene.environment.intensity = scene.environment.ambient = 0;
        scene.environment.shadows = false;
        scene.environment.bloom = .25f;
        scene.entities.resize(2);
        auto& panel = scene.entities[0];
        panel.id = 1;
        panel.position = scene.camera.target;
        panel.size = {6, 5, .1f};
        panel.color = {.75f, .75f, .75f};
        auto& lamp = scene.entities[1];
        lamp.id = 7;
        lamp.position = {2, -1, -2};
        lamp.light.kind = LightKind::Spot;
        lamp.light.intensity = 18;
        lamp.light.hideMesh = true;
        validate(scene);
        const auto original = serializeScene(scene);
        io.DisplaySize = {1422, 853};
        app.loaded(scene, {});
        app.select(lamp.id);
        frame();
        frame();
        expect(app.renderer.stats().localLights == 0 && app.renderer.stats().bloomPasses == 0,
               "A flat project should keep the authored light and bloom dormant");
        // A hidden emitter should expose the controls for its light before its mesh.
        typeNumber(1260, 277, "31.5");
        expect(app.scene.entities.at(1).light.intensity == 31.5f && app.history.size() == 1,
               "Edit intensity at the top of the hidden emitter inspector");
        typeNumber(1260, 314, "17.5");
        typeNumber(1260, 351, "31");
        typeNumber(1260, 413, "3.5");
        const auto& edited = app.scene.entities.at(1);
        expect(edited.light.inner == 17.5f && edited.light.outer == 31 && edited.rotation.y == 3.5f &&
                   edited.size == lamp.size && app.history.size() == 4 && !app.liveEdit,
               "Edit the spot half angles and orientation without touching mesh size");
        // Leave a redo available. A temporary view must preserve both directions of history.
        control(ImGuiKey_Z);
        expect(app.scene.entities.at(1).rotation == lamp.rotation && app.future.size() == 1,
               "Undo the last orientation change");
        const auto before = serializeScene(app.scene);
        const auto initial = app.renderer.pixels();
        const auto revision = app.revision;
        auto reference = app.scene;
        reference.dimension = Dimension::Layered;
        click(1340, 202);
        frame();
        frame();
        const auto& shot = app.lightingShot;
        expect(shot.texture && !shot.pending && shot.error.empty() && shot.width > 0 && shot.height > 0 &&
                   shot.stats.localLights == 1 && shot.stats.bloomPasses > 0,
               "A 2.5D preview should render the saved spot light and bloom");
        probe.compare(shot.texture.Get(), shot.width, shot.height, reference, 1);
        expect(app.scene.dimension == Dimension::Flat && serializeScene(app.scene) == before &&
                   app.renderer.stats().localLights == 0 && app.renderer.stats().bloomPasses == 0,
               "The preview must not replace the authored 2D camera or viewport");
        control(ImGuiKey_Z);
        key(ImGuiKey_Escape);
        frame();
        expect(!shot.texture && !shot.pending && app.selection == lamp.id && app.revision == revision &&
                   app.dirty && app.history.size() == 3 && app.future.size() == 1 &&
                   serializeScene(app.scene) == before && app.renderer.pixels() == initial,
               "Escape returns to the same 2D selection, frame and unsaved edits");
        control(ImGuiKey_Y);
        expect(app.scene.entities.at(1).rotation.y == 3.5f && app.history.size() == 4,
               "The modal preserved the pending redo");
        for (int i = 0; i < 4; ++i)
            control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == original,
               "Undo all light edits back to the original 2D camera and animation keys");
    }
    void bloomControls() {
        io.DisplaySize = {1422, 1100};
        auto drag = [&](int y) {
            mouse(1260, y);
            button(0, true);
            mouse(1274, y);
            mouse(1300, y);
            button(0, false);
            frame();
        };
        bool expand = true;
        auto check = [&](Dimension dimension, Style style, bool eligible) {
            Scene scene;
            scene.dimension = dimension;
            scene.style = style;
            scene.camera.position = {0, 0, -10};
            scene.environment.shadows = false;
            scene.environment.bloom = eligible ? 0.f : .25f;
            scene.environment.threshold = .75f;
            auto& box = scene.entities.emplace_back();
            box.id = 1;
            box.color = {1, 1, 1};
            box.emission = 5;
            app.loaded(scene, {});
            frame();
            frame();
            if (expand) {
                click(1200, 764); // Atmosphere and lens stays open across document changes.
                expand = false;
            }
            const auto before = serializeScene(scene);
            const auto initial = app.renderer.pixels();
            expect(app.renderer.stats().bloomPasses == 0 && app.renderer.stats().bloomBytes == 0,
                   "A disabled or bypassed bloom pass should allocate no bloom targets");
            drag(875); // Bloom
            drag(912); // Threshold
            const auto stats = app.renderer.stats();
            if (!eligible) {
                expect(stats.bloomPasses == 0 && stats.bloomBytes == 0 && app.renderer.pixels() == initial,
                       "Bypassed bloom must not alter the 2D or pixel-art viewport");
                expect(!app.dirty && app.history.empty() && serializeScene(app.scene) == before,
                       "Disabled bloom fields must preserve the authored strength and threshold");
                return;
            }
            expect(app.scene.environment.bloom > 0 && app.scene.environment.threshold > .75f &&
                       app.history.size() == 2 && !app.liveEdit,
                   "Edit bloom and its threshold in separate gestures");
            expect(stats.bloomPasses > 0 && stats.bloomBytes > 0 && app.renderer.pixels() != initial,
                   "The supported style must show bloom around an emissive box");
            control(ImGuiKey_Z);
            control(ImGuiKey_Z);
            expect(!app.dirty && serializeScene(app.scene) == before && app.renderer.pixels() == initial &&
                       app.renderer.stats().bloomBytes == 0,
                   "Undo restores the original scene, output and inactive bloom targets");
        };
        check(Dimension::Layered, Style::Clean, true);
        check(Dimension::Flat, Style::Realistic, false);
        check(Dimension::Layered, Style::Pixel16, false);
        check(Dimension::Space, Style::Pixel32, false);
        check(Dimension::Space, Style::Realistic, true);
    }
    void fieldEditing() {
        Files files;
        const auto path = utf8(files.scene.wstring());
        Scene scene;
        scene.style = Style::Clean;
        scene.environment.shadows = false;
        scene.entities.emplace_back().id = 1;
        saveScene(scene, path, false);
        app.loaded(loadScene(path), path);
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        frame();
        frame();
        click(390, 80); // Physics
        expect(app.workspace == 1, "Reach Physics through the workspace bar");
        click(1360, 85); // + Field
        expect(app.scene.fields.size() == 1 && app.selectedField() && app.fieldSelection == 1 &&
                   !app.selection && app.chosen.empty() && app.history.size() == 1,
               "Adding a field with the object's ID must select only the field");
        const auto original = *app.selectedField();
        expect(original.enabled && original.kind == FieldKind::InverseSquare &&
                   original.center == scene.camera.target,
               "New field starts as an active well at the camera target");
        typeNumber(1270, 240, "-125");
        auto repulsor = original;
        repulsor.strength = -125;
        expect(app.scene.fields.at(0) == repulsor && !app.liveEdit && app.history.size() == 2,
               "One signed strength edit must make one undo record and leave other parameters alone");
        expect(app.path == path, "Field editing retains the original save target");
        control(ImGuiKey_S);
        const auto saved = serializeScene(app.scene);
        expect(!app.dirty && serializeScene(loadScene(path)) == saved,
               "Ctrl+S must save the repulsor and the same-ID object together");
        control(ImGuiKey_Z);
        expect(app.dirty && app.scene.fields.at(0) == original, "Undo restores the original well");
        control(ImGuiKey_Y);
        expect(!app.dirty && serializeScene(app.scene) == saved, "Redo reaches the saved field revision");
        key(ImGuiKey_H);
        expect(!app.scene.fields.at(0).enabled && app.scene.entities.at(0).enabled && app.dirty,
               "H disables the selected field without hiding its same-ID object");
        control(ImGuiKey_Z);
        typeNumber(1270, 277, "0.25");
        expect(app.scene.fields.at(0).radius == .25f && app.scene.fields.at(0).feather == .25f &&
                   app.history.size() == 3 && !app.liveEdit,
               "Shrinking the radius must clamp its feather within one edit");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == saved, "Undo restores both radius and feather");
        control(ImGuiKey_D);
        expect(app.scene.fields.size() == 2 && app.selectedField() && app.fieldSelection != original.id &&
                   app.selectedField()->strength == -125 && app.scene.entities.size() == 1,
               "Ctrl+D must target the field and select a distinct source");
        const auto pair = serializeScene(app.scene);
        key(ImGuiKey_Delete);
        expect(!app.fieldSelection && serializeScene(app.scene) == saved && app.dirty,
               "Delete removes only the duplicate and keeps the new revision dirty");
        control(ImGuiKey_Z);
        expect(serializeScene(app.scene) == pair, "Undo restores the deleted field with its identity");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == saved,
               "Undoing both field actions returns to the saved document");
        auto search = [&](const char* query) {
            app.loaded(loadScene(path), path);
            frame();
            frame();
            control(ImGuiKey_F);
            io.AddInputCharactersUTF8(query);
            frame();
            frame();
            key(ImGuiKey_Enter);
            frame();
        };
        search("#1");
        expect(app.selection == 1 && !app.fieldSelection && app.chosen.size() == 1,
               "An exact ID shared with a field keeps the object search shortcut");
        search("InVeRsE");
        expect(app.fieldSelection == 1 && !app.selection && app.workspace == 1 && !app.dirty,
               "Enter selects the matching field by kind regardless of capitalization");
    }
    void fieldSimulation() {
        Scene scene;
        scene.style = Style::Clean;
        scene.environment.shadows = false;
        scene.dimension = Dimension::Layered;
        scene.camera = defaultCamera(scene.dimension);
        scene.physics.gravity = {};
        scene.physics.damping = 0;
        scene.physics.hz = 120;
        for (uint32_t id : {1u, 2u}) {
            auto& body = scene.entities.emplace_back();
            body.id = body.category = id;
            body.mask = 0; // Body collision masks do not gate the field.
            body.body = Body::Dynamic;
            body.position = {id == 1 ? -1.f : 1.f, 0, 12};
            body.velocity.z = 3;
        }
        auto& field = scene.fields.emplace_back();
        field.id = 1;
        field.kind = FieldKind::Directional;
        field.direction = {3, 4, 12};
        field.radius = 5;
        field.mask = 1;
        app.loaded(scene, {});
        app.select(1);
        frame();
        frame();
        click(66, 190); // Field row below Scene camera
        expect(app.workspace == 1 && app.fieldSelection == 1 && !app.selection && app.chosen.empty(),
               "Selecting a field in the hierarchy must leave object selection and enter Physics");
        click(1140, 166); // Enabled
        expect(!app.scene.fields.at(0).enabled, "The field checkbox is live before preview");
        control(ImGuiKey_Z);
        typeNumber(1270, 240, "-15");
        expect(app.scene.fields.at(0).strength == -15 && app.history.size() == 1,
               "Edit directional acceleration before starting a preview");
        const auto authored = serializeScene(app.scene);
        const auto revision = app.revision;
        // Two input frames give exactly one physics tick before Space pauses the copy.
        const auto priorStep = io.DeltaTime;
        io.DeltaTime = 1.f / 240;
        key(ImGuiKey_F5);
        key(ImGuiKey_Space);
        io.DeltaTime = priorStep;
        expect(app.simulating && app.paused && app.runtime.ticks() == 1 && app.preview.entities.size() == 2,
               "F5 and Space run one tick of the authored field on a copy");
        // The projected axis is (3/5, 4/5). One tick at -15 m/s² adds (-9, -12)/120 m/s.
        const auto& moved = app.preview.entities[0];
        expect(std::abs(moved.velocity.x + .075f) < 1e-6f && std::abs(moved.velocity.y + .1f) < 1e-6f &&
                   moved.velocity.z == 3 && moved.position.z == 12,
               "A layered field ignores depth and preserves depth motion");
        expect(app.preview.entities[1].velocity == scene.entities[1].velocity &&
                   app.preview.entities[1].position == scene.entities[1].position &&
                   app.runtime.physicsTotals().fieldContributions == 1,
               "Only the matching body category receives a field contribution");
        click(1140, 166); // Retry the same checkbox while paused.
        key(ImGuiKey_H);
        key(ImGuiKey_Delete);
        control(ImGuiKey_D);
        control(ImGuiKey_Z);
        expect(app.runtime.ticks() == 1 && app.preview.fields == app.scene.fields &&
                   serializeScene(app.scene) == authored && app.revision == revision &&
                   app.fieldSelection == 1,
               "Paused simulation blocks inspector, field shortcuts and undo");
        key(ImGuiKey_Escape);
        expect(!app.simulating && app.preview.fields.empty() && app.dirty && app.history.size() == 1 &&
                   serializeScene(app.scene) == authored,
               "Escape discards all simulated motion and preserves the authored edit");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == serializeScene(scene),
               "The field edit remains undoable after preview");

        scene.dimension = Dimension::Space;
        scene.camera = defaultCamera(scene.dimension);
        field.direction = {0, 0, 1};
        app.loaded(scene, {});
        app.selectField(field.id);
        const auto before = serializeScene(app.scene);
        app.changeDimension(Dimension::Flat);
        expect(!app.error.empty() && app.history.empty() && !app.dirty && app.fieldSelection == field.id &&
                   serializeScene(app.scene) == before,
               "Rejecting a depth-only direction must preserve camera, field, selection and history");
        app.error.clear();
    }
    void spriteColors(int left, int right) {
        if (!app.viewportError.empty() || !app.renderer.warning().empty())
            throw std::runtime_error("Sprite viewport failed. " + app.viewportError + app.renderer.warning());
        const auto pixels = app.renderer.pixels();
        // Probe the top-left quadrant of each quad, well clear of the selection outline.
        const double unit = app.viewHeight / 10.;
        const int y = int(app.viewHeight * .5 - unit * .5);
        auto check = [&](double x, int expected) {
            const auto column = int(app.viewWidth * .5 + x * unit);
            const size_t i = 4 * (size_t(y) * app.viewWidth + column);
            for (int channel = 0; channel < 3; ++channel) {
                const int target = (expected & (1 << channel)) ? 255 : 0;
                if (std::abs(int(pixels.at(i + channel)) - target) > 2) {
                    std::cerr << "Sprite sample at " << std::hexfloat << app.time << std::defaultfloat
                              << " s, pixel (" << column << ", " << y << "), channel " << channel
                              << " expected " << target << " and saw " << int(pixels.at(i + channel)) << '\n';
                    return false;
                }
            }
            return true;
        };
        expect(check(-2, left), "Left sprite must follow the shared hold without per-sprite changes");
        expect(check(1, right), "Right sprite must show the independently timed and mirrored quadrant");
    }
    void spritePlayback(const Files& files) {
        const auto png = utf8(files.sheet.wstring()), path = utf8(files.scene.wstring());
        const auto bytes = readBytes(png, 4096);
        const auto before = serializeScene(app.scene);
        const auto edits = app.history.size();
        app.select(8);
        frame();
        frame();
        if (app.grid)
            key(ImGuiKey_G);
        typeNumber(1270, 381, "-1000");
        expect(app.scene.entities.at(1).animation.speed == -100 && app.history.size() == edits + 1,
               "Direct numeric entry must respect the lower speed bound");
        control(ImGuiKey_Z);
        expect(serializeScene(app.scene) == before, "Undo the bounded speed without touching the clip");
        spriteColors(1, 1); // Both red.
        click(1142, 344);   // Flip X
        spriteColors(1, 2); // Right shows the green top-right quadrant.
        click(1220, 344);   // Flip Y
        spriteColors(1, 3); // Right now shows the yellow bottom-right quadrant.
        click(1290, 344);   // Loop off
        typeNumber(1270, 381, "-1");
        typeNumber(1270, 418, "0.75");
        const auto& left = app.scene.entities.at(0);
        const auto& right = app.scene.entities.at(1);
        expect(left.spriteClip == 42 && !left.flipX && !left.flipY && left.animation.speed == 1 &&
                   left.animation.offset == 0 && left.animation.loop,
               "Local overrides must leave the other user of a clip untouched");
        expect(right.spriteClip == 42 && right.flipX && right.flipY && right.animation.speed == -1 &&
                   right.animation.offset == .75f && !right.animation.loop && right.animation.clip == -1,
               "Independent sprite playback must not assign a model clip");
        expect(app.history.size() == edits + 5 && !app.liveEdit && app.dirty && app.path == path,
               "The five playback gestures each commit once and retain the save destination");
        const auto edited = serializeScene(app.scene);
        for (int i = 0; i < 5; ++i)
            control(ImGuiKey_Z);
        expect(serializeScene(app.scene) == before, "Undo local playback without reverting the shared hold");
        for (int i = 0; i < 5; ++i)
            control(ImGuiKey_Y);
        control(ImGuiKey_S);
        expect(!app.dirty && serializeScene(loadScene(path)) == edited && readBytes(png, 4096) == bytes,
               "Redo and save both sprite bindings without rewriting the source texture");
        click(1368, 270); // Clip
        click(1300, 302); // Full image
        const auto& full = app.scene.entities.at(1);
        expect(!full.spriteClip && full.flipX && full.flipY && app.scene.entities.at(0).spriteClip == 42 &&
                   app.scene.spriteClips.size() == 1 && app.dirty,
               "Detaching a sprite keeps its mirrors and leaves the other binding in place");
        click(1368, 270);
        click(1300, 327); // Existing clip
        expect(app.scene.entities.at(1).spriteClip == 42 && app.scene.spriteClips.size() == 1,
               "Assign the same clip again without duplicating its timeline");
        control(ImGuiKey_Z);
        expect(!app.scene.entities.at(1).spriteClip && app.dirty, "Undo reassignment to the full image");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == edited, "Undo detach to the saved shared binding");

        app.loaded(loadScene(path), path);
        app.switchWorkspace(2);
        auto sample = [&](double time, int a, int b) {
            app.seek(time);
            frame();
            expect(app.motion.sampleTime == time, "Cinematic scrubbing retains the requested double time");
            spriteColors(a, b);
        };
        // At 4 Hz cell 0 holds for two ticks, then cell 1 for one. The right
        // sprite runs backward from .75 s with both axes mirrored and no loop.
        sample(0, 1, 7); // Red, white.
        sample(.25, 1, 7);
        sample(std::nextafter(.5, 0.), 1, 3);
        sample(.5, 6, 3); // Cyan, yellow.
        sample(.75, 1, 3);
        sample(1, 1, 3);
        sample(.25, 1, 7); // Rewind after the nonlooping sprite has stopped.
        expect(!app.dirty && app.history.empty() && serializeScene(app.scene) == edited,
               "Seeking the saved sequence cannot change its authored values");
    }
    void spriteStorage(const Files& files) {
        const auto sheet = utf8(files.sheet.wstring()), linked = utf8(files.linked.wstring());
        auto scene = loadScene(utf8(files.scene.wstring()));
        auto single = scene;
        single.entities.resize(1);
        single.entities.front().position.x = 10000;
        single.entities.front().spriteClip = 0;
        single.spriteClips.push_back({77, "Three columns", 3, 1, 4});
        app.loaded(single, {});
        app.select(7);
        frame();
        frame();
        int w, h;
        expect(!app.renderer.spriteView(sheet, w, h) && !app.renderer.stats().visible,
               "An offscreen sprite starts with no resident image");
        const auto before = serializeScene(app.scene);
        expect(!app.assignSpriteClip(app.scene.entities.front(), 77) && !app.dirty && app.history.empty() &&
                   app.selection == 7 && serializeScene(app.scene) == before,
               "A cold 16-pixel image rejects three columns before assignment");
        expect(app.assignSpriteClip(app.scene.entities.front(), 42) && app.history.size() == 1 &&
                   app.scene.entities.front().spriteClip == 42 && !app.renderer.spriteView(sheet, w, h),
               "A compatible offscreen binding needs no GPU upload");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == before, "Undo restores the offscreen full image");

        // The visible 16-pixel sheet accepts four columns. The unseen 10-pixel sheet does not.
        savePNG({10, 8, std::vector<uint8_t>(10 * 8 * 4, 255)}, linked);
        auto& other = scene.entities.at(1);
        other.path = linked;
        other.position.x = 10000;
        app.loaded(scene, {});
        app.select(7);
        frame();
        frame();
        const auto shared = serializeScene(app.scene);
        expect(app.renderer.spriteView(sheet, w, h) && !app.renderer.spriteView(linked, w, h),
               "Only the selected sprite has a resident image before the shared edit");
        click(1336, 307); // Edit sheet
        frame();
        typeNumber(970, 218, "4");
        click(1038, 701); // Apply
        expect(!app.spriteEdit.error.empty() && app.spriteEdit.clip.columns == 4 && !app.dirty &&
                   app.history.empty() && app.selection == 7 && !app.renderer.spriteView(linked, w, h) &&
                   serializeScene(app.scene) == shared,
               "Reject an incompatible shared grid on a never-visible user without changing the scene");
        key(ImGuiKey_Escape);
        frame();
    }
    void spriteEditing() {
        Files files;
        const auto png = utf8(files.sheet.wstring()), path = utf8(files.scene.wstring());
        saveScene(spriteFixture(png), path, false);
        const auto imageBytes = readBytes(png, 4096), sceneBytes = readBytes(path, 65536);
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        app.loaded(loadScene(path), path);
        app.select(7);
        frame();
        frame();
        const auto before = serializeScene(app.scene);
        auto openSheet = [&]() {
            click(1336, 307); // Edit sheet
            frame();
            expect(app.spriteEdit.clip == app.scene.spriteClips.at(0),
                   "Open a fresh draft from the selected shared clip");
        };
        openSheet();
        typeNumber(970, 399, "2"); // Hold the first frame.
        expect(app.spriteEdit.clip.frames.at(0).ticks == 2 && serializeScene(app.scene) == before,
               "A draft hold must not affect either sprite before Apply");
        typeNumber(970, 218, "3"); // The 16-pixel sheet cannot be split into three columns.
        click(1038, 701);
        expect(!app.spriteEdit.error.empty() && app.history.empty() && !app.dirty &&
                   serializeScene(app.scene) == before && readBytes(path, 65536) == sceneBytes,
               "An incompatible grid stays in the draft without changing history or the saved file");
        key(ImGuiKey_Escape);
        frame();
        expect(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                   app.history.empty() && !app.dirty && app.selection == 7,
               "Escape discards the invalid sheet and returns to the original sprite");
        openSheet();
        typeNumber(970, 399, "2");
        auto edited = app.scene;
        edited.spriteClips.at(0).frames.at(0).ticks = 2;
        click(1038, 701);
        expect(app.history.size() == 1 && app.dirty && !app.liveEdit &&
                   serializeScene(app.scene) == serializeScene(edited),
               "Apply changes only the shared hold and commits it in one undo step");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == before, "Undo the entire shared edit");
        control(ImGuiKey_Y);
        expect(app.dirty && serializeScene(app.scene) == serializeScene(edited),
               "Redo restores the shared clip without changing either reference");
        app.select(8);
        control(ImGuiKey_L);
        expect(app.scene.entities.at(1).locked, "Lock the other user of the shared clip");
        const auto locked = serializeScene(app.scene);
        app.select(7);
        frame();
        frame();
        openSheet();
        typeNumber(970, 399, "3");
        click(1038, 701); // Apply
        expect(!app.spriteEdit.error.empty() && app.history.size() == 2 &&
                   serializeScene(app.scene) == locked,
               "A locked user prevents an indirect timing change through another sprite");
        click(510, 701);  // Make a copy
        click(1038, 701); // Apply
        const auto copyId = app.scene.entities.at(0).spriteClip;
        expect(copyId && copyId != 42 && app.scene.entities.at(1).spriteClip == 42 &&
                   app.scene.entities.at(1).locked && app.scene.spriteClips.size() == 2 &&
                   app.scene.spriteClips.at(0) == edited.spriteClips.at(0) &&
                   app.scene.spriteClips.at(1).id == copyId &&
                   app.scene.spriteClips.at(1).frames.at(0).ticks == 3 && app.history.size() == 3,
               "Make a copy keeps the rejected draft local to the editable sprite");
        control(ImGuiKey_Z);
        expect(serializeScene(app.scene) == locked, "One undo removes the copy and restores the binding");
        control(ImGuiKey_Z);
        expect(serializeScene(app.scene) == serializeScene(edited), "A separate undo restores the lock");
        spritePlayback(files);
        spriteStorage(files);
        expect(readBytes(png, 4096) == imageBytes, "Authoring and playback must preserve every source byte");
        Scene library;
        auto& clip = library.spriteClips.emplace_back();
        clip.id = 2;
        clip.name = std::string(64, 'S');
        clip.frames.resize(128);
        app.loaded(library, {});
        frame();
        frame();
        control(ImGuiKey_P);
        frame();
        io.AddInputCharactersUTF8("unused sprite");
        frame();
        key(ImGuiKey_Enter);
        frame();
        frame();
        expect(app.unusedClips.rows == std::vector<size_t>{0} && !app.unusedClips.id,
               "Unused clips remain reachable after every sprite has been removed");
        click(715, 335);
        click(820, 583);
        expect(app.scene.spriteClips.empty() && app.history.size() == 1 && app.dirty,
               "The cleanup dialog removes only the selected unused clip");
        expect(app.historyBytes >= sizeof(Scene) + sizeof(SpriteClip) + clip.name.size() +
                                       clip.frames.size() * sizeof(SpriteFrame),
               "The undo budget must include clip names and explicit frame storage");
        control(ImGuiKey_Z);
        expect(!app.dirty && app.scene.spriteClips == library.spriteClips,
               "Undo restores the complete clip in a document without sprites");
    }
    void submitProject(const ProjectFiles& files) {
        const auto& dialog = app.project;
        expect(dialog.active && !dialog.report && !app.packaging() &&
                   dialog.name == utf8(files.output.filename().wstring()) &&
                   fs::equivalent(localFile(dialog.parent), files.folder),
               "Publish only to the fresh test directory");
        mouse(826, 599); // Create folder
        button(0, true);
        button(0, false);
        // Check before the next frame polls the job, even if the small export has already finished.
        expect(app.packaging() && !app.startProject(), "The running export must reject a second submission");
        // Model an Escape press queued during copying, delivered on the first frame with a ready result.
        // Waiting here leaves the future intact for the editor to consume in its normal frame loop.
        if (dialog.job.wait_for(std::chrono::seconds(30)) != std::future_status::ready)
            throw std::runtime_error("The editor did not receive the portable export result");
        io.AddKeyEvent(ImGuiKey_Escape, true);
        frame();
        expect(ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !app.packaging() && dialog.active,
               "Escape queued during export must leave the just-received result visible");
        io.AddKeyEvent(ImGuiKey_Escape, false);
        frame();
    }
    void portableProject() {
        ProjectFiles files;
        const auto path = utf8(files.scene.wstring()), image = utf8(files.sheet.wstring());
        const auto fallback = utf8(files.linked.wstring());
        auto source = spriteFixture(image);
        // The inactive fallback must travel too, but only the displayed map uses the two-column grid.
        savePNG({9, 8, std::vector<uint8_t>(9 * 8 * 4, 255)}, fallback);
        auto& surface = source.materials.emplace_back();
        surface.id = 11;
        surface.albedo = image;
        surface.unlit = true;
        source.entities.front().material = surface.id;
        source.entities.front().path = fallback;
        source.entities.front().spriteClip = 0;
        auto& right = source.entities.back();
        setTransformKey(right, 0);
        right.position.x = 2;
        setTransformKey(right, .5f);
        right.position.x = 1.5f;
        saveScene(source, path, false);
        const auto disk = readBytes(path, 65536), pixels = readBytes(image, 4096);
        const auto original = readBytes(fallback, 4096);
        const auto stamp = fs::last_write_time(files.scene);
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        app.loaded(loadScene(path), path);
        expect(app.assignSpriteClip(app.scene.entities.front(), 42) &&
                   app.scene.entities.front().spriteClip == 42 && app.history.size() == 1,
               "The displayed 16-pixel albedo accepts two columns despite a 9-pixel inactive fallback");
        app.select(8);
        frame();
        frame();
        click(1142, 344); // Keep an unsaved horizontal mirror and a redoable vertical mirror.
        click(1220, 344);
        control(ImGuiKey_Z);
        app.switchWorkspace(2);
        app.select(8);
        app.seek(.25);
        frame();
        frame();
        expect(app.dirty && app.history.size() == 2 && app.future.size() == 1 &&
                   app.scene.entities.at(1).flipX && !app.scene.entities.at(1).flipY &&
                   app.scene.entities.at(1).position.x == 1.5f &&
                   app.motion.entities.at(1).position.x == 1.75f,
               "Start export with an unsaved change and a distinct sampled pose");
        spriteColors(6, 5); // Cyan on the left, mirrored magenta on the right.
        const auto authored = serializeScene(app.scene), pose = serializeScene(app.motion);
        const auto revision = app.revision, saved = app.savedRevision;
        const auto preview = app.renderer.pixels();
        auto unchanged = [&] {
            expect(app.path == path && app.sourceRecorded && app.revision == revision &&
                       app.savedRevision == saved && app.dirty && app.history.size() == 2 &&
                       app.future.size() == 1 && serializeScene(app.scene) == authored,
                   "Export must preserve the unsaved scene, path and both history branches");
            expect(app.workspace == 2 && app.selection == 8 && app.chosen.size() == 1 &&
                       app.chosen.contains(8) && app.time == .25 && serializeScene(app.motion) == pose,
                   "Export must preserve the selected sprite and cinematic playhead");
            expect(readBytes(path, 65536) == disk && fs::last_write_time(files.scene) == stamp,
                   "Export must never save the source document as a side effect");
        };

        control(ImGuiKey_P);
        frame();
        io.AddInputCharactersUTF8("Portable project");
        frame();
        key(ImGuiKey_Enter);
        frame();
        frame();
        auto& dialog = app.project;
        expect(dialog.active && fs::equivalent(localFile(dialog.parent), files.folder),
               "The portable project command uses the source scene's parent directory");
        expect(wide(dialog.parent).size() >= ProjectFiles::minimumParent &&
                   dialog.parent == utf8(files.folder.wstring()),
               "The shortened path label must preserve the complete long parent for export");
        const auto name = utf8(files.output.filename().wstring());
        click(750, 327); // Folder name
        control(ImGuiKey_A);
        io.AddInputCharactersUTF8(name.c_str());
        frame();
        click(724, 459); // Sequence
        expect(dialog.name == name && dialog.mode == PlaybackMode::Sequence,
               "Enter a Unicode project name and choose sequence playback");
        control(ImGuiKey_Z);
        control(ImGuiKey_S);
        app.import(image); // A shell drop arrives outside the ImGui shortcut handlers.
        unchanged();

        // The fallback is absent from the displayed material but must still travel with the sprite.
        fs::rename(files.linked, files.offline);
        submitProject(files);
        expect(dialog.active && !dialog.report && dialog.name == name &&
                   dialog.mode == PlaybackMode::Sequence && dialog.error.find("Left") != std::string::npos &&
                   dialog.error.find("Link") != std::string::npos,
               "An inline export failure must identify the missing fallback and keep the retry settings");
        const std::array expected{files.scene, files.sheet, files.offline};
        std::vector<fs::path> remaining;
        for (const auto& entry : fs::directory_iterator(files.folder))
            remaining.push_back(entry.path());
        expect(std::is_permutation(remaining.begin(), remaining.end(), expected.begin(), expected.end()),
               "A failed export must leave only the source scene and two images");
        unchanged();
        fs::rename(files.offline, files.linked);
        submitProject(files);
        expect(dialog.active && dialog.error.empty() && dialog.report && fs::is_directory(files.output) &&
                   fs::equivalent(localFile(dialog.destination), files.output),
               "Retry in the same dialog publishes the restored project");
        uint64_t total = 0;
        for (const auto& entry : fs::recursive_directory_iterator(files.output))
            if (entry.is_regular_file())
                total += entry.file_size();
        expect(dialog.report->assets == 2 && dialog.report->references == 3 &&
                   dialog.report->assetBytes == pixels.size() + original.size() &&
                   dialog.report->bytes == total,
               "The UI report counts the repeated sheet once and includes all published bytes");
        key(ImGuiKey_Escape);
        frame();
        expect(!dialog.active && !app.packaging(), "Dismiss the completed export without opening a shell");
        unchanged();
        control(ImGuiKey_Y);
        expect(app.scene.entities.at(1).flipY, "A pre-export redo remains usable");
        control(ImGuiKey_Z);
        unchanged();

        auto outputPath = [&](const char* relative) { return utf8((files.output / relative).wstring()); };
        const auto mode = readBytes(outputPath("playback.txt"), 64);
        expect(std::string(mode.begin(), mode.end()) == "sequence\n" &&
                   fs::file_size(files.output / "MeridianPlayer.exe") > 0 &&
                   fs::file_size(files.output / "licenses" / "cgltf-LICENSE.txt") > 0 &&
                   fs::file_size(files.output / "licenses" / "json-LICENSE.txt") > 0,
               "The export contains the player, both licenses and exact sequence marker");
        expect(readBytes(image, 4096) == pixels && readBytes(fallback, 4096) == original,
               "Successful export must preserve both source images");
        fs::rename(files.linked, files.offline);
        fs::rename(files.sheet, files.held);
        app.renderer.clearAssets();
        const auto bundled = loadScene(outputPath("main.meridian"));
        const auto& first = bundled.entities.at(0).path;
        const auto& second = bundled.entities.at(1).path;
        expect(readBytes(first, 4096) == original && readBytes(second, 4096) == pixels &&
                   bundled.materials.at(0).albedo == second &&
                   fs::equivalent(localFile(first).parent_path(), files.output / "assets") &&
                   fs::equivalent(localFile(second).parent_path(), files.output / "assets"),
               "Both packaged images resolve inside the project with the originals offline");
        auto normalized = bundled;
        normalized.entities.at(0).path = fallback;
        normalized.entities.at(1).path = normalized.materials.at(0).albedo = image;
        expect(serializeScene(normalized) == authored,
               "Export the authored unsaved scene without baking in the paused cinematic pose");
        Playback player(bundled, PlaybackMode::Sequence);
        expect(player.scene().entities.at(1).position.x == 1.5f, "Packaged playback starts at the first key");
        player.seek(.25);
        app.renderer.draw(player.scene(), app.viewWidth, app.viewHeight, false);
        spriteColors(6, 5);
        expect(player.scene().entities.at(1).position.x == 1.75f && app.renderer.pixels() == preview,
               "Packaged playback recovers the original viewport pixels from its own files");
    }
    void openActions() {
        control(ImGuiKey_P);
        frame();
        io.AddInputCharactersUTF8("Input actions");
        frame();
        key(ImGuiKey_Enter);
        frame();
        frame();
        expect(app.actionEdit.active && app.actionEdit.revision == app.revision,
               "Open Input actions from the command palette on the active revision");
    }
    void actionName(const char* name) {
        click(861, 250);
        control(ImGuiKey_A);
        io.AddInputCharactersUTF8(name);
        frame();
    }
    void responseBottom() {
        mouse(1270, 540);
        io.AddMouseWheelEvent(0, -32);
        frame();
        frame();
    }
    Scene authorActions() {
        Files files;
        const auto path = utf8(files.scene.wstring());
        const auto initial = actionFixture();
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        app.loaded(initial, {});
        app.select(11);
        frame();
        frame();
        openActions();
        auto& draft = app.actionEdit;
        expect(draft.rows.empty(), "A new scene starts without actions");
        click(446, 250); // Add action
        actionName("Drive Ω");
        key(ImGuiKey_F5);
        expect(draft.active && draft.rows.size() == 1 && draft.rows[0].name == "Drive Ω" &&
                   !app.simulating && !app.dirty,
               "Typing a Unicode name and pressing F5 in a draft must leave the scene idle");
        const auto id = draft.rows.front().id;
        click(1009, 293); // Cancel the nested picker without cancelling the draft.
        frame();
        key(ImGuiKey_Escape);
        expect(draft.active && draft.rows.front().bindings.empty(), "Escape closes only the binding picker");
        auto bind = [&](const char* search, bool pad) {
            click(1009, 293);
            if (pad)
                click(811, 260);
            click(711, 297);
            io.AddInputCharactersUTF8(search);
            frame();
            key(ImGuiKey_Enter);
            frame();
        };
        bind("right", false);
        bind("space", false);
        bind("right", true);
        const Action action{id, "Drive Ω", {"Right", "Space", "PadRight"}};
        expect(id && draft.active && draft.rows == std::vector<Action>{action} && app.scene.actions.empty(),
               "The keyboard and pad lists bind separate buttons without modifying the scene");
        click(995, 658); // Apply
        expect(!draft.active && app.scene.actions == std::vector<Action>{action} &&
                   app.history.size() == 1 && app.dirty,
               "A complete action and all three bindings apply in one edit");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == serializeScene(initial),
               "Undo restores the empty catalog");
        control(ImGuiKey_Y);
        expect(app.scene.actions == std::vector<Action>{action}, "Redo keeps the assigned action ID");
        app.switchWorkspace(1);
        responseBottom();
        click(1200, 752); // Add response
        const std::vector<Response> emptyHeld{{id, ResponseKind::Accelerate, {}}};
        expect(app.scene.entities.front().responses == emptyHeld,
               "The first response targets the selected action as an acceleration");
        responseBottom();
        typeNumber(1185, 718, "6");
        const std::vector<Response> held{{id, ResponseKind::Accelerate, {6, 0, 0}}};
        expect(app.scene.entities.front().responses == held && app.history.size() == 3,
               "Enter a world X acceleration in the planar response inspector");
        const auto before = serializeScene(app.scene);
        openActions();
        click(446, 585); // Delete action is unavailable while linked.
        expect(draft.rows == std::vector<Action>{action} && draft.users.at(id).size() == 1,
               "The referenced action cannot be deleted from its linked body");
        actionName("Drive ## Δ");
        click(995, 658);
        auto renamed = action;
        renamed.name = "Drive ## Δ";
        expect(!draft.active && app.scene.actions == std::vector<Action>{renamed} &&
                   app.scene.entities.front().responses == held && app.history.size() == 4,
               "A rename containing ImGui punctuation preserves the action ID and response");
        const auto authored = serializeScene(app.scene);
        control(ImGuiKey_Z);
        expect(serializeScene(app.scene) == before, "Undo only the action rename");
        control(ImGuiKey_Y);
        saveScene(app.scene, path, false);
        auto reopened = loadScene(path);
        expect(serializeScene(reopened) == authored && reopened.actions.front().id == id &&
                   reopened.entities.front().responses == held,
               "The renamed action and its response survive redo, save and reopen");
        return reopened;
    }
    void lockedActions(Scene scene) {
        auto locked = scene.entities.front();
        locked.id = 12;
        locked.name = "Locked witness";
        locked.enabled = false;
        locked.locked = true;
        scene.entities.push_back(locked);
        app.loaded(scene, {});
        app.select(11);
        frame();
        frame();
        openActions();
        const auto id = scene.actions.front().id;
        auto& draft = app.actionEdit;
        expect(draft.users.at(id).size() == 2 && draft.users.at(id).front() == 1,
               "A disabled locked user remains linked and is identified before the editable user");
        actionName("Blocked change");
        click(1020, 328); // Remove the first binding
        click(446, 585);  // Delete action
        click(1009, 293); // Add binding
        expect(draft.rows == scene.actions, "Locked uses disable name, binding and deletion controls");
        click(995, 658);
        expect(!draft.active && !app.dirty && app.history.empty() &&
                   serializeScene(app.scene) == serializeScene(scene),
               "No nested picker or edit survives applying an unchanged locked action");
        app.select(12);
        app.switchWorkspace(1);
        responseBottom();
        typeNumber(1185, 718, "-9");
        expect(!app.addResponse(app.scene.entities.back()) && !app.dirty && app.history.empty() &&
                   serializeScene(app.scene) == serializeScene(scene),
               "Locked body response values and counts stay fixed");
    }
    void responseConflicts() {
        auto scene = actionFixture();
        scene.actions = {{41, "First", {"Right"}}, {73, "Second", {"Space"}}, {95, "Third", {"PadA"}}};
        scene.entities.front().responses = {{41, ResponseKind::Accelerate, {6, -3, 11}},
                                            {73, ResponseKind::Accelerate, {-8, 2, 0}},
                                            {41, ResponseKind::OnPress, {2, 0, 0}}};
        const auto before = serializeScene(scene);
        app.loaded(scene, {});
        app.select(11);
        app.switchWorkspace(1);
        frame();
        responseBottom();
        auto popup = [] {
            return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        };
        auto first = [&] { return app.scene.entities.front().responses.at(0); };
        click(1380, 594); // Action
        expect(popup(), "Open the action selector for the first response");
        click(1240, 662); // Second already has a held response.
        expect(popup() && !app.dirty && app.history.empty() && serializeScene(app.scene) == before,
               "An occupied action must not silently convert acceleration into a velocity change");
        click(1240, 696); // Third has a free held slot.
        expect(!popup() && first() == Response{95, ResponseKind::Accelerate, {6, -3, 11}} &&
                   app.history.size() == 1,
               "A free action changes only the reference and retains the stored depth");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == before, "Undo the reassignment");
        click(1380, 656); // Response
        expect(popup(), "Open the trigger selector on the restored action");
        click(1240, 724); // OnPress is already assigned.
        expect(popup() && !app.dirty && app.future.size() == 1 && serializeScene(app.scene) == before,
               "A duplicate trigger leaves both the vector units and redo branch untouched");
        click(1240, 758); // OnRelease is available.
        expect(!popup() && first() == Response{41, ResponseKind::OnRelease, {6, -3, 11}} &&
                   app.history.size() == 1 && app.future.empty(),
               "An explicit free trigger commits exactly one change");
        control(ImGuiKey_Z);
        expect(!app.dirty && serializeScene(app.scene) == before, "Undo restores acceleration units");
    }
    void heldAction(const Scene& authored) {
        app.loaded(authored, {});
        app.select(11);
        frame();
        frame();
        const auto document = serializeScene(app.scene);
        const auto revision = app.revision;
        const auto& name = authored.actions.front().name;
        expect(!app.window && !app.simulationKey(VK_SPACE, 0, true) && app.simulationBound("Space"),
               "The headless editor leaves bound keys available to the UI outside simulation");
        key(ImGuiKey_F5);
        expect(app.simulating && !app.paused && app.simulationKey(VK_SPACE, 0, true),
               "Space routes to the reopened action while simulating");
        const auto start = app.runtime.ticks();
        // Also deliver Space through ImGui to exercise the shortcut guard on an already queued event.
        io.AddKeyEvent(ImGuiKey_Space, true);
        frame();
        expect(!app.paused && app.runtime.input.held(name) && !app.runtime.input.pressed(name),
               "A bound Space drives the body without toggling transport");
        expect(app.simulationKey(VK_SPACE, 1u << 30, true) && !app.runtime.input.pressed(name),
               "An OS repeat is consumed without adding a press");
        for (int i = 1; i < 10; ++i)
            frame();
        // Semi-implicit Euler. v(20) = 20 × 6 / 120, x(20) = (1 + ... + 20) × 6 / 120².
        const auto& moved = app.preview.entities.at(0);
        expect(app.runtime.ticks() == start + 20 && std::abs(moved.velocity.x - 1) < 1e-6f &&
                   std::abs(moved.position.x - .0875f) < 1e-6f && moved.position.y == 0,
               "Twenty held ticks produce 1 m/s and 0.0875 m along X");
        expect(app.simulationKey(VK_SPACE, 0, false), "Release the bound Space key");
        io.AddKeyEvent(ImGuiKey_Space, false);
        frame();
        expect(!app.paused && !app.runtime.input.held(name) && std::abs(moved.velocity.x - 1) < 1e-6f,
               "Releasing acceleration keeps the attained velocity");
        key(ImGuiKey_F5);
        expect(!app.simulating && app.preview.entities.empty() && !app.dirty && app.history.empty() &&
                   app.revision == revision && app.selection == 11 && serializeScene(app.scene) == document,
               "Stopping simulation discards the moved copy and retains the selected authored body");

        app.switchWorkspace(2);
        app.seek(0);
        frame();
        key(ImGuiKey_Space);
        expect(app.playing && !app.simulating && !app.simulationKey(VK_RIGHT, 1u << 24, true),
               "Space still starts Cinematic playback and an action key cannot drive it");
        frame();
        expect(app.time > 0 && app.motion.entities.front().position == Vec3{} &&
                   app.motion.entities.front().velocity == Vec3{},
               "A running sequence ignores simulation responses");
        key(ImGuiKey_Space);
        expect(!app.playing && serializeScene(app.scene) == document, "Space stops the unchanged sequence");
    }
    void actionEdges(Scene scene) {
        const auto id = scene.actions.front().id;
        const auto& name = scene.actions.front().name;
        scene.entities.front().responses = {{id, ResponseKind::OnPress, {2, 0, 0}},
                                            {id, ResponseKind::OnRelease, {-.5f, 0, 0}}};
        app.loaded(scene, {});
        const auto previous = io.DeltaTime;
        io.DeltaTime = 1.f / 240; // A key event can arrive half a tick before focus is lost.
        frame();
        frame();
        key(ImGuiKey_F5);
        key(ImGuiKey_F6);
        expect(app.simulating && app.paused && app.runtime.ticks() == 1,
               "F6 pauses the copy after exactly one idle tick");
        auto step = [&](float speed, const char* message) {
            const auto tick = app.runtime.ticks();
            key(ImGuiKey_F7);
            expect(app.paused && app.runtime.ticks() == tick + 1 &&
                       app.preview.entities.at(0).velocity == Vec3{speed, 0, 0},
                   message);
        };
        // Provide every sample explicitly. No keyboard state or controller is read from the desktop.
        auto neutral = [](unsigned slot, uint16_t& bits) {
            bits = 0;
            return slot == 1;
        };
        auto right = [](unsigned slot, uint16_t& bits) {
            bits = XINPUT_GAMEPAD_DPAD_RIGHT;
            return slot == 1;
        };
        auto unplugged = [](unsigned, uint16_t&) { return false; };
        uint64_t millis = 0;
        auto poll = [&](ButtonDevices::PadReader read) {
            millis += 16;
            app.devices.poll(app.runtime.input, millis, read);
        };
        const auto& input = app.runtime.input;
        constexpr uint32_t extended = 1u << 24, repeat = 1u << 30;
        poll(neutral);
        expect(app.simulationKey(VK_RIGHT, extended, true) && input.pressed(name),
               "An extended Right press waits for a simulation step");
        step(2, "A single press adds 2 m/s");
        poll(right);
        expect(app.simulationKey(VK_RIGHT, extended | repeat, true) && !input.pressed(name),
               "The second binding and keyboard repeats produce no new press");
        step(2, "Overlapping bindings keep the original velocity");
        expect(app.simulationKey(VK_RIGHT, extended, false) && input.held(name) && !input.released(name),
               "Releasing only the keyboard leaves the gamepad hold active");
        step(2, "A partial release has no impulse");
        poll(neutral);
        step(1.5f, "The final binding release subtracts 0.5 m/s once");
        expect(app.simulationKey(VK_SPACE, 0, true) && app.simulationKey(VK_SPACE, 0, false) &&
                   input.pressed(name) && input.released(name) && !input.held(name),
               "A tap between ticks records both edges without a hold");
        step(3, "One paused step consumes both edges of a short tap");
        step(3, "Repeated stepping does not replay the tap");

        key(ImGuiKey_F6);
        const auto resumed = app.runtime.ticks();
        expect(!app.paused && app.simulationKey(VK_RIGHT, extended, true), "Resume with keyboard input");
        poll(right);
        frame();
        expect(app.runtime.ticks() == resumed && input.pressed(name),
               "A pending press survives a partial tick before focus loss");
        io.AddFocusEvent(false);
        frame();
        expect(app.paused && app.runtime.ticks() == resumed && !input.held(name) && !input.pressed(name) &&
                   !input.released(name),
               "Focus loss cancels pending and held input silently before the next tick");
        io.AddFocusEvent(true);
        frame();
        poll(right);
        expect(app.simulationKey(VK_RIGHT, extended | repeat, true) && !input.held(name),
               "A still-down pad and a keyboard repeat cannot rearm after focus loss");
        step(3, "No impulse leaks across focus changes");
        poll(neutral);
        expect(app.simulationKey(VK_RIGHT, extended, false), "Clear the physical arrow after focus returns");
        step(3, "Returning both controls to neutral is silent");
        poll(right);
        step(5, "A fresh pad press works after neutral");
        poll(unplugged);
        step(5, "Disconnecting a held pad does not manufacture a release");

        key(ImGuiKey_F6);
        click(1168, 28); // Help
        frame();
        expect(app.simulating && app.paused && !app.simulationKey(VK_SPACE, 0, true),
               "An open help dialog pauses simulation and keeps bound keys for the UI");
        key(ImGuiKey_F5);
        key(ImGuiKey_Escape);
        step(5, "Modal F5 and Space cannot stop the simulation or leak a pending impulse");
        key(ImGuiKey_F5);
        io.DeltaTime = previous;
        expect(!app.simulating && !app.dirty && serializeScene(app.scene) == serializeScene(scene),
               "Stepping, pausing and input changes leave the authored responses and body intact");
    }
    void run(ID3D11Device* device, ID3D11DeviceContext* context) {
        app.init(nullptr, device, context);
        io.DisplaySize = {1422, 853};
        io.DeltaTime = 1.f / 60;
        io.IniFilename = io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        transforms();
        history();
        fileSafety();
        interactions();
        navigation();
        displayTransitions();
        viewportClicks();
        materialInspector();
        environmentInspector();
        PreviewProbe probe(device, context);
        stillPreview(probe);
        lightInspector(probe);
        bloomControls();
        fieldEditing();
        fieldSimulation();
        spriteEditing();
        portableProject();
        const auto authored = authorActions();
        lockedActions(authored);
        responseConflicts();
        heldAction(authored);
        actionEdges(authored);
    }
};
} // namespace meridian

int main() {
    using Microsoft::WRL::ComPtr;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    int result = 0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                 &device, nullptr, &context))) {
        CoUninitialize();
        return 2;
    }
    ImGui::CreateContext();
    ImGui_ImplDX11_Init(device.Get(), context.Get());
    try {
        meridian::StudioChecks{}.run(device.Get(), context.Get());
        std::cout << meridian::checks << " independent workbench checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << "Workbench check " << meridian::checks + 1 << " failed. " << e.what() << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
