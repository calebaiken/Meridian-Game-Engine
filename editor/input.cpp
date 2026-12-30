#include "editor/studio.hpp"
#include <algorithm>

namespace meridian {
namespace {
bool editingControl() {
    return ImGui::GetCurrentContext() &&
           (ImGui::GetIO().WantTextInput ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
}
} // namespace

bool Studio::simulationBound(std::string_view token) const noexcept {
    if (simulating)
        return devices.bound(token);
    if (!playing)
        for (const auto& action : scene.actions)
            if (std::find(action.bindings.begin(), action.bindings.end(), token) != action.bindings.end())
                return true;
    return false;
}

bool Studio::simulationKey(unsigned key, uint32_t flags, bool down) {
    if (!simulating || (window && !desktop::focused(window)))
        return false;
    if (showHelp || actionEdit.active || showActions || showProject || project.active || editingControl()) {
        devices.reset(runtime.input);
        return false;
    }
    return devices.key(runtime.input, key, flags, down);
}

void Studio::suspendSimulation() noexcept {
    if (simulating) {
        paused = true;
        devices.reset(runtime.input);
    }
}

void Studio::togglePause() {
    if (!simulating)
        return;
    if (!paused)
        suspendSimulation();
    else
        paused = false;
}

void Studio::sampleDevices() {
    if (!simulating)
        return;
    if (showHelp || editingControl() || ImGui::GetIO().AppFocusLost ||
        (window && !desktop::focused(window))) {
        suspendSimulation();
        return;
    }
    if (window && devices.usesPad())
        devices.poll(runtime.input, desktop::milliseconds());
}

void Studio::singleStep() {
    if (!simulating)
        return;
    if (!paused)
        suspendSimulation();
    sampleDevices();
    runtime.step(preview);
    repaint = true;
}
} // namespace meridian
