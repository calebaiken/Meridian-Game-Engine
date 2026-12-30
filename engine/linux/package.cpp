#include "engine/package_assets.hpp"
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <string_view>

namespace meridian {
namespace {
using package_assets::require;
using std::string;
using Identity = std::pair<dev_t, ino_t>;

using linux_files::Descriptor;
using linux_files::fail;

// Relative descriptor operations can create paths the player's ordinary open()
// cannot read. Reserve the longest required suffix and the terminating NUL.
constexpr std::string_view longestSuffix = "/licenses/DirectXMath-LICENSE.txt";
constexpr size_t maxProjectBytes = PATH_MAX - 1 - longestSuffix.size();

struct Stamp {
    Identity identity;
    mode_t mode;
    uint64_t size;
    std::array<long, 4> times;
    bool operator==(const Stamp&) const = default;
};
Stamp stamp(const struct stat& st) {
    // Directory times and sizes change as we populate or empty them.
    Stamp result{{st.st_dev, st.st_ino}, st.st_mode, 0, {}};
    if (!S_ISDIR(st.st_mode)) {
        result.size = uint64_t(st.st_size);
        result.times = {st.st_mtim.tv_sec, st.st_mtim.tv_nsec, st.st_ctim.tv_sec, st.st_ctim.tv_nsec};
    }
    return result;
}
Stamp inspect(int fd) {
    struct stat st{};
    require(::fstat(fd, &st) == 0, "Cannot inspect package file");
    return stamp(st);
}
bool matches(int parent, const string& name, const Stamp& original,
             int flags = AT_SYMLINK_NOFOLLOW) noexcept {
    struct stat st{};
    return ::fstatat(parent, name.c_str(), &st, flags) == 0 && stamp(st) == original;
}

struct Input {
    Descriptor file;
    Stamp stamp;
    explicit Input(const fs::path& path)
        : file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK)) {
        if (file.fd < 0)
            fail("Cannot open source", path);
        stamp = inspect(file.fd);
        require(S_ISREG(stamp.mode) && stamp.size, "Expected a nonempty regular file");
    }
};
void readAt(int fd, char* data, size_t count, uint64_t offset) {
    while (count) {
        const ssize_t n = ::pread(fd, data, count, off_t(offset));
        if (n < 0 && errno == EINTR)
            continue;
        require(n > 0, "Short read while verifying package");
        data += n;
        count -= size_t(n);
        offset += uint64_t(n);
    }
}

struct Directory {
    Descriptor handle{-1};
    Stamp original{};
    int parent = -1;
    string name;
    std::map<string, Stamp> files;

    void create(int base, const string& leaf) {
        name = leaf;
        parent = base;
        if (::mkdirat(base, leaf.c_str(), 0700))
            fail("Cannot create package staging directory", name);
        handle.fd = ::openat(base, leaf.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (handle.fd < 0)
            fail("Cannot pin package staging directory", name);
        original = inspect(handle.fd);
    }
    bool intact() const noexcept { return handle.fd >= 0 && matches(parent, name, original); }
    void verify(size_t subdirectories) const {
        require(intact(), "Staging directory changed");
        for (const auto& [file, saved] : files)
            require(matches(handle.fd, file, saved), "Staged file changed");
        // Each expected file and subdirectory is independently checked by
        // identity. Counting all entries also catches added links and dotfiles.
        const int fd = ::dup(handle.fd);
        DIR* entries = fd < 0 ? nullptr : ::fdopendir(fd);
        if (!entries) {
            if (fd >= 0)
                ::close(fd);
            throw std::runtime_error("Cannot inspect staging directory");
        }
        size_t count = 0;
        errno = 0;
        while (auto* item = ::readdir(entries)) {
            const std::string_view leaf(item->d_name);
            if (leaf != "." && leaf != "..")
                ++count;
        }
        const int error = errno;
        ::closedir(entries);
        require(!error && count == files.size() + subdirectories, "Unexpected package staging entry");
    }
    void discard() const noexcept {
        if (!intact())
            return;
        for (const auto& [file, saved] : files)
            if (matches(handle.fd, file, saved))
                ::unlinkat(handle.fd, file.c_str(), 0);
        if (intact())
            ::unlinkat(parent, name.c_str(), AT_REMOVEDIR); // Never recurse into additions.
    }
};

// Keep the parent and generated directories open. Every write, cleanup and
// publication is relative to those descriptors, never a recursive path walk.
class Stage {
    Descriptor parent_;
    fs::path root_;
    std::array<Directory, 4> dirs_;
    uint64_t bytes_ = 0;
    bool published_ = false;

