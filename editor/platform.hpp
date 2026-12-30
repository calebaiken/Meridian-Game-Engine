#pragma once
#include <cstdint>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
struct SDL_Window;
#endif

namespace meridian {
#ifdef _WIN32
using NativeWindow = HWND;
#else
using NativeWindow = ::SDL_Window*;
#endif

namespace desktop {
struct FileFilter {
    const char* label;
    const char* patterns; // Semicolon-separated shell-style wildcards, e.g. "*.jpg;*.jpeg".
    const char* extension = nullptr;
};

// All paths returned to the editor are UTF-8. An empty selection is a
// cancellation. Dialog failures throw so the editor can keep the draft open.
std::string chooseFile(NativeWindow, bool save, FileFilter);
std::string chooseFolder(NativeWindow, const std::string& parent);
void openFolder(NativeWindow, const std::string& folder);

enum class Decision { Cancel, Accept, Discard };
Decision confirm(NativeWindow, const char* question, const char* accept, bool allowDiscard = false);

#ifdef _WIN32
inline bool minimized(NativeWindow window) noexcept {
    return IsIconic(window) != 0;
}
inline bool focused(NativeWindow window) noexcept {
    return GetFocus() == window;
}
inline uint64_t milliseconds() noexcept {
    return GetTickCount64();
}
#else
bool minimized(NativeWindow) noexcept;
bool focused(NativeWindow) noexcept;
uint64_t milliseconds() noexcept;
#endif
} // namespace desktop
} // namespace meridian
