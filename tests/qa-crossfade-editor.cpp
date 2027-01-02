// Native clip transition inspector checks on WARP. MERIDIAN_TRANSITION_CAPTURE may name a new
// folder for full-client screenshots at 100% and 150% framebuffer density.
#include "editor/studio.hpp"
#include "crossfade-fixtures.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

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
    fs::path dir = fs::current_path() / (L"qa-crossfade-" + std::to_wstring(GetCurrentProcessId()));
    fs::path captures;
    fs::path model = dir / L"Motion Ω.glb";
    std::string scene = utf8((dir / L"Crossfade Ω.meridian").native());
    Files() {
        wchar_t* destination = nullptr;
        size_t n = 0;
        if (_wdupenv_s(&destination, &n, L"MERIDIAN_TRANSITION_CAPTURE"))
            throw std::runtime_error("Cannot read MERIDIAN_TRANSITION_CAPTURE");
        if (destination && *destination)
            captures = destination;
        std::free(destination);
        if (!captures.empty())
            expect(fs::create_directories(captures), "Choose a fresh capture folder");
        expect(fs::create_directory(dir), "Use an exclusive folder for the temporary scene");
    }
    ~Files() {
        std::error_code ec;
        fs::remove(dir / L"Crossfade Ω.meridian", ec);
        fs::remove(model, ec);
        fs::remove(dir, ec);
    }
};

