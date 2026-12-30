#pragma once
#include "engine/files.hpp"

namespace meridian::detail {
// Publish a complete project with one same-volume, non-replacing directory move.
template <class Verify>
void publishPackage(const fs::path& source, const fs::path& destination, Verify verify) {
    // A scanner or folder watcher may temporarily hold a handle without
    // delete sharing. Keep the successful path immediate and bound all waits
    // to 310 ms. A new destination or a changed stage stops the retry.
    for (DWORD delay = 10;; delay *= 2) {
        verify();
        if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
            return;
        const DWORD code = GetLastError();
        if (delay <= 160 &&
            (code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION ||
             code == ERROR_LOCK_VIOLATION) &&
            GetFileAttributesW(destination.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetLastError() == ERROR_FILE_NOT_FOUND) {
            Sleep(delay);
            continue;
        }
        throw std::runtime_error("Cannot publish package [" + utf8(destination.native()) +
                                 "] (Windows error " + std::to_string(code) + ")");
    }
}
} // namespace meridian::detail
