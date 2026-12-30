// Launch, project containment and exact clocks without a window, GPU or audio device.
#include "player/launch.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;
namespace host = meridian::player;
int checks = 0;
void check(bool ok, const char* why) {
    ++checks;
    if (!ok)
        throw std::runtime_error(why);
}
void reject(auto run, std::string_view reason) {
    try {
        run();
    } catch (const std::runtime_error& e) {
        if (std::string_view(e.what()).find(reason) == std::string_view::npos)
            throw;
        ++checks;
        return;
    }
    throw std::runtime_error("Expected rejection for " + std::string(reason));
}
struct Scratch {
    fs::path root;
    Scratch() {
        auto pattern = (fs::canonical(fs::temp_directory_path()) / "meridian-launch-XXXXXX").string();
        if (!::mkdtemp(pattern.data()))
            throw std::runtime_error("Cannot create private launch fixture");
        root = pattern;
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
void writeFile(const fs::path& path, std::string_view data) {
    publish(path, data.data(), data.size());
}

constexpr auto manifest = R"({
    "version":1, "name":"Timing Δ", "dimension":"3D", "duration":1,
    "physics":{"hz":4,"damping":0,"gravity":[0,0,0]},
    "keys":[{"time":0,"camera":{"view":"free"}},{"time":1,"camera":{"view":"isometric"}}],
    "actions":[{"id":1,"name":"Δv","bindings":["Space"]}],
    "entities":[
        {"id":1,"body":"dynamic",
         "keys":[{"time":0},{"time":0.5,"position":[4,0,0],"cut":true}],
         "responses":[{"action":1,"kind":"onPress","vector":[4,0,0]},
                      {"action":1,"kind":"onRelease","vector":[-2,0,0]}]}
    ],
    "environment":{"sky":"assets/光.hdr"}
})";
constexpr auto sky = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n\x20\x40\x60\x80";

void parsing(const fs::path& root) {
    auto flags = host::parse({"--warp", "--paused", "--mute", "--fullscreen", "--width", "8192", "--height",
                              "2048", "--ticks", "1000000", "explicit.meridian"});
    check(flags.warp && flags.paused && flags.mute && flags.fullscreen && flags.width == 8192 &&
              flags.height == 2048 && flags.ticks == 1000000u && flags.input == "explicit.meridian",
          "Valid startup options");
    check(host::parse({"--help"}).help, "Help without a project");
    reject([] { host::parse({"--ticks", "1.5"}); }, "number");
    reject([] { host::parse({"--time", "nan"}); }, "number");
    reject([] { host::parse({"--width", "8192", "--height", "2049"}); }, "megapixels");
    reject([] { host::parse({"--input", "events.json", "--ticks", "2"}); }, "replay");
    reject([] { host::parse({"--time", "0", "--ticks", "0"}); }, "either");
    reject([] { host::parse({"--mute", "--mute"}); }, "Repeated");
    reject([] { host::parse({"--snapshot", "--mute"}); }, "Missing");
    reject([] { host::parse({"--unknown"}); }, "Unknown");
    reject([] { host::parse({"first", "second"}); }, "one scene");
    const auto frame = (root / "新しい.PnG").string();
    reject([&] { host::parse({"--paused", "--snapshot", frame}); }, "Window controls");
    reject([&] { host::parse({"--fullscreen", "--snapshot", frame}); }, "Window controls");
    reject([&] { host::parse({"--snapshot", frame + ".jpg"}); }, ".png");
    writeFile(frame, "sentinel");
    reject([&] { host::parse({"--snapshot", frame}); }, "new .png");
    const auto saved = readBytes(frame, 8);
    check(std::string(saved.begin(), saved.end()) == "sentinel", "Existing snapshot changed");
}

