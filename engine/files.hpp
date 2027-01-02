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
// Write in blocks. A failed encoder or interrupted write never leaves a
// partial asset at the destination, including when replacement was allowed.
class AtomicOutput {
    fs::path destination, temporary;
    HANDLE file = INVALID_HANDLE_VALUE;

  public:
    explicit AtomicOutput(const fs::path& dest)
        : destination(dest), temporary(dest.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                                       std::to_wstring(GetCurrentThreadId()) + L".part") {
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
        if (file == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Cannot create temporary output");
    }
    AtomicOutput(const AtomicOutput&) = delete;
    AtomicOutput& operator=(const AtomicOutput&) = delete;
    ~AtomicOutput() {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        if (!temporary.empty())
            DeleteFileW(temporary.c_str());
    }
    void write(const void* data, size_t size) {
        DWORD count = 0;
        if (size > UINT32_MAX || (!data && size) || !WriteFile(file, data, DWORD(size), &count, nullptr) ||
            count != size)
            throw std::runtime_error("Cannot write output. Check available space.");
    }
    void finish(bool replace = false) {
        if (!FlushFileBuffers(file))
            throw std::runtime_error("Cannot flush temporary output");
        const auto closed = CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
        if (!closed || !MoveFileExW(temporary.c_str(), destination.c_str(),
                                    MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
            throw std::runtime_error("Unable to publish output. Check the destination and available space.");
        temporary.clear();
    }
};
inline void publish(const fs::path& dest, const void* data, size_t size, bool replace = false) {
    AtomicOutput file(dest);
    file.write(data, size);
    file.finish(replace);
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