    Directory& directory(const fs::path& path) {
        const auto parent = path.parent_path();
        if (parent == root_)
            return dirs_[0];
        for (size_t i = 1; i < dirs_.size(); ++i)
            if (parent == root_ / dirs_[i].name)
                return dirs_[i];
        throw std::runtime_error("Invalid package file location");
    }

    template <class Fill> void write(const fs::path& path, uint64_t size, mode_t mode, Fill fill) {
        auto& dir = directory(path);
        const auto leaf = path.filename().native();
        const int base = dir.handle.fd;
        // Even a sparse input becomes a dense copy. Refuse an impossible
        // transfer before filling the destination. Writes can still fail.
        struct statvfs space{};
        if (size && ::fstatvfs(base, &space) == 0 && space.f_frsize &&
            1 + (size - 1) / space.f_frsize > space.f_bavail)
            fail("Insufficient space for package file", path, ENOSPC);
        Descriptor file(
            ::openat(base, leaf.c_str(), O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW | O_RDWR, 0600));
        if (file.fd < 0)
            fail("Cannot create package file", path);
        std::array<char, 65536> buffer, check;
        uint64_t written = 0;
        std::optional<Stamp> sealed;
        auto verify = [&] {
            const auto before = inspect(file.fd);
            require(before.size == written, "Unexpected package file size");
            for (uint64_t pos = 0; pos < written;) {
                const auto count = size_t(std::min<uint64_t>(buffer.size(), written - pos));
                fill(buffer.data(), count, pos);
                readAt(file.fd, check.data(), count, pos);
                require(!std::memcmp(buffer.data(), check.data(), count), "Package copy differs from source");
                pos += count;
            }
            require(before == inspect(file.fd), "Package file changed during verification");
            return before;
        };
        try {
            while (written < size) {
                const auto count = size_t(std::min<uint64_t>(buffer.size(), size - written));
                fill(buffer.data(), count, written);
                const auto n = ::write(file.fd, buffer.data(), count);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    fail("Cannot write package file", path);
                written += uint64_t(n);
            }
            if (::fchmod(file.fd, mode))
                fail("Cannot set package file permissions", path);
            sealed = inspect(file.fd);
            if (linux_files::sync(file.fd))
                fail("Cannot finalize package file", path);
            const auto saved = verify();
            require(saved == *sealed && (saved.mode & 07777) == mode, "Package file changed during flush");
            dir.files.emplace(leaf, saved);
            bytes_ += size;
        } catch (...) {
            // Even a short write may be cleaned up only if the recorded
            // prefix and directory entry still belong to this writer.
            try {
                const auto current = verify();
                if ((!sealed || (current == *sealed && (current.mode & 07777) == mode)) &&
                    matches(base, leaf, current))
                    ::unlinkat(base, leaf.c_str(), 0);
            } catch (...) {
                // Preserve unverifiable data and propagate the original error.
            }
            throw;
        }
    }

