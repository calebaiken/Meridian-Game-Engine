// Native clip inspector and playback checks. The fixture is generated locally.
// Compare WARP color and coverage with the known tracks, without sampling the rig.
#include "editor/studio.hpp"
#include "rig-fixtures.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_internal.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace meridian {
namespace {
using rigchecks::Builder;
using rigchecks::Json;
int checks = 0;
const char* phase = "Startup";
constexpr uint32_t modelId = 37;
constexpr int materialId = 41;
void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
    ++checks;
}

// One metre square, two triangles. Three clips share the same two-second
// interval so the selected clip, not its duration, distinguishes the poses.
Builder square(bool reordered) {
    Builder b(false);
    b.data.clear();
    b.doc.erase("accessors");
    b.doc.erase("bufferViews");
    b.doc["extensionsUsed"] = {"KHR_materials_unlit", "KHR_animation_pointer"};
    auto pos =
        b.floats({-.5f, -.5f, 0, .5f, -.5f, 0, .5f, .5f, 0, -.5f, -.5f, 0, .5f, .5f, 0, -.5f, .5f, 0}, 3);
    b.doc["accessors"][pos]["min"] = {-.5, -.5, 0};
    b.doc["accessors"][pos]["max"] = {.5, .5, 0};
    b.prim()["attributes"]["POSITION"] = pos;
    b.prim()["material"] = 0;
    b.doc["materials"].push_back({{"doubleSided", true},
                                  {"pbrMetallicRoughness", {{"baseColorFactor", {1, 0, 0, 1}}}},
                                  {"extensions", {{"KHR_materials_unlit", Json::object()}}}});
    auto color = [&](int id, const char* name, const rigchecks::Floats& rgba) {
        const auto times = b.floats({0, 2}, 1);
        b.doc["accessors"][times]["min"] = {0};
        b.doc["accessors"][times]["max"] = {2};
        const auto colors = b.floats(rgba, 4);
        auto& clip = b.doc["animations"][id];
        clip["name"] = name;
        auto& samplers = clip["samplers"];
        Json target = {{"path", "pointer"}};
        target["extensions"]["KHR_animation_pointer"]["pointer"] =
            "/materials/0/pbrMetallicRoughness/baseColorFactor";
        clip["channels"].push_back({{"sampler", samplers.size()}, {"target", target}});
        samplers.push_back({{"input", times}, {"output", colors}, {"interpolation", "LINEAR"}});
    };
    b.track("Sweep", 0, "translation", {0, 2}, {0, 0, 0, 3, 0, 0});
    color(0, "Sweep", {0, 1, 0, 1, 0, 0, 1, 1});
    color(1, "Signal", {1, 1, 0, 1, 1, 0, 1, 1});
    b.track("Drift", 0, "translation", {0, 2}, {0, 0, 0, 2, 0, 0});
    if (reordered)
        b.doc["animations"][0].swap(b.doc["animations"][2]);
    return b;
}
struct Files {
    fs::path folder = fs::current_path() / (L"qa-clip-" + std::to_wstring(GetCurrentProcessId()));
    fs::path glb = folder / L"Panel Ω.glb", scene = folder / L"Color.meridian";
    std::string modelPath = utf8(glb.wstring()), scenePath = utf8(scene.wstring());
    Files() { expect(fs::create_directory(folder), "Create an exclusive editor test folder"); }
    ~Files() {
        std::error_code ec;
        fs::remove(glb, ec);
        fs::remove(scene, ec);
        fs::remove(folder, ec);
    }
};

Scene fixture(const std::string& path) {
    Scene s;
    s.dimension = Dimension::Flat;
    s.style = Style::Clean;
    s.camera = {{0, 0, -10}, {}, 45, 6};
    s.environment.background = {};
    s.environment.shadows = false;
    s.duration = 3;
    s.physics.hz = 60;
    auto& e = s.entities.emplace_back();
    e.id = modelId;
    e.shape = Shape::Model;
    e.path = path;
    e.color = {1, 1, 1};
    e.position = {-1.5f, 0, 0};
    e.size = {1, 1, .01f};
    e.animation = {-1, 1, 0, false};
    auto& m = s.materials.emplace_back();
    m.id = materialId;
    m.name = "Porcelain";
    m.unlit = true;
    return s;
}
int srgb(double value) {
    const auto encoded = value <= .0031308 ? 12.92 * value : 1.055 * std::pow(value, 1 / 2.4) - .055;
    return int(std::lround(255 * encoded));
}
} // namespace

