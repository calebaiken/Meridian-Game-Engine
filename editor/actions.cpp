#include "editor/actions.hpp"
#include "editor/controls.hpp"
#include "engine/input_map.hpp"
#include "engine/responses.hpp"
#include <array>
#include <cctype>
#include <utility>

namespace meridian {
using namespace controls;
namespace {
using std::string;
using std::string_view;
constexpr auto keepOpen = ImGuiSelectableFlags_NoAutoClosePopups;
constexpr auto pickerTitle = "Add binding";
constexpr auto fixedDialog =
    ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar;

void center(float w, float h) {
    const auto size = I::GetIO().DisplaySize;
    I::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always, {.5f, .5f});
    I::SetNextWindowSize({w, h});
}

const Action* lookup(const std::vector<Action>& actions, uint32_t id) {
    for (const auto& action : actions)
        if (action.id == id)
            return &action;
    return nullptr;
}

// Keep arbitrary user text out of ImGui IDs, including names containing "##".
void line(int tint, const string& text, float space = 0) {
    if (space <= 0)
        space = width();
    auto p = I::GetCursorScreenPos();
    I::Dummy({space, I::GetTextLineHeight()});
    if (fittedText(p, space, tint, text))
        hint(text.c_str());
}
bool row(int id, const string& text, bool selected, float height = 27) {
    I::PushID(id);
    bool choose = I::Selectable("##row", selected, keepOpen, {0, height});
    auto p = I::GetItemRectMin(), size = I::GetItemRectSize();
    if (I::IsItemVisible() &&
        fittedText({p.x + 7, p.y + (size.y - I::GetFontSize()) * .5f}, size.x - 14, cream, text))
        hint(text.c_str());
    I::PopID();
    return choose;
}

string buttonName(string_view token) {
    if (token == "Left" || token == "Right" || token == "Up" || token == "Down")
        return string(token) + " arrow";
    if (!token.starts_with("Pad"))
        return string(token);
    token.remove_prefix(3);
    if (token == "Left" || token == "Right" || token == "Up" || token == "Down") {
        string name = "D-pad " + string(token);
        name[6] = char(std::tolower(static_cast<unsigned char>(name[6])));
        return name;
    }
    if (token == "LB" || token == "RB")
        return token == "LB" ? "Left bumper" : "Right bumper";
    return token.size() == 1 ? string(token) + " button" : string(token);
}

bool matchesToken(string_view text, string_view needle) {
    return needle.empty() || std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                                         [](unsigned char a, unsigned char b) {
                                             return std::tolower(a) == std::tolower(b);
                                         }) != text.end();
}
bool assigned(const Action& action, string_view token) {
    return std::find(action.bindings.begin(), action.bindings.end(), token) != action.bindings.end();
}
string sharedNames(const ActionDraft& d, string_view token) {
    string names;
    for (const auto& a : d.rows)
        if (a.id != d.rows[d.index].id && assigned(a, token)) {
            if (!names.empty())
                names += ", ";
            names += a.name;
        }
    return names;
}

