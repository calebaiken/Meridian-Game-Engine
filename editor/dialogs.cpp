#include "editor/controls.hpp"
#include "engine/camera.hpp"
#include <cctype>
#include <numeric>
namespace meridian {
using namespace controls;
void Studio::palette() {
    enum class Op {
        New,
        Open,
        Save,
        SaveAs,
        Import,
        Reload,
        Actions,
        Responses,
        NewSpriteClip,
        EditSpriteClip,
        UnusedSpriteClips,
        Still,
        Movie,
        Project,
        Help,
        Find,
        Undo,
        Redo,
        Duplicate,
        Delete,
        All,
        Lock,
        Hide,
        Select,
        Move,
        Rotate,
        Scale,
        Focus,
        Perspective,
        Isometric,
        TopDown,
        ResetCamera,
        Maximize,
        Grid,
        Snap,
        Scene,
        Physics,
        Film,
        Simulate,
        Box,
        Sphere,
        Cylinder,
        Plane,
        PointLight,
        SpotLight,
        Well,
        Radial,
        Directional,
        Vortex,
        Key,
        Cut,
        Play
    };
    struct Entry {
        const char* label;
        const char* shortcut;
        Op op;
        bool enabled = true;
    };
    const bool object = (selection || fieldSelection) && workspace != 2;
    const bool camera = workspace != 2 || !selection;
    auto* sprite = workspace == 0 && chosen.size() == 1 ? find(scene, selection) : nullptr;
    const bool sheet = sprite && !sprite->locked && sprite->shape == Shape::Sprite;
    Entry commands[] = {
        {"New scene", "Ctrl N", Op::New},
        {"Open scene…", "Ctrl O", Op::Open},
        {"Save scene", "Ctrl S", Op::Save},
        {"Save as…", "Ctrl Shift S", Op::SaveAs},
        {"Import model, image or audio…", "Ctrl I", Op::Import},
        {"Reload linked visuals", "", Op::Reload},
        {"Input actions…", "", Op::Actions},
        {"Show input responses", "", Op::Responses, workspace != 2 && selection && chosen.size() == 1},
        {"New sprite clip…", "", Op::NewSpriteClip, sheet},
        {"Edit sprite sheet…", "", Op::EditSpriteClip, sheet && sprite->spriteClip != 0},
        {"Unused sprite clips…", "", Op::UnusedSpriteClips, workspace == 0 && !scene.spriteClips.empty()},
        {"Export frame as PNG…", "Ctrl E", Op::Still},
        {"Export movie as MP4…", "", Op::Movie},
        {"Export portable project…", "", Op::Project},
        {"Find object", "Ctrl F", Op::Find},
        {"Select all matches", "Ctrl A", Op::All, workspace != 2},
        {"Undo", "Ctrl Z", Op::Undo, !history.empty()},
        {"Redo", "Ctrl Y", Op::Redo, !future.empty()},
        {"Duplicate selection", "Ctrl D", Op::Duplicate, object},
        {"Delete selection", "Delete", Op::Delete, object},
        {"Lock or unlock selection", "Ctrl L", Op::Lock, selection != 0},
        {fieldSelection ? "Enable or disable field" : "Hide or show selection", "H", Op::Hide, object},
        {"Select tool", "Q", Op::Select},
        {"Move tool", "W", Op::Move},
        {"Rotate tool", "E", Op::Rotate},
        {"Scale tool", "R", Op::Scale},
        {"Frame selection", "F", Op::Focus},
        {"Perspective camera", "", Op::Perspective, camera && scene.dimension != Dimension::Flat},
        {"Isometric camera", "", Op::Isometric,
         camera && supportsView(scene.dimension, CameraView::Isometric)},
        {"Top-down camera", "", Op::TopDown, camera && supportsView(scene.dimension, CameraView::TopDown)},
        {"Reset camera", "", Op::ResetCamera, camera},
        {"Maximize or restore viewport", "F11", Op::Maximize},
        {"Toggle grid", "G", Op::Grid},
        {"Toggle snapping", "X", Op::Snap},
        {"Add box", "", Op::Box},
        {"Add sphere", "", Op::Sphere},
        {"Add cylinder", "", Op::Cylinder},
        {"Add plane", "", Op::Plane},
        {"Add point light", "", Op::PointLight},
        {"Add spot light", "", Op::SpotLight},
        {"Add inverse-square field", "", Op::Well},
        {"Add radial field", "", Op::Radial},
        {"Add directional field", "", Op::Directional},
        {"Add vortex field", "", Op::Vortex},
        {"Scene workspace", "", Op::Scene},
        {"Physics workspace", "", Op::Physics},
        {"Cinematic workspace", "", Op::Film},
        {"Simulate physics", "F5", Op::Simulate},
        {"Play sequence", "Space", Op::Play, workspace == 2},
        {"Add key", "K", Op::Key, workspace == 2},
        {"Add cut", "Shift K", Op::Cut, workspace == 2},
        {"Keyboard controls", "F1", Op::Help}};
    if (I::IsWindowAppearing()) {
        commandIndex = 0;
        query.clear();
        I::SetKeyboardFocusHere();
    }
    char input[161]{};
    std::memcpy(input, query.data(), std::min(query.size(), sizeof(input) - 1));
    int delta = 0;
    auto navigate = [](ImGuiInputTextCallbackData* data) {
        *static_cast<int*>(data->UserData) = data->EventKey == ImGuiKey_UpArrow ? -1 : 1;
        return 0;
    };
    I::SetNextItemWidth(-1);
    bool enter = I::InputTextWithHint(
        "##search", "Search commands", input, sizeof(input),
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory, navigate, &delta);
    bool changedQuery = query != input;
    if (changedQuery) {
        commandIndex = 0;
        query = input;
    }
    std::vector<const Entry*> filtered;
    for (auto& option : commands) {
        if (!option.enabled)
            continue;
        std::string_view s(option.label);
        size_t start = 0;
        bool hits = true;
        while (start < query.size()) {
            auto end = query.find(' ', start);
            if (end == query.npos)
                end = query.size();
            if (start < end && std::search(
                                   s.begin(), s.end(), query.begin() + start, query.begin() + end,
                                   [](unsigned char a, unsigned char b) {
                                       return std::tolower(a) == std::tolower(b);
                                   }) == s.end()) {
                hits = false;
                break;
            }
            start = end + 1;
        }
        if (hits)
            filtered.push_back(&option);
    }
    I::BeginChild("Command results", {0, std::min(330.f, I::GetIO().DisplaySize.y - 200)});
    int activate = -1;
    if (filtered.empty())
        note("No commands match this search.");
    else {
        commandIndex = (commandIndex + delta + int(filtered.size())) % int(filtered.size());
        if (enter)
            activate = commandIndex;
        I::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, {0, .5f});
        for (int i = 0; i < int(filtered.size()); ++i) {
            auto& entry = *filtered[i];
            bool selected = i == commandIndex;
            if (I::Selectable(entry.label, selected, 0, {0, 26}))
                activate = i;
            auto rect = I::GetItemRectMax();
            const float baseline = (I::GetItemRectMin().y + rect.y - I::GetFontSize()) * .5f;
            I::GetWindowDrawList()->AddText({rect.x - 12 - I::CalcTextSize(entry.shortcut).x, baseline},
                                            ink(selected ? gold : muted), entry.shortcut);
            if (selected && (delta || changedQuery || I::IsWindowAppearing()))
                I::SetScrollHereY(.5f);
        }
        I::PopStyleVar();
    }
    I::EndChild();
    I::TextDisabled("Up/down to choose    •    Enter to run    •    Esc to close");
    if (activate < 0)
        return;
    I::CloseCurrentPopup();
    Op op = filtered[activate]->op;
    switch (op) {
    case Op::New:
        showNew = true;
        break;
    case Op::Open:
        open(choose(false, sceneFilter));
        break;
    case Op::Save:
        save(false);
        break;
    case Op::SaveAs:
        save(true);
        break;
    case Op::Import:
        import(choose(false, assetFilter));
        break;
    case Op::Actions:
        beginActionEdit();
        break;
    case Op::Responses:
        wideView = false;
        responsePanel.reveal = true;
        break;
    case Op::NewSpriteClip:
    case Op::EditSpriteClip:
        beginSpriteEdit(*sprite, op == Op::NewSpriteClip);
        break;
    case Op::UnusedSpriteClips:
        unusedClips.open = true;
        break;
    case Op::Reload:
        renderer.clearAssets();
        rigPath.clear();
        repaint = true;
        status = "Reloaded visual assets";
        break;
    case Op::Still:
        showStill = true;
        break;
    case Op::Movie:
        showExport = true;
        break;
    case Op::Project:
        showProject = true;
        break;
    case Op::Help:
        showHelp = true;
        break;
    case Op::Find:
        wideView = false;
        focusFilter = true;
        break;
    case Op::Undo:
        undo(false);
        break;
    case Op::Redo:
        undo(true);
        break;
    case Op::Duplicate:
        duplicate();
        break;
    case Op::Delete:
        remove();
        break;
    case Op::All:
        selectAll();
        break;
    case Op::Lock:
        setLocked(selection);
        break;
    case Op::Hide:
        fieldSelection ? toggleField() : setVisibility(selection);
        break;
    case Op::Select:
    case Op::Move:
    case Op::Rotate:
    case Op::Scale:
        switchWorkspace(0);
        tool = int(op) - int(Op::Select);
        break;
    case Op::Focus:
        focus();
        break;
    case Op::Perspective:
        setCameraView(CameraView::Free);
        break;
    case Op::Isometric:
        setCameraView(CameraView::Isometric);
        break;
    case Op::TopDown:
        setCameraView(CameraView::TopDown);
        break;
    case Op::ResetCamera:
        resetCamera();
        break;
    case Op::Maximize:
        wideView = !wideView;
        break;
    case Op::Grid:
        grid = !grid;
        repaint = true;
        break;
    case Op::Snap:
        snap = !snap;
        break;
    case Op::Scene:
    case Op::Physics:
    case Op::Film:
        wideView = false;
        switchWorkspace(int(op) - int(Op::Scene));
        break;
    case Op::Simulate:
        simulate();
        break;
    case Op::Box:
    case Op::Sphere:
    case Op::Cylinder:
    case Op::Plane:
        primitive(Shape(int(op) - int(Op::Box)));
        break;
    case Op::PointLight:
    case Op::SpotLight:
        addLight(op == Op::PointLight ? LightKind::Point : LightKind::Spot);
        break;
    case Op::Well:
    case Op::Radial:
    case Op::Directional:
    case Op::Vortex:
        addField(FieldKind(int(op) - int(Op::Well)));
        break;
    case Op::Play:
        toggleMovie();
        break;
    case Op::Key:
    case Op::Cut:
        key(op == Op::Cut);
        break;
    }
}
void Studio::renderShotPreview(bool lighting) {
    // Before screen() binds the viewport texture to ImGui, draw the requested
    // aspect once. Keep only the small color view alive across the resize.
    auto& tile = lighting ? lightingShot : shot;
    tile.pending = false;
    repaint = true;
    try {
        if (lighting) {
            // Keep the authored lens, camera keys, and selection intact, including on a failed draw.
            auto layered = scene;
            layered.dimension = Dimension::Layered;
            renderer.draw(layered, tile.width, tile.height, false);
        } else
            renderer.draw(workspace == 2 ? motion : scene, tile.width, tile.height, false);
        if (renderer.warning().empty()) {
            tile.texture = renderer.view();
            tile.stats = renderer.stats();
        } else
            tile.error = renderer.warning();
    } catch (const std::exception& e) {
        tile.error = e.what();
    }
}