  public:
    explicit Stage(const fs::path& dest)
        : parent_(::open(dest.parent_path().c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY)) {
        if (parent_.fd < 0)
            fail("Cannot open destination parent", dest.parent_path());
        struct stat st{};
        if (!::fstatat(parent_.fd, dest.filename().c_str(), &st, AT_SYMLINK_NOFOLLOW))
            throw std::runtime_error("Package destination already exists [" + dest.native() + "]");
        if (errno != ENOENT)
            fail("Cannot check package destination", dest);
    }
    void create(const fs::path& dest) {
        uint64_t nonce;
        require(::getrandom(&nonce, sizeof nonce, 0) == ssize_t(sizeof nonce),
                "Cannot name staging directory");
        auto leaf = ".meridian-" + std::to_string(nonce) + ".part";
        // The decoders open the full staged asset path. A short sibling keeps
        // room for the number and longest extension even at the byte limit.
        if ((dest.parent_path() / leaf / "assets/a9999999999.jpeg").native().size() >= PATH_MAX)
            leaf = ".m" + std::to_string(nonce % 100000000);
        require(leaf != dest.filename(), "Staging name conflicts with destination");
        root_ = dest.parent_path() / leaf;
        dirs_[0].create(parent_.fd, leaf);
        dirs_[1].create(dirs_[0].handle.fd, "assets");
        dirs_[2].create(dirs_[0].handle.fd, "licenses");
        dirs_[3].create(dirs_[0].handle.fd, "lib");
    }
    ~Stage() {
        if (!published_ && dirs_[0].intact())
            for (size_t i = dirs_.size(); i-- > 0;)
                dirs_[i].discard();
    }
    const fs::path& root() const noexcept { return root_; }
    void copy(const Input& input, const fs::path& path, mode_t mode = 0644) {
        write(path, input.stamp.size, mode,
              [&](char* data, size_t size, uint64_t pos) { readAt(input.file.fd, data, size, pos); });
        require(inspect(input.file.fd) == input.stamp, "Source changed while copying package");
    }
    void document(const char* name, std::string_view text) {
        write(root_ / name, text.size(), 0644,
              [&](char* data, size_t size, uint64_t pos) { std::memcpy(data, text.data() + pos, size); });
    }
    uint64_t publish(const fs::path& dest) {
        // The user may have chosen a symbolic link to an existing parent.
        // Only this lookup follows it, and it must still name our pinned directory.
        require(matches(AT_FDCWD, dest.parent_path().native(), inspect(parent_.fd), 0),
                "Package parent directory changed");
        for (size_t i = dirs_.size(); i-- > 0;)
            dirs_[i].verify(i ? 0 : dirs_.size() - 1);
        if (::renameat2(parent_.fd, dirs_[0].name.c_str(), parent_.fd, dest.filename().c_str(),
                        RENAME_NOREPLACE))
            fail("Cannot publish package", dest);
        published_ = true;
        return bytes_;
    }
};

void runtimeFile(Stage& stage, const fs::path& source, const fs::path& relative, bool player = false) {
    try {
        Input input(source);
        if (player)
            require((input.stamp.mode & 0111) != 0, "The installed player must be executable");
        stage.copy(input, stage.root() / relative, player ? 0755 : 0644);
    } catch (const std::exception& e) {
        package_assets::assetError("Player file", source.native(), e.what());
    }
}
} // namespace

ProjectReport packageProject(const Scene& source, const string& player, const string& output,
                             PlaybackMode mode) {
    require(mode == PlaybackMode::Simulation || mode == PlaybackMode::Sequence, "Invalid player mode");
    auto destination = package_assets::argument(output, "Package destination");
    if (destination.filename().empty())
        destination = destination.parent_path();
    require(!destination.filename().empty(), "Choose a new project directory");
    require(destination.native().size() <= maxProjectBytes,
            "Package path too long for licenses/DirectXMath-LICENSE.txt");
    Stage stage(destination);
    package_assets::validateSource(source);
    const auto executable = package_assets::argument(player, "Player file");
    stage.create(destination);
    ProjectReport report;
    Scene bundled = source;
    package_assets::Assets<Input, Stage>(stage, report).collect(source, bundled);

    runtimeFile(stage, executable, "MeridianPlayer", true);
    for (const char* file :
         {"licenses/cgltf-LICENSE.txt", "licenses/json-LICENSE.txt", "licenses/DirectXMath-LICENSE.txt",
          "licenses/DXVK-LICENSE.txt", "lib/libdxvk_d3d11.so.0", "lib/libdxvk_dxgi.so.0"})
        runtimeFile(stage, executable.parent_path() / file, file);
    stage.document("main.meridian", sceneDocument(std::move(bundled)));
    stage.document("playback.txt", mode == PlaybackMode::Simulation ? "simulation\n" : "sequence\n");
    report.bytes = stage.publish(destination);
    return report;
}
} // namespace meridian