// Choose a digital button from the engine's catalog. Browsing never listens to a
// live controller or consumes the key that should confirm the user's choice.
void chooseBinding(ActionDraft& d, Action& action) {
    if (!I::IsPopupOpen(pickerTitle))
        return;
    center(436, 446);
    if (!I::BeginPopupModal(pickerTitle, nullptr, fixedDialog))
        return;
    auto& picker = d.picker;
    auto device = [&](const char* title, bool gamepad) {
        if (button(title, 200, picker.gamepad == gamepad ? 1 : 3)) {
            picker = {};
            picker.gamepad = gamepad;
        }
    };
    device("Keyboard", false);
    I::SameLine();
    device("Gamepad", true);
    int delta = 0;
    auto arrows = [](ImGuiInputTextCallbackData* data) {
        *static_cast<int*>(data->UserData) = data->EventKey == ImGuiKey_UpArrow ? -1 : 1;
        return 0;
    };
    const bool reset = std::exchange(picker.focus, false);
    if (reset)
        I::SetKeyboardFocusHere();
    bool enter;
    {
        FieldBorder border;
        I::SetNextItemWidth(-1);
        enter = I::InputTextWithHint(
            "##find", picker.gamepad ? "Search gamepad buttons" : "Search keyboard", picker.search,
            sizeof(picker.search), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory,
            arrows, &delta);
    }
    const bool searchChanged = I::IsItemEdited();
    if (searchChanged)
        picker.cursor = 0;
    std::array<string_view, supportedBindingCount> choices{};
    int count = 0;
    for (auto token : supportedBindings()) {
        if (token.starts_with("Pad") != picker.gamepad || assigned(action, token))
            continue;
        if (matchesToken(token, picker.search) || matchesToken(buttonName(token), picker.search))
            choices[count++] = token;
    }
    int chosen = -1;
    I::BeginChild("Available controls", {0, 241});
    if (!count)
        note("No available buttons match this search.");
    else {
        picker.cursor = (picker.cursor + delta + count) % count;
        if (enter)
            chosen = picker.cursor;
        ImGuiListClipper clip;
        clip.Begin(count, 34);
        clip.IncludeItemByIndex(picker.cursor);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                if (row(i, buttonName(choices[i]), i == picker.cursor))
                    chosen = i;
                if (I::IsItemFocused() && I::GetIO().NavVisible)
                    picker.cursor = i;
                if (i == picker.cursor && (delta || searchChanged || reset))
                    I::SetScrollHereY(.5f);
            }
    }
    I::EndChild();
    if (count) {
        auto shared = sharedNames(d, choices[picker.cursor]);
        if (!shared.empty())
            line(gold, "Also controls " + shared);
        else
            txt(muted, "Use the arrow keys to browse. Enter adds a button.");
    }
    I::SetCursorPosY(404);
    bool cancel = button("Cancel", 96, 3) || I::IsKeyPressed(ImGuiKey_Escape, false);
    I::SameLine();
    I::BeginDisabled(!count);
    if (button("Add", -1, 2))
        chosen = picker.cursor;
    I::EndDisabled();
    if (cancel)
        I::CloseCurrentPopup();
    else if (chosen >= 0 && chosen < count && action.bindings.size() < maxActionBindings) {
        action.bindings.emplace_back(choices[chosen]);
        d.error.clear();
        I::CloseCurrentPopup();
    }
    I::EndPopup();
}

void addAction(ActionDraft& d, const Scene& scene) {
    if (d.rows.size() >= maxActions)
        return;
    Action fresh;
    fresh.id = 1;
    while (lookup(d.rows, fresh.id) || lookup(scene.actions, fresh.id))
        ++fresh.id;
    for (int n = 1;; ++n) {
        fresh.name = "Action " + std::to_string(n);
        if (std::none_of(d.rows.begin(), d.rows.end(), [&](const auto& a) { return a.name == fresh.name; }))
            break;
    }
    d.rows.push_back(std::move(fresh));
    d.index = int(d.rows.size()) - 1;
    d.reveal = d.focusName = true;
    d.error.clear();
}

