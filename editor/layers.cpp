#include "editor/controls.hpp"

namespace meridian {
using namespace controls;

// Later entities are painted on top in Flat mode. Keep the relative order
// within both sets. A locked item separates two independently editable ranges.
bool Studio::reorderLayers(int amount) {
    if (workspace != 0 || scene.dimension != Dimension::Flat || !selection || chosen.empty() ||
        fieldSelection || simulating || playing || writer || drag.mode || viewMoved || liveEdit || !amount ||
        amount < -2 || amount > 2)
        return false;

    auto& layers = scene.entities;
    auto selected = [&](const Entity& e) { return chosen.contains(e.id); };
    const bool forward = amount > 0;
    auto canMove = [&](const Entity& a, const Entity& b) {
        return !a.locked && !b.locked && selected(a) == forward && selected(b) != forward;
    };
    bool moved = false;
    if (amount == 1) {
        for (size_t i = layers.size(); i > 1; --i) {
            auto &a = layers[i - 2], &b = layers[i - 1];
            if (canMove(a, b)) {
                std::swap(a, b);
                moved = true;
            }
        }
    } else if (amount == -1) {
        for (size_t i = 1; i < layers.size(); ++i) {
            auto &a = layers[i - 1], &b = layers[i];
            if (canMove(a, b)) {
                std::swap(a, b);
                moved = true;
            }
        }
    } else {
        auto first = layers.begin();
        while (first != layers.end()) {
            auto end = std::find_if(first, layers.end(), [](const Entity& e) { return e.locked; });
            if (std::adjacent_find(first, end, canMove) != end) {
                std::stable_partition(first, end, [&](const Entity& e) { return selected(e) != forward; });
                moved = true;
            }
            if (end == layers.end())
                break;
            first = end + 1;
        }
    }
    if (!moved) {
        status = "Layer is at the edge or blocked by a lock";
        return false;
    }
    scrollToSelection = true;
    commit(forward ? "Moved layers toward the front" : "Moved layers toward the back");
    return true;
}

void Studio::layerActions() {
    if (workspace != 0 || scene.dimension != Dimension::Flat || !selection || chosen.empty() ||
        fieldSelection || scene.entities.size() < 2 || simulating || playing || writer)
        return;
    section("Layer order");
    const float span = std::floor((width() - I::GetStyle().ItemSpacing.x) * .5f);
    const auto action = [&](const char* label, int amount, const char* tip) {
        if (button(label, span, 3, 27))
            reorderLayers(amount);
        hint(tip);
    };
    action("Back one", -1, "Lower the selection by one layer.");
    I::SameLine();
    action("Forward one", 1, "Raise the selection by one layer.");
    action("Send to back", -2, "Move behind other layers up to the nearest lock.");
    I::SameLine();
    action("Bring to front", 2, "Move in front of other layers up to the nearest lock.");
    note("Later rows draw on top. Locked layers stay in place.");
}
} // namespace meridian
