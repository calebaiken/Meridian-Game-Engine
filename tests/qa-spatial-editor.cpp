// Native edge sampling controls and export paths. No desktop, chooser, codec or external assets required.
#include "editor/studio.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_internal.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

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
    fs::path dir = fs::current_path() / (L"qa-spatial-" + std::to_wstring(GetCurrentProcessId()));
    fs::path captures;
    std::string document = utf8((dir / L"Edges Ω.meridian").native());
    std::string still = utf8((dir / L"Exposure Ω.png").native());
    std::string movie = utf8((dir / L"Limit Ω.mp4").native());
    Files() {
        wchar_t* target = nullptr;
        size_t length = 0;
        if (_wdupenv_s(&target, &length, L"MERIDIAN_SPATIAL_CAPTURE"))
            throw std::runtime_error("Cannot read MERIDIAN_SPATIAL_CAPTURE");
        if (target && *target)
            captures = target;
        std::free(target);
        if (!captures.empty())
            expect(fs::create_directories(captures), "Choose a fresh MERIDIAN_SPATIAL_CAPTURE directory");
        expect(fs::create_directory(dir), "Use an exclusive folder for the temporary scene and PNG");
    }
    ~Files() {
        std::error_code ec;
        for (auto name : {L"Edges Ω.meridian", L"Exposure Ω.png", L"Limit Ω.mp4"})
            fs::remove(dir / name, ec);
        fs::remove(dir, ec);
    }
    void keep(const Image& image, const wchar_t* name) const {
        if (captures.empty())
            return;
        const auto path = utf8((captures / name).native());
        savePNG(image, path);
        const auto copy = loadImage(path);
        expect(copy.width == image.width && copy.height == image.height && copy.rgba == image.rgba,
               "The optional PNG preserves all submitted pixels");
        std::cout << "Captured " << path << '\n';
    }
};

// Diagonal, sharply contrasting edges reveal stale thumbnails even at small sizes.
// The keyed coral strip and unkeyed camera draft are independently visible.
Scene strips() {
    Scene s;
    s.name = "Edge studies";
    s.style = Style::Clean;
    s.duration = 2;
    s.environment.background = {.018f, .028f, .055f};
    s.environment.shadows = false;
    s.camera.position = {0, 0, -5};
    s.camera.target = {};
    s.camera.fov = 38;
    s.camera.apertureMm = 114;
    s.camera.focusMeters = 2;
    for (int i = 0; i < 7; ++i) {
        auto& e = s.entities.emplace_back();
        e.id = uint32_t(i + 1);
        e.name = "Blade " + std::to_string(i + 1);
        e.size = {i == 0 ? .32f : .035f * i, 2.15f, .02f};
        e.position = {-.62f * (3 - i), 0, 0};
        e.rotation.z = 19;
        e.color = !i ? Vec3{1, .23f, .14f} : (i & 1) ? Vec3{.12f, .91f, .77f} : Vec3{1, .74f, .24f};
        e.emission = 1;
        if (!i) {
            setTransformKey(e, 0);
            auto end = e;
            end.position.y = .6f;
            setTransformKey(end, 2);
            e.keys = end.keys;
        }
    }
    return s;
}
} // namespace

