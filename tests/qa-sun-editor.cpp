// Native World inspector checks on WARP. MERIDIAN_SUN_CAPTURE may name a new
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
#include <string>
#include <vector>

namespace meridian {
namespace {
namespace ui = ImGui;
const char* phase = "Initialization";
int checks = 0;
void expect(bool pass, const char* why) {
    if (!pass)
        throw std::runtime_error(why);
    ++checks;
}

struct Files {
    fs::path dir = fs::current_path() / (L"qa-sun-" + std::to_wstring(GetCurrentProcessId()));
    fs::path captures;
    std::string scene = utf8((dir / L"Sun Ω.meridian").native());
    Files() {
        wchar_t* destination = nullptr;
        size_t n = 0;
        if (_wdupenv_s(&destination, &n, L"MERIDIAN_SUN_CAPTURE"))
            throw std::runtime_error("Cannot read MERIDIAN_SUN_CAPTURE");
        if (destination && *destination)
            captures = destination;
        std::free(destination);
        if (!captures.empty())
            expect(fs::create_directories(captures), "Choose a fresh capture folder");
        expect(fs::create_directory(dir), "Use an exclusive folder for the temporary scene");
    }
    ~Files() {
        std::error_code ec;
        fs::remove(dir / L"Sun Ω.meridian", ec);
        fs::remove(dir, ec);
    }
};

Scene fixture() {
    Scene s;
    s.name = "Sun study";
    s.dimension = Dimension::Space;
    s.style = Style::Realistic;
    s.camera.position = {3, 5, -7};
    s.camera.target = {0, .8f, 0};
    s.camera.fov = 39;
    s.environment.sun = {-.75f, 1, -.35f};
    s.environment.ambient = .18f;
    s.environment.shadows = true;
    auto& plate = s.entities.emplace_back();
    plate.name = "Receiver";
    plate.id = 1;
    plate.size = {8, .2f, 5.6f};
    plate.position.y = -.1f;
    plate.castShadow = false;
    plate.color = {.86f, .78f, .66f};
    auto& ball = s.entities.emplace_back();
    ball.id = 2;
    ball.name = "Suspended sphere";
    ball.shape = Shape::Sphere;
    // Keep the floating shadow clear of the column in the compact viewport.
    ball.position = {-2.2f, 1.85f, -.65f};
    ball.size = {1.4f, 1.4f, 1.4f};
    ball.color = {.2f, .65f, .7f};
    auto& post = s.entities.emplace_back();
    post.id = 3;
    post.name = "Column";
    post.position = {.92f, .9f, -.6f};
    post.size = {.82f, 1.8f, .82f};
    post.color = {.8f, .36f, .22f};
    return s;
}

bool same(const Scene& a, const Scene& b) {
    return a.environment.sunDiameter == b.environment.sunDiameter && serializeScene(a) == serializeScene(b);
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

    // Locate the drawn control by the same glyphs a user sees, then require its
    // actual ImGui ID. A logged string alone cannot detect a clipped degree sign.
    ImVec2 point(const wchar_t* visible, const char* id, const char* scope = nullptr, bool disabled = false) {
        auto* w = ui::FindWindowByName("Properties");
        expect(w && w->Active, "The World inspector is visible");
        const auto& v = w->DrawList->VtxBuffer;
        const auto& glyphs =
            app.ui->GetFontBaked(ui::GetStyle().FontSizeBase, io.DisplayFramebufferScale.x)->Glyphs;
        std::wstring text;
        std::vector<ImRect> boxes;
        for (int i = 0; i + 3 < v.Size; ++i) {
            const auto a = v[i].uv, b = v[i + 2].uv;
            for (const auto& g : glyphs) {
                if (g.Visible && a.x == g.U0 && a.y == g.V0 && b.x == g.U1 && b.y == g.V1) {
                    text += wchar_t(g.Codepoint);
                    boxes.emplace_back(v[i].pos, v[i + 2].pos);
                    i += 3;
                    break;
                }
            }
        }
        const std::wstring token(visible);
        const auto start = text.find(token);
        if (start == std::wstring::npos)
            throw std::runtime_error("Missing or clipped inspector text " + utf8(token) + " in " +
                                     utf8(text));
        const auto end = start + token.size();
        bool visibleText = true;
        for (size_t i = start; i < end; ++i)
            visibleText &= w->InnerClipRect.Contains(boxes[i]);
        expect(visibleText, "The complete label and value lie within the inspector");
        if (scope) {
            // The five characters in e.g. 0.53° must neither cross the label
            // nor wrap onto a different line.
            const auto& caption = boxes[end - 6];
            const auto& first = boxes[end - 5];
            expect(first.Min.x > caption.Max.x && std::abs(first.GetCenter().y - caption.GetCenter().y) < 8,
                   "The degree value fits beside its caption without overlap");
        }
        // Click on a digit, or on the checkbox text, clear of the gap before the field.
        const auto pos = boxes[end - 3].GetCenter();
        move(pos.x, pos.y);
        const auto seed = scope ? ImHashStr(scope, 0, w->ID) : w->ID;
        auto& g = *ui::GetCurrentContext();
        expect(g.HoveredWindow == w && g.HoveredId == ImHashStr(id, 0, seed) &&
                   g.HoveredIdIsDisabled == disabled,
               "The visible control maps to its real ID and expected enabled state");
        return pos;
    }
    ImVec2 diameter(const wchar_t* value, bool disabled = false) {
        const auto text = std::wstring(L"Sundiameter") + value + L"°";
        return point(text.c_str(), "##value", "Sun diameter", disabled);
    }
    void shadows() {
        point(L"Castshadows", "Cast shadows");
        click();
    }
    void type(const wchar_t* before, const char* input, float expected) {
        auto wanted = app.scene;
        wanted.environment.sunDiameter = expected;
        const auto history = app.history.size();
        diameter(before);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        click();
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        expect(ui::GetCurrentContext()->TempInputId != 0, "Ctrl+click enters numeric editing");
        io.AddInputCharactersUTF8(input);
        frame();
        key(ImGuiKey_Enter);
        settle();
        expect(same(app.scene, wanted) && app.dirty && !app.liveEdit && app.history.size() == history + 1 &&
                   app.future.empty(),
               "Typed full degrees change only the diameter, clamped in one undo step");
    }
    void drag(ImVec2 at) {
        // Keep this press clear of the previous numeric double-click position.
        move(at.x - 11, at.y);
        io.AddMouseButtonEvent(0, true);
        frame();
        for (float dx : {1.f, 8.f, 17.f})
            move(at.x + dx, at.y);
        io.AddMouseButtonEvent(0, false);
        settle();
    }
    void hints(bool disabled) {
        const auto text = frame(true);
        expect(text.find("Full angular diameter") != std::string::npos &&
                   text.find("0.53°") != std::string::npos && text.find("0°") != std::string::npos,
               "The field explains the angular convention, daylight value and zero fallback");
        if (disabled)
            expect(text.find("Cast shadows", text.find("Full angular diameter")) != std::string::npos,
                   "The disabled field explains how to re-enable it");
    }
    void cleanView() {
        move(10, 10);
        settle();
        if (app.grid)
            key(ImGuiKey_G);
        expect(!app.grid && !app.dirty && app.history.empty() && !app.selection,
               "Start in the unmodified World inspector with a clear viewport");
    }

    void edits() {
        phase = "Full diameter, limits and undo";
        auto original = fixture();
        expect(original.environment.sunDiameter == 0, "A new environment keeps the existing shadow filter");
        saveScene(original, files.scene, false);
        app.loaded(loadScene(files.scene), files.scene);
        cleanView();
        const auto initial = app.renderer.pixels();
        expect(same(app.scene, original) && app.renderer.stats().shadowDraws > 0,
               "Render a receiving slab and two casters at zero degrees");
        diameter(L"0.00");
        hints(false);
        type(L"0.00", "0.53", .53f);
        const auto daylight = app.scene;
        move(10, 10);
        settle();
        capture(L"sun-editor.png");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && app.history.empty() && app.future.size() == 1 && same(app.scene, original) &&
                   app.renderer.pixels() == initial,
               "Undo restores the original document and viewport bytes");
        key(ImGuiKey_Y, true);
        expect(app.dirty && same(app.scene, daylight) && app.history.size() == 1 && app.future.empty(),
               "Redo restores the full angle, with no radius conversion");
        type(L"0.53", "42", 5);
        const auto soft = app.renderer.pixels();
        expect(soft.size() == initial.size() && app.renderer.stats().shadowDraws > 0,
               "The five-degree viewport keeps its dimensions and shadow casters");
        size_t changedPixels = 0;
        for (size_t i = 1; i < soft.size(); i += 4)
            changedPixels += std::abs(int(soft[i]) - int(initial[i])) > 4;
        expect(changedPixels > 32, "The wider sun changes a visible patch of the viewport");
        type(L"5.00", "-2", 0);
        expect(app.renderer.pixels() == initial, "The lower clamp restores the zero-degree viewport exactly");
        key(ImGuiKey_Z, true);
        expect(app.scene.environment.sunDiameter == 5 && app.renderer.pixels() == soft,
               "Undo of the lower clamp restores the five-degree viewport");
        key(ImGuiKey_Z, true);
        expect(same(app.scene, daylight), "Recover the daylight setting before save");
        key(ImGuiKey_S, true);
        expect(!app.dirty && app.savedRevision == app.revision && same(loadScene(files.scene), daylight),
               "Ctrl+S writes the entire scene and daylight angle to a Unicode path");
        app.open(files.scene);
        cleanView();
        expect(same(app.scene, daylight) && app.future.empty(), "Reopen the saved scene with fresh history");

        phase = "Disabled and restored shadows";
        shadows();
        auto off = daylight;
        off.environment.shadows = false;
        expect(same(app.scene, off) && app.history.size() == 1 && !app.renderer.stats().shadowDraws,
               "The checkbox disables shadows without deleting the angle");
        const auto inactive = app.renderer.pixels();
        const auto rev = app.revision;
        auto at = diameter(L"0.53", true);
        hints(true);
        drag(at);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        diameter(L"0.53", true);
        click();
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        expect(!ui::GetCurrentContext()->TempInputId && !app.liveEdit && app.revision == rev &&
                   app.history.size() == 1 && same(app.scene, off) && inactive == app.renderer.pixels(),
               "A disabled drag and Ctrl+click cannot modify the dormant setting");
        key(ImGuiKey_S, true);
        expect(!app.dirty && same(loadScene(files.scene), off),
               "Saving disabled shadows preserves the angle");
        app.open(files.scene);
        cleanView();
        diameter(L"0.53", true);
        shadows();
        expect(same(app.scene, daylight) && app.renderer.stats().shadowDraws > 0,
               "Re-enabling shadows restores the persisted value");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, off), "Undo returns to the saved dormant state");
    }

    void contexts() {
        phase = "Styles and dimensions";
        auto s = fixture();
        s.environment.sunDiameter = 1.25f;
        s.renderScale = .25f; // Exercise the inspector without expensive full-size reference draws.
        // Tall, unscrolled World inspector so hidden controls cannot be
        // mistaken for controls merely outside the visible region.
        io.DisplaySize = {1422, 1100};
        for (auto d : {Dimension::Space, Dimension::Layered, Dimension::Flat}) {
            s.dimension = d;
            s.camera = defaultCamera(d);
            for (auto style : {Style::Pixel16, Style::Pixel32, Style::Clean, Style::Cartoon, Style::Realistic,
                               Style::Cinematic}) {
                s.style = style;
                app.loaded(s, {});
                move(10, 10);
                settle();
                const bool visible = d != Dimension::Flat && style >= Style::Realistic;
                const auto text = frame(true);
                expect(text.find("Cast shadows") != std::string::npos &&
                           (text.find("Sun diameter") != std::string::npos) == visible,
                       "Only non-flat Realistic and Cinematic show the diameter");
                if (visible)
                    diameter(L"1.25");
                expect(!app.dirty && app.history.empty() && same(app.scene, s),
                       "Inspector visibility never discards a stored angle or edits the scene");
            }
        }

        // Exercise live transitions, where a hidden field could be reset by the
        // dimension change or lost across the narrower style-only undo record.
        s.dimension = Dimension::Space;
        s.camera = defaultCamera(s.dimension);
        s.style = Style::Realistic;
        app.loaded(s, {});
        settle();
        app.changeDimension(Dimension::Flat);
        expect(frame(true).find("Sun diameter") == std::string::npos &&
                   app.scene.environment.sunDiameter == 1.25f,
               "2D hides the setting but keeps the angle");
        key(ImGuiKey_Z, true);
        diameter(L"1.25");
        app.commit("Shading changed", Style::Cartoon);
        expect(frame(true).find("Sun diameter") == std::string::npos &&
                   app.scene.environment.sunDiameter == 1.25f,
               "A style change cannot reset the hidden value");
        key(ImGuiKey_Z, true);
        diameter(L"1.25");
        expect(same(app.scene, s) && !app.dirty, "Undo both transitions back to the original document");
    }

    void compact() {
        phase = "Compact Cinematic inspector at 150 percent";
        auto s = fixture();
        s.style = Style::Cinematic;
        s.environment.sunDiameter = 1.25f;
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        app.loaded(s, {});
        cleanView();
        move(780, 345);
        io.AddMouseWheelEvent(0, -32);
        settle();
        const auto* window = ui::FindWindowByName("Properties");
        expect(window && window->Scroll.y > 0, "A real scroll exposes the compact World controls");
        const auto cast = point(L"Castshadows", "Cast shadows");
        const auto field = diameter(L"1.25");
        expect(field.y > cast.y + 20, "The compact field has its own row below the checkbox");
        drag(field);
        const auto adjusted = app.scene.environment.sunDiameter;
        auto changed = s;
        changed.environment.sunDiameter = adjusted;
        expect(adjusted > 1.25f && adjusted < 5 && same(app.scene, changed) && !app.liveEdit && app.dirty &&
                   app.history.size() == 1,
               "One multi-frame compact drag edits only the angle");
        key(ImGuiKey_Z, true);
        expect(same(app.scene, s) && !app.dirty, "Undo the whole drag in one step");
        key(ImGuiKey_Y, true);
        expect(same(app.scene, changed) && app.dirty, "Redo the exact drag result");
        key(ImGuiKey_Z, true);
        type(L"1.25", "5.00", 5);
        diameter(L"5.00");
        move(10, 10);
        settle();
        capture(L"sun-compact-150.png");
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
        edits();
        contexts();
        compact();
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
        std::cout << meridian::checks << " independent sun editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", sun editor check " << meridian::checks + 1 << " failed. "
                  << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
