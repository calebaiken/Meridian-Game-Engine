// Native inspector checks for automatic curve detail. Calculate the expected
// mesh independently from ideal triangle planes in an orthographic view.
#include "editor/studio.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_internal.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace meridian {
namespace {
int checks = 0;
const char* phase = "Startup";
constexpr uint32_t primary = 73;
void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
    ++checks;
}
struct Files {
    fs::path folder = fs::current_path() / (L"qa-detail-" + std::to_wstring(GetCurrentProcessId()));
    fs::path file = folder / L"Curves Ω.meridian";
    std::string name = utf8(file.wstring());
    Files() { expect(fs::create_directory(folder), "Create an exclusive test directory"); }
    ~Files() {
        std::error_code ec;
        fs::remove(file, ec);
        fs::remove(folder, ec);
    }
};
Scene fixture(Shape shape, float budget = 0) {
    Scene scene;
    scene.style = Style::Clean;
    scene.dimension = Dimension::Space;
    scene.camera = {{0, 0, -10}, {}, 45, 8, CameraView::TopDown};
    scene.environment.shadows = false;
    auto& e = scene.entities.emplace_back();
    e.id = primary;
    e.name = "Detail probe";
    e.shape = shape;
    e.segments = shape == Shape::Sphere ? 17 : 23;
    e.size = {2, 2, 2};
    e.castShadow = false;
    e.detailPixels = budget;
    return scene;
}

using Point = std::array<double, 3>;
double gap(Shape shape, int n) {
    if (shape == Shape::Cylinder)
        return 1 - std::cos(std::numbers::pi / n);
    // Each latitude band is rotationally symmetric. The two triangles in a
    // sector have the same plane. Its distance from the origin is the altitude
    // of the tetrahedron formed with the sphere center.
    const int rows = (n + 1) / 2;
    auto vertex = [&](int row, int col) {
        double a = row * std::numbers::pi / rows, b = 2 * col * std::numbers::pi / n;
        return Point{std::sin(a) * std::cos(b), std::cos(a), std::sin(a) * std::sin(b)};
    };
    double radius = 1;
    for (int i = 0; i < rows; ++i) {
        const auto p = vertex(i, 0);
        auto u = vertex(i + 1, 0), v = vertex(i ? i : 1, 1);
        for (int k = 0; k < 3; ++k) {
            u[k] -= p[k];
            v[k] -= p[k];
        }
        const auto x = u[1] * v[2] - u[2] * v[1], y = u[2] * v[0] - u[0] * v[2],
                   z = u[0] * v[1] - u[1] * v[0];
        const auto altitude = std::abs(x * p[0] + y * p[1] + z * p[2]) / std::hypot(x, y, z);
        radius = std::min(radius, altitude);
    }
    return 1 - radius;
}
int choice(Shape shape, int height, float span, float budget) {
    // One-metre radius, orthographic output. The published grid margin is
    // dimensionless. None of the probes lies on a rounding threshold.
    for (int n : {6, 8, 12, 16, 20, 24, 32, 40, 48, 64, 96, 128})
        if ((gap(shape, n) + .000002) * height / span <= budget)
            return n;
    return 0; // The finite bound exceeds the budget at 128.
}
uint64_t triangles(Shape shape, int n) {
    return shape == Shape::Cylinder ? 4 * n : 2 * n * ((n + 1) / 2 - 1);
}
} // namespace

