#include "engine/package.hpp"
#include "engine/package_publish.hpp"
#include "engine/dependencies.hpp"
#include "engine/media.hpp"
#include "engine/radiance.hpp"
#include "rig-fixtures.hpp"
#include <objbase.h>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace {
using namespace meridian;
using std::string;
int checks = 0;
void expect(bool ok, const char* reason) {
    ++checks;
    if (!ok)
        throw std::runtime_error(reason);
}
string name(const fs::path& path) {
    return utf8(path.native());
}
string contents(const fs::path& path) {
    auto bytes = readBytes(name(path), 4u << 20);
    return {bytes.begin(), bytes.end()};
}
void write(const fs::path& path, std::string_view data) {
    publish(path, data.data(), data.size());
}
std::set<fs::path> children(const fs::path& dir) {
    std::set<fs::path> paths;
    for (auto& item : fs::directory_iterator(dir))
        paths.insert(item.path().filename());
    return paths;
}
struct Scratch {
    fs::path root =
        fs::temp_directory_path() / (L"meridian-bundle-δ-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64()));
    std::set<fs::path> owned;
    Scratch() {
        expect(fs::create_directory(root), "Temporary directory collision");
        owned.insert(root);
    }
    fs::path track(const fs::path& path) {
        auto relative = path.lexically_relative(root);
        expect(!relative.empty() && relative.is_relative() && *relative.begin() != L"..",
               "Test output outside fixture root");
        owned.insert(path);
        return path;
    }
    fs::path folder(const fs::path& path) {
        expect(fs::create_directory(path), "Test directory collision");
        return track(path);
    }
    void remember(const fs::path& package) {
        track(package);
        track(package / L"assets");
        track(package / L"licenses");
        for (auto* file : {L"MeridianPlayer.exe", L"main.meridian", L"playback.txt",
                           L"licenses/cgltf-LICENSE.txt", L"licenses/json-LICENSE.txt"})
            track(package / file);
        auto scene = parseScene(contents(package / L"main.meridian"));
        visitAssetPaths(scene, [&](const string& path) {
            const fs::path rel(wide(path));
            expect(rel.is_relative() && rel.parent_path() == L"assets" && rel.filename() != L"..",
                   "Manifest contains an unsafe path");
            track(package / rel);
        });
    }
    ~Scratch() {
        std::error_code ec;
        for (auto i = owned.rbegin(); i != owned.rend(); ++i)
            fs::remove(*i, ec); // Single known entries only.
    }
};

void silence(const fs::path& file) {
    std::ofstream out(file, std::ios::binary);
    auto put = [&](auto n) { out.write(reinterpret_cast<const char*>(&n), sizeof n); };
    constexpr uint32_t rate = 48000, data = 2 * rate;
    out.write("RIFF", 4);
    put(uint32_t(36 + data));
    out.write("WAVEfmt ", 8);
    put(uint32_t(16));
    put(uint16_t(1));
    put(uint16_t(1));
    put(rate);
    put(data);
    put(uint16_t(2));
    put(uint16_t(16));
    out.write("data", 4);
    put(data);
    const string pcm(data, '\0');
    out.write(pcm.data(), pcm.size());
    expect(bool(out), "Writing the silent WAV failed");
}

struct Fixture : Scratch {
    fs::path source = folder(root / L"Private source");
    fs::path app = folder(root / L"Installed tools");
    fs::path input = track(app / L"Runtime test.exe");
    fs::path model = track(source / L"not-for-export.GLB");
    fs::path sky = track(source / L"Hidden lights.HDR");
    fs::path audio = track(source / L"Silence.WAV");
    fs::path good = track(source / L"Private.PNG");
    fs::path fallback = track(folder(source / L"backup") / L"Private.PNG");
    fs::path alias = track(source / L"Other alias.png");
    fs::path spare = track(source / L"Unused.png");
    Scene scene;