struct StudioChecks {
    Files files;
    Studio app;
    ImGuiIO& io = ImGui::GetIO();
    Entity& model() { return app.scene.entities.at(0); }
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
    void mouse(float x, float y) {
        io.AddMousePosEvent(x, y);
        frame();
    }
    void press() {
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    // Move the real pointer over the expected ImGui ID. The length of the
    // explanatory note and neighboring inspector sections can change the rows.
    void property(const char* name, float row, const char* scope = nullptr, bool left = false) {
        auto* panel = ImGui::FindWindowByName("Properties");
        if (!panel)
            throw std::runtime_error("Missing Properties panel");
        const auto seed = scope ? ImHashStr(scope, 0, panel->ID) : panel->ID;
        const auto id = ImHashStr(name, 0, seed);
        const auto bounds = panel->InnerRect;
        for (int i = 0; i < 35; ++i) {
            const float y = row + (i % 2 ? -13.f : 13.f) * ((i + 1) / 2);
            if (y < bounds.Min.y || y >= bounds.Max.y)
                continue;
            mouse(left ? bounds.Min.x + 34 : bounds.Max.x - 68, y);
            if (ImGui::GetCurrentContext()->HoveredId == id) {
                press();
                return;
            }
        }
        throw std::runtime_error(std::string("Inspector control not visible: ") + name);
    }
    void menu(const char* label, std::optional<int> scope) {
        auto* context = ImGui::GetCurrentContext();
        auto& stack = context->OpenPopupStack;
        expect(stack.Size == 1 && stack.back().Window, "The selected control opened its combo");
        auto* popup = stack.back().Window;
        const auto seed = scope ? ImHashData(&*scope, sizeof(int), popup->ID) : popup->ID;
        const auto id = ImHashStr(label, 0, seed);
        const auto bounds = popup->InnerRect;
        for (float y = bounds.Min.y + 8; y < bounds.Max.y; y += 10) {
            mouse(bounds.GetCenter().x, y);
            if (context->HoveredId == id) {
                press();
                expect(stack.empty(), "Choosing a menu item closes the popup");
                return;
            }
        }
        throw std::runtime_error(std::string("Missing combo item: ") + label);
    }
    void clip(int index) {
        const auto history = app.history.size();
        auto expected = app.scene;
        expected.entities.front().animation.clip = index;
        property("##model-clip", 790);
        menu(index < 0 ? "Rest pose" : app.rigLabels.at(index).text.c_str(), index);
        expect(app.history.size() == history + 1 && app.future.empty() && app.selection == modelId &&
                   serializeScene(app.scene) == serializeScene(expected),
               "Picking a clip changes just the clip index in one edit");
    }
    void number(const char* label, float row, const char* value) {
        const auto history = app.history.size();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        property("##value", row, label);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        io.AddInputCharactersUTF8(value);
        frame();
        key(ImGuiKey_Enter);
        frame();
        expect(!app.liveEdit && app.history.size() == history + 1,
               "Finalize the numeric timing control in one undo step");
    }
    void material(bool shared) {
        auto expected = app.scene;
        const auto history = app.history.size();
        expected.entities.front().material = shared ? materialId : 0;
        property("Material library", 682);
        property("##chosen", 720, "library");
        if (shared)
            menu("Porcelain", materialId);
        else
            menu("Original surface", {});
        property("Material library", 682);
        expect(app.history.size() == history + 1 && serializeScene(app.scene) == serializeScene(expected),
               "Assigning a replacement surface keeps the animation and all timing controls");
    }
    void labels(bool reordered) {
        const auto& list = app.rigLabels;
        expect(app.rigPath == files.modelPath && list.size() == 3 &&
                   list[0].text.starts_with(reordered ? "Drift" : "Sweep") &&
                   list[1].text.starts_with("Signal") &&
                   list[2].text.starts_with(reordered ? "Sweep" : "Drift"),
               "The inspector reflects the names at the current GLB indices");
        expect(list[0].colorChannels == (reordered ? 0 : 1) && list[1].colorChannels == 1 &&
                   list[2].colorChannels == (reordered ? 1 : 0),
               "Only clips with an accepted material pointer report a color channel");
    }
    using Pixels = std::vector<uint8_t>;
    Pixels sample(double x, double r, double g, double b) {
        // A 6 m vertical span fixes pixels per metre even when the Cinematic
        // viewport changes the aspect ratio. Bracket both edges of the square.
        const auto& source = app.simulating ? app.preview : app.workspace == 2 ? app.motion : app.scene;
        const int w = app.viewWidth, h = app.viewHeight;
        auto u = [&](double world) { return float(.5 + world * h / (6 * w)); };
        for (double sign : {-1., 1.}) {
            expect(app.renderer.pick(source, u(x + sign * .44), .5f) == modelId &&
                       app.renderer.pick(source, u(x + sign * .56), .5f) == 0,
                   "The one-metre square must cover the predicted interval and no adjacent pixels");
        }
        auto pixels = app.renderer.pixels();
        const auto offset = (size_t(h / 2) * w + int(u(x) * w)) * 4;
        const std::array wanted{srgb(r), srgb(g), srgb(b)};
        for (int channel = 0; channel < 3; ++channel) {
            const int value = pixels.at(offset + channel);
            if (std::abs(value - wanted[channel]) > 2)
                std::cerr << "RGB channel " << channel << " at X " << x << " m, expected " << wanted[channel]
                          << ", got " << value << ".\n";
            expect(std::abs(value - wanted[channel]) <= 2,
                   "The editor must show the analytic linear-light color after sRGB encoding");
        }
        return pixels;
    }
    Pixels sweep(double local, bool shared = false) {
        const double x = -1.5 + 1.5 * local;
        return shared ? sample(x, 1, 1, 1) : sample(x, 0, 1 - local / 2, local / 2);
    }
    void cinema() {
        phase = "Cinematic playback";
        const auto before = serializeScene(app.scene);
        const auto revision = app.revision;
        app.switchWorkspace(2);
        app.seek(.5);
        frame();
        expect(app.time == .5 && app.motion.sampleTime == .5, "Seek the recorded scene to half a second");
        sweep(.5);
        key(ImGuiKey_Space);
        for (int i = 0; i < 5; ++i)
            frame();
        expect(app.playing && app.time > .55 && app.time < 1 && app.motion.sampleTime == app.time,
               "Space advances the animation clock in Cinematic");
        sweep(app.time);
        key(ImGuiKey_Space);
        expect(!app.playing, "Stop playback before seeking");
        app.seek(2);
        frame();
        sweep(2);
        app.seek(1);
        frame();
        sweep(1);
        app.switchWorkspace(0);
        app.select(modelId);
        frame();
        expect(serializeScene(app.scene) == before && app.scene.sampleTime == 0 && app.revision == revision,
               "Playback and seeking leave authored time, transforms and history unchanged");
        sweep(0);
    }
    void timing() {
        phase = "Signed clip timing";
        number("Offset (s)", 870, "1");
        number("Speed", 833, "-1");
        expect(model().animation.offset == 1 && model().animation.speed == -1 && !model().animation.loop,
               "The two timing controls keep independent signed values");
        sweep(1);
        auto seek = [&](double at, double local) {
            app.switchWorkspace(2);
            app.seek(at);
            frame();
            sweep(local);
            app.switchWorkspace(0);
            app.select(modelId);
            frame();
        };
        seek(.75, .25);
        seek(1.25, 0);
        const auto history = app.history.size();
        property("Loop clip", 913, nullptr, true);
        expect(model().animation.loop && app.history.size() == history + 1, "Enable looping in one edit");
        seek(1.25, 1.75);
        key(ImGuiKey_Z, true);
        expect(!model().animation.loop && model().animation.speed == -1 && model().animation.offset == 1,
               "Undo Loop alone preserves the negative speed and offset");
    }
    void switches() {
        phase = "Clip switching";
        const auto mixed = sweep(1);
        clip(1);
        const auto signal = sample(-1.5, 1, .5, .5);
        expect(app.renderer.stats().animatedBytes == 0,
               "A color-only clip restores rest geometry without an animated vertex upload");
        clip(2);
        sample(-.5, 1, 0, 0);
        clip(-1);
        sample(-1.5, 1, 0, 0);
        expect(model().animation.speed == -1 && model().animation.offset == 1,
               "Rest restores the asset while retaining the authored retiming controls");
        key(ImGuiKey_Z, true);
        expect(model().animation.clip == 2, "Undo Rest restores the motion-only clip");
        sample(-.5, 1, 0, 0);
        key(ImGuiKey_Y, true);
        expect(model().animation.clip == -1, "Redo Rest clears the active clip");
        sample(-1.5, 1, 0, 0);
        clip(1);
        expect(app.renderer.pixels() == signal, "Revisiting a color-only clip restores the full image");
        clip(0);
        expect(app.renderer.pixels() == mixed, "Revisiting the mixed clip restores both channels");
    }
    void overrideAndSimulate() {
        phase = "Shared surface and simulation";
        const auto mixed = sweep(1);
        material(true);
        labels(false);
        const auto white = sweep(1, true);
        const auto authored = serializeScene(app.scene);
        const auto revision = app.revision;
        io.DeltaTime = .1f;
        key(ImGuiKey_F5);
        frame();
        key(ImGuiKey_F6);
        expect(app.simulating && app.paused && app.runtime.time() > .2 && app.runtime.time() < .5 &&
                   app.preview.sampleTime == app.runtime.time(),
               "The F5 preview advances on the fixed clock before F6 pauses it");
        const auto paused = app.runtime.ticks();
        sweep(1 - app.runtime.time(), true);
        key(ImGuiKey_F7);
        expect(app.runtime.ticks() == paused + 1 && app.paused, "F7 advances exactly one paused tick");
        sweep(1 - app.runtime.time(), true);
        key(ImGuiKey_F5);
        io.DeltaTime = 1.f / 60;
        expect(!app.simulating && app.revision == revision && serializeScene(app.scene) == authored &&
                   app.renderer.pixels() == white,
               "Stopping simulation restores the authored surface and frame");
        key(ImGuiKey_Z, true);
        expect(!model().material && app.renderer.pixels() == mixed,
               "Undo the override to show the animated color at the same pose");
        key(ImGuiKey_Y, true);
        expect(model().material == materialId && app.renderer.pixels() == white,
               "Redo the override without suppressing motion");
        material(false);
        expect(app.renderer.pixels() == mixed, "Original surface restores the mixed clip's exact pixels");
    }
    void reload() {
        phase = "Linked GLB refresh";
        key(ImGuiKey_S, true);
        const auto saved = serializeScene(app.scene);
        const auto disk = readBytes(files.scenePath, 65536);
        expect(!app.dirty && serializeScene(loadScene(files.scenePath)) == saved,
               "Save the chosen clip and its timing in the actual scene document");
        const auto history = app.history.size(), revision = app.revision;
        const auto old = sweep(1);
        const auto oldBytes = readBytes(files.modelPath, 65536);
        expect(fs::remove(files.glb), "Release only the generated test asset before replacement");
        square(true).save(files.glb);
        const auto newBytes = readBytes(files.modelPath, 65536);
        expect(oldBytes != newBytes && oldBytes.size() == newBytes.size(),
               "The replacement has the same filename and length with a new clip order");
        app.repaint = true;
        frame();
        labels(false);
        expect(app.renderer.pixels() == old, "A plain redraw retains the current linked asset");
        key(ImGuiKey_P, true);
        frame();
        io.AddInputCharactersUTF8("reload linked visuals");
        frame();
        key(ImGuiKey_Enter);
        frame();
        frame();
        labels(true);
        sample(-.5, 1, 0, 0);
        expect(app.selection == modelId && model().animation.clip == 0 && !app.dirty &&
                   app.revision == revision && app.history.size() == history &&
                   serializeScene(app.scene) == saved && readBytes(files.scenePath, 65536) == disk,
               "Reload refreshes inspector and renderer without editing the clip index or the scene");
        app.loaded(loadScene(files.scenePath), files.scenePath);
        app.select(modelId);
        key(ImGuiKey_G);
        frame();
        labels(true);
        sample(-.5, 1, 0, 0);
        clip(2);
        expect(app.renderer.pixels() == old,
               "The moved clip at its new index reproduces the original mixed image after reopening");
    }
    void run(ID3D11Device* device, ID3D11DeviceContext* context) {
        app.init(nullptr, device, context);
        io.IniFilename = io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DisplaySize = {1422, 1100};
        io.DisplayFramebufferScale = {1, 1};
        io.DeltaTime = 1.f / 60;
        square(false).save(files.glb);
        saveScene(fixture(files.modelPath), files.scenePath, false);
        app.loaded(loadScene(files.scenePath), files.scenePath);
        app.select(modelId);
        key(ImGuiKey_G);
        frame();
        labels(false);
        expect(!app.grid && !app.dirty && model().animation.clip == -1, "Open in the rest pose");
        sample(-1.5, 1, 0, 0);
        clip(0);
        sweep(0);
        cinema();
        timing();
        switches();
        overrideAndSimulate();
        reload();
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
        std::cout << meridian::checks << " independent color clip editor checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << meridian::phase << " color editor check " << meridian::checks + 1 << " failed. "
                  << e.what() << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
