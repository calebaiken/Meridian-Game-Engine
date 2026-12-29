// Editor QA. Independent of the builder's checks and captured images.
#include "editor/studio.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include <array>
#include <chrono>
#include <cmath>
#include <d3d11.h>
#include <iostream>
#include <numbers>
#include <wrl/client.h>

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
    fs::path folder = fs::current_path() / (L"qa-editor-" + std::to_wstring(GetCurrentProcessId()));
    fs::path scene = folder / L"Editor Δ.meridian";
    Files() { expect(fs::create_directory(folder), "Fresh destination for the save checks"); }
    ~Files() {
        std::error_code ec;
        fs::remove(scene, ec);
        fs::remove(folder, ec);
    }
};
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