string drawBindings(ActionDraft& d, Action& action, bool locked) {
    auto& keys = action.bindings;
    I::SetCursorPos({251, 109});
    I::AlignTextToFramePadding();
    I::TextColored(color(gold), "Bindings   %zu / %zu", keys.size(), maxActionBindings);
    I::SameLine(615);
    I::BeginDisabled(locked || keys.size() >= maxActionBindings);
    if (button("Add binding", -1, 3)) {
        d.picker = {};
        I::OpenPopup(pickerTitle);
    }
    I::EndDisabled();
    const auto before = keys.size();
    chooseBinding(d, action);
    I::SetCursorPos({251, 146});
    int remove = -1;
    string sharing;
    I::PushID(int(action.id));
    I::BeginChild("Assigned buttons", {0, 143});
    if (keys.empty())
        note("No bindings yet. Add a button or trigger this action in code.");
    for (int i = 0; i < int(keys.size()); ++i) {
        const string& key = keys[i];
        auto shared = sharedNames(d, key);
        auto name = buttonName(key);
        if (!shared.empty()) {
            if (!sharing.empty())
                sharing += "   •   ";
            sharing += name + " also controls " + shared;
        }
        I::PushID(i);
        I::AlignTextToFramePadding();
        txt(muted, key.starts_with("Pad") ? "Gamepad" : "Keyboard");
        I::SameLine(92);
        txt(cream, name.c_str());
        if (!shared.empty()) {
            I::SameLine(238);
            txt(gold, "Shared");
            hint(shared.c_str());
        }
        // These buttons normally serve a second purpose in the standalone player.
        const char* shortcut = key == "Space"   ? "F6 pause"
                               : key == "Right" ? "F7 step"
                               : key == "M"     ? "F8 mute"
                               : key == "R"     ? "F9 restart"
                                                : nullptr;
        if (shortcut) {
            I::SameLine(308);
            txt(muted, shortcut);
            if (I::IsItemHovered()) {
                const char* alternate = key == "Space"   ? "Use F6 to pause or resume."
                                        : key == "Right" ? "Use F7 to step while paused."
                                        : key == "M"     ? "Use F8 to mute audio in the player."
                                                         : "Use F9 to restart the player.";
                I::SetTooltip("%s controls %s. %s", name.c_str(), action.name.c_str(), alternate);
            }
        }
        I::SameLine(400);
        I::BeginDisabled(locked);
        if (button("Remove", -1, 3, 27))
            remove = i;
        I::EndDisabled();
        I::PopID();
        if (keys.size() > before && i + 1 == int(keys.size()))
            I::SetScrollHereY(1);
    }
    I::EndChild();
    I::PopID();
    if (remove >= 0) {
        keys.erase(keys.begin() + remove);
        d.error.clear();
    }
    return sharing;
}
} // namespace

void Studio::beginActionEdit(uint32_t id) {
    if (simulating || playing || writer || actionEdit.active || project.active || spriteEdit.entity)
        return;
    if (liveEdit)
        commit();
    auto& d = actionEdit;
    d = {};
    d.rows = scene.actions;
    d.revision = revision;
    d.active = showActions = true;
    if (d.rows.empty())
        return;
    d.index = 0;
    for (int i = 0; i < int(d.rows.size()); ++i)
        if (d.rows[i].id == id)
            d.index = i;
    d.reveal = true;
    // Each object appears once per action even when it has three trigger types.
    for (size_t i = 0; i < scene.entities.size(); ++i)
        for (const auto& response : scene.entities[i].responses) {
            auto& rows = d.users[response.action];
            if (rows.empty() || rows.back() != i)
                rows.push_back(i);
        }
    for (auto& [key, rows] : d.users)
        std::stable_partition(rows.begin(), rows.end(), [&](auto i) { return scene.entities[i].locked; });
}

bool Studio::applyActionEdit() {
    auto& d = actionEdit;
    if (!d.active || d.revision != revision || simulating || playing || writer) {
        d.error = "The scene changed. Reopen Input actions.";
        return false;
    }
    try {
        validateActions(d.rows);
    } catch (const std::exception& e) {
        d.error = e.what();
        return false;
    }
    // Check references independently of the visible row and its disabled controls.
    for (const auto& [id, rows] : d.users) {
        if (rows.empty())
            continue;
        const auto* next = lookup(d.rows, id);
        if (!next) {
            d.error = "Remove the linked responses before deleting their action.";
            return false;
        }
        const auto* before = lookup(scene.actions, id);
        if (scene.entities[rows.front()].locked && (!before || *before != *next)) {
            d.error = "Unlock " + scene.entities[rows.front()].name + " before changing its action.";
            return false;
        }
    }
    if (d.index >= 0 && d.index < int(d.rows.size()))
        responsePanel.preferred = d.rows[d.index].id;
    if (d.rows != scene.actions) {
        scene.actions = std::move(d.rows);
        commit("Input actions updated");
    }
    d = {};
    showActions = false;
    return true;
}

