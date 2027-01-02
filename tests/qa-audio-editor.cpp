// Native Cinematic audio inspector checks on WARP. MERIDIAN_AUDIO_CAPTURE may name a new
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
#include <fstream>
#include <iostream>
#include <stdexcept>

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
    fs::path dir = fs::current_path() / (L"qa-audio-" + std::to_wstring(GetCurrentProcessId()));
    fs::path captures;
    fs::path wave = dir / L"Sound Ω##A.wav";
    std::string scene = utf8((dir / L"Envelope Ω.meridian").native());
    Files() {
        wchar_t* destination = nullptr;
        size_t n = 0;
        if (_wdupenv_s(&destination, &n, L"MERIDIAN_AUDIO_CAPTURE"))
            throw std::runtime_error("Cannot read MERIDIAN_AUDIO_CAPTURE");
        if (destination && *destination)
            captures = destination;
        std::free(destination);
        if (!captures.empty())
            expect(fs::create_directories(captures), "Choose a fresh capture folder");
        expect(fs::create_directory(dir), "Use an exclusive folder for the temporary scene");
    }
    ~Files() {
        std::error_code ec;
        fs::remove(dir / L"Envelope Ω.meridian", ec);
        fs::remove(wave, ec);
        fs::remove(dir, ec);
    }
};