void Studio::showShotPreview(ShotPreview& tile, int targetWidth, int targetHeight, float h, bool changing) {
    const float density = I::GetIO().DisplayFramebufferScale.x;
    const float w = width();
    // Reuse the thumbnail across presets with the same aspect. Use exact integer
    // multiples when possible, including every standard portrait and landscape size.
    const int maxW = std::min({int((w - 6) * density), 768, viewWidth - 1});
    const int maxH = std::min({int(h * density), 360, viewHeight - 1});
    const int ratio = std::gcd(targetWidth, targetHeight);
    const int x = targetWidth / ratio, y = targetHeight / ratio;
    const int multiples = std::min(maxW / x, maxH / y);
    // Projection fixes the vertical field of view. For a custom, irreducible
    // ratio, round the width up and trim the extra columns symmetrically.
    const int pixelsY = multiples ? y * multiples : std::min(maxH, maxW * y / x);
    const int pixelsX = (pixelsY * x + y - 1) / y;
    const bool narrow = pixelsX < 2 || pixelsY < 2;
    if (narrow)
        tile = {};
    const bool same = tile.width == pixelsX && tile.height == pixelsY && tile.revision == revision;
    if (!changing && !same && !narrow) {
        tile = {};
        tile.width = pixelsX;
        tile.height = pixelsY;
        tile.pending = true;
        tile.revision = revision;
    }
    const auto p = I::GetCursorScreenPos();
    auto* dl = I::GetWindowDrawList();
    dl->AddRectFilled(p, {p.x + w, p.y + h}, ink(bg), 4);
    if (!narrow && same && tile.texture) {
        const float factor = std::min((w - 6) / targetWidth, h / targetHeight);
        const float iw = targetWidth * factor, ih = targetHeight * factor;
        ImVec2 a{p.x + (w - iw) * .5f, p.y + (h - ih) * .5f};
        const float crop = .5f * (1.f - float(pixelsY * x) / (pixelsX * y));
        dl->AddImage((ImTextureID)tile.texture.Get(), a, {a.x + iw, a.y + ih}, {crop, 0}, {1 - crop, 1});
    } else {
        const char* message = narrow               ? "Aspect too narrow for a preview"
                              : changing           ? "Release to update the preview"
                              : tile.error.empty() ? "Preparing preview…"
                                                   : "Preview unavailable";
        const auto size = I::CalcTextSize(message);
        dl->AddText({p.x + (w - size.x) * .5f, p.y + (h - size.y) * .5f}, ink(muted), message);
    }
    I::Dummy({w, h});
    if (same && !tile.error.empty())
        hint(tile.error.c_str());
}

