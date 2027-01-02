#include "editor/controls.hpp"
#include <chrono>
#include <initializer_list>
#include <numbers>
namespace meridian {
using namespace controls;

void Studio::init(NativeWindow hwnd, ID3D11Device* device, ID3D11DeviceContext* ctx) {
    window = hwnd;
    renderer.init(device, ctx);
    auto& io = I::GetIO();
    auto& style = I::GetStyle();
    style.FontSizeBase = 18;
    style.WindowPadding = {14, 12};
    style.ItemSpacing = {7, 7};
    style.FramePadding = {8, 6};
    style.FrameRounding = 5;
    style.PopupRounding = 9;
    style.GrabRounding = 4;
    style.ScrollbarSize = 10;
    style.WindowBorderSize = 0;
    style.WindowRounding = 0;
    style.WindowTitleAlign = {.05f, .5f};
    style.DisabledAlpha = .45f;
    auto c = style.Colors;
    c[ImGuiCol_Text] = color(cream);
    c[ImGuiCol_TextDisabled] = color(muted);
    c[ImGuiCol_WindowBg] = color(panel);
    c[ImGuiCol_PopupBg] = color(0x26212b);
    c[ImGuiCol_Border] = color(edge);
    c[ImGuiCol_Separator] = color(edge);
    c[ImGuiCol_FrameBg] = color(field);
    c[ImGuiCol_FrameBgHovered] = color(0x3a303e);
    c[ImGuiCol_FrameBgActive] = color(0x493340);
    c[ImGuiCol_Button] = color(raised);
    c[ImGuiCol_ButtonHovered] = color(0x4a3949);
    c[ImGuiCol_ButtonActive] = color(0x613348);
    c[ImGuiCol_Header] = color(0x4c303e);
    c[ImGuiCol_HeaderHovered] = color(0x433442);
    c[ImGuiCol_HeaderActive] = color(0x653748);
    c[ImGuiCol_CheckMark] = color(rose);
    c[ImGuiCol_SliderGrab] = color(rose);
    c[ImGuiCol_SliderGrabActive] = color(gold);
    c[ImGuiCol_TextSelectedBg] = color(0x864a60);
    c[ImGuiCol_NavCursor] = color(gold);
    c[ImGuiCol_TitleBg] = color(raised);
    c[ImGuiCol_TitleBgActive] = color(0x402c3a);
    c[ImGuiCol_PlotHistogram] = color(rose);
    c[ImGuiCol_ModalWindowDimBg] = color(bg, .7f);
#ifdef _WIN32
    wchar_t sys[MAX_PATH]{};
    GetWindowsDirectoryW(sys, MAX_PATH);
    const auto fonts = fs::path(sys) / L"Fonts";
    auto font = [&](const wchar_t* name, float size) {
        auto file = fonts / name;
        return fs::exists(file) ? io.Fonts->AddFontFromFileTTF(utf8(file.wstring()).c_str(), size)
                                : io.Fonts->AddFontDefault();
    };
    ui = font(L"segoeui.ttf", 18);
    bold = font(L"seguisb.ttf", 17);
    serif = font(L"georgia.ttf", 22);
    symbols = font(L"segmdl2.ttf", 15);
#else
    // Use installed fonts. A minimal desktop can still operate with ImGui's built-in face.
    auto font = [&](float size, std::initializer_list<const char*> paths) {
        std::error_code ec;
        for (const char* file : paths) {
            if (!fs::is_regular_file(file, ec))
                continue;
            if (auto* face = io.Fonts->AddFontFromFileTTF(file, size))
                return face;
        }
        return io.Fonts->AddFontDefault();
    };
    constexpr auto sans = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    ui = font(18, {"/usr/share/fonts/truetype/liberation2/LiberationSans-Regular.ttf", sans,
                   "/usr/share/fonts/TTF/DejaVuSans.ttf"});
    bold = font(17, {"/usr/share/fonts/truetype/liberation2/LiberationSans-Bold.ttf",
                     "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                     "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"});
    serif = font(22, {"/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
                      "/usr/share/fonts/TTF/DejaVuSerif.ttf",
                      "/usr/share/fonts/truetype/liberation2/LiberationSerif-Regular.ttf"});
    symbols = font(15, {sans, "/usr/share/fonts/TTF/DejaVuSans.ttf"});
    // Keep each tool's ID and shortcut. Replace Windows private glyphs with
    // ordinary Unicode symbols or a legible text fallback when absent.
    struct Icon {
        ImWchar code, glyph, fallback;
    };
    constexpr Icon icons[] = {
        {0xe7a7, 0x21b6, 'Z'}, {0xe7a6, 0x21b7, 'Y'}, // Undo, redo
        {0xe768, 0x25b6, '>'}, {0xe769, 0x2225, '|'}, {0xe893, 0x21a6, '+'}, // Play, pause, step
        {0xe714, 0x25c9, 'C'}, {0xe7c9, 0x2196, 'Q'}, {0xe759, 0x2725, 'W'}, // Camera, select, move
        {0xe7ad, 0x21bb, 'E'}, {0xe9a6, 0x22a1, 'F'}, {0xe80a, 0x25a6, 'G'}}; // Rotate, frame, grid
    for (const auto& icon : icons)
        symbols->AddRemapChar(icon.code, symbols->IsGlyphInFont(icon.glyph) ? icon.glyph : icon.fallback);
#endif
    io.FontDefault = ui;
}

void Studio::section(const char* title) {
    I::PushStyleVar(ImGuiStyleVar_ItemSpacing, {I::GetStyle().ItemSpacing.x, 6});
    I::Spacing();
    I::Separator();
    I::Spacing();
    I::PopStyleVar();
    I::PushFont(bold, 17);
    txt(gold, title);
    I::PopFont();
}

void Studio::header(float w) {
    bool locked = simulating || playing || writer;
    I::SetCursorPos({18, 17});
    mark(I::GetWindowDrawList(), {32, 29}, 14);
    I::SetCursorPos({58, 15});
    I::PushFont(serif, 23);
    txt(cream, "Meridian");
    I::PopFont();
    const bool compact = w < 1180;
    const float fileX = compact ? 170.f : 182.f;
    I::SetCursorPos({fileX, 13});
    I::BeginDisabled(locked);
    if (button("File    ", 63))
        I::OpenPopup("File");
    I::GetWindowDrawList()->AddTriangleFilled({fileX + 44, 26}, {fileX + 52, 26}, {fileX + 48, 31},
                                              ink(muted));
    if (I::BeginPopup("File")) {
        if (I::MenuItem("Commands…", "Ctrl+P"))
            showCommands = true;
        I::Separator();
        if (I::MenuItem("New scene", "Ctrl+N"))
            showNew = true;
        if (I::MenuItem("Open scene", "Ctrl+O"))
            open(choose(false, sceneFilter));
        if (I::MenuItem("Import asset", "Ctrl+I"))
            import(choose(false, assetFilter));
        if (I::MenuItem("Reload linked visuals")) {
            renderer.clearAssets();
            rigPath.clear();
            repaint = true;
            status = "Reloaded visual assets";
        }
        if (I::MenuItem("Input actions…"))
            beginActionEdit();
        I::Separator();
        if (I::MenuItem("Save", "Ctrl+S"))
            save(false);
        if (I::MenuItem("Save as...", "Ctrl+Shift+S"))
            save(true);
        I::Separator();
        if (I::MenuItem("Export frame…", "Ctrl+E"))
            showStill = true;
        if (I::MenuItem("Export movie…"))
            showExport = true;
        if (I::MenuItem("Portable project…"))
            showProject = true;
        if (workspace == 0 && !scene.spriteClips.empty()) {
            I::Separator();
            if (I::MenuItem("Unused sprite clips…"))
                unusedClips.open = true;
        }
        I::EndPopup();
    }
    I::SameLine();
    I::BeginDisabled(history.empty());
    I::PushFont(symbols, 15);
    if (button("\uE7A7", 33))
        undo(false);
    I::PopFont();
    hint("Undo  •  Ctrl + Z");
    I::EndDisabled();
    I::SameLine();
    I::BeginDisabled(future.empty());
    I::PushFont(symbols, 15);
    if (button("\uE7A6", 33))
        undo(true);
    I::PopFont();
    hint("Redo  •  Ctrl + Y");
    I::EndDisabled();
    // System fonts vary in width. Leave the simulation controls centered and
    // use the compact search button when the full shortcut would crowd them.
    constexpr auto commands = "Commands    Ctrl P";
    constexpr float commandGap = 14;
    const float simulationX = w / 2 - 90;
    const auto& style = I::GetStyle();
    const float commandWidth = std::max(150.f, I::CalcTextSize(commands).x + 2 * style.FramePadding.x);
    const float commandX = I::GetItemRectMax().x - I::GetWindowPos().x + commandGap;
    if (!compact && commandX + commandWidth + style.ItemSpacing.x <= simulationX) {
        I::SameLine(0, commandGap);
        if (button(commands, commandWidth, 3, 32))
            showCommands = true;
        hint("Find a command  •  Ctrl + P");
    } else if (w >= 890) {
        I::SameLine();
        if (button("##commands", 32, 3, 32))
            showCommands = true;
        auto p = I::GetItemRectMin();
        auto* dl = I::GetWindowDrawList();
        auto fg = I::GetColorU32(color(cream));
        dl->AddCircle({p.x + 14, p.y + 14}, 5.5f, fg, 20, 1.7f);
        dl->AddLine({p.x + 18, p.y + 18}, {p.x + 23, p.y + 23}, fg, 1.9f);
        hint("Find a command  •  Ctrl + P");
    }
    I::EndDisabled();
    I::SetCursorPos({simulationX, 13});
    I::BeginDisabled(playing || writer != nullptr);
    if (button(simulating ? "Stop" : "Simulate", 88, 2, 32))
        simulate();
    hint(simulating ? "Stop simulation  •  F5 or Esc" : "Run physics on a copy of the scene  •  F5");
    I::SameLine();
    I::BeginDisabled(!simulating);
    I::PushFont(symbols, 14);
    if (button(paused ? "\uE768" : "\uE769", 34, 3, 32))
        togglePause();
    I::PopFont();
    hint(simulationBound("Space") ? "Pause or resume  •  F6" : "Pause or resume  •  Space or F6");
    I::SameLine();
    I::PushFont(symbols, 14);
    if (button("\uE893", 34, 3, 32))
        singleStep();
    I::PopFont();
    hint(simulating && !paused ? "Pause and advance one physics tick"
                               : "Advance one paused physics tick  •  F7");
    I::EndDisabled();
    I::EndDisabled();
    I::SetCursorPos({w - 278, 13});
    if (button("Help", 52))
        showHelp = true;
    I::SameLine();
    I::BeginDisabled(locked);
    if (button("Save", 57))
        save(false);
    I::SameLine();
    if (button("Export     ", 132, 3, 32))
        I::OpenPopup("Export targets");
    auto p = I::GetItemRectMax();
    I::GetWindowDrawList()->AddTriangleFilled({p.x - 29, p.y - 18}, {p.x - 21, p.y - 18},
                                              {p.x - 25, p.y - 13}, I::GetColorU32(color(muted)));
    if (I::BeginPopup("Export targets")) {
        if (I::MenuItem("Frame (PNG)…", "Ctrl+E"))
            showStill = true;
        if (I::MenuItem("Movie (MP4)…"))
            showExport = true;
        if (I::MenuItem("Portable project…"))
            showProject = true;
        I::EndPopup();
    }
    I::EndDisabled();
}

void Studio::sidebar(float w) {
    I::PushFont(bold, 19);
    I::AlignTextToFramePadding();
    txt(cream, "Hierarchy");
    I::PopFont();
    I::SameLine(w - 54);
    if (button("+", 38, 3, 28))
        I::OpenPopup("Create");
    hint("Create an object");
    if (I::BeginPopup("Create")) {
        for (int i = 0; i < 4; i++)
            if (I::MenuItem(labels[i]))
                primitive(Shape(i));
        I::Separator();
        if (I::MenuItem("Point light"))
            addLight(LightKind::Point);
        if (I::MenuItem("Spot light"))
            addLight(LightKind::Spot);
        if (I::MenuItem("Force field"))
            addField(FieldKind::InverseSquare);
        I::Separator();
        if (I::MenuItem("Import..."))
            import(choose(false, assetFilter));
        I::EndPopup();
    }
    if (focusFilter) {
        I::SetKeyboardFocusHere();
        focusFilter = false;
    }
    bool accepted = false;
    edit("##filter", filter, "Name, type or #ID", &accepted);
    hint("Find an object  •  Ctrl + F");
    if (accepted && !filter.empty()) {
        refreshFilter();
        if (!matches.empty()) {
            select(scene.entities[matches.front()].id);
            scrollToSelection = true;
        }
    }
    I::BeginChild("Objects", {0, -177});
    I::PushFont(symbols, 16);
    txt(gold, "\uE714");
    I::PopFont();
    I::SameLine();
    I::PushFont(ui, 19);
    I::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, {0, .5f});
    if (I::Selectable("Scene camera", selection == 0 && !fieldSelection, 0, {0, 24})) {
        select(0);
        if (workspace != 2)
            switchWorkspace(0);
    }
    I::PopStyleVar();
    const bool hasField =
        workspace != 2 && !scene.fields.empty() && fieldRows(accepted && !filter.empty() && matches.empty());
    if (scene.entities.empty() && !hasField) {
        pad(11);
        I::PushFont(ui, 17);
        note("No objects yet. Add a primitive below, or drop in a model or sprite.");
        I::PopFont();
    }
    refreshFilter();
    if (!filter.empty() && matches.empty() && !hasField)
        note("No matches");
    auto stateButton = [&](const char* key, bool on, bool lock) {
        bool result = I::InvisibleButton(key, {22, 24}, ImGuiButtonFlags_EnableNav);
        auto p = I::GetItemRectMin();
        auto* dl = I::GetWindowDrawList();
        bool hot = I::IsItemHovered() || I::IsItemFocused();
        if (hot)
            dl->AddRectFilled(p, I::GetItemRectMax(), ink(raised), 4);
        ImU32 c = ink(hot ? cream : on ? (lock ? gold : muted) : muted, hot || on ? 1 : .53f);
        float x = p.x + 11, y = p.y + 12;
        if (lock) {
            dl->AddRect({x - 5, y - 1}, {x + 5, y + 6}, c, 1, 0, 1.3f);
            float dx = on ? 0.f : 3.4f;
            dl->PathArcTo({x + dx, y - 3}, 3.45f, 3.14159265f, 6.2831853f, 12);
            dl->PathStroke(c, 0, 1.4f);
            dl->AddLine({x - 3.45f + dx, y - 3}, {x - 3.45f + dx, y - 1}, c, 1.4f);
            if (on)
                dl->AddLine({x + 3.45f, y - 3}, {x + 3.45f, y - 1}, c, 1.4f);
        } else {
            dl->AddEllipse({x, y}, {7.f, 4.6f}, c, 0, 16, 1.35f);
            if (on)
                dl->AddCircleFilled({x, y}, 2.1f, c, 12);
            else
                dl->AddLine({x - 6, y + 6}, {x + 6, y - 6}, c, 1.4f);
        }
        return result;
    };
    auto stateHint = [&](const Entity& e, bool lock) {
        if (!I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
            return;
        if (!lock && e.locked)
            return I::SetTooltip("Unlock to change visibility");
        size_t affected = 1;
        if (chosen.size() > 1 && chosen.contains(e.id)) {
            affected = std::count_if(scene.entities.begin(), scene.entities.end(), [&](const Entity& obj) {
                return chosen.contains(obj.id) &&
                       (lock ? obj.locked == e.locked : !obj.locked && obj.enabled == e.enabled);
            });
        }
        auto action = lock ? (e.locked ? "Unlock" : "Lock") : (e.enabled ? "Hide" : "Show");
        const char* effect =
            lock ? (e.locked ? "Allow edits and visibility changes" : "Protect edits and visibility")
                 : "Affects rendering and simulation";
        I::SetTooltip("%s %zu object%s  •  %s\n%s", action, affected, affected == 1 ? "" : "s",
                      lock ? "Ctrl + L" : "H", effect);
    };
    ImGuiListClipper clip;
    clip.Begin(int(matches.size()), 31);
    int jump = -1;
    if (scrollToSelection) {
        for (size_t i = 0; i < matches.size(); ++i)
            if (scene.entities[matches[i]].id == selection) {
                jump = int(i);
                break;
            }
        if (jump >= 0)
            clip.IncludeItemByIndex(jump);
        scrollToSelection = false;
    }
    bool duplicates = false, erase = false;
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            auto& e = scene.entities[matches[i]];
            I::PushID(int(e.id));
            const float rowLeft = I::GetCursorScreenPos().x;
            const float rowRight = rowLeft + width();
            float nameWidth = std::max(32.f, width() - 52);
            if (I::Selectable("##item", chosen.contains(e.id), ImGuiSelectableFlags_AllowDoubleClick,
                              {nameWidth, 24})) {
                const auto& io = I::GetIO();
                if (io.KeyShift)
                    rangeSelect(i, io.KeyCtrl);
                else
                    select(e.id, io.KeyCtrl);
                if (!io.KeyCtrl && !io.KeyShift && I::IsMouseDoubleClicked(0) && firstPick.hierarchy == e.id)
                    focus();
                firstPick.hierarchy = !io.KeyCtrl && !io.KeyShift && I::IsMouseReleased(0) ? e.id : 0;
            }
            if (i == jump)
                I::SetScrollHereY();
            auto r = I::GetItemRectMin();
            auto* dl = I::GetWindowDrawList();
            if (chosen.contains(e.id)) {
                const auto end = I::GetItemRectMax();
                const auto shade = I::IsItemActive()    ? ImGuiCol_HeaderActive
                                   : I::IsItemHovered() ? ImGuiCol_HeaderHovered
                                                        : ImGuiCol_Header;
                dl->AddRectFilled({end.x, r.y}, {rowRight, end.y}, I::GetColorU32(shade));
                dl->AddRectFilled({rowLeft, r.y + 1}, {rowLeft + 2, end.y - 1},
                                  I::GetColorU32(color(selection == e.id ? gold : rose)));
            }
            auto tint = lightOnly(e) ? e.light.color : e.color;
            auto swatch = I::ColorConvertFloat4ToU32({tint.x, tint.y, tint.z, e.enabled ? 1.f : .4f});
            dl->AddCircleFilled({r.x + 13, r.y + 15}, lightOnly(e) ? 2.6f : 4.f, swatch);
            if (lightOnly(e))
                dl->AddCircle({r.x + 13, r.y + 15}, 5.4f, swatch, 12, 1.2f);
            fittedText({r.x + 23, r.y + 6}, nameWidth - 23, e.enabled ? cream : muted, e.name);
            if (I::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                I::SetTooltip("%s\n%s   •   #%u\nCtrl + click to toggle, Shift + click for a range",
                              e.name.c_str(), objectKind(e), e.id);
            if (I::BeginPopupContextItem("Object commands")) {
                if (I::IsWindowAppearing() && !chosen.contains(e.id))
                    select(e.id);
                if (I::MenuItem("Frame selection", "F"))
                    focus();
                if (I::MenuItem(e.locked ? "Unlock" : "Lock", "Ctrl+L"))
                    setLocked(e.id);
                if (I::MenuItem(e.enabled ? "Hide" : "Show", "H", false, !e.locked))
                    setVisibility(e.id);
                if (workspace != 2) {
                    I::Separator();
                    duplicates = I::MenuItem("Duplicate", "Ctrl+D", false, !e.locked);
                    erase = I::MenuItem("Delete", "Delete", false, !e.locked);
                }
                I::EndPopup();
            }
            I::SameLine(0, 4);
            if (stateButton("Lock", e.locked, true))
                setLocked(e.id);
            stateHint(e, true);
            I::SameLine(0, 4);
            I::BeginDisabled(e.locked);
            if (stateButton("Visible", e.enabled, false))
                setVisibility(e.id);
            stateHint(e, false);
            I::EndDisabled();
            I::PopID();
        }
    if (duplicates)
        duplicate();
    if (erase)
        remove();
    I::PopFont();
    I::EndChild();
    section("Create");
    float cell = (width() - 7) * .5f;
    for (int i = 0; i < 4; i++) {
        if (i % 2)
            I::SameLine();
        if (button(labels[i], cell, 3, 32))
            primitive(Shape(i));
    }
    if (button("Import asset...", -1, 1, 34))
        import(choose(false, assetFilter));
    hint("GLB, PNG, JPEG, BMP, WAV, MP3, FLAC, M4A   •   Ctrl + I");
}

void Studio::settings() {
    if (workspace == 1) {
        auto& p = scene.physics;
        section("World");
        changed(vec("Gravity   (m/s²)", p.gravity, .05f, -1000, 1000));
        changed(number("Damping", p.damping, .005f, 0, 100, "%.3f"));
        changed(integer("Tick rate", p.hz, 1, 1000));
        hint("Fixed simulation steps per second");
        changed(integer("Iterations", p.iterations, 1, 64));
        hint("Contact solver iterations per tick");
        dynamics(nullptr);
        if (button("Restore defaults", -1, 3)) {
            p = {};
            commit("Physics reset");
        }
        note(scene.dimension == Dimension::Space ? "Bodies move along X, Y and Z."
                                                 : "Bodies move in the XY plane. Z controls visual depth.");
        if (selection == 0)
            note("Select an object to assign its collider and body type.");
        return;
    }
    if (workspace == 2) {
        section("Sequence");
        float minimum = scene.keys.empty() ? .25f : std::max(.25f, scene.keys.back().time);
        for (const auto& e : scene.entities)
            if (!e.keys.empty())
                minimum = std::max(minimum, e.keys.back().time);
        if (number("Length (s)", scene.duration, .05f, minimum, 3600)) {
            time = std::min(double(scene.duration), time);
            dirty = liveEdit = true;
        }
        changed(false);
        if (auto* pose = find(motion, selection)) {
            section("Object track");
            I::TextUnformatted(pose->name.c_str());
            I::BeginDisabled(pose->locked);
            repaint |= vec("Position   (m)", pose->position);
            repaint |= vec("Rotation   (°)", pose->rotation, .35f);
            repaint |= vec("Size   (m)", pose->size, .01f, .001f, 100000);
            I::EndDisabled();
            note(pose->locked ? "This track is locked. Unlock the object in the hierarchy."
                              : "Press K to store this pose before scrubbing. Select Scene camera to edit "
                                "the camera track.");
            if (pose->shape == Shape::Sprite && pose->spriteClip)
                spriteTiming(*pose, true);
            if (pose->shape == Shape::Model && pose->animation.nextClip >= 0)
                rigControls(*pose);
        }
        auto& a = scene.audio;
        if (!a.empty()) {
            section("Sound");
            for (size_t i = 0; i < a.size(); i++) {
                I::PushID(int(i));
            auto name = utf8(nativePath(a[i].path).filename().native());
                if (I::Selectable(name.c_str(), clipIndex == int(i)))
                    clipIndex = int(i);
                I::PopID();
            }
            if (clipIndex >= 0 && clipIndex < int(a.size())) {
                auto& c = a[clipIndex];
                changed(number("Start (s)", c.start, .02f, 0, 3600, "%.3f"));
                changed(number("Trim in", c.trim, .02f, 0, 86400, "%.3f"));
                changed(number("Duration", c.duration, .02f, .001f, 86400, "%.3f"));
                changed(number("Gain", c.gain, .01f, 0, 8));
                if (button("Remove clip", -1, 3)) {
                    a.erase(a.begin() + clipIndex);
                    clipIndex = -1;
                    commit("Clip removed");
                }
            }
        }
    }
    if (workspace == 0) {
        bool live = edit("##sceneName", scene.name, "Scene name");
        if (I::IsItemDeactivatedAfterEdit() && scene.name.empty())
            scene.name = "Untitled";
        changed(live);
    }
    if (workspace == 2 && selection)
        return;
    cameraControls();
    if (workspace == 2) {
        note(scene.dimension == Dimension::Flat
                 ? "Frame a shot and press K before scrubbing. Select an object in the hierarchy to animate "
                   "its transform."
                 : "Frame a shot and press K before scrubbing. A change of camera view starts a cut. "
                   "Select an object in the hierarchy to animate its transform.");
        return;
    }
    section("Rendering");
    changed(number("Scale", scene.renderScale, .01f, .25f, 2, "%.2f x"));
    hint("Internal resolution multiplier, independent of export dimensions");
    auto& env = scene.environment;
    changed(tint("Backdrop", env.background));
    changed(number("Exposure", env.exposure, .01f, .01f, 10));
    changed(number("Sun", env.intensity, .02f, 0, 100));
    changed(number("Ambient", env.ambient, .005f, 0, 10));
    changed(vec("Sun direction", env.sun, .01f, -10, 10));
    if (I::Checkbox("Cast shadows", &env.shadows))
        commit("Shadows changed");
    if (scene.dimension != Dimension::Flat &&
        (scene.style == Style::Realistic || scene.style == Style::Cinematic)) {
        // Keep a full degree value beside the checkbox or move the whole pair
        // to the next row when the inspector or the active font needs more room.
        constexpr auto caption = "Sun diameter";
        const auto& layout = I::GetStyle();
        const float fieldWidth = I::CalcTextSize("5.00°").x + 2 * layout.FramePadding.x + 6;
        const float gap = std::max(layout.ItemSpacing.x, .8f * I::GetFontSize());
        if (I::GetItemRectSize().x + gap + I::CalcTextSize(caption).x + layout.ItemSpacing.x + fieldWidth <=
            width())
            I::SameLine(0, gap);
        I::PushID(caption);
        I::AlignTextToFramePadding();
        txt(muted, caption);
        const bool overLabel = I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        I::SameLine();
        I::SetNextItemWidth(-1);
        I::BeginDisabled(!env.shadows);
        FieldBorder border;
        changed(I::DragFloat("##value", &env.sunDiameter, .01f, 0, maxSunDiameter, "%.2f°",
                             ImGuiSliderFlags_AlwaysClamp));
        I::EndDisabled();
        if (!I::IsItemActive() && (overLabel || I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) ||
                                   (I::IsItemFocused() && I::GetIO().NavVisible)))
            I::SetTooltip("Full angular diameter of the sun, 0° to 5°.\n"
                          "Try 0.53° for daylight. Larger angles soften shadow edges.\n"
                          "0° uses the default shadow filter.\n%s",
                          env.shadows ? "Ctrl + click to enter degrees." : "Enable Cast shadows to edit.");
        I::PopID();
    }
    lightingControls(nullptr);
}
void Studio::setIndividualOrigins(bool enabled) {
    if (drag.mode || viewMoved || simulating || playing || writer || workspace == 2)
        return;
    individualOrigins = enabled;
    status = enabled ? "Pivot set to individual origins" : "Pivot set to selection center";
}
void Studio::groupInspector() {
    auto* active = find(scene, selection);
    if (!active)
        return;
    std::vector<Entity*> targets;
    targets.reserve(chosen.size());
    double sum[3]{};
    for (auto& e : scene.entities) {
        if (!chosen.contains(e.id) || e.locked)
            continue;
        targets.push_back(&e);
        for (int k = 0; k < 3; k++)
            sum[k] += e.position[k];
    }
    section("Selection");
    I::Text("%zu objects    /    %zu locked", chosen.size(), chosen.size() - targets.size());
    const float half = (width() - 7) * .5f;
    if (button("Frame", half, 3))
        focus();
    I::SameLine();
    if (button(active->locked ? "Unlock all" : "Lock all", half, 3))
        setLocked(selection);
    if (targets.empty()) {
        note("Unlock to edit this selection.");
        return;
    }
    if (workspace == 1) {
        section("Physics bodies");
        label("Set motion");
        auto type = targets.front()->body;
        if (choice("##setBody", type, bodyNames)) {
            for (auto obj : targets)
                obj->body = type;
            commit("Body types changed");
        }
        note("Select a single body to edit its mass and collision settings.");
    } else {
        section("Transform");
        Vec3 pivot{};
        for (int i = 0; i < 3; ++i)
            pivot[i] = float(sum[i] / targets.size());
        auto next = pivot;
        auto move = vec("Selection center   (m)", next, .025f, -1e6f, 1e6f);
        if (move)
            for (auto obj : targets)
                for (int i = 0; i < 3; ++i)
                    obj->position[i] = std::clamp(obj->position[i] + (next[i] - pivot[i]), -1e6f, 1e6f);
        changed(move);
        txt(muted, "Align centers");
        float third = (width() - 14) / 3;
        for (int i = 0; i < 3; ++i) {
            if (i)
                I::SameLine();
            if (button(i == 0 ? "X" : i == 1 ? "Y" : "Z", third, 3)) {
                for (auto obj : targets)
                    obj->position[i] = pivot[i];
                commit("Centers aligned");
            }
        }
    }
    constexpr const char* pivots[] = {"Selection center", "Individual origins"};
    int pivotIndex = individualOrigins ? 1 : 0;
    I::BeginDisabled(drag.mode || viewMoved || targets.size() < 2);
    label("Pivot", .24f);
    if (choice("##groupPivot", pivotIndex, pivots))
        setIndividualOrigins(pivotIndex == 1);
    I::EndDisabled();
    if (targets.size() < 2)
        note("Unlock another object to use a group pivot.");
    else
        note(individualOrigins ? "Rotate and scale each object in place."
                               : "Rotate and scale around the center of the unlocked objects.");
    if (workspace == 0) {
        section("Surface");
        auto color = targets.front()->color;
        bool recolor = tint("Set color", color);
        if (recolor)
            for (auto obj : targets)
                obj->color = color;
        changed(recolor);
    }
    section("Actions");
    if (button("Duplicate", half, 3))
        duplicate();
    I::SameLine();
    if (button("Delete", half, 1))
        remove();
}
namespace {
void inspectorHint(const char* text) {
    if (I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) ||
        (I::IsItemFocused() && I::GetIO().NavVisible))
        I::SetTooltip("%s", text);
}
// Share the Size caption row without moving the XYZ fields or the folded
// Face taper and Surface controls. Expansion belongs to this inspector only.
bool bevelButton(ImFont* font, const Entity& box, bool tapering, bool& reveal) {
    const auto key = I::GetID("###boxBevel");
    auto* state = I::GetStateStorage();
    bool open = state->GetBool(key);
    const bool on = box.bevel.radius > 0;
    const auto start = I::GetCursorScreenPos();
    const float right = start.x + width();
    I::PushFont(font, 16);
    I::PushStyleVar(ImGuiStyleVar_FramePadding, {4, 0});
    const float span = std::max(110.f, I::CalcTextSize("    Bevel   Off").x + 24);
    I::SetCursorScreenPos({right - span, start.y - 3});
    if (button(on ? "    Bevel   On###boxBevel" : "    Bevel   Off###boxBevel", span, on || open ? 1 : 3,
               25)) {
        open = !open;
        state->SetBool(key, open);
        reveal = open;
    }
    auto p = I::GetItemRectMin();
    p.x += 13;
    p.y += 12;
    auto* dl = I::GetWindowDrawList();
    const auto arrow = I::GetColorU32(ImGuiCol_Text);
    if (open)
        dl->AddTriangleFilled({p.x - 4, p.y - 2}, {p.x + 4, p.y - 2}, {p.x, p.y + 3}, arrow);
    else
        dl->AddTriangleFilled({p.x - 2, p.y - 4}, {p.x - 2, p.y + 4}, {p.x + 3, p.y}, arrow);
    I::PopStyleVar();
    I::PopFont();
    inspectorHint(tapering     ? "Apply or cancel Face taper before editing the bevel."
                  : box.locked ? "Unlock this box to edit its bevel."
                  : !box.enabled
                      ? "Show this box to edit its bevel."
                      : "Round the edges before Face taper. The physics collider stays unchanged.");
    I::SetCursorScreenPos(start);
    return open;
}
} // namespace
void Studio::inspector() {
    I::PushFont(bold, 19);
    I::AlignTextToFramePadding();
    txt(cream, workspace == 1 ? "Physics" : workspace == 2 ? "Cinematic" : "Inspector");
    I::PopFont();
    auto* e = find(scene, selection);
    // Bring specialized controls into view once on selection.
    const auto source =
        workspace == 0 && chosen.size() == 1 && e && (lightOnly(*e) || e->shape == Shape::Sprite) ? e->id : 0;
    if (source && source != inspectedLight)
        I::SetScrollY(0);
    inspectedLight = source;
    if (workspace == 1) {
        I::SameLine(width() + I::GetCursorPosX() - (e || fieldSelection ? 140 : 70));
        if (button("+ Field", 70, 1, 29)) {
            addField(FieldKind::InverseSquare);
            e = find(scene, selection);
        }
        hint("Add a local force field at the camera target");
    }
    if ((e || fieldSelection) && workspace != 2) {
        I::SameLine(width() + I::GetCursorPosX() - 63);
        if (button("World", 63, 0, 29)) {
            select(0);
            e = nullptr;
            I::SetScrollY(0);
        }
    }
    if (auto* sourceField = selectedField()) {
        if (revealField) {
            I::SetScrollY(0);
            revealField = false;
        }
        fieldControls(*sourceField);
        return;
    }
    if (!e || workspace != 0)
        settings();
    if (workspace == 2 || !e)
        return;
    if (chosen.size() > 1) {
        groupInspector();
        layerActions();
        return;
    }
    if (e->locked) {
        section("Locked");
        if (button("Unlock editing", -1, 1))
            setLocked(e->id);
        hint("Unlock this object  •  Ctrl + L");
    }
    I::BeginDisabled(e->locked);
    if (workspace == 0) {
        const bool emitter = lightOnly(*e);
        section(emitter ? "Local light" : "Object");
        if (emitter) {
            I::SameLine();
            I::TextDisabled(" /  ID %u", e->id);
        }
        bool live = edit("##name", e->name, "Object name");
        if (I::IsItemDeactivatedAfterEdit() && e->name.empty())
            e->name = std::string(objectKind(*e)) + " " + std::to_string(e->id);
        changed(live);
        if (!emitter) {
            I::TextDisabled("%s   /   ID %u", objectKind(*e), e->id);
            if (e->shape == Shape::Sprite)
                spriteControls(*e);
            section("Transform");
            changed(vec("Position   (m)", e->position));
            changed(vec("Rotation   (°)", e->rotation, .35f));
            const bool blocked = !e->enabled || drag.mode || viewMoved || taperEdit.entity;
            bool bevelOpen = false, reveal = false;
            if (e->shape == Shape::Box) {
                I::BeginDisabled(blocked);
                bevelOpen = bevelButton(ui, *e, taperEdit.entity != 0, reveal);
                I::EndDisabled();
            }
            changed(vec("Size   (m)", e->size, .01f, .001f, 100000));
            if (bevelOpen) {
                I::PushID("Bevel");
                I::BeginDisabled(blocked);
                auto& bevel = e->bevel;
                int axis = e->size.y < e->size.x ? 1 : 0;
                if (e->size.z < e->size[axis])
                    axis = 2;
                const float speed = std::max(.000001f, .0025f * e->size[axis]);
                changed(number("Radius (m)", bevel.radius, speed, 0, maxBevelRadius, "%.5g"));
                inspectorHint("Requested radius before Face taper. Zero keeps sharp edges.\n"
                              "Ctrl + click to type metres. The shortest side includes Z in 2D and 2.5D.");
                changed(integer("Steps / half arc", bevel.segments, 1, maxBevelSegments));
                inspectorHint("1 to 8 steps per half arc. More steps make smoother edges and add triangles.");

                const float effective = bevelRadius(*e);
                const bool limited = effective < bevel.radius;
                char summary[64];
                if (limited)
                    std::snprintf(summary, sizeof(summary), "Limited by %c to %.5g m", 'X' + axis, effective);
                else if (effective > 0)
                    std::snprintf(summary, sizeof(summary), "Effective  %.5g m", effective);
                else
                    std::snprintf(summary, sizeof(summary), "Sharp edges");
                const float resetWidth = std::max(62.f, I::CalcTextSize("Reset").x + 16);
                const float right = I::GetCursorPosX() + width();
                I::PushFont(ui, 16);
                I::AlignTextToFramePadding();
                txt(limited ? gold : muted, summary);
                I::PopFont();
                if (I::GetItemRectMax().x + I::GetStyle().ItemSpacing.x <=
                    I::GetWindowPos().x + right - resetWidth)
                    I::SameLine(right - resetWidth);
                I::BeginDisabled(bevel.radius == 0 && bevel.segments == BoxBevel{}.segments);
                if (button("Reset", resetWidth, 3)) {
                    bevel = {};
                    commit("Bevel reset");
                }
                I::EndDisabled();
                inspectorHint("Restore sharp edges and 3 steps per half arc.");
                if (limited)
                    note("49% of the shortest side. The requested radius is kept.");
                if (bevel.radius > 0 && e->taper.scale != 1)
                    note("Bevel is applied before taper.");
                if (bevel.radius > 0 && e->body != Body::None)
                    note(e->collider == Collider::Box ? "The box collider stays sharp."
                                                      : "The sphere collider is unchanged.");
                // Scroll once on expansion. Leave room for limit feedback without
                // moving a field under the pointer during a drag.
                if (reveal && I::GetCursorScreenPos().y > I::GetWindowPos().y + I::GetWindowHeight() - 12)
                    I::SetScrollHereY(.65f);
                I::EndDisabled();
                I::PopID();
            }
            taperControls(*e);
            section("Surface");
            if (e->shape == Shape::Cylinder || e->shape == Shape::Sphere) {
                constexpr const char* modes[] = {"Fixed", "Automatic"};
                int mode = e->detailPixels > 0 ? 1 : 0;
                label("Detail");
                if (choice("##curveDetail", mode, modes)) {
                    e->detailPixels = mode ? 1.f : 0.f;
                    commit(mode ? "Automatic detail enabled" : "Fixed detail restored");
                }
                hint("Automatic preserves your fixed segment count. Switch back to use it again.");
                if (!mode) {
                    changed(integer("Segments", e->segments, 6, 128));
                } else {
                    changed(number("Pixel error", e->detailPixels, .025f, minDetailPixels, maxDetailPixels,
                                   "%.3f px"));
                    hint("Smaller values request a closer fit to the curved surface.\n"
                         "Camera pixels and shadow map texels use the same target.\n"
                         "The most demanding view sets the mesh, up to 128 segments.\n"
                         "The estimate excludes shading, filtering and visibility.");
                    // The inspector runs before this frame's viewport draw.
                    const auto& curves = renderer.stats().curves;
                    if (repaint || !viewportError.empty() || !e->enabled || simulating || playing || writer ||
                        curves.selectedId != e->id || curves.selectedSegments <= 0) {
                        note("Segment count unavailable");
                    } else {
                        I::PushTextWrapPos(0);
                        I::TextColored(
                            color(curves.selectedClipped || curves.selectedSaturated ? gold : muted),
                            "%d segments  /  geometry only", curves.selectedSegments);
                        I::PopTextWrapPos();
                        if (curves.selectedClipped)
                            note("Depth clipping prevents a reliable error estimate.");
                        else if (curves.selectedSaturated)
                            note("The error bound exceeds the target at 128 segments.");
                    }
                }
            }
            changed(tint("Color", e->color));
            changed(number("Roughness", e->roughness, .005f, 0, 1));
            changed(number("Metallic", e->metallic, .005f, 0, 1));
            changed(number("Emission", e->emission, .01f, 0, 100));
            surfaceControls(*e);
        }
        lightingControls(e);
        if (e->shape == Shape::Model)
            rigControls(*e);
        if (!e->path.empty())
            note(utf8(nativePath(e->path).filename().native()).c_str());
    }
    section("Physics body");
    label("Motion");
    if (choice("##body", e->body, bodyNames))
        commit();
    if (e->body != Body::None) {
        label("Collider");
        if (choice("##collider", e->collider, colliders))
            commit();
        if (workspace == 0 && lightOnly(*e)) {
            changed(vec("Collider size   (m)", e->size, .01f, .001f, 100000));
            if (e->light.kind == LightKind::Point)
                changed(vec("Collider rotation   (°)", e->rotation, .35f));
        }
        if (e->body != Body::Static)
            changed(vec("Velocity   (m/s)", e->velocity));
        if (e->body == Body::Dynamic) {
            changed(number("Mass (kg)", e->mass, .025f, .001f, 1e6f));
            changed(number("Gravity scale", e->gravityScale, .01f, -10, 10, "%.2f×"));
            inspectorHint("1× uses world gravity. 0× cancels it and negative values reverse it.\n"
                          "Force fields and applied forces are unchanged.");
        }
        changed(number("Friction", e->friction, .005f, 0, 10));
        changed(number("Bounce", e->restitution, .005f, 0, 1));
        dynamics(e);
    }
    responseControls(*e);
    I::Spacing();
    float w = (width() - 7) / 2;
    if (button("Duplicate", w, 3))
        duplicate();
    I::SameLine();
    if (button("Delete", w, 1))
        remove();
    I::EndDisabled();
    layerActions();
}
} // namespace meridian
