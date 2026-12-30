// Native camera inspector and export tests. No desktop, chooser, codec or external assets required.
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
#include <string_view>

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
    fs::path dir = fs::current_path() / (L"qa-lens-" + std::to_wstring(GetCurrentProcessId()));
    fs::path captures;
    std::string document = utf8((dir / L"Focus Ω.meridian").native());
    std::string still = utf8((dir / L"Exposure Ω.png").native());
    std::string movie = utf8((dir / L"Limit Ω.mp4").native());
    Files() {
        wchar_t* target = nullptr;
        size_t length = 0;
        if (_wdupenv_s(&target, &length, L"MERIDIAN_LENS_CAPTURE"))
            throw std::runtime_error("Cannot read MERIDIAN_LENS_CAPTURE");
        if (target && *target)
            captures = target;
        std::free(target);
        if (!captures.empty())
            expect(fs::create_directories(captures), "Choose a fresh MERIDIAN_LENS_CAPTURE directory");
        expect(fs::create_directory(dir), "Use an exclusive folder for the temporary scene and PNG");
    }
    ~Files() {
        std::error_code ec;
        for (auto name : {L"Focus Ω.meridian", L"Exposure Ω.png", L"Limit Ω.mp4"})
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

// Thin, front-facing pairs of fiducials have equal projected widths at three depths.
// Their front faces sit 1.25 m, 5 m and 12 m from the camera. Lateral bands separate
// them even with a 220 mm pupil. No shadows or moving lights can soften these edges.
Scene targets() {
    Scene s;
    s.name = "Three focus planes";
    s.style = Style::Clean;
    s.duration = 1;
    s.environment.background = {.035f, .045f, .07f};
    s.environment.shadows = false;
    s.camera.position = {0, 0, -5};
    s.camera.target = {};
    s.camera.fov = 38;
    auto pair = [&](float distance, float x, Vec3 color, const char* name) {
        for (int i : {0, 1}) {
            auto& e = s.entities.emplace_back();
            e.id = uint32_t(s.entities.size());
            e.name = std::string(name) + (i ? "  /  B" : "  /  A");
            e.position = {(x + (i ? .042f : -.042f)) * distance, 0, distance - 5 + .001f};
            e.size = {.055f * distance, (i ? .255f : .39f) * distance, .002f};
            e.color = color;
            e.emission = 1;
            e.castShadow = false;
        }
    };
    pair(1.25f, -.36f, {1, .24f, .15f}, "Near");
    pair(5, 0, {.14f, .91f, .75f}, "Target");
    pair(12, .36f, {.99f, .7f, .18f}, "Far");
    return s;
}

int differences(const Image& a, const Image& b, int third) {
    if (a.width != b.width || a.height != b.height)
        throw std::runtime_error("A lens-only change resized the preview");
    int changed = 0;
    for (int y = 0; y < a.height; ++y)
        for (int x = a.width * third / 3; x < a.width * (third + 1) / 3; ++x) {
            const size_t p = 4 * (size_t(y) * a.width + x);
            for (int c = 0; c < 3; ++c)
                if (std::abs(int(a.rgba[p + c]) - b.rgba[p + c]) > 24) {
                    ++changed;
                    break;
                }
        }
    return changed;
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
    void size(bool compact = false) {
        io.DisplaySize = compact ? ImVec2{904, 572} : ImVec2{1422, 853};
        io.AddMousePosEvent(10, 10);
        settle();
        ui::SetScrollY(ui::FindWindowByName("Properties"), 0);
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
        throw std::runtime_error(std::string("Could not hover ") + (scope ? scope : label) +
                                 " near " + std::to_string(int(x)) + ", " + std::to_string(int(y)));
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
        td.Width = UINT(io.DisplaySize.x);
        td.Height = UINT(io.DisplaySize.y);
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
    Image tile(int times, int lens) {
        settle();
        const auto& p = app.shot;
        if (!p.error.empty())
            throw std::runtime_error(p.error);
        expect(popup() && p.texture && !p.pending && p.width > 0 && p.height > 0,
               "The requested export preview completed");
        expect(p.stats.exposureSamples == uint32_t(times) && p.stats.lensSamples == uint32_t(lens) &&
                   p.stats.exposureViews == uint32_t(times * lens),
               "The settled GPU preview used the requested shutter and pupil counts");
        bool submitted = false;
        for (const auto* list : ui::GetDrawData()->CmdLists)
            for (const auto& cmd : list->CmdBuffer)
                submitted |= cmd.TexRef._TexID == reinterpret_cast<ImTextureID>(p.texture.Get()) &&
                             cmd.ElemCount >= 6;
        expect(submitted, "The visible dialog submits that exact preview texture");
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        p.texture->GetResource(&resource);
        expect(SUCCEEDED(resource.As(&texture)), "Resolve the preview tile as a 2D texture");
        auto image = pixels(texture.Get());
        expect(image.width == p.width && image.height == p.height, "The preview size matches the GPU tile");
        return image;
    }
    void openLens() {
        const auto history = app.history.size();
        if (!app.lensExpanded)
            button(io.DisplaySize.x - 82, app.workspace == 2 ? 215.f : 173.f, "###cameraLens");
        expect(app.lensExpanded && app.history.size() == history &&
                   frame(true).find("Focus on target") != std::string::npos,
               "Expanding the lens shows its controls without editing the camera");
    }
    void focusTarget() {
        button(io.DisplaySize.x - 120, app.workspace == 2 ? 517.f : 475.f, "Focus on target");
    }
    void optics(const char* name, const char* value) {
        const float y = std::string_view(name) == "Aperture" ? 401.f : 438.f;
        number(io.DisplaySize.x - 78, y + (app.workspace == 2 ? 42 : 0), name, value);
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
    void inspector() {
        phase = "Sharp default";
        saveScene(targets(), files.document, false);
        app.loaded(loadScene(files.document), files.document);
        size();
        const auto original = serializeScene(app.scene);
        const auto viewport = app.renderer.pixels();
        expect(!app.lensExpanded && app.scene.camera.apertureMm == 0 &&
                   app.scene.camera.focusMeters == 5 && app.frameShutter.lensSamples == 8 &&
                   app.movieShutter.lensSamples == 8 && app.renderer.stats().exposureViews == 1,
               "Default camera has a closed pupil, 5 m focus and eight samples per active lens");
        key(ImGuiKey_E, true);
        const Image sharp = tile(1, 1);
        expect(app.shot.sampling.lensSamples == 1 &&
                   frame(true).find("Lens samples") == std::string::npos,
               "Sharp still has no active lens samples control");
        dismiss();
        expect(!app.dirty && app.history.empty() && !fs::exists(localFile(files.still)),
               "Previewing and canceling publishes nothing");

        phase = "Lens numeric input";
        openLens();
        optics("Focus", "1.25");
        expect(app.scene.camera.focusMeters == 1.25f && !app.scene.camera.apertureMm &&
                   !app.liveEdit && app.history.size() == 1 && app.dirty,
               "An inactive lens remembers a focus edit as one undoable command");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && serializeScene(app.scene) == original, "Undo returns to the saved camera");
        key(ImGuiKey_Y, true);
        expect(app.dirty && app.scene.camera.focusMeters == 1.25f, "Redo restores focus");
        focusTarget();
        expect(app.scene.camera.focusMeters == 5 && app.history.size() == 2,
               "Focus on target uses the axial target distance");
        focusTarget();
        expect(app.history.size() == 2, "Repeated target focus does not add an empty undo");
        optics("Aperture", "300");
        expect(app.scene.camera.apertureMm == 250 && app.history.size() == 3,
               "Clamping the pupil diameter commits once at 250 mm");
        optics("Aperture", "-3");
        expect(app.scene.camera.apertureMm == 0, "Negative aperture clamps to sharp");
        optics("Focus", "0");
        expect(app.scene.camera.focusMeters == .05f, "Focus is bounded below at 5 cm");
        optics("Focus", "7000");
        expect(app.scene.camera.focusMeters == 3500, "Focus is bounded above at 3500 m");
        focusTarget();
        optics("Aperture", "220");
        expect(app.scene.camera.apertureMm == 220 && app.scene.camera.focusMeters == 5 &&
                   app.renderer.stats().exposureViews == 1 && app.renderer.pixels() == viewport,
               "The editing viewport stays sharp and pixel-identical with an open pupil");

        phase = "Saved camera";
        const auto saved = serializeScene(app.scene);
        key(ImGuiKey_S, true);
        const auto disk = loadScene(files.document);
        expect(!app.dirty && disk.camera.apertureMm == 220 && disk.camera.focusMeters == 5 &&
                   serializeScene(disk) == saved,
               "Save and load retain authored lens values");
        button(1345, 203, "Reset camera");
        const auto defaults = defaultCamera(Dimension::Space);
        expect(app.scene.camera.position == defaults.position && app.scene.camera.target == defaults.target &&
                   app.scene.camera.apertureMm == 0 && app.scene.camera.focusMeters == 5 && app.dirty,
               "Reset camera clears the lens and restores the eye");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && serializeScene(app.scene) == saved,
               "Undo reset restores the complete saved camera");
        app.loaded(disk, files.document);
        size(true);
        openLens();
        optics("Focus", "1.25");
        expect(app.scene.camera.focusMeters == 1.25f, "Compact numeric focus is operable");
        focusTarget();
        expect(app.scene.camera.focusMeters == 5, "The compact target button is operable");
        capture(L"lens-compact.png");
        size();

        phase = "Scene still";
        key(ImGuiKey_E, true);
        const auto focused = tile(1, 8);
        expect(app.shot.sampling.lensSamples == 8 && app.shot.sampling.apertureMm == 220 &&
                   app.shot.sampling.focusMeters == 5 && !app.shot.sampling.recorded,
               "Scene preview identifies its active pupil and focus");
        const int front = differences(sharp, focused, 0), middle = differences(sharp, focused, 1);
        const int back = differences(sharp, focused, 2);
        std::cout << "Five-metre focus changed " << front << ", " << middle << ", " << back
                  << " pixels in the near, middle and far bands.\n";
        expect(front > 500 && back > 60 && middle < front / 8,
               "Both out-of-focus pairs soften while the target pair stays sharp");
        dismiss();
        png(focused, false);

        phase = "Oblique target";
        auto oblique = targets();
        oblique.camera.position = {4, 6, -8};
        oblique.camera.target = {1, 2, 4};
        app.loaded(oblique, {});
        size();
        openLens();
        focusTarget();
        expect(app.scene.camera.focusMeters == 13 && app.history.size() == 1,
               "Target focus measures the full 3, 4, 12 displacement from the translated eye");
        key(ImGuiKey_Z, true);
        expect(serializeScene(app.scene) == serializeScene(oblique), "Undo oblique focus preserves the pose");
    }
    void parallel() {
        phase = "Parallel and perspective cameras";
        auto s = targets();
        s.camera.apertureMm = 180;
        s.camera.focusMeters = 4;
        app.loaded(s, {});
        size();
        openLens();
        auto inactive = [&] {
            const auto text = frame(true);
            expect(text.find("Aperture") == std::string::npos &&
                       text.find("Focus on target") == std::string::npos &&
                       text.find("Lens   On") == std::string::npos,
                   "Parallel cameras hide even an expanded lens");
            key(ImGuiKey_E, true);
            tile(1, 1);
            expect(frame(true).find("Lens samples") == std::string::npos &&
                       app.shot.sampling.lensSamples == 1,
                   "Orthographic still suppresses lens sampling");
            dismiss();
            expect(app.scene.camera.apertureMm == 180 && app.scene.camera.focusMeters == 4,
                   "An inactive lens keeps its authored settings");
        };
        for (auto view : {CameraView::TopDown, CameraView::Isometric}) {
            app.setCameraView(view);
            settle();
            inactive();
            key(ImGuiKey_Z, true);
            expect(serializeScene(app.scene) == serializeScene(s), "Undo restores the perspective lens");
        }
        for (auto dimension : {Dimension::Flat, Dimension::Layered}) {
            s.dimension = dimension;
            s.camera.view = dimension == Dimension::Flat ? CameraView::Free : CameraView::Isometric;
            app.loaded(s, {});
            size();
            inactive();
        }
        app.setCameraView(CameraView::Free);
        settle();
        openLens();
        key(ImGuiKey_E, true);
        tile(1, 8);
        dismiss();
        expect(app.scene.dimension == Dimension::Layered && app.scene.camera.apertureMm == 180,
               "Layered perspective reactivates the stored pupil");
    }
    void track() {
        phase = "Cinematic lens keys";
        app.loaded(targets(), files.document);
        app.switchWorkspace(2);
        app.seek(.25);
        size();
        openLens();
        const auto original = serializeScene(app.scene);
        optics("Aperture", "120");
        optics("Focus", "1.25");
        expect(!app.dirty && app.history.empty() && serializeScene(app.scene) == original &&
                   app.motion.camera.apertureMm == 120 && app.motion.camera.focusMeters == 1.25f,
               "Unrecorded lens edits belong only to the current pose");
        key(ImGuiKey_K);
        app.seek(.75);
        settle();
        optics("Aperture", "220");
        focusTarget();
        expect(app.scene.keys.size() == 1 && app.history.size() == 1 &&
                   app.motion.camera.apertureMm == 220 && app.motion.camera.focusMeters == 5,
               "Target focus poses the second camera without rewriting the first");
        key(ImGuiKey_K);
        const auto keyed = serializeScene(app.scene);
        expect(app.scene.keys.size() == 2 && app.history.size() == 2 && !app.scene.camera.apertureMm &&
                   app.scene.keys[0].camera.focusMeters == 1.25f &&
                   app.scene.keys[1].camera.apertureMm == 220,
               "K stores two camera lenses independently of the original scene camera");
        key(ImGuiKey_Z, true);
        expect(app.scene.keys.size() == 1 && app.motion.camera.apertureMm == 120 &&
                   app.motion.camera.focusMeters == 1.25f && app.time == .75,
               "Undo resamples the surviving lens at the current playhead");
        key(ImGuiKey_Y, true);
        expect(serializeScene(app.scene) == keyed && app.motion.camera.focusMeters == 5,
               "Redo restores the whole camera track");
        key(ImGuiKey_S, true);
        auto disk = loadScene(files.document);
        expect(!app.dirty && serializeScene(disk) == keyed, "Camera keys survive a disk round trip");
        app.loaded(std::move(disk), files.document);
        app.switchWorkspace(2);
        app.seek(.5);
        size();
        expect(app.motion.camera.focusMeters == 3.125f && app.motion.camera.apertureMm == 170,
               "Scrubbing halfway between two keys interpolates pupil and focus");
        app.seek(.75);
        settle();
        openLens();
        optics("Focus", "1.25");
        const auto posed = serializeScene(app.motion);
        const auto revision = app.revision;
        const auto viewport = app.renderer.pixels();
        expect(!app.dirty && app.history.empty() && app.motion.camera.focusMeters == 1.25f &&
                   app.motion.camera.apertureMm == 220 && app.scene.keys.back().camera.focusMeters == 5,
               "The unrecorded near-focus pose and recorded target-focus key differ at one instant");

        phase = "Current and recorded exports";
        key(ImGuiKey_E, true);
        const auto pose = tile(1, 8);
        expect(!app.recordedFrame && !app.shot.sampling.recorded && app.shot.sampling.focusMeters == 1.25f,
               "Current pose previews the unkeyed focus first");
        // A lens-only draft change does not increment the authored revision.
        // Make these changes on the same open dialog to exercise cache invalidation.
        app.motion.camera.focusMeters = 5;
        const auto atTarget = tile(1, 8);
        expect(app.shot.sampling.focusMeters == 5 && differences(pose, atTarget, 0) > 500 &&
                   differences(pose, atTarget, 1) > 500,
               "Moving focus alone changes both foreground and subject at the same revision");
        app.motion.camera.apertureMm = 40;
        const auto smaller = tile(1, 8);
        expect(app.shot.sampling.apertureMm == 40 && differences(atTarget, smaller, 0) > 250,
               "Changing only the pupil diameter invalidates the preview");
        app.motion.camera.apertureMm = 220;
        app.motion.camera.focusMeters = 1.25f;
        expect(tile(1, 8).rgba == pose.rgba, "Restoring the pose reproduces the original tile");
        source(true);
        const auto recorded = tile(1, 8);
        expect(app.shot.sampling.recorded && app.shot.sampling.time == .75 &&
                   recorded.rgba == atTarget.rgba,
               "The recorded lens matches the stored pose at the same time");
        samples("4");
        const auto four = tile(1, 4);
        expect(app.shot.sampling.lensSamples == 4 && four.rgba != recorded.rgba &&
                   app.movieShutter.lensSamples == 8,
               "A sample-only edit refreshes the recorded preview independently of movie settings");
        samples("8");
        expect(tile(1, 8).rgba == recorded.rgba, "Returning to eight lens samples is repeatable");
        capture(L"lens-preview.png");
        files.keep(recorded, L"lens-tile.png");
        source(false);
        expect(tile(1, 8).rgba == pose.rgba, "Returning to Current pose restores the unrecorded lens");
        dismiss();
        expect(app.renderer.pixels() == viewport, "Cancel restores the sharp editing viewport");
        png(pose, false);
        png(recorded, true);
        expect(app.revision == revision && !app.dirty && app.history.empty() && app.time == .75 &&
                   !app.selection && app.workspace == 2 && serializeScene(app.scene) == keyed &&
                   serializeScene(app.motion) == posed && serializeScene(loadScene(files.document)) == keyed,
               "Both PNG sources preserve the unkeyed lens, track, file, selection, clock and undo");
    }
    void source(bool recorded) {
        const float left = (io.DisplaySize.x - 688) / 2, top = (io.DisplaySize.y - 472) / 2;
        button(left + (recorded ? 195 : 29), top + 57, recorded ? "Recorded sequence" : "Current pose");
        expect(app.recordedFrame == recorded, "The selected radio button changes the preview source");
    }
    void samples(const char* value) {
        number((io.DisplaySize.x - 688) / 2 + 216, (io.DisplaySize.y - 472) / 2 + 390,
               "Lens samples", value);
    }
    void disabled(float x, float y, const char* requested) {
        point(x, y, "Choose destination…");
        expect(ui::GetCurrentContext()->HoveredIdIsDisabled,
               "An over-budget request disables the native destination chooser");
        const auto text = frame(true);
        expect(text.find(requested) != text.npos && text.find("Limit 256") != text.npos &&
                   text.find("Reduce motion or lens samples to continue.") != text.npos,
               "The dialog identifies the requested views, the 256-view limit and both ways to recover");
    }
    void limits() {
        phase = "Compact preview and the view budget";
        size(true);
        const auto revision = app.revision;
        const auto recorded = serializeScene(app.scene);
        const auto draft = serializeScene(app.motion);
        app.frameShutter.samples = 4;
        key(ImGuiKey_E, true);
        samples("1");
        expect(app.frameShutter.lensSamples == 2, "The compact lens control clamps to two samples");
        const auto current = tile(1, 2);
        source(true);
        button(137, 292, "Motion blur");
        expect(app.frameShutter.enabled, "Recorded sequence enables motion blur independently of focus");
        const auto combined = tile(4, 2);
        expect(app.shot.sampling.samples == 4 && app.shot.sampling.lensSamples == 2,
               "The preview combines four shutter instants with two lens views each");
        capture(L"lens-compact-preview.png");
        source(false);
        expect(tile(1, 2).rgba == current.rgba && app.frameShutter.enabled,
               "Current pose suppresses motion blur while retaining lens sampling and saved controls");
        dismiss();
        png(combined, true);
        const auto previous = readBytes(files.still, 1u << 20);
        app.frameShutter.samples = 8;
        key(ImGuiKey_E, true);
        source(true);
        samples("33");
        expect(app.frameShutter.lensSamples == 33 && !app.shot.texture && !app.shot.pending,
               "An 8 by 33 request discards stale pixels before presenting an error");
        disabled(670, 495, "8 × 33 = 264 views");
        capture(L"lens-budget.png");
        dismiss();
        app.recordedFrame = true;
        app.pendingPNG = files.still;
        app.exportPNG();
        expect(app.error.find("256") != std::string::npos && app.pendingPNG.empty() &&
                   !app.recordedFrame && readBytes(files.still, 1u << 20) == previous,
               "An invalid direct request also preserves the prior destination bytes");
        app.error.clear();

        phase = "Exact exposure boundary";
        // Use a small output to exercise the complete 8 x 32 integration on WARP.
        app.frameShutter.lensSamples = 32;
        app.drawRecordedFrame(64, 36);
        const auto stats = app.renderer.stats();
        expect(stats.exposureViews == 256 && stats.exposureSamples == 8 && stats.lensSamples == 32 &&
                   app.renderer.pixels().size() == 64 * 36 * 4 && app.renderer.warning().empty(),
               "Exactly 256 camera views render successfully");
        app.repaint = true;
        settle();
        app.frameShutter.angle = 0;
        app.frameShutter.lensSamples = 64;
        app.drawRecordedFrame(64, 36);
        expect(app.renderer.stats().exposureViews == 64 && app.renderer.stats().exposureSamples == 1,
               "A zero-degree shutter collapses time while retaining the full pupil count");
        app.repaint = true;
        settle();

        phase = "Movie settings";
        app.movieShutter.enabled = true;
        app.showExport = true;
        settle();
        number(532, 329, "Lens samples", "90");
        expect(app.movieShutter.lensSamples == 64 && app.frameShutter.angle == 0,
               "The movie clamps to 64 lens samples without changing still timing");
        disabled(580, 510, "8 × 64 = 512 views");
        dismiss();
        expect(!app.startMovie(files.movie) && app.error.find("256") != std::string::npos &&
                   !app.writer && !fs::exists(localFile(files.movie)),
               "A rejected movie creates neither a writer nor a file");
        app.error.clear();
        expect(!app.dirty && app.revision == revision && app.history.empty() && !app.selection &&
                   app.workspace == 2 && app.time == .75 && serializeScene(app.scene) == recorded &&
                   serializeScene(app.motion) == draft && readBytes(files.still, 1u << 20) == previous,
               "Budget and source changes leave the camera, authored scene and successful PNG intact");
    }
    void run(ID3D11Device* gpu, ID3D11DeviceContext* ctx) {
        device = gpu;
        context = ctx;
        app.init(nullptr, gpu, ctx);
        io.IniFilename = io.LogFilename = nullptr;
        io.DeltaTime = 1.f / 60;
        io.DisplayFramebufferScale = {1, 1};
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        inspector();
        parallel();
        track();
        limits();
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
        std::cout << meridian::checks << " independent lens editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", lens editor check " << meridian::checks + 1
                  << " failed. " << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