void Studio::modals() {
    auto launch = [&](const char* title, bool& request) {
        if (request) {
            I::OpenPopup(title);
            request = false;
        }
    };
    auto modal = [&](const char* title, float preferredWidth = 440.f) {
        auto d = I::GetIO().DisplaySize;
        I::SetNextWindowPos({d.x * .5f, d.y * .5f}, ImGuiCond_Appearing, {.5f, .5f});
        I::SetNextWindowSize({std::min(preferredWidth, d.x - 24), 0});
        I::SetNextWindowSizeConstraints({0, 0}, {d.x - 24, d.y - 24});
        return I::BeginPopupModal(title, nullptr,
                                  ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize);
    };
    auto close = []() { I::CloseCurrentPopup(); };
    bool esc = I::IsKeyPressed(ImGuiKey_Escape, false);
    launch("New scene", showNew);
    launch("Keyboard & controls", showHelp);
    launch("Export movie", showExport);
    launch("Export frame", showStill);
    launch("Portable project", showProject);
    launch("Input actions", showActions);
    launch("2.5D lighting preview", showLighting);
    launch("Commands", showCommands);
    launch("Sprite sheet", showSprite);
    launch("Unused sprite clips", unusedClips.open);
    spriteDialog();
    unusedClipDialog();
    projectDialog();
    actionDialog();
    if (modal("Commands")) {
        if (esc)
            close();
        else
            palette();
        I::EndPopup();
    }
    const float previewHeight = std::clamp(I::GetIO().DisplaySize.y - 242.f, 120.f, 320.f);
    const float previewWidth =
        std::clamp(34.f + previewHeight * viewWidth / std::max(1, viewHeight), 478.f, 700.f);
    if (modal("2.5D lighting preview", previewWidth)) {
        note("Your scene stays in 2D. Sprites remain unlit in this preview.");
        showShotPreview(lightingShot, std::max(1, viewWidth), std::max(1, viewHeight), previewHeight);
        if (lightingShot.texture) {
            lightStats(lightingShot.stats);
            if (lightingShot.stats.visible == 0)
                note("Aim the light at a visible surface to see its effect.");
        } else if (!lightingShot.error.empty())
            note(lightingShot.error.c_str());
        else
            I::Dummy({width(), I::GetTextLineHeight()});
        if (button("Back to 2D", -1, 1) || esc)
            close();
        I::EndPopup();
    } else if (lightingShot.width)
        lightingShot = {};
    if (modal("Export frame")) {
        static const char* presets[] = {"640 × 360",   "1280 × 720",  "1920 × 1080",
                                        "2560 × 1440", "3840 × 2160", "1080 × 1920",
                                        "1080 × 1080", "Viewport",    "Custom"};
        constexpr int widths[] = {640, 1280, 1920, 2560, 3840, 1080, 1080};
        constexpr int heights[] = {360, 720, 1080, 1440, 2160, 1920, 1080};
        label("Resolution");
        if (choice("##preset", stillPreset, presets)) {
            if (stillPreset < 7) {
                stillWidth = widths[stillPreset];
                stillHeight = heights[stillPreset];
            }
        }
        if (stillPreset == 7) {
            stillWidth = viewWidth;
            stillHeight = viewHeight;
        }
        if (integer("Width", stillWidth, 1, 8192))
            stillPreset = 8;
        const bool editingWidth = I::IsItemActive();
        if (integer("Height", stillHeight, 1, 8192))
            stillPreset = 8;
        const bool changing = editingWidth || I::IsItemActive();
        if (workspace == 2)
            I::Text("Sequence    /    %.3f s", time);
        else
            I::TextUnformatted("Scene camera");
        const bool allowed = stillWidth > 0 && stillHeight > 0 && stillWidth <= 8192 && stillHeight <= 8192 &&
                             uint64_t(stillWidth) * stillHeight <= 16777216;
        if (allowed) {
            showShotPreview(shot, stillWidth, stillHeight, 180, changing);
            note("Framing preview. The full-size PNG omits grids and editor overlays.");
        } else {
            shot = {};
            I::Dummy({width(), 180});
            txt(rose, "Choose up to 8,192 pixels per side and 16 MP total.");
        }
        if (button("Cancel", 96, 3) || esc)
            close();
        I::SameLine();
        I::BeginDisabled(!allowed);
        if (button("Choose destination…", -1, 2)) {
            auto file = choose(true, L"PNG image\0*.png\0\0", L"png");
            if (!file.empty()) {
                pendingPNG = file;
                close();
            }
        }
        I::EndDisabled();
        I::EndPopup();
    } else if (shot.width)
        shot = {};
    if (modal("New scene")) {
        static Dimension d;
        static Style style;
        static std::string name;
        if (I::IsWindowAppearing()) {
            d = scene.dimension;
            style = scene.style;
            name = "Untitled";
        }
        txt(muted, "Scene name");
        edit("##title", name, "Untitled");
        label("Dimension");
        choice("##d", d, dimensions);
        label("Style");
        choice("##s", style, styles);
        note("Start with an empty scene. Change the projection, mesh detail and rendering settings as you "
             "work.");
        if (button("Cancel", 105, 3) || esc)
            close();
        I::SameLine();
        if (button("Create scene", -1, 2) && mayClose()) {
            Scene s;
            s.dimension = d;
            s.style = style;
            s.camera = defaultCamera(d);
            s.name = name.empty() ? "Untitled" : name;
            loaded(std::move(s), {});
            close();
        }
        I::EndPopup();
    }
    if (modal("Keyboard & controls")) {
        section("Viewport");
        note("Left click to pick. Middle drag pans and the wheel zooms. Right drag orbits in Perspective "
             "and pans in 2D or a fixed view.");
        note("Use the view menu beside Maximize or select Scene camera. Isometric works in 2.5D and 3D. "
             "Top-down looks at the XZ ground in 3D. Perspective restores the orbit angle.");
        note("Q selects, W moves, E rotates and R scales. Use F to frame the selection, G for grid and F11 "
             "for full view.");
        note("In a fixed view, drag on the XZ ground in 3D or along the XY layer in 2.5D. "
             "Hold Shift to move along Y in Perspective or a fixed 3D view.");
        section("Editing");
        note("Ctrl + P opens commands. Ctrl + F searches the hierarchy. Ctrl + click toggles selection. "
             "Shift + click selects a range. Drag across empty space with Q to select centers.");
        note("H hides or shows, Ctrl + L locks or unlocks. X toggles snapping. Right-click the magnet to "
             "edit step sizes. Esc cancels an active transform.");
        note("Ctrl + E exports a PNG of the current shot.");
        note("Ctrl + N / O / S    New, open or save a scene\nCtrl + I    Import a model, sprite or audio "
             "file\nCtrl + D    Duplicate object     •     Delete    Remove\nCtrl + Z / Y    Undo or redo    "
             " •     Esc    Stop");
        note("Drag a numeric field or Ctrl + click to type. Vector fields follow X, Y, Z order. Scene units "
             "are meters.");
        section("Simulation and cinematics");
        note("F5 starts or stops simulation on a copy. F6 pauses or resumes. F7 advances one paused tick.");
        if (simulationBound("Space"))
            note("Space controls a scene action during simulation. Use F6 to pause.");
        else
            note("Space also pauses or resumes when unassigned.");
        note("File > Input actions assigns buttons. Select a dynamic body and add an input response. "
             "While editing, the same keys keep their editor shortcuts.");
        note("In Cinematic, select Scene camera or an object. Press K to store the pose before scrubbing. "
             "Shift + K creates a cut. Switching camera views between keys also creates a cut. "
             "Space previews the sequence without action responses.");
        if (button("Done", -1, 1) || esc)
            close();
        I::EndPopup();
    }
    if (modal("Export movie")) {
        static const char* sizes[] = {"852 x 480", "1280 x 720", "1920 x 1080", "2560 x 1440", "3840 x 2160"};
        static const char* rates[] = {"24 fps", "30 fps", "60 fps"};
        constexpr int hz[] = {24, 30, 60}, h[] = {480, 720, 1080, 1440, 2160};
        label("Resolution");
        choice("##resolution", output, sizes);
        label("Frame rate");
        choice("##fps", fpsIndex, rates);
        I::Text("Duration  %.2f s    /    %zu camera keys    /    %zu clips", scene.duration,
                scene.keys.size(), scene.audio.size());
        note("H.264 MP4 with AAC for imported audio. Camera and object tracks use the sequence timeline. "
             "Physics "
             "simulation and editor overlays are excluded. Encoder availability depends on the device.");
        if (button("Cancel", 96, 3) || esc)
            close();
        I::SameLine();
        if (button("Choose destination...", -1, 2)) {
            auto file = choose(true, movieFilter, L"mp4");
            if (!file.empty()) {
                close();
                try {
                    if (_wcsicmp(fs::path(wide(file)).extension().c_str(), L".mp4") != 0)
                        throw std::runtime_error("Please use .mp4 for movies.");
                    validate(scene);
                    if (referencesAsset(scene, file))
                        throw std::runtime_error("Choose a new filename. This one is linked to the scene.");
                    audio();
                    preview = scene;
                    writer = std::make_unique<MovieWriter>(file, h[output] * 16 / 9 & ~1, h[output],
                                                           hz[fpsIndex], scene.audio);
                    exportIndex = 0;
                    frameCount = int(std::ceil(scene.duration * hz[fpsIndex]));
                    moviePath = file;
                    status = "Exporting";
                } catch (const std::exception& e) {
                    alert(e.what());
                }
            }
        }
        I::EndPopup();
    }
    if (writer && !I::IsPopupOpen("Rendering"))
        I::OpenPopup("Rendering");
    if (modal("Rendering")) {
        if (!writer)
            close();
        else {
            I::ProgressBar(float(exportIndex) / frameCount, {-1, 12}, "");
            I::Text("Frame %d of %d", exportIndex, frameCount);
            if (button("Cancel render", -1, 1) || esc) {
                writer.reset();
                repaint = true;
                preview = {};
                status = "Export canceled";
                close();
            }
        }
        I::EndPopup();
    }
    if (!error.empty() && !I::IsPopupOpen("Meridian notice"))
        I::OpenPopup("Meridian notice");
    if (modal("Meridian notice")) {
        note(error.c_str());
        if (button("Close", -1, 1) || esc) {
            error.clear();
            close();
        }
        I::EndPopup();
    }
}
} // namespace meridian
