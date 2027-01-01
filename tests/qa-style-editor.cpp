// Exercise the actual style picker, editor history, viewport and PNG path on WARP.
// MERIDIAN_STYLE_CAPTURE may point at a fresh folder for optional full-client captures.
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
constexpr uint32_t subject = 17;
const char* phase = "Initialization";
int checks = 0;
void expect(bool pass, const char* why) {
    if (!pass)
        throw std::runtime_error(why);
    ++checks;
}

struct Files {
    fs::path dir = fs::current_path() / (L"qa-style-" + std::to_wstring(GetCurrentProcessId()));
    fs::path captures;
    std::string scene = utf8((dir / L"Studio Ω.meridian").native());
    std::string other = utf8((dir / L"Next.meridian").native());
    std::string current = utf8((dir / L"Current.png").native());
    std::string recorded = utf8((dir / L"Recorded.png").native());
    Files() {
        wchar_t* destination = nullptr;
        size_t n = 0;
        if (_wdupenv_s(&destination, &n, L"MERIDIAN_STYLE_CAPTURE"))
            throw std::runtime_error("Cannot read MERIDIAN_STYLE_CAPTURE");
        if (destination && *destination)
            captures = destination;
        std::free(destination);
        if (!captures.empty())
            expect(fs::create_directories(captures), "Choose a fresh capture folder");
        expect(fs::create_directory(dir), "Use an exclusive folder for the temporary scene and PNGs");
    }
    ~Files() {
        std::error_code ec;
        for (auto name : {L"Studio Ω.meridian", L"Next.meridian", L"Current.png", L"Recorded.png"})
            fs::remove(dir / name, ec);
        fs::remove(dir, ec);
    }
};

Scene fixture() {
    Scene s;
    s.name = "Surface studies";
    s.style = Style::Clean;
    s.duration = 2;
    s.environment.background = {.065f, .076f, .125f};
    s.environment.shadows = false;
    s.camera.position = {-.8f, 1.6f, -6};
    setKey(s, 0, s.camera);
    auto end = s.camera;
    end.position.x = 1.4f;
    setKey(s, 2, end);
    auto shape = [&](uint32_t id, const char* name, Shape type, Vec3 pos, Vec3 size, Vec3 color) -> Entity& {
        auto& e = s.entities.emplace_back();
        e.id = id;
        e.name = name;
        e.shape = type;
        e.position = pos;
        e.size = size;
        e.color = color;
        return e;
    };
    auto& box = shape(subject, "Coral", Shape::Box, {-1.4f, 0, 0}, {1.35f, 1.5f, 1.35f}, {.95f, .35f, .29f});
    setTransformKey(box, 0);
    auto finish = box;
    finish.position.x = -.45f;
    finish.rotation.y = 58;
    setTransformKey(finish, 2);
    box.keys = finish.keys;
    shape(28, "Jade", Shape::Sphere, {1.25f, 0, 0}, {1.65f, 1.65f, 1.65f}, {.18f, .82f, .69f});
    shape(42, "Plinth", Shape::Box, {0, -.93f, 0}, {5.3f, .21f, 2.5f}, {.75f, .58f, .3f});
    return s;
}

Scene sampled(Scene s, double t) {
    s.camera = sampleCamera(s, t);
    sampleTransforms(s, t);
    return s;
}
bool same(const Scene& a, const Scene& b) {
    return a.sampleTime == b.sampleTime && serializeScene(a) == serializeScene(b);
}
} // namespace

struct StudioChecks {
    Files files;
    Studio app;
    Renderer reference;
    ImGuiIO& io = ui::GetIO();
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;

