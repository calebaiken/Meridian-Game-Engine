#include "editor/studio.hpp"
#include "engine/files.hpp"
#include "engine/assets.hpp"
#include <algorithm>
#include <DirectXMath.h>
#include <cmath>
#include <d3d11.h>
#include <wrl/client.h>
#include "imgui_impl_dx11.h"
#include <iostream>

namespace meridian {
using Microsoft::WRL::ComPtr;
struct StudioChecks {
    Studio s;
    int count = 0;
    fs::path captures;
    void capture(const wchar_t* name) {
        if (captures.empty())
            return;
        auto ioSize = ImGui::GetIO().DisplaySize;
        int w = int(ioSize.x), h = int(ioSize.y);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> framebuffer, read;
        ComPtr<ID3D11RenderTargetView> target;
        require(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &framebuffer)) &&
                    SUCCEEDED(device->CreateRenderTargetView(framebuffer.Get(), nullptr, &target)),
                "Capture target");
        td.BindFlags = 0;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        require(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &read)), "Capture staging");
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        const float clear[4] = {0, 0, 0, 1};
        context->ClearRenderTargetView(target.Get(), clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->CopyResource(read.Get(), framebuffer.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        require(SUCCEEDED(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "Capture read");
        Image output{w, h, std::vector<uint8_t>(size_t(w) * h * 4)};
        for (int y = 0; y < h; y++) {
            std::memcpy(output.rgba.data() + size_t(y) * w * 4,
                        static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch, w * 4);
            for (int x = 0; x < w; x++)
                output.rgba[(size_t(y) * w + x) * 4 + 3] = 255;
        }
        context->Unmap(read.Get(), 0);
        savePNG(output, utf8((captures / name).wstring()));
    }
    void modifier(ImGuiKey which, bool enabled) {
        ImGui::GetIO().AddKeyEvent(which, enabled);
        frame();
    }
    void chord(ImGuiKey which) {
        modifier(ImGuiMod_Ctrl, true);
        key(which);
        modifier(ImGuiMod_Ctrl, false);
    }
    void drag(float x, float y, float u, float v, bool cancel = false) {
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMousePosEvent(u, v);
        frame();
        if (cancel)
            key(ImGuiKey_Escape);
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    void selectionChecks() {
        Scene groups;
        groups.dimension = Dimension::Flat;
        groups.style = Style::Clean;
        groups.camera = defaultCamera(groups.dimension);
        for (int i = 0; i < 4; ++i) {
            auto& e = groups.entities.emplace_back();
            e.id = i + 1;
            e.name = std::string((i & 1) ? "Surface " : "Mesh ") + std::to_string(e.id);
            e.position = {(i & 1) ? 2.f : -2.f, (i < 2) ? 1.f : -1.f, 0};
        }
        s.loaded(groups, {});
        frame();
        frame();
        click(539, 392);
        require(s.selection == 1, "Select first planar object");
        modifier(ImGuiMod_Ctrl, true);
        click(826, 392);
        modifier(ImGuiMod_Ctrl, false);
        require(s.chosen.size() == 2 && s.chosen.contains(1) && s.selection == 2,
                "Control-click adds a second object");
        s.select(2, true);
        require(s.chosen.size() == 1 && s.selection == 1, "Toggle removes active selection");
        s.rangeSelect(2, false);
        require(s.chosen.size() == 3 && s.selection == 3, "Select contiguous hierarchy range");
        s.filter = "mesh";
        s.selectAll();
        require(s.chosen.size() == 2 && s.chosen.contains(1) && s.chosen.contains(3),
                "Case-insensitive filtered selection");
        s.filter = "#4";
        s.selectAll();
        require(s.selection == 4 && s.chosen.size() == 1, "Search by exact ID");
        s.filter.clear();
        s.select(0);
        frame();
        drag(440, 330, 908, 440);
        require(s.chosen.size() == 2 && s.chosen.contains(1) && s.chosen.contains(2), "Selection marquee");
        key(ImGuiKey_W);
        capture(L"group.png");
        drag(539, 392, 611, 320);
        auto& a = s.scene.entities;
        require(std::abs(a[0].position.x + 1) < .005f && std::abs(a[1].position.x - 3) < .005f &&
                    std::abs(a[0].position.y - 2) < .005f && a[2].position.x == -2,
                "Group movement preserves spacing");
        require(s.history.size() == 1 && s.dirty, "Gesture coalesced to one undo");
        chord(ImGuiKey_Z);
        require(s.scene.entities[0].position.x == -2 && s.scene.entities[1].position.x == 2 && !s.dirty,
                "Undo restores clean revision");
        drag(539, 392, 611, 320, true);
        require(!s.dirty && s.history.empty() && s.scene.entities[0].position.x == -2,
                "Escape restores undo state");
        chord(ImGuiKey_L);
        require(s.scene.entities[0].locked && s.scene.entities[1].locked, "Lock group");
        key(ImGuiKey_H);
        key(ImGuiKey_Delete);
        chord(ImGuiKey_D);
        require(s.scene.entities[0].enabled && s.scene.entities.size() == 4,
                "Locked selection resists edits");
        chord(ImGuiKey_L);
        key(ImGuiKey_H);
        require(!s.scene.entities[0].enabled && !s.scene.entities[1].enabled && s.scene.entities[2].enabled,
                "Visibility isolation");
        key(ImGuiKey_H);
        key(ImGuiKey_E);
        s.snap = true;
        // Drag the planar Z ring by a quarter turn around the group center.
        drag(744.5f, 391.6f, 682.5f, 329.6f);
        require(std::abs(s.scene.entities[0].rotation.z - 90) < .02f &&
                    std::abs(s.scene.entities[0].position.x) < .01f &&
                    std::abs(s.scene.entities[0].position.y + 1) < .01f &&
                    std::abs(s.scene.entities[1].position.y - 3) < .01f,
                "Quarter-turn around shared planar pivot");
        s.undo(false);
        frame();
        key(ImGuiKey_R);
        drag(752.5f, 391.6f, 821.8f, 391.6f);
        require(std::abs(s.scene.entities[0].size.x - 2) < .01f && s.scene.entities[0].size.y == 1 &&
                    std::abs(s.scene.entities[1].position.x - 4) < .01f,
                "Single-axis scale changes only one component and its spacing");
        s.undo(false);
        frame();
        key(ImGuiKey_W);
        drag(752.5f, 391.6f, 794.f, 391.6f);
        require(std::abs(s.scene.entities[0].position.x + 1.5f) < .001f &&
                    s.scene.entities[1].position.y == 1,
                "Move snap constrains the chosen world axis");
        s.snap = false;
        s.undo(false);
        frame();
        setTransformKey(s.scene.entities[0], 0);
        s.commit();
        chord(ImGuiKey_D);
        require(s.scene.entities.size() == 6 && s.chosen.size() == 2 &&
                    s.scene.entities[4].keys[0].position.x == s.scene.entities[4].position.x &&
                    std::abs(s.scene.entities[5].position.x - s.scene.entities[4].position.x - 4) < .0001f,
                "Duplicate selection translates animation and preserves spacing");
        key(ImGuiKey_Delete);
        require(s.scene.entities.size() == 4 && !s.selection, "Delete selection as a group");
        s.undo(false);
        require(s.scene.entities.size() == 6, "Undo restores deleted group");
        s.loaded(groups, {});
        s.select(1);
        s.scene.entities[0].locked = true;
        s.select(2, true);
        s.beginTransform(1, -1, {});
        s.applyTransform({1, 1, 0}, 0, {1, 1, 1});
        s.endTransform();
        require(s.scene.entities[0].position.x == -2 && s.scene.entities[1].position.x == 3,
                "Mixed selection keeps locked object fixed");
        s.loaded(groups, {});
        frame();
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(460, 345);
        frame();
        io.AddMouseWheelEvent(0, 1);
        frame();
        io.AddMouseWheelEvent(0, 1);
        frame();
        require(s.scene.camera.span < 10 && s.history.size() == 1, "Wheel gestures grouped for undo");
        s.undo(false);
        require(s.scene.camera.span == 10 && !s.dirty, "Zoom undo and clean state");
        s.loaded(groups, {});
        frame();
        chord(ImGuiKey_P);
        frame();
        capture(L"commands.png");
        io.AddInputCharactersUTF8("sphere");
        frame();
        frame();
        require(s.query == "sphere", "Palette query entry");
        key(ImGuiKey_Enter);
        frame();
        require(s.scene.entities.size() == 5 && s.scene.entities.back().shape == Shape::Sphere,
                "Command palette activation");
        chord(ImGuiKey_E);
        frame();
        frame();
        require(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel),
                "Frame dialog shortcut");
        capture(L"export.png");
        key(ImGuiKey_Escape);
        frame();
    }
    void navigationChecks() {
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.camera = defaultCamera(scene.dimension);
        for (uint32_t id : {7u, 5u, 9u}) {
            auto& e = scene.entities.emplace_back();
            e.id = id;
            e.name = id == 7 ? "Other" : "Match";
        }
        s.loaded(scene, {});
        frame();
        frame();
        chord(ImGuiKey_F);
        ImGui::GetIO().AddInputCharactersUTF8("match");
        frame();
        frame();
        require(s.matches.size() == 2 && !s.selection, "Filter live without changing selection");
        key(ImGuiKey_KeypadEnter);
        require(s.selection == 5 && s.chosen.size() == 1 && !s.dirty,
                "Keypad Enter selects the first name match without editing");

        constexpr float limit = 1e6f;
        auto& camera = scene.camera;
        Studio::placeCamera(camera, {limit + 100, 3, -limit - 10}, {12, -4, -20});
        validate(scene);
        require(camera.position.x == limit && camera.target.x == limit - 12 && camera.position.y == -1 &&
                    camera.target.y == 3 && camera.position.z == -limit && camera.target.z == -limit + 20,
                "Boundary navigation keeps the full view direction and moves along the free axis");
        require(!Studio::placeCamera(camera, {limit + 500, 3, -limit - 50}, {12, -4, -20}),
                "A blocked pan does not create an edit");
        Studio::placeCamera(camera, {limit, 0, limit}, {.001f, 10, 0});
        validate(scene);
        require(camera.position.x < camera.target.x && camera.position.y == 10,
                "Nearly vertical camera keeps a representable direction");
        Studio::placeCamera(camera, {}, {3e6f, 0, -1.5e6f});
        validate(scene);
        require(camera.position.x == limit && camera.target.x == -limit &&
                    camera.position.z - camera.target.z == -limit,
                "A wide orbit scales to the world bounds without changing its direction");
        scene.dimension = Dimension::Space;
        for (int mask = 0; mask < 8; ++mask) {
            camera = defaultCamera(scene.dimension);
            auto& p = scene.entities.front().position;
            p = {mask & 1 ? limit : -limit, mask & 2 ? limit : -limit, mask & 4 ? limit : -limit};
            s.loaded(scene, {});
            s.select(7);
            s.focus();
            validate(s.scene);
            const auto& framed = s.scene.camera;
            require(framed.target.x == p.x && framed.target.y == p.y && framed.target.z == p.z &&
                        std::abs(framed.position.x) < limit && std::abs(framed.position.y) < limit &&
                        std::abs(framed.position.z) < limit,
                    "Frame a world corner from inside the scene");
        }
        s.loaded(Scene{}, {});
    }
    void viewportRecoveryChecks() {
        s.loaded({}, {});
        s.primitive(Shape::Box);
        frame();
        frame();
        require(s.renderer.view() && s.selection == 1 && s.dirty, "Initial editable viewport");
        // A real renderer limit rejects these dimensions before allocating a target.
        // The previous image and ID buffer may still exist and must not accept clicks.
        auto fail = [&] { s.drawViewport(16385, 64); };
        fail();
        frame();
        frame();
        require(!s.viewportError.empty() && !s.repaint && s.dirty,
                "A draw exception leaves the document open without retrying on idle");
        capture(L"recovery.png");
        click(455, 305);
        require(s.selection == 1 && !s.viewportError.empty() && !s.drag.mode,
                "A failed viewport cannot pick, deselect or start a gesture");
        click(842, 404);
        require(s.viewportError.empty() && !s.repaint && s.renderer.view() && s.selection == 1,
                "Explicit retry redraws the current scene");
        fail();
        click(64, 154);
        require(s.selection == 0 && s.viewportError.empty(), "Hierarchy remains interactive after failure");
        s.simulate();
        fail();
        require(!s.simulating && !s.busy() && s.dirty && s.scene.entities.size() == 1,
                "Failed preview releases its copy and retains the unsaved scene");
        chord(ImGuiKey_Z);
        require(s.scene.entities.empty() && !s.dirty && s.viewportError.empty() && s.renderer.view(),
                "Undo after a failed frame triggers a fresh draw");
        s.loaded({}, {});
    }
    void controlChecks() {
        Scene scene;
        for (uint32_t id : {1u, 2u}) {
            auto& e = scene.entities.emplace_back();
            e.id = id;
            e.position.x = id == 1 ? -1.f : 1.f;
        }
        s.loaded(scene, {});
        s.selectAll();
        frame();
        frame();
        click(201, 185);
        require(s.scene.entities[0].locked && s.scene.entities[1].locked, "Lock the full selected row set");
        click(226, 185);
        require(s.scene.entities[0].enabled && s.scene.entities[1].enabled, "Locked eye is disabled");
        s.undo(false);
        click(226, 185);
        require(!s.scene.entities[0].enabled && !s.scene.entities[1].enabled,
                "Visibility control applies to the selected rows");
        s.undo(false);
        frame();
        drag(1360, 290, 1390, 290);
        const auto& first = s.scene.entities[0];
        require(first.position.x == -1 && !first.position.y && first.position.z > 0 &&
                    s.scene.entities[1].position.z == first.position.z && s.history.size() == 1 &&
                    !s.liveEdit,
                "Labeled Z field preserves group spacing and commits once");
        s.undo(false);
        frame();
        modifier(ImGuiMod_Ctrl, true);
        click(1270, 290);
        modifier(ImGuiMod_Ctrl, false);
        ImGui::GetIO().AddInputCharactersUTF8("2.75");
        frame();
        key(ImGuiKey_Enter);
        frame();
        require(s.scene.entities[0].position.y == 2.75f && s.scene.entities[1].position.y == 2.75f &&
                    s.history.size() == 1 && !s.liveEdit,
                "Ctrl-click direct entry edits the labeled Y field");
        s.undo(false);
        frame();
        click(385, 132);
        require(s.tool == 3 && !s.wideView, "Scale handle selects the scale tool");
        const bool snapped = s.snap;
        click(503, 132);
        require(s.snap != snapped, "Magnet toggles snapping");
        s.snap = snapped;
        click(1083, 132);
        require(s.wideView && s.tool == 3, "Maximize leaves the transform tool unchanged");
        key(ImGuiKey_Escape);
        s.loaded({}, {});
    }
    void lightChecks() {
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.camera = defaultCamera(scene.dimension);
        scene.style = Style::Clean;
        s.loaded(scene, {});
        s.addLight(LightKind::Point);
        auto& point = s.scene.entities.front();
        require(point.light.hideMesh && point.light.kind == LightKind::Point && point.position.y == 2 &&
                    point.name.starts_with("Point light"),
                "Create a named local light above the target");
        s.select(0);
        frame();
        frame();
        click(691, 320);
        require(s.selection == 1, "Pick the point light icon outside the source mesh");
        key(ImGuiKey_W);
        drag(681, 320, 753, 320);
        require(std::abs(s.scene.entities.front().position.x - 1) < .005f,
                "Move an invisible light from its icon");
        key(ImGuiKey_Q);
        s.addLight(LightKind::Spot);
        s.select(0);
        frame();
        frame();
        click(691, 320);
        require(s.selection == 2 && s.scene.entities.back().light.kind == LightKind::Spot &&
                    s.scene.entities.back().rotation.x == 70,
                "Pick and aim a new spot light");
        capture(L"lights.png");
        s.setVisibility(2);
        s.select(0);
        frame();
        frame();
        click(691, 320);
        require(s.selection == 0, "Hidden lights have no editor pick target");
        // Keep additions, duplicate and show commands within the native scene limit.
        Scene full;
        for (uint32_t id = 1; id <= 129; ++id) {
            auto& e = full.entities.emplace_back();
            e.id = id;
            e.light.kind = LightKind::Point;
            e.enabled = id != 129;
        }
        s.loaded(std::move(full), {});
        s.addLight(LightKind::Spot);
        require(!s.error.empty() && s.scene.entities.size() == 129, "Active light creation budget");
        s.error.clear();
        s.select(1);
        s.duplicate();
        require(!s.error.empty() && s.scene.entities.size() == 129, "Active light copy budget");
        s.error.clear();
        s.setVisibility(129);
        require(!s.error.empty() && !s.scene.entities.back().enabled, "Active light visibility budget");
        s.error.clear();
        validate(s.scene);
        s.loaded(Scene{}, {});
    }
    void spatialChecks() {
        using namespace DirectX;
        for (Dimension dim : {Dimension::Layered, Dimension::Space}) {
            Scene scene;
            scene.dimension = dim;
            scene.camera = defaultCamera(dim);
            scene.entities.push_back(Entity{});
            scene.entities.back().id = 1;
            s.loaded(scene, {});
            s.select(1);
            for (int axis = 0; axis < 3; axis++) {
                for (Vec3 initial : {Vec3{34, -27, 83}, Vec3{90, 110, 140}, Vec3{-90, -23, -80}}) {
                    auto& item = s.scene.entities.front();
                    item.rotation = initial;
                    s.beginTransform(2, axis, {});
                    s.applyTransform({}, 37, {1, 1, 1});
                    auto actual = item.rotation;
                    auto rotation = [](Vec3 v) {
                        return XMMatrixRotationRollPitchYaw(XMConvertToRadians(v.x), XMConvertToRadians(v.y),
                                                            XMConvertToRadians(v.z));
                    };
                    Vec3 delta{};
                    delta[axis] = 37;
                    auto correct = rotation(initial) * rotation(delta);
                    auto observed = rotation(actual);
                    float error = 0;
                    for (int i = 0; i < 3; i++)
                        error = std::max(error, XMVectorGetX(XMVector3Length(correct.r[i] - observed.r[i])));
                    require(error < .0001f, "World-axis rotation and gimbal-limit conversion");
                    s.cancelGesture();
                }
            }
        }
        s.loaded(Scene{}, {});
    }
    void fileChecks() {
        auto prefix = fs::current_path() / (L"authoring-" + std::to_wstring(GetCurrentProcessId()));
        fs::path project = prefix.wstring() + L".meridian", png = prefix.wstring() + L".png";
        require(!fs::exists(project) && !fs::exists(png), "Output collision");
        auto still = utf8(png.wstring());
        s.loaded({}, {});
        s.primitive(Shape::Box);
        s.path = utf8(project.wstring());
        s.drawViewport(16385, 64);
        s.save(false);
        require(!s.viewportError.empty() && !s.dirty && s.sourceRecorded &&
                    loadScene(s.path).entities.size() == 1,
                "Save remains available following a draw failure");
        s.scene.entities[0].position.x += 1;
        s.commit();
        s.undo(false);
        require(!s.dirty && !s.future.empty(), "Undo to clean version");
        s.undo(true);
        require(s.dirty && s.scene.entities[0].position.x == 1, "Redo clean-state tracking");
        {
            std::ofstream external(project, std::ios::app);
            external << "  \n";
        }
        s.save(false);
        require(!s.error.empty() && s.dirty && loadScene(s.path).entities[0].position.x == 0,
                "Do not overwrite an external edit");
        s.error.clear();
        s.stillWidth = 320;
        s.stillHeight = 180;
        s.pendingPNG = still;
        frame();
        auto img = loadImage(still);
        require(img.width == 320 && img.height == 180 && s.pendingPNG.empty() &&
                    s.renderer.stats().width > 320,
                "Deferred still restores viewport before drawing controls");
        s.renderer.draw(s.scene, 320, 180, false);
        require(img.rgba == s.renderer.pixels(), "Lossless clean export without selection overlay or grid");
        s.scene.entities[0].path = still;
        s.scene.entities[0].shape = Shape::Sprite;
        s.pendingPNG = still;
        s.exportPNG();
        require(!s.error.empty() && loadImage(still).rgba == img.rgba, "Linked image overwrite protection");
        s.error.clear();
        fs::remove(png);
        s.loaded(Scene{}, {});
        s.primitive(Shape::Sphere);
        s.switchWorkspace(2);
        s.motion.camera.position.x = 2;
        s.motion.entities[0].position.x = 1;
        s.pendingPNG = still;
        s.exportPNG();
        require(s.error.empty() && loadImage(still).rgba == s.renderer.pixels(),
                "Cinematic still follows the working pose");
        auto motion = s.renderer.pixels();
        s.renderer.draw(s.scene, 320, 180, false);
        require(motion != s.renderer.pixels(), "Cinematic export differs from rest frame");
        fs::remove(png);
        fs::remove(project);
        s.loaded(Scene{}, {});
    }
    void largeSelection() {
        Scene scene;
        scene.entities.reserve(4096);
        for (int i = 0; i < 4096; ++i) {
            auto& e = scene.entities.emplace_back();
            e.id = i == 0 ? 0x7fffffff : i + 1;
            e.name = i % 2 ? "Item" : "Even";
            e.position.x = 10000.f + i;
        }
        s.loaded(std::move(scene), {});
        s.filter = "even";
        s.selectAll();
        require(s.chosen.size() == 2048 && s.selection == 4095, "Select all filtered rows");
        s.duplicate();
        validate(s.scene);
        require(s.chosen.size() == 2048 && s.scene.entities.size() == 6144 && s.scene.entities[4096].id == 1,
                "Bulk allocation wraps IDs once and remains unique");
        s.undo(false);
        require(!s.dirty && s.scene.entities.size() == 4096 && s.chosen.empty(),
                "Prune stale IDs after bulk undo");
        s.loaded(Scene{}, {});
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;

    void require(bool value, const char* label) {
        if (!value)
            throw std::runtime_error(std::string("Check ") + std::to_string(count + 1) + ": " + label);
        ++count;
    }
    void frame() {
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        s.frame(1. / 60);
        ImGui::Render();
        if (!s.error.empty())
            throw std::runtime_error(s.error);
    }
    void click(float x, float y) {
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    void key(ImGuiKey k) {
        auto& io = ImGui::GetIO();
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        frame();
    }
    void run(ID3D11Device* d, ID3D11DeviceContext* ctx) {
        device = d;
        context = ctx;
        s.init(nullptr, d, ctx);
        auto& io = ImGui::GetIO();
        io.DisplaySize = {1422, 853};
        io.DeltaTime = 1.f / 60;
        io.IniFilename = nullptr;
        frame();
        frame();
        frame();
        require(!s.dirty && !s.repaint && s.scene.entities.empty(), "Expected a blank scene");
        capture(L"blank.png");
        click(72, 696);
        require(s.scene.entities.size() == 1 && s.selection == 1, "Create box from toolbar");
        click(466, 334);
        require(s.selection == 0, "Clear selection");
        click(685, 461);
        require(s.selection == 1, "Viewport selection");
        key(ImGuiKey_W);
        require(s.tool == 1, "Move shortcut");
        io.AddMousePosEvent(681, 463);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMousePosEvent(681, 418);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        require(s.scene.entities[0].position.y > .2f, "Vertical drag");
        s.undo(false);
        frame();
        require(s.scene.entities[0].position.y == 0, "Undo vertical drag");
        s.undo(true);
        frame();
        require(s.scene.entities[0].position.y > .2f, "Redo");
        s.scene.entities[0].body = Body::Dynamic;
        s.commit();
        auto y = s.scene.entities[0].position.y;
        key(ImGuiKey_F5);
        require(s.simulating && s.preview.entities[0].position.y < y, "Simulation entered");
        key(ImGuiKey_Space);
        require(s.paused, "Pause");
        auto n = s.runtime.ticks();
        frame();
        require(s.runtime.ticks() == n, "Paused world advanced");
        click(774, 28);
        require(s.runtime.ticks() == n + 1, "Single step");
        require(std::abs(s.runtime.time() - (n + 1) / double(s.scene.physics.hz)) < 1e-10,
                "Manual step and automatic simulation share one runtime clock");
        key(ImGuiKey_F5);
        require(!s.simulating && s.scene.entities[0].position.y == y, "Simulate isolated from scene");
        click(392, 80);
        require(s.workspace == 1, "Physics tab");
        click(486, 80);
        require(s.workspace == 2, "Cinematic tab");
        key(ImGuiKey_K);
        s.seek(1.f);
        s.motion.camera.position.y += 2;
        key(ImGuiKey_K);
        require(s.scene.keys.size() == 2, "Camera key insertion");
        s.seek(1.f - 1.f / 60);
        s.key(false);
        s.seek(1);
        click(681, 686);
        require(s.scene.keys.size() == 2 && s.scene.keys.back().time < 1,
                "Delete only one of two adjacent keys");
        s.undo(false);
        s.undo(false);
        s.seek(.5f);
        require(std::abs(s.motion.camera.position.y - 5.5f) < 1e-4f, "Key interpolation");
        require(s.scene.camera.position.y == 4.5f, "Scrubbing modified the scene camera");
        s.select(1);
        // The earlier vertical screen drag also changes world X with an angled camera.
        const float restX = s.scene.entities[0].position.x;
        s.seek(0);
        key(ImGuiKey_K);
        s.seek(1);
        s.motion.entities[0].position.x = restX + 4;
        key(ImGuiKey_K);
        s.seek(.5f);
        frame();
        require(s.scene.entities[0].keys.size() == 2 &&
                    std::abs(s.motion.entities[0].position.x - (restX + 2)) < .001f &&
                    s.scene.entities[0].position.x == restX,
                "Independent object animation");
        auto p =
            fs::current_path() / (L"editor-check-" + std::to_wstring(GetCurrentProcessId()) + L".meridian");
        require(!fs::exists(p), "Test scene path exists");
        s.path = utf8(p.wstring());
        s.save(false);
        require(!s.dirty && s.error.empty(), "Saving");
        s.open(s.path);
        require(s.scene.keys.size() == 2 && s.scene.entities.size() == 1 &&
                    s.scene.entities[0].keys.size() == 2,
                "Open scene");
        fs::remove(p);
        selectionChecks();
        navigationChecks();
        viewportRecoveryChecks();
        controlChecks();
        lightChecks();
        spatialChecks();
        fileChecks();
        largeSelection();
        io.DisplaySize = {920, 610};
        frame();
        frame();
        require(s.viewWidth > 410 && s.viewHeight > 400, "Small editor dimensions");
        capture(L"small.png");
        click(344, 28);
        require(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel),
                "Compact toolbar command search");
        key(ImGuiKey_Escape);
        io.DisplaySize = {1920, 1080};
        frame();
        frame();
        require(s.viewWidth > 1000, "Large editor dimensions");
        std::cout << count
                  << " editor checks passed. Picking, grouped transforms, undo, palette, keyframes, "
                     "simulation, safe saves, clean stills and large selections.\n";
    }
};
} // namespace meridian
int main(int argc, char** argv) {
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = 0;
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d,
                                 nullptr, &ctx)))
        return 2;
    ImGui::CreateContext();
    ImGui_ImplDX11_Init(d.Get(), ctx.Get());
    try {
        meridian::StudioChecks checks;
        if (argc == 3 && std::string_view(argv[1]) == "--capture") {
            checks.captures = meridian::localFile(argv[2]);
            if (!meridian::fs::create_directory(checks.captures))
                throw std::runtime_error("Choose a new capture folder");
        }
        checks.run(d.Get(), ctx.Get());
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    CoUninitialize();
    return result;
}
