// Editor exposure QA. Analytic pixel and packet checks are independent of the timing planner.
#include "editor/studio.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace meridian {
namespace {
using Microsoft::WRL::ComPtr;
const char* phase = "Startup";
int checks = 0;
void expect(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
    ++checks;
}

struct Files {
    fs::path folder = fs::current_path() / (L"qa-exposure-" + std::to_wstring(GetCurrentProcessId()));
    fs::path wave = folder / L"Silence.wav";
    fs::path still = folder / L"Frame Ω.png";
    fs::path sharp = folder / L"Sharp.mp4";
    fs::path blur = folder / L"Shutter Ω.mp4";
    Files() { expect(fs::create_directory(folder), "Use an exclusive test folder"); }
    ~Files() {
        std::error_code ec;
        for (const auto& file : {wave, still, sharp, blur, folder})
            fs::remove(file, ec);
    }
    // Exactly 0.25 s of generated silence. No playback device is involved.
    void silence() const {
        std::ofstream out(wave, std::ios::binary);
        auto put = [&](auto value) { out.write(reinterpret_cast<const char*>(&value), sizeof value); };
        constexpr uint32_t rate = 24000, bytes = rate / 4 * 2;
        out.write("RIFF", 4);
        put(36u + bytes);
        out.write("WAVEfmt ", 8);
        put(16u);
        put(uint16_t{1});
        put(uint16_t{1});
        put(rate);
        put(rate * 2);
        put(uint16_t{2});
        put(uint16_t{16});
        out.write("data", 4);
        put(bytes);
        out.write(std::string(bytes, '\0').data(), bytes);
        out.close();
        expect(bool(out), "Create a quarter-second silent PCM fixture");
    }
};

Scene bars() {
    Scene s;
    s.dimension = Dimension::Flat;
    s.style = Style::Clean;
    s.duration = .25f;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 8;
    s.environment.background = {};
    s.environment.shadows = false;
    s.entities.resize(2);
    auto& bar = s.entities.front();
    bar.id = 1;
    bar.color = {1, 0, 0};
    bar.position = {-8, 0, 0};
    bar.size = {.14f, .8f, .2f};
    bar.keys = {{0, bar.position, {}, bar.size}, {.25f, {8, 0, 0}, {}, bar.size}};
    auto& marker = s.entities.back();
    marker.id = 2;
    marker.color = {0, 1, 0};
    marker.position = {-3, 1.5f, 0};
    return s;
}

bool tint(const Image& im, double x, double y, int channel) {
    const auto i = 4 * (size_t(int(im.height * y)) * im.width + size_t(int(im.width * x)));
    return im.rgba.at(i + channel) > 140 && im.rgba.at(i + (1 - channel)) < 45;
}

// At a centered exposure wholly inside the shot, each tangent-free transform
// key uses cubic smoothstep. Predict exact red intervals, then encode once in
// sRGB. Ignore a tenth of a pixel around each edge for rasterization rounding.
void trace(const Image& im, double time, int samples, double angle, int fps) {
    const double scale = im.height / 8., radius = .07 * scale;
    std::vector<double> centers;
    for (int i = 0; i < samples; ++i) {
        const double t = time + ((i + .5) / samples - .5) * angle / (360 * fps);
        const double u = 4 * t;
        centers.push_back(im.width * .5 + (-8 + 16 * u * u * (3 - 2 * u)) * scale);
    }
    int lit = 0;
    for (int x = 0; x < im.width; ++x) {
        int hits = 0;
        bool edge = false;
        for (double center : centers) {
            const double distance = std::abs(x + .5 - center);
            edge |= std::abs(distance - radius) < .1;
            hits += distance < radius;
        }
        if (edge)
            continue;
        lit += hits > 0;
        const auto expected =
            hits ? int(std::lround(255 * (1.055 * std::pow(double(hits) / samples, 1 / 2.4) - .055))) : 0;
        const auto actual = im.rgba.at(4 * ((im.height / 2) * im.width + x));
        if (std::abs(expected - int(actual)) > 3)
            throw std::runtime_error("Red stripe at column " + std::to_string(x) + " expected " +
                                     std::to_string(expected) + " got " + std::to_string(actual));
    }
    expect(lit >= samples, "Projected intervals include at least one interior pixel per tap");
    expect(tint(im, .5 - 3. * scale / im.width, .5 - 1.5 / 8, 1),
           "The recorded camera keeps the green reference aligned");
}

std::vector<LONGLONG> clockTimes(const fs::path& file, bool audio) {
    auto check = [](HRESULT hr) {
        if (FAILED(hr))
            throw std::runtime_error("Media Foundation packet read failed " + std::to_string(hr));
    };
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromURL(file.c_str(), nullptr, &reader));
    constexpr DWORD video = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    constexpr DWORD sound = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    const auto stream = audio ? sound : video;
    check(reader->SetStreamSelection(audio ? video : sound, FALSE));
    ComPtr<IMFMediaType> type;
    check(reader->GetNativeMediaType(stream, 0, &type));
    GUID sub{};
    check(type->GetGUID(MF_MT_SUBTYPE, &sub));
    expect(sub == (audio ? MFAudioFormat_AAC : MFVideoFormat_H264),
           "The movie has native H.264 and AAC streams");
    std::vector<LONGLONG> times;
    for (int i = 0; i < 128; ++i) {
        DWORD flags = 0;
        LONGLONG t = 0;
        ComPtr<IMFSample> sample;
        check(reader->ReadSample(stream, 0, nullptr, &flags, &t, &sample));
        if (sample)
            times.push_back(t);
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            return times;
    }
    throw std::runtime_error("Unexpected number of packets in a quarter-second clip");
}
} // namespace