// Eight seconds of mono PCM silence, linked twice to prove that clip
// selection is independent of the filename. No device or decoder is needed.
Scene fixture(const fs::path& wave) {
    constexpr uint32_t rate = 8000, bytes = 8 * rate * 2;
    std::ofstream out(wave, std::ios::binary);
    auto put = [&](auto v) { out.write(reinterpret_cast<const char*>(&v), sizeof v); };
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
    expect(out.good(), "Create the local silent WAV");

    Scene s;
    s.name = "Envelope study";
    s.duration = 8;
    const auto path = utf8(wave.native());
    s.audio.push_back({path, .25f, .5f, 2.75f, .5f});
    s.audio.push_back({path, 2, .25f, 4, 1});
    s.audio.push_back({path, 6.125f, 0, .01f, 1});
    s.audio.push_back({path, 6.5f, 0, 3, 1, 1.5f, 1.5f, 0});
    s.camera.position = {2.5f, 2, -6};
    s.camera.fov = 35;
    auto& base = s.entities.emplace_back();
    base.id = 1;
    base.name = "Plinth";
    base.size = {5, .2f, 2.4f};
    base.position.y = -.95f;
    base.color = {.79f, .65f, .45f};
    auto& ball = s.entities.emplace_back();
    ball.id = 2;
    ball.name = "Sphere";
    ball.shape = Shape::Sphere;
    ball.size = {1.7f, 1.7f, 1.7f};
    ball.color = {.18f, .76f, .66f};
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
        if (app.media || app.playing || app.writer)
            throw std::runtime_error("The inspector must remain offline with playback stopped");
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
    Image image() {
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
        return im;
    }
    void save(const Image& im, const wchar_t* name) {
        if (files.captures.empty())
            return;
        const auto path = utf8((files.captures / name).native());
        savePNG(im, path);
        expect(loadImage(path).rgba == im.rgba, "The optional native capture round-trips exactly");
        std::cout << "Captured " << path << '\n';
    }

    ImGuiWindow* panel(const char* name = "Properties") {
        auto* w = ui::FindWindowByName(name);
        if (!w || !w->Active)
            throw std::runtime_error(std::string("Missing editor panel ") + name);
        return w;
    }
    void show() {
        app.switchWorkspace(2);
        move(10, 10);
        settle();
        ui::SetScrollY(panel(), 0);
        settle();
        expect(!app.selection && !app.dirty && app.history.empty() && app.time == 0,
               "Enter Cinematic with the camera selected and no pending edits");
    }
    // Seek controls by their actual ImGui IDs. Compact text can move a row.
    void aim(const char* name, int row, float fraction, bool numeric = false) {
        auto* w = panel();
        const auto scoped = ImHashStr(name, 0, w->ID);
        const auto target = numeric ? ImHashStr("##value", 0, scoped) : scoped;
        const auto bounds = w->InnerRect;
        for (int i = 0; i < 29; ++i) {
            const float y = row - w->Scroll.y + (i % 2 ? -11.f : 11.f) * ((i + 1) / 2);
            if (y <= bounds.Min.y || y >= bounds.Max.y)
                continue;
            move(bounds.Min.x + fraction * bounds.GetWidth(), y);
            const auto& g = *ui::GetCurrentContext();
            if (g.HoveredWindow == w && g.HoveredId == target && !g.HoveredIdIsDisabled)
                return;
        }
        throw std::runtime_error(std::string("Inspector control missing or disabled: ") + name);
    }
    void select(int index) {
        const auto revision = app.revision;
        const auto history = app.history.size();
        const auto time = app.time;
        aim("##sound-clip", 252, .5f);
        click();
        frame();
        auto& g = *ui::GetCurrentContext();
        auto& stack = g.OpenPopupStack;
        expect(stack.Size == 1 && stack.back().Window, "The sound menu opens");
        auto* popup = stack.back().Window;
        const auto scope = ImHashData(&index, sizeof(index), popup->ID);
        const auto wanted = ImHashStr("##clip", 0, scope);
        // The popup draws display text directly. Decode complete atlas quads so
        // an accidental ImGui label terminator or a clipped suffix cannot pass.
        const auto& v = popup->DrawList->VtxBuffer;
        const auto& font =
            app.ui->GetFontBaked(ui::GetStyle().FontSizeBase, io.DisplayFramebufferScale.x)->Glyphs;
        std::wstring actual;
        for (int i = 0; i + 3 < v.Size; ++i) {
            const auto a = v[i].uv, b = v[i + 2].uv;
            for (const auto& glyph : font)
                if (glyph.Visible && a.x == glyph.U0 && a.y == glyph.V0 && b.x == glyph.U1 &&
                    b.y == glyph.V1) {
                    actual += wchar_t(glyph.Codepoint);
                    i += 3;
                    break;
                }
        }
        const auto row = std::to_wstring(index + 1) + L"SoundΩ##A.wav";
        if (actual.find(row) == std::wstring::npos)
            throw std::runtime_error("Missing literal indexed filename in " + utf8(actual));
        const auto bounds = popup->InnerRect;
        for (float y = bounds.Min.y + 7; y < bounds.Max.y; y += 9) {
            move(bounds.GetCenter().x, y);
            if (g.HoveredWindow == popup && g.HoveredId == wanted) {
                click();
                settle();
                break;
            }
        }
        expect(stack.empty() && app.clipIndex == index && app.time == time && app.revision == revision &&
                   app.history.size() == history,
               "Select the intended duplicate without seeking or editing");
    }
    void enter(const char* value) {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        click();
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        expect(ui::GetCurrentContext()->TempInputId != 0, "Ctrl+click starts numeric editing");
        // Separate events exercise temporary prefixes such as duration 1
        // before 1.5. Clamping must use the values at gesture start.
        for (const char* p = value; *p; ++p) {
            io.AddInputCharacter(unsigned(*p));
            frame();
        }
        key(ImGuiKey_Enter);
        settle();
    }
    void edit(const char* name, int y, float x, const char* input, float AudioClip::* field, float value) {
        auto wanted = app.scene;
        auto& clip = wanted.audio.at(1);
        clip.*field = value;
        clip.fadeIn = std::min(clip.fadeIn, clip.duration);
        clip.fadeOut = std::min(clip.fadeOut, clip.duration);
        const auto count = app.history.size();
        const auto time = app.time;
        aim(name, y, x, true);
        enter(input);
        expect(app.clipIndex == 1 && app.dirty && !app.liveEdit && app.history.size() == count + 1 &&
                   app.future.empty() && app.time == time && same(app.scene, wanted),
               "One gesture edits only the selected sound and any now-invalid fade limits");
    }

    // Read the stroke from the actual D3D11 render target. Accumulate three
    // narrow columns and weight by the green excess over the track fill, so
    // anti-aliased half-pixels count at both framebuffer densities.
    float laneX(float seconds) {
        const auto* w = panel("Viewport");
        return w->DC.CursorStartPos.x + 67 + (w->Size.x - 100) * seconds / 8;
    }
    float bottom() {
        const auto* w = panel("Viewport");
        return w->Pos.y + w->Size.y;
    }
    void level(const Image& im, float time, float expected) {
        const float scale = io.DisplayFramebufferScale.x;
        const int x = int(laneX(time) * scale);
        double mass = 0, moment = 0;
        // The track starts 113 px above the bottom. Audio is inset by
        // 55 px with the baseline a further 23 px down.
        constexpr float baseline = 113 - 55 - 23;
        for (int y = int((bottom() - baseline - 8) * scale); y < (bottom() - baseline + 3) * scale; ++y)
            for (int i = x - 1; i <= x + 1; ++i) {
                const auto k = 4 * (size_t(y) * im.width + i);
                const int r = im.rgba.at(k), g = im.rgba.at(k + 1), b = im.rgba.at(k + 2);
                if (g > 114 && g - r > 28 && g - b > 8) {
                    mass += g - 108;
                    moment += (g - 108) * (y + .5) / scale;
                }
            }
        if (!mass)
            throw std::runtime_error("No envelope stroke at " + std::to_string(time) + " seconds");
        const auto measured = bottom() - moment / mass;
        if (std::abs(measured - (baseline + 6 * expected)) > 1.15)
            throw std::runtime_error("Timeline level at " + std::to_string(time) + " seconds is " +
                                     std::to_string(measured) + " px from the bottom");
    }
    Image inspectLane() {
        move(10, 10);
        settle();
        auto im = image();
        expect(frame(true).find("Peak 0.800×") != std::string::npos,
               "The inspector reports the reduced overlap peak");
        level(im, 3.25f, 1.25f / 3);
        level(im, 4.4f, .8f); // Four seconds with two overlapping ramps of three and two.
        level(im, 5.7f, .15f);
        level(im, 7.75f, 1.25f / 1.5f); // The last clip extends past the end of the scene.
        return im;
    }
    void scrub() {
        const auto revision = app.revision;
        auto y = bottom() - 51;
        move(laneX(.8f), y);
        expect(ui::GetCurrentContext()->HoveredId == ImHashStr("Scrub", 0, panel("Viewport")->ID),
               "The audio lane still belongs to the playhead");
        io.AddMouseButtonEvent(0, true);
        frame();
        for (float t : {2.5f, 6.13f, 4.4f}) {
            move(laneX(t), y);
            expect(std::abs(app.time - t) < .03 && app.clipIndex == 1 && app.revision == revision,
                   "Scrubbing through other sounds preserves the selected clip and document");
        }
        io.AddMouseButtonEvent(0, false);
        settle();
    }

    void author() {
        phase = "Duplicate selection and editing";
        saveScene(fixture(files.wave), files.scene, false);
        app.loaded(loadScene(files.scene), files.scene);
        show();
        const auto initial = app.scene;
        select(0);
        select(1);
        const auto c = app.scene.audio[1];
        expect(c.fadeIn == 0 && c.fadeOut == 0 && c.balance == 0 && !app.dirty && same(app.scene, initial),
               "A legacy clip starts centered with both ramps off");
        edit("Fade in (s)", 423, .25f, "12", &AudioClip::fadeIn, 4);
        edit("Fade in (s)", 423, .25f, "3", &AudioClip::fadeIn, 3);
        edit("Fade out (s)", 423, .75f, "10", &AudioClip::fadeOut, 4);
        edit("Fade out (s)", 423, .75f, "2", &AudioClip::fadeOut, 2);
        edit("Balance", 464, .75f, "-4", &AudioClip::balance, -1);
        edit("Balance", 464, .75f, "4", &AudioClip::balance, 1);
        edit("Balance", 464, .75f, "-0.375", &AudioClip::balance, -.375f);
        const auto edited = app.scene;
        key(ImGuiKey_S, true);
        expect(!app.dirty && app.savedRevision == app.revision && same(loadScene(files.scene), edited),
               "Ctrl+S preserves both fades, signed balance and the untouched duplicates");
        phase = "Rendered timeline and overlapping fades";
        save(inspectLane(), L"audio-editor.png");
        scrub();
        expect(same(app.scene, edited) && !app.dirty, "Playhead movement leaves all source times alone");
    }
    void duration() {
        phase = "Duration and undo";
        const auto before = app.scene;
        const auto count = app.history.size();
        edit("Duration", 366, .25f, "1.5", &AudioClip::duration, 1.5f);
        const auto shorter = app.scene;
        const auto& c = shorter.audio[1];
        expect(c.fadeIn == 1.5f && c.fadeOut == 1.5f && c.balance == -.375f && c.duration == 1.5f,
               "Shrinking clamps each fade to the new duration independently");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && app.history.size() == count && same(app.scene, before),
               "One undo restores both unequal fades and the length");
        key(ImGuiKey_Y, true);
        expect(app.dirty && same(app.scene, shorter), "One redo restores both clamped fades");
        key(ImGuiKey_Z, true);
        select(1);
        edit("Gain", 366, .75f, "0.5", &AudioClip::gain, .5f);
        move(10, 10);
        settle();
        expect(frame(true).find("Peak 0.400×") != std::string::npos, "Half gain halves the overlap peak");
        level(image(), 4.2f, .5f * 2.2f / 3);
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, before),
               "Restore the original gain without disturbing the fades");

        phase = "Clearing both fades on overlapping clips";
        select(1);
        edit("Fade in (s)", 423, .25f, "0", &AudioClip::fadeIn, 0);
        edit("Fade out (s)", 423, .75f, "0", &AudioClip::fadeOut, 0);
        move(10, 10);
        settle();
        const auto plain = image();
        // At 100% the upper outline crosses both the shared and exposed
        // segments of the selected clip. Text is lower inside the strip.
        for (float t : {2.5f, 5.5f}) {
            bool outlined = false;
            const int x = int(laneX(t));
            for (int y = int(bottom()) - 61; y <= int(bottom()) - 58; ++y) {
                const auto i = 4 * (size_t(y) * plain.width + x);
                outlined |=
                    plain.rgba.at(i) > 165 && plain.rgba.at(i + 1) > 161 && plain.rgba.at(i + 2) > 155;
            }
            expect(outlined, "Overlapping selection remains visible after the last fade is cleared");
        }
        key(ImGuiKey_Z, true);
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, before), "Both zero-fade edits remain reversible");

        phase = "Remove and reopen";
        select(1);
        aim("Remove clip", 215, .8f);
        click();
        auto removed = before;
        removed.audio.erase(removed.audio.begin() + 1);
        expect(same(app.scene, removed) && app.dirty, "Remove only the chosen duplicate clip");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, before), "Undo recovers the exact removed sound");
        app.open(files.scene);
        show();
        expect(same(app.scene, before) && app.future.empty(), "Reopen the authored sound with fresh history");
    }
    void compact() {
        phase = "Compact audio inspector at 150 percent";
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        settle();
        select(1);
        const auto before = app.scene;
        move(770, 320);
        io.AddMouseWheelEvent(0, -1);
        settle();
        aim("##sound-clip", 252, .5f);
        aim("Fade in (s)", 423, .25f, true);
        aim("Fade out (s)", 423, .75f, true);
        edit("Balance", 464, .75f, "0", &AudioClip::balance, 0);
        key(ImGuiKey_Z, true);
        select(1);
        inspectLane();
        scrub();
        move(10, 10);
        settle();
        if (!files.captures.empty())
            save(image(), L"audio-compact-150.png");
        expect(!app.dirty && same(app.scene, before) && same(loadScene(files.scene), before),
               "Compact editing and scrubbing preserve the saved scene");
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
        author();
        duration();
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
        std::cout << meridian::checks << " independent audio editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", audio editor check " << meridian::checks + 1 << " failed. "
                  << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
