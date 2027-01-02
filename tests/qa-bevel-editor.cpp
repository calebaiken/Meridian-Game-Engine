// Native box bevel inspector checks on WARP. MERIDIAN_BEVEL_CAPTURE may name a new
// folder for full-client screenshots at 100% and 150% framebuffer density.
#include "editor/studio.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace meridian {
namespace {
namespace ui = ImGui;
const char* phase = "Initialization";
int checks = 0;
constexpr uint32_t subject = 17;
void expect(bool pass, const char* why) {
    if (!pass)
        throw std::runtime_error(why);
    ++checks;
}

struct Files {
    fs::path dir = fs::current_path() / (L"qa-bevel-" + std::to_wstring(GetCurrentProcessId()));
    fs::path captures;
    std::string scene = utf8((dir / L"Bevel Ω.meridian").native());
    Files() {
        wchar_t* destination = nullptr;
        size_t n = 0;
        if (_wdupenv_s(&destination, &n, L"MERIDIAN_BEVEL_CAPTURE"))
            throw std::runtime_error("Cannot read MERIDIAN_BEVEL_CAPTURE");
        if (destination && *destination)
            captures = destination;
        std::free(destination);
        if (!captures.empty())
            expect(fs::create_directories(captures), "Choose a fresh capture folder");
        expect(fs::create_directory(dir), "Use an exclusive folder for the temporary scene");
    }
    ~Files() {
        std::error_code ec;
        fs::remove(dir / L"Bevel Ω.meridian", ec);
        fs::remove(dir, ec);
    }
};

Scene fixture(Dimension mode = Dimension::Space) {
    Scene s;
    s.name = "Edge study";
    s.dimension = mode;
    s.style = Style::Realistic;
    s.camera = defaultCamera(mode);
    s.camera.span = 4;
    auto& box = s.entities.emplace_back();
    box.id = subject;
    box.name = "Jade block";
    box.size = {2.4f, 2, mode == Dimension::Space ? 1.f : .5f};
    box.body = Body::Static;
    box.color = {.18f, .76f, .66f};
    if (mode == Dimension::Space) {
        s.camera.position = {3, 2.6f, -6};
        s.camera.fov = 40;
        auto& ball = s.entities.emplace_back();
        ball.name = "Coral sphere";
        ball.shape = Shape::Sphere;
        ball.id = 18;
        ball.position = {-2.2f, -.4f, .25f};
        ball.size = {1.2f, 1.2f, 1.2f};
        ball.color = {.95f, .39f, .3f};
        auto& base = s.entities.emplace_back();
        base.id = 19;
        base.name = "Plinth";
        base.size = {6, .2f, 3};
        base.position.y = -1.1f;
        base.color = {.79f, .65f, .45f};
    }
    return s;
}
bool same(const Scene& a, const Scene& b) {
    return serializeScene(a) == serializeScene(b);
}
} // namespace

struct StudioChecks {
    Files files;
    Studio app;
    ImGuiIO& io = ui::GetIO();
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;

