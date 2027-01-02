#include "editor/controls.hpp"
#include "engine/camera.hpp"
#include "engine/files.hpp"
#include "engine/movie_clock.hpp"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numeric>
namespace meridian {
using namespace controls;
namespace {
constexpr const char* movieRates[] = {"24 fps", "30 fps", "60 fps"};
constexpr const char* movieSizes[] = {"852 × 480", "1280 × 720", "1920 × 1080", "2560 × 1440", "3840 × 2160"};

bool lensControl(int& samples) {
    integer("Lens samples", samples, minLensSamples, maxLensSamples);
    hint("Views across the aperture at each instant. More samples smooth defocus and take longer.");
    return I::IsItemActive();
}

// Share a row with Motion blur (or Scene camera) while keeping this control
// available for unkeyed stills and for a closed shutter.
bool spatialControl(int& samples) {
    struct Option {
        int count;
        const char* text;
    };
    constexpr Option options[] = {{1, "1×"}, {4, "4×"}, {8, "8×"}, {16, "16×"}};
    const char* preview = "?";
    for (auto option : options)
        if (samples == option.count)
            preview = option.text;
    const float right = I::GetCursorPosX() + width();
    const float last = I::GetItemRectMax().x - I::GetWindowPos().x;
    const float combo =
        std::max(80.f, I::GetFrameHeight() + 2 * I::GetStyle().FramePadding.x + I::CalcTextSize("16×").x + 2);
    const char* caption = "AA";
    for (auto label : {"Antialiasing", "Edge AA"})
        if (right - last >= combo + I::CalcTextSize(label).x + 20) {
            caption = label;
            break;
        }
    I::SameLine(right - combo - 8 - I::CalcTextSize(caption).x);
    I::AlignTextToFramePadding();
    txt(muted, caption);
    I::SameLine(0, 8);
    I::SetNextItemWidth(-1);
    // Escape dismisses the list before it can dismiss the export dialog.
    auto* state = I::GetStateStorage();
    const auto open = I::GetID("##spatialMenuFrame");
    const bool dismissed =
        I::IsKeyPressed(ImGuiKey_Escape, false) && state->GetInt(open, -2) == I::GetFrameCount() - 1;
    if (I::BeginCombo("##spatialSamples", preview)) {
        state->SetInt(open, I::GetFrameCount());
        for (auto option : options) {
            I::PushID(option.count);
            if (I::Selectable(option.text, samples == option.count)) {
                samples = option.count;
                state->SetInt(open, -2);
            }
            if (samples == option.count)
                I::SetItemDefaultFocus();
            I::PopID();
        }
        I::EndCombo();
    } else if (I::IsItemHovered() || (I::IsItemFocused() && I::GetIO().NavVisible)) {
        I::SetTooltip("Antialiasing samples each pixel at several positions.\n"
                      "1× keeps pixel art crisp. Higher counts smooth edges and take longer.\n"
                      "Views per frame = motion samples × lens samples × antialiasing.");
    }
    return dismissed;
}

void viewWarning(int times, int lens, int spatial) {
    if (spatial == 1) {
        I::TextColored(color(rose), "%d × %d = %d views    /    Limit %d", times, lens, times * lens,
                       maxExposureViews);
        note("Reduce motion or lens samples to continue.");
        return;
    }
    I::PushTextWrapPos(0);
    I::TextColored(color(rose), "%d × %d × %d = %d views  /  Limit %d", times, lens, spatial,
                   times * lens * spatial, maxExposureViews);
    I::PopTextWrapPos();
    note(times == 1  ? "Reduce lens samples or antialiasing."
         : lens == 1 ? "Reduce motion samples or antialiasing."
                     : "Reduce motion, lens or antialiasing samples.");
}

void exposureCost(int draws, float angle, int fps, bool movie, int lens, int spatial) {
    if (spatial > 1)
        I::TextColored(color(gold), "%s%d views%s   /   %d× AA", draws > 1 || lens > 1 ? "Up to " : "",
                       draws * lens * spatial, movie ? " per frame" : "", spatial);
    else if (lens > 1 && draws > 1)
        I::TextColored(color(gold), "Up to %d views%s   /   %.2f ms exposure", draws * lens,
                       movie ? " per frame" : "", 1000. * angle / (360. * fps));
    else if (lens > 1)
        I::TextColored(color(gold), "Up to %d lens views%s", lens, movie ? " per frame" : "");
    else if (draws == 1)
        txt(gold, movie ? "Sharp frames    /    1 render per frame" : "Sharp frame    /    1 render");
    else
        I::TextColored(color(gold), "%d renders%s    /    up to %.2f ms exposure", draws,
                       movie ? " per frame" : "", 1000. * angle / (360. * fps));
}
} // namespace

bool Studio::protectedOutput(const std::string& file) const {
    if (referencesAsset(scene, file))
        return true;
    if (path.empty())
        return false;
    const auto source = localFile(path), target = localFile(file);
    if (samePath(source, target))
        return true;
    // A fresh output has no file identity. Access errors must still stop the write.
    if (!fs::exists(fs::symlink_status(target)) || !fs::exists(fs::symlink_status(source)))
        return false;
    std::error_code ec;
    const bool alias = fs::equivalent(target, source, ec);
    if (ec)
        throw std::runtime_error(
            "Cannot check whether the destination is the open scene. Choose another file.");
    return alias;
}

bool Studio::startMovie(const std::string& file) {
    if (file.empty() || writer || playing || simulating || !pendingPNG.empty() || project.active ||
        actionEdit.active || spriteEdit.entity)
        return false;
    try {
        if (!hasExtension(localFile(file), ".mp4"))
            throw std::runtime_error("Please use .mp4 for movies.");
        validate(scene);
        if (protectedOutput(file))
            throw std::runtime_error("Choose a new filename. This file belongs to the scene.");
        if (output < 0 || output >= int(std::size(movieHeights)) || fpsIndex < 0 ||
            fpsIndex >= int(std::size(movieHz)))
            throw std::runtime_error("Choose a supported resolution and frame rate.");
        const int h = movieHeights[output], fps = movieHz[fpsIndex];
        moviePlan = ShutterPlan(scene, fps, movieShutter.settings());
        movieUsesLens = hasAperture(scene);
        audio();
        preview = scene;
        writer = std::make_unique<MovieWriter>(file, h * 16 / 9 & ~1, h, fps, scene.audio, scene.duration);
        exportIndex = 0;
        savingMovie = false;
        frameCount = movieFrameCount(scene.duration, fps);
        moviePath = file;
        status = "Exporting";
        return true;
    } catch (const std::exception& e) {
        writer.reset();
        moviePlan = {};
        preview = {};
        moviePath.clear();
        exportIndex = frameCount = 0;
        alert(e.what());
        return false;
    }
}

bool Studio::shutterControls(ShutterControls& shutter, bool available) {
    bool on = available && shutter.enabled;
    I::BeginDisabled(!available);
    {
        FieldBorder border;
        if (I::Checkbox("Motion blur", &on))
            shutter.enabled = on;
    }
    I::EndDisabled();
    hint(available ? "Combine timed samples of the recorded sequence. Exposure stops at cuts."
                   : "Choose Recorded sequence to enable motion blur.");
    const bool dismissing = spatialControl(shutter.spatialSamples);
    I::BeginDisabled(!on);
    integer("Samples", shutter.samples, 1, 32);
    const bool editingSamples = I::IsItemActive();
    hint("More samples smooth moving edges and take more work. One sample stops motion blur.");
    const auto previous = shutter.angle;
    number("Shutter angle", shutter.angle, 1, 0, 360, "%.1f°");
    const bool editingAngle = I::IsItemActive();
    if (!std::isfinite(shutter.angle))
        shutter.angle = previous;
    hint("180° exposes half a frame interval. 360° uses the full interval. 0° stops motion blur.");
    I::EndDisabled();
    return editingSamples || editingAngle || dismissing;
}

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
        Performance,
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
        PivotCenter,
        PivotIndividual,
        Taper,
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
    const bool pivot = workspace != 2 && !drag.mode && !viewMoved && !simulating && !playing && !writer;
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
        {"Pivot  /  Selection center", individualOrigins ? "" : "Active", Op::PivotCenter, pivot},
        {"Pivot  /  Individual origins", individualOrigins ? "Active" : "", Op::PivotIndividual, pivot},
        {"Edit box face taper", "", Op::Taper, taperBox() != nullptr},
        {"Frame selection", "F", Op::Focus},
        {"Perspective camera", "", Op::Perspective, camera && scene.dimension != Dimension::Flat},
        {"Isometric camera", "", Op::Isometric,
         camera && supportsView(scene.dimension, CameraView::Isometric)},
        {"Top-down camera", "", Op::TopDown, camera && supportsView(scene.dimension, CameraView::TopDown)},
        {"Reset camera", "", Op::ResetCamera, camera},
        {"Maximize or restore viewport", "F11", Op::Maximize},
        {renderer.profiling() ? "Close performance view" : "Show performance view", "", Op::Performance,
         canProfile()},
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
    constexpr auto keys = "Up/down to choose    •    Enter to run    •    Esc to close";
    I::TextDisabled("%s", I::CalcTextSize(keys).x <= width()
                              ? keys
                              : "Up/down to choose  •  Enter to run  •  Esc to close");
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
        if (renderer.profiling())
            togglePerformance();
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
    case Op::PivotCenter:
    case Op::PivotIndividual:
        setIndividualOrigins(op == Op::PivotIndividual);
        break;
    case Op::Taper:
        if (renderer.profiling())
            togglePerformance();
        beginTaper();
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
    case Op::Performance:
        togglePerformance();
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
            // Match the sharp viewport and keep the temporary lighting tile out of its history.
            layered.camera.apertureMm = 0;
            renderer.drawStill(layered, tile.width, tile.height);
        } else if (tile.sampling.recorded && workspace == 2 && recordedFrame) {
            drawRecordedFrame(tile.width, tile.height);
        } else
            renderer.drawStill(workspace == 2 ? motion : scene, tile.width, tile.height,
                               frameShutter.lensSamples, tile.sampling.spatialSamples);
        if (renderer.warning().empty()) {
            tile.texture = renderer.view();
            tile.stats = renderer.stats();
        } else
            tile.error = renderer.warning();
    } catch (const std::exception& e) {
        tile.error = e.what();
    }
}

