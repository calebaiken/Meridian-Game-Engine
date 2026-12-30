#include "editor/controls.hpp"
#include "engine/assets.hpp"
#include <numeric>
#include <string_view>
#include <unordered_map>

namespace meridian {
using namespace controls;
namespace {
auto clipById(Scene& scene, uint32_t id) {
    return std::find_if(scene.spriteClips.begin(), scene.spriteClips.end(),
                        [=](const SpriteClip& clip) { return clip.id == id; });
}
uint32_t freeClipId(const Scene& scene) {
    // At most N distinct IDs can occupy the first N + 1 slots.
    std::vector<bool> taken(scene.spriteClips.size() + 2);
    for (auto& clip : scene.spriteClips)
        if (clip.id < taken.size())
            taken[clip.id] = true;
    return uint32_t(std::find(taken.begin() + 1, taken.end(), false) - taken.begin());
}
const SurfaceMaterial* spriteMaterial(const Scene& scene, const Entity& e) {
    if (!e.material)
        return nullptr;
    auto it = std::find_if(scene.materials.begin(), scene.materials.end(),
                           [&](const SurfaceMaterial& m) { return m.id == e.material; });
    return it == scene.materials.end() ? nullptr : &*it;
}
const std::string& sheetImage(const Scene& scene, const Entity& e) {
    auto* material = spriteMaterial(scene, e);
    return material ? material->albedo : e.path;
}
// Probe only on explicit binding and layout changes. A hidden sprite and a
// linked map might never have entered the renderer's cache. Read each unique
// image header at most once per gesture without uploading offscreen textures.
std::string gridIssue(Renderer& renderer, const Scene& scene, const Entity& source, const SpriteClip& clip,
                      bool shared, int width = 0, int height = 0) {
    const auto& displayed = sheetImage(scene, source);
    std::unordered_map<std::string_view, std::pair<int, int>> dimensions;
    std::unordered_set<uint32_t> materials;
    std::string issue;
    auto fits = [&](uint32_t id, const std::string& path, const char* role, bool tiled = true) {
        auto [entry, first] = dimensions.try_emplace(path);
        auto& [w, h] = entry->second;
        if (first) {
            if (width && height && path == displayed) {
                w = width;
                h = height;
            } else if (!renderer.spriteView(path, w, h) && !imageDimensions(path, w, h)) {
                issue = "Cannot read the " + std::string(role) + " for sprite #" + std::to_string(id) +
                        ". Restore the file before applying this grid.";
                return false;
            }
        }
        // A path may be a fallback on one sprite and a displayed map on another.
        // Reuse its dimensions, but apply the current role's divisibility rule.
        if (tiled && (w % clip.columns || h % clip.rows)) {
            char message[160];
            std::snprintf(message, sizeof(message),
                          "Sprite #%u has a %d × %d %s that cannot fit a %d × %d grid.", id, w, h, role,
                          clip.columns, clip.rows);
            issue = message;
            return false;
        }
        return true;
    };
    auto inspect = [&](const Entity& obj) {
        // Loading the original image is still required. A material overrides
        // the whole surface, so only its active maps need to fit the grid.
        if (!fits(obj.id, obj.path, "sheet", !obj.material))
            return false;
        if (!obj.material || !materials.insert(obj.material).second)
            return true;
        auto* m = spriteMaterial(scene, obj);
        if (!m)
            return fits(obj.id, obj.path, "sheet");
        return (m->albedo.empty() || fits(obj.id, m->albedo, "color map")) &&
               (m->normal.empty() || fits(obj.id, m->normal, "normal map")) &&
               (m->orm.empty() || fits(obj.id, m->orm, "ORM map")) &&
               (m->emissive.empty() || fits(obj.id, m->emissive, "emission map"));
    };
    if (inspect(source) && shared)
        for (const auto& obj : scene.entities)
            if (obj.spriteClip == clip.id && obj.id != source.id && !inspect(obj))
                break;
    return issue;
}
constexpr auto gridError = "Columns and rows must divide the sheet width and height exactly.";
} // namespace

void Studio::selectSpriteStep(int index) {
    auto& d = spriteEdit;
    d.playing = false;
    d.step = index;
    d.reveal = index >= 0;
    if (index >= 0) {
        d.cell = d.clip.frames[index].cell;
        d.ticks = d.clip.frames[index].ticks;
    }
}

void Studio::beginSpriteEdit(Entity& e, bool create) {
    if (simulating || playing || writer || e.locked || e.shape != Shape::Sprite || workspace != 0)
        return;
    auto it = clipById(scene, e.spriteClip);
    if (!create && it == scene.spriteClips.end())
        return;
    if (create && scene.spriteClips.size() >= 4096)
        return alert("This scene already has 4,096 sprite clips. Remove an unused clip first.");
    if (liveEdit)
        commit();
    auto& d = spriteEdit;
    d = {};
    d.entity = e.id;
    d.revision = revision;
    d.create = create;
    if (create) {
        d.clip.id = freeClipId(scene);
        d.clip.name = "Clip " + std::to_string(d.clip.id);
        d.users = 1;
    } else {
        d.clip = *it;
        d.users = int(std::count_if(scene.entities.begin(), scene.entities.end(),
                                    [&](const Entity& obj) { return obj.spriteClip == e.spriteClip; }));
        if (!d.clip.frames.empty())
            selectSpriteStep(0);
    }
    // A sprite may never have entered the camera frustum. Load once on an
    // explicit open and retain the view even if a resize evicts the asset.
    const auto& image = sheetImage(scene, e);
    d.texture = renderer.spriteView(image, d.width, d.height);
    if (!d.texture && !image.empty()) {
        try {
            renderer.prepareSprite(image);
            d.texture = renderer.spriteView(image, d.width, d.height);
            if (!d.texture)
                d.imageError = "The renderer could not provide a view of this image.";
        } catch (const std::exception& ex) {
            d.imageError = ex.what();
        }
    }
    showSprite = true;
}

bool Studio::applySpriteEdit() {
    auto& d = spriteEdit;
    auto* e = find(scene, d.entity);
    auto reject = [&](const std::string& reason) {
        d.error = reason;
        return false;
    };
    if (!e || e->locked || e->shape != Shape::Sprite || simulating || playing || writer ||
        d.revision != revision || workspace != 0)
        return reject("The scene changed. Reopen the sprite sheet.");
    auto it = clipById(scene, d.clip.id);
    if (d.create ? it != scene.spriteClips.end() || scene.spriteClips.size() >= 4096
                 : it == scene.spriteClips.end() || e->spriteClip != d.clip.id)
        return reject("Choose a valid sprite clip or make room for a new one.");
    try {
        (void)SpriteTimeline(d.clip);
    } catch (const std::exception& ex) {
        return reject(ex.what());
    }
    if (d.clip.name.find_first_not_of(' ') == std::string::npos)
        return reject("Give this clip a name.");
    size_t total = d.clip.frames.size();
    for (const auto& clip : scene.spriteClips)
        if (clip.id != d.clip.id)
            total += clip.frames.size();
    if (total > 65536)
        return reject("This scene allows up to 65,536 custom sprite frames.");
    if (!d.create && *it != d.clip)
        for (const auto& obj : scene.entities)
            if (obj.spriteClip == d.clip.id && obj.locked)
                return reject("A sprite using this clip is locked. Make a copy to edit independently.");
    // Existing artwork can be offline. Preserve timing and name edits when
    // they leave all current bindings and cell dimensions unchanged.
    if (d.create || it->columns != d.clip.columns || it->rows != d.clip.rows) {
        auto issue = gridIssue(renderer, scene, *e, d.clip, !d.create, d.width, d.height);
        if (!issue.empty())
            return reject(issue);
    }
    if (d.create) {
        scene.spriteClips.push_back(d.clip);
        e->spriteClip = d.clip.id;
        commit("Sprite clip created");
    } else if (*it != d.clip) {
        *it = d.clip;
        commit("Sprite clip updated");
    }
    d = {};
    showSprite = false;
    return true;
}

bool Studio::assignSpriteClip(Entity& e, uint32_t id) {
    if (simulating || playing || writer || e.locked || e.shape != Shape::Sprite || workspace != 0)
        return false;
    if (id == e.spriteClip)
        return true;
    if (id) {
        auto it = clipById(scene, id);
        if (it == scene.spriteClips.end()) {
            status = "Clip unavailable";
            return false;
        }
        auto issue = gridIssue(renderer, scene, e, *it, false);
        if (!issue.empty()) {
            status = issue;
            return false;
        }
    }
    e.spriteClip = id;
    commit(id ? "Sprite clip assigned" : "Full image restored");
    return true;
}

bool Studio::deleteSpriteClip(Entity& e) {
    if (!e.spriteClip || e.shape != Shape::Sprite || e.locked || simulating || playing || writer ||
        workspace != 0)
        return false;
    auto it = clipById(scene, e.spriteClip);
    if (it == scene.spriteClips.end())
        return false;
    for (const auto& obj : scene.entities)
        if (obj.id != e.id && obj.spriteClip == e.spriteClip) {
            status = "Detach other sprites before deleting this clip";
            return false;
        }
    scene.spriteClips.erase(it);
    e.spriteClip = 0;
    spriteEdit = {};
    showSprite = false;
    commit("Sprite clip deleted");
    return true;
}

bool Studio::deleteUnusedClip(uint32_t id) {
    if (!id || workspace != 0 || simulating || playing || writer || spriteEdit.entity)
        return false;
    auto it = clipById(scene, id);
    if (it == scene.spriteClips.end() || std::any_of(scene.entities.begin(), scene.entities.end(),
                                                     [=](const auto& e) { return e.spriteClip == id; }))
        return false;
    scene.spriteClips.erase(it);
    commit("Unused sprite clip deleted");
    return true;
}

void Studio::unusedClipDialog() {
    if (!I::IsPopupOpen("Unused sprite clips"))
        return;
    const auto size = I::GetIO().DisplaySize;
    I::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always, {.5f, .5f});
    I::SetNextWindowSize({456, 368});
    if (!I::BeginPopupModal("Unused sprite clips", nullptr,
                            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoScrollbar))
        return;
    auto& state = unusedClips;
    // Build once per scene revision. Always check real bindings again at delete.
    if (state.revision != revision || I::IsWindowAppearing()) {
        state = {};
        state.revision = revision;
        std::unordered_set<uint32_t> referenced;
        for (const auto& obj : scene.entities)
            if (obj.spriteClip)
                referenced.insert(obj.spriteClip);
        for (size_t i = 0; i < scene.spriteClips.size(); ++i)
            if (!referenced.contains(scene.spriteClips[i].id))
                state.rows.push_back(i);
    }
    note("Select one unused clip. Its source image stays intact.");
    I::BeginChild("##unused", {0, -37}, ImGuiChildFlags_Borders);
    if (state.rows.empty())
        note("Every clip is in use. Choose Full image on a sprite to detach its clip.");
    ImGuiListClipper list;
    list.Begin(int(state.rows.size()));
    while (list.Step())
        for (int row = list.DisplayStart; row < list.DisplayEnd; ++row) {
            const auto& clip = scene.spriteClips[state.rows[row]];
            I::PushID(int(clip.id));
            const auto pos = I::GetCursorScreenPos();
            const float span = width();
            if (I::Selectable("##unbound", state.id == clip.id, ImGuiSelectableFlags_NoAutoClosePopups,
                              {0, 28}))
                state.id = clip.id;
            const auto id = "#" + std::to_string(clip.id);
            const float offset = span - I::CalcTextSize(id.c_str()).x;
            fittedText({pos.x + 2, pos.y + 5}, offset - 12, cream, clip.name);
            fittedText({pos.x + offset, pos.y + 5}, span - offset + 1, muted, id);
            if (I::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                I::SetTooltip("%s\n%d × %d cells   /   %d fps", clip.name.c_str(), clip.columns, clip.rows,
                              clip.fps);
            I::PopID();
        }
    I::EndChild();
    const float half = (width() - 7) * .5f;
    const bool cancel = button("Cancel", half, 3) || I::IsKeyPressed(ImGuiKey_Escape, false);
    I::SameLine();
    I::BeginDisabled(!state.id);
    const bool remove = button("Delete selected clip", half, 1);
    I::EndDisabled();
    if (cancel || (remove && deleteUnusedClip(state.id))) {
        state = {};
        I::CloseCurrentPopup();
    }
    I::EndPopup();
}

const SpriteTimeline* Studio::spriteTimeline(uint32_t id) {
    if (spriteRevision != revision) {
        spriteLibrary.sync(scene.spriteClips);
        spriteRevision = revision;
    }
    return spriteLibrary.find(id);
}

bool Studio::jumpSpriteFrame(uint32_t entity, int frame, int cycleDelta) {
    const auto* e = find(scene, entity);
    if (!e || e->shape != Shape::Sprite || !e->spriteClip || playing || writer || simulating)
        return false;
    auto it = clipById(scene, e->spriteClip);
    if (it == scene.spriteClips.end())
        return false;
    const auto* clip = spriteTimeline(it->id);
    if (!clip || frame < 0 || frame >= clip->frameCount())
        return false;
    const auto& a = e->animation;
    // Invert the same tick boundary used by the sampler. A float conversion here
    // can move an exact frame jump one cell backward at fractional rates.
    const auto first = it->frames.empty()
                           ? uint64_t(frame)
                           : std::accumulate(it->frames.begin(), it->frames.begin() + frame, uint64_t(0),
                                             [](uint64_t n, const SpriteFrame& f) { return n + f.ticks; });
    const double rate = double(a.speed) * it->fps, offset = double(a.offset) * it->fps;
    const double period = double(clip->totalTicks());
    const double cycles = (offset - double(first)) / period;
    const double tick =
        double(first) + (a.loop ? period * (rate < 0 ? std::floor(cycles) : std::ceil(cycles)) : 0);
    double t = rate == 0 ? 0 : (tick - offset) / rate;
    auto matchesFrame = [&](double at) {
        return at >= 0 && at <= scene.duration && clip->sample(at, a).frame == frame;
    };
    if (workspace == 2 && a.loop && rate != 0) {
        // Stay in the current repetition when stepping a long sequence.
        // Test scene-time boundaries to avoid slipping back on an exact wrap.
        auto reached = [&](double cycle) {
            const double boundary = (cycle * period - offset) / rate;
            return rate > 0 ? time >= boundary : time <= boundary;
        };
        double cycle = std::floor(std::fma(time, rate, offset) / period);
        if (!reached(cycle))
            --cycle;
        else if (reached(cycle + 1))
            ++cycle;
        const double local = (double(first) + period * (cycle + cycleDelta) - offset) / rate;
        if (matchesFrame(local))
            t = local;
    }
    if (!matchesFrame(t)) {
        // The scene may cut through a hold or a non-looping end frame.
        if (matchesFrame(0))
            t = 0;
        else if (matchesFrame(scene.duration))
            t = scene.duration;
        else {
            status = rate == 0 ? "Increase sprite speed to advance" : "Frame outside the sequence";
            return false;
        }
    }
    switchWorkspace(2);
    if (selection != entity)
        select(entity);
    seek(t);
    return true;
}

void Studio::spriteTiming(const Entity& e, bool sequence) {
    auto* clip = spriteTimeline(e.spriteClip);
    if (!clip)
        return;
    if (sequence)
        section("Sprite playback");
    const double seconds = sequence ? time : simulating ? preview.sampleTime : scene.sampleTime;
    const auto sample = clip->sample(seconds, e.animation);
    const int count = clip->frameCount();
    I::TextColored(color(muted), "Cell %d   /   %.4g s at 1×", sample.cell, clip->duration());
    if (!sequence) {
        const float half = (width() - 7) * .5f;
        if (button("Cinematic", half, 3)) {
            const auto id = e.id;
            switchWorkspace(2);
            select(id);
        }
        hint("Scrub the sequence and jump to specific sprite frames");
        I::SameLine();
        const auto& image = sheetImage(scene, e);
        I::BeginDisabled(image.empty());
        if (button("Fit cell", half, 3)) {
            int w, h;
            if (!renderer.spriteView(image, w, h) && !imageDimensions(image, w, h))
                status = "Cannot read the image size for this sprite";
            else if (w % sample.columns || h % sample.rows)
                status = gridError;
            else {
                auto* obj = find(scene, e.id);
                const auto size =
                    std::clamp(obj->size.y * float(w) * sample.rows / (h * sample.columns), .001f, 100000.f);
                if (size != obj->size.x) {
                    obj->size.x = size;
                    commit("Sprite width fitted to cell");
                }
            }
        }
        I::EndDisabled();
        hint(image.empty() ? "This material has no color map to fit."
                           : "Match the cell aspect ratio by adjusting width. Height stays fixed.");
        return;
    }
    int frame = sample.frame + 1, cycleDelta = 0;
    bool jump = integer("Frame", frame, 1, count);
    hint("Jump to a frame in playback order. Ctrl + click to type its number.");
    const float half = (width() - 7) * .5f;
    I::BeginDisabled(!e.animation.loop && frame == 1);
    if (button("Previous", half, 3)) {
        cycleDelta = frame == 1 ? -1 : 0;
        frame = frame == 1 ? count : frame - 1;
        jump = true;
    }
    I::EndDisabled();
    I::SameLine();
    I::BeginDisabled(!e.animation.loop && frame == count);
    if (button("Next", half, 3)) {
        cycleDelta = frame == count ? 1 : 0;
        frame = frame == count ? 1 : frame + 1;
        jump = true;
    }
    I::EndDisabled();
    if (jump)
        jumpSpriteFrame(e.id, std::clamp(frame, 1, count) - 1, cycleDelta);
}

void Studio::spriteControls(Entity& e) {
    section("Sprite animation");
    auto current = clipById(scene, e.spriteClip);
    label("Clip");
    const auto pos = I::GetCursorScreenPos();
    const float textRoom = width() - I::GetFrameHeight() - 16;
    static const std::string fullImage = "Full image";
    const auto& name = current == scene.spriteClips.end() ? fullImage : current->name;
    if (I::BeginCombo("##spriteClip", "")) {
        if (I::Selectable("Full image", e.spriteClip == 0))
            assignSpriteClip(e, 0);
        ImGuiListClipper rows;
        rows.Begin(int(scene.spriteClips.size()));
        while (rows.Step())
            for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
                const auto& clip = scene.spriteClips[i];
                I::PushID(int(clip.id));
                const auto p = I::GetCursorScreenPos();
                const float span = width();
                if (I::Selectable("##clip", e.spriteClip == clip.id, 0, {0, I::GetTextLineHeight()}))
                    assignSpriteClip(e, clip.id);
                fittedText(p, span, cream, clip.name);
                if (I::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    I::SetTooltip("%s   •   #%u\n%d × %d cells   /   %d fps", clip.name.c_str(), clip.id,
                                  clip.columns, clip.rows, clip.fps);
                I::PopID();
            }
        if (!scene.spriteClips.empty()) {
            I::Separator();
            if (I::Selectable("Unused clips…"))
                unusedClips.open = true;
        }
        I::EndCombo();
    } else if (I::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        I::SetTooltip("%s\nChoose Full image to detach without deleting a clip.", name.c_str());
    fittedText({pos.x + 8, pos.y + 6}, textRoom, cream, name);
    const float half = (width() - 7) * .5f;
    if (button("New clip", half, 1))
        beginSpriteEdit(e, true);
    I::SameLine();
    I::BeginDisabled(!e.spriteClip);
    if (button("Edit sheet", half, 3))
        beginSpriteEdit(e, false);
    I::EndDisabled();
    I::PushStyleVar(ImGuiStyleVar_ItemSpacing, {width() < 230 ? 4.f : 9.f, 7});
    I::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, {4, 4});
    if (I::Checkbox("Flip X", &e.flipX))
        commit("Sprite flipped horizontally");
    I::SameLine();
    if (I::Checkbox("Flip Y", &e.flipY))
        commit("Sprite flipped vertically");
    if (e.spriteClip) {
        I::SameLine();
        if (I::Checkbox("Loop", &e.animation.loop))
            commit("Sprite looping changed");
    }
    I::PopStyleVar(2);
    if (!e.spriteClip)
        return;
    changed(number("Speed", e.animation.speed, .01f, -100, 100, "%.3g×"));
    hint("Negative speeds reverse playback. Zero holds the frame at the offset.");
    changed(number("Offset", e.animation.offset, .005f, -86400, 86400, "%.6g s"));
    hint("Local clip time in seconds at scene time zero");
    spriteTiming(e, false);
}

void Studio::spriteSheetPanel(const Entity& e, int w, int h) {
    auto& d = spriteEdit;
    auto& c = d.clip;
    const int cells = c.columns * c.rows;
    const int frames = c.frames.empty() ? cells : int(c.frames.size());
    const auto ticks =
        c.frames.empty() ? uint64_t(cells)
                         : std::accumulate(c.frames.begin(), c.frames.end(), uint64_t(0),
                                           [](uint64_t sum, const SpriteFrame& f) { return sum + f.ticks; });
    int cell = d.cell, step = d.step;
    if (d.playing && d.timeline) {
        const auto sample = d.timeline->sample(I::GetTime() - d.start, {});
        cell = sample.cell;
        step = sample.frame;
    }
    auto* dl = I::GetWindowDrawList();
    const float span = width();
    if (spriteAtlas)
        I::TextColored(color(gold), "%d × %d px    /    %d cells%s", w, h, cells,
                       e.material ? "    /    Material color map" : "");
    else if (d.imageError.empty())
        txt(gold, "Material has no color map    /    Grid only");
    else {
        txt(rose, "Image unavailable    /    Grid only");
        if (I::IsItemHovered())
            I::SetTooltip("%s\nCheck the image path, then reload linked visuals.", d.imageError.c_str());
    }
    const auto p = I::GetCursorScreenPos();
    const float height = I::GetContentRegionAvail().y - 141;
    I::InvisibleButton("##atlas", {span, height});
    dl->AddRectFilled(p, {p.x + span, p.y + height}, ink(field), 6);
    const float aspect = spriteAtlas ? float(w) / h : float(c.columns) / c.rows;
    const float imageW = std::min(span - 18, (height - 18) * aspect), imageH = imageW / aspect;
    const ImVec2 a{p.x + (span - imageW) * .5f, p.y + (height - imageH) * .5f};
    const ImVec2 b{a.x + imageW, a.y + imageH};
    if (spriteAtlas)
        dl->AddImage((ImTextureID)spriteAtlas.Get(), a, b);
    const float dx = imageW / c.columns, dy = imageH / c.rows;
    dl->AddRect(a, b, ink(cream, .4f));
    if (dx >= 5)
        for (int x = 1; x < c.columns; ++x)
            dl->AddLine({a.x + dx * x, a.y}, {a.x + dx * x, b.y}, ink(cream, .55f));
    if (dy >= 5)
        for (int y = 1; y < c.rows; ++y)
            dl->AddLine({a.x, a.y + dy * y}, {b.x, a.y + dy * y}, ink(cream, .55f));
    auto outline = [&](int index, ImU32 tint) {
        if (index < 0 || index >= cells)
            return;
        const float x = a.x + dx * (index % c.columns), y = a.y + dy * (index / c.columns);
        dl->AddRect({x, y}, {x + dx, y + dy}, ink(bg), 0, 0, 4);
        dl->AddRect({x, y}, {x + dx, y + dy}, tint, 0, 0, 2);
    };
    if (I::IsItemHovered() && I::IsMouseHoveringRect(a, b)) {
        auto m = I::GetMousePos();
        const int x = std::clamp(int((m.x - a.x) / dx), 0, c.columns - 1);
        const int y = std::clamp(int((m.y - a.y) / dy), 0, c.rows - 1);
        const int index = y * c.columns + x;
        outline(index, ink(cream));
        I::SetTooltip("Cell %d   /   Column %d, row %d", index, x + 1, y + 1);
        if (I::IsMouseClicked(0)) {
            selectSpriteStep(-1);
            cell = d.cell = index;
            d.ticks = 1;
            step = -1;
        }
    }
    outline(cell, ink(gold));
    note("Pick a cell, then add it to the custom order.");
    pad(1);
    const auto thumb = I::GetCursorScreenPos();
    constexpr float size = 90;
    dl->AddRectFilled(thumb, {thumb.x + size, thumb.y + size}, ink(field), 6);
    if (spriteAtlas && cell >= 0 && cell < cells) {
        const float ratio = dx / dy;
        const float tw = std::min(size - 10, (size - 10) * ratio), th = tw / ratio;
        ImVec2 tl{thumb.x + (size - tw) * .5f, thumb.y + (size - th) * .5f};
        int x = cell % c.columns, y = cell / c.columns;
        // ImGui linearly filters the atlas. Inset to the edge texel centers so
        // the thumbnail never imports color from an adjacent frame.
        ImVec2 uv0{float(x) / c.columns + .5f / w, float(y) / c.rows + .5f / h};
        ImVec2 uv1{float(x + 1) / c.columns - .5f / w, float(y + 1) / c.rows - .5f / h};
        if (e.flipX)
            std::swap(uv0.x, uv1.x);
        if (e.flipY)
            std::swap(uv0.y, uv1.y);
        dl->AddImage((ImTextureID)spriteAtlas.Get(), tl, {tl.x + tw, tl.y + th}, uv0, uv1);
    }
    I::Dummy({size, size});
    I::SameLine(0, 14);
    I::BeginGroup();
    if (step < 0 && c.frames.empty())
        step = cell;
    if (step >= 0)
        I::Text("Cell %d    /    Frame %d of %d", cell, step + 1, frames);
    else
        I::Text("Cell %d    /    New frame", cell);
    I::TextDisabled("%d fps    /    %.5g s at 1×", c.fps, double(ticks) / c.fps);
    if (button(d.playing ? "Stop preview" : "Play clip", 146, 1)) {
        if (d.playing)
            d.playing = false;
        else {
            try {
                d.timeline = std::make_unique<SpriteTimeline>(c);
                d.start = I::GetTime();
                d.playing = true;
                d.error.clear();
            } catch (const std::exception& ex) {
                d.error = ex.what();
            }
        }
    }
    hint("Loop this draft at its own rate. Sprite speed and offset apply in Cinematic.");
    I::EndGroup();
}

void Studio::spriteOrderPanel() {
    auto& d = spriteEdit;
    auto& c = d.clip;
    auto& order = c.frames;
    label("Name");
    bool modified = edit("##clipName", c.name, "Clip name");
    modified |= integer("Columns", c.columns, 1, 256);
    modified |= integer("Rows", c.rows, 1, 256);
    modified |= integer("FPS", c.fps, 1, 1000);
    hint("Ticks per second. A hold of two ticks lasts twice as long.");
    I::Separator();
    const int cells = c.columns * c.rows;
    if (d.step >= 0)
        I::TextColored(color(gold), "Edit frame %d    /    %zu", d.step + 1, order.size());
    else {
        txt(gold, "New frame");
        d.cell = std::clamp(d.cell, 0, cells - 1);
    }
    bool update = integer("Cell", d.cell, 0, cells - 1);
    hint("Cell 0 is at the top left. Count across each row.");
    update |= integer("Hold ticks", d.ticks, 1, 1000000);
    if (update) {
        d.cell = std::clamp(d.cell, 0, cells - 1);
        if (d.step >= 0)
            order[d.step] = {d.cell, d.ticks};
        modified = true;
    }
    const auto part = (width() - 21) / 4;
    I::BeginDisabled(order.size() >= 4096 || d.cell >= cells);
    if (button("Add", part, 1)) {
        order.push_back({d.cell, d.ticks});
        selectSpriteStep(int(order.size()) - 1);
        modified = true;
    }
    I::EndDisabled();
    hint("Append this cell and hold to the custom order");
    auto shift = [&](int by, const char* name) {
        I::SameLine();
        const int dest = d.step + by;
        I::BeginDisabled(d.step < 0 || dest < 0 || dest >= int(order.size()));
        if (button(name, part, 3)) {
            std::swap(order[d.step], order[dest]);
            selectSpriteStep(dest);
            modified = true;
        }
        I::EndDisabled();
    };
    shift(-1, "Earlier");
    shift(1, "Later");
    I::SameLine();
    I::BeginDisabled(d.step < 0);
    if (button("Remove", part, 3)) {
        order.erase(order.begin() + d.step);
        selectSpriteStep(std::min(d.step, int(order.size()) - 1));
        modified = true;
    }
    I::EndDisabled();
    I::BeginChild("##frames", {0, -37}, ImGuiChildFlags_Borders);
    if (order.empty()) {
        txt(cream, "All cells in sheet order");
        note("One tick per cell, left to right.");
    } else {
        ImGuiListClipper rows;
        rows.Begin(int(order.size()));
        if (d.reveal && d.step >= 0)
            rows.IncludeItemByIndex(d.step);
        while (rows.Step())
            for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
                const auto& f = order[i];
                char row[96];
                std::snprintf(row, sizeof(row), "%4d     Cell %d     /     %d tick%s", i + 1, f.cell, f.ticks,
                              f.ticks == 1 ? "" : "s");
                I::PushStyleColor(ImGuiCol_Text, color(f.cell >= cells ? rose : cream));
                if (I::Selectable(row, d.step == i, ImGuiSelectableFlags_NoAutoClosePopups)) {
                    selectSpriteStep(i);
                    d.reveal = false;
                }
                I::PopStyleColor();
                if (d.reveal && d.step == i) {
                    I::SetScrollHereY();
                    d.reveal = false;
                }
            }
    }
    I::EndChild();
    I::BeginDisabled(order.empty());
    if (button("Use full sheet", -1, 3)) {
        order.clear();
        selectSpriteStep(-1);
        d.cell = 0;
        d.ticks = 1;
        modified = true;
    }
    I::EndDisabled();
    hint("Clear the custom order in this draft. Cancel to keep the original order.");
    if (modified) {
        d.playing = d.confirmDelete = false;
        d.error.clear();
    }
}