struct StudioChecks {
    Files files;
    Studio app;
    ImGuiIO& io = ImGui::GetIO();
    void frame() {
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        app.frame(io.DeltaTime);
        ImGui::Render();
        if (!app.error.empty() || !app.viewportError.empty() || !app.shot.error.empty())
            throw std::runtime_error(app.error + app.viewportError + app.shot.error);
    }
    void control(bool down) {
        io.AddKeyEvent(ImGuiMod_Ctrl, down);
        frame();
    }
    void key(ImGuiKey k, bool ctrl = false) {
        if (ctrl)
            control(true);
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        frame();
        if (ctrl)
            control(false);
    }
    void click(int x, int y) {
        io.AddMousePosEvent(float(x), float(y));
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    void type(int x, int y, const char* value) {
        control(true);
        click(x, y);
        control(false);
        io.AddInputCharactersUTF8(value);
        frame();
        key(ImGuiKey_Enter);
        frame();
    }
    bool popup() const {
        return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    }
    void dismiss() {
        key(ImGuiKey_Escape);
        frame();
        expect(!popup() && !app.shot.texture && !app.shot.pending && app.pendingPNG.empty() &&
                   !app.recordedFrame,
               "Escape clears the export preview and any pending source");
    }
    Image tile(int samples) {
        frame();
        frame();
        const auto& shot = app.shot;
        expect(popup() && shot.texture && !shot.pending && shot.stats.exposureSamples == uint32_t(samples),
               "Preview settled at the selected sample count");
        bool submitted = false;
        for (const auto* drawList : ImGui::GetDrawData()->CmdLists)
            for (const auto& cmd : drawList->CmdBuffer)
                submitted |= cmd.TexRef._TexID == reinterpret_cast<ImTextureID>(shot.texture.Get()) &&
                             cmd.ElemCount >= 6;
        expect(submitted, "The preview image is in the current UI draw commands");
        ComPtr<ID3D11Resource> source;
        ComPtr<ID3D11Texture2D> texture, read;
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        shot.texture->GetResource(&source);
        source->GetDevice(&device);
        device->GetImmediateContext(&context);
        expect(SUCCEEDED(source.As(&texture)), "Access the preview texture");
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        expect(d.Width == UINT(shot.width) && d.Height == UINT(shot.height) &&
                   d.Format == DXGI_FORMAT_R8G8B8A8_UNORM,
               "Preview dimensions match its RGBA surface");
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = d.MiscFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        expect(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &read)), "Create readback texture");
        context->CopyResource(read.Get(), texture.Get());
        Image im{shot.width, shot.height, std::vector<uint8_t>(size_t(shot.width) * shot.height * 4)};
        D3D11_MAPPED_SUBRESOURCE data{};
        expect(SUCCEEDED(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &data)), "Read preview texture");
        for (int y = 0; y < im.height; ++y)
            std::memcpy(im.rgba.data() + y * im.width * 4,
                        static_cast<const uint8_t*>(data.pData) + y * data.RowPitch, im.width * 4);
        context->Unmap(read.Get(), 0);
        return im;
    }
    struct Session {
        std::string source, pose;
        uint64_t revision;
        double time;
    };
    Session draft(Scene scene) {
        app.loaded(std::move(scene), {});
        app.scene.name = "Unsaved shutter test";
        app.commit();
        app.switchWorkspace(2);
        app.select(1);
        app.seek(.125);
        app.motion.camera.position.x = app.motion.camera.target.x = 1;
        app.motion.entities.at(0).position = {3, -1.5f, 0};
        app.repaint = true;
        frame();
        frame();
        return {serializeScene(app.scene), serializeScene(app.motion), app.revision, app.time};
    }
    void preserved(const Session& before) {
        expect(app.workspace == 2 && app.selection == 1 && app.time == before.time &&
                   app.motion.sampleTime == before.time && app.motion.camera.target.x == 1 &&
                   app.motion.entities.at(0).position == Vec3{3, -1.5f, 0} && app.history.size() == 1 &&
                   app.dirty && app.revision == before.revision &&
                   serializeScene(app.scene) == before.source && serializeScene(app.motion) == before.pose,
               "Export preserves the playhead, both unkeyed edits, source, selection and edit history");
    }
    void png(const Image& expected, bool recorded) {
        // Enter after the native chooser. The actual queued write runs on the next frame.
        app.stillWidth = expected.width;
        app.stillHeight = expected.height;
        app.recordedFrame = recorded;
        const auto file = utf8(files.still.wstring());
        app.pendingPNG = file;
        frame();
        const auto im = loadImage(file);
        expect(!app.recordedFrame && app.pendingPNG.empty() && im.width == expected.width &&
                   im.height == expected.height && im.rgba == expected.rgba,
               "The published PNG matches the submitted preview exactly at the same dimensions");
    }
    void stills() {
        phase = "Still preview";
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        const auto before = draft(bars());
        const auto viewport = app.renderer.pixels();
        key(ImGuiKey_E, true);
        const auto pose = tile(1);
        expect(!app.recordedFrame && !app.frameShutter.enabled && app.fpsIndex == 0 &&
                   tint(pose, .5 + 2. * pose.height / (8 * pose.width), .5 + 1.5 / 8, 0) &&
                   tint(pose, .5 - 4. * pose.height / (8 * pose.width), .5 - 1.5 / 8, 1),
               "Current pose displays both the unkeyed camera translation and the moved bar");
        click(396, 452); // Motion blur is disabled for Current pose.
        expect(!app.frameShutter.enabled && tile(1).rgba == pose.rgba, "Current pose cannot enable blur");
        click(562, 267); // Recorded sequence
        const auto sharp = tile(1);
        expect(app.recordedFrame && app.shot.sampling.recorded && app.shot.sampling.time == before.time &&
                   sharp.rgba != pose.rgba,
               "The recorded preview ignores both draft changes");
        trace(sharp, before.time, 1, 0, 24);
        click(396, 452);
        expect(app.frameShutter.enabled && app.frameShutter.samples == 8 && app.frameShutter.angle == 180,
               "Motion blur defaults to eight taps over half a frame");
        const auto eight = tile(8);
        trace(eight, before.time, 8, 180, 24);
        expect(eight.rgba != sharp.rgba, "Enabling blur refreshes the preview");
        type(583, 489, "4");
        const auto four = tile(4);
        trace(four, before.time, 4, 180, 24);
        expect(four.rgba != eight.rgba, "Changing only the sample count updates the stripe spacing");
        type(583, 526, "360");
        const auto full = tile(4);
        trace(full, before.time, 4, 360, 24);
        expect(full.rgba != four.rgba, "Changing only the shutter angle updates the exposed interval");
        click(583, 563);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        const auto faster = tile(4);
        expect(app.fpsIndex == 1 && app.shot.sampling.fps == 30 && app.shot.sampling.angle == 360 &&
                   app.shot.sampling.samples == 4 && faster.rgba != full.rgba,
               "Changing movie rate alone invalidates the preview at the same aspect and revision");
        trace(faster, before.time, 4, 360, 30);
        type(583, 526, "0");
        expect(app.frameShutter.angle == 0 && tile(1).rgba == sharp.rgba,
               "Zero degrees restores one exact sample");
        type(583, 526, "360");
        type(583, 489, "1");
        expect(app.frameShutter.samples == 1 && tile(1).rgba == sharp.rgba, "One tap ignores angle");
        type(583, 489, "4");
        expect(tile(4).rgba == faster.rgba, "Restoring the timing reproduces every preview byte");
        click(396, 267);
        expect(!app.recordedFrame && tile(1).rgba == pose.rgba,
               "Current pose stays sharp with saved timing controls");
        click(562, 267);
        expect(app.recordedFrame && tile(4).rgba == faster.rgba,
               "Recorded sequence preserves its timing controls");
        dismiss();
        expect(app.renderer.pixels() == viewport && !fs::exists(files.still),
               "Cancel restores the viewport and publishes no PNG");
        preserved(before);

        phase = "Queued PNG";
        png(pose, false);
        png(faster, true);
        preserved(before);
        const auto file = utf8(files.still.wstring());
        const auto original = readBytes(file, 1u << 20);
        app.frameShutter.samples = 33;
        app.pendingPNG = file;
        app.recordedFrame = true;
        app.exportPNG();
        expect(!app.error.empty() && !app.recordedFrame && app.pendingPNG.empty() &&
                   readBytes(file, 1u << 20) == original,
               "A rejected schedule leaves the previous PNG intact");
        app.error.clear();
        app.frameShutter.samples = 4;
        key(ImGuiKey_E, true);
        expect(!app.recordedFrame && tile(1).rgba == pose.rgba,
               "A fresh export starts with Current pose even after a rejected recorded frame");
        dismiss();
        preserved(before);
    }
    void cuts(bool camera) {
        phase = camera ? "View cut" : "Object cut";
        Scene s;
        s.duration = .25f;
        s.style = Style::Clean;
        s.environment.background = {};
        s.environment.shadows = false;
        s.camera.view = CameraView::TopDown;
        s.camera.span = 8;
        s.entities.resize(2);
        auto& a = s.entities[0];
        a.id = 1;
        a.color = {1, 0, 0};
        a.emission = 1;
        auto& b = s.entities[1];
        b.id = 2;
        b.color = {0, 1, 0};
        b.emission = 1;
        b.position.x = 70;
        if (camera) {
            auto next = s.camera;
            next.view = CameraView::Isometric;
            next.target.x += 70;
            next.position.x += 70;
            s.keys = {{0, s.camera, false}, {.125f, next, false}};
        } else {
            a.keys = {{0, a.position}, {.125f, b.position, {}, {1, 1, 1}, true}};
            b.keys = {{0, b.position}, {.125f, a.position, {}, {1, 1, 1}, true}};
        }
        app.loaded(s, {});
        app.switchWorkspace(2);
        app.frameShutter = {true, 8, 360};
        app.fpsIndex = 0;
        for (double time : {std::nextafter(.125, 0.), .125}) {
            app.seek(time);
            const auto pose = serializeScene(app.motion);
            app.drawRecordedFrame(192, 108);
            Image im{192, 108, app.renderer.pixels()};
            expect(app.renderer.stats().exposureSamples == 8 && !app.renderer.pick(app.scene, .5f, .5f),
                   "A multi-tap shutter result does not leak the last tap's pick buffer");
            expect(tint(im, .5, .5, time < .125 ? 0 : 1),
                   "The incoming cut owns its timestamp with no cross-shot ghost");
            expect(app.time == time && serializeScene(app.scene) == serializeScene(s) &&
                       serializeScene(app.motion) == pose && !app.dirty && app.history.empty(),
                   "Sampling the cut leaves the camera and object tracks untouched");
        }
    }
    void finalCut() {
        phase = "Final cut and preview clock";
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        auto scene = bars();
        auto& bar = scene.entities[0];
        auto& marker = scene.entities[1];
        const Vec3 outside{70, 0, 0};
        bar.keys = {{0, {}}, {scene.duration, outside, {}, {1, 1, 1}, true}};
        marker.keys = {{0, outside}, {scene.duration, {}, {}, {1, 1, 1}, true}};
        app.loaded(scene, {});
        app.switchWorkspace(2);
        app.frameShutter = {true, 8, 180};
        const double end = scene.duration, previous = std::nextafter(end, 0.);
        app.seek(previous);
        frame();
        frame();
        key(ImGuiKey_E, true);
        click(303, 127); // Recorded sequence at compact size.
        const auto red = tile(8);
        const auto revision = app.revision;
        expect(app.shot.sampling.recorded && app.shot.sampling.time == previous && tint(red, .5, .5, 0),
               "One double before the final cut the preview still belongs to the red shot");
        // Inject an engine seek while the modal stays open. Only the double
        // playhead changes. Size, source, requested taps and revision stay fixed.
        app.seek(end);
        const auto green = tile(1);
        expect(app.shot.sampling.recorded && app.shot.sampling.time == end && app.revision == revision &&
                   app.frameShutter.enabled && app.frameShutter.samples == 8 && green.width == red.width &&
                   green.height == red.height && tint(green, .5, .5, 1) && !app.shot.stats.accumulationBytes,
               "At a final cut the zero-width incoming interval produces one sharp green sample");
        app.seek(previous);
        expect(tile(8).rgba == red.rgba && app.revision == revision,
               "A reverse seek refreshes the same-size preview without a document change");
        dismiss();
        expect(!app.dirty && app.history.empty() && app.time == previous &&
                   serializeScene(app.scene) == serializeScene(scene),
               "Preview clock changes do not create edits or move the final playhead on exit");
    }
    void movies() {
        phase = "Movie controls";
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        files.silence();
        auto scene = bars();
        scene.audio.push_back({utf8(files.wave.wstring()), 0, 0, .25f, 1});
        const auto before = draft(scene);
        app.output = 0;
        key(ImGuiKey_P, true);
        frame();
        io.AddInputCharactersUTF8("Export movie");
        frame();
        key(ImGuiKey_Enter);
        frame();
        expect(popup() && app.fpsIndex == 1 && !app.movieShutter.enabled,
               "Movie shares the 30 fps setting but starts with its own disabled shutter");
        click(239, 238);
        expect(app.movieShutter.enabled && app.movieShutter.samples == 8 && app.movieShutter.angle == 180,
               "Enable the independent default movie shutter in a compact window");
        type(530, 275, "4");
        type(530, 312, "90");
        expect(app.movieShutter.samples == 4 && app.movieShutter.angle == 90 &&
                   app.frameShutter.samples == 4 && app.frameShutter.angle == 360,
               "Movie settings leave the still shutter intact");
        dismiss();
        preserved(before);

        phase = "Movie cancellation";
        std::ofstream(files.blur, std::ios::binary) << "prior";
        const auto file = utf8(files.blur.wstring());
        const auto prior = readBytes(file, 16);
        expect(app.startMovie(file) && app.writer && app.frameCount == 8, "Begin a real eight-frame export");
        expect(!app.startMovie(utf8(files.sharp.wstring())) && app.moviePath == file && app.error.empty(),
               "A second start cannot replace an active writer");
        frame();
        expect(app.writer && app.exportIndex == 1 && popup(), "Present progress after one submitted frame");
        key(ImGuiKey_Escape);
        frame();
        expect(!app.writer && !popup() && app.preview.entities.empty() && readBytes(file, 16) == prior &&
                   !fs::exists(files.sharp) &&
                   std::distance(fs::directory_iterator(files.folder), fs::directory_iterator{}) == 3,
               "Cancel preserves the existing file and removes the temporary movie");
        preserved(before);

        phase = "Movie timing";
        auto write = [&](const fs::path& path, bool enabled) {
            app.movieShutter.enabled = enabled;
            expect(app.startMovie(utf8(path.wstring())) && app.frameCount == 8 && !app.exportIndex,
                   "Restart a quarter-second clip at thirty frames per second");
            for (int i = 0; i < 8; ++i) {
                app.exportFrame();
                if (!app.error.empty())
                    throw std::runtime_error(app.error);
                expect(app.writer && app.exportIndex == i + 1 &&
                           app.renderer.stats().exposureSamples == (enabled ? 4u : 1u),
                       "Each submitted frame uses the selected movie shutter");
                if (i == 4)
                    trace({852, 480, app.renderer.pixels()}, 4. / 30, enabled ? 4 : 1, 90, 30);
            }
            app.exportFrame();
            expect(!app.writer && app.error.empty() && fs::file_size(path) > 256,
                   "Finish and publish the MP4");
            preserved(before);
        };
        write(files.sharp, false);
        write(files.blur, true);
        const auto video = clockTimes(files.sharp, false), audio = clockTimes(files.sharp, true);
        expect(video.size() == 8 && video == clockTimes(files.blur, false),
               "One and four taps yield the same eight H.264 timestamps");
        for (size_t i = 0; i < video.size(); ++i)
            expect(std::abs(video[i] - LONGLONG(i) * 10'000'000 / 30) < 1000,
                   "Video presentation stays on the 30 fps clock");
        expect(audio.size() >= 12 && audio == clockTimes(files.blur, true),
               "The AAC packet count and timestamps agree for both shutters");
        for (size_t i = 0; i < audio.size(); ++i)
            expect(std::abs(audio[i] - audio.front() - LONGLONG(i) * 1024 * 10'000'000 / 48000) < 1000,
                   "AAC timestamps advance at 1024 samples per 48 kHz packet");
        std::cout << video.size() << " H.264 and " << audio.size()
                  << " AAC timestamps agree at one and four taps.\n";
    }
    void publicationBoundary() {
        phase = "Movie publication boundary";
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        auto scene = bars();
        scene.audio.push_back({utf8(files.wave.wstring()), 0, 0, .25f, 1});
        const auto before = draft(scene);
        app.output = 0;
        app.fpsIndex = 0;
        app.movieShutter = {true, 2, 180};
        // Keep a real eight-frame MP4 as the prior destination. A six-frame
        // replacement cannot accidentally match even with a deterministic encoder.
        const auto file = utf8(files.blur.wstring());
        const auto prior = readBytes(file, 8u << 20);
        auto unchanged = [&] { return readBytes(file, 8u << 20) == prior; };
        auto clean = [&] {
            return !app.writer && !popup() && app.preview.entities.empty() &&
                   std::distance(fs::directory_iterator(files.folder), fs::directory_iterator{}) == 4;
        };
        auto renderingVisible = [] {
            for (const auto* draw : ImGui::GetDrawData()->CmdLists)
                if (draw->_OwnerName && !std::strcmp(draw->_OwnerName, "Rendering") &&
                    !draw->IdxBuffer.empty())
                    return true;
            return false;
        };
        std::vector<uint8_t> viewport;
        auto firstRestoration = [&] {
            // The host schedules two more turns when busy() changes to false.
            // Check the first of them, including the draw list, not just popup state.
            expect(!app.writer && !app.busy(), "The writer becomes idle within the bounded frame loop");
            frame();
            bool displayed = false;
            for (const auto* draw : ImGui::GetDrawData()->CmdLists)
                for (const auto& cmd : draw->CmdBuffer)
                    displayed |= cmd.TexRef._TexID == reinterpret_cast<ImTextureID>(app.renderer.view()) &&
                                 cmd.ElemCount >= 6;
            expect(!renderingVisible() && !popup() && displayed && app.renderer.pixels() == viewport,
                   "First idle redraw removes Rendering and submits the exact pre-export viewport");
            preserved(before);
        };
        auto lastImage = [&] {
            publish(files.blur, prior.data(), prior.size(), true);
            // Hover the center of Cancel render in advance. Moving the cursor
            // after frame six would consume the very frame under test.
            io.AddMousePosEvent(452, 335);
            frame();
            viewport = app.renderer.pixels();
            expect(app.startMovie(file) && app.frameCount == 6, "Start the six-frame replacement");
            for (int i = 0; i < 12 && app.writer && app.exportIndex < app.frameCount; ++i)
                frame();
            expect(app.writer && app.busy() && popup() && renderingVisible() && app.exportIndex == 6 &&
                       unchanged(),
                   "After the final image the progress modal still protects the previous file");
        };

        lastImage();
        for (int i = 0; i < 8 && app.writer; ++i)
            frame();
        firstRestoration();
        expect(clean() && !unchanged() && clockTimes(files.blur, false).size() == 6,
               "Without input the normal ImGui loop publishes a complete six-frame MP4");
        preserved(before);

        lastImage();
        key(ImGuiKey_Escape);
        frame();
        const bool escaped = clean() && unchanged() && app.status == "Export canceled";
        preserved(before);

        lastImage();
        io.AddMouseButtonEvent(0, true);
        bool held = true;
        for (int i = 0; i < 3; ++i) {
            frame();
            held &= io.MouseDown[0] && unchanged() &&
                    ((app.writer && popup() && ImGui::IsAnyItemActive()) ||
                     (!app.writer && app.status == "Export canceled"));
        }
        io.AddMouseButtonEvent(0, false);
        frame();
        firstRestoration();
        const bool released = clean() && unchanged() && app.status == "Export canceled";
        // Report both paths even when the first one reproduced a premature publication.
        std::cout << "Last image before publication. Normal completion passed. Escape "
                  << (escaped ? "passed" : "failed") << ", Cancel held " << (held ? "passed" : "failed")
                  << ", release " << (released ? "passed" : "failed") << ".\n";
        expect(escaped, "Escape after the final image must preserve the entire previous MP4");
        expect(held, "The editor must not publish while the Cancel button is held");
        expect(released, "Releasing Cancel must discard the temporary movie and preserve the previous MP4");
        preserved(before);

        phase = "Queued movie cancellation";
        io.DisplayFramebufferScale = {1, 1};
        expect(io.ConfigInputTrickleEventQueue, "Exercise the native ImGui input queue policy");
        enum class Input { Click, WheelClick, RightEscape };
        auto queued = [&](Input input) {
            lastImage();
            // Every event here reaches ImGui before the first frame after image six.
            // A preceding wheel or another button defers the cancellation input.
            if (input == Input::RightEscape) {
                io.AddMouseButtonEvent(1, true);
                io.AddKeyEvent(ImGuiKey_Escape, true);
                io.AddKeyEvent(ImGuiKey_Escape, false);
                io.AddMouseButtonEvent(1, false);
            } else {
                if (input == Input::WheelClick)
                    io.AddMouseWheelEvent(0, 1);
                io.AddMouseButtonEvent(0, true);
                io.AddMouseButtonEvent(0, false);
            }
            bool protectedFile = true;
            for (int i = 0; i < 12 && app.writer; ++i) {
                frame();
                protectedFile &= unchanged();
            }
            firstRestoration();
            return protectedFile && clean() && unchanged() && app.status == "Export canceled";
        };
        const bool fast = queued(Input::Click);
        const bool wheel = queued(Input::WheelClick);
        const bool right = queued(Input::RightEscape);

        phase = "Movie drag off";
        lastImage();
        io.AddMouseButtonEvent(0, true);
        frame();
        expect(app.writer && ImGui::IsAnyItemActive() && unchanged(), "Cancel stays active on press");
        io.AddMousePosEvent(452, 267); // Move off the button, still inside the progress popup.
        frame();
        expect(app.writer && io.MouseDown[0] && unchanged(),
               "Drag off without publishing under the held mouse");
        io.AddMouseButtonEvent(0, false);
        for (int i = 0; i < 12 && app.writer; ++i)
            frame();
        firstRestoration();
        const bool dragged = clean() && !unchanged() && clockTimes(files.blur, false).size() == 6;
        std::cout << "Fast Cancel " << (fast ? "passed" : "failed") << ", wheel then Cancel "
                  << (wheel ? "passed" : "failed") << ", right then Escape " << (right ? "passed" : "failed")
                  << ", drag off then complete " << (dragged ? "passed" : "failed") << ".\n";
        phase = "Queued movie cancellation";
        expect(fast, "One queued press and release must cancel the final replacement");
        expect(wheel, "A wheel event must not strand a queued Cancel click behind publication");
        expect(right, "Another mouse button must not strand queued Escape behind publication");
        expect(dragged, "Release away from Cancel resumes publication of a complete six-frame MP4");
    }
    void run(ID3D11Device* device, ID3D11DeviceContext* context) {
        app.init(nullptr, device, context);
        io.DeltaTime = 1.f / 60;
        io.IniFilename = io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        stills();
        movies();
        cuts(true);
        cuts(false);
        finalCut();
        publicationBoundary();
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
        std::cout << meridian::checks << " independent shutter editor checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << meridian::phase << " shutter editor check " << meridian::checks + 1 << " failed. "
                  << e.what() << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
