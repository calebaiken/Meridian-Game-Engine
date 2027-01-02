#pragma once
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <limits.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

namespace meridian {
namespace fs = std::filesystem;
namespace linux_files {
// Linux paths are byte strings. The editor, CLI and scene format exchange
// Unicode scalar values in UTF-8, independently of the process locale.
inline void checkEncoding(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        unsigned cp = std::uint8_t(text[i++]);
        if (cp == 0)
            throw std::runtime_error("NUL in file path");
        if (cp < 0x80)
            continue;
        if (cp < 0xc2 || cp > 0xf4)
            throw std::runtime_error("Invalid UTF-8 path");
        const unsigned count = cp < 0xe0 ? 1 : cp < 0xf0 ? 2 : 3;
        if (count > text.size() - i)
            throw std::runtime_error("Truncated UTF-8 path");
        cp &= 0x3fU >> count;
        for (unsigned j = 0; j < count; ++j) {
            const unsigned next = std::uint8_t(text[i++]);
            if ((next & 0xc0U) != 0x80U)
                throw std::runtime_error("Invalid UTF-8 path");
            cp = (cp << 6) | (next & 0x3fU);
        }
        if ((count == 2 && cp < 0x800) || (count == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
            throw std::runtime_error("Invalid Unicode scalar in path");
    }
}

struct Descriptor {
    int fd;
    explicit Descriptor(int value) : fd(value) {}
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    ~Descriptor() {
        if (fd >= 0)
            ::close(fd);
    }
};
[[noreturn]] inline void fail(const char* action, const fs::path& path, int code = errno) {
    throw std::system_error(code, std::generic_category(), std::string(action) + " " + path.native());
}
inline int sync(int fd) {
    int status;
    do {
        status = ::fsync(fd);
    } while (status < 0 && errno == EINTR);
    return status;
}
} // namespace linux_files

inline std::string utf8(const fs::path::string_type& text) {
    linux_files::checkEncoding(text);
    return text;
}
inline fs::path nativePath(const std::string& name) {
    if (name.size() >= PATH_MAX)
        throw std::runtime_error("File path exceeds the Linux byte limit");
    linux_files::checkEncoding(name);
    const bool drive = name.size() >= 2 && name[1] == ':' &&
                       (('A' <= name[0] && name[0] <= 'Z') || ('a' <= name[0] && name[0] <= 'z'));
    if (name.empty() || drive || name.starts_with("//") || name.find('\\') != name.npos ||
        name.find("://") != name.npos)
        throw std::runtime_error("Expected a local Linux file path");
    return fs::path(name);
}
inline fs::path localFile(const std::string& name) {
    const auto path = nativePath(name);
    if (path.is_absolute())
        return path.lexically_normal();
    auto absolute = fs::absolute(path).lexically_normal();
    // A relative openat/renameat2 could otherwise publish a destination
    // whose absolute name is too long to pass to a subsequent open().
    if (absolute.native().size() >= PATH_MAX)
        throw std::runtime_error("Absolute file path exceeds the Linux byte limit");
    linux_files::checkEncoding(absolute.native());
    return absolute;
}
inline std::string genericPath(const fs::path& path) {
    return utf8(path.generic_string());
}
inline bool samePath(const fs::path& a, const fs::path& b) {
    return a == b;
}

inline std::vector<std::uint8_t> readBytes(const std::string& name, std::size_t maxBytes) {
    const auto path = localFile(name);
    // Nonblocking open prevents a FIFO supplied as a scene from hanging the caller.
    linux_files::Descriptor input(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK));
    if (input.fd < 0)
        linux_files::fail("Cannot open", path);
    struct stat status {};
    if (::fstat(input.fd, &status) < 0)
        linux_files::fail("Cannot inspect", path);
    if (!S_ISREG(status.st_mode) || status.st_size <= 0 || std::uintmax_t(status.st_size) > maxBytes)
        throw std::runtime_error("Expected a nonempty regular file within the read budget " + name);
    std::vector<std::uint8_t> result(static_cast<std::size_t>(status.st_size));
    auto read = [&](void* data, std::size_t size) {
        ssize_t n;
        do {
            n = ::read(input.fd, data, size);
        } while (n < 0 && errno == EINTR);
        if (n < 0)
            linux_files::fail("Cannot read", path);
        return std::size_t(n);
    };
    for (std::size_t pos = 0; pos < result.size();) {
        const auto n = read(result.data() + pos, std::min<std::size_t>(result.size() - pos, 1u << 30));
        if (!n)
            throw std::runtime_error("Short read from " + name);
        pos += n;
    }
    std::uint8_t extra;
    if (read(&extra, 1))
        throw std::runtime_error("File grew while reading " + name);
    return result;
}

namespace linux_files {
// Keep an open directory for all operations, even if it is renamed during
// encoding. The destination is never opened for writing. Encoders borrow the
// seekable descriptor and finish their trailer before calling finish().
class AtomicFile {
    fs::path path;
    std::string temporary;
    Descriptor directory{-1}, file{-1}, pin{-1};
    bool finished = false;