void Studio::actionDialog() {
    auto& d = actionEdit;
    if (!d.active || !I::IsPopupOpen("Input actions"))
        return;
    center(770, 518);
    if (!I::BeginPopupModal("Input actions", nullptr, fixedDialog))
        return;
    const bool picking = I::IsPopupOpen(pickerTitle);
    const bool escape = !picking && !I::IsAnyItemActive() && I::IsKeyPressed(ImGuiKey_Escape, false);
    const bool stale = revision != d.revision;
    I::TextColored(color(gold), "Actions   %zu / %zu", d.rows.size(), maxActions);
    I::SameLine(251);
    txt(muted, "Bindings control Simulation. Sequence ignores them.");
    I::SetCursorPos({14, 68});
    I::BeginDisabled(d.rows.size() >= maxActions || stale);
    if (button("Add action", 218, 1))
        addAction(d, scene);
    I::EndDisabled();
    I::SetCursorPos({14, 110});
    I::BeginChild("Action list", {218, 285});
    for (int i = 0; i < int(d.rows.size()); ++i) {
        const auto& a = d.rows[i];
        if (row(int(a.id), std::to_string(i + 1) + "    " + a.name, i == d.index))
            d.index = i;
        if (d.reveal && d.index == i)
            I::SetScrollHereY(.5f);
    }
    d.reveal = false;
    I::EndChild();
    string notice;
    if (stale)
        d.error = "The scene changed. Cancel this draft and reopen Input actions.";
    else if (d.index < 0) {
        I::SetCursorPos({251, 75});
        txt(cream, "Choose Add action to name a control.");
        I::SetCursorPos({251, 106});
        note("Bind a key or gamepad button here. Then select a dynamic body and add a response.");
    } else {
        auto& a = d.rows[d.index];
        auto& users = d.users[a.id];
        const bool locked = !users.empty() && scene.entities[users.front()].locked;
        I::SetCursorPos({251, 68});
        I::AlignTextToFramePadding();
        txt(muted, "Name");
        I::SameLine(325);
        I::PushID(int(a.id));
        I::BeginDisabled(locked);
        if (std::exchange(d.focusName, false))
            I::SetKeyboardFocusHere();
        if (edit("##name", a.name, "Action name"))
            d.error.clear();
        I::EndDisabled();
        I::PopID();
        auto shared = drawBindings(d, a, locked);
        I::SetCursorPos({251, 296});
        if (!shared.empty())
            line(gold, shared);
        else
            txt(muted, "The last button released ends the hold.");
        I::SetCursorPos({251, 322});
        I::TextColored(color(gold), "Linked objects   %zu", users.size());
        I::SetCursorPos({251, 347});
        I::PushID(int(a.id));
        I::BeginChild("Linked objects", {0, 86});
        if (users.empty())
            note("Choose Add response on a dynamic body to use this action.");
        ImGuiListClipper clip;
        clip.Begin(int(users.size()), 25);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                const auto& e = scene.entities[users[i]];
                line(e.locked ? rose : cream,
                     "#" + std::to_string(e.id) + "   " + e.name + (e.locked ? "   •   Locked" : "") +
                         (e.body == Body::Dynamic && e.enabled ? "" : "   •   Inactive"));
            }
        I::EndChild();
        I::PopID();
        if (locked)
            notice = "Select the locked object and press Ctrl + L to unlock " +
                     scene.entities[users.front()].name + ".";
        else if (!users.empty())
            notice = "Remove the linked responses before deleting this action.";
        else if (a.name.size() > maxActionNameBytes)
            notice = "Shorten the action name to 64 UTF-8 bytes or fewer.";
        I::SetCursorPos({14, 403});
        I::BeginDisabled(!users.empty());
        if (button("Delete action", 218, 3)) {
            d.rows.erase(d.rows.begin() + d.index);
            d.index = std::min(d.index, int(d.rows.size()) - 1);
            d.error.clear();
        }
        I::EndDisabled();
    }
    I::SetCursorPos({14, 444});
    if (!d.error.empty())
        line(rose, d.error);
    else if (!notice.empty())
        line(muted, notice);
    else
        txt(muted, "Apply updates the scene in one undo step.");
    I::SetCursorPos({14, 476});
    if (button("Cancel", 96, 3) || escape) {
        d = {};
        showActions = false;
        I::CloseCurrentPopup();
    }
    I::SameLine(565);
    I::BeginDisabled(stale);
    if (button("Apply", -1, 2) && applyActionEdit())
        I::CloseCurrentPopup();
    I::EndDisabled();
    I::EndPopup();
}