    Fixture() {
        auto notices = folder(app / L"licenses");
        write(input, "inert test player");
        write(track(notices / L"cgltf-LICENSE.txt"), "cgltf test notice");
        write(track(notices / L"json-LICENSE.txt"), "JSON test notice");
        write(track(notices / L"unrelated.txt"), "Do not include");
        write(track(app / L"Meridian.exe"), "Do not include");
        write(track(source / L"notes.private"), "Do not include");
        write(sky, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n"
                   "\x80\x80\x80\x81\x80\x80\x80\x80");
        silence(audio);
        auto rig = rigchecks::skin();
        // Pivot has two channels in one clip. Add a separate fifth clip so
        // index 4 is valid and index 5 is the first invalid selection.
        const int lift = rig.track("Package lift", 2, "translation", {0, 1}, {3, 0, 0, 3, 2, 0});
        expect(lift == 4 && rig.doc.at("animations").size() == 5, "Package fixture clip count");
        rig.save(model);
        savePNG({8, 4, std::vector<uint8_t>(8 * 4 * 4, 255)}, name(good));
        savePNG({3, 3, std::vector<uint8_t>(3 * 3 * 4, 85)}, name(fallback));
        fs::create_hard_link(good, alias);
        fs::copy_file(good, spare); // Same contents, independent source identity.

        scene.environment.sky = name(sky);
        scene.environment.showSky = false;
        scene.spriteClips.push_back({10, "Grid", 2, 2, 24, {{3, 1}, {1, 4}}});
        scene.materials.push_back({6, "Override", name(good), name(alias), name(source / L"PRIVATE.png"),
                                   name(source / L"." / L"Private.PNG")});
        scene.materials.push_back({7, "Spare", name(spare), name(good), name(alias), name(spare)});
        Entity a;
        a.id = 1;
        a.name = "Fallback";
        a.shape = Shape::Sprite;
        a.spriteClip = 10;
        a.flipX = true;
        a.path = name(fallback);
        a.material = 6;
        Entity b;
        b.id = 2;
        b.name = "Rig";
        b.shape = Shape::Model;
        b.enabled = false;
        b.path = name(model);
        b.animation.clip = lift;
        scene.entities = {a, b};
        a.id = 3;
        a.name = "Hidden";
        a.path = name(alias);
        a.enabled = false;
        a.material = 0;
        b.id = 4;
        b.name = "Second instance";
        b.animation.clip = 1;
        scene.entities.push_back(a);
        scene.entities.push_back(b);
        scene.audio.push_back({name(audio), 0, 0, .5f, 0});
        scene.audio.push_back({name(source / L"." / L"Silence.WAV"), 1, .4f, 2, 1});
    }
};

void relocation(Fixture& f) {
    const auto target = f.root / L"Initial";
    const auto before = serializeScene(f.scene);
    const auto report = packageProject(f.scene, name(f.input), name(target), PlaybackMode::Sequence);
    f.remember(target);
    expect(report.assets == 6 && report.references == 15, "Dedup or dependency count");
    uint64_t assetBytes = 0;
    for (const auto& file : {f.good, f.fallback, f.model, f.sky, f.audio, f.spare})
        assetBytes += fs::file_size(file);
    expect(report.assetBytes == assetBytes && serializeScene(f.scene) == before,
           "Source mutation or asset accounting");
    const auto moved = f.root / L"Μεταφορά";
    expect(fs::canonical(target).parent_path() == fs::canonical(f.root) &&
               fs::canonical(moved.parent_path()) == fs::canonical(f.root) &&
               MoveFileExW(target.c_str(), moved.c_str(), MOVEFILE_WRITE_THROUGH),
           "Cannot relocate the exclusive fixture package");
    f.remember(moved);
    const std::set<fs::path> expected{L"assets", L"licenses", L"main.meridian", L"playback.txt",
                                      L"MeridianPlayer.exe"};
    expect(children(moved) == expected && children(moved / L"assets").size() == 6 &&
               children(moved / L"licenses").size() == 2,
           "Unexpected package contents");
    expect(contents(f.input) == contents(moved / L"MeridianPlayer.exe") &&
               contents(moved / L"playback.txt") == "sequence\n",
           "Player or sequence marker mismatch");
    for (auto* license : {L"cgltf-LICENSE.txt", L"json-LICENSE.txt"})
        expect(contents(moved / L"licenses" / license) == contents(f.app / L"licenses" / license),
               "Missing or incorrect notice");
    uint64_t actualBytes = 0;
    for (auto& file : fs::recursive_directory_iterator(moved))
        if (file.is_regular_file())
            actualBytes += file.file_size();
    expect(actualBytes == report.bytes, "Bundle byte count");
    auto main = moved / L"main.meridian";
    auto raw = contents(main);
    for (auto privateText :
         {"Private", "Silence", "not-for-export", "Hidden lights", "Other alias", ".part", "..", ":\\"})
        expect(raw.find(privateText) == string::npos, "Original path leaked to the scene document");
    auto scene = loadScene(name(main));
    std::vector<string> originals;
    visitAssetPaths(f.scene, [&](const string& path) { originals.push_back(path); });
    size_t i = 0;
    visitAssetPaths(scene, [&](const string& p, AssetOwner) {
        const auto bundled = localFile(p);
        expect(bundled.parent_path() == moved / L"assets" &&
                   contents(bundled) == contents(localFile(originals.at(i++))),
               "Relocated dependency differs from source");
    });
    expect(i == 15 && scene.materials.front().albedo == scene.entities[2].path &&
               scene.materials.front().albedo != scene.materials[1].albedo &&
               scene.materials.front().albedo != scene.entities[0].path,
           "Hard links, equal bytes and colliding basenames");
    expect(loadRadiance(scene.environment.sky).width == 2 && loadImage(scene.entities[0].path).width == 3 &&
               scene.entities[0].flipX,
           "Relocated image or lighting map invalid");
    const auto rig = loadModel(scene.entities[1].path);
    const auto clips = animationClips(rig);
    expect(clips.size() == 5 && clips[4].name == "Package lift" && scene.entities[1].animation.clip == 4 &&
               scene.entities[3].animation.clip == 1,
           "Relocated clip count, name or per-instance selection");
    Pose pose;
    // The root moves two source units in one second. The GLB is normalized
    // by its two-unit bind width, so the first vertex rises from -0.5 to 0.
    expect(samplePose(rig, scene.entities[1].animation, .5, pose) &&
               std::abs(pose.vertices.at(0).at(0).position.y) < 1e-5,
           "Relocated fifth clip did not move the skinned vertex");
    std::cout << report.references << " references, " << report.assets << " files, " << report.assetBytes
              << " asset bytes, " << report.bytes << " package bytes after relocation\n";
}

void failures(Fixture& f) {
    auto bad = f.root / L"Rejected";
    auto reject = [&](const Scene& s, const fs::path& player, const fs::path& dest, string owner, string leaf,
                      PlaybackMode mode = PlaybackMode::Simulation) {
        auto before = children(f.root);
        try {
            (void)packageProject(s, name(player), name(dest), mode);
        } catch (const std::runtime_error& error) {
            string why = error.what();
            if (why.find(owner) == string::npos || why.find(leaf) == string::npos)
                throw std::runtime_error("Missing diagnostic context for " + owner + " or " + leaf + ". " +
                                         why);
            expect(children(f.root) == before, "Failed publication left a new folder");
            return;
        }
        throw std::runtime_error("Invalid package accepted for " + owner + " " + leaf);
    };
    auto change = [&](auto mutate, string owner, string leaf) {
        auto s = f.scene;
        mutate(s);
        reject(s, f.input, bad, owner, leaf);
    };
    for (auto* leaf : {L"broken.wav", L"broken.hdr", L"broken.png", L"broken.glb", L"disguised.exe"})
        write(f.track(f.source / leaf), "Damaged fixture");
    auto truncated = f.track(f.source / L"truncated.wav");
    auto pcm = contents(f.audio);
    pcm.resize(pcm.size() / 2);
    write(truncated, pcm);
    auto malformed = f.track(f.source / L"overrun.wav");
    auto invalidChunk = contents(f.audio);
    invalidChunk[43] = 1; // Enlarge the data chunk without changing the RIFF envelope.
    write(malformed, invalidChunk);
    {
        Media media;
        media.verifyAudio(name(f.audio));
        bool rejected = false;
        try {
            media.verifyAudio(name(truncated));
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        expect(rejected, "Partial WAV accepted by the decoder probe");
    }
    change([&](auto& s) { s.audio[1].path = name(f.source / L"broken.wav"); }, "Audio", "broken.wav");
    change([&](auto& s) { s.audio[1].path = name(truncated); }, "Audio", "truncated.wav");
    change([&](auto& s) { s.audio[1].path = name(malformed); }, "Audio", "overrun.wav");
    change([&](auto& s) { s.audio[0].path.clear(); }, "Audio", "missing path");
    change([&](auto& s) { s.entities[2].path += string(1, '\0') + "tail.png"; }, "Hidden", "tail.png");
    change([&](auto& s) { s.environment.sky = name(f.source / L"broken.hdr"); }, "sky", "broken.hdr");
    change([&](auto& s) { s.entities[1].path = name(f.source / L"broken.glb"); }, "Rig", "broken.glb");
    change([&](auto& s) { s.materials[1].normal = name(f.source / L"broken.png"); }, "Spare", "broken.png");
    change([&](auto& s) { s.materials[1].orm = name(f.source / L"lost.png"); }, "Spare", "lost.png");
    change([&](auto& s) { s.entities[2].path = name(f.source / L"gone.png"); }, "Hidden", "gone.png");
    change([&](auto& s) { s.entities[2].path = name(f.source / L"disguised.exe"); }, "Hidden",
           "disguised.exe");
    change([&](auto& s) { s.entities[3].animation.clip = 5; }, "Second instance", "not-for-export.GLB");
    change([&](auto& s) { s.materials[0].orm = name(f.fallback); }, "Override", "Private.PNG");
    change([&](auto& s) { s.entities[0].material = 0; }, "Fallback", "Private.PNG");
    change([&](auto& s) { s.entities[2].path = "relative.png"; }, "Hidden", "relative.png");
    change([&](auto& s) { s.entities[2].shape = Shape::Box; }, "Hidden", "Other alias.png");
    reject({}, f.input, bad, "mode", "", PlaybackMode(-1));
    reject({}, f.app / L"Gone.exe", bad, "Player", "Gone.exe");
    auto fake = f.track(f.root / L"Fake.exe");
    write(fake, "inert");
    reject({}, fake, bad, "Player", "cgltf-LICENSE.txt");
    auto occupied = f.folder(f.root / L"Existing");
    reject({}, f.input, occupied, "exists", "Existing");
    auto note = f.track(occupied / L"notes.txt");
    write(note, "Retain this");
    reject({}, f.input, occupied, "exists", "Existing");
    reject({}, f.input, note, "exists", "notes.txt");
    expect(contents(note) == "Retain this", "Existing user file changed");
    reject({}, f.input, bad / L"missing", "parent", "");
}
void minimal(Fixture& f) {
    auto dest = f.root / L"Simulation";
    auto r = packageProject({}, name(f.input), name(dest), PlaybackMode::Simulation);
    f.remember(dest);
    expect(!r.assetBytes && !r.assets && !r.references && r.bytes && fs::is_empty(dest / L"assets") &&
               contents(dest / L"playback.txt") == "simulation\n",
           "Empty simulation package");
}

void pathLimits(Fixture& f) {
    const auto base = f.root.native().size() + 1;
    expect(base < 181, "Use a shorter temporary directory for the 181-unit parent fixture");
    const auto parent = f.folder(f.root / std::wstring(181 - base, L'λ'));
    const auto notice = fs::path(L"licenses") / L"cgltf-LICENSE.txt";
    const auto leaf = std::wstring(48, L'x') + L"\U0001f30e"; // A surrogate pair takes two UTF-16 units.
    const auto target = parent / leaf;
    const auto tooLong = parent / (leaf + L"2");
    expect(parent.native().size() == 181 && target.native().size() == 232 &&
               (target / notice).native().size() == 259 && (tooLong / notice).native().size() == 260,
           "Incorrect Windows package length fixture");
    // A missing player distinguishes preflight from a late copy failure.
    string message;
    try {
        (void)packageProject({}, name(f.app / L"Missing.exe"), name(tooLong), PlaybackMode::Simulation);
    } catch (const std::runtime_error& error) {
        message = error.what();
    }
    for (const auto* detail : {"260", "259", "232", "UTF-16", "cgltf-LICENSE.txt", "short"})
        expect(message.find(detail) != string::npos, "Missing path length or recovery advice");
    expect(children(parent).empty(), "Length preflight touched the destination folder");

    const auto report = packageProject(f.scene, name(f.input), name(target), PlaybackMode::Sequence);
    f.remember(target);
    const auto scene = loadScene(name(target / L"main.meridian"));
    expect(report.assets == 6 && report.references == 15 &&
               contents(target / notice) == "cgltf test notice" &&
               !loadModel(scene.entities.at(1).path).meshes.empty() &&
               contents(localFile(scene.audio.at(0).path)) == contents(f.audio) &&
               children(parent) == std::set<fs::path>{target.filename()},
           "Full package inaccessible at the Windows file path limit");

    // Only one UTF-16 unit remains for both the sibling and the destination.
    // A late, invalid sprite grid must still roll back all six asset copies.
    const auto deep = f.folder(f.root / std::wstring(230 - base, L'd'));
    const auto tiny = deep / L"x";
    // Reserve all alphanumeric sibling names except the destination and Y.
    for (auto c : std::wstring_view(L"0123456789ABCDEFGHIJKLMNOPQRSTUVWZ"))
        f.folder(deep / std::wstring(1, c));
    auto neighbors = children(deep);
    expect(neighbors.size() == 34, "One-unit staging collision fixture");
    auto invalid = f.scene;
    invalid.spriteClips.at(0).rows = 3;
    message.clear();
    try {
        (void)packageProject(invalid, name(f.input), name(tiny), PlaybackMode::Simulation);
    } catch (const std::runtime_error& error) {
        message = error.what();
    }
    expect(message.find("divisible") != string::npos && children(deep) == neighbors,
           "Late failure left an entry beside the one-unit destination");
    const auto retry = packageProject(f.scene, name(f.input), name(tiny), PlaybackMode::Simulation);
    f.remember(tiny);
    neighbors.insert(tiny.filename());
    expect(retry.assetBytes == report.assetBytes && contents(tiny / notice) == "cgltf test notice" &&
               contents(tiny / L"main.meridian") == contents(target / L"main.meridian") &&
               children(deep) == neighbors,
           "One-unit sibling publication or deterministic manifest failed");
    std::cout << "Windows path limits, parents 181 and 230 units, 259 accepted, 260 refused before copy\n";
}

void contestedDestination(Fixture& f) {
    auto dest = f.root / L"Contested";
    std::atomic<bool> go = false;
    std::atomic<int> successes = 0, failures = 0;
    auto worker = [&](PlaybackMode mode) {
        go.wait(false);
        try {
            (void)packageProject({}, name(f.input), name(dest), mode);
            ++successes;
        } catch (const std::runtime_error&) {
            ++failures;
        }
    };
    auto before = children(f.root);
    std::jthread a(worker, PlaybackMode::Sequence), b(worker, PlaybackMode::Simulation);
    go = true;
    go.notify_all();
    a.join();
    b.join();
    expect(successes == 1 && failures == 1, "Concurrent publication replaced or lost the first project");
    f.remember(dest);
    before.insert(dest.filename());
    const auto marker = contents(dest / L"playback.txt");
    expect((marker == "simulation\n" || marker == "sequence\n") && children(f.root) == before,
           "Publication race left staging debris or an incomplete package");
}

void publicationLocks(Fixture& f) {
    struct Lock {
        HANDLE folder;
        explicit Lock(const fs::path& path)
            : folder(CreateFileW(path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr)) {
            expect(folder != INVALID_HANDLE_VALUE, "Cannot hold the publication fixture open");
        }
        void release() {
            if (folder != INVALID_HANDLE_VALUE)
                CloseHandle(std::exchange(folder, INVALID_HANDLE_VALUE));
        }
        ~Lock() { release(); }
    };
    const auto source = f.folder(f.root / L"Publish test Ω");
    const auto destination = f.track(f.root / L"Ready Ω");
    const auto asset = f.track(source / L"test.txt");
    write(asset, "Unchanged");
    f.track(destination / L"test.txt");
    {
        // Hold a real Windows directory handle without delete sharing. Close
        // it only at the next verification so the first move must fail.
        Lock handle(source);
        int inspections = 0;
        detail::publishPackage(source, destination, [&] {
            if (++inspections == 2)
                handle.release();
            expect(contents(asset) == "Unchanged", "Wrong asset during publication");
        });
        expect(inspections >= 2 && !fs::exists(source) && contents(destination / L"test.txt") == "Unchanged",
               "The temporary directory lock lost the complete project");
        std::cout << "A directory lock released on verification " << inspections << " published intact\n";
    }
    const auto next = f.folder(f.root / L"Retry stage");
    const auto target = f.track(f.root / L"Retry destination");
    {
        // A handle on a child produces ACCESS_DENIED on NTFS even though
        // the directory itself is not open. Some volumes allow the move.
        const auto parent = f.folder(f.root / L"Watched");
        const auto child = f.track(parent / L"player.txt");
        const auto published = f.track(f.root / L"Watched ready");
        f.track(published / child.filename());
        write(child, "Read only");
        Lock handle(child);
        int inspections = 0;
        detail::publishPackage(parent, published, [&] {
            if (++inspections == 2)
                handle.release();
            expect(contents(child) == "Read only", "A watched file changed during publication");
        });
        handle.release();
        expect(!fs::exists(parent) && contents(published / child.filename()) == "Read only",
               "A temporarily open child prevented publication");
        std::cout << "Package with an open child published on verification " << inspections << '\n';
    }
    {
        Lock handle(next);
        int inspections = 0;
        bool refused = false;
        try {
            detail::publishPackage(next, target, [&] { ++inspections; });
        } catch (const std::runtime_error&) {
            refused = true;
        }
        expect(refused && inspections > 1 && inspections <= 7 && fs::exists(next) && !fs::exists(target),
               "A persistent directory lock must fail after bounded retries");
    }
    {
        Lock handle(next);
        int inspections = 0;
        bool refused = false;
        try {
            detail::publishPackage(next, target, [&] {
                if (++inspections > 1) {
                    handle.release();
                    throw std::runtime_error("Staged content changed");
                }
            });
        } catch (const std::runtime_error& error) {
            refused = std::string_view(error.what()) == "Staged content changed";
        }
        expect(refused && inspections == 2 && fs::exists(next) && !fs::exists(target),
               "A failed second verification must prevent publication");
    }
    {
        Lock handle(next);
        int inspections = 0;
        bool refused = false;
        try {
            detail::publishPackage(next, target, [&] {
                if (++inspections == 2) {
                    handle.release();
                    expect(fs::create_directory(target), "Cannot create racing destination");
                    write(f.track(target / L"keep.txt"), "Owner");
                }
            });
        } catch (const std::runtime_error&) {
            refused = true;
        }
        expect(refused && inspections == 2 && fs::exists(next) && contents(target / L"keep.txt") == "Owner",
               "Publication replaced or retried an existing owner folder");
        std::cout << "Persistent lock, changed stage and racing destination refused\n";
    }
}

// Optional stress run. Only touch the staging folder in an exclusive fixture
// parent. Missing the timing window is reported explicitly, never as a pass.
void interference(Fixture& f, bool edit) {
    auto dir = f.folder(f.root / (edit ? L"Edit check" : L"New file check"));
    auto output = dir / L"Output";
    Scene scene;
    for (int i = 0; i < 2048; ++i) {
        auto& e = scene.entities.emplace_back();
        e.id = uint32_t(i + 1);
        e.shape = Shape::Sprite;
        e.path = name(f.good);
    }
    std::atomic<bool> done = false;
    string diagnostic;
    std::jthread worker([&] {
        try {
            (void)packageProject(scene, name(f.input), name(output), PlaybackMode::Simulation);
        } catch (const std::exception& e) {
            diagnostic = e.what();
        }
        done = true;
    });
    fs::path stage, changed;
    while (!done && stage.empty()) {
        for (auto& item : fs::directory_iterator(dir)) {
            const auto& root = item.path();
            if (!root.filename().native().starts_with(L".meridian-") ||
                !fs::exists(root / L"assets" / L"a1.png"))
                continue;
            expect(fs::canonical(root).parent_path() == fs::canonical(dir), "Unsafe staging fixture");
            stage = f.track(root);
            changed = f.track(stage / (edit ? L"MeridianPlayer.exe" : L"New note.txt"));
            if (edit) {
                std::ofstream append(changed, std::ios::binary | std::ios::app);
                append << " Owner edit";
                append.close();
                expect(bool(append), "Staging edit failed");
            } else {
                write(changed, "Owner addition");
            }
            break;
        }
        std::this_thread::yield();
    }
    worker.join();
    expect(!stage.empty(), "Missed the staging interference window");
    expect(!diagnostic.empty() && !fs::exists(output), "Published a modified staging folder");
    expect(children(stage) == std::set<fs::path>{changed.filename()} &&
               contents(changed) == (edit ? "inert test player Owner edit" : "Owner addition"),
           "Failed unwind lost the owner edit or retained unmodified output");
    std::cout << (edit ? "Edited file" : "Added file") << " preserved, no project published\n";
}
} // namespace

int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    int code = 0;
    try {
        Fixture f;
        minimal(f);
        relocation(f);
        pathLimits(f);
        failures(f);
        contestedDestination(f);
        publicationLocks(f);
        if (argc == 2 && std::string_view(argv[1]) == "--interference") {
            interference(f, false);
            interference(f, true);
        }
        std::cout << checks << " package checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << "After " << checks << " checks, " << error.what() << '\n';
        code = 1;
    }
    CoUninitialize();
    return code;
}