void clocks(const fs::path& root, const fs::path& home) {
    const auto path = home / "main.meridian";
    const auto frame = (root / "frame.PNG").string();
    const auto trace = (root / "入力.json").string();
    writeFile(trace, R"([{"tick":0,"action":"Δv","down":true},{"tick":1,"action":"Δv","down":false}])");
    const auto direct = host::open(host::parse({path.string()}), root);
    check(direct.mode == PlaybackMode::Simulation && direct.scene.camera.view == CameraView::Free,
          "Explicit scene inherited the package settings");
    const auto packaged = host::open({}, home);
    check(packaged.mode == PlaybackMode::Sequence && packaged.scene.name == "Timing Δ" &&
              packaged.scene.environment.sky == (home / "assets/光.hdr").string(),
          "Relocated package or UTF-8 path");
    struct Sample {
        const char* token;
        double time;
        float x;
    };
    constexpr Sample samples[] = {{"0.499999999", .499999999, 0}, {"0.5", .5, 4}};
    for (const auto& sample : samples) {
        const auto options = host::parse({"--time", sample.token, "--snapshot", frame, "--view", "topDown"});
        const auto project = host::open(options, home);
        Playback playback(project.scene, project.mode);
        host::setStart(playback, options);
        const auto& s = playback.scene();
        check(playback.paused() && playback.time() == sample.time && playback.runtime().ticks() == 0,
              "Sequence launch precision");
        check(s.entities.at(0).position.x == sample.x, "Incoming cut boundary");
        check(s.camera.view == CameraView::TopDown && s.keys.at(0).camera.view == CameraView::TopDown &&
                  s.keys.at(1).camera.view == CameraView::TopDown,
              "View override did not reach every camera key");
    }
    const auto options =
        host::parse({"--input", trace, "--mode", "simulation", "--ticks", "2", "--snapshot", frame});
    const auto project = host::open(options, home);
    for (int run = 0; run < 2; ++run) {
        Playback playback(project.scene, project.mode);
        host::setStart(playback, options);
        const auto& body = playback.scene().entities.at(0);
        check(playback.paused() && playback.runtime().ticks() == 2 && playback.time() == .5,
              "Simulation must start on the exact requested tick");
        // Two 250 ms intervals at 4 m/s and 2 m/s yield 1.5 m, independent
        // of the sequence cut to 4 m at the same timestamp.
        check(std::abs(body.position.x - 1.5f) < 1e-6f && body.velocity.x == 2,
              "Input edge or clock mismatch");
    }
    check(project.scene.entities.at(0).position.x == 0 && !fs::exists(frame),
          "Startup changed authoring data");
    reject([&] { host::open(host::parse({"--ticks", "0"}), home); }, "simulation");
    reject([&] { host::open(host::parse({"--time", "0", path.string()}), home); }, "sequence");
    reject([&] { host::open(host::parse({"--time", "1.1"}), home); }, "exceeds");
    auto incomplete = options;
    incomplete.ticks = 1;
    Playback p(project.scene, project.mode);
    reject([&] { host::setStart(p, incomplete); }, "tick outside");
    check(p.runtime().ticks() == 0, "Invalid trace applied a partial tick");
}

void containment(const fs::path& root, const fs::path& home) {
    for (const auto* member : {"assets/光.hdr", "assets", "main.meridian", "playback.txt"}) {
        const auto original = home / member, moved = root / "outside";
        fs::rename(original, moved);
        reject([&] { host::open({}, home); }, "Missing or redirected");
        if (fs::is_directory(moved))
            fs::create_directory_symlink(moved, original);
        else
            fs::create_symlink(moved, original);
        reject([&] { host::open({}, home); }, "Missing or redirected");
        fs::remove(original);
        fs::rename(moved, original);
        check(host::open({}, home).mode == PlaybackMode::Sequence, "Restored project did not reopen");
    }
    const auto path = home / "main.meridian";
    writeFile(root / "outside.hdr", sky);
    const std::string escape = R"({"version":1,"entities":[],"environment":{"sky":"../outside.hdr"}})";
    publish(path, escape.data(), escape.size(), true);
    check(host::open(host::parse({path.string()}), home).scene.environment.sky ==
              (root / "outside.hdr").string(),
          "Authoring references should use the scene directory");
    reject([&] { host::open({}, home); }, "inside assets");
    publish(home / "playback.txt", "unknown", 7, true);
    reject([&] { host::open({}, home); }, "playback.txt");
}
} // namespace

int main() {
    try {
        Scratch scratch;
        const auto& root = scratch.root;
        parsing(root);
        const auto original = root / "author", home = root / "moved Ω 測試";
        fs::create_directories(original / "assets");
        writeFile(original / "main.meridian", manifest);
        writeFile(original / "playback.txt", "sequence\r\n");
        writeFile(original / "assets/光.hdr", sky);
        fs::rename(original, home);
        clocks(root, home);
        containment(root, home);
        std::cout << checks << " Linux player launch checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Linux player launch failed after " << checks << " checks. " << e.what() << '\n';
        return 1;
    }
}
