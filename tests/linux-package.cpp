// Native Linux only. Link this test with --wrap=fsync. The real flush runs
// first. A single test-owned staging tree is then changed, without a race.
#include "engine/package.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string_view>
#include <utility>

namespace {
using namespace meridian;
using std::string;
constexpr const char* runtime[] = {"MeridianPlayer",
                                   "licenses/cgltf-LICENSE.txt",
                                   "licenses/json-LICENSE.txt",
                                   "licenses/DirectXMath-LICENSE.txt",
                                   "licenses/DXVK-LICENSE.txt",
                                   "lib/libdxvk_d3d11.so.0",
                                   "lib/libdxvk_dxgi.so.0"};
int checks = 0;
void expect(bool ok, const string& reason) {
    if (!ok)
        throw std::runtime_error(reason);
    ++checks;
}
template <class Operation> void reject(Operation operation, std::string_view message) {
    try {
        operation();
    } catch (const std::runtime_error& error) {
        expect(std::string_view(error.what()).find(message) != string::npos,
               "Expected " + string(message) + ", received " + error.what());
        return;
    }
    throw std::runtime_error("Accepted invalid package. Expected " + string(message));
}
string text(const fs::path& file) {
    auto bytes = readBytes(file.native(), 1 << 20);
    return {bytes.begin(), bytes.end()};
}
void note(const fs::path& file) {
    publish(file, "keep", 4);
}
void erase(const fs::path& file) {
    expect(fs::remove(file), "Could not remove test entry " + file.native());
}
void compare(const fs::path& original, const fs::path& copied) {
    expect(fs::is_regular_file(fs::symlink_status(copied)) && !fs::equivalent(original, copied),
           "Runtime must be a real independent copy " + copied.native());
    std::ifstream source(original, std::ios::binary), output(copied, std::ios::binary);
    std::array<char, 65536> a, b;
    do {
        source.read(a.data(), a.size());
        output.read(b.data(), b.size());
        if (source.gcount() != output.gcount() || !std::equal(a.data(), a.data() + source.gcount(), b.data()))
            throw std::runtime_error("Modified runtime component " + copied.native());
    } while (source && output);
    expect(source.eof() && output.eof(), "Short runtime read");
}

void inspectProject(const fs::path& player, const fs::path& root, const ProjectReport& report) {
    for (const auto* name : runtime)
        compare(player.parent_path() / name, root / name);
    uint64_t bytes = 0;
    for (const auto& item : fs::recursive_directory_iterator(root)) {
        auto status = item.symlink_status();
        if (fs::is_directory(status))
            continue;
        expect(fs::is_regular_file(status), "Unexpected non-file in published project");
        auto perms = static_cast<unsigned>(status.permissions()) & 07777;
        expect(perms == (item.path() == root / "MeridianPlayer" ? 0755u : 0644u),
               "Unexpected packaged permission bits");
        bytes += item.file_size();
    }
    expect(bytes == report.bytes, "Project byte report omitted a file");
}
void eraseProject(const fs::path& root) {
    for (const auto* name : runtime)
        erase(root / name);
    for (auto* name : {"main.meridian", "playback.txt", "lib", "licenses", "assets"})
        erase(root / name);
    erase(root); // Refuses leftover or unknown files.
}

void relocation(const fs::path& dir, const fs::path& player) {
    const auto source = dir / "\u96ea private.PNG", alias = dir / "alias.png", copy = dir / "same.png";
    const Image image{2, 1, {8, 20, 60, 255, 225, 72, 18, 255}};
    const auto png = encodePNG(image);
    publish(source, png.data(), png.size());
    fs::create_hard_link(source, alias);
    fs::copy_file(source, copy);
    fs::permissions(source, fs::perms::owner_exec, fs::perm_options::add);
    Scene scene;
    auto& sprite = scene.entities.emplace_back();
    sprite.id = 1;
    sprite.shape = Shape::Sprite;
    sprite.path = source.native();
    sprite.spriteClip = 1;
    scene.spriteClips.push_back({1, "Two", 2, 1, 12, {{0, 1}, {1, 1}}});
    auto& mat = scene.materials.emplace_back();
    mat.id = 1;
    mat.albedo = alias.native();
    mat.normal = copy.native();
    mat.orm = alias.native();

    const auto dest = dir / "portable \u0394", moved = dir / "moved \u03b2";
    const auto before = serializeScene(scene);
    const auto report = packageProject(scene, player.native(), dest.native(), PlaybackMode::Sequence);
    expect(serializeScene(scene) == before, "Packaging mutated the authored scene");
    expect(report.assets == 2 && report.references == 4 && report.assetBytes == 2 * fs::file_size(source),
           "Hard links must deduplicate by identity, independent identical files must not");
    fs::rename(dest, moved);
    inspectProject(player, moved, report);
    expect(text(moved / "playback.txt") == "sequence\n", "Sequence mode lost");
    const auto main = moved / "main.meridian";
    auto manifest = parseScene(text(main));
    expect(manifest.entities.at(0).path == "assets/a1.png" &&
               manifest.materials.at(0).albedo == "assets/a1.png" &&
               manifest.materials.at(0).normal == "assets/a2.png" &&
               manifest.materials.at(0).orm == "assets/a1.png" && text(main).find("private") == string::npos,
           "Broken relative references or leaked source filename");
    compare(source, moved / "assets/a1.png");
    compare(copy, moved / "assets/a2.png");
    for (const auto& file : {source, alias, copy})
        erase(file);
    const auto loaded = loadScene(main.native());
    expect(loadImage(loaded.entities.at(0).path).rgba == image.rgba &&
               loadImage(loaded.materials.at(0).normal).rgba == image.rgba,
           "Relocated assets no longer decode after removing the source files");
    erase(moved / "assets/a1.png");
    erase(moved / "assets/a2.png");
    eraseProject(moved);

    const auto parentAlias = dir / "parent alias";
    fs::create_directory_symlink(".", parentAlias);
    const auto empty = packageProject({}, player.native(), (parentAlias / dest.filename()).native(),
                                      PlaybackMode::Simulation);
    erase(parentAlias);
    expect(!empty.assets && !empty.references && !empty.assetBytes && fs::is_empty(dest / "assets") &&
               text(dest / "playback.txt") == "simulation\n",
           "Empty simulation package");
    inspectProject(player, dest, empty);
    eraseProject(dest);
}

void refusals(const fs::path& dir, const fs::path& player) {
    const auto dest = dir / "destination", source = dir / "source.png";
    const auto attempt = [&](const Scene& scene, const fs::path& executable = {}) {
        (void)packageProject(scene, executable.empty() ? player.native() : executable.native(), dest.native(),
                             PlaybackMode::Simulation);
    };
    fs::create_directory(dest);
    reject([&] { attempt({}); }, "already exists");
    note(dest / "owner");
    reject([&] { attempt({}); }, "already exists");
    expect(text(dest / "owner") == "keep", "Existing directory modified");
    erase(dest / "owner");
    erase(dest);
    note(dest);
    reject([&] { attempt({}); }, "already exists");
    expect(text(dest) == "keep", "Existing file modified");
    erase(dest);
    fs::create_symlink("missing", dest);
    reject([&] { attempt({}); }, "already exists");
    expect(fs::read_symlink(dest) == "missing", "Dangling link replaced");
    erase(dest);
    reject(
        [&] {
            (void)packageProject({}, player.native(), (dest / "missing").native(), PlaybackMode::Sequence);
        },
        "parent");
    reject([&] { (void)packageProject({}, player.native(), dest.native(), PlaybackMode(-1)); }, "mode");
    Scene scene;
    auto& e = scene.entities.emplace_back();
    e.id = 1;
    e.shape = Shape::Sprite;
    e.name = "Calibration";
    for (const auto& path : {string("relative.png"), (dir / "wrong.exe").native(), source.native(),
                             source.native() + '\0' + ".png", source.native() + "\xff.png"}) {
        e.path = path;
        reject([&] { attempt(scene); }, "Calibration");
    }
    note(source);
    e.path = source.native();
    reject([&] { attempt(scene); }, "Calibration");
    expect(text(source) == "keep", "Broken image modified");
    erase(source);
    const auto png = encodePNG(Image{1, 1, {1, 2, 3, 255}});
    publish(source, png.data(), png.size());
    e.spriteClip = 1;
    scene.spriteClips.push_back({1, "Wrong size", 2, 1, 12, {{0, 1}}});
    reject([&] { attempt(scene); }, "divisible");
    erase(source);

    // Exercise missing files without changing the installation or running a binary.
    const auto isolated = dir / "MeridianPlayer";
    fs::copy_file(player, isolated);
    fs::permissions(isolated, fs::perms::owner_read);
    reject([&] { attempt({}, isolated); }, "executable");
    fs::permissions(isolated, fs::perms::owner_exec, fs::perm_options::add);
    reject([&] { attempt({}, isolated); }, "cgltf-LICENSE.txt");
    fs::create_directory(dir / "licenses");
    for (const auto* name : runtime)
        if (fs::path(name).parent_path() == "licenses")
            fs::copy_file(player.parent_path() / name, dir / name);
    reject([&] { attempt({}, isolated); }, "libdxvk_d3d11.so.0");
    for (const auto* name : runtime)
        if (fs::path(name).parent_path() == "licenses")
            erase(dir / name);
    erase(dir / "licenses");
    erase(isolated);
    expect(fs::is_empty(dir), "A rejected export leaked partial data");
}

void byteLimit(const fs::path& dir, const fs::path& player) {
    // The two-byte UTF-8 leaf leaves one exact PATH_MAX-1 notice path.
    constexpr std::string_view suffix = "/\u0394/licenses/DirectXMath-LICENSE.txt";
    const auto goal = PATH_MAX - 1 - suffix.size();
    auto parent = dir;
    expect(parent.native().size() + 2 <= goal, "Scratch path already too long");
    while (parent.native().size() < goal) {
        const auto remaining = goal - parent.native().size();
        const auto add = remaining == 201 ? 199 : std::min<size_t>(remaining, 200);
        parent /= string(add - 1, 'd');
        expect(fs::create_directory(parent), "Cannot create deep test parent");
    }
    const auto dest = parent / "\u0394";
    reject([&] { (void)packageProject({}, player.native(), dest.native() + "x", PlaybackMode::Simulation); },
           "too long");
    expect(fs::is_empty(parent), "Overlong package left a stage");
    const auto image = dir / "probe.png";
    const auto png = encodePNG(Image{1, 1, {1, 2, 3, 255}});
    publish(image, png.data(), png.size());
    Scene scene;
    auto& sprite = scene.entities.emplace_back();
    sprite.id = 1;
    sprite.shape = Shape::Sprite;
    sprite.path = image.native();
    const auto report = packageProject(scene, player.native(), dest.native(), PlaybackMode::Simulation);
    expect(report.assets == 1 && !text(dest / "licenses/DirectXMath-LICENSE.txt").empty() &&
               loadImage(loadScene((dest / "main.meridian").native()).entities.at(0).path).width == 1,
           "Boundary package cannot be reopened");
    erase(image);
    erase(dest / "assets/a1.png");
    eraseProject(dest);
    while (parent != dir) {
        erase(parent);
        parent = parent.parent_path();
    }
}

enum class Change { None, Corrupt, Permissions, Add, Edit, Compete };
Change pending = Change::None;
fs::path watched, staged;
constexpr auto output = "contested";
void interfere(int fd) {
    if (pending == Change::None)
        return;
    const auto file = fs::read_symlink("/proc/self/fd/" + std::to_string(fd));
    const auto relative = pending == Change::Corrupt ? "assets/a1.png" : "playback.txt";
    const auto root = pending == Change::Corrupt ? file.parent_path().parent_path() : file.parent_path();
    if (root.parent_path() != watched || !root.filename().native().starts_with(".meridian-") ||
        file != root / relative)
        return;
    staged = root;
    const Change change = std::exchange(pending, Change::None);
    if (change == Change::Corrupt) {
        // Keep the length unchanged. The writer must compare actual bytes.
        expect(::pwrite(fd, "X", 1, 0) == 1, "Cannot change staged image");
    } else if (change == Change::Permissions) {
        expect(::fchmod(fd, 0600) == 0, "Cannot change staged mode");
    } else if (change == Change::Add) {
        note(staged / ".owner");
    } else if (change == Change::Edit) {
        std::ofstream stream(staged / "main.meridian", std::ios::binary | std::ios::app);
        stream << "owner edit";
        stream.close();
        expect(bool(stream), "Could not inject staged edit");
    } else {
        expect(fs::create_directory(watched / output), "Could not insert empty competing destination");
    }
}
void transactions(const fs::path& dir, const fs::path& player) {
    watched = dir;
    const auto dest = dir / output;
    const auto image = dir / "tile.png";
    const auto bytes = encodePNG(Image{1, 1, {14, 27, 95, 255}});
    publish(image, bytes.data(), bytes.size());
    Scene scene;
    auto& sprite = scene.entities.emplace_back();
    sprite.id = 1;
    sprite.shape = Shape::Sprite;
    sprite.path = image.native();
    pending = Change::Corrupt;
    reject([&] { (void)packageProject(scene, player.native(), dest.native(), PlaybackMode::Simulation); },
           "copy differs from source");
    expect(pending == Change::None && !staged.empty() && !fs::exists(dest), "Modified image published");
    auto expected = text(image);
    expected.at(0) = 'X';
    expect(readBytes(image.native(), bytes.size()) == bytes && text(staged / "assets/a1.png") == expected,
           "Original or changed staging image lost");
    erase(staged / "assets/a1.png");
    erase(staged / "assets");
    erase(staged);
    erase(image);
    for (auto change : {Change::Permissions, Change::Add, Change::Edit, Change::Compete}) {
        pending = change;
        staged.clear();
        reject([&] { (void)packageProject({}, player.native(), dest.native(), PlaybackMode::Simulation); },
               change == Change::Permissions ? "changed during flush"
               : change == Change::Add       ? "Unexpected package staging entry"
               : change == Change::Edit      ? "Staged file changed"
                                             : "Cannot publish package");
        expect(pending == Change::None && !staged.empty(), "Publication intervention missed");
        if (change == Change::Compete) {
            expect(fs::is_directory(dest) && fs::is_empty(dest) && !fs::exists(staged),
                   "Atomic no-replace did not preserve the competing directory");
            erase(dest);
        } else if (change == Change::Permissions) {
            const auto file = staged / "playback.txt";
            expect(!fs::exists(dest) && text(file) == "simulation\n" &&
                       fs::status(file).permissions() == (fs::perms::owner_read | fs::perms::owner_write),
                   "Mode-only change lost");
            erase(file);
            erase(staged);
        } else {
            expect(!fs::exists(dest), "Modified stage published");
            const bool added = change == Change::Add;
            const auto saved = staged / (added ? ".owner" : "main.meridian");
            expect(added ? text(saved) == "keep" : text(saved).ends_with("owner edit"),
                   "Changed staging data lost");
            erase(saved);
            erase(staged);
        }
        expect(fs::is_empty(dir), "Unexpected leftovers after a contested export");
    }
}
} // namespace

extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd) {
    const int result = __real_fsync(fd);
    if (!result)
        interfere(fd);
    return result;
}

int main(int argc, char** argv) {
    using namespace meridian;
    fs::path dir;
    try {
        expect(argc == 2, "Supply the installed MeridianPlayer path");
        const auto player = fs::absolute(argv[1]);
        expect(player.filename() == "MeridianPlayer" && ::access(player.c_str(), X_OK) == 0,
               "Player missing or not executable");
        string scratch = (fs::current_path() / "meridian-package-XXXXXX").native();
        expect(::mkdtemp(scratch.data()) != nullptr, "Cannot reserve isolated test directory");
        dir = scratch;
        relocation(dir, player);
        refusals(dir, player);
        byteLimit(dir, player);
        transactions(dir, player);
        erase(dir);
        std::cout << checks << " Linux package checks passed, including five deterministic interventions\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Linux package test failed in " << dir << " after " << checks
                  << " checks: " << error.what() << '\n';
        return 1;
    }
}