struct StudioChecks {
    Files files;
    Studio app;
    Renderer reference;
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
    void size(bool compact = false) {
        io.DisplaySize = compact ? ImVec2{904, 572} : ImVec2{1422, 853};
        io.DisplayFramebufferScale = compact ? ImVec2{1.5f, 1.5f} : ImVec2{1, 1};
        io.AddMousePosEvent(10, 10);
        settle();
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
    void click() {
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        settle();
    }
    // Require the intended live ImGui ID before pressing. Neighboring rows cannot
    // make the test edit the wrong field when the compact layout changes.
    void point(float x, float y, const char* label, const char* scope = nullptr) {
        auto& g = *ui::GetCurrentContext();
        for (int step = 0; step <= 12; ++step) {
            const int offset = ((step + 1) / 2) * (step % 2 ? -13 : 13);
            io.AddMousePosEvent(x, y + offset);
            frame();
            if (!g.HoveredWindow)
                continue;
            const auto root = g.HoveredWindow->ID;
            const auto seed = scope ? ImHashStr(scope, 0, root) : root;
            if (g.HoveredId == ImHashStr(label, 0, seed))
                return;
        }
        throw std::runtime_error(std::string("Could not hover ") + (scope ? scope : label) + " near " +
                                 std::to_string(int(x)) + ", " + std::to_string(int(y)));
    }
    void button(float x, float y, const char* label) {
        point(x, y, label);
        click();
    }
    void number(float x, float y, const char* label, const char* value) {
        point(x, y, "##value", label);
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
    bool popup() const {
        return ui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    }
    void dismiss() {
        key(ImGuiKey_Escape);
        settle();
        expect(!popup() && !app.shot.texture && !app.shot.pending && !app.recordedFrame &&
                   app.pendingPNG.empty(),
               "Escape releases the preview and clears the pending source");
    }

    Image pixels(ID3D11Texture2D* texture) {
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        expect(d.Format == DXGI_FORMAT_R8G8B8A8_UNORM && d.SampleDesc.Count == 1,
               "Read back the actual RGBA surface");
        d.BindFlags = d.MiscFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> read;
        expect(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &read)), "Allocate a staging surface");
        context->CopyResource(read.Get(), texture);
        Image image{int(d.Width), int(d.Height), std::vector<uint8_t>(size_t(d.Width) * d.Height * 4)};
        D3D11_MAPPED_SUBRESOURCE data{};
        expect(SUCCEEDED(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &data)), "Read the submitted pixels");
        for (UINT y = 0; y < d.Height; ++y)
            std::memcpy(image.rgba.data() + size_t(y) * d.Width * 4,
                        static_cast<const uint8_t*>(data.pData) + size_t(y) * data.RowPitch, d.Width * 4);
        context->Unmap(read.Get(), 0);
        return image;
    }
    void capture(const wchar_t* filename) {
        if (files.captures.empty())
            return;
        io.AddMousePosEvent(10, 10);
        settle();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = UINT(std::lround(io.DisplaySize.x * io.DisplayFramebufferScale.x));
        td.Height = UINT(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> surface;
        ComPtr<ID3D11RenderTargetView> target;
        expect(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &surface)) &&
                   SUCCEEDED(device->CreateRenderTargetView(surface.Get(), nullptr, &target)),
               "Create a full-size render target for the ImGui client");
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        const float clear[] = {0, 0, 0, 1};
        context->ClearRenderTargetView(target.Get(), clear);
        ImGui_ImplDX11_RenderDrawData(ui::GetDrawData());
        context->OMSetRenderTargets(0, nullptr, nullptr);
        auto image = pixels(surface.Get());
        for (size_t i = 3; i < image.rgba.size(); i += 4)
            image.rgba[i] = 255;
        files.keep(image, filename);
    }
    Image tile(int times, int lens, int spatial) {
        settle();
        const auto& p = app.shot;
        if (!p.error.empty())
            throw std::runtime_error(p.error);
        expect(popup() && p.texture && !p.pending && p.width > 0 && p.height > 0,
               "The requested export preview completed");
        expect(p.stats.exposureSamples == uint32_t(times) && p.stats.lensSamples == uint32_t(lens) &&
                   p.stats.spatialSamples == uint32_t(spatial) && p.sampling.spatialSamples == spatial &&
                   p.stats.exposureViews == uint32_t(times * lens * spatial),
               "The settled GPU preview used the requested motion, lens and subpixel counts");
        bool submitted = false;
        for (const auto* list : ui::GetDrawData()->CmdLists)
            for (const auto& cmd : list->CmdBuffer)
                submitted |=
                    cmd.TexRef._TexID == reinterpret_cast<ImTextureID>(p.texture.Get()) && cmd.ElemCount >= 6;
        expect(submitted, "The visible dialog submits that exact preview texture");
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        p.texture->GetResource(&resource);
        expect(SUCCEEDED(resource.As(&texture)), "Resolve the preview tile as a 2D texture");
        auto image = pixels(texture.Get());
        expect(image.width == p.width && image.height == p.height, "The preview size matches the GPU tile");
        return image;
    }
    void png(const Image& expected, bool recorded) {
        // Enter at the successful return from the save dialog. Production code
        // owns the queue, renderer, PNG encoder and atomic file replacement.
        app.stillPreset = 8;
        app.stillWidth = expected.width;
        app.stillHeight = expected.height;
        app.recordedFrame = recorded;
        app.pendingPNG = files.still;
        frame();
        const auto im = loadImage(files.still);
        expect(!app.recordedFrame && app.pendingPNG.empty() && im.width == expected.width &&
                   im.height == expected.height && im.rgba == expected.rgba,
               "The submitted tile agrees byte for byte with the matching exported PNG");
    }
    ImGuiWindow& dialog() const {
        const auto& stack = ui::GetCurrentContext()->OpenPopupStack;
        if (stack.Size != 1 || !stack[0].Window)
            throw std::runtime_error("Expected one export dialog");
        return *stack[0].Window;
    }
    void list(bool movie = false) {
        const ImVec2 p = dialog().Pos;
        const bool film = app.workspace == 2;
        point(p.x + (movie  ? 430
                     : film ? 256
                            : 386),
              p.y + (movie  ? 180
                     : film ? 242
                            : 168),
              "##spatialSamples");
        expect(!ui::GetCurrentContext()->HoveredIdIsDisabled, "Edge sampling can be changed in this mode");
        click();
        const auto& stack = ui::GetCurrentContext()->OpenPopupStack;
        expect(stack.Size == 2 && stack.back().Window, "The sample list opens above the export dialog");
    }
    void choose(int count, bool movie = false) {
        const int other = movie ? app.frameShutter.spatialSamples : app.movieShutter.spatialSamples;
        list(movie);
        auto& g = *ui::GetCurrentContext();
        auto* menu = g.OpenPopupStack.back().Window;
        const auto seed = ImHashData(&count, sizeof(count), menu->ID);
        const auto id = ImHashStr((std::to_string(count) + "×").c_str(), 0, seed);
        const auto rect = menu->InnerRect;
        for (float y = rect.Min.y + 8; y < rect.Max.y; y += 9) {
            io.AddMousePosEvent(rect.GetCenter().x, y);
            frame();
            if (g.HoveredWindow == menu && g.HoveredId == id) {
                click();
                settle();
                break;
            }
        }
        expect(g.OpenPopupStack.Size == 1 && app.frameShutter.spatialSamples == (movie ? other : count) &&
                   app.movieShutter.spatialSamples == (movie ? count : other),
               "Selecting a count affects only this export type and keeps the dialog open");
    }
    void source(bool recorded) {
        const auto p = dialog().Pos;
        button(p.x + (recorded ? 195 : 29), p.y + 57, recorded ? "Recorded sequence" : "Current pose");
        expect(app.recordedFrame == recorded, "The source radio changes the requested frame");
    }
    void destination(bool allowed, bool budget = false) {
        const auto& w = dialog();
        point(w.Pos.x + w.Size.x - 108, w.Pos.y + w.Size.y - 26, "Choose destination…");
        expect(ui::GetCurrentContext()->HoveredIdIsDisabled == !allowed,
               "The destination button honors the effective budget and image size");
        if (budget) {
            const auto text = frame(true);
            expect(text.find("8 × 8 × 8 = 512 views") != text.npos && text.find("Limit 256") != text.npos,
                   "The dialog reports all three factors, requested cost and inclusive limit");
        }
    }
    void allStyles() {
        phase = "Scene camera and the six visual styles";
        for (auto style : {Style::Pixel16, Style::Pixel32, Style::Clean, Style::Cartoon, Style::Realistic,
                           Style::Cinematic}) {
            auto scene = strips();
            scene.camera.apertureMm = 0;
            scene.style = style;
            app.loaded(std::move(scene), {});
            size();
            key(ImGuiKey_E, true);
            const auto one = tile(1, 1, 1);
            reference.draw(app.scene, one.width, one.height, false);
            expect(one.rgba == reference.pixels(), "Default sampling matches the original single draw");
            choose(4);
            const auto four = tile(1, 1, 4);
            reference.drawStill(app.scene, one.width, one.height, 8, 4);
            expect(four.rgba == reference.pixels(), "Four edge samples are available in this style");
            if (style == Style::Pixel16)
                capture(L"spatial-pixel.png");
            choose(1);
            expect(tile(1, 1, 1).rgba == one.rgba, "Returning to 1× exactly restores the original pixels");
            dismiss();
            expect(!app.dirty && app.history.empty(), "Scene export controls are outside scene history");
        }
    }
    void stills() {
        phase = "Unkeyed still and sample-only refresh";
        auto& shutter = app.frameShutter;
        shutter.samples = shutter.lensSamples = 2;
        key(ImGuiKey_E, true);
        const auto one = tile(1, 1, 1);
        expect(one.width == 320 && one.height == 180 && !app.recordedFrame, "Current pose opens at 16:9");
        reference.draw(app.motion, 320, 180, false);
        expect(one.rgba == reference.pixels(), "The sharp draft uses the untouched single-view path");
        list();
        key(ImGuiKey_Escape);
        expect(ui::GetCurrentContext()->OpenPopupStack.Size == 1 && shutter.spatialSamples == 1 &&
                   tile(1, 1, 1).rgba == one.rgba,
               "Escape dismisses just the list and leaves the frame intact");
        choose(16);
        const auto sixteen = tile(1, 1, 16);
        reference.drawStill(app.motion, 320, 180, 2, 16);
        expect(sixteen.rgba != one.rgba && sixteen.rgba == reference.pixels(),
               "Sixteen samples resolve the posed edges at the same revision and size");
        const auto p = dialog().Pos;
        number(p.x + 216, p.y + 162, "Width", "180");
        const auto square = tile(1, 1, 16);
        expect(app.stillWidth == 180 && square.width == 180 && square.height == 180,
               "A width-only edit changes framing and keeps the sample count");
        number(p.x + 216, p.y + 162, "Width", "320");
        expect(tile(1, 1, 16).rgba == sixteen.rgba, "Restoring the aspect reproduces the same pixels");
        choose(4);
        const auto four = tile(1, 1, 4);
        expect(four.rgba != one.rgba && four.rgba != sixteen.rgba, "Each active sampling pattern is visible");

        phase = "Combining motion, aperture and spatial sampling";
        source(true);
        const auto recorded = tile(1, 2, 4);
        expect(app.shot.sampling.recorded && app.shot.sampling.time == 1 && recorded.rgba != four.rgba,
               "The recorded camera has an open pupil at the same playhead");
        button(p.x + 29, p.y + 242, "Motion blur");
        const auto combined = tile(2, 2, 4);
        auto scratch = app.scene;
        const auto exposure = ShutterPlan(scratch, app.movieHz[app.fpsIndex], {2, 180, 2, 4}).at(1);
        reference.drawExposure(scratch, 320, 180, exposure);
        expect(combined.rgba == reference.pixels() && frame(true).find("16 views") != std::string::npos,
               "Recorded samples use the stored track and disclose the actual view count");
        capture(L"spatial-still.png");
        source(false);
        expect(shutter.enabled && tile(1, 1, 4).rgba == four.rgba,
               "Returning to Current pose omits recorded motion but retains AA and the draft");
        dismiss();
        png(four, false);
        png(combined, true);
    }
    void limits() {
        phase = "Compact frame limits at 150 percent";
        const auto prior = readBytes(files.still, 1u << 20);
        auto& shutter = app.frameShutter;
        shutter.samples = shutter.lensSamples = 8;
        size(true);
        key(ImGuiKey_E, true);
        const auto p = dialog().Pos;
        choose(8);
        const auto draft = tile(1, 1, 8);
        source(true);
        destination(false, true);
        expect(!app.shot.texture && !app.shot.pending, "Over-budget frames remove the last valid preview");
        capture(L"spatial-budget-150.png");
        source(false);
        expect(tile(1, 1, 8).rgba == draft.rgba, "Changing source alone recovers the sharp draft");
        number(p.x + 216, p.y + 162, "Width", "8192");
        number(p.x + 216, p.y + 199, "Height", "2049");
        destination(false);
        expect(!app.shot.texture && !app.shot.pending, "A resolution above 16 MP cannot reuse stale pixels");
        number(p.x + 216, p.y + 199, "Height", "2048");
        destination(true);
        const auto wide = tile(1, 1, 8);
        expect(app.stillWidth == 8192 && app.stillHeight == 2048 && wide.width == 4 * wide.height,
               "Exactly 16 MP remains valid for an eight-sample frame");
        dismiss();
        app.stillWidth = 64;
        app.stillHeight = 36;
        app.recordedFrame = true;
        app.pendingPNG = files.still;
        app.exportPNG();
        expect(app.error.find("256") != std::string::npos && !app.recordedFrame && app.pendingPNG.empty() &&
                   readBytes(files.still, 1u << 20) == prior,
               "Bypassing the disabled button still protects the prior PNG");
        app.error.clear();
        // Use the production frame path at a small size to keep 256 WARP draws inexpensive.
        shutter.samples = shutter.lensSamples = 4;
        shutter.spatialSamples = 16;
        app.drawRecordedFrame(64, 36);
        const auto stats = app.renderer.stats();
        expect(stats.exposureViews == 256 && stats.exposureSamples == 4 && stats.lensSamples == 4 &&
                   stats.spatialSamples == 16 && app.renderer.warning().empty() &&
                   app.renderer.pixels().size() == 64 * 36 * 4,
               "The renderer accepts exactly 256 views");
        app.repaint = true;
        settle();
    }
    void movie() {
        phase = "Independent movie controls and zero-angle recovery";
        const auto& shutter = app.movieShutter;
        expect(!shutter.enabled && shutter.spatialSamples == 1, "Still changes have left the movie alone");
        app.showExport = true;
        settle();
        const auto p = dialog().Pos;
        choose(4, true);
        destination(true);
        button(p.x + 29, p.y + 180, "Motion blur");
        destination(true);
        expect(shutter.enabled && frame(true).find("256 views per frame") != std::string::npos,
               "Exactly 8 × 8 × 4 views remain available in the movie dialog");
        choose(8, true);
        destination(false, true);
        number(p.x + 320, p.y + 254, "Shutter angle", "0");
        destination(true);
        const auto shot = ShutterPlan(app.scene, app.movieHz[app.fpsIndex], shutter.settings()).at(1);
        expect(shutter.enabled && shutter.samples == 8 && shutter.angle == 0 && shot.count == 1 &&
                   shot.times[0] == 1 && shot.lensSamples == 8 && shot.spatialSamples == 8 &&
                   frame(true).find("64 views per frame") != std::string::npos,
               "A closed shutter collapses time only and updates both the cost and the plan");
        capture(L"spatial-movie-150.png");
        number(p.x + 320, p.y + 254, "Shutter angle", "180");
        destination(false, true);
        dismiss();
        expect(!app.startMovie(files.movie) && app.error.find("256") != std::string::npos && !app.writer &&
                   !fs::exists(localFile(files.movie)),
               "Over-budget movies stop before creating a writer or output file");
        app.error.clear();
        settle();
    }
    void run(ID3D11Device* gpu, ID3D11DeviceContext* ctx) {
        device = gpu;
        context = ctx;
        app.init(nullptr, gpu, ctx);
        reference.init(gpu, ctx);
        io.IniFilename = io.LogFilename = nullptr;
        io.DeltaTime = 1.f / 60;
        io.DisplayFramebufferScale = {1, 1};
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        expect(app.frameShutter.spatialSamples == 1 && app.movieShutter.spatialSamples == 1,
               "Both export types start at one sample");
        app.stillPreset = 8;
        app.stillWidth = 320;
        app.stillHeight = 180;
        allStyles();

        saveScene(strips(), files.document, false);
        app.loaded(loadScene(files.document), files.document);
        app.switchWorkspace(2);
        app.select(1);
        app.seek(1);
        app.motion.camera.apertureMm = 0;
        app.motion.camera.target.x = -.27f;
        app.motion.entities.front().position.y -= .63f;
        app.repaint = true;
        size();
        const auto revision = app.revision;
        const auto document = serializeScene(app.scene);
        const auto pose = serializeScene(app.motion);
        stills();
        limits();
        movie();
        expect(!app.dirty && app.revision == revision && app.history.empty() && app.future.empty() &&
                   app.workspace == 2 && app.time == 1 && app.motion.sampleTime == 1 && app.selection == 1 &&
                   serializeScene(app.motion) == pose && serializeScene(app.scene) == document &&
                   serializeScene(loadScene(files.document)) == document,
               "Sampling leaves the scene, file, history, playhead, selection and draft untouched");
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
        std::cout << meridian::checks << " independent spatial editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", spatial editor check " << meridian::checks + 1 << " failed. "
                  << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
