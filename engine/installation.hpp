#pragma once
#include "engine/files.hpp"

namespace meridian {
// Resolve installation siblings independently of the shortcut's working directory.
inline fs::path installationDirectory() {
    std::wstring file(260, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, file.data(), DWORD(file.size()));
        if (!n)
            throw std::runtime_error("Cannot locate the running executable.");
        if (n < file.size()) {
            file.resize(n);
            return fs::path(file).parent_path();
        }
        if (file.size() >= 32768)
            throw std::runtime_error("The application path is too long.");
        file.resize(file.size() * 2);
    }
}
inline std::string installedPlayerPath() {
    return utf8((installationDirectory() / L"MeridianPlayer.exe").wstring());
}
} // namespace meridian