    void frame() {
        ImGui_ImplDX11_NewFrame();
        ui::NewFrame();
        app.frame(io.DeltaTime);
        ui::Render();
        if (!app.error.empty() || !app.viewportError.empty() || !app.renderer.warning().empty())
            throw std::runtime_error(app.error + app.viewportError + app.renderer.warning());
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
    bool open() const { return app.styleMenuOpen && ui::GetCurrentContext()->OpenPopupStack.Size == 1; }
    void closed() {
        expect(!app.styleMenuOpen && !app.stylePreview && ui::GetCurrentContext()->OpenPopupStack.empty(),
               "The style menu and temporary override are both closed");
    }
    void menu() {
        closed();
        move(io.DisplaySize.x > 1000 ? 1025.f : 571.f, 82);
        const auto& g = *ui::GetCurrentContext();
        auto* w = ui::FindWindowByName("Viewport");
        expect(w && w == g.HoveredWindow && g.HoveredId == ImHashStr("##style", 0, w->ID) &&
                   !g.HoveredIdIsDisabled,
               "The viewport style selector is visible and enabled");
        click();
        expect(open(), "Open the style picker from its live control");
    }
    void hover(Style style) {
        constexpr const char* names[] = {"Pixel 16-bit", "Pixel 32-bit", "High res",
                                         "Cartoon",      "Realistic",    "Cinematic"};
        auto& g = *ui::GetCurrentContext();
        expect(open(), "The picker remains available");
        auto* popup = g.OpenPopupStack.back().Window;
        expect(popup && popup->Pos.x >= 0 && popup->Pos.y >= 0 &&
                   popup->Pos.x + popup->Size.x <= io.DisplaySize.x + 1 &&
                   popup->Pos.y + popup->Size.y <= io.DisplaySize.y + 1 && !popup->ScrollMax.x &&
                   !popup->ScrollMax.y,
               "All six choices fit inside the native client without scrolling");
        const auto id = ImHashStr(names[int(style)], 0, popup->ID);
        const float y = popup->Pos.y + popup->WindowPadding.y + 39 + int(style) * 32;
        for (int i = 0; i < 9; ++i) {
            move(popup->Pos.x + 52, y + (i % 2 ? -8 : 8) * ((i + 1) / 2));
            if (g.HoveredWindow == popup && g.HoveredId == id && !g.HoveredIdIsDisabled) {
                settle();
                const auto expected = style == app.scene.style ? std::nullopt : std::optional<Style>{style};
                expect(open() && app.stylePreview == expected, "The exact hovered row controls the preview");
                return;
            }
        }
        throw std::runtime_error(std::string("Could not hover the style row for ") + names[int(style)]);
    }

    // Logged strings survive clipping. A partially cut glyph, such as the D
    // in the compact 2.5D selector, no longer has its complete atlas rectangle.
    void compactHeader() {
        auto* w = ui::FindWindowByName("Viewport");
        expect(w && w->Active, "The compact viewport is present");
        const auto& v = w->DrawList->VtxBuffer;
        const auto& glyphs =
            app.ui->GetFontBaked(ui::GetStyle().FontSizeBase, io.DisplayFramebufferScale.x)->Glyphs;
        std::string text;
        for (int i = 0; i + 3 < v.Size; ++i) {
            if (v[i].pos.y >= w->Pos.y + 45)
                continue;
            const auto a = v[i].uv, b = v[i + 2].uv;
            for (const auto& g : glyphs) {
                if (g.Visible && a.x == g.U0 && a.y == g.V0 && b.x == g.U1 && b.y == g.V1) {
                    if (g.Codepoint > 32 && g.Codepoint < 127)
                        text += char(g.Codepoint);
                    i += 3;
                    break;
                }
            }
        }
        if (text.find("2.5D") == std::string::npos || text.find("Highres") == std::string::npos)
            throw std::runtime_error("Clipped dimension or style. Complete header glyphs: " + text);
    }

    // The heading, hint and keyboard focus rectangle also use gold. Inspect
    // each row's interior, where the check is drawn beside the name.
    void checkMarker() {
        expect(open(), "Inspect the authored marker inside the open picker");
        const auto* popup = ui::GetCurrentContext()->OpenPopupStack.back().Window;
        const float top = popup->Pos.y + popup->WindowPadding.y + 39;
        unsigned marked = 0;
        float left = popup->Size.x, right = 0;
        for (const auto& v : popup->DrawList->VtxBuffer) {
            const float x = v.pos.x - popup->Pos.x;
            if (x < 18 || x > popup->Size.x - 18)
                continue;
            const auto c = ui::ColorConvertU32ToFloat4(v.col);
            if (c.w < .5f || c.x - c.z < .25f || c.y - c.z < .12f)
                continue;
            for (int row = 0; row < 6; ++row) {
                if (std::abs(v.pos.y - (top + row * 32)) < 10) {
                    marked |= 1u << row;
                    left = std::min(left, x);
                    right = std::max(right, x);
                }
            }
        }
        if (marked != (1u << int(app.scene.style)))
            throw std::runtime_error("Unexpected marker rows. Authored index " +
                                     std::to_string(int(app.scene.style)) + ", row mask " +
                                     std::to_string(marked));
        expect(right - left >= 7 && right - left <= 20, "The authored row contains a check-sized mark");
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

    // No preview override on the independent renderer. The same pose with
    // its style explicitly authored must match the texture shown by ImGui.
    std::vector<uint8_t> view(Scene expected, Style style) {
        auto* w = ui::FindWindowByName("Viewport");
        const auto id = reinterpret_cast<ImTextureID>(app.renderer.view());
        expect(w && w->Active && id &&
                   std::any_of(
                       w->DrawList->CmdBuffer.begin(), w->DrawList->CmdBuffer.end(),
                       [&](const ImDrawCmd& cmd) { return cmd.TexRef._TexID == id && cmd.ElemCount >= 6; }),
               "ImGui submits the actual preview texture");
        const bool film = app.workspace == 2;
        expected.style = style;
        reference.draw(expected, app.viewWidth, app.viewHeight, !film && app.grid, film ? 0 : app.selection);
        auto image = app.renderer.pixels();
        expect(reference.warning().empty() && image == reference.pixels() &&
                   app.renderer.stats().width == reference.stats().width &&
                   app.renderer.stats().height == reference.stats().height,
               "Viewport pixels and internal resolution match the explicitly styled shot");
        return image;
    }

    std::vector<uint8_t> png(const Scene& expected, bool recorded) {
        const auto file = recorded ? files.recorded : files.current;
        app.stillWidth = 320;
        app.stillHeight = 180;
        app.recordedFrame = recorded;
        app.pendingPNG = file;
        settle();
        const auto saved = loadImage(file);
        reference.drawStill(expected, 320, 180);
        expect(app.pendingPNG.empty() && !app.recordedFrame && saved.width == 320 && saved.height == 180 &&
                   saved.rgba == reference.pixels(),
               "PNG contains the intended pose and committed style only");
        return saved.rgba;
    }

    // Deliberately different unkeyed edits at two playheads. Neither the
    // authored camera nor the object's recorded transform can stand in for these.
    Scene draft(double t, float direction) {
        app.select(subject);
        app.seek(t);
        app.motion.camera.position.x += 1.7f * direction;
        app.motion.camera.target.y += .34f * direction;
        app.motion.camera.fov = 40;
        auto& e = app.motion.entities.front();
        e.position.y += .66f * direction;
        e.rotation.z += 24 * direction;
        e.size.x = 1.8f;
        app.repaint = true;
        settle();
        return app.motion;
    }
    void preserved(const Scene& document, const Scene& pose) {
        expect(same(app.scene, document) && same(app.motion, pose) && app.time == pose.sampleTime &&
                   app.workspace == 2 && app.selection == subject && !app.playing && !app.simulating,
               "Both unkeyed transforms, their tracks, the playhead and selection survive");
    }

    void cinematic() {
        phase = "Sequence and popup guards";
        saveScene(fixture(), files.scene);
        auto other = fixture();
        other.name = "Other document";
        saveScene(other, files.other);
        const auto original = loadScene(files.scene);
        const auto bytes = readBytes(files.scene, 1u << 20);
        app.loaded(original, files.scene);
        app.switchWorkspace(2);
        app.select(subject);
        app.seek(.5);
        settle();
        menu();
        hover(Style::Cartoon);
        app.import(files.other); // Shell drop while the original document is still clean.
        settle();
        expect(open() && app.path == files.scene && same(app.scene, original) && !app.dirty,
               "A shell drop cannot replace the scene under the picker");
        key(ImGuiKey_Escape);
        closed();

        app.motion.entities.front().position.y += .25f;
        key(ImGuiKey_K);
        const auto earlier = app.scene;
        const auto revision = app.revision;
        expect(earlier.entities.front().keys.size() == 3 && app.history.size() == 1 && app.dirty,
               "Record a transform key before the style change");
        const auto pose = draft(.75, 1);
        const auto clean = view(pose, Style::Clean);
        menu();
        hover(Style::Cartoon);
        const auto preview = view(pose, Style::Cartoon);
        expect(preview != clean, "The preview has a real effect on the displayed pixels");
        checkMarker();
        capture(L"style-sequence.png");
        io.AddKeyEvent(ImGuiKey_Space, true);
        settle();
        expect(open() && !app.playing && app.renderer.pixels() == clean,
               "Holding Space compares against the exact original without playing");
        capture(L"style-original.png");
        key(ImGuiKey_Enter);
        expect(open() && app.renderer.pixels() == clean && app.revision == revision,
               "Enter while comparing the original cannot apply the hidden preview");
        io.AddKeyEvent(ImGuiKey_Space, false);
        settle();
        expect(open() && app.renderer.pixels() == preview, "Releasing Space returns to the same preview");
        key(ImGuiKey_F5);
        key(ImGuiKey_K);
        key(ImGuiKey_S, true);
        key(ImGuiKey_E, true);
        expect(open() && !app.showStill && !app.shot.texture && app.pendingPNG.empty() &&
                   app.revision == revision && app.history.size() == 1 && app.dirty &&
                   readBytes(files.scene, 1u << 20) == bytes,
               "Popup shortcuts cannot simulate, key, save or start an export");
        preserved(earlier, pose);
        key(ImGuiKey_Escape);
        settle();
        closed();
        expect(app.renderer.pixels() == clean, "Escape restores the original rendered shot");
        preserved(earlier, pose);

        menu();
        hover(Style::Pixel16);
        move(300, 82); // Scene tab, outside the menu.
        click();
        closed();
        preserved(earlier, pose);
        expect(app.renderer.pixels() == clean && app.revision == revision && app.history.size() == 1,
               "Dismissal does not switch workspaces or commit the hovered style");

        phase = "Apply, save and export";
        menu();
        hover(Style::Cartoon);
        click();
        closed();
        auto applied = earlier;
        auto current = pose;
        applied.style = current.style = Style::Cartoon;
        preserved(applied, current);
        expect(app.renderer.pixels() == preview && app.revision != revision && app.history.size() == 2 &&
                   app.future.empty() && app.dirty,
               "Click commits exactly the previewed style once");
        key(ImGuiKey_S, true);
        const auto saved = app.revision;
        expect(!app.dirty && app.savedRevision == saved && same(loadScene(files.scene), applied),
               "Save records the chosen style and earlier key without baking either unkeyed edit");
        auto recorded = sampled(applied, app.time);
        const auto still = png(current, false);
        expect(png(recorded, true) != still, "Current and recorded images differ at this playhead");
        // Each individual edit must be visible. A blank or occluded test target
        // could otherwise conceal the loss of one of the two drafts.
        auto control = current;
        control.camera = recorded.camera;
        reference.drawStill(control, 320, 180);
        expect(reference.pixels() != still, "The draft camera independently changes the image");
        control = current;
        control.entities = recorded.entities;
        reference.drawStill(control, 320, 180);
        expect(reference.pixels() != still, "The draft object independently changes the image");
        preserved(applied, current);
        expect(app.renderer.pixels() == preview && !app.dirty, "Exports restore the styled current pose");

        phase = "Interleaving key and style history";
        app.select(0);
        app.seek(1.25);
        app.motion.camera.fov = 59;
        key(ImGuiKey_K);
        const auto later = app.scene;
        expect(later.keys.size() == 3 && app.history.size() == 3 && app.dirty,
               "Record a camera key after the saved style change");
        key(ImGuiKey_Z, true);
        expect(same(app.scene, applied) && !app.dirty, "First undo removes only the later camera key");
        auto second = draft(1.5, -1);
        key(ImGuiKey_Z, true);
        second.style = Style::Clean;
        preserved(earlier, second);
        expect(app.revision == revision && app.dirty && app.future.size() == 2,
               "Style undo at a different time preserves the new pose and both redo steps");
        view(second, Style::Clean);
        key(ImGuiKey_Y, true);
        second.style = Style::Cartoon;
        preserved(applied, second);
        expect(app.revision == saved && !app.dirty, "Style redo restores the saved revision");
        view(second, Style::Cartoon);
        key(ImGuiKey_Y, true);
        expect(same(app.scene, later) && app.dirty && app.future.empty(), "Redo restores the later key");
        for (int i = 0; i < 3; ++i)
            key(ImGuiKey_Z, true);
        expect(same(app.scene, original) && app.history.empty() && app.future.size() == 3,
               "Both key edits and the style can be undone back to the initial document");
    }

    void mixedInput(const Scene& flat) {
        const auto revision = app.revision;
        auto navigate = [&] {
            menu();
            key(ImGuiKey_DownArrow);
            settle();
            expect(open() && app.stylePreview == Style::Cartoon, "Keyboard focus starts on Cartoon");
        };
        auto apply = [&](Style style, ImGuiKey enter) {
            hover(style);
            const auto preview = view(flat, style);
            if (style == Style::Pixel32)
                capture(L"style-mixed.png");
            checkMarker();
            key(enter);
            settle();
            closed();
            auto expected = flat;
            expected.style = style;
            expect(same(app.scene, expected) && app.renderer.pixels() == preview && app.history.size() == 1 &&
                       app.future.empty() && app.dirty,
                   "Enter applies the visible preview, even when keyboard focus was on another row");
            key(ImGuiKey_Z, true);
            expect(same(app.scene, flat) && !app.dirty && app.revision == revision && app.history.empty(),
                   "One undo removes the mixed-input edit");
        };
        phase = "Mouse preview and Enter";
        menu();
        apply(Style::Pixel16, ImGuiKey_Enter);
        phase = "Arrow preview followed by a different pointer target";
        navigate();
        apply(Style::Pixel32, ImGuiKey_Enter);
        navigate();
        apply(Style::Pixel16, ImGuiKey_KeypadEnter);
        navigate();
        hover(Style::Clean);
        key(ImGuiKey_Enter);
        settle();
        closed();
        expect(app.revision == revision && !app.dirty && app.history.empty() && app.future.size() == 1,
               "Returning to the authored row by pointer preserves redo and ignores the old arrow target");
    }

    void compact() {
        phase = "Flat preview and compact selector";
        auto flat = fixture();
        flat.dimension = Dimension::Flat;
        flat.camera = defaultCamera(flat.dimension);
        flat.camera.span = 5;
        flat.keys.clear();
        flat.entities.front().keys.clear();
        flat.entities.front().position.x = -.55f;
        flat.entities[1].position = {.52f, .18f, 2};
        flat.environment.shadows = true;
        flat.environment.bloom = .5f;
        auto& lamp = flat.entities.emplace_back();
        lamp.id = 73;
        lamp.name = "Light";
        lamp.light.kind = LightKind::Point;
        lamp.position = {0, 0, -1};
        app.loaded(flat, {});
        app.grid = false;
        io.DisplaySize = {904, 572};
        move(10, 10);
        settle();
        const auto original = view(flat, Style::Clean);
        const auto revision = app.revision;
        menu();
        hover(Style::Realistic);
        expect(view(flat, Style::Realistic) == original, "Flat Realistic keeps the original unlit colors");
        hover(Style::Cartoon);
        expect(view(flat, Style::Cartoon) != original, "Cartoon adds outlines even on unlit shapes");
        hover(Style::Pixel32);
        const auto wide = view(flat, Style::Pixel32);
        expect(app.renderer.stats().height == 360, "Pixel 32-bit limits the grid to 360 rows");
        hover(Style::Pixel16);
        const auto retro = view(flat, Style::Pixel16);
        expect(app.renderer.stats().height == 180 && retro != wide &&
                   std::all_of(retro.begin(), retro.end(), [](uint8_t c) { return c % 17 == 0; }),
               "Pixel 16-bit uses 180 rows and 16 discrete levels per channel");
        capture(L"style-compact.png");
        hover(Style::Clean);
        click();
        closed();
        expect(same(flat, app.scene) && app.revision == revision && !app.dirty && app.history.empty(),
               "Choosing the original after several previews is a true no-op");

        phase = "150 percent and keyboard activation";
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        settle();
        menu();
        hover(Style::Cinematic);
        view(flat, Style::Cinematic);
        const auto stats = app.renderer.stats();
        expect(stats.height == std::lround(app.viewHeight * 1.5) && !stats.bloomPasses &&
                   !stats.localLights && !stats.shadowDraws && !stats.shadowFaceDraws &&
                   app.renderer.pick(flat, .5f, .5f) == 28,
               "2D Cinematic supersamples without lighting or bloom and keeps layer-order IDs");
        capture(L"style-compact-150.png");
        key(ImGuiKey_Escape);
        closed();
        expect(same(flat, app.scene) && !app.dirty, "Scale changes and hover leave authored lights intact");
        menu();
        key(ImGuiKey_DownArrow);
        settle();
        expect(open() && app.stylePreview == Style::Cartoon, "Down previews the next style by keyboard");
        const auto cartoon = view(flat, Style::Cartoon);
        key(ImGuiKey_Enter);
        settle();
        closed();
        expect(app.scene.style == Style::Cartoon && app.history.size() == 1 &&
                   app.renderer.pixels() == cartoon,
               "Enter commits the keyboard preview in one operation");
        key(ImGuiKey_Z, true);
        expect(same(flat, app.scene) && !app.dirty, "Compact style undo returns to the original document");
        mixedInput(flat);

        phase = "Layered viewport";
        auto layered = fixture();
        layered.dimension = Dimension::Layered;
        app.loaded(layered, {});
        app.select(subject);
        io.DisplayFramebufferScale = {1, 1};
        settle();
        compactHeader();
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        settle();
        compactHeader();
        const auto selected = view(layered, Style::Clean);
        menu();
        hover(Style::Pixel16);
        expect(view(layered, Style::Pixel16) != selected,
               "Preview includes the grid and selected mesh outline");
        capture(L"style-layered.png");
        key(ImGuiKey_Escape);
        settle();
        closed();
        expect(app.grid && app.selection == subject && app.renderer.pixels() == selected && !app.dirty,
               "Cancel brings back the same grid, outline and selected layer");
        key(ImGuiKey_F5);
        move(571, 82);
        const auto& g = *ui::GetCurrentContext();
        auto* w = ui::FindWindowByName("Viewport");
        expect(app.simulating && w && g.HoveredWindow == w && g.HoveredId == ImHashStr("##style", 0, w->ID) &&
                   g.HoveredIdIsDisabled,
               "The selector is disabled during simulation");
        click();
        closed();
        key(ImGuiKey_F5);
        expect(!app.simulating && same(layered, app.scene), "Simulation cannot commit a preview");
    }

    void run(ID3D11Device* gpu, ID3D11DeviceContext* ctx) {
        device = gpu;
        context = ctx;
        app.init(nullptr, gpu, ctx);
        reference.init(gpu, ctx);
        io.IniFilename = io.LogFilename = nullptr;
        io.DeltaTime = 1.f / 60;
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        cinematic();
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
        std::cout << meridian::checks << " independent style editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", style editor check " << meridian::checks + 1 << " failed. "
                  << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
