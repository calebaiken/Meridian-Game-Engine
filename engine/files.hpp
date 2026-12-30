#pragma once
#include <string_view>
#if defined(__linux__)
#include "engine/linux/files.hpp"
#else
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace meridian {
namespace fs = std::filesystem;
inline std::string utf8(const std::wstring& s) {
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr,
                                nullptr);
    if (!n)
        throw std::runtime_error("Invalid Unicode path");
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), r.data(), n, nullptr, nullptr);
    return r;
}
inline std::wstring wide(const std::string& s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (!n)
        throw std::runtime_error("Invalid UTF-8 path");
    std::wstring r(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), r.data(), n);
    return r;
}
inline fs::path nativePath(const std::string& name) {
    if (name.empty() || name.find('\0') != name.npos)
        throw std::runtime_error("Invalid path");
    return fs::path(wide(name));
}
inline std::string genericPath(const fs::path& path) {
    return utf8(path.generic_wstring());
}
inline bool samePath(const fs::path& a, const fs::path& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}
inline fs::path localFile(const std::string& name) {
    auto p = fs::absolute(nativePath(name)).lexically_normal();
    if (p.root_name().wstring().size() != 2 || p.native().find(L':', 2) != std::wstring::npos)
        throw std::runtime_error("Use a local drive path");
    return p;
}
inline std::vector<uint8_t> readBytes(const std::string& name, size_t maxBytes) {
    std::ifstream f(localFile(name), std::ios::binary | std::ios::ate);
    if (!f)
        throw std::runtime_error("Cannot open " + name);
    auto n = f.tellg();
    if (n <= 0 || uint64_t(n) > maxBytes)
        throw std::runtime_error("File empty or too large: " + name);
    std::vector<uint8_t> bytes(static_cast<size_t>(n));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(bytes.data()), n))
        throw std::runtime_error("Short read: " + name);
    return bytes;
}
// Create an exclusive temporary file in the destination directory. A failed
// encoder or interrupted write never leaves a partial published asset.
inline void publish(const fs::path& dest, const void* data, size_t size, bool replace = false) {
    if (size > UINT32_MAX)
        throw std::runtime_error("Output exceeds the single-file write limit");
    const auto tmp = dest.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                     std::to_wstring(GetCurrentThreadId()) + L".part";
    auto h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot create temporary output");
    DWORD n = 0;
    bool ok = WriteFile(h, data, DWORD(size), &n, nullptr) && n == size && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), dest.c_str(),
                            MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0))) {
        DeleteFileW(tmp.c_str());
        throw std::runtime_error("Unable to publish output. Check the destination and available space.");
    }
}
} // namespace meridian
#endif

namespace meridian {
// File format suffixes are ASCII regardless of the filesystem's case rules.
inline bool hasExtension(const fs::path& path, std::string_view extension) {
    const auto suffix = path.extension();
    const auto& actual = suffix.native();
    if (extension.size() < 2 || extension.front() != '.' || extension.size() != actual.size())
        return false;
    const auto lower = [](unsigned c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    for (std::size_t i = 0; i < actual.size(); ++i) {
        const auto expected = static_cast<unsigned char>(extension[i]);
        if (!expected || expected >= 0x80 || lower(static_cast<unsigned>(actual[i])) != lower(expected))
            return false;
    }
    return true;
}
} // namespace meridian