void Studio::spriteDialog() {
    if (!I::IsPopupOpen("Sprite sheet"))
        return;
    const auto size = I::GetIO().DisplaySize;
    I::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always, {.5f, .5f});
    I::SetNextWindowSize({std::min(size.x - 24, 816.f), std::min(size.y - 24, 604.f)});
    if (!I::BeginPopupModal("Sprite sheet", nullptr,
                            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoScrollbar))
        return;
    auto& d = spriteEdit;
    auto* e = find(scene, d.entity);
    if (!e || e->shape != Shape::Sprite || d.revision != revision || e->locked) {
        d = {};
        I::CloseCurrentPopup();
        I::EndPopup();
        return;
    }
    const int w = d.width, h = d.height;
    spriteAtlas = d.texture;
    const float height = I::GetContentRegionAvail().y - 62;
    I::BeginChild("##imageView", {430, height}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    spriteSheetPanel(*e, w, h);
    I::EndChild();
    I::SameLine(0, 14);
    I::BeginChild("##clipSettings", {0, height});
    spriteOrderPanel();
    I::EndChild();
    if (d.confirmDelete)
        txt(rose,
            "Detach and delete this clip? Undo restores the clip and assignment. The image stays intact.");
    else if (!d.error.empty())
        txt(rose, d.error.c_str());
    else if (spriteAtlas && (w % d.clip.columns != 0 || h % d.clip.rows != 0))
        txt(rose, gridError);
    else if (d.create)
        txt(muted, "Apply to add this clip to the scene and assign it to this sprite.");
    else if (d.users > 1)
        I::TextColored(color(gold),
                       "Shared by %d sprites. Apply updates every user. Make a copy for this sprite only.",
                       d.users);
    else
        txt(muted, "Used by this sprite only. Apply saves all changes in one undo step.");

    bool close = false;
    const bool esc = I::IsKeyPressed(ImGuiKey_Escape, false);
    const float end = I::GetCursorPosX() + width();
    if (d.confirmDelete) {
        I::SetCursorPosX(end - 256);
        if (button("Keep clip", 117, 3) || esc)
            d.confirmDelete = false;
        I::SameLine();
        if (button("Delete clip", 132, 2) && !esc)
            close = deleteSpriteClip(*e);
    } else {
        if (!d.create) {
            I::BeginDisabled(d.users > 1);
            if (button("Delete clip…", 124, 1))
                d.confirmDelete = true;
            I::EndDisabled();
            if (d.users > 1)
                hint("Choose Full image on the other sprites to detach them first.");
            I::SameLine();
            I::BeginDisabled(scene.spriteClips.size() >= 4096);
            if (button("Make a copy", 124, 3)) {
                d.create = true;
                d.users = 1;
                d.clip.id = freeClipId(scene);
                if (d.clip.name.size() <= 121)
                    d.clip.name += " copy";
                d.error.clear();
            }
            I::EndDisabled();
            I::SameLine();
        }
        I::SetCursorPosX(end - 256);
        if (button("Cancel", 117, 3) || esc)
            close = true;
        I::SameLine();
        if (button("Apply", 132, 2) && !close)
            close = applySpriteEdit();
    }
    if (close) {
        d = {};
        I::CloseCurrentPopup();
    }
    I::EndPopup();
}
} // namespace meridian
