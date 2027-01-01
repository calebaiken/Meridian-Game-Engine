#include "editor/controls.hpp"
#include "engine/files.hpp"
#include "engine/assets.hpp"
#include "engine/camera.hpp"
#include "engine/fields.hpp"
#include "engine/responses.hpp"
#include "rig-fixtures.hpp"
#include <algorithm>
#include <chrono>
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
        const auto* draw = ImGui::GetDrawData();
        int w = int(std::lround(draw->DisplaySize.x * draw->FramebufferScale.x));
        int h = int(std::lround(draw->DisplaySize.y * draw->FramebufferScale.y));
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
        const auto beforePreview = s.renderer.pixels();
        const auto beforeRevision = s.revision;
        chord(ImGuiKey_E);
        frame();
        frame();
        require(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel),
                "Frame dialog shortcut");
        require(s.shot.texture && !s.shot.pending && s.shot.error.empty() && s.shot.width == 320 &&
                    s.shot.height == 180 && s.renderer.view() != s.shot.texture.Get(),
                "The landscape export uses a dedicated clean thumbnail");
        capture(L"export.png");
        auto retained = s.shot.texture;
        s.stillPreset = 1;
        s.stillWidth = 1280;
        s.stillHeight = 720;
        frame();
        frame();
        require(!s.shot.pending && s.shot.texture.Get() == retained.Get(),
                "Changing resolution without changing aspect reuses the preview");
        s.stillPreset = 5;
        s.stillWidth = 1080;
        s.stillHeight = 1920;
        frame();
        frame();
        require(s.shot.texture && s.shot.texture.Get() != retained.Get() && s.shot.width == 99 &&
                    s.shot.height == 176 && s.renderer.pixels() == beforePreview,
                "Portrait output recomputes framing without changing the viewport");
        capture(L"export-portrait.png");
        s.stillPreset = 8;
        s.stillWidth = 1237;
        s.stillHeight = 650;
        frame();
        frame();
        const int margin = s.shot.width * s.stillHeight - s.shot.height * s.stillWidth;
        require(s.shot.texture && margin >= 0 && margin < s.stillHeight,
                "Custom framing crops less than one thumbnail pixel horizontally");
        s.stillWidth = 1;
        s.stillHeight = 8192;
        frame();
        require(!s.shot.texture && !s.shot.pending, "An extreme aspect never shows the previous framing");
        key(ImGuiKey_Escape);
        frame();
        require(!s.shot.texture && !s.shot.pending && s.revision == beforeRevision &&
                    s.renderer.pixels() == beforePreview,
                "Cancel releases the thumbnail and preserves the original editor view");
        s.stillPreset = 2;
        s.stillWidth = 1920;
        s.stillHeight = 1080;
    }
    void pivotChecks() {
        auto& io = ImGui::GetIO();
        const auto flags = io.ConfigFlags;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        Scene group;
        group.dimension = Dimension::Flat;
        group.camera = defaultCamera(group.dimension);
        group.camera.position.x = group.camera.target.x = 4;
        for (float x : {0.f, 2.f, 10.f, 100.f}) {
            auto& e = group.entities.emplace_back();
            e.id = uint32_t(group.entities.size());
            e.position = {x, 1, 0};
            e.locked = x == 100;
        }
        s.loaded(group, {});
        s.selectAll();
        const auto original = serializeScene(group);
        const auto revision = s.revision;
        s.beginTransform(3, 0, {});
        require(!s.individualOrigins && s.drag.pivot == Vec3{4, 1, 0} && s.drag.targets.size() == 3,
                "Default group pivot averages unlocked origins, excluding a locked active member");
        s.setIndividualOrigins(true);
        require(!s.individualOrigins, "The pivot command is unavailable during a gesture");
        s.individualOrigins = true; // Simulate a preference change arriving independently of the UI.
        s.applyTransform({}, 0, {2, 1, 1});
        const auto& items = s.scene.entities;
        require(items[0].position.x == -4 && items[1].position.x == 0 && items[2].position.x == 16 &&
                    items[3].position.x == 100 && items[3].size.x == 1,
                "A center scale keeps its original pivot throughout the drag");
        s.cancelGesture();
        s.beginTransform(3, -1, {});
        s.individualOrigins = false;
        s.applyTransform({}, 0, {2, 2, 1});
        for (size_t i = 0; i < items.size(); ++i)
            require(items[i].position == group.entities[i].position &&
                        items[i].size == (items[i].locked ? Vec3{1, 1, 1} : Vec3{2, 2, 1}),
                    "Individual scale keeps every origin and preserves planar thickness");
        s.cancelGesture();
        frame();
        frame();
        click(1280, 394);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        frame();
        require(s.individualOrigins && !s.dirty && s.revision == revision && s.history.empty() &&
                    serializeScene(s.scene) == original,
                "The inspector changes only the editor pivot preference");
        s.snap = true;
        key(ImGuiKey_E);
        drag(744.5f, 391.6f, 682.5f, 329.6f, true);
        require(!s.dirty && s.history.empty() && serializeScene(s.scene) == original,
                "Escape restores the pre-rotation scene");
        drag(744.5f, 391.6f, 682.5f, 329.6f);
        for (size_t i = 0; i < items.size(); ++i)
            require(items[i].position == group.entities[i].position &&
                        items[i].rotation.z == (items[i].locked ? 0.f : 90.f),
                    "Snapped ring rotation turns each unlocked object in place");
        const auto rotated = serializeScene(s.scene);
        require(s.history.size() == 1 && s.dirty, "A multi-object rotation makes one edit");
        chord(ImGuiKey_Z);
        require(!s.dirty && s.individualOrigins && serializeScene(s.scene) == original,
                "Undo restores the scene and leaves the pivot preference intact");
        palette("selection center");
        require(!s.individualOrigins && s.future.size() == 1 && !s.dirty, "Pivot preference keeps redo");
        chord(ImGuiKey_Y);
        require(!s.individualOrigins && serializeScene(s.scene) == rotated,
                "Redo restores the stored result even after switching pivots");
        palette("individual origins");
        key(ImGuiKey_W);
        drag(752.5f, 391.6f, 794.f, 391.6f);
        for (size_t i = 0; i < items.size(); ++i)
            require(items[i].position.x == group.entities[i].position.x + (items[i].locked ? 0.f : .5f),
                    "Translation still snaps the common handle and preserves spacing");

        Scene calibration;
        calibration.name = "Pivot alignment";
        calibration.style = Style::Realistic;
        calibration.camera.view = CameraView::Isometric;
        calibration.camera.target.y = .7f;
        calibration.camera.span = 9.6f;
        auto probe = [&](Shape shape, const char* name, Vec3 position, Vec3 color) {
            auto& e = calibration.entities.emplace_back();
            e.id = uint32_t(calibration.entities.size());
            e.name = name;
            e.shape = shape;
            e.position = position;
            e.size = {2, 1.4f, 1.2f};
            e.color = color;
        };
        probe(Shape::Box, "Rose box", {-4, .7f, 0}, {.81f, .33f, .41f});
        probe(Shape::Cylinder, "Amber cylinder", {0, .7f, 4}, {.96f, .7f, .28f});
        probe(Shape::Box, "Teal box", {4, .7f, 0}, {.31f, .69f, .66f});
        probe(Shape::Cylinder, "Violet cylinder", {0, .7f, -4}, {.65f, .5f, .81f});
        s.loaded(calibration, {});
        s.selectAll();
        frame();
        key(ImGuiKey_E);
        drag(682, 463, 725, 463);
        require(s.individualOrigins && s.history.size() == 1 && s.chosen.size() == 4,
                "An editor preference survives changing documents");
        for (size_t i = 0; i < items.size(); ++i)
            require(items[i].position == calibration.entities[i].position && items[i].rotation.y == 30,
                    "The shared isometric handle rotates each probe about its own Y axis");
        io.AddMousePosEvent(160, 400);
        frame();
        capture(L"pivot.png");
        s.snap = false;
        s.setIndividualOrigins(false);
        io.ConfigFlags = flags;
    }
    void taperChecks() {
        auto& io = ImGui::GetIO();
        const auto flags = io.ConfigFlags;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        Scene source;
        source.name = "Face alignment";
        source.style = Style::Realistic;
        source.camera.view = CameraView::Isometric;
        source.camera.target = {0, 1.25f, 0};
        source.camera.span = 6.5f;
        auto& box = source.entities.emplace_back();
        box.id = 9;
        box.name = "Calibration box";
        box.position = source.camera.target;
        box.size = {3, 2.5f, 2.75f};
        box.color = {.85f, .36f, .44f};
        box.body = Body::Static;
        s.loaded(source, {});
        s.select(box.id);
        frame();
        frame();
        const auto initial = serializeScene(source);
        const auto full = s.renderer.pixels();
        const auto revision = s.revision;
        click(1250, 456);
        require(s.taperEdit.entity == box.id && s.taperEdit.draft == BoxTaper{},
                "Face taper opens below Size on the positive local Y face");
        if (!captures.empty()) {
            io.AddMousePosEvent(464, 232);
            frame();
            capture(L"taper-default.png");
        }
        click(1240, 493);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        frame();
        require(s.taperEdit.draft.face == BoxFace::NegativeZ && s.renderer.pixels() == full,
                "Changing the face at full size preserves the box image");
        auto scale = [&](const char* text) {
            modifier(ImGuiMod_Ctrl, true);
            click(1280, 530);
            modifier(ImGuiMod_Ctrl, false);
            io.AddInputCharactersUTF8(text);
            frame();
            key(ImGuiKey_Enter);
            frame();
        };
        scale("1");
        require(s.taperEdit.draft.scale == minimumBoxScale, "Face scale clamps at five percent");
        scale("140");
        require(s.taperEdit.draft.scale == 1, "Face scale stops at the original size");
        click(1170, 567);
        require(s.taperEdit.draft == BoxTaper{} && s.history.empty(), "Reset clears only the draft");
        scale("50");
        const BoxTaper half{BoxFace::PositiveY, .5f};
        auto tapered = s.renderer.pixels();
        require(s.taperEdit.draft == half && full != tapered && serializeScene(s.scene) == initial &&
                    !s.dirty && !s.liveEdit && s.revision == revision,
                "The viewport previews the new geometry without mutating the scene");
        click(1350, 493);
        io.AddMousePosEvent(682, 350);
        frame();
        frame();
        require(s.taperEdit.picking && s.taperEdit.hover == BoxFace::PositiveY &&
                    s.renderer.pixels() == tapered,
                "The visible shrunken face has a hover guide outside the scene render");
        capture(L"taper.png");
        key(ImGuiKey_Escape);
        require(!s.taperEdit.picking && s.taperEdit.draft == half && s.selection == box.id,
                "Escape stops picking without canceling the face draft");

        rigchecks::Temp tmp;
        const auto file = utf8((tmp.folder / L"authored.png").wstring());
        s.stillWidth = 192;
        s.stillHeight = 144;
        s.pendingPNG = file;
        frame();
        require(s.taperEdit.draft == half && s.renderer.pixels() == tapered,
                "A still export returns to the uncommitted preview");
        s.renderer.draw(source, 192, 144, false);
        const auto exported = loadImage(file);
        fs::remove(tmp.folder / L"authored.png");
        require(exported.rgba == s.renderer.pixels(), "PNG export uses the authored box without the draft");
        s.stillWidth = 1920;
        s.stillHeight = 1080;
        s.repaint = true;
        frame();
        click(1350, 567);
        require(!s.taperEdit.entity && s.scene.entities[0].taper == half && s.history.size() == 1 &&
                    s.dirty && s.renderer.pixels() == tapered && s.scene.entities[0].size == box.size &&
                    s.scene.entities[0].collider == box.collider && s.scene.entities[0].body == box.body,
                "Apply matches the preview in one edit with size and collider unchanged");
        const auto applied = serializeScene(s.scene);
        chord(ImGuiKey_Z);
        require(!s.dirty && s.renderer.pixels() == full && serializeScene(s.scene) == initial,
                "Undo restores the original primitive and selection");
        chord(ImGuiKey_Y);
        require(s.renderer.pixels() == tapered && serializeScene(s.scene) == applied,
                "Redo restores the authored face and its appearance");
        palette("face taper");
        require(s.taperEdit.entity == box.id && s.taperEdit.original == half,
                "The palette opens the existing face setting");
        click(1170, 567);
        require(s.renderer.pixels() == full && s.scene.entities[0].taper == half,
                "Reset previews the complete box before Apply");
        click(1260, 567);
        require(!s.taperEdit.entity && s.renderer.pixels() == tapered && s.history.size() == 1 &&
                    serializeScene(s.scene) == applied,
                "Cancel restores an authored taper without adding an edit");
        require(s.beginTaper(), "A tapered box can be edited again");
        s.taperEdit.draft = {BoxFace::NegativeX, 1};
        require(s.applyTaper() && s.scene.entities[0].taper == BoxTaper{BoxFace::NegativeX, 1} &&
                    s.history.size() == 2,
                "An explicit face choice is retained at full scale");
        s.undo(false);
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        io.AddMousePosEvent(150, 370);
        frame();
        frame();
        palette("face taper");
        s.taperEdit.draft.scale = .65f;
        s.repaint = true;
        io.AddMousePosEvent(150, 370);
        frame();
        frame();
        require(s.taperEdit.entity == box.id && s.viewWidth == 683 && s.viewHeight == 657,
                "Compact picking and preview use the native 150 percent render target");
        capture(L"taper-compact.png");
        key(ImGuiKey_Escape);
        require(!s.taperEdit.entity && s.selection == box.id && serializeScene(s.scene) == applied &&
                    s.future.size() == 1,
                "Escape closes the face preview while preserving selection and redo");
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        io.ConfigFlags = flags;
    }
    void detailChecks() {
        auto& io = ImGui::GetIO();
        const auto flags = io.ConfigFlags;
        const auto size = io.DisplaySize, scale = io.DisplayFramebufferScale;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        auto scrollInspector = [&](float steps) {
            io.AddMousePosEvent(io.DisplaySize.x - 108, 311);
            frame();
            io.AddMouseWheelEvent(0, steps);
            frame();
            frame();
            io.AddMousePosEvent(128, 330);
            frame();
        };
        Scene source;
        source.name = "Surface detail";
        source.camera.view = CameraView::Isometric;
        source.camera.target.y = 1;
        source.camera.span = 4.8f;
        source.entities.resize(2);
        auto& sphere = source.entities.front();
        sphere.id = 11;
        sphere.name = "Reference sphere";
        sphere.shape = Shape::Sphere;
        sphere.position = {-1.05f, 1, -1.05f};
        sphere.size = {2, 2, 2};
        sphere.color = {.81f, .33f, .41f};
        auto& cylinder = source.entities.back();
        cylinder.id = 12;
        cylinder.name = "Cylinder";
        cylinder.shape = Shape::Cylinder;
        cylinder.position = {1.05f, 1, 1.05f};
        cylinder.size = {1.7f, 2, 1.7f};
        cylinder.color = {.31f, .69f, .66f};
        cylinder.segments = 37;
        const auto fixed = serializeScene(source);
        s.loaded(source, {});
        s.select(cylinder.id);
        frame();
        frame();
        scrollInspector(60);
        auto mode = [&](ImGuiKey direction) {
            click(1280, 499);
            key(direction);
            key(ImGuiKey_Enter);
            io.AddMousePosEvent(128, 330);
            frame();
        };
        mode(ImGuiKey_DownArrow);
        const auto detail = s.renderer.stats().curves;
        require(s.scene.entities.back().detailPixels == 1 && s.scene.entities.back().segments == 37 &&
                    s.history.size() == 1 && detail.selectedId == cylinder.id &&
                    detail.selectedSegments >= 6 && detail.selectedSegments <= 128 &&
                    !detail.selectedClipped && !detail.selectedSaturated,
                "Automatic detail preserves the fixed count and displays the selected cylinder level");
        capture(L"detail.png");
        mode(ImGuiKey_UpArrow);
        require(serializeScene(s.scene) == fixed && s.history.size() == 2,
                "Returning to Fixed restores the exact authored 37-segment cylinder");
        s.undo(false);
        frame();
        frame();
        auto setError = [&](const char* text) {
            modifier(ImGuiMod_Ctrl, true);
            click(1280, 536);
            modifier(ImGuiMod_Ctrl, false);
            io.AddInputCharactersUTF8(text);
            frame();
            key(ImGuiKey_Enter);
            frame();
        };
        setError("0.01");
        require(s.scene.entities.back().detailPixels == .125f && s.history.size() == 2,
                "The pixel budget retains precision at the lower limit");
        setError("20");
        require(s.scene.entities.back().detailPixels == 16 && s.history.size() == 3 &&
                    s.scene.entities.back().segments == 37,
                "The upper limit edits only the pixel budget and adds one undo step");
        chord(ImGuiKey_Z);
        require(s.scene.entities.back().detailPixels == .125f && s.scene.entities.back().segments == 37,
                "Undo restores the exact lower limit and the dormant fixed count");

        // A 219-pixel radius needs 128 segments at both budgets. Only the tighter one exceeds the cap.
        Scene compact;
        compact.name = "Surface detail limit";
        compact.camera.view = CameraView::Isometric;
        compact.camera.target = {0, 1, 0};
        compact.camera.span = 3;
        compact.environment.shadows = false;
        auto& sample = compact.entities.emplace_back(sphere);
        sample.name = "Sphere";
        sample.position = compact.camera.target;
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        for (float target : {.2f, .125f}) {
            sample.detailPixels = target;
            s.loaded(compact, {});
            s.select(sample.id);
            frame();
            frame();
            const auto curves = s.renderer.stats().curves;
            require(s.viewWidth == 683 && s.viewHeight == 657 && curves.selectedId == sample.id &&
                        curves.selectedSegments == 128 && curves.selectedSaturated == (target == .125f) &&
                        !curves.selectedClipped && !s.dirty && s.history.empty(),
                    "The compact 150 percent viewport distinguishes a passing 128 from a saturated 128");
        }
        scrollInspector(60);
        scrollInspector(-3.75f);
        capture(L"detail-limit.png");
        io.DisplaySize = size;
        io.DisplayFramebufferScale = scale;
        io.ConfigFlags = flags;
        scrollInspector(60);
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
    void lightingWorkflowChecks() {
        Scene scene;
        scene.name = "Light study";
        scene.dimension = Dimension::Flat;
        scene.camera = defaultCamera(scene.dimension);
        scene.camera.position = {.4f, 1.f, -10.f};
        scene.camera.fov = 39;
        scene.environment.intensity = .28f;
        scene.environment.ambient = .14f;
        auto& receiver = scene.entities.emplace_back();
        receiver.id = 1;
        receiver.name = "Surface";
        receiver.color = {.72f, .73f, .75f};
        receiver.size = {4, 2.5f, .3f};
        const Vec3 positions[] = {{0, 2, -2}, {-2, 0, -1}, {2, -.6f, -1}, {1, 1, -3}};
        const Vec3 colors[] = {{1, .84f, .66f}, {.36f, .6f, 1}, {1, .32f, .5f}, {.65f, .5f, 1}};
        for (uint32_t i = 0; i < 4; ++i) {
            auto& lamp = scene.entities.emplace_back();
            lamp.id = i + 2;
            lamp.name = i ? "Point light " + std::to_string(i) : "Spot light";
            lamp.position = positions[i];
            lamp.rotation.x = i ? 0.f : 45.f;
            lamp.light.kind = i ? LightKind::Point : LightKind::Spot;
            lamp.light.intensity = i ? 3.f : 14.f;
            lamp.light.color = colors[i];
        }
        validate(scene);
        s.loaded(scene, {});
        s.select(2);
        frame();
        frame();
        drag(1270, 277, 1310, 277);
        require(s.scene.entities[1].light.intensity > 14 && s.history.size() == 1 && !s.liveEdit,
                "Edit spot intensity in the first set of controls");
        s.undo(false);
        frame();
        const auto pixels = s.renderer.pixels();
        const auto revision = s.revision;
        const auto document = serializeScene(s.scene);
        click(1340, 203);
        frame();
        frame();
        const auto& tile = s.lightingShot;
        require(tile.texture && tile.texture.Get() != s.renderer.view() && !tile.pending &&
                    tile.error.empty(),
                "Preview uses a separate 2.5D image while restoring the 2D working buffer");
        require(tile.stats.localLights == 4 && tile.stats.shadowFaces == 13 &&
                    tile.stats.unshadowedByBudget == 1 && tile.stats.visible == 1,
                "The preview reports one spot, three points and one skipped shadow request");
        bool submitted = false;
        for (auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& draw : list->CmdBuffer)
                submitted |= draw.ElemCount && !draw.UserCallback &&
                             draw.TexRef.GetTexID() == (ImTextureID)tile.texture.Get();
        require(submitted, "The modal submits the lighting texture to the UI renderer");
        capture(L"lighting-preview.png");
        auto texture = tile.texture;
        frame();
        require(texture.Get() == tile.texture.Get() && !s.busy() && s.renderer.pixels() == pixels &&
                    !s.renderer.stats().localLights && serializeScene(s.scene) == document,
                "An idle preview preserves the 2D camera, selected frame and document without another draw");
        key(ImGuiKey_Escape);
        frame();
        require(!tile.texture && !tile.pending && s.selection == 2 && s.revision == revision && !s.dirty &&
                    s.history.empty() && s.future.size() == 1 && serializeScene(s.scene) == document,
                "Escape closes the preview without consuming redo");
        s.undo(true);
        require(s.scene.entities[1].light.intensity > 14 && s.history.size() == 1,
                "Redo restores the intensity edit across a preview");

        scene.dimension = Dimension::Layered;
        s.loaded(scene, {});
        s.select(2);
        frame();
        frame();
        require(s.renderer.stats().localLights == 4 && s.renderer.stats().unshadowedByBudget == 1,
                "Working viewport reports the same lighting budget");
        capture(L"lighting-budget.png");
        s.setVisibility(5);
        frame();
        require(s.renderer.stats().localLights == 3 && s.renderer.stats().shadowFaces == 13 &&
                    !s.renderer.stats().unshadowedByBudget,
                "Hiding a point light frees enough faces for all remaining requests");

        auto& io = ImGui::GetIO();
        const auto display = io.DisplaySize;
        io.DisplaySize = {1422, 1140};
        s.loaded(scene, {});
        frame();
        frame();
        click(1240, 764);
        require(!s.renderer.stats().bloomPasses && s.history.empty(), "Bloom starts off");
        drag(1270, 875, 1330, 875);
        require(s.scene.environment.bloom > 0 && s.renderer.stats().bloomPasses && s.history.size() == 1,
                "Raising the bloom strength opts into the render passes");
        drag(1270, 912, 1239, 912);
        require(s.scene.environment.threshold < 1 && s.history.size() == 2,
                "The scene-linear threshold is an independent edit");
        io.AddMousePosEvent(700, 550);
        frame();
        frame();
        capture(L"bloom.png");
        s.undo(false);
        s.undo(false);
        frame();
        require(!s.dirty && !s.renderer.stats().bloomPasses &&
                    serializeScene(s.scene) == serializeScene(scene),
                "Undo turns off bloom and restores the authored threshold");
        scene.environment.bloom = .55f;
        scene.environment.threshold = .65f;
        for (auto style : {Style::Pixel16, Style::Pixel32, Style::Realistic}) {
            scene.style = style;
            scene.dimension = style == Style::Realistic ? Dimension::Flat : Dimension::Layered;
            s.loaded(scene, {});
            frame();
            frame();
            drag(1270, 875, 1330, 875);
            drag(1270, 912, 1330, 912);
            require(!s.dirty && !s.renderer.stats().bloomPasses && !s.renderer.stats().bloomBytes &&
                        s.scene.environment.bloom == .55f && s.scene.environment.threshold == .65f,
                    "2D and pixel shading bypass bloom without discarding stored settings");
        }
        click(1240, 764);
        io.DisplaySize = {904, 572};
        s.loaded(scene, {});
        s.select(1);
        frame();
        frame();
        io.AddMousePosEvent(813, 359);
        frame();
        io.AddMouseWheelEvent(0, -5);
        frame();
        frame();
        click(66, 220);
        frame();
        require(s.selection == 2, "Switch from a scrolled surface to a hidden spot light");
        capture(L"lighting-compact.png");
        drag(795, 277, 836, 277);
        require(s.scene.entities[1].light.intensity > 14 && s.history.size() == 1,
                "A compact inspector exposes intensity after selecting a light");
        s.undo(false);
        frame();
        click(819, 203);
        frame();
        frame();
        require(s.lightingShot.texture && s.lightingShot.stats.bloomPasses > 0,
                "A compact preview uses the saved bloom settings for 2.5D");
        click(452, 511);
        require(!s.lightingShot.texture && !s.dirty && s.future.size() == 1 &&
                    serializeScene(s.scene) == serializeScene(scene),
                "Back to 2D preserves a compact document and pending redo");
        io.DisplaySize = display;
        s.loaded({}, {});
    }
    void fieldChecks() {
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.style = Style::Clean;
        scene.camera = defaultCamera(scene.dimension);
        auto& receiver = scene.entities.emplace_back();
        receiver.id = 1;
        receiver.name = "Dynamic body";
        receiver.body = Body::Dynamic;
        receiver.position = {1, .65f, 0};
        s.loaded(scene, {});
        frame();
        frame();
        const auto original = s.renderer.pixels();
        click(390, 80);
        click(1360, 86);
        frame();
        require(s.workspace == 1 && s.fieldSelection == 1 && !s.selection && s.chosen.empty() &&
                    s.selectedField() && s.selectedField()->kind == FieldKind::InverseSquare &&
                    s.history.size() == 1,
                "Add a force field independently of object IDs");
        require(original == s.renderer.pixels(), "Field guides never contaminate the renderer output");
        drag(1270, 277, 1225, 277);
        require(s.selectedField()->radius < 2.5f && s.selectedField()->feather <= s.selectedField()->radius &&
                    s.history.size() == 2,
                "A radius change clamps the feather and commits once");
        s.undo(false);
        frame();
        click(1230, 524);
        click(1330, 559);
        require(!s.selectedField()->mask, "An empty field mask targets no layers");
        click(1145, 592);
        require(s.selectedField()->mask == 1, "Enable only the default body layer");
        ImGui::GetIO().AddMousePosEvent(710, 630);
        frame();
        frame();
        capture(L"fields.png");
        s.select(1);
        frame();
        click(681, 464);
        require(s.fieldSelection == 1 && s.chosen.empty(), "Pick the center of a field in Physics");
        s.duplicate();
        require(s.fieldSelection == 2 && s.scene.entities.size() == 1 &&
                    s.scene.fields[0].center.x != s.scene.fields[1].center.x,
                "Duplicating a field keeps a separate ID and position");
        s.addField(FieldKind::Directional);
        const auto active = serializeScene(s.scene);
        require(serializeScene(parseScene(active)) == active, "Round trip all field controls");
        auto& io = ImGui::GetIO();
        auto previous = io.DisplaySize;
        io.DisplaySize = {904, 572};
        frame();
        frame();
        capture(L"fields-compact.png");
        s.clearFields();
        require(s.scene.fields.empty() && !s.fieldSelection, "Clear all fields");
        s.undo(false);
        require(serializeScene(s.scene) == active, "One undo restores all cleared fields");
        io.DisplaySize = previous;
        scene.dimension = Dimension::Space;
        auto& source = scene.fields.emplace_back();
        source.id = 7;
        source.kind = FieldKind::Directional;
        source.direction = {0, 0, 1};
        source.enabled = false;
        s.loaded(scene, {});
        s.changeDimension(Dimension::Layered);
        require(!s.error.empty() && !s.dirty && s.history.empty() &&
                    serializeScene(scene) == serializeScene(s.scene),
                "Reject a planar transition even for a disabled axial source");
        s.error.clear();
        source.enabled = true;
        source.center = {.25f, -.125f, 1.2345678f};
        source.direction = {.5f, -1, -4.567891f};
        s.loaded(scene, {});
        s.selectField(source.id);
        for (auto mode : {Dimension::Flat, Dimension::Layered}) {
            s.changeDimension(mode);
            const auto before = *s.selectedField();
            const auto priorEdits = s.history.size();
            frame();
            frame();
            // The rightmost part of both rows edits Y in planar modes and Z in 3D.
            drag(1360, 376, 1384, 376);
            drag(1360, 438, 1384, 438);
            const auto edited = *s.selectedField();
            require(edited.center.y > before.center.y && edited.direction.y > before.direction.y &&
                        edited.center.z == before.center.z && edited.direction.z == before.direction.z &&
                        s.history.size() == priorEdits + 2 && !s.liveEdit,
                    "Planar center and direction edit Y while keeping the full stored Z values");
            s.changeDimension(Dimension::Space);
            frame();
            frame();
            require(*s.selectedField() == edited, "Returning to 3D restores both retained coordinates");
            drag(1342, 438, 1366, 438);
            require(s.selectedField()->direction.z > edited.direction.z &&
                        s.selectedField()->direction.y == edited.direction.y,
                    "The third component becomes editable again in 3D");
            s.undo(false);
            require(*s.selectedField() == edited, "Undo restores the exact 3D field vector");
        }
        for (auto mode : {Dimension::Flat, Dimension::Layered}) {
            Scene guide;
            guide.dimension = mode;
            guide.camera = defaultCamera(mode);
            guide.camera.position.z += 97.5f;
            guide.camera.target.z += 97.5f;
            if (mode == Dimension::Layered)
                guide.camera.position.x = 2.1f;
            auto& field = guide.fields.emplace_back();
            field.id = 42;
            field.kind = FieldKind::Directional;
            field.radius = 2.5f;
            field.center.z = mode == Dimension::Flat ? -250000.f : 250000.f;
            s.loaded(guide, {});
            s.switchWorkspace(1);
            frame();
            frame();
            click(681, 464);
            require(s.selectedField() && *s.selectedField() == field && s.history.empty(),
                    "The planar guide remains selectable with a 3D center behind or beyond the camera");
            drag(681, 464, 727, 409, true);
            require(*s.selectedField() == field && !s.dirty && s.history.empty(),
                    "Escape restores a planar field drag without an undo step");
            drag(681, 464, 727, 409);
            const auto moved = s.selectedField()->center;
            require(moved.x > 0 && moved.y > 0 && moved.z == field.center.z && s.history.size() == 1,
                    "A planar drag moves only X and Y with one undo step");
            s.select(0);
            frame();
            click(727, 409);
            require(s.fieldSelection == field.id, "The pointer and moved guide agree after projection");
            key(ImGuiKey_F);
            const auto target = s.scene.camera.target;
            require(std::abs(target.x - moved.x) < 1e-5f && std::abs(target.y - moved.y) < 1e-5f &&
                        target.z == guide.camera.target.z && s.selectedField()->center == moved,
                    "Framing centers the planar guide at the camera target depth");
            s.select(0);
            frame();
            click(681, 464);
            require(s.fieldSelection == field.id, "The framed guide is pickable at viewport center");
            s.undo(false);
            s.undo(false);
            require(!s.dirty && serializeScene(s.scene) == serializeScene(guide),
                    "Undo restores the original planar camera and field");
            s.changeDimension(Dimension::Space);
            s.focus();
            require(s.scene.camera.target == field.center,
                    "Framing in 3D uses the original stored source depth");
        }
        scene.fields.clear();
        for (uint32_t i = 0; i < maxFields; ++i)
            scene.fields.emplace_back().id = i + 1;
        s.loaded(scene, {});
        s.addField(FieldKind::Vortex);
        require(!s.error.empty() && s.scene.fields.size() == maxFields && !s.dirty,
                "Respect the field count limit");
        s.error.clear();
        s.loaded({}, {});
    }
    void environmentChecks() {
        auto root = fs::current_path() / (L"editor-hdr-" + std::to_wstring(GetCurrentProcessId()));
        require(fs::create_directory(root), "Fresh environment test folder");
        auto source = root / L"North light Ω.hdr", other = root / L"Second.hdr";
        auto broken = root / L"Truncated.hdr", project = root / L"Environment.meridian";
        constexpr char pixels[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n"
                                  "\x74\xA8\xD3\x80\x80\xC0\xFE\x80\xFA\xC4\x91\x81\x67\x95\xE7\x80"
                                  "\x80\x84\xAC\x7E\xA7\x7A\x74\x7E\xBA\x77\x46\x7F\x76\x71\xAD\x7E";
        publish(source, pixels, sizeof(pixels) - 1);
        publish(other, pixels, sizeof(pixels) - 1);
        publish(broken, pixels, sizeof(pixels) - 2);
        auto file = utf8(source.wstring());
        Scene world;
        world.environment.skyGain = 1.25f;
        world.environment.skyYaw = -75;
        s.loaded(world, {});
        s.setSky({});
        require(!s.dirty && s.history.empty(), "Clearing an empty environment leaves no edit");
        s.setSky(file);
        require(s.error.empty() && s.dirty && s.scene.environment.sky == file && s.history.size() == 1,
                "Link one validated Radiance panorama");
        s.path = utf8(project.wstring());
        s.save(false);
        require(!s.dirty && referencesAsset(loadScene(s.path), file),
                "Save and resolve the Unicode environment path");
        ImGui::GetIO().DisplaySize = {1422, 1100};
        frame();
        frame();
        click(1240, 800);
        require(s.viewportError.empty(), "A linked environment leaves a working viewport");
        capture(L"environment.png");
        click(1141, 974);
        require(!s.scene.environment.showSky && s.dirty && s.history.size() == 2,
                "Hide the panorama with one undo step");
        s.undo(false);
        frame();
        const auto original = s.renderer.pixels();
        constexpr char revised[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n"
                                   "\x70\xD0\x50\x80\x70\xD0\x50\x80";
        publish(source, revised, sizeof(revised) - 1, true);
        s.setSky(file);
        require(!s.dirty && s.repaint && s.future.size() == 1 && s.scene.environment.showSky,
                "Refreshing the same file redraws without invalidating redo");
        frame();
        require(s.renderer.warning().empty() && s.viewportError.empty() && s.renderer.pixels() != original,
                "A same-path HDR replacement invalidates the cached lighting and sky");
        s.setSky(utf8(broken.wstring()));
        require(!s.error.empty() && !s.dirty && s.future.size() == 1 && s.scene.environment.sky == file,
                "A truncated replacement preserves the current environment and history");
        s.error.clear();
        s.setSky(utf8(other.wstring()));
        require(s.error.empty() && s.dirty && s.history.size() == 2 && s.future.empty() &&
                    s.scene.environment.sky == utf8(other.wstring()),
                "Replace a linked environment with one edit");
        s.undo(false);
        require(!s.dirty && s.scene.environment.sky == file, "Restore the saved environment after replacing");
        s.setSky({});
        require(s.dirty && s.scene.environment.sky.empty() && s.scene.environment.skyGain == 1.25f &&
                    s.scene.environment.skyYaw == -75 && fs::exists(source),
                "Clearing the link preserves lighting controls and the source file");
        s.undo(false);
        require(!s.dirty && s.scene.environment.sky == file, "Undo clearing restores the saved link");
        s.loaded({}, {});
        for (const auto& path : {source, other, broken, project, root})
            fs::remove(path);
    }
    void modelImportChecks() {
        rigchecks::Temp tmp;
        Scene world;
        world.dimension = Dimension::Flat;
        world.camera = defaultCamera(world.dimension);
        world.style = Style::Clean;
        world.entities.emplace_back().id = 1;
        s.loaded(world, {});
        frame();
        const auto before = serializeScene(s.scene);
        const auto source = tmp.write(rigchecks::skin(false));
        const auto file = localFile(source);
        s.import(source);
        require(s.error.empty() && s.scene.entities.size() == 2 && s.selection == s.scene.entities[1].id &&
                    s.scene.camera.span != world.camera.span && s.history.size() == 1 &&
                    s.status == "Asset imported",
                "Adding and framing a GLB creates one undo step");
        require(s.rigPath == source && s.rigLabels.size() == 4 &&
                    s.rigLabels.front().text.starts_with("Child"),
                "The first inspector selection already has the decoded clip labels");
        const auto accepted = serializeScene(s.scene);
        const auto selected = s.selection;
        const auto labels = s.rigLabels;
        // The first draw and inspector must both succeed without rereading the GLB.
        require(fs::remove(file), "Remove the temporary model before the first draw");
        frame();
        const auto stats = s.renderer.stats();
        require(s.viewportError.empty() && s.renderer.warning().empty() && stats.visible == 2 &&
                    !stats.assetLoads && stats.rigBytes && s.rigLabels == labels,
                "The imported model and preexisting geometry share the warm cache");
        constexpr char invalid[] = "invalid";
        publish(file, invalid, sizeof(invalid) - 1);
        s.import(source);
        require(!s.error.empty() && s.selection == selected && s.rigLabels == labels &&
                    s.history.size() == 1 && serializeScene(s.scene) == accepted,
                "A failed GLB replacement preserves the camera, selection and inspector");
        s.error.clear();
        s.repaint = true;
        frame();
        require(s.renderer.warning().empty() && !s.renderer.stats().assetLoads && s.renderer.stats().rigBytes,
                "A failed replacement retains the previously uploaded model");
        s.undo(false);
        frame();
        require(!s.dirty && s.history.empty() && serializeScene(s.scene) == before,
                "One undo restores the scene and camera before import");
        s.undo(true);
        frame();
        require(s.dirty && serializeScene(s.scene) == accepted && !s.renderer.stats().assetLoads,
                "Redo restores the GLB and camera together");
        require(fs::remove(file), "Remove the malformed test file");
        rigchecks::hierarchy().save(file);
        s.import(source);
        require(s.error.empty() && s.rigLabels.size() == 8 && s.rigLabels.front().text.starts_with("Slide") &&
                    s.history.size() == 2,
                "A valid same-path reimport replaces the clip labels");
        frame();
        require(!s.renderer.stats().assetLoads && s.renderer.warning().empty(),
                "A valid same-path reimport is ready on the first draw");
        auto mixed = rigchecks::hierarchy();
        mixed.doc["extensionsUsed"] = {"KHR_animation_pointer", "KHR_materials_anisotropy"};
        mixed.doc["materials"] =
            rigchecks::Json::array({{{"pbrMetallicRoughness", {{"metallicFactor", .25}}}}});
        mixed.prim()["material"] = 0;
        mixed.track("", 0, "weights", {0, 1}, {.25f, .5f}, "LINEAR", 0);
        mixed.doc["animations"][0]["channels"].back()["target"] = {
            {"path", "pointer"},
            {"extensions",
             {{"KHR_animation_pointer", {{"pointer", "/materials/0/pbrMetallicRoughness/metallicFactor"}}}}}};
        require(fs::remove(file), "Release the imported file before replacing its contents");
        mixed.save(file);
        s.import(source);
        frame();
        require(
            s.error.empty() && s.status.find("Skipped 1 animation channel") != std::string::npos &&
                s.status.find("KHR_animation_pointer and 1 more") != std::string::npos &&
                s.rigLabels.size() == 8 && s.history.size() == 3,
            "An optional material channel warns without suppressing usable motion or adding an undo step");
        s.loaded({}, {});
    }
    void colorClipChecks() {
        struct Fixture {
            rigchecks::Temp tmp;
            fs::path file = tmp.folder / L"Octahedron.glb";
            ~Fixture() {
                std::error_code ec;
                fs::remove(file, ec);
            }
        } fixture;
        // Eight independent triangles give flat normals and a clean color reference.
        rigchecks::Builder mesh(false);
        constexpr Vec3 ring[] = {{1, 0, 0}, {0, 0, -1}, {-1, 0, 0}, {0, 0, 1}};
        rigchecks::Floats vertices;
        for (int i = 0; i < 4; ++i) {
            const auto a = ring[i], b = ring[(i + 1) % 4];
            vertices.insert(vertices.end(),
                            {0, 1, 0, a.x, 0, a.z, b.x, 0, b.z, 0, -1, 0, b.x, 0, b.z, a.x, 0, a.z});
        }
        const auto pos = mesh.floats(vertices, 3);
        mesh.doc["accessors"][pos]["min"] = {-1, -1, -1};
        mesh.doc["accessors"][pos]["max"] = {1, 1, 1};
        mesh.prim()["attributes"]["POSITION"] = pos;
        mesh.prim()["material"] = 0;
        mesh.doc["materials"][0]["pbrMetallicRoughness"] = {
            {"baseColorFactor", {1, 1, 1, 1}}, {"metallicFactor", 0}, {"roughnessFactor", .65}};
        mesh.doc["extensionsUsed"] = {"KHR_animation_pointer"};
        const auto ticks = mesh.floats({0, 1, 2}, 1);
        mesh.doc["accessors"][ticks]["min"] = {0};
        mesh.doc["accessors"][ticks]["max"] = {2};
        const auto colors = mesh.floats({.03f, .58f, .52f, 1, .78f, .055f, .16f, 1, .03f, .58f, .52f, 1}, 4);
        auto& clip = mesh.doc["animations"][0];
        clip["name"] = "Tint";
        clip["samplers"][0] = {{"input", ticks}, {"output", colors}, {"interpolation", "LINEAR"}};
        auto& channel = clip["channels"][0];
        channel["sampler"] = 0;
        channel["target"]["path"] = "pointer";
        channel["target"]["extensions"]["KHR_animation_pointer"]["pointer"] =
            "/materials/0/pbrMetallicRoughness/baseColorFactor";
        mesh.track("Turn", 0, "rotation", {0, 1}, {0, 0, 0, 1, 0, .70710678f, 0, .70710678f});
        mesh.save(fixture.file);
        const auto file = utf8(fixture.file.wstring());
        auto& io = ImGui::GetIO();
        const auto previousSize = io.DisplaySize;
        const auto previousDensity = io.DisplayFramebufferScale;
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        Scene source;
        source.name = "Animated surface";
        source.camera.view = CameraView::Isometric;
        source.camera.target = {0, 1, 0};
        source.camera.span = 3.6f;
        source.materials.emplace_back().id = 17;
        source.materials.front().name = "Porcelain";
        s.loaded(source, {});
        s.import(file);
        require(s.error.empty() && s.rigPath == file && s.rigLabels.size() == 2 &&
                    s.rigLabels[0].text == "Tint  (2.00 s)" && s.rigLabels[0].colorChannels == 1 &&
                    s.rigLabels[1].colorChannels == 0,
                "Import associates base color tracks only with their own clip");
        const auto labels = s.rigLabels;
        auto& probe = s.scene.entities.front();
        probe.rotation.y = 20;
        probe.animation.clip = 0;
        s.scene.camera = source.camera;
        s.commit("Animation clip changed");
        require(fs::remove(fixture.file), "Release the color fixture before the first draw");
        frame();
        const auto start = s.renderer.pixels();
        require(s.rigLabels == labels && !s.renderer.stats().assetLoads && s.renderer.warning().empty(),
                "The first color inspector uses the imported metadata and resident model");
        probe.animation.offset = 1;
        s.commit("Clip offset changed");
        auto inspect = [&](float steps) {
            frame();
            io.AddMousePosEvent(io.DisplaySize.x - 100, 320);
            frame();
            io.AddMouseWheelEvent(0, 60);
            frame();
            frame();
            io.AddMouseWheelEvent(0, -steps);
            frame();
            frame();
            io.AddMousePosEvent(140, 385);
            frame();
        };
        inspect(5);
        const auto animated = s.renderer.pixels();
        require(animated != start && s.rigLabels == labels && s.viewportError.empty(),
                "The active color clip changes the visible octahedron");
        capture(L"color-clip.png");
        probe.material = 17;
        s.commit("Shared material assigned");
        frame();
        const auto replacement = s.renderer.pixels();
        require(replacement != animated, "Assigning a shared material replaces the animated base color");
        probe.animation.offset = 0;
        s.commit("Clip offset changed");
        frame();
        require(s.renderer.pixels() == replacement && s.rigLabels == labels,
                "A shared surface masks changing color keys without dropping clip metadata");
        io.DisplaySize = {904, 572};
        io.DisplayFramebufferScale = {1.5f, 1.5f};
        inspect(7.5f);
        capture(L"color-override.png");
        io.DisplaySize = previousSize;
        io.DisplayFramebufferScale = previousDensity;
        constexpr char broken[] = "Invalid replacement";
        publish(fixture.file, broken, sizeof(broken) - 1);
        s.import(file);
        require(!s.error.empty() && s.rigLabels == labels, "A rejected replacement retains color metadata");
        s.error.clear();
        palette("reload linked visuals");
        require(s.rigLabels.empty() && s.scene.entities.front().animation.clip == 0,
                "A failed explicit reload removes stale color labels and keeps the missing clip removable");
        require(fs::remove(fixture.file), "Release the rejected replacement");
        mesh.save(fixture.file);
        palette("reload linked visuals");
        require(s.rigLabels == labels && s.renderer.warning().empty(),
                "Reload restores clip names and color counts together");
        require(fs::remove(fixture.file), "Replace the same path with a motion-only fixture");
        rigchecks::hierarchy().save(fixture.file);
        s.import(file);
        require(s.error.empty() && s.rigLabels.size() == 8 &&
                    std::all_of(s.rigLabels.begin(), s.rigLabels.end(),
                                [](const auto& item) { return item.colorChannels == 0; }),
                "A same-path reimport drops all previous color indicators");
        s.loaded({}, {});
    }
    void animatedPreviewChecks() {
        rigchecks::Temp tmp;
        Scene scene;
        scene.style = Style::Clean;
        scene.dimension = Dimension::Flat;
        scene.camera = defaultCamera(scene.dimension);
        scene.camera.span = 8;
        scene.duration = 1;
        auto& model = scene.entities.emplace_back();
        model.id = 103;
        model.shape = Shape::Model;
        model.path = tmp.write(rigchecks::skin(false));
        model.size = {2, 2, .001f};
        model.animation = {0, 1, 0, false};
        s.loaded(scene, {});
        s.switchWorkspace(2);
        s.seek(0);
        frame();
        const auto rest = s.renderer.pixels();
        require(s.viewportError.empty() && s.renderer.warning().empty() && !rest.empty() &&
                    s.motion.sampleTime == 0 && s.renderer.stats().posesEvaluated == 1,
                "The sequence evaluates the imported two-joint clip at rest");
        s.seek(1);
        frame();
        const auto raised = s.renderer.pixels();
        require(s.motion.sampleTime == 1 && rest != raised && s.scene.sampleTime == 0 && !s.dirty,
                "Scrubbing deforms the animated mesh without changing the document");
        capture(L"sequence.png");
        s.stillWidth = s.viewWidth;
        s.stillHeight = s.viewHeight;
        auto still = tmp.folder / L"pose.png";
        s.pendingPNG = utf8(still.wstring());
        frame();
        require(loadImage(utf8(still.wstring())).rgba == raised,
                "PNG export matches the clean animated viewport at the playhead");
        fs::remove(still);
        s.toggleMovie();
        require(s.playing && s.time == 0 && s.motion.sampleTime == 0,
                "Play at the endpoint rewinds the imported clip");
        frame();
        frame();
        require(s.time > 0 && s.time < 1 && s.motion.sampleTime == s.time && s.scene.sampleTime == 0,
                "The animated mesh and preview use the same playback clock");
        s.toggleMovie();
        s.seek(0);
        frame();
        require(!s.playing && !s.dirty && s.history.empty() && s.renderer.pixels() == rest,
                "Stop and scrub back to the original pose without an undo entry");
        s.loaded({}, {});
    }
    void spriteChecks() {
        rigchecks::Temp tmp;
        auto& io = ImGui::GetIO();
        const auto size = io.DisplaySize;
        io.DisplaySize = {1422, 853};
        const auto sheet = tmp.folder / L"Calibration Ω.png", out = tmp.folder / L"clip.meridian",
                   still = tmp.folder / L"frame.png";
        const auto path = utf8(sheet.wstring());
        // Eight distinct calibration cells with an asymmetric registration mark.
        Image image{256, 128, std::vector<uint8_t>(256 * 128 * 4, 255)};
        constexpr int tones[]{0xb2596f, 0xeda364, 0x8abda0, 0x537e9a, 0xcc778a, 0xb290d3, 0xdabe72, 0x518f88};
        for (int y = 0; y < image.height; ++y)
            for (int x = 0; x < image.width; ++x) {
                const int cell = x / 64 + 4 * (y / 64);
                int u = x % 64, v = y % 64;
                const int r = (u - 31) * (u - 31) + (v - 31) * (v - 31);
                const int color = (r >= 425 && r < 529) || (u >= 13 && u < 19 && v >= 12 && v < 18) ? 0xfff5e4
                                  : u < 2 || v < 2 || u > 61 || v > 61 || r < 20 * (cell + 1) ? 0x302536
                                                                                              : tones[cell];
                for (int k = 0; k < 3; ++k)
                    image.rgba[4 * (y * image.width + x) + k] = uint8_t(color >> (16 - 8 * k));
            }
        savePNG(image, path);
        Scene scene;
        scene.dimension = Dimension::Flat;
        scene.style = Style::Clean;
        scene.camera = defaultCamera(scene.dimension);
        scene.duration = 2;
        s.loaded(scene, {});
        s.import(path);
        frame();
        frame();
        const auto id = s.selection;
        const auto revision = s.revision;
        int w, h;
        auto* tex = s.renderer.spriteView(path, w, h);
        require(id && tex && w == 256 && h == 128, "Imported image is resident as a sprite sheet");
        click(1190, 307);
        frame();
        require(s.spriteEdit.create && s.spriteEdit.entity == id && s.spriteAtlas.Get() == tex,
                "New clip uses a retained view of the resident texture");
        auto type = [&](float x, float y, const char* value) {
            modifier(ImGuiMod_Ctrl, true);
            click(x, y);
            modifier(ImGuiMod_Ctrl, false);
            io.AddInputCharactersUTF8(value);
            frame();
            key(ImGuiKey_Enter);
        };
        click(970, 181);
        chord(ImGuiKey_A);
        io.AddInputCharactersUTF8("Registration Δ");
        frame();
        key(ImGuiKey_Enter);
        type(970, 218, "4");
        type(970, 255, "2");
        type(970, 292, "100");
        auto& draft = s.spriteEdit.clip;
        require(draft.name == "Registration Δ" && draft.columns == 4 && draft.rows == 2 && draft.fps == 100 &&
                    draft.frames.empty() && SpriteTimeline(draft).frameCount() == 8,
                "Named draft uses the full grid until a custom step is added");
        click(378, 302);
        type(970, 399, "29");
        click(800, 436);
        click(685, 403);
        type(970, 399, "13");
        click(800, 436);
        click(482, 302);
        click(800, 436);
        const std::vector<SpriteFrame> expected{{0, 29}, {7, 13}, {1, 1}};
        require(draft.frames == expected && s.revision == revision && s.scene.spriteClips.empty(),
                "Grid picking, custom order and individual holds stay inside the draft");
        click(890, 436);
        require(draft.frames[1].cell == 1 && draft.frames[2].ticks == 13, "Earlier moves the whole frame");
        click(977, 436);
        require(draft.frames == expected, "Later restores the selected frame");
        click(495, 617);
        require(s.spriteEdit.playing && s.busy() && s.revision == revision,
                "Live preview leaves the scene alone");
        click(495, 617);
        io.AddMousePosEvent(730, 694);
        frame();
        require(!s.spriteEdit.playing && !s.busy(), "Stopping the draft restores idle rendering");
        capture(L"sprites.png");
        click(1038, 701);
        require(s.scene.spriteClips.size() == 1 && s.scene.spriteClips.front().frames == expected &&
                    s.scene.entities.front().spriteClip == 1 && s.history.size() == 2,
                "Apply creates and binds the clip as one undoable edit");
        s.undo(false);
        require(s.scene.spriteClips.empty() && !s.scene.entities.front().spriteClip && s.revision == revision,
                "Undo restores the full sheet and drops the new clip");
        s.undo(true);
        frame();
        click(1330, 480);
        require(s.scene.entities.front().size.x == s.scene.entities.front().size.y,
                "Fit cell uses per-cell aspect without silently resizing on assignment");
        s.path = utf8(out.wstring());
        s.save(false);
        const Scene saved = loadScene(s.path);
        require(!s.dirty && saved.spriteClips == s.scene.spriteClips &&
                    saved.entities.front().spriteClip == 1,
                "Sprite name, holds and attachment survive native save");
        io.DisplaySize = {904, 572};
        io.AddMousePosEvent(378, 56);
        frame();
        frame();
        capture(L"sprites-compact.png");
        s.beginSpriteEdit(s.scene.entities.front(), false);
        frame();
        frame();
        require(s.spriteAtlas.Get() == tex, "Compact draft reuses the same GPU texture");
        capture(L"sheet-compact.png");
        click(767, 533);
        require(!s.spriteEdit.entity && !s.dirty,
                "Compact footer applies an unchanged draft without an edit");
        io.DisplaySize = {1422, 853};
        frame();
        const auto before = s.revision;
        auto& obj = s.scene.entities.front();
        s.beginSpriteEdit(obj, false);
        for (auto bad : {SpriteFrame{8, 1}, SpriteFrame{-1, 1}, SpriteFrame{0, 0}, SpriteFrame{0, 1000001}}) {
            s.spriteEdit.clip.frames = {bad};
            require(!s.applySpriteEdit() && !s.spriteEdit.error.empty() && s.revision == before && !s.dirty,
                    "Reject invalid holds and out-of-grid cells atomically");
        }
        s.spriteEdit.clip = saved.spriteClips.front();
        s.spriteEdit.clip.name.clear();
        require(!s.applySpriteEdit() && !s.dirty, "Reject unnamed clips");
        s.spriteEdit.clip = saved.spriteClips.front();
        require(s.applySpriteEdit() && !s.dirty && !s.assignSpriteClip(obj, 99),
                "Unchanged clips and missing bindings preserve the saved revision");
        s.duplicate();
        auto& copy = s.scene.entities.back();
        require(copy.spriteClip == 1 && !s.deleteSpriteClip(copy) && s.scene.spriteClips.size() == 1,
                "A clip cannot be deleted while another sprite relies on it");
        require(s.assignSpriteClip(copy, 0) && s.deleteSpriteClip(s.scene.entities.front()) &&
                    s.scene.spriteClips.empty() && !s.scene.entities.front().spriteClip,
                "Detaching another sprite permits atomic deletion");
        s.undo(false);
        require(s.scene.spriteClips == saved.spriteClips && s.scene.entities.front().spriteClip == 1 &&
                    !s.scene.entities.back().spriteClip,
                "Undo restores exactly the affected binding");
        s.undo(false);
        s.undo(false);
        s.select(id);
        require(!s.dirty && s.jumpSpriteFrame(id, 1) && s.workspace == 2 && s.time == 29. / 100 &&
                    s.motion.sampleTime == s.time && s.scene.sampleTime == 0,
                "A frame jump retains a boundary that rounds down in single precision");
        frame();
        frame();
        const auto atBoundary = s.renderer.pixels();
        capture(L"sprite-sequence.png");
        s.stillWidth = s.viewWidth;
        s.stillHeight = s.viewHeight;
        s.pendingPNG = utf8(still.wstring());
        frame();
        require(loadImage(utf8(still.wstring())).rgba == atBoundary,
                "Clean sprite still uses the chosen frame");
        s.seek(std::nextafter(29. / 100, 0.));
        frame();
        require(s.renderer.pixels() != atBoundary && !s.dirty,
                "The preceding representable time still shows the previous hold");
        s.seek(.90);
        require(s.jumpSpriteFrame(id, 1) && s.time == 115. / 100,
                "Frame jumps preserve the current repetition in a looped clip");
        s.seek(128. / 100);
        frame();
        click(1334, 603);
        require(s.time == 129. / 100, "Next wraps into the next repetition at the exact tick");
        click(1182, 603);
        require(s.time == 128. / 100, "Previous restores the last frame of the prior repetition");
        s.switchWorkspace(0);
        s.scene.entities.front().animation = {-1, -1, 1, false};
        s.commit();
        require(s.jumpSpriteFrame(id, 1) && s.time == 71. / 100,
                "A reversed clip jumps to the exact boundary");
        s.switchWorkspace(0);
        s.scene.entities.front().animation.speed = 0;
        s.commit();
        require(!s.jumpSpriteFrame(id, 1) && s.workspace == 0 && !s.jumpSpriteFrame(id, 3),
                "Unreachable frames leave the active workspace unchanged");
        auto solid = s.scene.entities.front();
        solid.shape = Shape::Box;
        solid.flipX = solid.flipY = true;
        s.add(solid);
        const auto& added = s.scene.entities.back();
        require(!added.spriteClip && !added.flipX && !added.flipY, "Shape changes cannot leak sprite state");
        validateSprites(s.scene);
        spriteGridChecks(saved, tmp.folder);
        spriteStorageChecks(saved);
        s.loaded({}, {});
        io.DisplaySize = size;
        fs::remove(still);
        fs::remove(out);
        fs::remove(sheet);
    }
    void spriteGridChecks(Scene scene, const fs::path& folder) {
        // The base sheets fit both grids. Only the linked map on the hidden
        // partner conflicts with the four-column layout.
        const auto map = folder / L"Map Δ.png";
        const auto path = utf8(map.wstring());
        savePNG({10, 8, std::vector<uint8_t>(10 * 8 * 4, 255)}, path);
        scene.spriteClips = {{1, "Shared", 2, 2, 12}, {9, "Wider grid", 4, 2, 12}};
        auto partner = scene.entities.front();
        partner.id = 17;
        partner.enabled = false;
        partner.material = 3;
        scene.entities.push_back(partner);
        auto& material = scene.materials.emplace_back();
        material.id = 3;
        material.name = "Registration";
        int w, h;
        for (auto channel : {&SurfaceMaterial::albedo, &SurfaceMaterial::normal, &SurfaceMaterial::orm,
                             &SurfaceMaterial::emissive}) {
            material.*channel = path;
            s.loaded(scene, {});
            auto& linked = s.scene.entities.back();
            require(!s.assignSpriteClip(linked, 9) && linked.spriteClip == 1 && !s.dirty &&
                        s.history.empty() && !s.renderer.spriteView(path, w, h) &&
                        !s.renderer.spriteView(linked.path, w, h),
                    "Cold image and material dimensions are checked without uploading textures");
            s.beginSpriteEdit(s.scene.entities.front(), false);
            s.spriteEdit.clip.columns = 4;
            require(!s.applySpriteEdit() && s.spriteEdit.error.find("#17") != std::string::npos &&
                        s.scene.spriteClips == scene.spriteClips && !s.dirty && s.history.empty() &&
                        !s.renderer.spriteView(path, w, h),
                    "A hidden partner's material map vetoes an incompatible shared layout atomically");
            (material.*channel).clear();
        }
        spriteMaterialChecks(scene, path);
        auto& offline = scene.entities.back();
        offline.material = 0;
        offline.path += ".missing";
        s.loaded(scene, {});
        s.beginSpriteEdit(s.scene.entities.front(), false);
        s.spriteEdit.clip.columns = 4;
        require(!s.applySpriteEdit() && s.spriteEdit.error.find("#17") != std::string::npos && !s.dirty,
                "An unavailable shared sheet cannot silently approve an unverified grid");
        s.spriteEdit.clip.columns = 2;
        s.spriteEdit.clip.name = "Retimed";
        s.spriteEdit.clip.fps = 25;
        require(s.applySpriteEdit() && s.scene.spriteClips.front().fps == 25 && s.history.size() == 1,
                "Existing clip timing and name remain editable with an offline partner");
        auto& missing = s.scene.entities.back();
        require(s.assignSpriteClip(missing, 0) && !s.assignSpriteClip(missing, 1) && !missing.spriteClip &&
                    s.history.size() == 2,
                "A missing sprite can detach without acquiring another unverified grid");
        s.beginSpriteEdit(missing, true);
        s.spriteEdit.clip.columns = 2;
        require(!s.applySpriteEdit() && !s.spriteEdit.error.empty() && !missing.spriteClip &&
                    s.scene.spriteClips.size() == 2 && s.history.size() == 2,
                "A failed new binding leaves both the clip library and history intact");
        s.loaded({}, {});
        fs::remove(map);
    }
    void spriteMaterialChecks(Scene scene, const std::string& fallback) {
        scene.entities.resize(1);
        auto& target = scene.entities.front();
        auto& surface = scene.materials.front();
        surface.albedo = target.path; // 256 × 128, four columns by two rows.
        surface.unlit = true;
        target.path = fallback; // 10 × 8, only used if the override is removed.
        target.material = surface.id;
        target.size = {4, 2, .05f};
        s.loaded(scene, {});
        s.select(target.id);
        require(s.assignSpriteClip(s.scene.entities.front(), 9),
                "An unused base image's dimensions do not veto a compatible color map");
        frame();
        frame();
        int w, h;
        auto* colorMap = s.renderer.spriteView(surface.albedo, w, h);
        require(colorMap && w == 256 && h == 128 && s.renderer.warning().empty(),
                "The active material color map exposes its resident image without a sprite upload");
        click(1330, 480);
        require(s.scene.entities.front().size.x == 2 && s.scene.entities.front().size.y == 2,
                "Fit cell follows the active color map aspect instead of the original sheet");
        click(1336, 307);
        frame();
        require(s.spriteAtlas.Get() == colorMap && s.spriteEdit.width == 256 && s.spriteEdit.height == 128,
                "The sheet and thumbnail reuse the displayed material image");
        s.spriteEdit.clip.columns = 8;
        click(1038, 701);
        require(s.scene.spriteClips[1].columns == 8 && !s.spriteEdit.entity && s.renderer.warning().empty(),
                "A valid edited grid ignores the fallback width after assignment");
        surface.albedo = fallback;
        s.loaded(scene, {});
        require(!s.assignSpriteClip(s.scene.entities.front(), 9) && s.history.empty(),
                "One path reused for fallback and active color map is validated in the active role");
        surface.albedo.clear();
        surface.normal = scene.entities.front().path;
        s.loaded(scene, {});
        s.select(target.id);
        frame();
        frame();
        click(1330, 480);
        require(!s.dirty && s.scene.entities.front().size.x == 4,
                "Fit cell cannot use an inactive image on a material with no color map");
        click(1336, 307);
        frame();
        require(s.spriteEdit.entity == target.id && !s.spriteAtlas && s.spriteEdit.imageError.empty(),
                "A material without albedo shows a wire grid without a missing-file error");
        s.spriteEdit.clip.columns = 4;
        click(1038, 701);
        require(!s.spriteEdit.error.empty() && !s.dirty, "The wire fallback still checks every active map");
        key(ImGuiKey_Escape);
        surface.normal.clear();
        surface.albedo = fallback;
        target.path += ".missing";
        s.loaded(scene, {});
        require(s.assignSpriteClip(s.scene.entities.front(), 0), "Detach a broken fallback");
        require(!s.assignSpriteClip(s.scene.entities.front(), 1) && !s.scene.entities.front().spriteClip,
                "Material overrides do not hide a missing base file on assignment");
    }
    void spriteStorageChecks(Scene scene) {
        const auto id = scene.entities.front().id;
        const auto path = scene.entities.front().path;
        scene.entities.front().position.x = 10000;
        s.loaded(scene, {});
        s.select(id);
        frame();
        frame();
        int w, h;
        require(!s.renderer.spriteView(path, w, h) && s.renderer.stats().visible == 0,
                "The offscreen sheet starts cold and outside the viewport");
        const auto pixels = s.renderer.pixels();
        const auto original = serializeScene(s.scene);
        s.beginSpriteEdit(s.scene.entities.front(), false);
        frame();
        frame();
        const auto& draft = s.spriteEdit;
        auto* tex = s.renderer.spriteView(path, w, h);
        require(tex && w == 256 && h == 128 && draft.texture.Get() == tex && s.spriteAtlas.Get() == tex &&
                    s.renderer.pixels() == pixels && serializeScene(s.scene) == original && !s.dirty,
                "Opening an offscreen sheet prepares one GPU view without moving the camera");
        s.renderer.clearAssets();
        frame();
        frame();
        require(!s.renderer.spriteView(path, w, h) && s.spriteAtlas.Get() == tex,
                "The draft survives cache eviction without per-frame image reloads");
        s.import(path);
        require(!draft.error.empty() && s.scene.entities.size() == 1 && !s.dirty && draft.entity == id,
                "An external file drop cannot replace the sprite draft");
        key(ImGuiKey_Escape);
        scene.entities.front().enabled = false;
        scene.entities.front().path += ".missing";
        s.loaded(scene, {});
        s.select(id);
        s.beginSpriteEdit(s.scene.entities.front(), false);
        frame();
        frame();
        require(!s.spriteAtlas && !s.spriteEdit.imageError.empty() && !s.dirty &&
                    s.spriteEdit.clip == scene.spriteClips.front(),
                "An unavailable hidden image leaves an editable grid and a clear notice");
        key(ImGuiKey_Escape);
        scene.entities.front().locked = true;
        scene.spriteClips.push_back({77, "Unused Δ", 3, 2, 12});
        s.loaded(scene, {});
        s.select(id);
        s.beginSpriteEdit(s.scene.entities.front(), false);
        require(!s.spriteEdit.entity && !s.deleteSpriteClip(s.scene.entities.front()) &&
                    !s.deleteUnusedClip(1) && !s.assignSpriteClip(s.scene.entities.front(), 77) && !s.dirty,
                "A hidden locked sprite retains its clip and cannot be changed");
        frame();
        frame();
        chord(ImGuiKey_P);
        frame();
        ImGui::GetIO().AddInputCharactersUTF8("unused sprite");
        frame();
        key(ImGuiKey_Enter);
        frame();
        frame();
        require(s.unusedClips.rows == std::vector<size_t>{1} && !s.unusedClips.id,
                "Cleanup starts without a selection and excludes hidden locked bindings");
        click(820, 583);
        require(s.scene.spriteClips.size() == 2 && !s.dirty, "Deletion requires an explicit selection");
        click(715, 335);
        require(s.unusedClips.id == 77, "Select the unreferenced clip by row");
        click(820, 583);
        require(s.scene.spriteClips.size() == 1 && s.scene.spriteClips[0].id == 1 && s.history.size() == 1,
                "Remove one unused clip without requiring a compatible sprite or texture");
        chord(ImGuiKey_Z);
        require(!s.dirty && serializeScene(s.scene) == serializeScene(scene),
                "Undo restores the exact unused clip and its original order");
        s.loaded({}, {});
        require(!s.deleteUnusedClip(77), "A stale cleanup target cannot delete across documents");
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
    void palette(const char* name) {
        chord(ImGuiKey_P);
        frame();
        ImGui::GetIO().AddInputCharactersUTF8(name);
        frame();
        key(ImGuiKey_Enter);
        frame();
    }
    void cameraChecks() {
        auto& io = ImGui::GetIO();
        const auto flags = io.ConfigFlags;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DisplaySize = {1422, 853};
        Scene source;
        source.name = "Camera alignment";
        source.style = Style::Realistic;
        source.camera = defaultCamera(source.dimension);
        auto probe = [&](Shape shape, const char* name, Vec3 center, Vec3 size, Vec3 color) {
            auto& e = source.entities.emplace_back();
            e.id = uint32_t(source.entities.size());
            e.shape = shape;
            e.name = name;
            e.position = center;
            e.size = size;
            e.color = color;
        };
        probe(Shape::Box, "Box", {-2.2f, .6f, -1}, {1.8f, 1.2f, 1.8f}, {.81f, .33f, .41f});
        probe(Shape::Cylinder, "Cylinder", {0, 1.1f, 2}, {1.4f, 2.2f, 1.4f}, {.96f, .7f, .28f});
        probe(Shape::Sphere, "Sphere", {2, .8f, -.8f}, {1.6f, 1.6f, 1.6f}, {.31f, .69f, .66f});
        const auto original = serializeScene(source);
        s.loaded(source, {});
        frame();
        frame();
        auto inspectorTop = [&] {
            io.AddMousePosEvent(io.DisplaySize.x - 105, 318);
            frame();
            io.AddMouseWheelEvent(0, 60);
            frame();
            frame();
            io.AddMousePosEvent(180, 380);
            frame();
        };
        inspectorTop();
        auto popup = []() {
            return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        };
        click(988, 132);
        frame();
        require(popup(), "The viewport shelf opens the camera view menu");
        capture(L"camera-menu.png");
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        frame();
        require(!popup() && s.scene.camera.view == CameraView::Isometric && s.history.size() == 1 &&
                    s.scene.camera.target == source.camera.target,
                "Keyboard choice switches to Isometric in one edit");
        io.AddMousePosEvent(180, 380);
        frame();
        capture(L"camera-isometric.png");
        const auto before = s.scene.camera;
        drag(1186, 302, 1226, 302);
        const auto& after = s.scene.camera;
        require(s.history.size() == 2 && after.target.x > before.target.x &&
                    std::abs((after.position.x - before.position.x) - (after.target.x - before.target.x)) <
                        1e-5f &&
                    after.position.y == before.position.y && after.position.z == before.position.z,
                "Moving the fixed target translates the stored perspective eye");
        s.undo(false);
        modifier(ImGuiMod_Ctrl, true);
        click(1290, 240);
        modifier(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8("7.25");
        frame();
        key(ImGuiKey_Enter);
        frame();
        require(s.scene.camera.span == 7.25f && s.scene.camera.fov == before.fov && s.history.size() == 2,
                "Orthographic span is independent of field of view");
        palette("top down camera");
        require(s.scene.camera.view == CameraView::TopDown && s.scene.camera.span == 7.25f &&
                    s.history.size() == 3,
                "A palette change between fixed views keeps the span");
        io.DisplaySize = {904, 572};
        frame();
        frame();
        inspectorTop();
        capture(L"camera-top.png");
        click(846, 203);
        require(s.scene.camera.view == CameraView::Free && serializeScene(s.scene) == original &&
                    s.history.size() == 4,
                "Compact Reset restores the default perspective camera");
        s.undo(false);
        require(s.scene.camera.view == CameraView::TopDown && s.scene.camera.span == 7.25f,
                "Undo recovers the previous orthographic pose");
        s.setCameraView(CameraView::Free);
        const auto& returned = s.scene.camera;
        const auto distance = std::hypot(returned.position.x, returned.position.y, returned.position.z);
        require(returned.view == CameraView::Free && returned.target == source.camera.target &&
                    std::abs(2 * distance * std::tan(returned.fov * std::acos(-1.) / 360) - 7.25) < 1e-5,
                "Perspective adapts the orbit radius to a changed orthographic span");
        s.undo(false);
        s.undo(false);
        s.undo(false);
        s.undo(false);
        require(!s.dirty && serializeScene(s.scene) == original, "Undo restores the authored camera exactly");

        io.DisplaySize = {1422, 853};
        s.switchWorkspace(2);
        s.seek(.25);
        s.key(false);
        s.seek(1.);
        frame();
        const auto authored = serializeScene(s.scene);
        const auto edits = s.history.size();
        palette("isometric camera");
        require(s.motion.camera.view == CameraView::Isometric && serializeScene(s.scene) == authored &&
                    s.history.size() == edits,
                "A cinematic camera view is a pose draft before K");
        key(ImGuiKey_K);
        frame();
        require(s.scene.keys.size() == 2 && s.scene.keys[1].camera.view == CameraView::Isometric &&
                    sampleCamera(s.scene, std::nextafter(1., 0.)).view == CameraView::Free &&
                    sampleCamera(s.scene, 1.).view == CameraView::Isometric &&
                    s.scene.camera.view == CameraView::Free && s.history.size() == edits + 1,
                "Camera keys cut to a different view exactly at the incoming time");
        s.undo(false);
        require(serializeScene(s.scene) == authored, "Camera key undo leaves the base and first pose intact");

        source.dimension = Dimension::Layered;
        source.camera = defaultCamera(source.dimension);
        // Reorient the same three probes onto XY, with their bases at Z = 0.
        auto layered = [](Vec3 v) { return Vec3{v.z, -v.x, -v.y}; };
        for (auto& probeEntity : source.entities) {
            probeEntity.position = layered(probeEntity.position);
            probeEntity.rotation.x = -90;
        }
        source.environment.sun = layered(source.environment.sun);
        s.loaded(source, {});
        frame();
        frame();
        inspectorTop();
        click(1210, 203);
        require(popup(), "The inspector exposes the camera view list");
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        frame();
        require(s.scene.camera.view == CameraView::Isometric && s.history.size() == 1,
                "2.5D supports an isometric view over the XY layers");
        io.AddMousePosEvent(180, 380);
        frame();
        capture(L"camera-layered.png");
        palette("top down camera");
        require(popup() && s.history.size() == 1, "2.5D omits the edge-on Top-down command");
        key(ImGuiKey_Escape);
        frame();
        palette("perspective camera");
        require(!popup() && s.scene.camera.view == CameraView::Free, "Perspective restores the free view");
        source.dimension = Dimension::Flat;
        source.camera = defaultCamera(source.dimension);
        s.loaded(source, {});
        frame();
        frame();
        palette("isometric camera");
        require(popup() && !s.dirty && s.history.empty(), "Flat 2D keeps its original camera");
        key(ImGuiKey_Escape);
        frame();
        source.dimension = Dimension::Space;
        source.camera = defaultCamera(source.dimension);
        source.camera.position = {0, 4, -2};
        s.loaded(source, {});
        frame();
        inspectorTop();
        modifier(ImGuiMod_Ctrl, true);
        click(1368, 302);
        modifier(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8("0");
        frame();
        key(ImGuiKey_Enter);
        frame();
        require(s.status.find("Look at") != std::string::npos && !s.dirty && s.history.empty() &&
                    serializeScene(s.scene) == serializeScene(source),
                "Reject a directionless perspective edit without making the document unsavable");

        for (float x : {.002f, 8000.f, 80000.f}) {
            source.camera.target = {0, 2, -4};
            source.camera.position = {x, 2, -4};
            s.loaded(source, {});
            s.setCameraView(CameraView::Isometric);
            const float span = s.scene.camera.span;
            s.setCameraView(CameraView::Isometric);
            s.setCameraView(CameraView::Free);
            require(span >= .01f && span <= 10000 && s.scene.camera.position == source.camera.position &&
                        s.scene.camera.target == source.camera.target && s.history.size() == 2,
                    "An unchanged fixed span preserves a short, long or clipped orbit exactly");
        }
        source.dimension = Dimension::Layered;
        source.camera.view = CameraView::TopDown;
        source.camera.target = {1, -2, 3};
        source.camera.position = {1, -1.9995f, 3};
        s.loaded(source, {});
        const auto dormant = serializeScene(source);
        s.setCameraView(CameraView::TopDown);
        require(!s.dirty && s.history.empty(), "An unsupported command leaves the dormant pose untouched");
        s.setCameraView(CameraView::Free);
        const auto fallback = defaultCamera(source.dimension);
        const auto& free = s.scene.camera;
        require(free.view == CameraView::Free && validCameraDirection(free) &&
                    free.target == source.camera.target &&
                    free.position == Vec3{free.target.x + fallback.position.x,
                                          free.target.y + fallback.position.y,
                                          free.target.z + fallback.position.z} &&
                    s.history.size() == 1,
                "A dormant vertical eye recovers the default perspective orbit around the current target");
        s.undo(false);
        require(!s.dirty && serializeScene(s.scene) == dormant, "Undo restores the exact dormant camera");
        s.loaded({}, {});
        io.ConfigFlags = flags;
    }

    void shutterChecks() {
        rigchecks::Temp tmp;
        auto& io = ImGui::GetIO();
        const auto flags = io.ConfigFlags;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const auto sceneFile = tmp.folder / L"Shutter study.meridian";
        Scene source;
        source.name = "Shutter study";
        source.duration = 1;
        source.dimension = Dimension::Flat;
        source.style = Style::Clean;
        source.camera = defaultCamera(source.dimension);
        source.camera.span = 7;
        auto& bar = source.entities.emplace_back();
        bar.id = 1;
        bar.name = "Timing marker";
        bar.size = {1.5f, 2.75f, .1f};
        bar.color = {.87f, .36f, .49f};
        bar.keys = {{.44f, {-5, 0, 0}, {}, bar.size}, {.56f, {5, 0, 0}, {}, bar.size}};
        saveScene(source, utf8(sceneFile.wstring()));
        s.loaded(source, utf8(sceneFile.wstring()));
        s.switchWorkspace(2);
        s.seek(.5);
        s.motion.entities.front().position.x = 3;
        const auto draft = serializeScene(s.motion);
        const auto revision = s.revision;
        s.stillPreset = 0;
        s.stillWidth = 640;
        s.stillHeight = 360;
        s.fpsIndex = 0;
        require(!s.frameShutter.enabled && !s.movieShutter.enabled && s.movieShutter.samples == 8 &&
                    s.movieShutter.angle == 180 && !s.recordedFrame,
                "Motion blur is opt-in for both stills and movies");
        auto settle = [&] {
            io.AddMousePosEvent(90, 340);
            frame();
            frame();
            frame();
        };
        auto popup = [] {
            return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        };
        settle();
        chord(ImGuiKey_E);
        settle();
        require(popup() && !s.recordedFrame && !s.shot.sampling.recorded && s.shot.sampling.time == .5 &&
                    s.shot.texture && s.shot.width == 320 && s.shot.height == 180,
                "Cinematic export shows the current unkeyed pose first");
        capture(L"shutter-pose.png");
        auto poseTexture = s.shot.texture;
        click(396, 452);
        require(!s.frameShutter.enabled && s.shot.texture.Get() == poseTexture.Get(),
                "A draft pose cannot silently switch to time sampling");
        click(562, 267);
        settle();
        require(s.recordedFrame && s.shot.sampling.recorded && s.shot.sampling.samples == 1 &&
                    s.shot.texture && s.shot.texture.Get() != poseTexture.Get(),
                "The recorded sequence replaces the thumbnail without changing the draft");
        const auto sharp = s.shot.texture;
        click(396, 452);
        settle();
        require(s.frameShutter.enabled && !s.movieShutter.enabled && s.shot.sampling.samples == 8 &&
                    s.shot.sampling.angle == 180 && s.shot.sampling.fps == 24 && s.shot.texture &&
                    s.shot.texture.Get() != sharp.Get() && s.shot.error.empty(),
                "Enabling temporal samples updates only the recorded frame");
        const auto blurred = s.shot.texture;
        settle();
        require(s.shot.texture.Get() == blurred.Get() && !s.shot.pending,
                "An idle shutter preview retains its GPU texture");
        s.fpsIndex = 2;
        settle();
        require(s.shot.sampling.fps == 60 && s.shot.texture && s.shot.texture.Get() != blurred.Get(),
                "Changing movie rate updates a timed thumbnail");
        s.frameShutter.angle = 0;
        settle();
        const auto single = s.shot.texture;
        require(single && s.shot.sampling.samples == 1 && s.frameShutter.draws() == 1 &&
                    ShutterPlan(source, 60, s.frameShutter.settings()).at(.5).count == 1,
                "Zero degrees requests exactly one render");
        s.frameShutter.samples = 1;
        s.frameShutter.angle = 360;
        s.fpsIndex = 0;
        settle();
        require(s.shot.texture.Get() == single.Get() && s.shot.sampling.samples == 1,
                "An equivalent single-sample exposure reuses the sharp thumbnail");
        s.frameShutter = {true, 8, 180};
        io.DisplaySize = {1356, 858};
        const auto dense = DisplayScale::fit(144, 1356, 858);
        dense.apply(io);
        settle();
        require(io.DisplaySize.x == 904 && io.DisplaySize.y == 572 && s.shot.texture && s.shot.height > 180 &&
                    s.shot.sampling.samples == 8 && !s.shot.pending,
                "The compact 150 percent shutter preview follows the physical framebuffer");
        capture(L"shutter-frame.png");
        auto cancel = dense.logical({762, 712});
        click(cancel.x, cancel.y);
        require(!popup() && !s.recordedFrame && !s.shot.texture && s.pendingPNG.empty(),
                "The compact still footer cancels without leaving a recorded-frame request");
        const auto beforePNG = s.renderer.pixels();
        auto image = [&](const wchar_t* name, bool recorded, bool blur) {
            const auto file = utf8((tmp.folder / name).wstring());
            s.frameShutter.enabled = blur;
            s.recordedFrame = recorded;
            s.pendingPNG = file;
            frame();
            require(!s.recordedFrame && s.pendingPNG.empty() && s.renderer.pixels() == beforePNG,
                    "Export consumes its source choice and restores the editor viewport");
            return loadImage(file).rgba;
        };
        const auto current = image(L"pose.png", false, true);
        const auto recorded = image(L"recorded.png", true, false);
        const auto timed = image(L"sampled.png", true, true);
        require(current != recorded && timed != recorded && timed != current,
                "Draft, recorded playhead and timed shutter PNGs contain distinct pixels");
        s.frameShutter.angle = 0;
        require(image(L"zero.png", true, true) == recorded, "Zero degrees matches the sharp recorded PNG");
        s.frameShutter.angle = 180;
        chord(ImGuiKey_E);
        settle();
        require(!s.recordedFrame && !s.shot.sampling.recorded && s.shot.sampling.samples == 1,
                "Reopening still export always starts with the current pose");
        key(ImGuiKey_Escape);
        require(!popup() && !s.recordedFrame, "Escape dismisses still export");

        io.DisplaySize = {1130, 715};
        const auto scaled = DisplayScale::fit(120, 1130, 715);
        scaled.apply(io);
        s.showExport = true;
        settle();
        require(popup() && !s.movieShutter.enabled, "Movie blur has an independent default");
        auto toggle = scaled.logical({299, 298});
        click(toggle.x, toggle.y);
        settle();
        require(s.movieShutter.enabled && s.movieShutter.draws() == 8 && s.fpsIndex == 0,
                "The movie shutter checkbox works at 125 percent");
        capture(L"shutter-movie.png");
        cancel = scaled.logical({338, 609});
        click(cancel.x, cancel.y);
        require(!popup() && !s.writer, "The compact movie footer cancels without creating a writer");
        const auto pngLink = tmp.folder / L"source.png", movieLink = tmp.folder / L"source.mp4";
        fs::create_hard_link(sceneFile, pngLink);
        fs::create_hard_link(sceneFile, movieLink);
        const auto original = readBytes(s.path, maxSceneBytes);
        s.pendingPNG = utf8(pngLink.wstring());
        s.exportPNG();
        require(!s.error.empty() && fs::equivalent(pngLink, sceneFile),
                "A still cannot replace a scene alias");
        s.error.clear();
        require(!s.startMovie(utf8(movieLink.wstring())) && !s.error.empty() && !s.writer &&
                    fs::equivalent(movieLink, sceneFile) && readBytes(s.path, maxSceneBytes) == original,
                "A movie cannot replace a scene alias");
        s.error.clear();
        s.movieShutter.samples = 33;
        auto invalid = utf8((tmp.folder / L"invalid.mp4").wstring());
        require(!s.startMovie(invalid) && !s.error.empty() && !s.writer && s.preview.entities.empty() &&
                    !fs::exists(localFile(invalid)) && s.moviePlan.at(0).count == 1,
                "A rejected movie plan leaves no output or movie scratch scene");
        s.error.clear();
        require(!s.dirty && s.time == .5 && s.history.empty() && s.revision == revision &&
                    serializeScene(s.motion) == draft && serializeScene(s.scene) == serializeScene(source),
                "Shutter controls and exports preserve the source, playhead, draft and undo state");
        io.DisplaySize = {1422, 853};
        DisplayScale{}.apply(io);
        io.ConfigFlags = flags;
        s.frameShutter = {};
        s.movieShutter = {};
        s.loaded({}, {});
    }

    void lensChecks() {
        auto& io = ImGui::GetIO();
        const auto previousGrid = s.grid;
        Scene source;
        source.name = "Focus calibration";
        source.camera.position = {0, 0, -3};
        source.camera.apertureMm = 180;
        source.environment.shadows = false;
        source.duration = 1;
        setKey(source, 0, source.camera);
        auto probe = [&](const char* name, Shape shape, Vec3 p, float size, Vec3 color) {
            auto& e = source.entities.emplace_back();
            e.id = uint32_t(source.entities.size());
            e.name = name;
            e.shape = shape;
            e.position = p;
            e.size = {size, size, size};
            e.color = color;
            e.segments = 48;
        };
        probe("Near", Shape::Sphere, {-.42f, 0, -1.65f}, .34f, {.87f, .38f, .47f});
        probe("Target", Shape::Box, {}, .75f, {.98f, .72f, .32f});
        source.entities.back().rotation = {16, -25, 0};
        probe("Far", Shape::Sphere, {2.35f, 0, 4}, 1.75f, {.28f, .73f, .69f});
        auto settle = [&] {
            io.AddMousePosEvent(160, 335);
            frame();
            frame();
            frame();
        };
        s.loaded(source, {});
        s.grid = false;
        settle();
        io.AddMousePosEvent(1280, 300);
        frame();
        io.AddMouseWheelEvent(0, 60);
        settle();
        const auto sharp = s.renderer.pixels();
        click(1340, 173);
        require(s.lensExpanded && !s.dirty, "Opening lens settings leaves the document untouched");
        click(1280, 475);
        settle();
        require(s.scene.camera.focusMeters == 3 && s.scene.camera.apertureMm == 180 &&
                    s.history.size() == 1 && s.renderer.pixels() == sharp &&
                    s.renderer.stats().exposureViews == 1,
                "Target focus commits once and leaves the editing viewport sharp");
        capture(L"lens.png");
        click(1280, 475);
        require(s.history.size() == 1, "Refocusing at the current distance avoids a duplicate history entry");
        s.undo(false);
        require(!s.dirty && s.scene.camera.focusMeters == 5, "Focus undo restores the original plane");
        s.changeDimension(Dimension::Flat);
        require(!usesAperture(s.scene.dimension, s.scene.camera) && s.scene.camera.apertureMm == 180,
                "2D retains dormant lens settings");
        s.changeDimension(Dimension::Space);
        require(usesAperture(s.scene.dimension, s.scene.camera) && s.scene.camera.apertureMm == 180,
                "Perspective recovers the physical pupil diameter after a dimension change");
        s.loaded(source, {});
        s.switchWorkspace(2);
        s.seek(.5);
        s.motion.camera.focusMeters = 3;
        s.motion.entities[1].rotation.y = 30;
        const auto draft = serializeScene(s.motion);
        const auto revision = s.revision;
        s.stillPreset = 2;
        s.stillWidth = 1920;
        s.stillHeight = 1080;
        s.frameShutter = {true, 16, 180, 24};
        settle();
        chord(ImGuiKey_E);
        settle();
        require(!s.recordedFrame && s.shot.texture && s.shot.sampling.lensSamples == 24 &&
                    s.shot.stats.exposureSamples == 1 && s.shot.stats.exposureViews == 24,
                "An unkeyed pose uses only its lens samples despite a pending temporal preset");
        capture(L"lens-frame.png");
        const auto lensTile = s.shot.texture;
        settle();
        require(s.shot.texture.Get() == lensTile.Get() && !s.shot.pending,
                "A stationary lens preview holds its texture across idle frames");
        click(562, 247);
        settle();
        require(s.recordedFrame && !s.shot.texture && !s.shot.pending && s.pendingPNG.empty(),
                "An over-budget recorded exposure clears its predecessor and cannot queue a draw");
        s.frameShutter.angle = 0;
        settle();
        require(s.shot.texture && s.shot.stats.exposureSamples == 1 && s.shot.stats.exposureViews == 24,
                "Closing the shutter keeps lens sampling at the exact recorded instant");
        key(ImGuiKey_Escape);
        io.DisplaySize = {1356, 858};
        DisplayScale::fit(144, 1356, 858).apply(io);
        s.movieShutter = {true, 16, 180, 24};
        s.showExport = true;
        settle();
        require(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                    s.movieShutter.settings().lensSamples == 24 && !s.writer,
                "The movie dialog exposes the requested budget before any writer opens");
        capture(L"lens-budget.png");
        click(256, 506);
        require(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                    !s.writer && !s.dirty && s.revision == revision && serializeScene(s.motion) == draft,
                "Compact cancellation preserves the unkeyed lens and transform");
        io.DisplaySize = {1422, 853};
        DisplayScale{}.apply(io);
        s.grid = previousGrid;
        s.frameShutter = {};
        s.movieShutter = {};
        s.loaded({}, {});
    }

    void performanceChecks() {
        rigchecks::Temp tmp;
        auto& io = ImGui::GetIO();
        const auto file = tmp.write(rigchecks::skin(false));
        Scene source;
        source.name = "Pose calibration";
        source.duration = 1;
        source.camera.position = {0, 2.2f, -7.2f};
        source.camera.fov = 37;
        source.environment.shadows = false;
        source.environment.ambient = .7f;
        source.environment.background = {.115f, .11f, .145f};
        const Vec3 colors[] = {{.88f, .35f, .46f}, {.96f, .7f, .35f}, {.31f, .75f, .71f}};
        for (int i = 0; i < 3; ++i) {
            const float x = (i - 1) * 2.15f;
            auto& base = source.entities.emplace_back();
            base.id = uint32_t(source.entities.size());
            base.name = "Cylinder " + std::to_string(i + 1);
            base.shape = Shape::Cylinder;
            base.segments = 48;
            base.position = {x, -1.2f, 0};
            base.size = {1.8f, .28f, 1.8f};
            base.color = {.42f, .42f, .5f};
            auto& probe = source.entities.emplace_back();
            probe.id = uint32_t(source.entities.size());
            probe.name = "Pose " + std::to_string(i + 1);
            probe.shape = Shape::Model;
            probe.path = file;
            probe.position = {x, 0, 0};
            probe.size = {1.4f, 1.4f, .01f};
            probe.color = colors[i];
            probe.animation = {0, 1, i * .12f, false};
        }
        s.loaded(source, {});
        s.switchWorkspace(2);
        io.AddMousePosEvent(10, 10);
        frame();
        frame();
        const auto previousRevision = s.revision;
        const int w = s.viewWidth, h = s.viewHeight;
        require(!s.renderer.profiling() && s.renderer.profile().empty(), "Profiling is off on startup");
        click(1352, 839);
        io.AddMousePosEvent(10, 10);
        frame();
        frame();
        require(s.renderer.profiling() && s.renderer.profile().empty() && !s.repaint && !s.busy() &&
                    s.viewWidth == w && s.viewHeight == h,
                "An idle performance view neither resizes nor requests viewport draws");
        // This headless host never presents. Submit each batch outside the measured
        // draws, before the 16 timestamp slots fill, only when producing captures.
        for (int i = 1; i <= 60; ++i) {
            s.seek(i / 100.);
            frame();
            if (!captures.empty() && i % 10 == 0)
                (void)s.renderer.pixels();
        }
        s.profileScale = 3; // Compare both captures against the 16.7 ms interval at 60 Hz.
        frame();
        {
            auto frames = s.renderer.profile();
            require(frames.size() == 60 && frames.front().serial == 1 && frames.back().serial == 60,
                    "Each scrubbed camera image contributes one draw and idle contributes none");
            const auto& stats = frames.back().stats;
            require(stats.posesEvaluated == 3 && stats.animatedBytes > 0 && stats.rigBytes > 0 &&
                        stats.triangles > 3 && stats.width == w && stats.height == h,
                    "Measured work includes three skinned phases, streamed vertices and curved geometry");
            if (!captures.empty()) {
                const auto ready = std::count_if(frames.begin(), frames.end(), [](const FrameTiming& f) {
                    return f.gpu == GpuTiming::Ready;
                });
                std::cout << "Performance capture has " << ready << " of " << frames.size()
                          << " GPU timings ready.\n";
            }
        }
        capture(L"performance.png");
        click(1360, 225);
        const auto pin = s.profilePin;
        require(pin > 1 && pin < 60, "A graph click selects a measured draw by serial");
        io.DisplaySize = {1356, 858};
        DisplayScale::fit(144, 1356, 858).apply(io);
        io.AddMousePosEvent(10, 10);
        frame();
        if (!captures.empty())
            (void)s.renderer.pixels();
        frame();
        require(s.profilePin == pin && s.renderer.profile().size() == 61 && !s.busy(),
                "A compact resize adds one new draw without displacing the pinned sample");
        capture(L"performance-compact.png");
        s.profileWindow = 1;
        io.AddMousePosEvent(803, 220);
        frame();
        io.AddMouseWheelEvent(0, 1);
        frame();
        require(s.profilePin == pin - 1, "The wheel reaches adjacent subpixel draws on a compact graph");
        io.AddMouseWheelEvent(0, -1);
        frame();
        require(s.profilePin == pin && s.renderer.profile().size() == 61,
                "Stepping over the chart preserves the camera and adds no draws");
        click(844, 121);
        require(s.renderer.profiling() && !s.profilePin && s.renderer.profile().empty(),
                "Clear releases the pin and restarts with an empty history");
        s.lightingShot.width = 144;
        s.lightingShot.height = 81;
        s.lightingShot.pending = true;
        frame();
        require(s.renderer.profile().size() == 1 && s.renderer.profile().front().stats.width == s.viewWidth,
                "The temporary lighting camera is excluded and only the restored viewport is measured");
        key(ImGuiKey_Escape);
        require(!s.renderer.profiling() && s.renderer.profile().empty() && !s.dirty &&
                    s.revision == previousRevision && s.history.empty() && s.time == .6 &&
                    serializeScene(s.scene) == serializeScene(source),
                "Escape releases profiler resources and leaves the timeline and document unchanged");
        io.DisplaySize = {1422, 853};
        DisplayScale{}.apply(io);
        s.loaded({}, {});
    }

    void inputChecks() {
        auto& io = ImGui::GetIO();
        const auto flags = io.ConfigFlags;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DisplaySize = {1422, 853};
        Scene source;
        source.dimension = Dimension::Flat;
        source.camera = defaultCamera(source.dimension);
        source.style = Style::Clean;
        auto& probe = source.entities.emplace_back();
        probe.id = 17;
        probe.name = "Motion probe";
        probe.body = Body::Dynamic;
        s.loaded(source, {});
        frame();
        frame();
        chord(ImGuiKey_P);
        frame();
        io.AddInputCharactersUTF8("input actions");
        frame();
        frame();
        key(ImGuiKey_Enter);
        frame();
        frame();
        auto& d = s.actionEdit;
        require(d.active && d.rows.empty() && !s.dirty,
                "Commands opens the action list without a scene edit");
        auto add = [&](const char* name) {
            const auto count = d.rows.size();
            click(446, 250);
            require(d.rows.size() == count + 1, "Add an input action to the draft");
            chord(ImGuiKey_A);
            io.AddInputCharactersUTF8(name);
            frame();
            key(ImGuiKey_Enter);
            require(d.rows.back().name == name && !s.playing && !s.simulating, "Type an action name");
        };
        auto bind = [&](const char* query, const char* token, bool pad = false) {
            const auto count = d.rows.back().bindings.size();
            click(1009, 293);
            frame();
            if (pad)
                click(811, 260);
            io.AddInputCharactersUTF8(query);
            frame();
            frame();
            if (pad)
                capture(L"bindings.png");
            key(ImGuiKey_Enter);
            frame();
            require(d.rows.back().bindings.size() == count + 1 && d.rows.back().bindings.back() == token,
                    "Choose one digital binding from the filtered catalog");
        };
        add("Slide right");
        bind("right", "Right");
        bind("right", "PadRight", true);
        bind("space", "Space");
        click(1009, 293);
        frame();
        io.AddInputCharactersUTF8("right");
        frame();
        key(ImGuiKey_Enter);
        frame();
        require(d.active && d.rows.front().bindings.size() == 3,
                "Already-used bindings are not offered twice");
        key(ImGuiKey_Escape);
        frame();
        require(d.active && !s.dirty, "Escape in a picker preserves the outer action draft");
        add("Alternate Ω");
        bind("right", "Right");
        add("Script Only");
        const auto rows = d.rows;
        d.rows.back().name = d.rows.front().name;
        require(!s.applyActionEdit() && !d.error.empty() && s.scene.actions.empty() && s.history.empty(),
                "A duplicate name keeps the draft editable");
        d.rows.back().name.assign(65, 'a');
        require(!s.applyActionEdit() && !d.error.empty() && !s.dirty, "Enforce the action name byte budget");
        d.rows = rows;
        d.rows.back().bindings = {"Space", "Space"};
        require(!s.applyActionEdit() && !d.error.empty() && !s.dirty, "Reject a repeated button");
        d.rows = rows;
        click(995, 658);
        require(!d.active && s.scene.actions == rows && s.history.size() == 1 && s.dirty,
                "The entire input draft becomes one undo step");
        s.undo(false);
        require(s.scene.actions.empty() && !s.dirty, "Undo restores an empty action set");
        s.undo(true);
        require(s.scene.actions == rows && s.dirty, "Redo restores stable action IDs and bindings");
        const auto slide = rows[0].id, alternate = rows[1].id, free = rows[2].id;
        source.actions = rows;
        probe.responses = {{slide, ResponseKind::Accelerate, {4, 0, -2.125f}},
                           {alternate, ResponseKind::Accelerate, {0, 1, 0}}};
        s.loaded(source, {});
        s.select(17);
        s.beginActionEdit(slide);
        frame();
        frame();
        frame();
        capture(L"actions.png");
        click(446, 585);
        require(d.active && d.rows == rows, "A linked action cannot be deleted");
        d.rows.erase(d.rows.begin());
        require(!s.applyActionEdit() && !d.error.empty() && !s.dirty,
                "Apply independently guards retained object references");
        click(390, 658);
        require(!d.active && !s.dirty && s.scene.actions == rows, "Cancel drops the entire draft");

        Scene locked = source;
        auto& sleeper = locked.entities.emplace_back();
        sleeper.id = 18;
        sleeper.name = "Locked reference";
        sleeper.body = Body::Static;
        sleeper.locked = true;
        sleeper.enabled = false;
        sleeper.responses = {{slide, ResponseKind::OnRelease, {0, 0, 0}}};
        s.loaded(locked, {});
        s.beginActionEdit(slide);
        io.DisplaySize = {904, 572};
        frame();
        frame();
        frame();
        capture(L"actions-compact.png");
        require(d.users.at(slide).size() == 2, "Inactive locked responses count as users");
        d.rows[0].bindings.clear();
        require(!s.applyActionEdit() && d.error.find("Locked reference") != std::string::npos &&
                    s.scene.actions == rows && !s.dirty,
                "An inactive lock protects a shared action even on explicit Apply");
        key(ImGuiKey_Escape);
        frame();
        require(!d.active && !s.addResponse(s.scene.entities[1]), "A locked body cannot acquire a response");

        auto bottom = [&](ImVec2 size) {
            io.DisplaySize = size;
            frame();
            frame();
            io.AddMousePosEvent(size.x - 135, 330);
            frame();
            io.AddMouseWheelEvent(0, -60);
            frame();
            frame();
            io.AddMousePosEvent(400, 310);
            frame();
        };
        s.loaded(source, {});
        s.switchWorkspace(1);
        s.select(17);
        bottom({1422, 853});
        capture(L"responses.png");
        bottom({904, 572});
        capture(L"responses-compact.png");
        bottom({1422, 853});
        modifier(ImGuiMod_Ctrl, true);
        click(1200, 709);
        modifier(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8("-6.25");
        frame();
        key(ImGuiKey_Enter);
        frame();
        auto first = [&]() { return s.scene.entities.front().responses.front(); };
        require(first().vector == Vec3{-6.25f, 0, -2.125f} && s.history.size() == 1,
                "Planar response edits retain the signed Z component");
        click(1300, 585);
        frame();
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        frame();
        require(first().action == free && first().kind == ResponseKind::Accelerate &&
                    first().vector == Vec3{-6.25f, 0, -2.125f} && s.history.size() == 2,
                "Keyboard reassignment skips an occupied trigger and keeps units");
        s.undo(false);
        require(first().action == slide && first().kind == ResponseKind::Accelerate &&
                    first().vector == Vec3{-6.25f, 0, -2.125f},
                "Undo restores the prior trigger and vector");
        s.undo(false);
        s.responsePanel.preferred = slide;
        require(s.addResponse(s.scene.entities[0]) &&
                    s.scene.entities[0].responses.back().kind == ResponseKind::OnPress &&
                    s.scene.entities[0].responses.back().vector == Vec3{},
                "New responses use a free trigger and zero change");
        s.undo(false);
        require(s.addResponse(s.scene.entities[0]) && s.addResponse(s.scene.entities[0]) &&
                    s.scene.entities[0].responses.back().kind == ResponseKind::OnRelease,
                "The same action can respond separately on press and release");
        validate(s.scene);

        Scene limits;
        Entity full;
        full.body = Body::Dynamic;
        for (uint32_t i = 1; i <= 11; ++i) {
            limits.actions.push_back({i, "Control " + std::to_string(i), {}});
            for (auto kind : {ResponseKind::Accelerate, ResponseKind::OnPress, ResponseKind::OnRelease})
                if (full.responses.size() < maxEntityResponses)
                    full.responses.push_back({i, kind, {}});
        }
        limits.entities.reserve(maxSceneResponses / maxEntityResponses + 1);
        for (uint32_t id = 1; id <= maxSceneResponses / maxEntityResponses; ++id) {
            full.id = id;
            limits.entities.push_back(full);
        }
        full.responses.clear();
        ++full.id;
        limits.entities.push_back(full);
        validate(limits);
        s.loaded(std::move(limits), {});
        s.select(1);
        require(!s.addResponse(s.scene.entities.front()) && !s.addResponse(s.scene.entities.back()) &&
                    !s.dirty && s.history.empty(),
                "Per-object and scene response budgets include every record");
        s.duplicate();
        require(!s.error.empty() && !s.dirty && s.history.empty(),
                "Bulk duplicate respects the response budget");
        s.error.clear();
        s.loaded({}, {});
        io.ConfigFlags = flags;
    }

    void projectChecks() {
        for (const auto* candidate : {"", ".", "..", " ", "sub/file", "..\\outside", "C:relative",
                                      "clip:track", "AUX.mp4", "com1 .txt", "lpt²", "CONIN$", "NUL", "name.",
                                      "trailing ", "st*ar", "invalid\xff", "two\nlines"})
            require(Studio::projectNameIssue(candidate) != nullptr, "Reject an unsafe project folder name");
        require(!Studio::projectNameIssue("Données Ω") && !Studio::projectNameIssue("COM12") &&
                    !Studio::projectNameIssue(std::string(255, 'a')) &&
                    Studio::projectNameIssue(std::string(256, 'a')) &&
                    Studio::projectNameIssue(std::string("A\0B", 3)),
                "Allow legitimate Unicode and distinguish a long name from a device or embedded NUL");
        auto& io = ImGui::GetIO();
        auto flags = io.ConfigFlags;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DisplaySize = {1422, 853};
        s.loaded({}, {});
        s.showProject = true;
        key(ImGuiKey_F5);
        frame();
        require(s.project.active && !s.simulating,
                "The queued export blocks a simultaneous simulation shortcut");
        io.AddInputCharactersUTF8("Draft Ω");
        frame();
        require(s.project.name == "Draft Ω", "The proposed name is ready to replace from the keyboard");
        key(ImGuiKey_Escape);
        require(s.project.active && s.project.name == "Untitled Player", "Escape cancels only the name edit");
        require(s.project.active && s.project.parent.empty() && !s.startProject() && !s.packaging(),
                "An untitled document needs an explicit export location");
        click(533, 599);
        require(!s.project.active && !s.dirty, "Cancel portable export without making a scene edit");

        rigchecks::Temp tmp;
        const auto parent = tmp.folder / L"Project export Ω";
        const auto file = parent / L"Camera study.meridian", sheet = parent / L"Registration.png";
        const auto occupied = parent / L"Camera study Ω Player", destination = parent / L"Étude Ω";
        require(fs::create_directories(occupied), "Temporary export workspace");
        publish(occupied / L"keep.txt", "keep", 4);
        savePNG({2, 1, {139, 67, 83, 255, 218, 180, 118, 255}}, utf8(sheet.wstring()));
        Scene world;
        world.name = "Camera study Ω";
        world.dimension = Dimension::Flat;
        world.style = Style::Clean;
        world.camera = defaultCamera(world.dimension);
        auto camera = world.camera;
        camera.position.x = 2;
        world.keys = {{0, world.camera, false}, {.5f, camera, true}};
        for (uint32_t id : {1u, 2u}) {
            auto& e = world.entities.emplace_back();
            e.name = id == 1 ? "First sample" : "Second sample";
            e.id = id;
            e.shape = Shape::Sprite;
            e.position.x = id == 1 ? -3.5f : 3.5f;
            e.size = {2, 1, 1};
            e.path = utf8(sheet.wstring());
        }
        const auto source = utf8(file.wstring());
        saveScene(world, source, false);
        const auto original = readBytes(source, maxSceneBytes);
        s.loaded(world, source);
        s.switchWorkspace(2);
        s.seek(std::nextafter(.5, 0.));
        require(s.motion.camera.position.x == 0, "Camera keeps its prior pose one double before a cut");
        s.seek(.5);
        require(s.motion.camera.position.x == 2, "Camera switches on the exact cut");
        s.switchWorkspace(0);
        s.scene.duration = 3.75f;
        s.commit("Updated duration");
        s.select(2);
        auto revision = s.revision;
        frame();
        frame();
        chord(ImGuiKey_P);
        frame();
        io.AddInputCharactersUTF8("portable project");
        frame();
        frame();
        io.AddKeyEvent(ImGuiKey_Enter, true);
        frame();
        s.import(utf8(sheet.wstring()));
        require(s.showProject && s.scene.entities.size() == 2 && s.revision == revision,
                "A shell drop between the command and the modal cannot edit the document");
        io.AddKeyEvent(ImGuiKey_Enter, false);
        frame();
        frame();
        frame();
        require(s.project.active && s.project.mode == PlaybackMode::Simulation &&
                    s.project.parent == utf8(parent.wstring()) && s.project.name == "Camera study Ω Player",
                "Commands opens a simulation draft beside the saved scene");
        capture(L"project.png");

        key(ImGuiKey_Tab); // Browse
        key(ImGuiKey_Tab); // Simulation
        key(ImGuiKey_Tab); // Sequence
        key(ImGuiKey_Space);
        require(s.project.mode == PlaybackMode::Sequence && !s.simulating && !s.playing,
                "Tab and Space choose Sequence without affecting playback");
        modifier(ImGuiMod_Shift, true);
        key(ImGuiKey_Tab);
        modifier(ImGuiMod_Shift, false);
        key(ImGuiKey_Space);
        require(s.project.mode == PlaybackMode::Simulation, "Shift+Tab and Space return to Simulation");

        // Exercise the same logical hit areas after moving the open modal to two compact displays.
        for (auto density : {1.25f, 1.5f}) {
            io.DisplaySize = {904, 572};
            io.DisplayFramebufferScale = {density, density};
            frame();
            frame();
            click(465, 319);
            require(s.project.mode == PlaybackMode::Sequence && !s.playing && !s.simulating,
                    "Compact Sequence control changes the player mode without starting playback");
            if (density == 1.5f)
                capture(L"project-compact.png");
            click(242, 319);
            require(s.project.mode == PlaybackMode::Simulation, "Compact Simulation remains in reach");
        }
        io.DisplaySize = {1422, 853};
        io.DisplayFramebufferScale = {1, 1};
        frame();
        frame();
        click(724, 459);
        auto finish = [&] {
            using namespace std::chrono;
            auto deadline = steady_clock::now() + seconds(30);
            while (s.packaging() && steady_clock::now() < deadline) {
                s.project.job.wait_for(milliseconds(10));
                frame();
            }
            require(!s.packaging(), "The portable project worker returned");
            frame();
            frame();
        };
        click(825, 599);
        finish();
        require(!s.project.report && s.project.error.find("already exists") != std::string::npos &&
                    s.project.mode == PlaybackMode::Sequence && s.project.name == "Camera study Ω Player" &&
                    fs::file_size(occupied / L"keep.txt") == 4 && !fs::exists(occupied / L"main.meridian"),
                "A collision preserves the existing folder, name and player mode");
        capture(L"project-error.png");
        chord(ImGuiKey_A);
        io.AddInputCharactersUTF8("Étude Ω");
        frame();
        key(ImGuiKey_Enter);
        require(s.project.name == "Étude Ω" && s.project.error.empty() && !s.packaging() &&
                    !fs::exists(destination),
                "Name correction keeps Unicode intact and Enter commits only the edit");
        io.AddMousePosEvent(825, 599);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        require(s.packaging() && !s.mayClose(), "A pending copy blocks close before the first result poll");
        finish();
        if (!s.project.error.empty())
            throw std::runtime_error(s.project.error);
        require(s.project.active && s.project.report &&
                    s.project.destination == utf8(destination.wstring()) && s.project.report->assets == 1 &&
                    s.project.report->references == 2 &&
                    s.project.report->assetBytes == fs::file_size(sheet) &&
                    s.project.report->bytes > s.project.report->assetBytes,
                "The report counts one copied asset for two source references");
        capture(L"project-created.png");
        auto prepared = loadScene(utf8((destination / L"main.meridian").wstring()));
        auto mode = readBytes(utf8((destination / L"playback.txt").wstring()), 64);
        require(std::string(mode.begin(), mode.end()) == "sequence\n" && prepared.duration == 3.75f &&
                    prepared.entities.size() == 2 && prepared.entities[0].path == prepared.entities[1].path &&
                    localFile(prepared.entities[0].path) == destination / L"assets" / L"a1.png",
                "The project contains the unsaved edit and portable image links");
        // Remove only this test's published files before exercising the missing-folder path.
        for (const auto* item :
             {L"assets/a1.png", L"assets", L"licenses/cgltf-LICENSE.txt", L"licenses/json-LICENSE.txt",
              L"licenses", L"MeridianPlayer.exe", L"main.meridian", L"playback.txt"})
            fs::remove(destination / item);
        require(fs::remove(destination), "The test project is no longer at the published location");
        io.DisplaySize = {904, 572};
        frame();
        frame();
        click(421, 459);
        require(s.project.report && !s.project.error.empty() && s.project.active,
                "A missing destination keeps the report open with a recoverable error");
        capture(L"project-moved.png");
        click(589, 459);
        require(!s.project.active && s.path == source && s.revision == revision && s.dirty &&
                    s.selection == 2 && s.history.size() == 1 && readBytes(source, maxSceneBytes) == original,
                "Done preserves document bytes, selection, undo and dirty state");
        s.undo(false);
        require(!s.dirty && s.scene.duration == world.duration,
                "Undo after export reaches the saved revision");
        s.loaded({}, {});
        io.ConfigFlags = flags;
        io.DisplaySize = {1422, 853};
        for (const auto& item : {occupied / L"keep.txt", occupied, sheet, file, parent})
            fs::remove(item);
    }
    void displayChecks() {
        auto& io = ImGui::GetIO();
        RenderStats one;
        one.draws = 1;
        one.triangles = 1;
        auto label = controls::renderSummary(one, 120, false);
        require(label.find("1 draw ") != label.npos && label.find("1 tri ") != label.npos &&
                    controls::renderSummary({}, 120, true).find("0 draws ") != label.npos,
                "Footer distinguishes singular and plural submissions");

        Scene scene;
        scene.name = "A long scene name with Unicode letters Ω and Δ to exercise compact status text";
        scene.dimension = Dimension::Flat;
        scene.camera = defaultCamera(scene.dimension);
        scene.style = Style::Clean;
        auto& item = scene.entities.emplace_back();
        item.id = 7;
        item.name = "Long hierarchy label ΩΣΔ with an ellipsis";
        struct Sample {
            unsigned dpi;
            int width, height, renderWidth, renderHeight;
            ImVec2 position, moved;
            const wchar_t* name;
        };
        // Same 904 × 572 logical client and 44-unit gesture at three physical densities.
        const Sample samples[] = {{96, 904, 572, 455, 438, {424, 324}, {468, 324}, L"dpi-100.png"},
                                  {120, 1130, 715, 569, 548, {530, 405}, {585, 405}, L"dpi-125.png"},
                                  {144, 1356, 858, 683, 657, {636, 486}, {702, 486}, L"dpi-150.png"},
                                  {96, 904, 572, 455, 438, {424, 324}, {468, 324}, nullptr}};
        for (const auto& sample : samples) {
            const auto units = DisplayScale::fit(sample.dpi, sample.width, sample.height);
            io.DisplaySize = {float(sample.width), float(sample.height)};
            units.apply(io);
            s.loaded(scene, {});
            frame();
            frame();
            const auto* draw = ImGui::GetDrawData();
            require(draw->DisplaySize.x == 904 && draw->DisplaySize.y == 572 &&
                        draw->FramebufferScale.x == sample.dpi / 96.f &&
                        draw->FramebufferScale.y == draw->FramebufferScale.x,
                    "Logical client and physical framebuffer density follow monitor changes");
            require(s.viewportError.empty() && s.viewWidth == sample.renderWidth &&
                        s.viewHeight == sample.renderHeight &&
                        s.renderer.pixels().size() == size_t(sample.renderWidth) * sample.renderHeight * 4,
                    "The scene target retains native pixel resolution");
            const auto start = units.logical(sample.position), end = units.logical(sample.moved);
            click(start.x, start.y);
            require(s.selection == 7, "Physical pointer conversion picks the same surface");
            require(!s.dirty && s.history.empty() && s.scene.camera.span == scene.camera.span,
                    "The first pick in a new document cannot finish a double click from a prior drag");
            if (sample.name)
                capture(sample.name);
            if (sample.dpi == 120) {
                auto nameField = units.logical({925, 208});
                click(nameField.x, nameField.y);
                key(ImGuiKey_End);
                io.AddInputCharactersUTF8("!");
                frame();
                key(ImGuiKey_Enter);
                frame();
                require(s.scene.entities.front().name == item.name + "!" && s.history.size() == 1,
                        "An elided field edits the entire original UTF-8 name");
                s.undo(false);
                frame();
                require(s.scene.entities.front().name == item.name && !s.dirty,
                        "Undo restores the complete name");
            }
            key(ImGuiKey_W);
            drag(start.x, start.y, end.x, end.y);
            require(std::abs(s.scene.entities.front().position.x - 440.f / 438.f) < .001f &&
                        s.history.size() == 1,
                    "A scaled pointer drag moves the same world distance");
            s.undo(false);
            frame();
            io.AddMousePosEvent(start.x, start.y);
            frame();
            io.AddMouseButtonEvent(1, true);
            frame();
            io.AddMousePosEvent(end.x, end.y);
            frame();
            require(s.viewMoved && s.scene.camera.target.x < -1, "Begin scaled camera pan");
            io.AddFocusEvent(false);
            frame();
            require(!s.viewMoved && !s.dirty && s.scene.camera.target.x == 0,
                    "Focus loss cancels an in-progress camera drag");
            io.AddFocusEvent(true);
            frame();
        }
        const auto limited = DisplayScale::fit(144, 1130, 715);
        require(limited.density == 1.25f && limited.logical({-25, 75}).x == -20,
                "A constrained work area fits the layout and preserves negative drag coordinates");
        s.loaded({}, {});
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
        pivotChecks();
        taperChecks();
        detailChecks();
        navigationChecks();
        viewportRecoveryChecks();
        controlChecks();
        lightChecks();
        lightingWorkflowChecks();
        fieldChecks();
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
        displayChecks();
        environmentChecks();
        modelImportChecks();
        colorClipChecks();
        animatedPreviewChecks();
        spriteChecks();
        projectChecks();
        inputChecks();
        cameraChecks();
        shutterChecks();
        lensChecks();
        performanceChecks();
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