struct StudioChecks {
    Studio app;
    ImGuiIO& io = ImGui::GetIO();
    Entity& object() { return app.scene.entities.front(); }
    std::string frame(bool text = false) {
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        // Capture labels in memory without expanding sections or using the clipboard.
        if (text)
            ImGui::LogToBuffer(0);
        app.frame(io.DeltaTime);
        std::string labels;
        if (text) {
            labels = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
        }
        ImGui::Render();
        if (!app.error.empty() || !app.viewportError.empty() || !app.renderer.warning().empty())
            throw std::runtime_error(app.error + app.viewportError + app.renderer.warning());
        return labels;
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
    void load(const Scene& scene, const std::string& path = {}) {
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        app.loaded(scene, path);
        app.select(primary);
        frame();
        key(ImGuiKey_G);
        frame();
        expect(!app.dirty && app.history.empty() && app.future.empty() && !app.grid &&
                   app.selection == primary && serializeScene(app.scene) == serializeScene(scene),
               "Select the curve without changing the loaded document");
    }
    bool hover(const char* label, const char* scope = nullptr) {
        auto* window = ImGui::FindWindowByName("Properties");
        if (!window)
            throw std::runtime_error("Missing inspector");
        const auto seed = scope ? ImHashStr(scope, 0, window->ID) : window->ID;
        const auto id = ImHashStr(label, 0, seed);
        const float y = scope ? 536.f : 499.f;
        for (int i = 0; i < 17; ++i) {
            io.AddMousePosEvent(window->InnerRect.Max.x - 65, y + (i % 2 ? -13.f : 13.f) * ((i + 1) / 2));
            frame();
            if (ImGui::GetCurrentContext()->HoveredId == id)
                return true;
        }
        return false;
    }
    void click() {
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    void mode(bool automatic) {
        auto expected = app.scene;
        const auto history = app.history.size();
        expected.entities.front().detailPixels = automatic ? 1.f : 0.f;
        expect(hover("##curveDetail"), "The selected curve has a Detail combo in Properties");
        click();
        expect(!ImGui::GetCurrentContext()->OpenPopupStack.empty(), "Click opens the detail modes");
        key(automatic ? ImGuiKey_DownArrow : ImGuiKey_UpArrow);
        key(ImGuiKey_Enter);
        frame();
        expect(ImGui::GetCurrentContext()->OpenPopupStack.empty() && app.history.size() == history + 1 &&
                   app.future.empty() && app.dirty && app.selection == primary &&
                   serializeScene(app.scene) == serializeScene(expected),
               "Changing detail mode preserves the exact manual count and edits only the pixel budget");
    }
    void number(const char* name, const char* text) {
        const auto history = app.history.size();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        expect(hover("##value", name), "The requested detail field is visible");
        click();
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        io.AddInputCharactersUTF8(text);
        frame();
        key(ImGuiKey_Enter);
        frame();
        expect(!app.liveEdit && app.history.size() == history + 1 && app.dirty,
               "Completing numeric input commits exactly one edit");
    }
    void inactive() {
        const auto curves = app.renderer.stats().curves;
        expect(!curves.selectedId && !curves.selectedSegments && !curves.selectedClipped &&
                   !curves.selectedSaturated,
               "Clear the previous selection's adaptive detail report");
    }
    void fixed() {
        inactive();
        const auto& e = object();
        expect(e.detailPixels == 0 && app.renderer.stats().triangles == triangles(e.shape, e.segments),
               "Fixed mode submits the exact authored topology, including odd segment counts");
    }
    int adaptive(bool inspector = true) {
        const auto& e = object();
        const auto stats = app.renderer.stats();
        const auto& c = stats.curves;
        const int n = choice(e.shape, app.viewHeight, app.scene.camera.span, e.detailPixels);
        expect(n && c.selectedId == e.id && c.selectedSegments == n && !c.selectedClipped &&
                   !c.selectedSaturated,
               "The selected adaptive count matches the independent geometric estimate");
        expect(stats.triangles == triangles(e.shape, n) && stats.instances == 1 &&
                   app.renderer.pick(app.scene, .5f, .5f) == e.id,
               "The submitted topology and center pick agree with the selection report");
        if (inspector)
            expect(frame(true).find(std::to_string(n) + " segments") != std::string::npos,
                   "The inspector reports the resolved segment count");
        return n;
    }
    void edits(Shape shape) {
        phase = shape == Shape::Sphere ? "Sphere inspector" : "Cylinder inspector";
        Files files;
        const auto scene = fixture(shape);
        saveScene(scene, files.name, false);
        load(loadScene(files.name), files.name);
        fixed();
        const auto original = serializeScene(app.scene);
        const auto manual = app.renderer.pixels();
        const int authored = object().segments;
        mode(true);
        const auto atOne = serializeScene(app.scene);
        const auto coarse = adaptive();
        expect(coarse != authored && object().segments == authored && app.renderer.pixels() != manual,
               "Automatic detail visibly changes the mesh without baking the resolved count");
        expect(hover("##value", "Pixel error"), "Locate the automatic error control by its scoped ID");
        const auto hints = frame(true);
        expect(hints.find("Camera pixels") != std::string::npos &&
                   hints.find("shadow map texels") != std::string::npos,
               "The hover explanation distinguishes camera and shadow resolution");
        number("Pixel error", "0.5");
        const auto fine = adaptive();
        expect(fine > coarse && object().detailPixels == .5f && object().segments == authored,
               "Half a pixel raises the mesh level but retains the manual count");
        const auto custom = serializeScene(app.scene);
        key(ImGuiKey_Z, true);
        expect(serializeScene(app.scene) == atOne && app.history.size() == 1 && adaptive() == coarse,
               "Undo just the error change");
        key(ImGuiKey_Z, true);
        fixed();
        expect(serializeScene(app.scene) == original && !app.dirty && app.future.size() == 2 &&
                   app.renderer.pixels() == manual,
               "Undo the toggle to recover the original odd-count mesh byte for byte");
        key(ImGuiKey_Y, true);
        key(ImGuiKey_Y, true);
        expect(serializeScene(app.scene) == custom && adaptive() == fine,
               "Two redos restore the authored tolerance and derived geometry");
        key(ImGuiKey_S, true);
        const auto bytes = readBytes(files.name, 65536);
        expect(!app.dirty && serializeScene(loadScene(files.name)) == custom,
               "Ctrl+S writes the automatic tolerance and the separate fixed count");
        app.open(files.name);
        app.select(primary);
        key(ImGuiKey_G);
        frame();
        expect(app.history.empty() && !app.dirty && serializeScene(app.scene) == custom && adaptive() == fine,
               "Reopen the saved file and derive the same level without history");
        mode(false);
        fixed();
        expect(object().segments == authored && app.renderer.pixels() == manual,
               "Disabling automatic detail restores the original topology");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && serializeScene(app.scene) == custom && adaptive() == fine,
               "Undo the mode switch to restore the saved half-pixel tolerance");
        key(ImGuiKey_Y, true);
        number("Segments", "29");
        fixed();
        expect(object().segments == 29, "A new fixed count can be outside the automatic levels");
        mode(true);
        expect(object().segments == 29 && adaptive() == coarse,
               "A new opt-in starts at one pixel with the most recent manual count");
        mode(false);
        fixed();
        expect(object().segments == 29 && readBytes(files.name, 65536) == bytes,
               "Disabling the second time keeps the manual edit and leaves the saved file alone");
    }
    void viewport(Shape shape) {
        phase = shape == Shape::Sphere ? "Sphere projection" : "Cylinder projection";
        auto scene = fixture(shape, 1);
        load(scene);
        const auto revision = app.revision;
        const auto original = serializeScene(app.scene);
        const auto nominal = adaptive();
        io.DisplaySize = {904, 572};
        frame();
        const auto compact = adaptive(false);
        expect(compact < nominal, "The compact viewport needs fewer subdivisions");
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        frame();
        expect(adaptive() > nominal, "A denser display raises the level for the same logical viewport");
        io.DisplayFramebufferScale = {1, 1};
        frame();
        expect(adaptive() == nominal && !app.dirty && app.revision == revision && app.history.empty() &&
                   serializeScene(app.scene) == original,
               "Resolution changes are reversible without document edits");
        scene.renderScale = .25f;
        load(scene);
        expect(app.renderer.stats().height < app.viewHeight / 2 && adaptive() == nominal,
               "Reducing internal resolution preserves the output pixel budget");
        scene.renderScale = 1;
        scene.dimension = Dimension::Flat;
        scene.camera.view = CameraView::Free;
        load(scene);
        expect(adaptive() == nominal && hover("##curveDetail"), "The same budget works in 2D");
        scene.dimension = Dimension::Layered;
        scene.camera.view = CameraView::Isometric;
        load(scene);
        expect(adaptive() == nominal && hover("##curveDetail"), "The same budget works in 2.5D isometric");
    }
    void limits(Shape shape) {
        phase = shape == Shape::Sphere ? "Sphere limits" : "Cylinder limits";
        auto s = fixture(shape, .125f);
        // At a 0.5 m vertical span the radius is twice the full output height.
        // Lateral cropping alone is not a near/far plane intersection.
        s.camera.span = .5f;
        load(s);
        expect(choice(shape, app.viewHeight, s.camera.span, .125f) == 0,
               "Even the maximum level exceeds the finite test budget");
        auto check = [&](bool clipped) {
            const auto stats = app.renderer.stats();
            const auto& c = stats.curves;
            expect(c.selectedId == primary && c.selectedSegments == 128 && c.selectedClipped == clipped &&
                       c.selectedSaturated == !clipped && stats.triangles == triangles(shape, 128),
                   "Depth clipping and a finite over-budget mesh report distinct 128-segment fallbacks");
            const auto labels = frame(true);
            const bool depth = labels.find("Depth clipping") != std::string::npos;
            const bool budget = labels.find("exceeds the target") != std::string::npos;
            expect(depth == clipped && budget == !clipped && !app.dirty && app.history.empty(),
                   "The inspector explains the applicable limit without modifying the object");
        };
        check(false);
        // The nearest support point is 0.015 m from the eye, inside the 0.025 m near clip.
        s.camera.span = 8;
        s.camera.position.z = -1.015f;
        s.entities.front().detailPixels = 1;
        load(s);
        check(true);
        s.camera.position.z = -10;
        load(s);
        adaptive();
        const auto labels = frame(true);
        expect(labels.find("Depth clipping") == std::string::npos &&
                   labels.find("exceeds the target") == std::string::npos,
               "The normal view clears both stale limit explanations");
    }
    void caster(Shape shape) {
        phase = shape == Shape::Sphere ? "Offscreen sphere" : "Offscreen cylinder";
        auto s = fixture(shape, shape == Shape::Sphere ? .75f : 1.f);
        // The viewport covers Z = [-4,4], but the sun maps a square 1.2 times
        // the viewport diagonal. The entire curve lies inside the latter.
        s.environment.shadows = true;
        s.environment.sun = {0, 1, 0};
        s.entities.front().position.z = 6;
        s.entities.front().castShadow = true;
        load(s);
        const auto stats = app.renderer.stats();
        expect(stats.culled == 1 && !stats.instances && !stats.triangles && stats.shadowInstances == 1 &&
                   stats.shadowSize > 0 && !app.renderer.pick(app.scene, .5f, .5f),
               "The selected curve contributes to the sun shadow pass alone");
        const float span = 1.2f * s.camera.span * std::hypot(float(app.viewWidth) / app.viewHeight, 1.f);
        const int n = choice(shape, stats.shadowSize, span, object().detailPixels);
        expect(n && n < choice(shape, app.viewHeight, s.camera.span, object().detailPixels) &&
                   stats.curves.selectedId == primary && stats.curves.selectedSegments == n &&
                   frame(true).find(std::to_string(n) + " segments") != std::string::npos,
               "An offscreen caster reports its own shadow texel budget without the absent camera pass");
        key(ImGuiKey_H);
        inactive();
        expect(!object().enabled && !app.renderer.stats().shadowInstances &&
                   frame(true).find("Segment count unavailable") != std::string::npos,
               "Hiding the only caster clears its count and removes the shadow submission");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && serializeScene(app.scene) == serializeScene(s) &&
                   app.renderer.stats().curves.selectedSegments == n,
               "Undo restores the caster and its reported level");
    }
    void contexts() {
        phase = "Inspector context";
        auto s = fixture(Shape::Sphere, 1);
        auto append = [&](uint32_t id, Shape shape, Vec3 p, float pixels) -> Entity& {
            auto& e = s.entities.emplace_back();
            e.id = id;
            e.position = p;
            e.shape = shape;
            e.detailPixels = pixels;
            e.castShadow = false;
            return e;
        };
        append(14, Shape::Cylinder, {2, 0, 0}, 4).size = {2, 2, 2};
        append(15, Shape::Box, {-2, 0, 0}, 0);
        append(16, Shape::Sphere, {0, 0, 2}, .25f).enabled = false;
        append(17, Shape::Sphere, {0, 0, -2}, 1).locked = true;
        append(18, Shape::Sphere, {100, 0, 0}, .25f);
        load(s);
        const auto original = serializeScene(s);
        const auto initial = app.renderer.stats().curves;
        expect(initial.selectedId == primary &&
                   initial.selectedSegments == choice(Shape::Sphere, app.viewHeight, 8, 1),
               "A selected curve is reported independently of the other visible objects");
        app.select(14);
        const auto pending = frame(true);
        expect(pending.find(std::to_string(initial.selectedSegments) + " segments") == std::string::npos,
               "The first frame after selecting a cylinder cannot label it with the sphere's old count");
        const auto next = app.renderer.stats().curves;
        expect(next.selectedId == 14 &&
                   next.selectedSegments == choice(Shape::Cylinder, app.viewHeight, 8, 4) &&
                   next.selectedSegments != initial.selectedSegments &&
                   frame(true).find(std::to_string(next.selectedSegments) + " segments") != std::string::npos,
               "The next inspector draw identifies the newly selected cylinder");
        app.select(15);
        frame();
        inactive();
        expect(!hover("##curveDetail"), "Boxes have no curve-detail selector");
        for (uint32_t id : {16u, 18u}) {
            app.select(id);
            frame();
            inactive();
            expect(frame(true).find("Segment count unavailable") != std::string::npos,
                   "Hidden and camera-culled noncasters do not inherit a visible segment count");
        }
        app.select(17);
        frame();
        expect(app.renderer.stats().curves.selectedId == 17, "Locked geometry still renders");
        expect(hover("##curveDetail") && ImGui::GetCurrentContext()->HoveredIdIsDisabled,
               "The lock disables the actual curve-detail combo");
        click();
        expect(ImGui::GetCurrentContext()->OpenPopupStack.empty(), "Disabled detail cannot open a menu");
        app.select(primary);
        app.select(14, true);
        frame();
        expect(!hover("##curveDetail"), "A group does not expose a single-object curve editor");
        app.select(primary);
        app.switchWorkspace(1);
        frame();
        expect(!hover("##curveDetail"), "The Physics workspace leaves visual detail to Scene");
        app.switchWorkspace(2);
        app.select(primary);
        frame();
        inactive();
        expect(!hover("##curveDetail"), "Cinematic requests no editor highlight or detail input");
        app.switchWorkspace(0);
        frame();
        expect(app.renderer.stats().curves.selectedId == primary && hover("##curveDetail"),
               "Returning to Scene restores the editable curve");
        app.select(0);
        frame();
        inactive();
        expect(!app.dirty && app.history.empty() && serializeScene(app.scene) == original,
               "Inspector context changes never author geometry or modify the saved controls");
    }
    void run(ID3D11Device* device, ID3D11DeviceContext* context) {
        app.init(nullptr, device, context);
        io.IniFilename = io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DeltaTime = 1.f / 60;
        for (auto shape : {Shape::Sphere, Shape::Cylinder}) {
            edits(shape);
            viewport(shape);
            limits(shape);
            caster(shape);
        }
        contexts();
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
        std::cout << meridian::checks << " independent curve detail editor checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << meridian::phase << " detail editor check " << meridian::checks + 1 << " failed. "
                  << e.what() << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
