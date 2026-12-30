#include "engine/input_map.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <utility>

namespace meridian {
namespace {
using std::size_t;
using std::string_view;
constexpr auto bindings = std::to_array<string_view>(
    {"A",    "B",     "C",       "D",         "E",        "F",     "G",     "H",        "I",      "J",
     "K",    "L",     "M",       "N",         "O",        "P",     "Q",     "R",        "S",      "T",
     "U",    "V",     "W",       "X",         "Y",        "Z",     "0",     "1",        "2",      "3",
     "4",    "5",     "6",       "7",         "8",        "9",     "Space", "Left",     "Right",  "Up",
     "Down", "Enter", "Tab",     "Backspace", "Shift",    "Ctrl",  "Alt",   "PadA",     "PadB",   "PadX",
     "PadY", "PadUp", "PadDown", "PadLeft",   "PadRight", "PadLB", "PadRB", "PadStart", "PadBack"});
static_assert(bindings.size() == supportedBindingCount && bindings.size() <= 64);
static_assert(maxActions - 1 <= std::numeric_limits<uint8_t>::max());
static_assert(maxActions * maxActionBindings <= std::numeric_limits<uint16_t>::max());

size_t slot(string_view token) noexcept {
    if (token.size() == 1) {
        if ('A' <= token[0] && token[0] <= 'Z')
            return token[0] - 'A';
        if ('0' <= token[0] && token[0] <= '9')
            return 26 + token[0] - '0';
        return bindings.size();
    }
    return size_t(std::find(bindings.begin() + 36, bindings.end(), token) - bindings.begin());
}

bool forbidden(unsigned cp) noexcept {
    // Unicode 16 format controls, with U+200C/D allowed in visible text.
    // Also disallow C0/C1, line and paragraph breaks and noncharacters.
    if (cp < 0xa0)
        return cp < 0x20 || cp >= 0x7f;
    return cp == 0xad || (cp >= 0x600 && cp <= 0x605) || cp == 0x61c || cp == 0x6dd || cp == 0x70f ||
           cp == 0x890 || cp == 0x891 || cp == 0x8e2 || cp == 0x180e || cp == 0x200b || cp == 0x200e ||
           cp == 0x200f || (cp >= 0x2028 && cp <= 0x202e) || (cp >= 0x2060 && cp <= 0x206f) || cp == 0xfeff ||
           (cp >= 0xfff9 && cp <= 0xfffb) || cp == 0x110bd || cp == 0x110cd ||
           (cp >= 0x13430 && cp <= 0x1343f) || (cp >= 0x1bca0 && cp <= 0x1bca3) ||
           (cp >= 0x1d173 && cp <= 0x1d17a) || (cp >= 0xe0000 && cp <= 0xe007f) ||
           (cp >= 0xfdd0 && cp <= 0xfdef) || (cp & 0xffff) >= 0xfffe;
}

bool printableName(string_view name) noexcept {
    if (name.empty() || name.size() > maxActionNameBytes)
        return false;
    bool visible = false;
    for (size_t i = 0; i < name.size();) {
        unsigned cp = uint8_t(name[i++]);
        if (cp >= 0x80) {
            if (cp < 0xc2 || cp > 0xf4)
                return false;
            unsigned n = cp < 0xe0 ? 1 : cp < 0xf0 ? 2 : 3;
            if (name.size() - i < n)
                return false;
            cp &= 0x3fu >> n;
            for (unsigned j = 0; j < n; ++j) {
                unsigned next = uint8_t(name[i++]);
                if ((next & 0xc0u) != 0x80u)
                    return false;
                cp = (cp << 6) | (next & 0x3fu);
            }
            if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) || (cp >= 0xd800 && cp <= 0xdfff) ||
                cp > 0x10ffff)
                return false;
        }
        if (forbidden(cp))
            return false;
        // Spaces, fillers, joiners and variation selectors need a visible companion.
        if (cp == 0x20 || cp == 0xa0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200a) || cp == 0x202f ||
            cp == 0x205f || cp == 0x3000 || cp == 0x200c || cp == 0x200d || cp == 0x34f || cp == 0x115f ||
            cp == 0x1160 || cp == 0x17b4 || cp == 0x17b5 || (cp >= 0x180b && cp <= 0x180f) || cp == 0x2800 ||
            cp == 0x3164 || cp == 0xffa0 || (cp >= 0xfe00 && cp <= 0xfe0f) ||
            (cp >= 0xe0100 && cp <= 0xe01ef))
            continue;
        visible = true;
    }
    return visible;
}

