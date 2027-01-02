#include "editor/controls.hpp"
#include <charconv>
#include <cctype>
#include <utility>
#include "engine/assets.hpp"
#include "engine/camera.hpp"
#include "engine/files.hpp"
#include "engine/fields.hpp"
#include "engine/responses.hpp"
#ifdef _WIN32
#include <commdlg.h>
#endif
#include <algorithm>
#include <numbers>
#include <cmath>

namespace meridian {
namespace I = ImGui;
namespace {
constexpr size_t objectLimit = 100000;
constexpr const char* objectLimitMessage = "Scene limit reached (100,000 objects).";
constexpr const char* lightLimit = "This edit would enable more than 128 lights. Hide another light first.";
bool activeLight(const Entity& e) {
    return e.enabled && e.light.kind != LightKind::Off;
}
} // namespace
DisplayScale DisplayScale::fit(unsigned dpi, int w, int h) {
    if (w < 1 || h < 1)
        return {};
    const float native = (dpi ? dpi : 96u) / 96.f;
    // The work area can be smaller than a normally scaled minimum client.
    const float room = std::min(float(w) / minWidth, float(h) / minHeight);
    return {std::min(native, std::max(.5f, room))};
}
#ifdef _WIN32
std::string desktop::chooseFile(NativeWindow owner, bool write, FileFilter filter) {
    // OPENFILENAME consumes pairs of UTF-16 strings ending in a double NUL.
    auto types = wide(filter.label) + L'\0' + wide(filter.patterns) + L'\0';
    auto ext = filter.extension ? wide(filter.extension) : std::wstring();
    wchar_t file[32768]{};
    OPENFILENAMEW d{sizeof(d)};
    d.hwndOwner = owner;
    d.lpstrFilter = types.c_str();
    d.lpstrFile = file;
    d.nMaxFile = 32768;
    d.lpstrDefExt = ext.empty() ? nullptr : ext.c_str();
    d.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
              (write ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (write ? GetSaveFileNameW(&d) : GetOpenFileNameW(&d))
        return utf8(file);
    if (CommDlgExtendedError())
        throw std::runtime_error("The file dialog could not complete this selection.");
    return {};
}
desktop::Decision desktop::confirm(NativeWindow owner, const char* question, const char*, bool allowDiscard) {
    const int answer = MessageBoxW(owner, wide(question).c_str(), L"Meridian",
                                   (allowDiscard ? MB_YESNOCANCEL : MB_YESNO) | MB_ICONQUESTION);
    if (!answer)
        throw std::runtime_error("Cannot open the confirmation dialog.");
    if (answer == IDYES)
        return Decision::Accept;
    return answer == IDNO && allowDiscard ? Decision::Discard : Decision::Cancel;
}
#endif
std::string Studio::choose(bool write, desktop::FileFilter filter) {
    try {
        return desktop::chooseFile(window, write, filter);
    } catch (const std::exception& e) {
        alert(e.what());
        return {};
    }
}
void Studio::alert(const std::string& e) {
    error = e;
    status = "Check the last action";
}
bool Studio::mayClose() {
    // Minimized windows suspend frames. Collect a completed job on a taskbar close too.
    if (packaging() && window && desktop::minimized(window))
        pollProject();
    if (packaging())
        return false;
    using desktop::Decision;
    try {
        if (actionEdit.active && actionEdit.rows != scene.actions &&
            desktop::confirm(window, "Discard changes to the open input actions draft?", "Discard") !=
                Decision::Accept)
            return false;
        if (spriteEdit.entity &&
            desktop::confirm(window, "Discard the open sprite sheet draft?", "Discard") != Decision::Accept)
            return false;
        if (writer &&
            desktop::confirm(window, "Cancel the active render?", "Stop rendering") != Decision::Accept)
            return false;
        if (!dirty)
            return true;
        const auto answer = desktop::confirm(window, "Save changes to the current scene?", "Save", true);
        if (answer == Decision::Accept) {
            save(false);
            return !dirty;
        }
        return answer == Decision::Discard;
    } catch (const std::exception& e) {
        alert(e.what());
        return false;
    }
}
void Studio::pushSnapshot(std::deque<Snapshot>& stack, Scene&& before) {
    // Charge by logical payload including dynamic tracks and imported paths.
    // Always keep one step available even for unusually large projects.
    size_t bytes = sizeof(Scene) + before.entities.capacity() * sizeof(Entity) +
                   before.audio.capacity() * sizeof(AudioClip) + before.keys.capacity() * sizeof(Keyframe);
    for (const auto& e : before.entities)
        bytes += e.path.size() + e.name.size() + e.keys.capacity() * sizeof(TransformKey) +
                 e.responses.capacity() * sizeof(Response);
    bytes += before.actions.capacity() * sizeof(Action);
    for (const auto& action : before.actions) {
        bytes += action.name.size() + action.bindings.capacity() * sizeof(std::string);
        for (const auto& binding : action.bindings)
            bytes += binding.size();
    }
    for (const auto& a : before.audio)
        bytes += a.path.size();
    bytes +=
        before.materials.capacity() * sizeof(SurfaceMaterial) + before.fields.capacity() * sizeof(ForceField);
    for (const auto& m : before.materials)
        bytes += m.name.size() + m.albedo.size() + m.normal.size() + m.orm.size() + m.emissive.size();
    bytes += before.spriteClips.capacity() * sizeof(SpriteClip);
    for (const auto& clip : before.spriteClips)
        bytes += clip.name.size() + clip.frames.capacity() * sizeof(SpriteFrame);
    stack.push_back({std::move(before), revision, bytes});
    historyBytes += bytes;
    constexpr size_t budget = 48ull * 1024 * 1024;
    while (stack.size() > 1 && (stack.size() > 64 || historyBytes > budget)) {
        historyBytes -= stack.front().bytes;
        stack.pop_front();
    }
}
void Studio::recordStyle(std::deque<Snapshot>& stack, Style next) {
    // A style change never moves the playhead. Record only its old value, so
    // even a later undo at a different time keeps the pose currently being edited.
    Scene previous;
    previous.style = scene.style;
    pushSnapshot(stack, std::move(previous));
    stack.back().styleOnly = true;
    base.style = scene.style = next;
    if (workspace == 2)
        motion.style = next;
}
void Studio::commit(const char* label, std::optional<Style> style) {
    if (style && *style == scene.style)
        return;
    if (taperEdit.entity)
        previewTaper(); // A visibility, lock or selection change can invalidate its owner.
    lastZoom = -1;
    for (auto& s : future)
        historyBytes -= s.bytes;
    future.clear();
    if (style)
        recordStyle(history, *style);
    else {
        pushSnapshot(history, std::move(base));
        base = scene;
    }
    revision = ++nextRevision;
    repaint = dirty = true;
    liveEdit = false;
    status = label;
    if (workspace == 2 && !style)
        seek(time);
}
void Studio::zoomChanged() {
    const double now = I::GetTime();
    if (lastZoom < 0 || now - lastZoom > .35 || !dirty || liveEdit)
        commit("Camera zoom");
    else {
        base.camera = scene.camera;
        repaint = true;
    }
    lastZoom = now;
}
void Studio::changed(bool live) {
    if (live)
        liveEdit = dirty = repaint = true;
    if (liveEdit && I::IsItemDeactivatedAfterEdit())
        commit();
}
void Studio::undo(bool redo) {
    if (drag.mode || viewMoved) {
        cancelGesture();
        return;
    }
    if (liveEdit)
        commit();
    auto& src = redo ? future : history;
    auto& dst = redo ? history : future;
    if (src.empty())
        return;
    auto next = std::move(src.back());
    historyBytes -= next.bytes;
    src.pop_back();
    if (next.styleOnly)
        recordStyle(dst, next.data.style);
    else {
        cancelTaper();
        pushSnapshot(dst, std::move(scene));
        scene = std::move(next.data);
        if (fieldSelection && !selectedField())
            fieldSelection = 0;
        base = scene;
        time = std::min(time, double(scene.duration));
        clipIndex = -1;
        if (!chosen.empty()) {
            std::unordered_set<uint32_t> kept;
            uint32_t last = 0;
            for (auto& e : scene.entities)
                if (chosen.contains(e.id))
                    kept.insert(last = e.id);
            chosen = std::move(kept);
            if (!chosen.contains(selection))
                selection = last;
            anchor = selection;
        }
        if (workspace == 2)
            seek(time);
    }
    revision = next.revision;
    dirty = revision != savedRevision;
    lastZoom = -1;
    repaint = true;
    status = redo ? "Redone" : "Undone";
}
void Studio::rememberFile() {
    sourceRecorded = false;
    if (path.empty())
        return;
    std::error_code ec;
    auto file = localFile(path);
    sourceTime = fs::last_write_time(file, ec);
    if (ec)
        return;
    sourceBytes = fs::file_size(file, ec);
    sourceRecorded = !ec;
}
void Studio::loaded(Scene s, const std::string& name) {
    cancelTaper();
    styleMenuOpen = false;
    stylePreview.reset();
    lensExpanded = false;
    renderer.clearAssets();
    rigPath.clear();
    spriteLibrary.clear();
    spriteEdit = {};
    showSprite = false;
    actionEdit = {};
    responsePanel = {};
    showActions = false;
    unusedClips = {};
    scene = std::move(s);
    path = name;
    rememberFile();
    revision = savedRevision = ++nextRevision;
    historyBytes = 0;
    liveEdit = viewMoved = false;
    lastZoom = -1;
    drag = {};
    firstPick = {};
    chosen.clear();
    anchor = 0;
    scrollToSelection = false;
    base = scene;
    dirty = false;
    history.clear();
    future.clear();
    selection = 0;
    inspectedLight = 0;
    fieldSelection = 0;
    revealField = false;
    clipIndex = -1;
    time = 0;
    workspace = 0;
    motion = {};
    tool = 0;
    grid = true;
    filter.clear();
    viewportError.clear();
    repaint = true;
    status = path.empty() ? "New scene" : "Scene opened";
    if (renderer.profiling())
        togglePerformance(true);
}
void Studio::open(const std::string& file) {
    if (file.empty() || styleMenuOpen || showProject || project.active || actionEdit.active)
        return;
    try {
        if (mayClose())
            loaded(loadScene(file), file);
    } catch (const std::exception& e) {
        alert(e.what());
    }
}
void Studio::save(bool copy) {
    try {
        auto out = path.empty() || copy ? choose(true, controls::sceneFilter) : path;
        if (out.empty())
            return;
        if (liveEdit)
            commit();
        if (!copy && sourceRecorded) {
            std::error_code ec;
            auto file = localFile(out);
            if (fs::last_write_time(file, ec) != sourceTime || ec || fs::file_size(file, ec) != sourceBytes ||
                ec)
                return alert("This file has changed on disk. Use Save as… to keep your edits in a separate "
                             "file, or reopen the disk version.");
        }
        saveScene(scene, out);
        path = out;
        rememberFile();
        lastZoom = -1;
        savedRevision = revision;
        dirty = false;
        status = "Saved";
    } catch (const std::exception& e) {
        alert(e.what());
    }
}
void Studio::changeDimension(Dimension d) {
    if (d == scene.dimension)
        return;
    for (const auto& field : scene.fields) {
        try {
            validateFields({&field, 1}, d);
        } catch (const std::invalid_argument&) {
            return alert("Field #" + std::to_string(field.id) +
                         (d == Dimension::Space
                              ? " needs a nonzero 3D axis before switching to 3D."
                              : " needs an X or Y direction before switching to planar physics."));
        }
    }
    scene.dimension = d;
    // Preserve an authored fixed framing across a round trip through a
    // dimension that cannot display it. The renderer chooses its fallback.
    if (scene.camera.view == CameraView::Free) {
        auto next = defaultCamera(d);
        next.apertureMm = scene.camera.apertureMm;
        next.focusMeters = scene.camera.focusMeters;
        scene.camera = next;
    }
    commit("Dimension changed");
}
void Studio::switchWorkspace(int next) {
    if (workspace == next)
        return;
    cancelTaper();
    if (liveEdit)
        commit();
    workspace = next;
    fieldSelection = 0;
    firstPick = {};
    repaint = true;
    if (next == 2)
        select(0);
    else
        motion = {};
}
void Studio::select(uint32_t id, bool toggle) {
    if (toggle || id != taperEdit.entity)
        cancelTaper();
    fieldSelection = 0;
    if (!toggle || workspace == 2 || !id)
        chosen.clear();
    if (id && chosen.contains(id)) {
        chosen.erase(id);
        if (selection == id) {
            selection = 0;
            for (auto it = scene.entities.rbegin(); it != scene.entities.rend(); ++it)
                if (chosen.contains(it->id)) {
                    selection = it->id;
                    break;
                }
        }
    } else {
        selection = id;
        if (id)
            chosen.insert(id);
    }
    anchor = selection;
    repaint = true;
    if (workspace == 2)
        seek(time);
}
void Studio::refreshFilter() {
    if (appliedFilter == filter && filterRevision == revision)
        return;
    filterRevision = revision;
    appliedFilter = filter;
    matches.clear();
    matches.reserve(scene.entities.size());
    uint32_t requested = 0;
    if (filter.size() > 1 && filter.front() == '#') {
        const auto* end = filter.data() + filter.size();
        auto parse = std::from_chars(filter.data() + 1, end, requested);
        if (parse.ec != std::errc{} || parse.ptr != end)
            requested = 0;
    }
    auto contains = [&](std::string_view value) {
        return std::search(value.begin(), value.end(), filter.begin(), filter.end(),
                           [](unsigned char a, unsigned char b) {
                               return std::tolower(a) == std::tolower(b);
                           }) != value.end();
    };
    for (size_t i = 0; i < scene.entities.size(); ++i) {
        const auto& e = scene.entities[i];
        if (filter.empty() ||
            (requested ? e.id == requested : contains(e.name) || contains(controls::objectKind(e))))
            matches.push_back(i);
    }
}
void Studio::rangeSelect(size_t row, bool append) {
    refreshFilter();
    if (row >= matches.size())
        return;
    auto id = scene.entities[matches[row]].id;
    if (!anchor || workspace == 2)
        return select(id);
    auto a = std::find_if(matches.begin(), matches.end(),
                          [&](size_t i) { return scene.entities[i].id == anchor; });
    if (a == matches.end())
        return select(id);
    size_t start = size_t(a - matches.begin());
    if (!append)
        chosen.clear();
    for (size_t r = std::min(row, start); r <= std::max(row, start); ++r)
        chosen.insert(scene.entities[matches[r]].id);
    selection = id;
    repaint = true;
}
void Studio::selectAll() {
    if (workspace == 2)
        return;
    refreshFilter();
    cancelTaper();
    fieldSelection = 0;
    chosen.clear();
    chosen.reserve(matches.size());
    selection = anchor = 0;
    for (size_t i : matches)
        chosen.insert(selection = scene.entities[i].id);
    if (!matches.empty())
        anchor = scene.entities[matches.front()].id;
    repaint = true;
    status = std::to_string(chosen.size()) + " selected";
}
void Studio::setLocked(uint32_t id) {
    auto* object = find(scene, id);
    if (!object)
        return;
    const bool value = !object->locked;
    const bool batch = chosen.contains(id);
    for (auto& e : scene.entities)
        if (e.id == id || (batch && chosen.contains(e.id)))
            e.locked = value;
    commit(value ? "Selection locked" : "Selection unlocked");
}
void Studio::setVisibility(uint32_t id) {
    auto* object = find(scene, id);
    if (!object || object->locked)
        return;
    const bool value = !object->enabled;
    const bool batch = chosen.contains(id);
    if (value) {
        size_t count = 0;
        for (const auto& e : scene.entities) {
            bool enabling = !e.locked && (e.id == id || (batch && chosen.contains(e.id)));
            if (e.light.kind != LightKind::Off && (e.enabled || enabling) && ++count > 128)
                return alert(lightLimit);
        }
    }
    for (auto& e : scene.entities)
        if (!e.locked && (e.id == id || (batch && chosen.contains(e.id))))
            e.enabled = value;
    commit(value ? "Objects shown" : "Objects hidden");
}
void Studio::add(Entity e, bool frameOnAdd) {
    if (scene.entities.size() >= objectLimit)
        return alert(objectLimitMessage);
    if (e.shape != Shape::Sprite) {
        e.spriteClip = 0;
        e.flipX = e.flipY = false;
    }
    e.id = nextId(scene);
    switchWorkspace(0);
    select(e.id);
    scrollToSelection = true;
    if (e.name.empty() || e.name.size() > 160)
        e.name = std::string(controls::objectKind(e)) + " " + std::to_string(e.id);
    e.position = scene.camera.target;
    if (controls::lightOnly(e))
        e.position.y = std::min(1e6f, e.position.y + 2);
    if (scene.dimension != Dimension::Space)
        e.position.z = 0;
    scene.entities.push_back(std::move(e));
    filter.clear();
    if (frameOnAdd)
        frameSelection();
    commit(frameOnAdd ? "Asset imported" : "Object added");
}
void Studio::addLight(LightKind kind) {
    if (std::count_if(scene.entities.begin(), scene.entities.end(), activeLight) >= 128)
        return alert(lightLimit);
    Entity e;
    e.name.clear();
    e.shape = Shape::Sphere;
    e.collider = Collider::Sphere;
    e.light.kind = kind;
    e.light.hideMesh = true;
    e.size = {.15f, .15f, .15f};
    if (kind == LightKind::Spot)
        e.rotation.x = 70;
    add(std::move(e));
}
void Studio::primitive(Shape shape) {
    Entity e;
    e.name.clear();
    e.shape = shape;
    if (shape == Shape::Sphere)
        e.collider = Collider::Sphere;
    if (shape == Shape::Plane)
        e.size = {2, 2, .05f};
    add(e);
}
void Studio::duplicate() {
    if (auto* field = selectedField())
        return addField(field->kind, field);
    if (chosen.empty() || workspace == 2)
        return;
    std::vector<size_t> source;
    std::unordered_set<uint32_t> used;
    size_t lights = 0, responses = 0;
    float minX = 1e30f, maxX = -1e30f, limit = 1e6f;
    for (size_t i = 0; i < scene.entities.size(); ++i) {
        auto& e = scene.entities[i];
        used.insert(e.id);
        responses += e.responses.size();
        if (activeLight(e))
            ++lights;
        if (!chosen.contains(e.id) || e.locked)
            continue;
        source.push_back(i);
        responses += e.responses.size();
        if (activeLight(e))
            ++lights;
        minX = std::min(minX, e.position.x - .5f * e.size.x);
        maxX = std::max(maxX, e.position.x + .5f * e.size.x);
        limit = std::min(limit, 1e6f - e.position.x);
        for (auto& k : e.keys)
            limit = std::min(limit, 1e6f - k.position.x);
    }
    if (source.empty())
        return;
    if (lights > 128)
        return alert(lightLimit);
    if (responses > maxSceneResponses)
        return alert("The duplicates would exceed 65,536 input responses in this scene.");
    if (scene.entities.size() + source.size() > objectLimit)
        return alert("The duplicates would exceed 100,000 objects in this scene.");
    uint32_t next = nextId(scene);
    float offset = std::min(limit, (maxX - minX) * 1.15f);
    scene.entities.reserve(scene.entities.size() + source.size());
    chosen.clear();
    for (auto index : source) {
        Entity e = scene.entities[index];
        while (next > 0x7fffffff || used.contains(next))
            next = next >= 0x7fffffff ? 1 : next + 1;
        used.insert(next);
        chosen.insert(selection = e.id = next++);
        e.position.x += offset;
        for (auto& k : e.keys)
            k.position.x += offset;
        if (e.name.size() <= 155)
            e.name += " copy";
        scene.entities.push_back(std::move(e));
    }
    anchor = selection;
    scrollToSelection = true;
    filter.clear();
    commit("Duplicated");
}
void Studio::remove() {
    if (fieldSelection) {
        if (simulating || writer || playing)
            return;
        if (std::erase_if(scene.fields, [&](const ForceField& f) { return f.id == fieldSelection; }))
            commit("Field removed");
        fieldSelection = 0;
        return;
    }
    if (chosen.empty() || workspace == 2)
        return;
    if (!std::erase_if(scene.entities, [&](const Entity& e) { return chosen.contains(e.id) && !e.locked; }))
        return;
    select(0);
    commit("Selection removed");
}
Media& Studio::audio() {
    if (!media)
        media = std::make_unique<Media>();
    return *media;
}
void Studio::import(const std::string& file) {
    if (file.empty() || simulating || playing || writer || styleMenuOpen || showProject || project.active ||
        actionEdit.active)
        return;
    // A shell drop can arrive outside the ImGui event loop. Keep a pending
    // sheet draft intact instead of switching scenes or changing its revision.
    if (spriteEdit.entity) {
        spriteEdit.error = "Apply or cancel this draft before dropping another file.";
        return;
    }
    try {
        auto src = localFile(file);
        const auto ext = [&](std::string_view suffix) { return hasExtension(src, suffix); };
        if (ext(".meridian") || ext(".json")) {
            open(file);
            return;
        }
        if (ext(".wav") || ext(".mp3") || ext(".flac") || ext(".m4a")) {
            auto length = audio().duration(file);
            if (length <= 0 || length > 86400)
                throw std::runtime_error("Unsupported audio duration");
            scene.audio.push_back({file, float(time), 0, length, 1});
            clipIndex = int(scene.audio.size()) - 1;
            fieldSelection = 0;
            scene.duration = std::min(3600.f, std::max(scene.duration, float(time) + length));
            workspace = 2;
            commit("Sound added at playhead");
            return;
        }
        // Reject before decoding or replacing a shared model in the renderer.
        if (scene.entities.size() >= objectLimit)
            return alert(objectLimitMessage);
        Entity e;
        e.name = utf8(src.stem().native());
        e.path = file;
        e.color = {1, 1, 1};
        ModelImportInfo report;
        if (ext(".glb")) {
            auto m = loadModel(file, &report);
            cacheImportedModel(file, m);
            e.size = m.size;
            // Leave the embedded material factors intact on import.
            e.roughness = 1;
            e.metallic = 0;
            e.shape = Shape::Model;
        } else if (ext(".png") || ext(".jpeg") || ext(".jpg") || ext(".bmp")) {
            auto im = loadImage(file);
            e.size = {2.f * im.width / im.height, 2, .05f};
            e.shape = Shape::Sprite;
        } else
            throw std::runtime_error("Import GLB, PNG, JPEG, BMP or a WAV, MP3, FLAC or M4A audio file.");
        add(std::move(e), true);
        if (report.skippedChannels) {
            status = "Imported • Skipped " + std::to_string(report.skippedChannels) +
                     (report.skippedChannels == 1 ? " animation channel" : " animation channels");
        }
        if (!report.unsupportedExtensions.empty()) {
            status += " • Unsupported " + report.unsupportedExtensions.front();
            const auto others = report.unsupportedExtensions.size() + report.unlistedExtensions - 1;
            if (others)
                status += " and " + std::to_string(others) + " more";
        }
    } catch (const std::exception& e) {
        alert(e.what());
    }
}
bool Studio::placeCamera(Camera& c, Vec3 target, Vec3 offset, bool frame) {
    constexpr float limit = 1e6f;
    const float largest = std::max({std::abs(offset.x), std::abs(offset.y), std::abs(offset.z)});
    const float scale = largest > 2 * limit ? 2 * limit / largest : 1.f;
    Vec3 eye;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(target[i]) || !std::isfinite(offset[i]))
            return false;
        offset[i] = std::clamp(offset[i] * scale, -2 * limit, 2 * limit);
        if (frame) {
            // Keep the selection centered. View an outer face from inside the world.
            target[i] = std::clamp(target[i], -limit, limit);
            if (std::abs(target[i] + offset[i]) > limit)
                offset[i] = -offset[i];
        } else {
            // Constrain the pair together so panning along a boundary still works.
            const float lo = -limit - std::min(0.f, offset[i]);
            const float hi = limit - std::max(0.f, offset[i]);
            target[i] = std::clamp(target[i], lo, hi);
        }
        eye[i] = std::clamp(target[i] + offset[i], -limit, limit);
    }
    // At large coordinates float rounding can erase the entire XZ component.
    // Keep a representable direction even when looking nearly straight down.
    Camera candidate = c;
    candidate.position = eye;
    candidate.target = target;
    if (!validCameraDirection(candidate)) {
        const int axis = std::abs(offset.x) > std::abs(offset.z) ? 0 : 2;
        float step = std::copysign(.08f, offset[axis]);
        if (std::abs(target[axis] + step) > limit)
            step = -step;
        eye[axis] = target[axis] + step;
    }
    for (int i = 0; i < 3; ++i) {
        if (c.position[i] != eye[i] || c.target[i] != target[i]) {
            c.position = eye;
            c.target = target;
            return true;
        }
    }
    return false;
}
void Studio::frameSelection() {
    auto& active = workspace == 2 ? motion : scene;
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    bool found = false;
    if (auto* field = selectedField()) {
        found = true;
        for (int i = 0; i < 3; ++i) {
            lo[i] = field->center[i] - field->radius;
            hi[i] = field->center[i] + field->radius;
        }
        // In a planar workspace the guide lies on the XY plane through the
        // current target. Its saved Z coordinate belongs to the 3D source.
        if (active.dimension != Dimension::Space)
            lo.z = hi.z = active.camera.target.z;
    }
    for (const auto& e : active.entities) {
        if (!chosen.contains(e.id))
            continue;
        found = true;
        float radius = .5f * std::hypot(e.size.x, e.size.y, e.size.z);
        for (int i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], e.position[i] - radius);
            hi[i] = std::max(hi[i], e.position[i] + radius);
        }
    }
    auto& c = active.camera;
    if (!found) {
        const auto view = c.view;
        c = defaultCamera(scene.dimension);
        c.view = view;
    } else {
        const float aspect = std::max(1, viewWidth) / float(std::max(1, viewHeight));
        const bool fixed = activeView(scene.dimension, c) != CameraView::Free;
        // The diagonal covers the extremal projected corners of a group
        // even when all three world axes contribute to the image height.
        const float radius = .5f * (fixed && chosen.size() > 1
                                        ? std::max(.02f, std::hypot(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z))
                                        : std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, .02f}));
        const float half =
            std::atan(std::tan(c.fov * std::numbers::pi_v<float> / 360.f) * std::min(1.f, aspect));
        const float length = fixed ? std::clamp(1.3f * radius + .025f, .08f, 2000.f)
                                   : std::clamp(1.3f * radius / std::sin(half), .08f, 3500.f);
        float distance =
            std::hypot(c.position.x - c.target.x, c.position.y - c.target.y, c.position.z - c.target.z);
        if (distance <= .0001f) {
            const auto view = c.view;
            c = defaultCamera(scene.dimension);
            c.view = view;
            distance = std::hypot(c.position.x, c.position.y, c.position.z);
        }
        Vec3 target, offset;
        for (int i = 0; i < 3; ++i) {
            target[i] = (lo[i] + hi[i]) * .5f;
            offset[i] = (c.position[i] - c.target[i]) * (length / distance);
        }
        placeCamera(c, target, offset, true);
        c.span = std::clamp(radius * 2.4f / std::min(1.f, aspect), .01f, 10000.f);
    }
}
void Studio::focus() {
    frameSelection();
    if (workspace == 2)
        repaint = true;
    else
        commit("Camera framed");
}
void Studio::simulate() {
    if (simulating) {
        endPlay();
        return;
    }
    cancelTaper();
    if (workspace == 2) {
        workspace = 0;
        motion = {};
    }
    preview = scene;
    runtime.reset();
    devices.configure(runtime.input, scene.actions);
    simulating = true;
    paused = false;
    repaint = true;
    status = "Simulating a copy";
}
void Studio::endPlay() {
    try {
        if (media)
            media->stop();
    } catch (const std::exception& e) {
        alert(e.what());
    }
    if (simulating)
        devices.reset(runtime.input);
    playing = simulating = paused = false;
    preview = {};
    repaint = true;
    status = "Editing";
}
void Studio::seek(double t) {
    time = std::clamp(t, 0., double(scene.duration));
    if (!playing)
        motion = scene;
    motion.camera = sampleCamera(scene, time);
    sampleTransforms(motion, time);
    repaint = true;
}
void Studio::key(bool cut) {
    if (auto* e = find(scene, selection)) {
        if (e->locked)
            return;
        auto* pose = find(motion, selection);
        if (!pose)
            return;
        setTransformKey(*pose, float(time), cut);
        e->keys = pose->keys;
        commit(cut ? "Object cut stored" : "Object key stored");
    } else {
        setKey(scene, float(time), motion.camera, cut);
        commit(cut ? "Camera cut stored" : "Camera key stored");
    }
}
void Studio::deleteKey() {
    auto removeNearest = [&](auto& keys) {
        auto i = std::min_element(keys.begin(), keys.end(), [&](const auto& a, const auto& b) {
            return std::abs(a.time - time) < std::abs(b.time - time);
        });
        if (i != keys.end() && std::abs(i->time - time) < .025f) {
            keys.erase(i);
            commit("Key deleted");
        }
    };
    if (auto* e = find(scene, selection)) {
        if (!e->locked)
            removeNearest(e->keys);
    } else
        removeNearest(scene.keys);
}
void Studio::toggleMovie() {
    if (playing) {
        endPlay();
        return;
    }
    try {
        seek(time >= scene.duration - .0001f ? 0 : time);
        if (!scene.audio.empty())
            audio().play(scene.audio, time, scene.duration);
        playStart = I::GetTime() - time;
        playing = true;
        status = "Playing sequence";
    } catch (const std::exception& e) {
        alert(e.what());
    }
}
void Studio::exportFrame() {
    try {
        const int h = movieHeights[output], w = (h * 16 / 9) & ~1, fps = movieHz[fpsIndex];
        if (exportIndex < frameCount) {
            const double t = double(exportIndex) / fps;
            renderer.drawExposure(preview, w, h, moviePlan.at(t));
            if (!renderer.warning().empty())
                throw std::runtime_error(renderer.warning());
            writer->add(renderer.pixels());
            exportIndex++;
            return;
        }
        writer->finish();
        writer.reset();
        moviePlan = {};
        preview = {};
        status = "Movie exported";
        repaint = true;
    } catch (const std::exception& e) {
        writer.reset();
        moviePlan = {};
        preview = {};
        repaint = true;
        alert(e.what());
    }
}
void Studio::drawRecordedFrame(int width, int height) {
    const ShutterPlan plan(scene, movieHz[fpsIndex], frameShutter.settings());
    // The recorded pose is independent of unkeyed changes to the current shot.
    // Sampling may modify its scratch copy, including on a failed render.
    auto scratch = scene;
    renderer.drawExposure(scratch, width, height, plan.at(time));
}
void Studio::exportPNG() {
    auto dest = std::exchange(pendingPNG, {});
    if (dest.empty())
        return;
    const bool recorded = std::exchange(recordedFrame, false) && workspace == 2;
    repaint = true;
    try {
        const auto target = localFile(dest);
        if (!hasExtension(target, ".png"))
            throw std::runtime_error("Choose a .png filename for still frames.");
        if (stillWidth < 1 || stillHeight < 1 || stillWidth > 8192 || stillHeight > 8192 ||
            uint64_t(stillWidth) * stillHeight > 16777216)
            throw std::runtime_error("Choose a size up to 8,192 pixels per side and 16 megapixels in total.");
        if (protectedOutput(dest))
            throw std::runtime_error("Choose a new filename. This file belongs to the scene.");
        const auto& source = workspace == 2 && !recorded ? motion : scene;
        validate(source);
        if (recorded)
            drawRecordedFrame(stillWidth, stillHeight);
        else
            renderer.drawStill(source, stillWidth, stillHeight, frameShutter.lensSamples,
                               frameShutter.spatialSamples);
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        savePNG({stillWidth, stillHeight, renderer.pixels()}, dest, true);
        status = "Frame saved  •  " + std::to_string(stillWidth) + " × " + std::to_string(stillHeight);
    } catch (const std::exception& e) {
        alert(e.what());
    }
}
void Studio::actions() {
    auto& io = I::GetIO();
    // The command palette closes one frame before its requested modal opens.
    if (styleMenuOpen || showProject || project.active || actionEdit.active || io.WantTextInput ||
        I::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || writer)
        return;
    auto pressed = [](ImGuiKey k) { return I::IsKeyPressed(k, false); };
    if (drag.mode || viewMoved) {
        if (pressed(ImGuiKey_Escape))
            cancelGesture();
        return;
    }
    if (pressed(ImGuiKey_Escape)) {
        if (taperEdit.entity) {
            if (taperEdit.picking) {
                taperEdit.picking = false;
                taperEdit.hover.reset();
            } else {
                cancelTaper();
                status = "Face edit canceled";
            }
            return;
        }
        if (playing || simulating)
            endPlay();
        else if (wideView)
            wideView = false;
        else if (renderer.profiling()) {
            togglePerformance();
            return;
        } else
            select(0);
    }
    if (pressed(ImGuiKey_F11))
        wideView = !wideView;
    if (pressed(ImGuiKey_F5) && !playing)
        simulate();
    if (simulating) {
        if (pressed(ImGuiKey_F6) || (pressed(ImGuiKey_Space) && !simulationBound("Space")))
            togglePause();
        else if (pressed(ImGuiKey_F7) && paused)
            singleStep();
        return;
    }
    if (workspace == 2 && pressed(ImGuiKey_Space))
        toggleMovie();
    if (playing)
        return;
    if (io.KeyCtrl) {
        if (pressed(ImGuiKey_P))
            showCommands = true;
        if (pressed(ImGuiKey_F)) {
            wideView = false;
            focusFilter = true;
        }
        if (pressed(ImGuiKey_A))
            selectAll();
        if (pressed(ImGuiKey_L))
            setLocked(selection);
        if (pressed(ImGuiKey_E))
            showStill = true;
        if (pressed(ImGuiKey_N))
            showNew = true;
        if (pressed(ImGuiKey_O))
            open(choose(false, controls::sceneFilter));
        if (pressed(ImGuiKey_S))
            save(io.KeyShift);
        if (pressed(ImGuiKey_I))
            import(choose(false, controls::assetFilter));
        if (pressed(ImGuiKey_Z))
            undo(io.KeyShift);
        if (pressed(ImGuiKey_Y))
            undo(true);
        if (pressed(ImGuiKey_D))
            duplicate();
    } else {
        if (pressed(ImGuiKey_Delete)) {
            if (workspace == 2)
                deleteKey();
            else
                remove();
        }
        if (pressed(ImGuiKey_H))
            fieldSelection ? toggleField() : setVisibility(selection);
        if (pressed(ImGuiKey_X))
            snap = !snap;
        if (pressed(ImGuiKey_F))
            focus();
        if (pressed(ImGuiKey_F1))
            showHelp = true;
        if (pressed(ImGuiKey_G)) {
            grid = !grid;
            repaint = true;
        }
        if (pressed(ImGuiKey_Q))
            tool = 0;
        if (pressed(ImGuiKey_W))
            tool = 1;
        if (pressed(ImGuiKey_E))
            tool = 2;
        if (pressed(ImGuiKey_R))
            tool = 3;
        if (pressed(ImGuiKey_K) && workspace == 2)
            key(io.KeyShift);
    }
}
} // namespace meridian