    std::string frame(bool log = false) {
        ImGui_ImplDX11_NewFrame();
        ui::NewFrame();
        if (log)
            ui::LogToBuffer(0);
        app.frame(io.DeltaTime);
        std::string text;
        if (log) {
            text = ui::GetCurrentContext()->LogBuffer.c_str();
            ui::LogFinish();
        }
        ui::Render();
        if (!app.error.empty() || !app.viewportError.empty() || !app.renderer.warning().empty())
            throw std::runtime_error(app.error + app.viewportError + app.renderer.warning());
        return text;
    }
    void settle() {
        frame();
        frame();
    }
    void key(ImGuiKey code, bool ctrl = false) {
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            frame();
        }
        io.AddKeyEvent(code, true);
        frame();
        io.AddKeyEvent(code, false);
        frame();
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();
        }
    }
    void click() {
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        settle();
    }
    void move(float x, float y) {
        io.AddMousePosEvent(x, y);
        frame();
    }
    void capture(const wchar_t* name) {
        if (files.captures.empty())
            return;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = UINT(std::lround(io.DisplaySize.x * io.DisplayFramebufferScale.x));
        d.Height = UINT(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ComPtr<ID3D11Texture2D> color, read;
        ComPtr<ID3D11RenderTargetView> target;
        expect(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &color)) &&
                   SUCCEEDED(device->CreateRenderTargetView(color.Get(), nullptr, &target)),
               "Create the native ImGui target");
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        const float clear[] = {0, 0, 0, 1};
        context->ClearRenderTargetView(target.Get(), clear);
        ImGui_ImplDX11_RenderDrawData(ui::GetDrawData());
        context->OMSetRenderTargets(0, nullptr, nullptr);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        expect(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &read)), "Allocate readback texture");
        context->CopyResource(read.Get(), color.Get());
        Image im{int(d.Width), int(d.Height), std::vector<uint8_t>(size_t(d.Width) * d.Height * 4)};
        D3D11_MAPPED_SUBRESOURCE data{};
        expect(SUCCEEDED(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &data)), "Read the ImGui pixels");
        for (UINT y = 0; y < d.Height; ++y)
            std::memcpy(im.rgba.data() + size_t(y) * d.Width * 4,
                        static_cast<const uint8_t*>(data.pData) + size_t(y) * data.RowPitch, d.Width * 4);
        context->Unmap(read.Get(), 0);
        for (size_t i = 3; i < im.rgba.size(); i += 4)
            im.rgba[i] = 255;
        const auto path = utf8((files.captures / name).native());
        savePNG(im, path);
        expect(loadImage(path).rgba == im.rgba, "The optional native capture round-trips exactly");
        std::cout << "Captured " << path << '\n';
    }

    Entity& box() { return app.scene.entities.front(); }
    ImGuiWindow* inspector() {
        auto* panel = ui::FindWindowByName("Properties");
        if (!panel || !panel->Active)
            throw std::runtime_error("Missing inspector");
        return panel;
    }
    void load(const Scene& s, const std::string& path = {}, bool compact = false) {
        io.DisplaySize = compact ? ImVec2{904, 572} : ImVec2{1422, 853};
        io.DisplayFramebufferScale = compact ? ImVec2{1.5f, 1.5f} : ImVec2{1, 1};
        app.loaded(s, path);
        app.select(subject);
        move(10, 10);
        key(ImGuiKey_G);
        ui::SetScrollY(inspector(), 0);
        settle();
        expect(!app.grid && app.selection == subject && !app.dirty && app.history.empty() &&
                   app.future.empty() && same(app.scene, s),
               "Open a clean document with one selected object");
    }

    // Search outward from a likely unscrolled row, accepting only the actual
    // scoped ID. Compact labels may wrap and opening the section may scroll.
    ImVec2 aim(ImGuiID id, const char* name, float y, float inset = 70, bool disabled = false) {
        auto* w = inspector();
        auto& g = *ui::GetCurrentContext();
        for (int i = 0; i < 41; ++i) {
            const float at = y - w->Scroll.y + (i % 2 ? -12.f : 12.f) * ((i + 1) / 2);
            if (at < w->InnerRect.Min.y + 3 || at >= w->InnerRect.Max.y - 3)
                continue;
            move(w->InnerRect.Max.x - inset, at);
            if (g.HoveredWindow == w && g.HoveredId == id) {
                if (g.HoveredIdIsDisabled != disabled)
                    throw std::runtime_error(std::string("Unexpected enabled state for ") + name);
                return io.MousePos;
            }
        }
        throw std::runtime_error(std::string("Cannot locate inspector control ") + name);
    }
    ImGuiID bevel() { return ImHashStr("Bevel", 0, inspector()->ID); }
    void enter(const char* value) {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        click();
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        expect(ui::GetCurrentContext()->TempInputId != 0, "Ctrl+click starts numeric editing");
        io.AddInputCharactersUTF8(value);
        frame();
        key(ImGuiKey_Enter);
        settle();
    }
    void toggle(bool disabled = false) {
        aim(ImHashStr("###boxBevel", 0, inspector()->ID), "Bevel", 389, 70, disabled);
        click();
        settle();
    }
    void expand() {
        const auto revision = app.revision;
        if (frame(true).find("Steps / half arc") == std::string::npos)
            toggle();
        expect(frame(true).find("Steps / half arc") != std::string::npos && app.revision == revision &&
                   !app.dirty && app.history.empty(),
               "Expanding Bevel has no document side effects");
    }
    void field(const char* name, const char* value, float radius, int steps) {
        auto expected = app.scene;
        expected.entities.front().bevel.radius = radius;
        expected.entities.front().bevel.segments = steps;
        const auto count = app.history.size();
        aim(ImHashStr("##value", 0, ImHashStr(name, 0, bevel())), name,
            std::strcmp(name, "Radius (m)") == 0 ? 456 : 493);
        enter(value);
        expect(app.history.size() == count + 1 && app.future.empty() && !app.liveEdit && app.dirty &&
                   same(app.scene, expected) && box().bevel.radius == radius && box().bevel.segments == steps,
               "Edit only the requested bevel field in one undo step");
    }
    void corner() {
        const auto hit = app.runtime.physics.raycast(app.scene, {1.17f, .97f, -2}, {0, 0, 1}, 4);
        expect(hit && hit->id == subject && std::abs(hit->distance - 1.5f) < .0001f,
               "The collision box keeps its original sharp corner and depth");
    }
    void still(const wchar_t* name) {
        move(10, 10);
        settle();
        capture(name);
    }

    void modeling() {
        phase = "3D bevel edits and history";
        const auto original = fixture();
        saveScene(original, files.scene, false);
        load(loadScene(files.scene), files.scene);
        const auto sharp = app.renderer.pixels();
        const auto sharpFaces = app.renderer.stats().triangles;
        expect(box().bevel.radius == 0 && box().bevel.segments == 3, "New boxes start sharp at three steps");
        corner();
        expand();
        field("Steps / half arc", "15", 0, 8);
        expect(app.renderer.pixels() == sharp && app.renderer.stats().triangles == sharpFaces,
               "Changing steps alone does not round a zero-radius box");
        field("Radius (m)", "0.35", .35f, 8);
        const auto rounded = app.scene;
        const auto image = app.renderer.pixels();
        const auto fine = app.renderer.stats().triangles;
        expect(bevelRadius(box()) == .35f && fine > sharpFaces && image != sharp,
               "A visible bevel adds geometry at the requested radius");
        corner();
        still(L"bevel-editor.png");
        field("Steps / half arc", "0", .35f, 1);
        expect(app.renderer.stats().triangles < fine && app.renderer.stats().triangles > sharpFaces,
               "The minimum count still renders a bevel");
        field("Radius (m)", "-1", 0, 1);
        expect(app.renderer.pixels() == sharp, "Zero restores the original sharp image");
        field("Radius (m)", "50001", 49000, 1);
        expect(std::abs(bevelRadius(box()) - .49f) < .00001f, "A one-metre Z side caps the effective value");
        for (int i = 0; i < 3; ++i)
            key(ImGuiKey_Z, true);
        expect(same(app.scene, rounded) && app.renderer.pixels() == image && app.history.size() == 2,
               "Undo all three limits to restore the rounded mesh and both settings");
        aim(ImHashStr("Reset", 0, bevel()), "Reset", 530, 45);
        click();
        expect(same(app.scene, original) && app.history.size() == 3 && app.future.empty() &&
                   app.renderer.pixels() == sharp,
               "One Reset restores both defaults and clears redo");
        key(ImGuiKey_Z, true);
        expect(same(app.scene, rounded), "Undo the full reset");
        key(ImGuiKey_Y, true);
        expect(same(app.scene, original), "Redo the full reset");
        key(ImGuiKey_Z, true);
        key(ImGuiKey_S, true);
        expect(!app.dirty && same(loadScene(files.scene), rounded), "Save both settings to a Unicode path");
        app.open(files.scene);
        app.select(subject);
        key(ImGuiKey_G);
        settle();
        expect(app.history.empty() && same(app.scene, rounded) && app.renderer.pixels() == image,
               "Reload the authored bevel and identical view");
    }
    void guards() {
        phase = "Taper and edit guards";
        const auto rounded = app.scene;
        const auto image = app.renderer.pixels();
        expand();
        expect(app.beginTaper(), "A beveled box can still enter Face taper");
        app.taperEdit.draft.scale = .55f;
        app.repaint = true;
        settle();
        const auto preview = app.renderer.pixels();
        expect(preview != image && same(app.scene, rounded), "A taper preview stays outside the document");
        aim(ImHashStr("##value", 0, ImHashStr("Radius (m)", 0, bevel())), "Radius (m)", 456, 70, true);
        click();
        expect(!app.liveEdit && app.taperEdit.entity == subject && !app.dirty && app.history.empty(),
               "The radius is disabled during a taper draft");
        expect(app.applyTaper(), "Apply taper on the rounded box");
        settle();
        auto tapered = rounded;
        tapered.entities.front().taper.scale = .55f;
        expect(same(app.scene, tapered) && app.renderer.pixels() == preview && bevelRadius(box()) == .35f,
               "Applying taper keeps the exact radius, steps and preview image");
        corner();
        key(ImGuiKey_Z, true);
        expect(same(app.scene, rounded) && app.renderer.pixels() == image && !app.dirty,
               "Undo only the taper");
        for (bool lock : {true, false}) {
            key(lock ? ImGuiKey_L : ImGuiKey_H, lock);
            const auto before = app.scene;
            expect(lock ? box().locked : !box().enabled, "Establish a real inspection guard");
            toggle(true);
            expect(same(app.scene, before) && app.history.size() == 1, "Locked or hidden boxes reject edits");
            key(ImGuiKey_Z, true);
        }
        app.select(18);
        settle();
        const auto text = frame(true);
        expect(text.find("Sphere") != std::string::npos && text.find("Bevel") == std::string::npos &&
                   text.find("Steps / half arc") == std::string::npos && same(app.scene, rounded) &&
                   !app.dirty,
               "A sphere has no inherited bevel controls or scene changes");
    }

    void planar(bool compact) {
        phase = compact ? "Compact 2D at 150 percent" : "Layered 2.5D";
        const auto s = fixture(compact ? Dimension::Flat : Dimension::Layered);
        load(s, {}, compact);
        if (compact && frame(true).find("Steps / half arc") != std::string::npos)
            toggle(); // Exercise the reveal on this display, even if the previous panel was open.
        expand();
        // A point 0.03 m inside the sharp XY corner is clear of the arc
        // after a 0.245 m bevel. The 2D camera has a 4 m vertical span.
        auto pickCorner = [&] {
            const float u = .5f + 1.17f * app.viewHeight / (4 * app.viewWidth);
            return app.renderer.pick(app.scene, u, .5f - .97f / 4);
        };
        const auto initial = app.renderer.pixels();
        if (compact)
            expect(pickCorner() == subject, "The sharp 2D corner is selectable");
        field("Radius (m)", "0.8", .8f, 3);
        const auto limited = app.scene;
        const auto text = frame(true);
        expect(std::abs(bevelRadius(box()) - .245f) < .00001f && app.renderer.pixels() != initial &&
                   text.find("Limited by Z to 0.245 m") != std::string::npos &&
                   text.find("49%") != std::string::npos,
               "Both planar modes retain the requested radius and explain the visual Z constraint");
        if (compact) {
            expect(!pickCorner() && app.renderer.pick(app.scene, .5f, .5f) == subject,
                   "Rounded 2D picking excludes the clipped corner but keeps the face");
            move(787, 345);
            io.AddMouseWheelEvent(0, -1);
            settle();
            expect(inspector()->Scroll.y > 0, "The compact inspector scrolls");
            aim(ImHashStr("##value", 0, ImHashStr("Steps / half arc", 0, bevel())), "Steps", 493);
            still(L"bevel-compact-150.png");
        }
        int z = 2;
        const auto size = ImHashStr("Size   (m)", 0, inspector()->ID);
        aim(ImHashStr("##axis", 0, ImHashData(&z, sizeof(z), size)), "Size Z", 418, 40);
        enter("3");
        auto larger = limited;
        larger.entities.front().size.z = 3;
        expect(same(app.scene, larger) && bevelRadius(box()) == .8f &&
                   frame(true).find("Effective  0.8 m") != std::string::npos,
               "Increasing depth restores the saved request without retyping the radius");
        key(ImGuiKey_Z, true);
        expect(same(app.scene, limited), "Undo depth separately from bevel");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, s) && app.renderer.pixels() == initial,
               "Undo the bevel and recover the sharp planar rendering");
    }

    void gravity() {
        phase = "Gravity scale";
        auto s = fixture();
        for (auto kind : {Body::Static, Body::Kinematic, Body::Dynamic}) {
            s.entities.front().body = kind;
            load(s);
            io.DisplaySize.y = 1040;
            app.switchWorkspace(1);
            settle();
            const auto text = frame(true);
            expect(text.find("Motion") != std::string::npos &&
                       (text.find("Gravity scale") != std::string::npos) == (kind == Body::Dynamic),
                   "The Physics inspector exposes gravity scale only on dynamic bodies");
        }
        expect(box().gravityScale == 1, "A new dynamic body uses world gravity");
        auto edit = [&](const char* input, float expected) {
            const auto label = ImHashStr("Gravity scale", 0, inspector()->ID);
            aim(ImHashStr("##value", 0, label), "Gravity scale", 728);
            enter(input);
            s.entities.front().gravityScale = expected;
            expect(same(app.scene, s) && box().gravityScale == expected && !app.liveEdit,
                   "A signed gravity multiplier edits only the selected dynamic body");
        };
        edit("-33", -10);
        edit("0", 0);
        edit("15", 10);
        key(ImGuiKey_Z, true);
        expect(app.history.size() == 2 && box().gravityScale == 0, "Undo restores zero gravity");
        key(ImGuiKey_Y, true);
        expect(same(app.scene, s), "Redo restores the upper limit");
    }

    void run(ID3D11Device* gpu, ID3D11DeviceContext* ctx) {
        device = gpu;
        context = ctx;
        app.init(nullptr, gpu, ctx);
        io.IniFilename = io.LogFilename = nullptr;
        io.DeltaTime = 1.f / 60;
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        modeling();
        guards();
        planar(false);
        planar(true);
        gravity();
    }
};
} // namespace meridian

int main() {
    using meridian::ComPtr;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                 &device, nullptr, &context))) {
        CoUninitialize();
        return 2;
    }
    ImGui::CreateContext();
    const bool initialized = ImGui_ImplDX11_Init(device.Get(), context.Get());
    int result = 0;
    try {
        if (!initialized)
            throw std::runtime_error("Cannot initialize the D3D11 UI backend");
        meridian::StudioChecks{}.run(device.Get(), context.Get());
        std::cout << meridian::checks << " independent bevel editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", bevel editor check " << meridian::checks + 1 << " failed. "
                  << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