std::array<uint64_t, maxActions> checkedMasks(const std::vector<Action>& actions) {
    if (actions.size() > maxActions)
        throw std::runtime_error("Scene exceeds 128 input actions");
    std::array<uint64_t, maxActions> masks{};
    for (size_t i = 0; i < actions.size(); ++i) {
        auto reject = [i](const char* why) {
            throw std::runtime_error("Action " + std::to_string(i + 1) + " " + why);
        };
        const auto& action = actions[i];
        if (!action.id || action.id > 0x7fffffff)
            reject("needs an ID from 1 to 2147483647");
        if (!printableName(action.name))
            reject("needs a nonblank printable UTF-8 name of at most 64 bytes");
        for (size_t j = 0; j < i; ++j) {
            if (actions[j].id == action.id)
                reject("has a duplicate ID");
            if (actions[j].name == action.name)
                reject("has a duplicate name");
        }
        if (action.bindings.size() > maxActionBindings)
            reject("exceeds eight bindings");
        for (auto& key : action.bindings) {
            auto index = slot(key);
            if (index == bindings.size())
                reject("has an unknown binding");
            auto bit = uint64_t(1) << index;
            if (masks[i] & bit)
                reject("repeats a binding");
            masks[i] |= bit;
        }
    }
    return masks;
}
} // namespace

std::span<const std::string_view> supportedBindings() noexcept {
    return bindings;
}
void validateActions(const std::vector<Action>& actions) {
    (void)checkedMasks(actions);
}

void InputMap::configure(const std::vector<Action>& actions) {
    const auto masks = checkedMasks(actions);
    InputMap next;
    next.targets_.reserve(std::count_if(masks.begin(), masks.end(), [](uint64_t m) { return m != 0; }));
    for (size_t i = 0; i < actions.size(); ++i) {
        if (!masks[i])
            continue;
        next.targets_.push_back({actions[i].name, masks[i]});
        for (auto m = masks[i]; m; m &= m - 1)
            ++next.offsets_[std::countr_zero(m) + 1];
    }
    for (size_t i = 1; i < next.offsets_.size(); ++i)
        next.offsets_[i] += next.offsets_[i - 1];
    next.routes_.resize(next.offsets_.back());
    auto at = next.offsets_;
    for (size_t i = 0; i < next.targets_.size(); ++i)
        for (auto m = next.targets_[i].alternatives; m; m &= m - 1)
            next.routes_[at[std::countr_zero(m)]++] = uint8_t(i);
    *this = std::move(next);
}

bool InputMap::bound(std::string_view binding) const noexcept {
    const auto i = slot(binding);
    return !routes_.empty() && i < bindings.size() && offsets_[i] != offsets_[i + 1];
}

void InputMap::set(ActionInput& input, std::string_view binding, bool down) {
    const auto i = slot(binding);
    if (routes_.empty() || i == bindings.size() || offsets_[i] == offsets_[i + 1])
        return;
    const auto bit = uint64_t(1) << i;
    if (bool(held_ & bit) == down)
        return;
    const auto others = held_ & ~bit;
    for (auto j = offsets_[i]; j < offsets_[i + 1]; ++j) {
        const auto& action = targets_[routes_[j]];
        // Another active binding keeps this action down on either transition.
        if (!(others & action.alternatives))
            input.set(action.name, down);
    }
    held_ = down ? others | bit : others;
}

void InputMap::cancel(ActionInput& input, std::string_view binding) noexcept {
    const auto i = slot(binding);
    if (routes_.empty() || i == bindings.size() || !(held_ & (uint64_t(1) << i)))
        return;
    held_ &= ~(uint64_t(1) << i);
    for (auto j = offsets_[i]; j < offsets_[i + 1]; ++j) {
        const auto& action = targets_[routes_[j]];
        if (!(held_ & action.alternatives))
            input.cancel(action.name);
    }
}

void InputMap::reset(ActionInput& input) noexcept {
    held_ = 0;
    input.clear();
}
} // namespace meridian