    bool ownsTemporary() const noexcept {
        struct stat current {}, held {};
        return !temporary.empty() &&
               ::fstat(file.fd >= 0 ? file.fd : pin.fd, &held) == 0 &&
               ::fstatat(directory.fd, temporary.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 &&
               current.st_dev == held.st_dev && current.st_ino == held.st_ino;
    }

  public:
    explicit AtomicFile(const fs::path& dest) : path(localFile(dest.native())) {
        const auto name = path.filename();
        if (name.empty() || name == "." || name == "..")
            throw std::runtime_error("Expected a file name for publication");
        directory.fd = ::open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (directory.fd < 0)
            fail("Cannot open destination directory for", path);

        // A short independent basename also works for a NAME_MAX destination.
        for (int attempt = 0; attempt < 32; ++attempt) {
            std::uint64_t id;
            ssize_t n;
            do {
                n = ::getrandom(&id, sizeof(id), 0);
            } while (n < 0 && errno == EINTR);
            if (n != ssize_t(sizeof(id)))
                fail("Cannot name temporary file for", path, n < 0 ? errno : EIO);
            temporary = ".meridian-" + std::to_string(id) + ".part";
            if (temporary == name.native())
                continue;
            file.fd = ::openat(directory.fd, temporary.c_str(),
                               O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (file.fd >= 0)
                return;
            if (errno != EEXIST)
                fail("Cannot create temporary output for", path);
        }
        fail("Temporary file names exhausted for", path, EEXIST);
    }
    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;
    ~AtomicFile() {
        if (ownsTemporary())
            ::unlinkat(directory.fd, temporary.c_str(), 0);
    }
    [[nodiscard]] int fd() const noexcept { return finished ? -1 : file.fd; }

    void write(const void* data, std::size_t size) {
        if (size > UINT32_MAX || (!data && size))
            throw std::runtime_error("Invalid output buffer or single-file write limit exceeded");
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t pos = 0; pos < size;) {
            const auto n = ::write(fd(), bytes + pos, std::min<std::size_t>(size - pos, 1u << 30));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                fail("Cannot write", path, n < 0 ? errno : EIO);
            pos += std::size_t(n);
        }
    }
    void finish(bool replace = false) {
        if (finished)
            throw std::logic_error("Output already closed");
        finished = true;
        // Keep the inode alive through the checked close and rename. Even
        // an unlinked temporary cannot have its inode number recycled.
        pin.fd = ::fcntl(file.fd, F_DUPFD_CLOEXEC, 0);
        if (pin.fd < 0)
            fail("Cannot pin temporary output for", path);
        if (sync(file.fd) < 0 || ::close(std::exchange(file.fd, -1)) < 0)
            fail("Cannot flush", path);
        // A long encode can outlive the original directory or temporary name.
        struct stat pinned {}, named {};
        if (::fstat(directory.fd, &pinned) < 0 || ::stat(path.parent_path().c_str(), &named) < 0)
            fail("Cannot verify destination directory for", path);
        if (pinned.st_dev != named.st_dev || pinned.st_ino != named.st_ino || !ownsTemporary())
            fail("Output path changed while writing", path, ESTALE);
        // One atomic operation even under contention. Explicit replacement
        // changes a destination symlink itself, never its target.
        if (::renameat2(directory.fd, temporary.c_str(), directory.fd, path.filename().c_str(),
                        replace ? 0U : RENAME_NOREPLACE) < 0)
            fail("Cannot publish", path);
        temporary.clear();
        ::close(std::exchange(pin.fd, -1));
        // The rename has committed. Some filesystems cannot sync directories.
        (void)sync(directory.fd);
    }
};
} // namespace linux_files

using AtomicOutput = linux_files::AtomicFile;

inline void publish(const fs::path& dest, const void* data, std::size_t size, bool replace = false) {
    AtomicOutput file(dest);
    file.write(data, size);
    file.finish(replace);
}
} // namespace meridian
