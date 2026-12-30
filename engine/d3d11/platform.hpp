#pragma once
#ifdef __linux__
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace meridian::d3d {
// Select the window ABI before DXVK creates a factory. A forced CPU run must
// never silently select a hardware adapter when Lavapipe is missing.
inline void prepareGraphics(bool software = false) {
    if (::setenv("DXVK_WSI_DRIVER", "SDL2", 1) || ::setenv("DXVK_LOG_PATH", "none", 0) ||
        ::setenv("DXVK_LOG_LEVEL", "error", 0))
        throw std::runtime_error("Could not configure the Vulkan renderer");
    if (!software)
        return;
    for (const char* icd :
         {"/usr/share/vulkan/icd.d/lvp_icd.x86_64.json", "/usr/share/vulkan/icd.d/lvp_icd.json"}) {
        if (std::filesystem::is_regular_file(icd) && !::setenv("VK_DRIVER_FILES", icd, 1) &&
            !::setenv("VK_ICD_FILENAMES", icd, 1))
            return;
    }
    throw std::runtime_error("Software rendering requires the Mesa Lavapipe Vulkan driver");
}

inline bool isSoftwareAdapter(std::string_view adapter) {
    return adapter.find("llvmpipe") != adapter.npos || adapter.find("lavapipe") != adapter.npos;
}

// The Linux ABI uses native wchar_t for adapter names. Use locale-independent
// conversion because a headless CLI process may have the C locale.
template <size_t N> std::string adapterName(const wchar_t (&value)[N]) {
    std::string result;
    for (wchar_t c : value) {
        if (!c)
            break;
        unsigned cp = static_cast<unsigned>(c);
        if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            cp = 0xfffd;
        if (cp <= 0x7f) {
            result += char(cp);
            continue;
        }
        if (cp >= 0x10000) {
            result += char(0xf0 | (cp >> 18));
            result += char(0x80 | ((cp >> 12) & 63));
        } else if (cp >= 0x800) {
            result += char(0xe0 | (cp >> 12));
        }
        result += cp >= 0x800 ? char(0x80 | ((cp >> 6) & 63)) : char(0xc0 | (cp >> 6));
        result += char(0x80 | (cp & 63));
    }
    return result;
}
} // namespace meridian::d3d
#endif