namespace {
constexpr const char* triggers[] = {"Accelerate while held", "Change velocity on press",
                                    "Change velocity on release"};
constexpr const char* shortNames[] = {"Held", "Press", "Release"};

bool freePair(const Entity& e, uint32_t id, ResponseKind kind, const Response* current = nullptr) {
    return std::none_of(e.responses.begin(), e.responses.end(),
                        [&](const Response& r) { return &r != current && r.action == id && r.kind == kind; });
}

std::optional<ResponseKind> availableKind(const Entity& e, uint32_t id) {
    for (auto kind : {ResponseKind::Accelerate, ResponseKind::OnPress, ResponseKind::OnRelease})
        if (freePair(e, id, kind))
            return kind;
    return {};
}

// The text is drawn separately so action names have no ImGui syntax and end
// with an ellipsis when the inspector is narrower than the preview.
template <class Rows> void responseMenu(const char* id, const string& preview, Rows rows) {
    FieldBorder border;
    auto pos = I::GetCursorScreenPos();
    auto padding = I::GetStyle().FramePadding;
    auto space = width() - I::GetFrameHeight() - 2 * padding.x;
    I::SetNextItemWidth(-1);
    if (I::BeginCombo(id, "")) {
        rows();
        I::EndCombo();
    }
    if (fittedText({pos.x + padding.x, pos.y + padding.y}, space, cream, preview))
        hint(preview.c_str());
}
} // namespace

bool Studio::addResponse(Entity& e) {
    auto& panel = responsePanel;
    if (simulating || playing || writer || workspace == 2 || e.locked || e.body != Body::Dynamic ||
        actionEdit.active || scene.actions.empty() || e.responses.size() >= maxEntityResponses)
        return false;
    size_t count = 0;
    for (const auto& obj : scene.entities)
        count += obj.responses.size();
    if (count >= maxSceneResponses) {
        panel.error = "The scene already has 65,536 responses. Remove one first.";
        return false;
    }
    auto append = [&](const Action& action) {
        auto kind = availableKind(e, action.id);
        if (!kind)
            return false;
        e.responses.push_back({action.id, *kind, {}});
        panel.entity = e.id;
        panel.index = int(e.responses.size()) - 1;
        panel.preferred = action.id;
        panel.error.clear();
        commit("Input response added");
        return true;
    };
    if (const auto* preferred = lookup(scene.actions, panel.preferred); preferred && append(*preferred))
        return true;
    for (const auto& action : scene.actions)
        if (append(action))
            return true;
    return false;
}

