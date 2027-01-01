// Native performance pane checks. The host supplies no input window or playback devices.
#include "editor/studio.hpp"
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

namespace meridian {
namespace {
namespace ui = ImGui;
int checks = 0;
const char* phase = "Startup";
void expect(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
    ++checks;
}

// One centered pick target, two other visible boxes and one culled box.
// The orthographic scale and topology give independent pixel and triangle counts.
constexpr uint32_t target = 17;
Scene fixture() {
    Scene scene;
    scene.name = "Viewport study";
    scene.camera.view = CameraView::TopDown;
    scene.camera.span = 10;
    scene.style = Style::Clean;
    scene.environment.shadows = false;
    scene.environment.background = {.08f, .095f, .13f};
    auto box = [&](uint32_t id, const char* name, Vec3 pos, float angle, Vec3 color) {
        auto& e = scene.entities.emplace_back();
        e.id = id;
        e.name = name;
        e.position = pos;
        e.size = {1.6f, .75f, 2.4f};
        e.rotation.y = angle;
        e.color = color;
        e.castShadow = false;
    };
    box(target, "Coral", {}, 0, {.94f, .39f, .37f});
    box(28, "Turquoise", {-2.65f, 0, 1.25f}, -20, {.22f, .81f, .74f});
    box(42, "Amber", {2.65f, 0, -1.25f}, 20, {.99f, .72f, .27f});
    box(75, "Outside camera", {1000, 0, 0}, 0, {.6f, .5f, .9f});
    return scene;
}

fs::path capturePath() {
    wchar_t* value = nullptr;
    size_t size = 0;
    if (_wdupenv_s(&value, &size, L"MERIDIAN_PROFILE_CAPTURE"))
        throw std::runtime_error("Cannot read MERIDIAN_PROFILE_CAPTURE");
    fs::path path = value ? value : L"";
    std::free(value);
    if (!path.empty() && !fs::create_directories(path))
        throw std::runtime_error("Choose a fresh MERIDIAN_PROFILE_CAPTURE directory");
    return path;
}
} // namespace

struct StudioChecks {
    fs::path folder = capturePath();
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
        std::string labels;
        if (log) {
            labels = ui::GetCurrentContext()->LogBuffer.c_str();
            ui::LogFinish();
        }
        ui::Render();
        if (!app.error.empty() || !app.viewportError.empty() || !app.renderer.warning().empty())
            throw std::runtime_error(app.error + app.viewportError + app.renderer.warning());
        return labels;
    }
    void settle() {
        frame();
        frame();
    }
    void key(ImGuiKey button, bool ctrl = false) {
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            frame();
        }
        io.AddKeyEvent(button, true);
        frame();
        io.AddKeyEvent(button, false);
        frame();
        if (ctrl) {
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();
        }
    }
    void mouse(ImVec2 p) {
        io.AddMousePosEvent(p.x, p.y);
        frame();
    }
    void press(bool down) {
        io.AddMouseButtonEvent(0, down);
        frame();
    }
    void click() {
        press(true);
        press(false);
        settle();
    }
    ImGuiWindow* visible(const char* name) {
        auto* w = ui::FindWindowByName(name);
        return w && w->Active && !w->Hidden ? w : nullptr;
    }
    bool popup() {
        return ui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    }
    void control(const char* window, const char* label, ImVec2 point) {
        auto* w = visible(window);
        if (!w)
            throw std::runtime_error(std::string("Window not visible: ") + window);
        const auto id = ImHashStr(label, 0, w->ID);
        auto& g = *ui::GetCurrentContext();
        for (int i = 0; i <= 8; ++i) {
            const int dy = (i % 2 ? -11 : 11) * ((i + 1) / 2);
            mouse({point.x, point.y + dy});
            if (g.HoveredWindow == w && g.HoveredId == id && !g.HoveredIdIsDisabled) {
                click();
                return;
            }
        }
        throw std::runtime_error(std::string("Expected active control: ") + window + "/" + label);
    }
    void pane(bool enabled) {
        settle();
        expect(app.renderer.profiling() == enabled, "Profile collection matches the requested state");
        expect(bool(visible("Performance")) == enabled && bool(visible("Properties")) == !enabled,
               "Exactly one of the performance pane and object inspector is visible");
        if (!enabled)
            expect(app.renderer.profile().empty() && app.idleWaitMs(0, 0) < 0,
                   "Closing releases the recorded samples and the query timer");
    }

    // Locate the actual image in the draw stream. No assumption about the toolbar height.
    ImRect viewport() {
        auto* view = visible("Viewport");
        expect(view && app.renderer.view(), "The editor is displaying a valid viewport");
        const auto& list = *view->DrawList;
        for (const auto& command : list.CmdBuffer) {
            if (command.TexRef._TexID != reinterpret_cast<ImTextureID>(app.renderer.view()))
                continue;
            ImRect rect(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
            for (unsigned i = 0; i < command.ElemCount; ++i) {
                const auto index = command.VtxOffset + list.IdxBuffer[command.IdxOffset + i];
                rect.Add(list.VtxBuffer[index].pos);
            }
            expect(std::lround(rect.GetWidth() * io.DisplayFramebufferScale.x) == app.viewWidth &&
                       std::lround(rect.GetHeight() * io.DisplayFramebufferScale.y) == app.viewHeight,
                   "Submitted image bounds agree with the offscreen viewport dimensions");
            return rect;
        }
        throw std::runtime_error("The viewport image was not submitted");
    }

    // Only sample the final ImGui framebuffer at the UI checkpoints. This
    // readback is outside every timed scene draw and never creates a sample.
    Image client() {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = UINT(std::lround(io.DisplaySize.x * io.DisplayFramebufferScale.x));
        d.Height = UINT(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> surface, staging;
        ComPtr<ID3D11RenderTargetView> rtv;
        expect(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &surface)) &&
                   SUCCEEDED(device->CreateRenderTargetView(surface.Get(), nullptr, &rtv)),
               "Allocate the ImGui render target");
        context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
        const float clear[] = {0, 0, 0, 1};
        context->ClearRenderTargetView(rtv.Get(), clear);
        ImGui_ImplDX11_RenderDrawData(ui::GetDrawData());
        context->OMSetRenderTargets(0, nullptr, nullptr);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        expect(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging)), "Allocate staging texture");
        context->CopyResource(staging.Get(), surface.Get());
        Image result{int(d.Width), int(d.Height), std::vector<uint8_t>(size_t(d.Width) * d.Height * 4)};
        D3D11_MAPPED_SUBRESOURCE map{};
        expect(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)), "Read the UI pixels");
        for (UINT y = 0; y < d.Height; ++y)
            std::memcpy(result.rgba.data() + size_t(y) * d.Width * 4,
                        static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch, d.Width * 4);
        context->Unmap(staging.Get(), 0);
        for (size_t i = 3; i < result.rgba.size(); i += 4)
            result.rgba[i] = 255;
        return result;
    }
    void keep(const Image& image, const wchar_t* name) {
        if (folder.empty())
            return;
        const auto file = utf8((folder / name).native());
        savePNG(image, file);
        const auto saved = loadImage(file);
        expect(saved.width == image.width && saved.height == image.height && saved.rgba == image.rgba,
               "The saved capture round-trips without pixel changes");
        std::cout << "Captured " << file << '\n';
    }
    void openFooter() {
        control("Footer", "Performance", {io.DisplaySize.x - 70, io.DisplaySize.y - 14});
        pane(true);
    }
    void command() {
        key(ImGuiKey_P, true);
        frame();
        expect(popup(), "Ctrl+P opens the command palette");
        io.AddInputCharactersUTF8("performance");
        frame();
        key(ImGuiKey_Enter);
        settle();
        expect(!popup(), "The performance command leaves the palette");
    }
    void graph() {
        control("Performance", "##frameHistory", {io.DisplaySize.x - 145, 220});
    }
    void clear() {
        control("Performance", "Clear", {io.DisplaySize.x - 60, 121});
        expect(app.renderer.profiling() && app.renderer.profile().empty() && app.profilePin == 0 &&
                   app.idleWaitMs(0, 0) < 0,
               "Clear keeps profiling on and drops all samples, the pin and outstanding wakeups");
    }

    // The renderer lends the span only until the next mutation. Take a copy
    // before polling again, especially when checking an older pinned entry.
    std::vector<FrameTiming> history() {
        const auto span = app.renderer.profile();
        return {span.begin(), span.end()};
    }

    // The footer uses AddText, which bypasses the ImGui text log. Read the
    // submitted glyph quads before another UI frame can hide a stale count.
    std::string footerText() {
        auto* w = visible("Footer");
        expect(w != nullptr, "The live footer is present on the changed frame");
        const auto& vertices = w->DrawList->VtxBuffer;
        const auto& glyphs = app.ui->GetFontBaked(17, io.DisplayFramebufferScale.x)->Glyphs;
        std::string out;
        for (int i = 0; i + 3 < vertices.Size; ++i) {
            const auto a = vertices[i].uv, b = vertices[i + 2].uv;
            for (const auto& g : glyphs) {
                if (!g.Visible || g.U0 != a.x || g.V0 != a.y || g.U1 != b.x || g.V1 != b.y)
                    continue;
                if (g.Codepoint == 0xd7)
                    out += 'x'; // Multiplication sign in the dimensions.
                else if (g.Codepoint > 32 && g.Codepoint < 127)
                    out += char(g.Codepoint);
                i += 3;
                break;
            }
        }
        return out;
    }

    // Called on the first UI turn after a visibility, size or target change.
    // A pin should affect the detail pane alone, never the live footer.
    void changedDraw(unsigned visibleCount) {
        const auto before = history();
        const auto pin = app.profilePin;
        const auto text = frame(true);
        const auto samples = history();
        expect(samples.size() == before.size() + 1 && app.profilePin == pin,
               "The changed viewport adds a single draw and preserves the pin");
        const auto& live = samples.back().stats;
        expect(live.visible == visibleCount && live.triangles == 12 * visibleCount &&
                   live.width == app.viewWidth && live.height == app.viewHeight,
               "The newest history row matches this frame's visible geometry and dimensions");
        const auto footer = footerText();
        const auto dimensions = std::to_string(live.width) + "x" + std::to_string(live.height);
        if (footer.find(std::to_string(live.visible) + "visible/") == std::string::npos ||
            footer.find("/" + std::to_string(live.triangles) + "tris/" + dimensions) == std::string::npos)
            throw std::runtime_error("Stale footer on the changed draw. Expected " +
                                     std::to_string(live.triangles) + " triangles at " + dimensions +
                                     ", saw " + footer);
        const auto& selected = pin ? samples.at(size_t(pin - samples.front().serial)) : samples.back();
        const auto label = std::string(pin ? "Pinned #" : "Latest #") + std::to_string(selected.serial);
        const auto where = text.find(label);
        const auto work = text.find("Workload", where);
        const auto triangles = text.find("Triangles", work);
        const auto size = std::to_string(selected.stats.width) + " × " + std::to_string(selected.stats.height);
        expect(where != std::string::npos && work != std::string::npos && triangles != std::string::npos &&
                   text.find(size, work) < triangles &&
                   std::stoull(text.substr(triangles + std::strlen("Triangles"))) == selected.stats.triangles,
               "The first presented workload and label belong to the selected draw");
    }

    // The test host never presents. WARP can hold a timestamp pending until
    // readback, or resolve it earlier. Check the budget without sleeping.
    void refreshBudget(bool readback) {
        const auto initial = history();
        expect(!initial.empty(), "Probe the UI wake budget immediately after a measured draw");
        const auto pin = app.profilePin;
        auto pending = [](const auto& samples) {
            return std::any_of(samples.begin(), samples.end(), [](const auto& f) {
                return f.gpu == GpuTiming::Pending;
            });
        };
        bool resolved = false;
        int wakes = 0;
        for (int turn = 0; turn <= 4; ++turn) {
            if (turn)
                frame();
            const int wait = app.idleWaitMs(0, 0);
            const auto samples = history();
            expect(!app.busy() && !app.repaint && app.profilePin == pin &&
                       samples.size() == initial.size() && samples.back().serial == initial.back().serial &&
                       samples.back().cpuMs == initial.back().cpuMs,
                   "Polling a delayed timestamp leaves scene rendering and the pin alone");
            if (wait > 0)
                ++wakes;
            // history() can resolve the last query just after the pane saw it.
            if (turn >= 3 || resolved)
                expect(wait < 0, "Resolved or exhausted GPU polling returns to event-driven sleep");
            else
                expect((!pending(samples) && wait < 0) || (wait > 0 && wait <= 16),
                       "An outstanding query requests a short UI-only wake");
            resolved = !pending(samples);
            if (!turn && readback) {
                (void)app.renderer.pixels();
                resolved = !pending(history());
            }
        }
        std::cout << "Draw " << initial.back().serial << " requested " << wakes
                  << " UI wakeups, no extra draws, GPU pending at end " << !resolved << ".\n";
    }

    void idle() {
        mouse({10, 10});
        settle();
        const auto before = history();
        for (int i = 0; i < 8; ++i) {
            frame();
            expect(!app.busy() && !app.repaint && app.idleWaitMs(0, 0) < 0,
                   "A settled editor can sleep without a profiling timer or scene redraw");
        }
        const auto after = history();
        expect(after.size() == before.size(), "Idle UI frames do not add samples");
        for (size_t i = 0; i < before.size(); ++i)
            if (after[i].serial != before[i].serial || after[i].cpuMs != before[i].cpuMs ||
                after[i].prepareMs != before[i].prepareMs)
                throw std::runtime_error("An idle repaint replaced a measured CPU interval");
    }
    void measured(unsigned visibleCount) {
        const auto frames = history();
        expect(!frames.empty() && frames.size() <= profileCapacity, "A real viewport draw is recorded");
        unsigned ready = 0;
        double cpu = 0;
        uint64_t serial = 0;
        for (const auto& f : frames) {
            if (f.serial != ++serial || !std::isfinite(f.cpuMs) || !std::isfinite(f.prepareMs) ||
                f.cpuMs < 0 || f.prepareMs < 0 || f.prepareMs > f.cpuMs)
                throw std::runtime_error("Invalid serial or CPU interval on draw " + std::to_string(f.serial));
            cpu += f.cpuMs;
            switch (f.gpu) {
            case GpuTiming::Ready:
                if (!std::isfinite(f.gpuMs) || f.gpuMs < 0)
                    throw std::runtime_error("A resolved GPU timing must be finite and nonnegative");
                ++ready;
                break;
            case GpuTiming::Pending:
            case GpuTiming::Busy:
            case GpuTiming::Disjoint:
            case GpuTiming::Unavailable:
                break; // An unsupported device or an unresolved query has no usable duration.
            default:
                throw std::runtime_error("Unexpected GPU timing state");
            }
        }
        expect(cpu > 0, "Recorded viewport work has a measured CPU cost");
        const auto& s = frames.back().stats;
        expect(s.width == app.viewWidth && s.height == app.viewHeight && s.targetBytes > 0 &&
                   s.visible == visibleCount && s.culled == 1 && s.instances == visibleCount &&
                   s.triangles == 12 * visibleCount && s.draws > 0 && s.exposureViews == 1,
               "The last sample describes these visible boxes, their geometry and the actual viewport");
        const auto live = app.renderer.stats();
        expect(s.draws == live.draws && s.targetBytes == live.targetBytes && s.uploadBytes == live.uploadBytes &&
                   s.animatedBytes == 0 && s.posesEvaluated == 0 && s.poseScratchBytes == live.poseScratchBytes,
               "Profile statistics agree with the rendered frame without inventing animated work");
        std::cout << "Viewport " << s.width << " x " << s.height << ", " << serial << " draws sampled, "
                  << cpu << " ms total CPU, " << ready << " GPU results ready, " << s.triangles
                  << " last-frame triangles.\n";
    }

    // Poll once before and once after preparing the panel. Pending timestamps
    // can become readable in either call or during the UI frame itself.
    void displayed() {
        mouse({10, 10});
        const auto before = history();
        expect(!before.empty(), "There is a sample for the panel to inspect");
        const size_t index = app.profilePin ? size_t(app.profilePin - before.front().serial) : before.size() - 1;
        const auto& entry = before.at(index);
        const auto text = frame(true);
        const auto after = history();
        expect(before.size() == after.size() && entry.serial == after.at(index).serial,
               "Reading the metrics leaves the selected sample in place");
        const auto start = text.find(app.profilePin ? "Pinned #" : "Latest #");
        if (start == std::string::npos)
            throw std::runtime_error("No selected draw label in the performance pane");
        auto value = [&](const char* label) {
            const auto pos = text.find(label, start);
            if (pos == std::string::npos)
                throw std::runtime_error(std::string("Missing profile metric ") + label);
            const auto first = text.find_first_not_of(" \t\r\n", pos + std::strlen(label));
            return text.substr(first, text.find_first_of("\r\n", first) - first);
        };
        auto matches = [](const std::string& label, double timing) {
            char* end = nullptr;
            const double shown = std::strtod(label.c_str(), &end);
            return end != label.c_str() && std::strstr(end, "ms") && std::abs(shown - timing) <= .0051;
        };
        expect(matches(value("CPU draw"), entry.cpuMs) && matches(value("Preparation"), entry.prepareMs),
               "The panel displays the selected CPU intervals in milliseconds");
        expect(std::stoull(value("Triangles")) == entry.stats.triangles,
               "The displayed triangle count follows the pin rather than the live scene");
        const auto gpu = value("GPU");
        auto gpuMatches = [&](const FrameTiming& f) {
            switch (f.gpu) {
            case GpuTiming::Ready:
                return matches(gpu, f.gpuMs);
            case GpuTiming::Pending:
                return gpu.starts_with("Pending");
            case GpuTiming::Unavailable:
                return gpu.starts_with("Unavailable");
            case GpuTiming::Disjoint:
                return gpu.starts_with("Disjoint");
            default:
                return gpu.starts_with("Busy");
            }
        };
        expect(gpuMatches(entry) || gpuMatches(after[index]),
               "Show GPU time only when ready and otherwise describe its actual query state");
    }

    void screenshot(const wchar_t* name) {
        mouse({10, 10});
        settle();
        auto* w = visible("Performance");
        expect(w && w->Pos.x >= 0 && w->Pos.y >= 0 && w->Pos.x + w->Size.x <= io.DisplaySize.x + 1 &&
                   w->Pos.y + w->Size.y <= io.DisplaySize.y + 1 && w->ScrollMax.x == 0,
               "The complete panel fits the client horizontally and stays above the footer");
        const auto before = history();
        const auto image = client();
        const auto density = io.DisplayFramebufferScale;
        const int x0 = std::max(0, int(w->InnerRect.Min.x * density.x));
        const int x1 = std::min(image.width, int(w->InnerRect.Max.x * density.x));
        const int y0 = std::max(0, int(w->InnerRect.Min.y * density.y));
        const int y1 = std::min(image.height, int(w->InnerRect.Max.y * density.y));
        // Detect a missing pane or invisible foreground even when the text log
        // contains the expected labels. Exclude scrollbar and edge pixels.
        int bright[2]{};
        for (int y = y0; y < y1; ++y)
            for (int x = x0 + 5; x < x1 - 5; ++x) {
                const auto* p = &image.rgba[4 * (size_t(y) * image.width + x)];
                if (int(p[0]) + p[1] + p[2] >= 435)
                    ++bright[y >= (y0 + y1) / 2];
            }
        expect(bright[0] > 100 && bright[1] > 100, "Both halves of the rendered panel have legible foreground");
        keep(image, name);
        expect(history().size() == before.size(), "UI readback is not a scene profile sample");
    }

    void editing() {
        phase = "Open and idle";
        app.loaded(fixture(), {});
        settle();
        pane(false);
        const auto scene = serializeScene(app.scene);
        const auto revision = app.revision;
        const auto oldView = viewport();
        const auto clean = app.renderer.pixels();
        expect(app.renderer.pick(app.scene, .5f, .5f) == target, "The center probe hits the intended box");
        idle();
        openFooter();
        idle();
        const auto openView = viewport();
        expect(openView.Min.x == oldView.Min.x && openView.Min.y == oldView.Min.y &&
                   openView.Max.x == oldView.Max.x && openView.Max.y == oldView.Max.y &&
                   app.renderer.pixels() == clean && app.renderer.profile().empty() &&
                   !app.selection && !app.dirty && app.revision == revision && app.history.empty() &&
                   app.future.empty() && serializeScene(app.scene) == scene,
               "Opening does not resize, render, select, edit or silently create profile data");

        phase = "Live selection and handle";
        const auto center = openView.GetCenter();
        mouse(center);
        click();
        expect(app.selection == target && app.chosen.size() == 1 && !app.dirty && history().size() == 1,
               "A viewport click selects the same box and records exactly its selection redraw");
        measured(3);
        key(ImGuiKey_W);
        mouse(center);
        press(true);
        expect(app.drag.mode == 1 && app.drag.axis == -1, "The center move handle remains interactive");
        for (int i = 1; i <= 8; ++i)
            mouse({center.x + 5 * i, center.y - 2 * i});
        press(false);
        settle();
        const auto moved = app.scene.entities.front().position;
        const float meters = app.scene.camera.span / openView.GetHeight();
        expect(std::abs(moved.x - 40 * meters) < .001f && !moved.y && std::abs(moved.z - 16 * meters) < .001f &&
                   !app.drag.mode && app.dirty && app.history.size() == 1 && app.future.empty(),
               "Eight pointer updates translate the top-down target in one undoable operation");
        const auto movedScene = serializeScene(app.scene);
        expect(history().size() >= 8, "Actual motion draws populate the history");
        idle();
        measured(3);
        displayed();
        screenshot(L"profile-standard.png");

        phase = "Pinning recorded frames";
        const auto initial = history();
        graph();
        expect(app.profilePin == initial.front().serial && history().size() == initial.size(),
               "A chart click pins the oldest available draw without triggering another");
        io.AddKeyEvent(ImGuiKey_H, true);
        changedDraw(2);
        io.AddKeyEvent(ImGuiKey_H, false);
        refreshBudget(false);
        settle();
        measured(2);
        expect(app.profilePin == initial.front().serial && !app.scene.entities.front().enabled &&
                   history().front().stats.triangles == 36 && app.history.size() == 2,
               "Hiding a box leaves the old 36-triangle frame pinned over the new 24-triangle scene");
        displayed();
        screenshot(L"profile-pinned.png");

        phase = "Resize with a pinned draw";
        const auto originalSize = io.DisplaySize;
        io.DisplaySize = {1170, 692};
        changedDraw(2);
        expect(app.viewWidth != initial.front().stats.width && app.viewHeight != initial.front().stats.height,
               "Resizing changes both dimensions while keeping the original pinned workload");
        refreshBudget(true);
        io.DisplaySize = originalSize;
        changedDraw(2);
        settle();
        graph();
        expect(!app.profilePin, "A second click restores the latest frame");
        displayed();
        key(ImGuiKey_Z, true);
        expect(serializeScene(app.scene) == movedScene && app.selection == target,
               "Undo restores visibility at the edited location");
        key(ImGuiKey_Z, true);
        expect(serializeScene(app.scene) == scene && !app.dirty && app.revision == revision &&
                   app.history.empty() && app.future.size() == 2 && app.selection == target,
               "Undo the drag without losing the selected object or redo chain");

        phase = "Restoring a viewport after an offscreen still";
        mouse({10, 10});
        const auto count = history().size();
        app.renderer.drawStill(app.scene, 96, 54);
        expect(app.renderer.stats().width == 96 && app.renderer.stats().height == 54 &&
                   history().size() == count,
               "The offscreen target replaces renderer stats without entering viewport history");
        app.repaint = true;
        changedDraw(3);
        refreshBudget(true);
        measured(3);
        const auto selected = app.renderer.pixels();
        control("Performance", "Close", {io.DisplaySize.x - 60, 86});
        pane(false);
        idle();
        expect(app.renderer.pixels() == selected && app.renderer.pick(app.scene, .5f, .5f) == target &&
                   app.selection == target && app.future.size() == 2 && app.revision == revision &&
                   serializeScene(app.scene) == scene,
               "Close restores the selected inspector without changing the draw, document or history");
    }

    void controls() {
        phase = "Commands and keyboard priority";
        const auto original = serializeScene(app.scene);
        const auto revision = app.revision;
        command();
        pane(true);
        expect(history().empty() && !app.profilePin, "Reopening starts with no stale pin or history");
        key(ImGuiKey_F, true);
        settle();
        io.AddInputCharactersUTF8("Amber");
        frame();
        expect(io.WantTextInput && app.filter == "Amber", "Typing still reaches the hierarchy filter");
        key(ImGuiKey_Escape);
        settle();
        expect(app.renderer.profiling() && app.selection == target && !io.WantTextInput,
               "Escape in text input leaves the profiler and selection in place");
        key(ImGuiKey_F5);
        settle();
        expect(app.simulating && app.busy() && app.renderer.profiling() && !history().empty(),
               "Simulation draws are visible in the open profiler");
        key(ImGuiKey_F6);
        expect(app.simulating && app.paused, "Normal pause shortcut still works");
        idle();
        key(ImGuiKey_Escape);
        expect(!app.simulating && app.renderer.profiling(), "Escape stops simulation before closing the pane");
        key(ImGuiKey_F11);
        expect(app.wideView && !visible("Performance") && app.renderer.profiling() && app.idleWaitMs(0, 0) < 0,
               "Maximizing keeps the collector but suspends wakeups for the hidden panel");
        key(ImGuiKey_Escape);
        pane(true);
        expect(!app.wideView, "Escape restores the inspector area before closing the pane");
        key(ImGuiKey_Escape);
        pane(false);
        expect(app.revision == revision && !app.dirty && app.selection == target && app.future.size() == 2 &&
                   app.history.empty() && serializeScene(app.scene) == original,
               "An idle Escape closes only the pane and preserves the redo chain");

        phase = "Inspector draft";
        expect(app.beginTaper(), "Start an uncommitted box face edit");
        settle();
        auto* footer = visible("Footer");
        mouse({io.DisplaySize.x - 70, io.DisplaySize.y - 14});
        const auto& g = *ui::GetCurrentContext();
        expect(footer && g.HoveredWindow == footer && g.HoveredId == ImHashStr("Performance", 0, footer->ID) &&
                   g.HoveredIdIsDisabled, "An open face edit disables the footer toggle");
        click();
        pane(false);
        expect(app.taperEdit.entity == target, "A disabled click cannot hide the active draft");
        key(ImGuiKey_Escape);
        expect(!app.taperEdit.entity && app.revision == revision, "Escape cancels the draft without a scene edit");
    }

    void compact() {
        phase = "Compact profile pane";
        io.DisplaySize = {904, 572};
        mouse({10, 10});
        settle();
        openFooter();
        expect(history().empty(), "Opening the compact pane also waits for real work");
        for (int i = 0; i < 4; ++i)
            key(ImGuiKey_G);
        measured(3);
        displayed();
        screenshot(L"profile-compact.png");
        const auto samples = history().size();
        control("Performance", "##historyRange", {io.DisplaySize.x - 185, 153});
        expect(popup(), "Open the history range control");
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        settle();
        expect(!popup() && app.profileWindow == 1 && history().size() == samples,
               "Changing the chart range does not redraw the scene");
        const int priorScale = app.profileScale;
        control("Performance", "##historyScale", {io.DisplaySize.x - 75, 153});
        expect(popup(), "Open the vertical scale control");
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        settle();
        expect(!popup() && app.profileScale != priorScale && history().size() == samples,
               "Changing the chart scale leaves measured timings intact");
        graph();
        expect(app.profilePin != 0, "The compact chart accepts a pin");
        clear();
        idle();
        keep(client(), L"profile-cleared.png");
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        changedDraw(3);
        refreshBudget(false);
        expect(history().size() == 1 && history().front().serial == 1,
               "A physical viewport resize records one fresh draw after Clear");
        measured(3);
        displayed();
        screenshot(L"profile-compact-150.png");
        idle();
        control("Footer", "Performance", {io.DisplaySize.x - 70, io.DisplaySize.y - 14});
        pane(false);
        key(ImGuiKey_G);
        key(ImGuiKey_G);
        expect(history().empty(), "Normal redraws after closing leave collection disabled");
        command();
        pane(true);
        key(ImGuiKey_G);
        expect(history().size() == 1 && history().front().serial == 1,
               "The palette starts a separate session");
        graph();
        auto replacement = fixture();
        replacement.name = "Second document";
        app.loaded(replacement, {});
        settle();
        expect(app.renderer.profiling() && !app.profilePin && history().size() == 1 &&
                   history().front().serial == 1 && !app.dirty && app.history.empty(),
               "A document replacement retains the pane and resets prior scene measurements");
        command();
        pane(false);
        idle();
        expect(!app.selection && serializeScene(app.scene) == serializeScene(replacement),
               "Closing through the palette leaves the replacement document untouched");
    }
    void run(ID3D11Device* gpu, ID3D11DeviceContext* ctx) {
        device = gpu;
        context = ctx;
        app.init(nullptr, gpu, ctx);
        io.IniFilename = io.LogFilename = nullptr;
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        io.DeltaTime = 1.f / 60;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editing();
        controls();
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
        std::cout << meridian::checks << " independent profiler editor checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << meridian::phase << ", profiler editor check " << meridian::checks + 1
                  << " failed. " << error.what() << '\n';
        result = 1;
    }
    if (initialized)
        ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
