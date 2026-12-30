#include "player/launch.hpp"
#include "engine/camera.hpp"
#include "engine/dependencies.hpp"
#include "engine/input_trace.hpp"
#include <charconv>
#include <cmath>
#include <string_view>
#include <unordered_set>

namespace meridian::player {
namespace {
using std::runtime_error;
PlaybackMode mode(std::string_view text) {
    if (text == "simulation")
        return PlaybackMode::Simulation;
    if (text == "sequence")
        return PlaybackMode::Sequence;
    throw runtime_error("Choose simulation or sequence.");
}

template <class T> T number(std::string_view value, T low, T high) {
    T result{};
    auto end = value.data() + value.size();
    auto parsed = std::from_chars(value.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !(result >= low && result <= high))
        throw runtime_error("Invalid player number: " + std::string(value));
    return result;
}

// Opening an explicit authoring file follows normal engine path rules. An
// exported project must remain independent of all external source locations.
fs::path requireMember(const fs::path& parent, const fs::path& name, bool folder = false) {
    std::error_code ec;
    const auto path = fs::canonical(parent / name, ec);
    if (ec || path.parent_path() != parent || path.filename() != name ||
        !(folder ? fs::is_directory(path, ec) : fs::is_regular_file(path, ec)))
        throw runtime_error("Missing or redirected project file: " + utf8(name.wstring()));
    return path;
}
Project packaged(const fs::path& directory) {
    const auto home = fs::canonical(directory);
    const auto manifest = requireMember(home, L"main.meridian");
    const auto config = requireMember(home, L"playback.txt");
    const auto bytes = readBytes(utf8(config.wstring()), 32);
    std::string value(bytes.begin(), bytes.end());
    if (value.ends_with('\n'))
        value.pop_back();
    if (value.ends_with('\r'))
        value.pop_back();
    Project result;
    if (value != "simulation" && value != "sequence")
        throw runtime_error("Invalid setting in playback.txt. Export a fresh project folder.");
    result.mode = mode(value);
    const auto path = utf8(manifest.wstring());
    {
        const auto file = readBytes(path, maxSceneBytes);
        result.scene = parseScene(std::string(file.begin(), file.end()));
    }
    std::unordered_set<std::string_view> checked;
    fs::path assets;
    visitAssetPaths(result.scene, [&](const std::string& relative) {
        if (!checked.emplace(relative).second)
            return;
        const fs::path p(wide(relative));
        if (p.has_root_path() || p.parent_path() != L"assets" || p.filename().empty() ||
            relative.find(':') != std::string::npos || relative.find('\0') != std::string::npos)
            throw runtime_error("A packaged reference must be a file inside assets.");
        if (assets.empty())
            assets = requireMember(home, L"assets", true);
        requireMember(assets, p.filename());
    });
    checked.clear();
    resolveAssets(result.scene, path);
    return result;
}
} // namespace

Options parse(const std::vector<std::string>& args) {
    Options o;
    std::unordered_set<std::string_view> seen;
    for (size_t i = 0; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg.empty())
            throw runtime_error("Empty command-line argument.");
        if (arg.front() != '-') {
            if (!o.input.empty())
                throw runtime_error("Specify just one scene.");
            o.input = arg;
            continue;
        }
        if (!seen.insert(arg).second)
            throw runtime_error("Repeated option: " + arg);
        auto value = [&]() -> const std::string& {
            if (++i >= args.size() || args[i].empty() || args[i].starts_with("--"))
                throw runtime_error("Missing value for " + arg);
            return args[i];
        };
        if (arg == "--help")
            o.help = true;
        else if (arg == "--warp")
            o.warp = true;
        else if (arg == "--fullscreen")
            o.fullscreen = true;
        else if (arg == "--mute")
            o.mute = true;
        else if (arg == "--paused")
            o.paused = true;
        else if (arg == "--mode")
            o.mode = mode(value());
        else if (arg == "--view")
            o.view = parseView(value());
        else if (arg == "--snapshot")
            o.snapshot = value();
        else if (arg == "--input")
            o.traceFile = value();
        else if (arg == "--ticks")
            o.ticks = number(value(), 0u, 1'000'000u);
        else if (arg == "--time")
            o.seconds = number(value(), 0., 3600.);
        else if (arg == "--width")
            o.width = number(value(), 1, 8192);
        else if (arg == "--height")
            o.height = number(value(), 1, 8192);
        else
            throw runtime_error("Unknown player option: " + arg);
    }
    if (o.width * o.height > 16'777'216)
        throw runtime_error("Player output exceeds 16 megapixels.");
    if (o.ticks && o.seconds)
        throw runtime_error("Use either --ticks or --time.");
    if (!o.traceFile.empty() && (!o.ticks || o.snapshot.empty()))
        throw runtime_error("Input replay requires --ticks and --snapshot in simulation mode.");
    if (!o.snapshot.empty()) {
        const auto dest = localFile(o.snapshot);
        if (_wcsicmp(dest.extension().c_str(), L".png") != 0 || fs::exists(dest))
            throw runtime_error("A snapshot requires a new .png file.");
        if (o.fullscreen || o.paused)
            throw runtime_error("Window controls cannot be used with --snapshot.");
    }
    return o;
}
Project open(const Options& o, const fs::path& home) {
    Project p = o.input.empty() ? packaged(home) : Project{loadScene(o.input)};
    if (o.mode)
        p.mode = *o.mode;
    if (o.ticks && p.mode != PlaybackMode::Simulation)
        throw runtime_error("--ticks requires simulation mode.");
    if (o.seconds && p.mode != PlaybackMode::Sequence)
        throw runtime_error("--time requires sequence mode.");
    // Accept decimal end times that round to the authored float duration.
    // Playback::seek clamps the endpoint without rounding interior samples.
    if (o.seconds && float(*o.seconds) > p.scene.duration)
        throw runtime_error("The requested time exceeds the sequence length.");
    if (o.view)
        overrideView(p.scene, *o.view);
    return p;
}

void setStart(Playback& playback, const Options& o) {
    playback.pause(true);
    if (o.seconds)
        playback.seek(*o.seconds);
    if (o.ticks) {
        InputTrace trace;
        if (!o.traceFile.empty())
            trace = InputTrace::load(playback.scene(), o.traceFile, *o.ticks);
        for (unsigned i = 0; i < *o.ticks; ++i) {
            trace.apply(playback.runtime().input, i);
            playback.step();
        }
    }
    playback.pause(o.paused || !o.snapshot.empty());
}
} // namespace meridian::player
