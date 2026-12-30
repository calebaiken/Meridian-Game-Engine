// Face taper QA. Forward-project known local surface points independently of
// the production inverse transform, face intersection and projection helpers.
#include "editor/studio.hpp"
#include "engine/box_types.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_internal.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace meridian {
namespace {
using Face = BoxFace;
using View = CameraView;
constexpr uint32_t subject = 73, other = 19;
int checks = 0;
const char* phase = "Startup";
void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
    ++checks;
}
struct File {
    fs::path folder = fs::current_path() / (L"qa-taper-" + std::to_wstring(GetCurrentProcessId()));
    fs::path scene = folder / L"Box Ω.meridian";
    std::string name = utf8(scene.wstring());
    File() { expect(fs::create_directory(folder), "Create a new private test directory"); }
    ~File() {
        std::error_code ec;
        fs::remove(scene, ec);
        fs::remove(folder, ec);
    }
};
Scene fixture(View view = View::Free) {
    Scene s;
    s.dimension = Dimension::Space;
    s.style = Style::Clean;
    s.camera.position = {0, 0, -10};
    s.camera.target = {};
    s.camera.view = view;
    s.camera.fov = 53.130102f; // 10 m vertical coverage at the target.
    s.camera.span = 10;
    s.environment.shadows = false;
    s.entities.resize(2);
    auto& box = s.entities.front();
    box.id = subject;
    box.name = "Taper subject";
    box.size = {4, 2, 2};
    box.body = Body::Static;
    box.collider = Collider::Box;
    box.color = {.95f, .18f, .08f};
    auto& neighbor = s.entities.back();
    neighbor.id = other;
    neighbor.name = "Untouched";
    neighbor.position = {-4, 2, 1};
    neighbor.color = {.12f, .8f, .45f};
    return s;
}
using Point = std::array<double, 3>;
Point faceCenter(const Entity& e, Face face) {
    const int axis = int(face) / 2;
    Point p{};
    p[axis] = (int(face) % 2 ? .5 : -.5) * e.size[axis];
    for (int k : {2, 0, 1}) {
        const auto a = e.rotation[k] * std::numbers::pi / 180;
        const int i = (k + 1) % 3, j = (k + 2) % 3;
        const double x = p[i], y = p[j];
        p[i] = x * std::cos(a) - y * std::sin(a);
        p[j] = x * std::sin(a) + y * std::cos(a);
    }
    for (int k = 0; k < 3; ++k)
        p[k] += e.position[k];
    return p;
}
struct Sample {
    ImVec2 uv, screen;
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
    void mouse(ImVec2 where) {
        io.AddMousePosEvent(where.x, where.y);
        frame();
    }
    void press(bool down) {
        io.AddMouseButtonEvent(0, down);
        frame();
    }
    void click(ImVec2 p) {
        mouse(p);
        press(true);
        press(false);
        frame();
    }
    void load(const Scene& s, float density = 1, const std::string& path = {}) {
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {density, density};
        app.loaded(s, path);
        app.select(subject);
        frame();
        key(ImGuiKey_G);
        frame();
        expect(!app.grid && !app.dirty && !app.taperEdit.entity && app.selection == subject &&
                   app.history.empty() && app.future.empty() &&
                   serializeScene(app.scene) == serializeScene(s),
               "Open a clean Scene workspace with one selected object");
    }
    Sample project(Point p) {
        // All three test cameras target zero. Fixed views keep the same stored
        // free orbit so accidentally using that orbit is observable.
        const auto [x, y, z] = p;
        double right = x, up = y, span = 10 + z;
        if (app.scene.camera.view == View::TopDown) {
            up = z;
            span = 10;
        } else if (app.scene.camera.view == View::Isometric) {
            right = (x + z) / std::sqrt(2.);
            up = (-x + 2 * y + z) / std::sqrt(6.);
            span = 10;
        }
        ImVec2 uv{float(.5 + right / span * app.viewHeight / app.viewWidth), float(.5 - up / span)};
        // Read the bounds of the real viewport image. No panel widths or DPI
        // conversions are assumed in the pointer path.
        const auto texture = reinterpret_cast<ImTextureID>(app.renderer.view());
        for (const auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& cmd : list->CmdBuffer) {
                if (cmd.TexRef._TexID != texture || cmd.ElemCount < 6)
                    continue;
                ImVec2 lo = io.DisplaySize, hi{};
                for (unsigned i = 0; i < 6; ++i) {
                    const auto index = cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i];
                    const auto v = list->VtxBuffer[index].pos;
                    lo.x = std::min(lo.x, v.x);
                    lo.y = std::min(lo.y, v.y);
                    hi.x = std::max(hi.x, v.x);
                    hi.y = std::max(hi.y, v.y);
                }
                if (hi.x - lo.x > 300 && hi.y - lo.y > 300)
                    return {uv, {lo.x + (hi.x - lo.x) * uv.x, lo.y + (hi.y - lo.y) * uv.y}};
            }
        throw std::runtime_error("Cannot locate the viewport texture in the ImGui draw lists");
    }
    uint32_t visible(Sample point) { return app.renderer.pick(app.scene, point.uv.x, point.uv.y); }
    void pick(Sample point, Face expected) {
        auto& edit = app.taperEdit;
        const auto before = edit.draft;
        expect(visible(point) == subject, "The WARP ID buffer confirms a visible selected surface");
        mouse(point.screen);
        expect(edit.picking && edit.hover == expected && edit.draft == before &&
                   app.taperHit(point.uv.x, point.uv.y) == expected,
               "Hover identifies the projected local face without editing it");
        press(true);
        expect(edit.entity == subject && !edit.picking && edit.draft.face == expected &&
                   edit.draft.scale == before.scale && app.selection == subject && !app.drag.mode,
               "The primary press picks the face and consumes the viewport gesture");
        press(false);
        frame();
    }
    void projections(View view, Vec3 degrees, std::array<Face, 3> faces) {
        auto s = fixture(view);
        auto& e = s.entities.front();
        e.position = {.65f, -.5f, .75f};
        e.size = {3.5f, 2.5f, 2};
        e.rotation = degrees;
        load(s, view == View::Isometric ? 1.5f : 1.f);
        expect(app.beginTaper(), "Begin a visible rotated box draft");
        frame();
        for (auto face : faces) {
            app.taperEdit.picking = true;
            frame();
            pick(project(faceCenter(e, face)), face);
            expect(app.taperEdit.draft.scale == 1 && !app.dirty && app.history.empty() &&
                       serializeScene(app.scene) == serializeScene(s),
                   "A face chosen at 100 percent stays selected without changing the scene");
        }
        if (view == View::Free) {
            const auto pixels = app.renderer.pixels();
            control("Apply", {1350, 567});
            const BoxTaper choice{faces.back(), 1};
            const auto document = parseScene(sceneDocument(Scene(app.scene)));
            expect(!app.taperEdit.entity && app.scene.entities.front().taper == choice &&
                       document.entities.front().taper == choice && app.renderer.pixels() == pixels &&
                       app.history.size() == 1 && app.dirty,
                   "Applying a face at 100 percent persists the choice without changing geometry");
            key(ImGuiKey_Z, true);
            expect(!app.dirty && serializeScene(app.scene) == serializeScene(s),
                   "Undo a face-only selection in one step");
            return;
        }
        key(ImGuiKey_Escape);
        expect(!app.taperEdit.entity && app.selection == subject, "Escape closes the draft alone");
    }
    void occlusion() {
        phase = "Visibility";
        auto s = fixture();
        auto& front = s.entities.back();
        front.position = {0, 0, -3};
        front.locked = true;
        load(s);
        expect(app.beginTaper(), "The partially covered object can enter face editing");
        frame();
        app.taperEdit.picking = true;
        frame();
        const auto before = app.taperEdit.draft;
        auto miss = [&](Point p, uint32_t owner) {
            auto sample = project(p);
            mouse(sample.screen);
            expect(visible(sample) == owner && !app.taperEdit.hover &&
                       !app.taperHit(sample.uv.x, sample.uv.y),
                   "A foreground object or empty viewport cannot expose a hidden face");
            press(true);
            press(false);
            expect(app.taperEdit.picking && app.taperEdit.draft == before && app.selection == subject &&
                       app.chosen.size() == 1 && !app.drag.mode,
                   "A miss keeps the pick request, draft and original selection");
        };
        miss({0, 0, 0}, other);
        miss({3.5, -2, 0}, 0);
        pick(project({1.3, 0, -1}), Face::NegativeZ);
        key(ImGuiKey_Escape);
        expect(serializeScene(app.scene) == serializeScene(s) && !app.dirty,
               "Picking around an occluder never edits the occluder or the authored mesh");
    }
    // Restrict native input to the actual inspector controls. Avoid clicking a
    // different property if a heading or wrapped explanation moves the row.
    void control(const char* id, ImVec2 p, bool header = false, bool numeric = false) {
        const auto* window = ImGui::FindWindowByName("Properties");
        if (!window)
            throw std::runtime_error("Inspector missing");
        auto scope = header ? window->ID : ImHashStr("Taper", 0, window->ID);
        if (numeric)
            scope = ImHashStr("Face scale", 0, scope);
        const auto target = ImHashStr(id, 0, scope);
        for (int dy : {0, -13, 13, -26, 26, -39, 39}) {
            ImVec2 row{p.x, p.y + dy};
            mouse(row);
            if (ImGui::GetCurrentContext()->HoveredId == target) {
                click(row);
                return;
            }
        }
        throw std::runtime_error(std::string("Missing inspector control ") + id);
    }
    void open() {
        control("Face taper", {1250, 456}, true);
        expect(app.taperEdit.entity == subject && app.taperEdit.draft == app.scene.entities.at(0).taper,
               "Open the authored taper through the inspector");
    }
    void percent(const char* text, float wanted) {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        control("##value", {1280, 530}, false, true);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        io.AddInputCharactersUTF8(text);
        frame();
        key(ImGuiKey_Enter);
        frame();
        expect(app.taperEdit.draft.scale == wanted && !app.liveEdit,
               "Typed percentages stay in the isolated 5 to 100 percent range");
    }
    void beginPicking() {
        control("Pick face###pick", {1350, 493});
        expect(app.taperEdit.picking, "Pick face enters the viewport selection mode");
    }
    void slopedSides() {
        phase = "Tapered side and Escape";
        auto s = fixture(View::TopDown);
        auto& box = s.entities.front();
        box.taper = {Face::PositiveY, .5f};
        s.renderScale = .75f;
        load(s, 1.25f);
        open();
        percent("0", minimumBoxScale);
        percent("125", 1);
        percent("50", .5f);
        beginPicking();
        auto cap = project({0, 1, 0});
        auto flank = project({1.5, 0, 0});
        // The cap ends at x = 1, the base at x = 2. A vertical ray at
        // x = 1.5 crosses the +X skirt at y = 0, never the +Y cap.
        mouse(cap.screen);
        expect(app.taperEdit.hover == Face::PositiveY, "The center points at the half-sized cap");
        pick(flank, Face::PositiveX);
        const auto draft = app.taperEdit.draft;
        beginPicking();
        mouse(cap.screen);
        expect(app.taperEdit.hover.has_value(), "A second pick has a hover target");
        key(ImGuiKey_Escape);
        expect(app.taperEdit.entity == subject && app.taperEdit.draft == draft && !app.taperEdit.picking &&
                   !app.taperEdit.hover && app.selection == subject,
               "First Escape clears only the pick and hover");
        key(ImGuiKey_Escape);
        expect(!app.taperEdit.entity && app.selection == subject && !app.dirty && app.history.empty() &&
                   serializeScene(app.scene) == serializeScene(s),
               "Second Escape discards changes and keeps the committed taper");
    }
    void documents() {
        phase = "Draft, file and collider";
        File file;
        const auto s = fixture();
        saveScene(s, file.name, false);
        const auto bytes = readBytes(file.name, 65536);
        load(loadScene(file.name), 1, file.name);
        const auto original = serializeScene(app.scene);
        const auto revision = app.revision;
        const auto image = app.renderer.pixels();
        const auto sample = project({1.55, .82, 0});
        auto ray = [&] { return app.runtime.physics.raycast(app.scene, {0, 0, -10}, {1.55f, .82f, 10}, 30); };
        const auto hit = ray();
        expect(hit && hit->id == subject && visible(sample) == subject,
               "The original box and its collider both cover the test corner");
        open();
        percent("50", .5f);
        const auto preview = app.renderer.pixels();
        expect(visible(sample) == 0 && preview != image && app.revision == revision && app.history.empty() &&
                   !app.dirty && app.taperEdit.draft.face == Face::PositiveY &&
                   serializeScene(app.scene) == original && serializeScene(app.base) == original,
               "The visual preview cuts the corner without touching either document snapshot");
        key(ImGuiKey_S, true);
        expect(app.status == "Saved" && app.taperEdit.entity == subject &&
                   app.taperEdit.draft == BoxTaper{Face::PositiveY, .5f} &&
                   readBytes(file.name, 65536) == bytes && serializeScene(loadScene(file.name)) == original,
               "Ctrl+S preserves the draft in memory and writes only authored geometry");
        control("Cancel", {1260, 567});
        expect(!app.taperEdit.entity && !app.dirty && app.history.empty() &&
                   serializeScene(app.scene) == original && app.renderer.pixels() == image,
               "Cancel restores the precise previous viewport and leaves no undo step");
        open();
        percent("50", .5f);
        control("Apply", {1350, 567});
        auto expected = s;
        expected.entities.at(0).taper = {Face::PositiveY, .5f};
        const auto committed = serializeScene(expected);
        expect(!app.taperEdit.entity && app.history.size() == 1 && app.future.empty() && app.dirty &&
                   app.revision != revision && app.selection == subject &&
                   serializeScene(app.scene) == committed && app.renderer.pixels() == preview &&
                   readBytes(file.name, 65536) == bytes,
               "Apply commits only this box's taper in one edit, leaving the file unchanged");
        const auto after = ray();
        expect(after && after->id == subject && after->distance == hit->distance &&
                   after->point == hit->point && after->normal == hit->normal && !visible(sample),
               "The same ray still hits the primitive collider through the removed visual corner");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && app.revision == revision && app.history.empty() && app.future.size() == 1 &&
                   serializeScene(app.scene) == original && app.renderer.pixels() == image,
               "Undo restores the saved document and untapered rendering");
        key(ImGuiKey_Y, true);
        expect(app.dirty && app.history.size() == 1 && serializeScene(app.scene) == committed &&
                   app.renderer.pixels() == preview,
               "Redo restores the exact previewed mesh");
        key(ImGuiKey_S, true);
        expect(!app.dirty && readBytes(file.name, 65536) != bytes &&
                   serializeScene(loadScene(file.name)) == committed,
               "The committed face and scale survive saving and reloading");
        open();
        control("Reset", {1170, 567});
        expect(app.taperEdit.draft == BoxTaper{} && app.renderer.pixels() == image &&
                   serializeScene(app.scene) == committed,
               "Reset only changes the draft until Apply");
        control("Cancel", {1260, 567});
        expect(app.renderer.pixels() == preview && !app.dirty && app.history.size() == 1,
               "Cancel after Reset retains the authored taper");
        open();
        control("Reset", {1170, 567});
        control("Apply", {1350, 567});
        expect(serializeScene(app.scene) == original && app.history.size() == 2 && app.dirty &&
                   app.renderer.pixels() == image,
               "Applying Reset creates one new edit");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && app.renderer.pixels() == preview && serializeScene(app.scene) == committed,
               "Undo Reset returns to the saved tapered mesh");
    }
    void staleDrafts() {
        phase = "Stale drafts";
        auto s = fixture();
        const auto original = serializeScene(s);
        load(s);
        const auto image = app.renderer.pixels();
        auto draft = [&] {
            expect(app.beginTaper(), "Begin a changed draft");
            app.taperEdit.draft = {Face::NegativeX, .3f};
            app.repaint = true;
            frame();
            expect(app.taperEdit.entity == subject && !app.dirty && serializeScene(app.scene) == original &&
                       app.renderer.pixels() != image,
                   "A live preview is visible before invalidation");
        };
        auto discarded = [&] {
            frame();
            expect(!app.taperEdit.entity && !app.applyTaper() && app.history.empty() && !app.dirty &&
                       serializeScene(app.scene) == original,
                   "Discarded draft cannot be applied to a different target or workspace");
        };
        draft();
        app.select(other);
        discarded();
        expect(app.selection == other, "Preserve the newly selected box");
        app.select(subject);
        draft();
        app.select(other, true);
        discarded();
        expect(!app.beginTaper(), "Multi-selection disables face taper");
        app.select(subject);
        draft();
        app.switchWorkspace(1);
        discarded();
        expect(!app.beginTaper(), "Physics workspace cannot start a face draft");
        app.switchWorkspace(0);
        draft();
        app.loaded(s, {}); // Same document bytes and IDs, different document lifetime.
        app.select(subject);
        discarded();
        load(s);
        draft();
        key(ImGuiKey_L, true);
        expect(!app.taperEdit.entity && !app.applyTaper() && app.scene.entities.front().locked &&
                   app.scene.entities.front().taper == BoxTaper{} && app.history.size() == 1 &&
                   !app.beginTaper(),
               "Locking a box invalidates the draft without committing it");
        key(ImGuiKey_Z, true);
        draft();
        key(ImGuiKey_Y, true);
        expect(!app.taperEdit.entity && app.scene.entities.front().locked &&
                   app.scene.entities.front().taper == BoxTaper{},
               "Redo invalidates a newer draft instead of importing it into history");
        key(ImGuiKey_Z, true);
        draft();
        app.scene.entities.front().taper = {Face::PositiveZ, .65f};
        expect(!app.applyTaper() && !app.taperEdit.entity &&
                   app.scene.entities.front().taper == BoxTaper{Face::PositiveZ, .65f},
               "A stale draft cannot overwrite a newer taper on the same entity");
    }
    void invalidTargets() {
        phase = "Eligibility and validation";
        auto rejected = [&](Scene s) {
            load(s);
            expect(!app.beginTaper() && !app.taperEdit.entity && !app.dirty && app.history.empty(),
                   "Face taper requires one visible editable 3D box mesh");
        };
        auto s = fixture();
        s.dimension = Dimension::Layered;
        rejected(s);
        s.dimension = Dimension::Flat;
        rejected(s);
        s = fixture();
        s.entities.front().shape = Shape::Sphere;
        rejected(s);
        s = fixture();
        s.entities.front().enabled = false;
        rejected(s);
        s = fixture();
        s.entities.front().light.kind = LightKind::Point;
        s.entities.front().light.hideMesh = true;
        rejected(s);
        s = fixture();
        load(s);
        for (BoxTaper invalid : {BoxTaper{Face::PositiveX, .049f}, BoxTaper{Face::PositiveY, 1.01f},
                                 BoxTaper{Face::NegativeZ, std::numeric_limits<float>::quiet_NaN()},
                                 BoxTaper{static_cast<Face>(6), .5f}}) {
            expect(app.beginTaper(), "Start an isolated draft for invalid data");
            app.taperEdit.draft = invalid;
            expect(!app.applyTaper() && !app.taperEdit.entity && app.history.empty() && !app.dirty &&
                       serializeScene(app.scene) == serializeScene(s),
                   "Invalid draft data cannot reach the scene or create history");
        }
    }
    void run(ID3D11Device* device, ID3D11DeviceContext* context) {
        app.init(nullptr, device, context);
        io.IniFilename = io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DeltaTime = 1.f / 60;
        phase = "Rotated perspective";
        projections(View::Free, {35, -48, -22}, {Face::NegativeX, Face::NegativeY, Face::NegativeZ});
        phase = "Rotated isometric";
        projections(View::Isometric, {13, 119, 45}, {Face::PositiveX, Face::PositiveY, Face::PositiveZ});
        phase = "Rotated top-down";
        projections(View::TopDown, {-32, 23, -39}, {Face::NegativeX, Face::PositiveY, Face::PositiveZ});
        occlusion();
        slopedSides();
        documents();
        staleDrafts();
        invalidTargets();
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
        std::cout << meridian::checks << " independent face taper editor checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << meridian::phase << " taper editor check " << meridian::checks + 1 << " failed. "
                  << e.what() << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