Scene fixture(const fs::path& glb) {
    Scene s;
    s.name = "Motion study";
    s.dimension = Dimension::Flat;
    s.style = Style::Clean;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 6;
    s.duration = 4;
    s.environment.shadows = false;
    s.environment.background = {.084f, .093f, .14f};
    auto& e = s.entities.emplace_back();
    e.id = subject;
    e.name = "Two trajectories";
    e.shape = Shape::Model;
    e.size = {2, 2, .01f};
    e.color = {1, 1, 1};
    e.path = utf8(glb.native());
    e.animation = {-1, .5f, .125f, true};
    return s;
}
int srgb(double x) {
    const double encoded = x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055;
    return int(std::lround(255 * encoded));
}
bool same(const Scene& a, const Scene& b) {
    return a.sampleTime == b.sampleTime && serializeScene(a) == serializeScene(b);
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

    Animation& timing() { return app.scene.entities.front().animation; }
    ImGuiWindow* panel(const char* name = "Properties") {
        auto* w = ui::FindWindowByName(name);
        if (!w || !w->Active)
            throw std::runtime_error(std::string("Missing editor panel ") + name);
        return w;
    }
    void still(const wchar_t* name) {
        move(10, 10);
        settle();
        capture(name);
    }
    // Match the actual ID within a small band around the usual unscrolled row.
    // The compact inspector may wrap labels and auto-scroll after enabling.
    void aim(const char* id, int row, const char* scope = nullptr, bool disabled = false) {
        auto* w = panel();
        const auto seed = scope ? ImHashStr(scope, 0, w->ID) : w->ID;
        const auto wanted = ImHashStr(id, 0, seed);
        const auto& g = *ui::GetCurrentContext();
        for (int i = 0; i < 37; ++i) {
            const float y = row - w->Scroll.y + (i % 2 ? -12.f : 12.f) * ((i + 1) / 2);
            if (y < w->InnerRect.Min.y + 2 || y >= w->InnerRect.Max.y - 2)
                continue;
            move(w->InnerRect.Max.x - 53, y);
            if (g.HoveredWindow == w && g.HoveredId == wanted) {
                expect(g.HoveredIdIsDisabled == disabled, "The hovered control honors the model lock");
                return;
            }
        }
        throw std::runtime_error(std::string("Missing or clipped inspector control ") + (scope ? scope : id));
    }
    void choose(bool next, int index) {
        const auto history = app.history.size();
        auto expected = app.scene;
        auto& a = expected.entities.front().animation;
        if (next)
            a.nextClip = index;
        else
            a.clip = index;
        if (index < 0) {
            a.nextClip = -1;
            a.transitionStart = a.nextOffset = 0;
            a.transitionDuration = .25f;
        }
        aim(next ? "##model-next" : "##model-clip", next ? 913 : 790);
        click();
        auto& g = *ui::GetCurrentContext();
        auto& stack = g.OpenPopupStack;
        expect(stack.Size == 1 && stack.back().Window, "The intended clip menu opens");
        auto* popup = stack.back().Window;
        const auto seed = ImHashData(&index, sizeof(index), popup->ID);
        const auto label = index < 0 ? (next ? "None" : "Rest pose") : app.rigLabels.at(index).text.c_str();
        const auto wanted = ImHashStr(label, 0, seed);
        const auto bounds = popup->InnerRect;
        for (float y = bounds.Min.y + 8; y < bounds.Max.y; y += 9) {
            move(bounds.GetCenter().x, y);
            if (g.HoveredWindow == popup && g.HoveredId == wanted) {
                click();
                settle();
                break;
            }
        }
        expect(stack.empty() && same(app.scene, expected) && app.history.size() == history + 1 &&
                   app.future.empty() && app.selection == subject && app.dirty,
               "Clip selection and any timing cleanup form exactly one document edit");
    }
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
    void edit(const char* label, int y, const char* input, float Animation::* field, float wanted) {
        auto expected = app.scene;
        expected.entities.front().animation.*field = wanted;
        const auto count = app.history.size();
        aim("##value", y, label);
        enter(input);
        expect(same(expected, app.scene) && app.history.size() == count + 1 && !app.liveEdit &&
                   app.future.empty() && app.dirty,
               "Typing changes only the requested time in one edit");
    }

    // The fixture spans two metres. West moves from x = -1 to 0 in two
    // seconds. East moves from 1 to 0.5 in one second. Both also animate RGB.
    // Use the expected clocks directly, without the sampler or weight helper.
    void pose(bool sameClip = false, bool cut = false) {
        const double t = app.time;
        const double u = std::clamp(t - .5, 0., 1.);
        const double w = cut ? double(t >= .5) : u * u * (3 - 2 * u);
        const auto a = std::fmod(.125 + t * .5, 2.);
        const auto b = std::fmod(.625 + (t - .5) * .5, sameClip ? 2. : 1.);
        const double x = std::lerp(-1 + .5 * a, sameClip ? -1 + .5 * b : 1 - .5 * b, w);
        const double green = std::lerp(.125 + .125 * a, sameClip ? .125 + .125 * b : .375 + .5 * b, w);
        const int rgb[] = {srgb(sameClip ? 1 : 1 - w), srgb(green), srgb(sameClip ? 0 : w)};
        const int width = app.viewWidth, height = app.viewHeight;
        auto uv = [&](double at) { return float(.5 + at * height / (6 * width)); };
        auto id = [&](double at) { return app.renderer.pick(app.motion, uv(at), .5f); };
        // At y = 0 the triangle covers [x - 1, x]. A smoothstep fade
        // differs from a straight linear blend at both quarter points.
        if (id(x - 1.05) || id(x - .95) != subject || id(x - .05) != subject || id(x + .05))
            throw std::runtime_error("Unexpected triangle edges at playhead " + std::to_string(t) +
                                     ", expected right edge at " + std::to_string(x) + " m");
        const auto pixels = app.renderer.pixels();
        const auto p = (size_t(height / 2) * width + int(uv(x - .5) * width)) * 4;
        for (int k = 0; k < 3; ++k)
            if (std::abs(int(pixels.at(p + k)) - rgb[k]) > 2)
                throw std::runtime_error("Unexpected clip color at playhead " + std::to_string(t) +
                                         ", channel " + std::to_string(k) + " expected " +
                                         std::to_string(rgb[k]) + ", got " + std::to_string(pixels[p + k]));
        expect(app.motion.sampleTime == t && !app.playing,
               "The stopped timeline displays the independently predicted pose and linear color");
    }
    void film(bool enterFilm) {
        app.switchWorkspace(enterFilm ? 2 : 0);
        app.select(subject);
        settle();
        ui::SetScrollY(panel(), 0);
        settle();
    }
    // Logs can include clipped text. Read the actual atlas quads on the two
    // supported font sizes, including the last digit and the percent sign.
    float readout(const std::string& pair, const char* percent, bool allowBrief = false) {
        auto* w = panel();
        const auto& v = w->DrawList->VtxBuffer;
        auto ids = pair;
        std::erase(ids, ' ');
        for (const float size : {18.f, 16.f}) {
            const auto* baked = app.ui->GetFontBaked(size, io.DisplayFramebufferScale.x);
            ImRect left(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX), right = left;
            std::string row;
            float top = 0;
            for (int i = 0; i + 3 < v.Size; ++i) {
                const auto a = v[i], b = v[i + 2];
                if (a.uv.x >= b.uv.x || a.uv.y >= b.uv.y)
                    continue;
                for (const auto& g : baked->Glyphs) {
                    if (!g.Visible || g.U0 != a.uv.x || g.V0 != a.uv.y || g.U1 != b.uv.x || g.V1 != b.uv.y)
                        continue;
                    i += 3;
                    if (g.Codepoint <= 32 || (row.empty() && g.Codepoint != '#'))
                        break;
                    const float y = std::round(a.pos.y - g.Y0 * (size / baked->Size));
                    if (row.empty())
                        top = y;
                    if (y == top) {
                        auto& bounds = row.size() < ids.size() ? left : right;
                        bounds.Add(a.pos);
                        bounds.Add(b.pos);
                        row += char(g.Codepoint);
                    }
                    break;
                }
            }
            if (row.empty())
                continue;
            if (row != ids + "Nextclip/" + percent && !(allowBrief && size == 16 && row == ids + percent))
                throw std::runtime_error("Unexpected clip IDs or weight in the visible row " + row);
            const auto& clip = w->InnerClipRect;
            expect(left.Min.x >= clip.Min.x - 1 && right.Max.x <= clip.Max.x + 1 &&
                       std::min(left.Min.y, right.Min.y) >= clip.Min.y - 1 &&
                       std::max(left.Max.y, right.Max.y) <= clip.Max.y + 1 && left.Max.x + 3 <= right.Min.x,
                   "Both clip IDs and the percentage fit on one line with a visible gap");
            return top + size * .5f;
        }
        throw std::runtime_error("Missing clip pair " + pair);
    }
    void hoverPair(float y, bool cached, bool repeated = false) {
        auto* w = panel();
        move(w->InnerRect.GetCenter().x, y);
        settle();
        const auto text = frame(true);
        expect(ui::GetCurrentContext()->HoveredId == ImHashStr("##clipBlend", 0, w->ID) &&
                   text.find("contribution") != text.npos,
               "The full transition row exposes its explanation");
        const auto west = text.find("West");
        expect((west != text.npos) == cached && (text.find("East") != text.npos) == (cached && !repeated) &&
                   (!cached || text.find("West", west + 1) == text.npos),
               "Only matching cached names appear and a repeated clip is listed once");
        move(10, 10);
        settle();
    }

    void exact(const char* time, double wanted, const char* percent, bool cut = false) {
        auto* w = panel("Viewport");
        move(w->Pos.x + 158, w->Pos.y + w->Size.y - 135);
        expect(ui::GetCurrentContext()->HoveredId == ImHashStr("##seconds", 0, w->ID),
               "The timeline seconds control is accessible");
        enter(time);
        expect(std::abs(app.time - wanted) < 1e-8, "The playhead accepts the typed instant");
        pose(false, cut);
        const auto text = frame(true);
        const auto label = std::string("Next clip  /  ") + percent;
        expect(text.find(label) != std::string::npos &&
                   text.find(cut ? "Cut at 0.500 s" : "Fade ends at 1.500 s") != std::string::npos,
               "The read-only progress and transition timing agree with the rendered frame");
        expect(text.find("#0 to #1") != text.npos, "The inspector names both active clip indices");
        readout("#0 to #1", percent);
    }
    void scrub(bool sameClip = false) {
        const auto* w = panel("Viewport");
        // The track starts at the content margin, independent of the
        // 12-pixel inset on the row of playback controls above it.
        const float left = w->DC.CursorStartPos.x + 67;
        const float length = w->Size.x - 100, y = w->Pos.y + w->Size.y - 52;
        auto at = [&](float t) { move(left + length * t / app.scene.duration, y); };
        at(.25f);
        expect(ui::GetCurrentContext()->HoveredId == ImHashStr("Scrub", 0, w->ID),
               "The pointer is on the timeline");
        io.AddMouseButtonEvent(0, true);
        frame();
        for (float t : {.25f, .75f, 1.25f, 1.75f, 2.25f, 1.f}) {
            at(t);
            frame(); // Scene draw precedes the timeline gesture in Studio::screen.
            if (std::abs(app.time - t) > 4.1 / length)
                std::cerr << "Scrub intended " << t << " actual " << app.time << " at x " << io.MousePos.x
                          << " on track " << left << " + " << length << '\n';
            expect(std::abs(app.time - t) <= 4.1 / length, "A real scrub reaches the requested time");
            pose(sameClip);
        }
        io.AddMouseButtonEvent(0, false);
        settle();
    }

    void author() {
        phase = "Transition editing and persistence";
        crossfade::triangle().save(files.model);
        saveScene(fixture(files.model), files.scene, false);
        app.loaded(loadScene(files.scene), files.scene);
        app.select(subject);
        settle();
        key(ImGuiKey_G);
        expect(!app.grid && !app.dirty && app.rigLabels.size() == 2 &&
                   app.rigLabels[0].text.starts_with("West") && app.rigLabels[1].text.starts_with("East"),
               "Load the model at rest with two identifiable clips");
        const auto rest = app.renderer.pixels();
        choose(false, 0);
        choose(true, 1);
        edit("Start (s)", 975, "0.5", &Animation::transitionStart, .5f);
        edit("Fade (s)", 1012, "1", &Animation::transitionDuration, 1);
        edit("Next offset (s)", 1049, "0.625", &Animation::nextOffset, .625f);
        const auto saved = app.scene;
        key(ImGuiKey_S, true);
        expect(!app.dirty && app.history.size() == 5 && same(loadScene(files.scene), saved),
               "Save both clip indices and all three transition times");
        still(L"transition-editor.png");
        choose(true, -1);
        const auto single = app.scene;
        expect(timing().clip == 0 && frame(true).find("Fade (s)") == std::string::npos,
               "None removes transition editing but keeps the primary clip");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, saved), "One undo recovers the complete transition");
        key(ImGuiKey_Y, true);
        expect(app.dirty && same(app.scene, single), "One redo removes the same transition");
        key(ImGuiKey_Z, true);
        choose(false, -1);
        expect(app.renderer.pixels() == rest && timing().nextClip == -1 &&
                   frame(true).find("Loop clip") == std::string::npos,
               "Rest pose removes the target and restores the original rendered geometry and material");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, saved), "Undo Rest restores the saved pair");
        app.open(files.scene);
        app.select(subject);
        key(ImGuiKey_G);
        settle();
        expect(!app.dirty && app.history.empty() && same(app.scene, saved) && !app.grid,
               "Reopen the Unicode scene and model paths with fresh history");

        phase = "Locked model";
        key(ImGuiKey_L, true);
        const auto locked = app.scene;
        aim("##model-clip", 865, nullptr, true);
        aim("##model-next", 990, nullptr, true);
        click();
        expect(ui::GetCurrentContext()->OpenPopupStack.empty(), "The locked target list cannot open");
        aim("##value", 1090, "Fade (s)", true);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        frame();
        click();
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        expect(locked.entities.front().locked && !ui::GetCurrentContext()->TempInputId && !app.liveEdit &&
                   same(app.scene, locked) && app.history.size() == 1,
               "A locked transition rejects Ctrl+click and preserves history");
        key(ImGuiKey_Z, true);
        expect(!app.dirty && same(app.scene, saved), "Undo the lock without changing timing");
    }
    void preview() {
        phase = "Live scrub and color";
        const auto saved = app.scene;
        const auto revision = app.revision;
        film(true);
        scrub();
        exact("0.750", .75, "15.6%");
        exact("1.500", 1.5, "100.0%");
        film(false);
        expect(same(app.scene, saved) && app.history.empty() && !app.dirty && app.revision == revision,
               "Dragging and typing the playhead leave the loaded scene untouched");

        phase = "Same clip at a different offset";
        choose(true, 0);
        film(true);
        scrub(true);
        app.seek(1);
        settle();
        hoverPair(readout("#0 to #0", "50.0%"), true, true);
        film(false);
        key(ImGuiKey_Z, true);
        expect(same(app.scene, saved), "Undo the same-clip transition");

        phase = "Cut boundary";
        edit("Fade (s)", 1012, "0", &Animation::transitionDuration, 0);
        film(true);
        exact("0.499", .499, "0.0%", true);
        exact("0.500", .5, "100.0%", true);
        film(false);
        key(ImGuiKey_Z, true);
        expect(!app.dirty && app.revision == revision && same(app.scene, saved),
               "Undo the cut to the saved smooth fade");
    }
    void compact() {
        phase = "Compact transition controls at 150 percent";
        const auto saved = app.scene;
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        settle();
        move(795, 345);
        io.AddMouseWheelEvent(0, -7);
        settle();
        expect(panel()->Scroll.y > 0, "A real wheel gesture reaches the compact model section");
        aim("##model-next", 913);
        aim("##value", 975, "Start (s)");
        aim("##value", 1049, "Next offset (s)");
        edit("Fade (s)", 1012, "0.5", &Animation::transitionDuration, .5f);
        key(ImGuiKey_Z, true);
        still(L"transition-compact-150.png");
        film(true);
        move(795, 380);
        io.AddMouseWheelEvent(0, -2);
        settle();
        exact("1.000", 1, "50.0%");
        still(L"transition-scrub-150.png");
        hoverPair(readout("#0 to #1", "50.0%"), true);
        expect(!app.dirty && same(app.scene, saved) && same(loadScene(files.scene), saved),
               "Compact edits and scrubbing preserve the saved document");
    }

    void coldInspector() {
        phase = "Compact Cinematic readout without an active model";
        auto s = loadScene(files.scene);
        auto& e = s.entities.front();
        // Hidden geometry isolates inspector access from normal viewport loading.
        // Enter Cinematic before selecting the object, with no intervening Scene frame.
        e.enabled = false;
        const auto labels = app.rigLabels;
        const auto previous = e.path;
        expect(labels.size() == 2 && app.rigPath == previous, "Start with a matching pair of cached names");
        for (const bool stale : {false, true}) {
            e.animation.clip = stale ? 0 : 4095;
            e.animation.nextClip = stale ? 1 : 4094;
            if (stale)
                e.path = utf8((files.dir / L"Unlinked.glb").native());
            app.loaded(s, {});
            app.rigLabels.clear();
            if (stale) {
                app.rigPath = previous;
                app.rigLabels = labels;
            }
            const auto path = app.rigPath;
            const auto names = app.rigLabels;
            app.switchWorkspace(2);
            app.select(subject);
            app.seek(1.5);
            settle();
            ui::SetScrollY(panel(), panel()->ScrollMax.y);
            settle();
            hoverPair(readout(stale ? "#0 to #1" : "#4095 to #4094", "100.0%", !stale), false);
            const auto stats = app.renderer.stats();
            expect(!stats.assetLoads && !stats.rigBytes && app.rigPath == path && app.rigLabels == names &&
                       app.time == 1.5 && app.selection == subject && !app.dirty && app.history.empty() &&
                       same(app.scene, s),
                   "The readout preserves a cold or unrelated cache and leaves the scene untouched");
        }
    }

    void run(ID3D11Device* gpu, ID3D11DeviceContext* ctx) {
        device = gpu;
        context = ctx;
        app.init(nullptr, gpu, ctx);
        io.IniFilename = io.LogFilename = nullptr;
        io.DeltaTime = 1.f / 60;
        io.DisplaySize = {1422, 1220};
        io.DisplayFramebufferScale = {1, 1};
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        author();
        preview();
        compact();
        coldInspector();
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
        std::cout << meridian::checks << " independent transition editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", transition editor check " << meridian::checks + 1 << " failed. "
                  << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
