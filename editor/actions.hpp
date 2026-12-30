#pragma once
#include "engine/actions.hpp"
#include <cstddef>
#include <unordered_map>

namespace meridian {
// The dialog owns declarations only. The revision guards the cached scene indices.
struct ActionDraft {
    std::vector<Action> rows;
    std::unordered_map<uint32_t, std::vector<std::size_t>> users;
    uint64_t revision = 0;
    int index = -1;
    bool active = false, focusName = false, reveal = false;
    std::string error;
    struct Picker {
        char search[80]{};
        int cursor = 0;
        bool gamepad = false, focus = true;
    } picker;
};

struct ResponsePanel {
    uint32_t entity = 0, preferred = 0;
    int index = 0;
    bool reveal = false;
    std::string error;
};
} // namespace meridian
