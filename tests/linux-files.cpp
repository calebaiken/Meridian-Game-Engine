#include "engine/files.hpp"
#include <array>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <sys/resource.h>
#include <sys/wait.h>

namespace {
using namespace meridian;
int checks;
void check(bool ok, const char* reason) {
    ++checks;
    if (!ok)
        throw std::runtime_error(reason);
}
void reject(auto&& operation) {
    try {
        operation();
    } catch (const std::runtime_error&) {
        ++checks;
        return;
    }
    throw std::runtime_error("Expected rejection");
}

struct Scratch {
    fs::path path;
    Scratch() {
        auto pattern = (fs::temp_directory_path() / "meridian-files-XXXXXX").string();
        if (!::mkdtemp(pattern.data()))
            throw std::runtime_error("Cannot create private test directory");
        path = pattern;
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
void writeFile(const fs::path& path, const std::string& data, bool replace = false) {
    publish(path, data.data(), data.size(), replace);
}
std::string contents(const fs::path& path, std::size_t maxBytes = 1u << 20) {
    const auto data = readBytes(path.native(), maxBytes);
    return {data.begin(), data.end()};
}

void paths(const fs::path& root) {
    const std::string name = "素材 Δ 🎥.meridian";
    const auto path = root / name;
    check(utf8(path.native()) == path.string() && genericPath(path) == path.string(), "UTF-8 conversion");
    check(localFile((root / "." / "sub" / ".." / name).native()) == path, "lexical normalization");
    check(nativePath(name).is_relative() && localFile(name) == fs::current_path() / name, "relative paths");
    check(!samePath(root / "Scene", root / "scene"), "case-sensitive path comparison");
    check(!samePath(root / "é", root / "e\xcc\x81"), "Unicode byte spelling must be preserved");
    check(hasExtension(path, ".MERIDIAN") && hasExtension(root / "photo.PNG", ".png") &&
              !hasExtension(path, "meridian") && !hasExtension(root / ".png", ".png") &&
              !hasExtension(root / "suffix.png.bak", ".png"),
          "ASCII suffix recognition");
    writeFile(path, "original");
    const std::string bad = path.native() + '\0' + ".alternate";
    reject([&] { (void)localFile(bad); });
    reject([&] { (void)readBytes(bad, 80); });
    reject([&] { writeFile(fs::path(bad), "truncated", true); });
    check(contents(path) == "original", "embedded NUL changed the prefix path");
    const std::string longRelative(PATH_MAX - 1, 'a');
    reject([&] { (void)nativePath("/" + longRelative); });
    reject([&] { (void)localFile(longRelative); });
    for (const char* raw : {"", "C:/model.glb", "D:relative", R"(\\host\share)", R"(..\texture.png)",
                            "//host/share", "file:///tmp/input", "https://example.invalid/asset"})
        reject([&] { (void)localFile(raw); });
    for (const char* raw : {"\x80", "\xc0\x80", "\xc2", "\xc2!", "\xe0\x80\x80", "\xed\xa0\x80",
                            "\xf0\x80\x80\x80", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80"}) {
        reject([&] { (void)utf8(raw); });
        reject([&] { (void)localFile(raw); });
        reject([&] { writeFile(root / raw, "invalid"); });
    }
    for (const char* valid :
         {"\xc2\x80", "\xe0\xa0\x80", "\xed\x9f\xbf", "\xf0\x90\x80\x80", "\xf4\x8f\xbf\xbf"})
        check(utf8(valid) == valid, "valid UTF-8 scalar rejected");
}

void files(const fs::path& root) {
    const auto path = root / "output.bin";
    const std::string binary("a\0b\xff", 4);
    writeFile(path, binary);
    check(contents(path, 4) == binary, "exact read limit");
    reject([&] { (void)contents(path, 3); });
    reject([&] { writeFile(path, "new"); });
    reject([&] { publish(path, nullptr, 1, true); });
    reject([&] { publish(path, "x", std::size_t(UINT32_MAX) + 1, true); });
    check(contents(path) == binary, "rejected publish damaged existing file");
    writeFile(path, "replaced", true);
    check(contents(path) == "replaced", "explicit replacement");
    const auto hardLink = root / "second-name";
    fs::create_hard_link(path, hardLink);
    check(!samePath(path, hardLink) && fs::equivalent(path, hardLink), "file identity and lexical equality");
    writeFile(hardLink, "independent replacement", true);
    check(!fs::equivalent(path, hardLink) && contents(path) == "replaced", "replacement changed a hard link");
    publish(root / "empty", nullptr, 0);
    check(fs::file_size(root / "empty") == 0, "empty publish");
    reject([&] { (void)contents(root / "empty"); });
    reject([&] { (void)contents(root / "missing"); });
    reject([&] { (void)contents(root); });
    reject([&] { writeFile(root / "missing" / "scene", "x"); });
    const auto folder = root / "directory";
    fs::create_directory(folder);
    reject([&] { writeFile(folder, "x", true); });
    check(fs::is_directory(folder), "failed commit removed a directory");
    const auto fifo = root / "pipe";
    check(::mkfifo(fifo.c_str(), 0600) == 0, "FIFO fixture");
    reject([&] { (void)contents(fifo); });
    const auto link = root / "link";
    fs::create_symlink(path.filename(), link);
    reject([&] { writeFile(link, "wrong"); });
    check(fs::is_symlink(link) && contents(link) == "replaced", "no-replace followed a symlink");
    writeFile(link, "new inode", true);
    check(!fs::is_symlink(link) && contents(link) == "new inode" && contents(path) == "replaced",
          "explicit replacement wrote through a symlink");
    const auto dangling = root / "dangling";
    fs::create_symlink("absent", dangling);
    reject([&] { writeFile(dangling, "wrong"); });
    check(fs::is_symlink(dangling) && !fs::exists(root / "absent"), "dangling link was overwritten");
    const auto longName = root / std::string(255, 'd');
    if (::pathconf(root.c_str(), _PC_NAME_MAX) >= 255) {
        writeFile(longName, binary);
        check(contents(longName) == binary, "temporary basename exceeded NAME_MAX");
    }
}

void streaming(const fs::path& root) {
    const auto folder = root / "before", moved = root / "after";
    fs::create_directory(folder);
    const auto path = folder / "movie";
    {
        linux_files::AtomicFile cancelled(path);
        check(::write(cancelled.fd(), "partial", 7) == 7, "cancelled output fixture");
    }
    check(fs::is_empty(folder), "cancelled output left a temporary file");
    linux_files::AtomicFile output(path);
    const int flags = ::fcntl(output.fd(), F_GETFD);
    check(flags >= 0 && (flags & FD_CLOEXEC), "temporary descriptor leaks across exec");
    check(::write(output.fd(), "....body", 8) == 8 && ::lseek(output.fd(), 0, SEEK_SET) == 0 &&
              ::write(output.fd(), "head", 4) == 4,
          "stream header rewrite");
    check(!fs::exists(path), "partial stream at final destination");
    output.finish();
    check(output.fd() == -1 && contents(path) == "headbody", "seekable output committed incorrectly");
    bool closed = false;
    try {
        output.finish(true);
    } catch (const std::logic_error&) {
        closed = true;
    }
    check(closed, "second finish accepted");

    {
        linux_files::AtomicFile relocated(path);
        fs::rename(folder, moved);
        fs::create_directory(folder);
        writeFile(path, "separate file");
        reject([&] { relocated.finish(true); });
    }
    check(contents(moved / "movie") == "headbody" && contents(path) == "separate file",
          "publication switched directories after rename");
    fs::path temporary;
    {
        linux_files::AtomicFile changed(path);
        for (const auto& entry : fs::directory_iterator(folder))
            if (entry.path().extension() == ".part")
                temporary = entry.path();
        check(!temporary.empty(), "missing temporary stream");
        fs::rename(temporary, folder / "relocated");
        fs::create_symlink("movie", temporary);
        reject([&] { changed.finish(true); });
    }
    check(fs::is_symlink(temporary) && contents(path) == "separate file",
          "cleanup removed a different staging entry");
    fs::remove(temporary);
}

void shortWrite(const fs::path& root) {
    // Restrict only the child. Its first write can complete partially and
    // the next must fail with EFBIG. No synthetic I/O errors are injected.
    const auto path = root / "kept";
    writeFile(path, "old bytes");
    const auto child = ::fork();
    check(child >= 0, "fork failed");
    if (child == 0) {
        struct rlimit limit {512, 512};
        if (::setrlimit(RLIMIT_FSIZE, &limit) != 0 || std::signal(SIGXFSZ, SIG_IGN) == SIG_ERR)
            ::_exit(2);
        try {
            writeFile(path, std::string(4096, 'x'), true);
        } catch (const std::system_error& error) {
            ::_exit(error.code().value() == EFBIG ? 0 : 3);
        } catch (...) {
            ::_exit(4);
        }
        ::_exit(5);
    }
    int status = 0;
    pid_t waited;
    do {
        waited = ::waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    check(waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0, "short write was not rejected");
    check(contents(path) == "old bytes", "partial file became visible");
}

void concurrent(const fs::path& root) {
    constexpr std::size_t count = 8;
    const auto path = root / "race";
    std::array<std::string, count> data;
    std::array<bool, count> committed{};
    std::array<std::exception_ptr, count> errors{};
    std::atomic<bool> start = false;
    std::array<std::jthread, count> writers;
    for (std::size_t i = 0; i < count; ++i) {
        data[i].assign(32768 + i, char('A' + i));
        writers[i] = std::jthread([&, i](std::stop_token stop) {
            while (!start) {
                if (stop.stop_requested())
                    return;
                std::this_thread::yield();
            }
            try {
                writeFile(path, data[i]);
                committed[i] = true;
            } catch (const std::system_error& e) {
                if (e.code().value() != EEXIST)
                    errors[i] = std::current_exception();
            } catch (...) {
                errors[i] = std::current_exception();
            }
        });
    }
    start = true;
    for (auto& worker : writers)
        worker.join();
    int successes = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (errors[i])
            std::rethrow_exception(errors[i]);
        if (committed[i]) {
            ++successes;
            check(contents(path) == data[i], "winner's bytes changed");
        }
    }
    check(successes == 1, "exactly one exclusive writer must commit");

    writeFile(path, data[0], true);
    std::exception_ptr error;
    std::jthread swapper([&] {
        try {
            for (unsigned i = 1; i <= 12; ++i)
                writeFile(path, data[i % 2], true);
        } catch (...) {
            error = std::current_exception();
        }
    });
    for (unsigned i = 0; i < 64; ++i) {
        const auto bytes = contents(path);
        check(bytes == data[0] || bytes == data[1], "reader saw a torn replacement");
    }
    swapper.join();
    if (error)
        std::rethrow_exception(error);
}
} // namespace

int main() {
    try {
        Scratch scratch;
        paths(scratch.path);
        files(scratch.path);
        streaming(scratch.path);
        shortWrite(scratch.path);
        concurrent(scratch.path);
        for (const auto& entry : meridian::fs::recursive_directory_iterator(scratch.path))
            check(entry.path().extension() != ".part", "temporary output was left behind");
        std::cout << checks << " Linux file checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Linux file test failed. " << error.what() << '\n';
        return 1;
    }
}