void Studio::responseControls(Entity& e) {
    auto& panel = responsePanel;
    if (panel.entity != e.id) {
        panel.entity = e.id;
        panel.index = 0;
        panel.error.clear();
    }
    auto& responses = e.responses;
    panel.index = std::clamp(panel.index, 0, std::max(0, int(responses.size()) - 1));
    const bool dynamic = e.body == Body::Dynamic;
    section("Input responses");
    if (std::exchange(panel.reveal, false))
        I::SetScrollHereY(0);
    if (button("Input actions…", -1, 3))
        beginActionEdit(responses.empty() ? panel.preferred : responses[panel.index].action);
    if (!dynamic)
        note("Set Motion to Dynamic to respond.");
    if (scene.actions.empty()) {
        if (dynamic)
            note("Create an action to add a response.");
        return;
    }
    if (dynamic) {
        const bool full = responses.size() >= maxEntityResponses;
        const bool pairs = responses.size() >= scene.actions.size() * std::size(triggers);
        I::BeginDisabled(full || pairs);
        const bool add = button("Add response", responses.empty() ? -1 : width() - 88, 1);
        I::EndDisabled();
        if (add && addResponse(e))
            return;
        if (full)
            hint("A body can have up to 32 responses.");
        else if (pairs)
            hint("Every trigger is already assigned. Create another action to add a response.");
    }
    if (responses.empty()) {
        if (!panel.error.empty())
            note(panel.error.c_str());
        return;
    }
    if (dynamic)
        I::SameLine();
    if (button(dynamic ? "Remove" : "Remove response", -1, 3)) {
        responses.erase(responses.begin() + panel.index);
        panel.error.clear();
        commit("Input response removed");
        return;
    }
    if (responses.size() > 1) {
        auto title = [&](int i) {
            const auto& r = responses[i];
            const auto* a = lookup(scene.actions, r.action);
            return std::to_string(i + 1) + " / " + std::to_string(responses.size()) + "    " +
                   shortNames[int(r.kind)] + "    " + (a ? a->name : "Missing action");
        };
        responseMenu("##currentResponse", title(panel.index), [&] {
            for (int i = 0; i < int(responses.size()); ++i) {
                if (row(i, title(i), i == panel.index)) {
                    panel.index = i;
                    I::CloseCurrentPopup();
                }
                if (i == panel.index)
                    I::SetItemDefaultFocus();
            }
        });
    }
    auto& response = responses[panel.index];
    const auto* action = lookup(scene.actions, response.action);
    I::PushID(panel.index);
    txt(muted, "Action");
    responseMenu("##action", action ? action->name : "Missing action", [&] {
        for (const auto& candidate : scene.actions) {
            // Reassign only the action. A trigger change can alter the vector's units.
            const bool available = freePair(e, candidate.id, response.kind, &response);
            const bool current = candidate.id == response.action;
            I::BeginDisabled(!available);
            if (row(int(candidate.id), candidate.name, current)) {
                I::CloseCurrentPopup();
                if (!current) {
                    response.action = panel.preferred = candidate.id;
                    panel.error.clear();
                    commit("Response action changed");
                }
            }
            if (current)
                I::SetItemDefaultFocus();
            I::EndDisabled();
            if (!available)
                hint("This action already uses that response. Select a different response first.");
        }
    });
    txt(muted, "Response");
    responseMenu("##kind", triggers[int(response.kind)], [&] {
        for (int i = 0; i < int(std::size(triggers)); ++i) {
            auto kind = ResponseKind(i);
            bool current = response.kind == kind;
            bool available = freePair(e, response.action, kind, &response);
            I::BeginDisabled(!available);
            if (row(i, triggers[i], current)) {
                I::CloseCurrentPopup();
                if (!current) {
                    response.kind = kind;
                    panel.error.clear();
                    commit("Response trigger changed");
                }
            }
            if (current)
                I::SetItemDefaultFocus();
            I::EndDisabled();
            if (!available)
                hint("This body already has that response for this action.");
        }
    });
    const auto before = response.vector;
    const bool held = response.kind == ResponseKind::Accelerate;
    const auto* title = held ? "Acceleration   (m/s²)" : "Velocity change   (m/s)";
    bool edited = vec(title, response.vector, .025f, -maxResponseComponent, maxResponseComponent,
                      scene.dimension == Dimension::Space ? 3 : 2);
    auto& v = response.vector;
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
        v = before;
        edited = false;
    }
    changed(edited);
    I::PopID();
    if (!panel.error.empty())
        note(panel.error.c_str());
    else if (!action || action->bindings.empty())
        note("No bindings. Assign a button in Input actions or trigger this action in code.");
    else if (!v.x && !v.y && (scene.dimension != Dimension::Space || !v.z))
        note("Enter a signed value to move along a world axis.");
    else
        note(held ? "Adds acceleration while any assigned button is held."
                  : "Adds to velocity once on the specified transition.");
}
} // namespace meridian
