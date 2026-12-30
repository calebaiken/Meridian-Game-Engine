#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "engine/media.hpp"
#include "engine/package.hpp"
#include "engine/radiance.hpp"
#include "engine/renderer.hpp"
#include "rig-fixtures.hpp"
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace {
using namespace meridian;
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<uint8_t>;
int checks = 0, failures = 0, preserved = 0;
struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};
void expect(bool ok, const char* reason) {
    if (!ok)
        throw Failure(reason);
    ++checks;
}
std::string path(const fs::path& file) {
    return utf8(file.wstring());
}
Bytes bytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (!in || size < 0 || size > 1024 * 1024)
        throw Failure("Unexpected scratch file or size");
    Bytes data(static_cast<size_t>(size));
    in.seekg(0);
    if (!data.empty() && !in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size())))
        throw Failure("Short fixture read");
    return data;
}
std::string text(const fs::path& file) {
    const auto b = bytes(file);
    return {b.begin(), b.end()};
}
void write(const fs::path& file, std::string_view content) {
    publish(file, content.data(), content.size());
}
struct Entry {
    bool directory = false;
    Bytes data;
    fs::file_time_type modified{};
    bool operator==(const Entry&) const = default;
};
using Tree = std::map<fs::path, Entry>;
Tree inventory(const fs::path& base) {
    Tree tree;
    for (const auto& item : fs::recursive_directory_iterator(base)) {
        const auto& p = item.path();
        if (GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
            throw Failure("Unexpected reparse point in scratch directory");
        auto& e = tree[p.lexically_relative(base)];
        e.directory = item.is_directory();
        if (!e.directory) {
            e.data = bytes(p);
            e.modified = item.last_write_time();
        }
    }
    return tree;
}
struct Scratch {
    fs::path parent = fs::canonical(fs::temp_directory_path());
    fs::path token =
        L"meridian-pkg-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    fs::path root = parent / token;
    Scratch() { expect(fs::create_directory(root), "Scratch directory already exists"); }
    ~Scratch() {
        std::error_code ec;
        const auto actual = fs::canonical(root, ec);
        const bool owned =
            !ec && actual == root && actual.parent_path() == parent && actual.filename() == token;
        if (owned)
            fs::remove_all(actual, ec);
        if (!owned || ec) {
            ++failures;
            std::cout << "FAIL Scratch cleanup incomplete\n";
        }
    }
};
using Ink = std::array<uint8_t, 4>;
void swatch(const fs::path& file, Ink left, Ink right, int width = 4) {
    Image im{width, 2};
    for (int i = 0; i < width * 2; ++i) {
        const auto& p = i % width < width / 2 ? left : right;
        im.rgba.insert(im.rgba.end(), p.begin(), p.end());
    }
    savePNG(im, path(file));
}
void wave(const fs::path& file) {
    std::ofstream out(file, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    constexpr uint32_t rate = 24000;
    const auto put = [&](auto value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
    out.write("RIFF", 4);
    put(36u + 2 * rate);
    out.write("WAVEfmt ", 8);
    put(16u);
    put(uint16_t(1));
    put(uint16_t(1));
    put(rate);
    put(2 * rate);
    put(uint16_t(2));
    put(uint16_t(16));
    out.write("data", 4);
    put(2 * rate);
    for (unsigned i = 0; i < rate; ++i)
        put(int16_t(i == rate / 2 ? 1024 : 0));
    out.close();
}
// Media::duration reads metadata. Read the actual relocated PCM independently,
// keeping the source's channel count and sample rate and never opening a speaker.
void verifyPulse(const std::string& file) {
    auto ok = [](HRESULT hr) {
        if (FAILED(hr))
            throw Failure("Relocated PCM stream read failed");
    };
    ComPtr<IMFSourceReader> reader;
    ok(MFCreateSourceReaderFromURL(wide(file).c_str(), nullptr, &reader));
    constexpr DWORD stream = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    ComPtr<IMFMediaType> type;
    ok(reader->GetCurrentMediaType(stream, &type));
    GUID subtype{};
    UINT32 rate = 0, channels = 0, bits = 0;
    ok(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    ok(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate));
    ok(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels));
    ok(type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits));
    expect(subtype == MFAudioFormat_PCM && rate == 24000 && channels == 1 && bits == 16,
           "Relocated PCM format");
    DWORD offset = 0, flags = 0;
    bool exact = true;
    for (unsigned block = 0; block < 24002 && !(flags & MF_SOURCE_READERF_ENDOFSTREAM); ++block) {
        ComPtr<IMFSample> sample;
        ok(reader->ReadSample(stream, 0, nullptr, &flags, nullptr, &sample));
        if (flags & MF_SOURCE_READERF_ERROR)
            throw Failure("Relocated PCM reader error");
        if (!sample)
            continue;
        ComPtr<IMFMediaBuffer> data;
        ok(sample->ConvertToContiguousBuffer(&data));
        BYTE* pcm = nullptr;
        DWORD size = 0;
        ok(data->Lock(&pcm, nullptr, &size));
        if (size > 48000 - offset)
            exact = false;
        for (DWORD i = 0; exact && i < size; ++i, ++offset)
            exact = pcm[i] == (offset == 24001 ? 4 : 0); // Sample 12000 is 1024 in little-endian PCM16.
        ok(data->Unlock());
        if (!exact)
            break;
    }
    expect(exact && offset == 48000 && (flags & MF_SOURCE_READERF_ENDOFSTREAM),
           "Expected one pulse at sample 12000 and silence elsewhere");
}
void environment(const fs::path& file) {
    std::string data = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n";
    for (int i = 0; i < 8; ++i)
        data += std::string{char(80 + i), char(130), char(141), char(127)};
    write(file, data);
}
Entity card(uint32_t id, const std::string& file, float x) {
    Entity e;
    e.name = "Tile " + std::to_string(id);
    e.id = id;
    e.shape = Shape::Sprite;
    e.path = file;
    e.spriteClip = 8;
    e.color = {1, 1, 1};
    e.position = {x, 0, 0};
    e.size = {2, 2, .1f};
    return e;
}
struct Fixture {
    Scratch owner;
    fs::path base = owner.root, origin = base / L"source-private-λ", runtime = base / L"runtime-private-β",
             player = runtime / L"MeridianPlayer.exe", output = base / L"移動 ready";
    Scene scene;
    Fixture() {
        fs::create_directories(runtime / "licenses");
        write(player, "Inert payload for package byte comparison. Never launched.\n");
        write(runtime / "licenses/cgltf-LICENSE.txt", "Notice marker A\n");
        write(runtime / "licenses/json-LICENSE.txt", "Notice marker B\n");
        fs::create_directories(origin / L"甲");
        fs::create_directories(origin / L"乙");
        const auto a = origin / L"甲/色.PNG", b = origin / L"乙/色.PNG", alias = origin / "alias.png",
                   hidden = origin / "hidden.png", model = origin / L"動.glb",
                   fallback = origin / "fallback.png";
        const auto n = origin / "n.png", o = origin / "o.png", g = origin / "g.png",
                   u = origin / "unused.png";
        const auto audio = origin / L"impulse Ω.wav", sky = origin / L"光.hdr";
        constexpr Ink red{255, 0, 0, 255}, green{0, 255, 0, 255}, blue{0, 0, 255, 255},
            yellow{255, 255, 0, 255}, normal{128, 128, 255, 255}, black{0, 0, 0, 255};
        swatch(a, red, green);
        swatch(b, blue, yellow);
        fs::create_hard_link(a, alias);
        fs::copy_file(b, u); // Identical bytes, distinct file identities.
        swatch(hidden, yellow, green);
        swatch(fallback, green, red, 3); // Overridden. The active maps divide by two.
        swatch(n, normal, normal);
        swatch(o, yellow, yellow);
        swatch(g, black, black);
        wave(audio);
        environment(sky);
        rigchecks::Builder triangle;
        triangle.track("Shift", 0, "translation", {0, 1}, {0, 0, 0, .5f, 0, 0});
        triangle.save(model);
        auto& s = scene;
        s.name = "色と動き Δ";
        s.dimension = Dimension::Flat;
        s.camera = defaultCamera(s.dimension);
        s.camera.span = 6;
        s.style = Style::Clean;
        s.duration = 2;
        s.environment.shadows = false;
        s.environment.sky = path(sky);
        s.spriteClips = {{8, "色", 2, 1, 2, {{0, 1}, {1, 1}}}};
        s.entities = {card(1, path(a), -2), card(2, path(b), 2), card(3, path(hidden), 0)};
        s.entities.back().enabled = false;
        Entity mesh;
        mesh.id = 4;
        mesh.name = "Triangle";
        mesh.shape = Shape::Model;
        mesh.path = path(model);
        mesh.position.y = 1.6f;
        mesh.animation.clip = 0;
        s.entities.push_back(mesh);
        s.entities.push_back(card(5, path(alias), 0));
        s.entities.back().enabled = false;
        s.entities.push_back(card(6, path(fallback), 0));
        s.entities.back().material = 9;
        s.entities.back().position.y = -1.5f;
        auto& m = s.materials.emplace_back();
        m.id = 9;
        m.name = "Overlay";
        m.albedo = path(a);
        m.normal = path(n);
        m.orm = path(o);
        m.emissive = path(g);
        m.unlit = true;
        auto& unused = s.materials.emplace_back();
        unused.id = 10;
        unused.name = "Spare";
        unused.albedo = path(u);
        unused.normal = path(n);
        s.audio = {{path(audio), 0, .25f, .5f, 1}, {path(audio), 1, 0, .125f, .25f}};
        const auto main = path(origin / L"原稿.meridian");
        saveScene(s, main, false);
        scene = loadScene(main);
    }
};

std::vector<std::string*> links(Scene& scene) {
    std::vector<std::string*> result;
    for (auto& e : scene.entities)
        if (!e.path.empty())
            result.push_back(&e.path);
    for (auto& m : scene.materials)
        for (auto p : {&m.albedo, &m.normal, &m.orm, &m.emissive})
            if (!p->empty())
                result.push_back(p);
    for (auto& audio : scene.audio)
        result.push_back(&audio.path);
    if (!scene.environment.sky.empty())
        result.push_back(&scene.environment.sky);
    return result;
}
void inspect(Fixture& f, const ProjectReport& report, bool sequence) {
    const auto files = inventory(f.output);
    std::set<fs::path> expected{"main.meridian",
                                "playback.txt",
                                "MeridianPlayer.exe",
                                "licenses",
                                "licenses/cgltf-LICENSE.txt",
                                "licenses/json-LICENSE.txt",
                                "assets"};
    for (auto p : {"MeridianPlayer.exe", "licenses/cgltf-LICENSE.txt", "licenses/json-LICENSE.txt"})
        expect(bytes(f.runtime / p) == bytes(f.output / p) && !fs::equivalent(f.runtime / p, f.output / p),
               "Runtime payload changed or points at original file");
    expect(text(f.output / "playback.txt") == (sequence ? "sequence\n" : "simulation\n"), "Playback marker");
    const auto document = text(f.output / "main.meridian");
    expect(document.find("source-private") == document.npos &&
               document.find("runtime-private") == document.npos &&
               document.find("meridian-pkg-") == document.npos && document.find(":/") == document.npos &&
               document.find(":\\") == document.npos,
           "Original host folder in packaged scene");
    auto raw = parseScene(document);
    auto staged = links(raw), originals = links(f.scene);
    // This inspection walks entities, material slots, audio and sky. The file
    // numbers are specified independently by first use in sky, entities, audio,
    // materials order. File 2 has a hard-link alias. Files 3 and 11 contain the
    // same bytes, but must remain independently replaceable.
    constexpr int group[]{2, 3, 4, 5, 2, 6, 2, 8, 9, 10, 11, 8, 7, 7, 1};
    expect(staged.size() == originals.size() && staged.size() == (sequence ? std::size(group) : 0) &&
               report.references == staged.size(),
           "Missing or unexpected reference");
    std::map<int, fs::path> destination;
    std::set<fs::path> names;
    for (size_t i = 0; i < staged.size(); ++i) {
        const auto p = fs::path(wide(*staged[i])), src = fs::path(wide(*originals[i]));
        expect(p.is_relative() && !p.has_root_path() && p.parent_path() == L"assets" &&
                   p.lexically_normal() == p && p.filename() != L"..",
               "Package path escapes assets");
        auto ext = src.extension().wstring();
        for (auto& ch : ext)
            ch = wchar_t(std::towlower(ch));
        expect(p.filename() == L"a" + std::to_wstring(group[i]) + ext, "Asset name or extension mismatch");
        auto [it, added] = destination.emplace(group[i], p);
        expect(it->second == p && names.insert(p).second == added, "Name collision or alias duplication");
        expect(bytes(src) == bytes(f.output / p) && !fs::equivalent(src, f.output / p),
               "Asset content changed or package depends on original file");
        expected.insert(p);
        *staged[i] = *originals[i];
    }
    expect(serializeScene(raw) == serializeScene(f.scene), "Packaging changed scene data beyond asset paths");
    uint64_t total = 0, payload = 0;
    for (const auto& [p, entry] : files) {
        expect(expected.erase(p) == 1, "Unexpected package file or directory");
        expect(entry.directory == (p == "assets" || p == "licenses"), "Incorrect package entry type");
        if (!entry.directory)
            expect(fs::hard_link_count(f.output / p) == 1, "Output file aliases another file");
        total += entry.data.size();
        if (p.parent_path() == "assets")
            payload += entry.data.size();
    }
    expect(expected.empty(), "Missing required package entry");
    expect(report.bytes == total && report.assetBytes == payload && report.assets == names.size() &&
               report.assets == (sequence ? 11u : 0u),
           "Incorrect output accounting");
    std::cout << "  " << report.references << " references, " << report.assets << " unique media, " << payload
              << " media bytes, " << total << " total bytes\n";
}
using Frames = std::array<Bytes, 3>;
Frames draw(const Scene& s) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    expect(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                       D3D11_SDK_VERSION, &device, nullptr, &dc)),
           "WARP setup");
    Renderer r;
    r.init(device.Get(), dc.Get());
    Playback playback(s, PlaybackMode::Sequence);
    Frames frames;
    constexpr int width = 160, height = 96;
    for (int i = 0; i < 3; ++i) {
        playback.seek(.5 * i);
        const auto& scene = playback.scene();
        r.draw(scene, width, height, false);
        expect(r.warning().empty() && r.stats().visible == 4 && r.stats().posesEvaluated == 1,
               "Unexpected rendering warning, visibility or animation count");
        frames[i] = r.pixels();
        expect(frames[i].size() == width * height * 4, "WARP image size");
        for (int j = 0; j < 2; ++j) {
            // Ortho span six at height 96 projects the cards at 48 and 112.
            const int x = 48 + 64 * j, offset = 4 * (width * 48 + x);
            constexpr Ink colors[] = {
                {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 255, 0, 255}};
            const auto& color = colors[2 * (i % 2) + j];
            expect(std::equal(color.begin(), color.end(), frames[i].begin() + offset),
                   "Wrong sprite phase or same-basename substitution");
            expect(r.pick(scene, (x + .5f) / width, 48.5f / height) == uint32_t(j + 1),
                   "Sprite pick mismatch");
        }
    }
    return frames;
}
void portability(Fixture& f) {
    const auto original = draw(f.scene);
    const auto before = inventory(f.base);
    const auto snapshot = serializeScene(f.scene);
    const auto report = packageProject(f.scene, path(f.player), path(f.output), PlaybackMode::Sequence);
    expect(serializeScene(f.scene) == snapshot, "Packaging mutated its input scene");
    auto after = inventory(f.base);
    std::erase_if(after, [&](const auto& item) { return *item.first.begin() == f.output.filename(); });
    expect(after == before, "A successful package changed its inputs or left temporary files");
    inspect(f, report, true);
    const auto moved = f.base / L"new location/αβγ";
    fs::create_directory(moved.parent_path());
    fs::rename(f.output, moved);
    fs::rename(f.origin, f.base / L"offline-source");
    fs::rename(f.runtime, f.base / L"offline-runtime");
    for (const auto* source : links(f.scene))
        expect(!fs::exists(wide(*source)), "An original media path is still accessible");
    const auto sceneFile = path(moved / "main.meridian");
    auto scene = loadScene(sceneFile);
    for (const auto* p : links(scene))
        expect(fs::path(wide(*p)).parent_path() == moved / "assets" && fs::is_regular_file(wide(*p)),
               "Relocated scene still references another directory");
    expect(draw(scene) == original, "Relocation changed a WARP pixel");
    const auto hdr = loadRadiance(scene.environment.sky);
    expect(hdr.width == 4 && hdr.height == 2 && hdr.pixels.size() == 8, "Relocated HDR decode");
    Media media;
    expect(std::abs(media.duration(scene.audio[0].path) - 1.f) < .001f, "Relocated audio duration");
    verifyPulse(scene.audio[0].path);
    std::cout << "  Three WARP frames, 46080 pixels identical, 12 picks, 24000 PCM samples and HDR decoded\n";
}
void simulation(Fixture& f) {
    f.scene = {};
    const auto report = packageProject(f.scene, path(f.player), path(f.output), PlaybackMode::Simulation);
    inspect(f, report, false);
}

