#include "editor/controls.hpp"
#include <cctype>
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
        Still,
        Movie,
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
    const bool object = selection != 0 && workspace != 2;
    Entry commands[] = {{"New scene", "Ctrl N", Op::New},
                        {"Open scene…", "Ctrl O", Op::Open},
                        {"Save scene", "Ctrl S", Op::Save},
                        {"Save as…", "Ctrl Shift S", Op::SaveAs},
                        {"Import model, image or audio…", "Ctrl I", Op::Import},
                        {"Reload linked visuals", "", Op::Reload},
                        {"Export frame as PNG…", "Ctrl E", Op::Still},
                        {"Export movie as MP4…", "", Op::Movie},
                        {"Find object", "Ctrl F", Op::Find},
                        {"Select all matches", "Ctrl A", Op::All, workspace != 2},
                        {"Undo", "Ctrl Z", Op::Undo, !history.empty()},
                        {"Redo", "Ctrl Y", Op::Redo, !future.empty()},
                        {"Duplicate selection", "Ctrl D", Op::Duplicate, object},
                        {"Delete selection", "Delete", Op::Delete, object},
                        {"Lock or unlock selection", "Ctrl L", Op::Lock, selection != 0},
                        {"Hide or show selection", "H", Op::Hide, selection != 0},
                        {"Select tool", "Q", Op::Select},
                        {"Move tool", "W", Op::Move},
                        {"Rotate tool", "E", Op::Rotate},
                        {"Scale tool", "R", Op::Scale},
                        {"Frame selection", "F", Op::Focus},
                        {"Maximize or restore viewport", "F11", Op::Maximize},
                        {"Toggle grid", "G", Op::Grid},
                        {"Toggle snapping", "X", Op::Snap},
                        {"Add box", "", Op::Box},
                        {"Add sphere", "", Op::Sphere},
                        {"Add cylinder", "", Op::Cylinder},
                        {"Add plane", "", Op::Plane},
                        {"Add point light", "", Op::PointLight},
                        {"Add spot light", "", Op::SpotLight},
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
        for (int i = 0; i < int(filtered.size()); ++i) {
            auto& entry = *filtered[i];
            bool selected = i == commandIndex;
            if (I::Selectable(entry.label, selected, 0, {0, 26}))
                activate = i;
            auto rect = I::GetItemRectMax();
            I::GetWindowDrawList()->AddText({rect.x - 12 - I::CalcTextSize(entry.shortcut).x, rect.y - 26},
                                            ink(selected ? gold : muted), entry.shortcut);
            if (selected && (delta || changedQuery || I::IsWindowAppearing()))
                I::SetScrollHereY(.5f);
        }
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
        setVisibility(selection);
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
    case Op::Play:
        toggleMovie();
        break;
    case Op::Key:
    case Op::Cut:
        key(op == Op::Cut);
        break;
    }
}
void Studio::modals() {
    auto launch = [&](const char* title, bool& request) {
        if (request) {
            I::OpenPopup(title);
            request = false;
        }
    };
    auto modal = [&](const char* title) {
        auto d = I::GetIO().DisplaySize;
        I::SetNextWindowPos({d.x * .5f, d.y * .5f}, ImGuiCond_Appearing, {.5f, .5f});
        I::SetNextWindowSize({std::min(440.f, d.x - 24), 0});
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
    launch("Commands", showCommands);
    if (modal("Commands")) {
        if (esc)
            close();
        else
            palette();
        I::EndPopup();
    }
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
        if (integer("Height", stillHeight, 1, 8192))
            stillPreset = 8;
        if (workspace == 2)
            I::Text("Sequence    /    %.3f s", time);
        else
            I::TextUnformatted("Scene camera");
        note("Lossless PNG with no grid, selection outlines or editing controls. Change the aspect ratio to "
             "reframe the shot.");
        bool allowed = stillWidth > 0 && stillHeight > 0 && uint64_t(stillWidth) * stillHeight <= 16777216;
        if (!allowed)
            txt(rose, "Choose up to 16 megapixels.");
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
    }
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
        section("VIEWPORT");
        note("Left click to pick. Right drag to orbit, middle drag to pan, wheel to zoom. In 2D either drag "
             "pans.");
        note("Q selects, W moves, E rotates and R scales. Drag the object to transform it. Hold Shift while "
             "moving for vertical motion. Use F to frame the selection, G for grid and F11 for full view.");
        section("EDITING");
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
        section("SIMULATION AND CINEMATICS");
        note("F5 runs physics on a copy. Space pauses or resumes. In Cinematic, select the camera or an "
             "object, set a pose and press K to store it. Shift + K creates a cut. Space previews.");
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
