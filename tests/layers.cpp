#include "editor/controls.hpp"
#include <iostream>
#include <stdexcept>

namespace meridian {
// Exercise the same editor operation used by all four inspector buttons.
// Independent expectations cover all selected and locked subsets on five rows.
struct StudioChecks {
    size_t checks = 0;
    void expect(bool ok, const char* message) {
        if (!ok)
            throw std::runtime_error(message);
        ++checks;
    }

    static void fixture(Studio& s, int selected, int locked) {
        s.scene.dimension = Dimension::Flat;
        for (int i = 0; i < 5; ++i) {
            Entity e;
            e.id = uint32_t(i + 1);
            e.name = "Layer " + std::to_string(i + 1);
            e.position.z = float(i - 3);
            e.enabled = i != 3;
            e.locked = bool(locked & (1 << i));
            s.scene.entities.push_back(e);
            if ((selected & (1 << i)) != 0)
                s.select(e.id, true);
        }
        s.base = s.scene;
    }

    // Move each chosen row by computing its new rank among the unchosen rows.
    // This is independent of the editor's swap/partition implementation.
    void checkMove(int selected, int locked, int amount) {
        Studio s;
        fixture(s, selected, locked);
        const auto before = s.scene.entities;
        const auto primary = s.selection;
        const auto group = s.chosen;
        auto after = before;
        for (int i = 0; i < 5; ++i) {
            if (before[i].locked)
                continue;
            const bool moving = group.contains(before[i].id);
            const int direction = (amount > 0) == moving ? 1 : -1;
            int rank = i;
            for (int j = i + direction; j >= 0 && j < 5 && !before[j].locked; j += direction) {
                if (group.contains(before[j].id) == moving) {
                    if (!moving && std::abs(amount) == 1)
                        break;
                } else {
                    rank += direction;
                    if (moving && std::abs(amount) == 1)
                        break;
                }
            }
            after[rank] = before[i];
        }
        const auto same = [](const auto& a, const auto& b) {
            return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Entity& x, const Entity& y) {
                return x.id == y.id && x.name == y.name && x.position == y.position &&
                       x.enabled == y.enabled && x.locked == y.locked;
            });
        };
        const bool changed = !same(before, after);
        expect(s.reorderLayers(amount) == changed, "Incorrect change status");
        expect(same(s.scene.entities, after), "Incorrect layer order or properties");
        expect(s.selection == primary && s.chosen == group, "Selection changed");
        expect(s.history.size() == size_t(changed) && s.dirty == changed, "Incorrect undo count");
        if (!changed)
            return;
        s.undo(false);
        expect(same(s.scene.entities, before) && !s.dirty, "Undo must restore original scene");
        s.undo(true);
        expect(same(s.scene.entities, after) && s.dirty, "Redo must restore layer order");
        expect(s.selection == primary && s.chosen == group, "Redo changed selection");
    }

    void run() {
        for (int selected = 0; selected < 32; ++selected)
            for (int locked = 0; locked < 32; ++locked)
                for (int move : {-2, -1, 1, 2})
                    checkMove(selected, locked, move);
        Studio s;
        fixture(s, 1, 0);
        s.workspace = 2;
        expect(!s.reorderLayers(2), "Sequence preview must leave authored order untouched");
        s.workspace = 0;
        s.selection = 0;
        expect(!s.reorderLayers(1), "Deletion must clear layer operations");
        s.selection = 1;
        s.liveEdit = true;
        expect(!s.reorderLayers(1), "Editing a property must not start another history record");
        s.liveEdit = false;
        s.simulating = true;
        expect(!s.reorderLayers(1), "Simulation must be read-only");
        s.simulating = false;
        s.playing = true;
        expect(!s.reorderLayers(2), "Playback must be read-only");
        s.playing = false;
        s.drag.mode = 1;
        expect(!s.reorderLayers(1), "A live drag stores row indices");
        s.drag.mode = 0;
        s.scene.dimension = Dimension::Layered;
        expect(!s.reorderLayers(2), "Layered mode uses depth");
        s.scene.dimension = Dimension::Space;
        expect(!s.reorderLayers(2), "3D uses depth");
        expect(!s.dirty && s.history.empty(), "Guarded operations created history");
    }
};
} // namespace meridian

int main() {
    try {
        meridian::StudioChecks tests;
        tests.run();
        std::cout << tests.checks << " layer checks passed across 4096 order operations.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