// Take a complete snapshot including unrelated neighbors. A failed publish
// must not rewrite a sentinel, leave a partial output or strand a staging tree.
std::string refused(Fixture& f, const Scene& scene, const fs::path& target, const char* label,
                    std::string_view owner = {}, std::string_view leaf = {}, const fs::path& locked = {}) {
    const auto before = inventory(f.base);
    std::string diagnostic;
    {
        struct Handle {
            HANDLE file = INVALID_HANDLE_VALUE;
            ~Handle() {
                if (file != INVALID_HANDLE_VALUE)
                    CloseHandle(file);
            }
        } lock;
        if (!locked.empty()) {
            lock.file = CreateFileW(locked.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            expect(lock.file != INVALID_HANDLE_VALUE, "Could not reserve fixture exclusively");
        }
        try {
            (void)packageProject(scene, path(f.player), path(target), PlaybackMode::Sequence);
        } catch (const std::runtime_error& e) {
            diagnostic = e.what();
        }
    }
    const bool same = inventory(f.base) == before;
    const bool identified =
        diagnostic.find(owner) != diagnostic.npos && diagnostic.find(leaf) != diagnostic.npos;
    if (diagnostic.empty() || !same || !identified)
        std::cout << "  " << label << " rejected " << !diagnostic.empty() << ", intact tree " << same
                  << ", owner and leaf identified " << identified << '\n';
    expect(!diagnostic.empty() && same && identified, label);
    ++preserved;
    return diagnostic;
}
void destinations(Fixture& f) {
    const auto target = f.base / L"foreign-γ";
    fs::create_directories(target / "assets");
    write(target / "notes.txt", "Third party marker\n");
    write(target / "assets/a1.png", "Unrelated file in a reserved location\n");
    write(target / "main.meridian", "Existing project marker\n");
    write(target / "MeridianPlayer.exe", "Existing executable marker\n");
    refused(f, f.scene, target, "Existing third-party project");
    refused(f, f.scene, target / "assets/..", "Existing target through parent segment");
    refused(f, f.scene, target / "notes.txt", "Existing file target");
    refused(f, f.scene, target / "notes.txt/export", "File as parent");
    refused(f, f.scene, f.origin, "Source directory target");
    refused(f, f.scene, f.base / "absent/child", "Missing parent");
    fs::create_directory(f.base / "empty");
    refused(f, f.scene, f.base / "empty", "Existing empty directory");
    (void)packageProject(f.scene, path(f.player), path(f.output), PlaybackMode::Sequence);
    refused(f, f.scene, f.output, "Existing complete package");
    std::cout << "  Eight preexisting or unavailable targets preserved\n";
}
void missing(Fixture& f) {
    struct Omission {
        int index;
        const char* owner;
        const char* label;
    };
    constexpr Omission cases[]{
        {0, "Tile 1", "Missing visible sprite"},  {2, "Tile 3", "Missing disabled sprite"},
        {3, "Triangle", "Missing animated mesh"}, {5, "Tile 6", "Missing overridden fallback"},
        {7, "Overlay", "Missing normal map"},     {8, "Overlay", "Missing packed map"},
        {9, "Overlay", "Missing emission map"},   {10, "Spare", "Missing unused albedo"},
        {12, "Audio 1", "Missing audio"},         {14, "Environment sky", "Missing sky"}};
    for (auto entry : cases) {
        auto scene = f.scene;
        auto& source = *links(scene).at(entry.index);
        auto original = fs::path(wide(source));
        auto file = fs::path(L"missing-Δ").replace_extension(original.extension());
        source = path(f.origin / file);
        refused(f, scene, f.output, entry.label, entry.owner, path(file));
    }
    std::cout << "  " << std::size(cases) << " missing sources rejected with owner and filename\n";
}
void runtimeFiles(Fixture& f) {
    for (auto file : {"MeridianPlayer.exe", "licenses/cgltf-LICENSE.txt", "licenses/json-LICENSE.txt"}) {
        const auto original = f.runtime / file, offline = f.runtime / "withheld";
        fs::rename(original, offline);
        const auto leaf = path(original.filename());
        refused(f, f.scene, f.output, "Missing player or license file", "Player", leaf);
        write(original, "");
        refused(f, f.scene, f.output, "Empty player or license file", "Player", leaf);
        fs::rename(original, f.runtime / ("empty-" + leaf));
        fs::rename(offline, original);
    }
    refused(f, f.scene, f.output, "Unavailable license file", "Player", "json-LICENSE.txt",
            f.runtime / "licenses/json-LICENSE.txt");
    refused(f, f.scene, f.output, "Unavailable map file", "Spare", "unused.png",
            wide(f.scene.materials[1].albedo));
    std::cout << "  Three missing, three empty and two exclusively opened files left no partial package\n";
}
void pathEdges(Fixture& f) {
    auto s = f.scene;
    s.entities[2].path.clear();
    refused(f, s, f.output, "Absent hidden sprite path", "Tile 3", "missing path");
    s = f.scene;
    s.materials[1].normal = "unresolved-β.png";
    refused(f, s, f.output, "Relative map path", "Spare", "unresolved-β.png");
    s = f.scene;
    s.materials[1].normal += std::string(1, '\0') + "tail.png";
    refused(f, s, f.output, "NUL in a map path", "Spare", "tail.png");
    s = f.scene;
    fs::create_directory(f.origin / "folder.png");
    s.entities[2].path = path(f.origin / "folder.png");
    refused(f, s, f.output, "Directory as a hidden sprite", "Tile 3", "folder.png");
    // The first sprite has already established this file as a valid image.
    // A cache hit must not bypass per-reference extension and type checks.
    const auto image = wide(f.scene.entities[0].path);
    fs::create_hard_link(image, f.origin / "alias.raw");
    s = f.scene;
    s.materials[1].albedo = path(f.origin / "alias.raw");
    refused(f, s, f.output, "Unsupported extension on valid PNG", "Spare", "alias.raw");
    fs::create_hard_link(image, f.origin / "alias.wav");
    s = f.scene;
    s.audio[1].path = path(f.origin / "alias.wav");
    refused(f, s, f.output, "One file used as both image and audio", "Audio 2", "alias.wav");
    std::cout << "  Six invalid paths and incompatible file uses rejected\n";
}
void retry(Fixture& f) {
    // An unrelated sibling intentionally resembles a staging tree. A cleanup
    // sweep based on a name prefix would damage it on either attempt.
    const auto neighbor = f.base / L".meridian-{25E959DD-B57E-46DA-92BA-12D1EE543BB0}.part";
    fs::create_directories(neighbor / "assets");
    write(neighbor / "assets/a1.hdr", "Unrelated work in progress\n");
    write(neighbor / "main.meridian", "Independent scratch marker\n");
    fs::create_directory(f.base / "route");
    const auto indirect = f.base / "route/.." / f.output.filename();
    f.scene.materials[1].normal = path(f.origin / L"乙/../n.png");
    auto bad = f.scene;
    bad.spriteClips.push_back({23, "Rows", 1, 3, 1, {}});
    bad.entities[2].spriteClip = 23; // Late validation after all assets are staged.
    refused(f, bad, indirect, "Nondivisible hidden sprite rows", "Tile 3", "hidden.png");
    const auto before = inventory(f.base);
    const auto report = packageProject(f.scene, path(f.player), path(indirect), PlaybackMode::Sequence);
    inspect(f, report, true);
    auto after = inventory(f.base);
    std::erase_if(after, [&](const auto& item) { return *item.first.begin() == f.output.filename(); });
    expect(after == before, "Retry changed a neighboring tree or left temporary files");
    std::cout << "  One late rejection and a successful retry preserved a staging-like neighbor\n";
}
void longPaths(Fixture& f) {
    // Absolute lengths in UTF-16, excluding NUL. Unicode makes the UTF-8 byte
    // count much larger, and the non-BMP character occupies two Windows units.
    constexpr size_t parentUnits = 185;
    expect(f.base.native().size() + 1 < parentUnits, "Scratch root too long for the 185-unit fixture");
    const auto parent = f.base / std::wstring(parentUnits - f.base.native().size() - 1, L'森');
    fs::create_directories(parent / "route");
    write(parent / "route/notes.txt", "Unrelated marker under the long parent\n");
    const auto leaf = std::wstring(44, L'w') + L"\U0001f4a1";
    f.output = parent / leaf;
    const auto rejected = parent / (leaf + L"2");
    const fs::path notice = L"licenses/cgltf-LICENSE.txt";
    expect(parent.native().size() == 185 && f.output.native().size() == 232 &&
               (f.output / notice).native().size() == 259 && (rejected / notice).native().size() == 260,
           "Incorrect UTF-16 boundary fixture");
    const auto before = inventory(f.base);
    // Resolve redundant components before measuring the target. The previous
    // 53-unit staging name made this 259-unit notice require 266 units to copy.
    const auto alias = parent / L"route/.." / leaf;
    const auto report = packageProject(f.scene, path(f.player), path(alias), PlaybackMode::Sequence);
    inspect(f, report, true);
    const auto moved = loadScene(path(f.output / "main.meridian"));
    expect(loadImage(moved.entities.at(0).path).width == 4 && loadRadiance(moved.environment.sky).width == 4,
           "Cannot load the published assets near the path limit");
    auto expected = before;
    const auto relative = f.output.lexically_relative(f.base);
    expected.emplace(relative, Entry{true});
    for (const auto& [name, entry] : inventory(f.output))
        expected.emplace(relative / name, entry);
    expect(inventory(f.base) == expected, "Long export changed its neighbors or left staging files");
    auto error = refused(f, f.scene, rejected, "Longest notice exceeds the Windows path limit");
    std::transform(error.begin(), error.end(), error.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    expect(!fs::exists(rejected) && error.find("260") != error.npos && error.find("259") != error.npos &&
               error.find("short") != error.npos,
           "Path error needs measured length, supported length and shorter path advice");
    std::cout << "  Parent 185 UTF-16 units, notice 259 published and read, 260 rejected without residue\n";
}
void invalid(Fixture& f) {
    for (auto [i, owner] : std::array<std::pair<int, const char*>, 5>{
             {{2, "Tile 3"}, {3, "Triangle"}, {10, "Spare"}, {12, "Audio 1"}, {14, "Environment sky"}}}) {
        auto s = f.scene;
        auto& source = *links(s).at(i);
        const auto file =
            (f.origin / ("broken" + std::to_string(i))).replace_extension(fs::path(wide(source)).extension());
        write(file, "Deliberately invalid calibration input\n");
        source = path(file);
        refused(f, s, f.output, "Undecodable scene media", owner, path(file.filename()));
    }
    auto s = f.scene;
    s.entities[3].animation.clip = 1; // One animation, numbered zero.
    refused(f, s, f.output, "Unknown model animation", "Triangle", "動.glb");
    s = f.scene;
    s.entities[2].path = s.entities[5].path; // Three texels across two columns.
    refused(f, s, f.output, "Nondivisible hidden sprite", "Tile 3", "fallback.png");
    s = f.scene;
    s.materials[0].normal = s.entities[5].path;
    refused(f, s, f.output, "Nondivisible active override", "Overlay", "fallback.png");
    s = f.scene;
    s.entities[2].spriteClip = 0;
    s.entities[2].shape = Shape::Plane;
    refused(f, s, f.output, "Stale path on primitive", "Tile 3");
    std::cout << "  Five malformed media and four invalid bindings rejected\n";
}
template <class F> void run(const char* title, F test) {
    try {
        Fixture f;
        test(f);
        std::cout << "PASS " << title << '\n';
    } catch (const Failure& e) {
        ++failures;
        std::cout << "FAIL " << title << " | " << e.what() << '\n';
    } catch (const std::exception&) {
        // File and codec exceptions can include an absolute scratch path.
        ++failures;
        std::cout << "FAIL " << title << " | Unexpected native exception\n";
    }
}
} // namespace

int main() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    run("Unicode relocation and independent WARP readback", portability);
    run("Asset-free simulation layout", simulation);
    run("Destination and unrelated file preservation", destinations);
    run("Missing scene media", missing);
    run("Runtime sources and exclusive locks", runtimeFiles);
    run("Decode, animation and active map validation", invalid);
    run("Path validation and file identity", pathEdges);
    run("Late rejection, retry and staging isolation", retry);
    run("Long Unicode output and exact Windows path limit", longPaths);
    CoUninitialize();
    std::cout << preserved << " rejected exports preserved the scratch inventory\n";
    std::cout << checks << " package assertions passed, " << failures << " cases failed\n";
    return failures ? 1 : 0;
}