void Studio::showShotPreview(ShotPreview& tile, int targetWidth, int targetHeight, float h, bool changing,
                             int lensSamples) {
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
    ShotSampling sampling;
    if (&tile == &shot) {
        sampling.time = workspace == 2 ? time : 0;
        sampling.recorded = workspace == 2 && recordedFrame;
        sampling.lensSamples = lensSamples;
        sampling.spatialSamples = frameShutter.spatialSamples;
        if (!sampling.recorded && lensSamples > 1) {
            const auto& camera = workspace == 2 ? motion.camera : scene.camera;
            sampling.apertureMm = camera.apertureMm;
            sampling.focusMeters = camera.focusMeters;
        }
        // Disabled blur, one sample and a zero angle all render the playhead once.
        if (sampling.recorded && frameShutter.draws() > 1) {
            sampling.samples = frameShutter.draws();
            sampling.angle = frameShutter.angle;
            sampling.fps = movieHz[fpsIndex];
        }
    }
    if (narrow)
        tile = {};
    const bool same = tile.width == pixelsX && tile.height == pixelsY && tile.revision == revision &&
                      tile.sampling == sampling;
    if (!changing && !same && !narrow) {
        tile = {};
        tile.width = pixelsX;
        tile.height = pixelsY;
        tile.pending = true;
        tile.revision = revision;
        tile.sampling = sampling;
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
    auto modal = [&](const char* title, float preferredWidth = 440.f, float preferredHeight = 0.f) {
        auto d = I::GetIO().DisplaySize;
        const bool fixed = preferredHeight > 0;
        I::SetNextWindowPos({d.x * .5f, d.y * .5f}, fixed ? ImGuiCond_Always : ImGuiCond_Appearing,
                            {.5f, .5f});
        I::SetNextWindowSize({std::min(preferredWidth, d.x - 24), preferredHeight});
        I::SetNextWindowSizeConstraints({0, 0}, {d.x - 24, d.y - 24});
        return I::BeginPopupModal(title, nullptr,
                                  ImGuiWindowFlags_NoResize |
                                      (fixed ? ImGuiWindowFlags_NoMove : ImGuiWindowFlags_AlwaysAutoResize));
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
    const bool cinematic = workspace == 2;
    const bool pixelArt = scene.style == Style::Pixel16 || scene.style == Style::Pixel32;
    const bool poseLens = usesAperture(scene.dimension, cinematic ? motion.camera : scene.camera);
    const bool recordedLens = cinematic && I::IsPopupOpen("Export frame") && hasAperture(scene);
    // Keep the source radio buttons and footer stationary when the two cameras differ.
    const float extra = poseLens || recordedLens ? 40.f : 0.f;
    if (modal("Export frame", cinematic ? 688.f : 440.f, cinematic ? 432.f + extra : 0.f)) {
        static const char* presets[] = {"640 × 360",   "1280 × 720",  "1920 × 1080",
                                        "2560 × 1440", "3840 × 2160", "1080 × 1920",
                                        "1080 × 1080", "Viewport",    "Custom"};
        constexpr int widths[] = {640, 1280, 1920, 2560, 3840, 1080, 1080};
        constexpr int heights[] = {360, 720, 1080, 1440, 2160, 1920, 1080};
        // Sampling the recorded timeline must be an explicit choice on each export.
        if (I::IsWindowAppearing() || !cinematic)
            recordedFrame = false;
        if (cinematic) {
            I::SetCursorPos({14, 42});
            {
                FieldBorder border;
                if (I::RadioButton("Current pose", !recordedFrame))
                    recordedFrame = false;
                I::SameLine(180);
                if (I::RadioButton("Recorded sequence", recordedFrame))
                    recordedFrame = true;
            }
            I::SameLine(497);
            I::Text("Playhead    %.3f s", time);
            note(recordedFrame
                     ? "Uses timeline keys. Unkeyed changes stay in the editor."
                     : "Includes changes you have not keyed. Choose Recorded sequence for motion blur.");
            I::SetCursorPos({14, 110});
            I::BeginChild("Frame settings", {282, 270 + extra});
        }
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
        bool changing = editingWidth || I::IsItemActive();
        const bool optics = recordedFrame ? recordedLens : poseLens;
        if (cinematic) {
            I::Separator();
            I::SetCursorPosY(117);
            changing |= shutterControls(frameShutter, recordedFrame);
            I::BeginDisabled(!recordedFrame || !frameShutter.enabled);
            label("Movie rate");
            choice("##frameRate", fpsIndex, movieRates);
            I::EndDisabled();
            hint("Shared with Export movie. The frame rate sets the exposure interval.");
        } else {
            I::AlignTextToFramePadding();
            I::TextUnformatted("Scene camera");
            changing |= spatialControl(frameShutter.spatialSamples);
        }
        if (optics)
            changing |= lensControl(frameShutter.lensSamples);
        if (cinematic) {
            I::EndChild();
            I::SameLine(0, 14);
            I::BeginChild("Frame preview", {0, 270 + extra});
        }
        const int requested = recordedFrame ? frameShutter.draws() : 1;
        const int lens = optics ? frameShutter.lensSamples : 1;
        const int spatial = frameShutter.spatialSamples;
        const bool overBudget = requested * lens * spatial > maxExposureViews;
        const bool allowed = !overBudget && stillWidth > 0 && stillHeight > 0 && stillWidth <= 8192 &&
                             stillHeight <= 8192 && uint64_t(stillWidth) * stillHeight <= 16777216;
        if (allowed) {
            showShotPreview(shot, stillWidth, stillHeight, 180, changing, lens);
            if (cinematic || optics) {
                const bool rendered = !changing && shot.texture && !shot.pending;
                const int draws = rendered ? int(shot.stats.exposureSamples) : requested;
                if ((optics || spatial > 1) && rendered)
                    I::TextColored(color(gold), "%u %s    /    %d %s", shot.stats.exposureViews,
                                   shot.stats.exposureViews == 1 ? "view" : "views", draws,
                                   draws == 1 ? "instant" : "instants");
                else
                    exposureCost(draws, frameShutter.angle, movieHz[fpsIndex], false, lens, spatial);
                if (!shot.error.empty()) {
                    txt(rose, "Preview unavailable. Hover for details.");
                    hint(shot.error.c_str());
                } else if (spatial > 1) {
                    if (pixelArt)
                        note("1× keeps pixel art crisp.");
                    else
                        I::TextColored(color(muted), "Preview and PNG use %d× antialiasing.", spatial);
                    if (draws > 1)
                        I::TextColored(color(muted), "Up to %.2f ms exposure before cuts.",
                                       1000. * frameShutter.angle / (360. * movieHz[fpsIndex]));
                    else if (requested > 1)
                        note("The shutter uses a single instant here.");
                    else if (optics && rendered && shot.stats.lensSamples == 1)
                        note("The lens is inactive at this instant.");
                } else if (optics) {
                    if (rendered && shot.stats.lensSamples == 1)
                        note("This pose is sharp. Only perspective poses with an open aperture use lens "
                             "samples.");
                    else
                        note("The preview and PNG use the same lens sampling. More samples smooth blurred "
                             "edges.");
                    if (draws > 1)
                        I::TextColored(color(muted), "Up to %.2f ms exposure before cuts.",
                                       1000. * frameShutter.angle / (360. * movieHz[fpsIndex]));
                } else if (draws > 1) {
                    note("The preview uses the same exposure as the PNG. Cuts and sequence ends limit "
                         "exposure.");
                } else if (requested > 1) {
                    note("No exposure interval remains at this time. The PNG uses the exact recorded pose.");
                } else if (recordedFrame && frameShutter.enabled) {
                    note("Motion blur needs at least two samples and a shutter angle above 0°.");
                } else
                    note(pixelArt ? "1× keeps pixel art crisp."
                                  : "The full-size PNG omits grids and editor overlays.");
            } else {
                I::TextColored(color(gold), "%d %s", spatial, spatial == 1 ? "view" : "views");
                I::SameLine(0, 12);
                note(pixelArt ? "1× keeps pixel art crisp." : "PNG omits grids and editor overlays.");
            }
        } else if (overBudget) {
            shot = {};
            I::Spacing();
            if (spatial > 1)
                note("Motion × lens × antialiasing");
            viewWarning(requested, lens, spatial);
        } else {
            shot = {};
            I::Dummy({width(), 180});
            txt(rose, "Choose up to 8,192 pixels per side and 16 MP total.");
        }
        if (cinematic) {
            I::EndChild();
            I::SetCursorPos({14, 390 + extra});
            I::AlignTextToFramePadding();
            I::TextColored(color(muted), "PNG    /    %d × %d", stillWidth, stillHeight);
            I::SameLine(366);
        } else if (optics)
            I::SetCursorPosY(484); // Keep the footer in place while correcting a budget error.
        const bool cancel = button("Cancel", 96, 3) || (esc && !changing && !I::GetIO().WantTextInput);
        if (cancel) {
            recordedFrame = false;
            shot.pending = false;
            close();
        }
        I::SameLine();
        I::BeginDisabled(!allowed);
        if (button("Choose destination…", -1, 2) && !cancel) {
            auto file = choose(true, stillFilter);
            if (!file.empty()) {
                pendingPNG = file;
                shot.pending = false;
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
        note("Choose Individual origins in the group inspector to rotate or scale each object in place. "
             "Ctrl + P also finds both pivot settings.");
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
    const bool movieOptics = I::IsPopupOpen("Export movie") && hasAperture(scene);
    const float movieExtra = movieOptics ? 40.f : 0.f;
    if (modal("Export movie", 484, 456 + movieExtra)) {
        I::SetCursorPos({14, 42});
        label("Resolution");
        choice("##resolution", output, movieSizes);
        label("Frame rate");
        choice("##fps", fpsIndex, movieRates);
        const int fps = movieHz[fpsIndex];
        const int frames = movieFrameCount(scene.duration, fps);
        char summary[160];
        std::snprintf(summary, sizeof(summary),
                      "%.2f s   /   %d frames   /   %zu camera key%s   /   %zu audio clip%s", scene.duration,
                      frames, scene.keys.size(), scene.keys.size() == 1 ? "" : "s", scene.audio.size(),
                      scene.audio.size() == 1 ? "" : "s");
        if (I::CalcTextSize(summary).x <= width())
            I::TextUnformatted(summary);
        else {
            I::Text("%.2f s   /   %d frames   /   Camera %zu   /   Audio %zu", scene.duration, frames,
                    scene.keys.size(), scene.audio.size());
            hint(summary);
        }
        note("Recorded sequence only. Unkeyed edits stay here.");
        I::SetCursorPosY(165);
        bool changing = shutterControls(movieShutter, true);
        if (movieOptics)
            changing |= lensControl(movieShutter.lensSamples);
        const int draws = movieShutter.draws();
        const int lens = movieOptics ? movieShutter.lensSamples : 1;
        const int spatial = movieShutter.spatialSamples;
        const bool overBudget = draws * lens * spatial > maxExposureViews;
        if (overBudget)
            viewWarning(draws, lens, spatial);
        else {
            exposureCost(draws, movieShutter.angle, fps, true, lens, spatial);
            if (spatial > 1) {
                const int views = frames * draws * lens * spatial;
                if (draws > 1)
                    I::Text("Up to %d views total  /  %.2f ms exposure", views,
                            1000. * movieShutter.angle / (360. * fps));
                else if (movieOptics)
                    I::Text("Up to %d views total. Sharp poses use fewer.", views);
                else
                    I::Text("%d views total. %s", views,
                            pixelArt ? "1× keeps pixel art crisp." : "AA smooths pixel edges.");
            } else if (movieOptics)
                I::Text("Up to %d views total. Sharp poses use fewer.", frames * draws * lens);
            else if (draws > 1)
                I::Text("Up to %d renders. Exposure stops at cuts.", frames * draws);
            else if (pixelArt)
                note("1× keeps pixel art crisp.");
            else if (movieShutter.enabled)
                note("Motion blur needs at least two samples and an angle above 0°.");
            else
                note("Motion blur combines multiple renders of each frame.");
        }
        I::SetCursorPosY(335 + movieExtra);
        I::Separator();
        note("H.264 MP4 with AAC for imported audio. Excludes physics and editor overlays. "
             "Encoder availability depends on the device.");
        I::SetCursorPosY(414 + movieExtra);
        const bool cancel = button("Cancel", 96, 3) || (esc && !changing && !I::GetIO().WantTextInput);
        if (cancel)
            close();
        I::SameLine();
        I::BeginDisabled(overBudget);
        if (button("Choose destination…", -1, 2) && !cancel) {
            auto file = choose(true, movieFilter);
            if (!file.empty()) {
                close();
                startMovie(file);
            }
        }
        I::EndDisabled();
        I::EndPopup();
    }
    if (writer && !I::IsPopupOpen("Rendering"))
        I::OpenPopup("Rendering");
    if (modal("Rendering")) {
        if (!writer)
            close();
        else {
            I::ProgressBar(float(exportIndex) / frameCount, {-1, 12}, "");
            I::Text("%d of %d frames complete", exportIndex, frameCount);
            exposureCost(movieShutter.draws(), movieShutter.angle, movieHz[fpsIndex], true,
                         movieUsesLens ? movieShutter.lensSamples : 1, movieShutter.spatialSamples);
            if (savingMovie)
                note("Saving movie…");
            else if (button("Cancel render", -1, 1) || esc) {
                writer.reset();
                moviePlan = {};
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
        if (button("Close", -1, 1) || (esc && !I::IsWindowAppearing())) {
            error.clear();
            close();
        }
        I::EndPopup();
    }
}
} // namespace meridian
