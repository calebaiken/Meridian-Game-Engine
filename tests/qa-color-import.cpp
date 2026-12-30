#include "rig-fixtures.hpp"
#include <array>
#include <utility>

using namespace meridian;
namespace {
using rigchecks::Builder;
using rigchecks::Json;
using namespace std::string_literals;
using Edit = std::pair<std::string, std::string>;
using Edits = std::initializer_list<Edit>;
constexpr char ext[] = "KHR_animation_pointer";
constexpr char base[] = "/materials/10/pbrMetallicRoughness/baseColorFactor";
constexpr char scalar[] = "/materials/10/pbrMetallicRoughness/roughnessFactor";
int accepted = 0, rejected = 0, failures = 0;

Json& clip(Builder& b) {
    return b.doc.at("animations").at(0);
}
Json& target(Builder& b) {
    return clip(b).at("channels").at(0).at("target");
}
Json& pointer(Builder& b) {
    return target(b).at("extensions").at(ext).at("pointer");
}
Json& sampler(Builder& b) {
    return clip(b).at("samplers").at(0);
}
Json destination(const std::string& path) {
    return {{"path", "pointer"}, {"extensions", {{ext, {{"pointer", path}}}}}};
}
Builder fixture() {
    Builder b(false);
    b.doc["extensionsUsed"] = {ext};
    // The object model defines PBR defaults for every material, even when
    // the parent object is absent. Use the last of eleven material slots.
    for (int i = 0; i <= 10; ++i)
        b.doc["materials"].push_back(Json::object());
    b.prim()["material"] = 10;
    // Accessors 0, 1 and 2 are positions, times and colors respectively.
    b.track("Color", 0, "rotation", {0, 2}, {0, 0, 1, 1, 1, .5f, .25f, .5f});
    target(b) = destination(base);
    return b;
}

// Raw edits preserve spelling, repeated keys and exact numeric literals that
// would otherwise be lost by round-tripping through the JSON object model.
std::string write(rigchecks::Temp& files, Builder b, Edits edits) {
    if (!edits.size())
        return files.write(std::move(b));
    b.doc["buffers"] = Json::array({{{"byteLength", b.data.size()}}});
    auto text = b.doc.dump();
    for (const auto& [from, to] : edits) {
        const auto at = text.find(from);
        if (at == std::string::npos)
            throw std::runtime_error("Missing fixture token " + from);
        text.replace(at, from.size(), to);
    }
    while (text.size() % 4)
        text.push_back(' ');
    std::string glb;
    auto word = [&](uint32_t x) {
        for (int i = 0; i < 4; ++i)
            glb.push_back(char((x >> (i * 8)) & 255));
    };
    word(0x46546c67);
    word(2);
    word(uint32_t(28 + text.size() + b.data.size()));
    word(uint32_t(text.size()));
    word(0x4e4f534a);
    glb += text;
    word(uint32_t(b.data.size()));
    word(0x004e4942);
    glb.append(reinterpret_cast<const char*>(b.data.data()), b.data.size());
    const auto path = files.folder / (std::to_wstring(++files.version) + L".glb");
    publish(path, glb.data(), glb.size());
    return utf8(path.wstring());
}

void failed(const std::string& name, const std::string& detail) {
    ++failures;
    std::cerr << "FAILED " << name << " in " << detail << '\n';
}

struct Cases {
    rigchecks::Temp files;
    void bad(const std::string& label, Builder b, Edits edits = {}) {
        const auto path = write(files, std::move(b), edits);
        auto test = [&](const char* name, auto read) {
            try {
                read();
                failed(label, name);
            } catch (const std::runtime_error&) {
                ++rejected;
            }
        };
        test("clip discovery", [&] { animationClips(path); });
        test("model import", [&] { loadModel(path); });
    }
    void good(const std::string& label, Builder b, Edits edits = {}, bool held = false, bool partial = false,
              std::vector<std::string> unsupported = {}) {
        const auto path = write(files, std::move(b), edits);
        try {
            ModelImportInfo report;
            auto model = loadModel(path, &report);
            const auto meta = animationClips(path);
            const auto loaded = animationClips(model);
            const size_t count = partial ? 3 : 1;
            rigchecks::expect(meta.size() == count && loaded.size() == count && report.clips.size() == count,
                              "clip count");
            for (size_t i = 0; i < count; ++i) {
                const unsigned kept = i == 1 ? 0 : 1;
                const unsigned skipped = partial && i < 2 ? 1 : 0;
                rigchecks::expect(meta[i].duration == 2 * kept && loaded[i].duration == 2 * kept &&
                                      meta[i].colorChannels == kept && loaded[i].colorChannels == kept &&
                                      report.clips[i].kept == kept && report.clips[i].skipped == skipped,
                                  "clip diagnostics");
            }
            rigchecks::expect(report.skippedChannels == (partial ? 2u : 0u) &&
                                  report.unsupportedExtensions == unsupported,
                              "extension diagnostics");
            Pose p;
            const std::array<float, 4> linear{.5f, .25f, .625f, .75f}, step{0, 0, 1, 1};
            rigchecks::expect(samplePose(model, {0, 1, 0, false}, 1, p) && p.baseColors.size() == 1 &&
                                  p.baseColors[0] == (held ? step : linear),
                              "midpoint semantics");
            if (partial)
                rigchecks::expect(samplePose(model, {2, 1, 0, false}, 1, p) && p.baseColors.at(0) == step,
                                  "later clip lost its material index or interpolation");
            ++accepted;
        } catch (const std::exception& ex) {
            failed(label, ex.what());
        }
    }
};

void valid(Cases& cases) {
    auto b = fixture();
    sampler(b).erase("interpolation");
    cases.good("omitted interpolation and PBR defaults", b);
    cases.good("integer-valued decimal and exponent", b,
               {{"\"sampler\":0", "\"sampler\":0.0"},
                {"\"input\":1", "\"input\":0.1e1"},
                {"\"output\":2", "\"output\":20e-1"}});
    cases.good("zero and one exponents", b,
               {{"\"sampler\":0", "\"sampler\":0e-500"},
                {"\"input\":1", "\"input\":1e0"},
                {"\"output\":2", "\"output\":2.000"}});
    cases.good("escaped declaration, extension, property and pointer", b,
               {{R"("KHR_animation_pointer":)", R"("KHR_animation_\u0070ointer":)"},
                {R"(["KHR_animation_pointer"])", R"(["KHR_animation_\u0070ointer"])"},
                {R"("pointer":)", R"("po\u0069nter":)"},
                {base, R"(\/materials\/\u0031\u0030\/pbrMetallicRoughness\/baseColor\u0046actor)"}});
    cases.good("escaped animation path", b, {{R"("path":"pointer")", R"("pa\u0074h":"po\u0069nter")"}});
    cases.good("escaped step interpolation", fixture(),
               {{R"("interpolation":"LINEAR")", R"("interpolatio\u006e":"ST\u0045P")"}}, true);

    // Unrelated fields must not be mistaken for target keys by prefix or nesting.
    b.doc["extensionsUsed"].push_back("VENDOR_hint");
    target(b)["extensions"]["VENDOR_hint"] = {{"node", nullptr}, {"pointer", "other"}};
    target(b)["extensions"][ext]["extras"] = {{"pointer", "other"}};
    cases.good("nested unrelated names", b, {}, false, false, {"VENDOR_hint"});
    b = fixture();
    b.track("", 0, "weights", {0, 9}, {0, 1}, "LINEAR", 0);
    auto& channels = clip(b)["channels"];
    channels[1]["target"] = destination(scalar);
    std::swap(channels[0], channels[1]);
    b.track("Skipped", 0, "weights", {0, 9}, {0, 1});
    b.doc["animations"][1]["channels"][0]["target"] = destination(scalar);
    // The same pointer is legal in two different clips. Each clip must
    // retain its own interpolation and sampler 0 must remain clip-local.
    b.track("Held", 0, "rotation", {0, 2}, {0, 0, 1, 1, 1, .5f, .25f, .5f}, "STEP");
    b.doc["animations"][2]["channels"][0]["target"] = destination(base);
    cases.good("optional scalar before a supported color", b, {}, false, true, {ext});
}

void invalid(Cases& cases) {
    auto b = fixture();
    b.doc.erase("extensionsUsed");
    cases.bad("undeclared color", b);
    b.doc["extensionsUsed"] = {std::string(ext) + "\0suffix"s};
    cases.bad("NUL in declaration", b);
    cases.bad(
        "duplicate declaration after decoding", fixture(),
        {{R"(["KHR_animation_pointer"])", R"(["KHR_animation_pointer","KHR_animation_\u0070ointer"])"}});
    b = fixture();
    for (const char* index : {"", "010", "+10", "-1", "10.0", "11", "4294967306", " 10"}) {
        pointer(b) = std::string("/materials/") + index + "/pbrMetallicRoughness/baseColorFactor";
        cases.bad(std::string("invalid material index '") + index + "'", b);
    }
    for (const char* tail : {"/0", "/3", "/", "/x"}) {
        pointer(b) = std::string(base) + tail;
        cases.bad(std::string("component target ") + tail, b);
    }
    pointer(b) = Json::array({base});
    cases.bad("pointer is an array", b);
    pointer(b) = std::string(base) + "\0suffix"s;
    cases.bad("NUL inside pointer", b);
    b = fixture();
    target(b)["extensions"].erase(ext);
    target(b)["extensions"]["VENDOR_animation_pointer"] = {{"pointer", base}};
    b.doc["extensionsUsed"].push_back("VENDOR_animation_pointer");
    cases.bad("unrelated extension cannot supply the pointer", b);
    b = fixture();
    target(b)["path"] = "translation";
    cases.bad("non-pointer path with a pointer", b);
    b = fixture();
    for (const auto& node : Json::array({0, nullptr, -1})) {
        target(b)["node"] = node;
        cases.bad("node and pointer " + node.dump(), b);
    }
    cases.bad("escaped node", b, {{R"("node":)", R"("n\u006fde":)"}});
    cases.bad("escaped null node", fixture(),
              {{R"("path":"pointer")", R"("path":"pointer","n\u006fde":null)"}});
    cases.bad("repeated pointer field", fixture(),
              {{R"("pointer":)", R"("po\u0069nter":"other","pointer":)"}});
    cases.bad("contradictory interpolation modes", fixture(),
              {{R"("interpolation":"LINEAR")", R"("interpolation":"LINEAR","interpolat\u0069on":"STEP")"}});
    cases.bad("contradictory paths", fixture(),
              {{R"("path":"pointer")", R"("p\u0061th":"rotation","path":"pointer")"}});
    // Split the extension and path across two target objects. Neither is a
    // complete target alone. A parser that merges the two would accept it.
    cases.bad("duplicate target objects", fixture(),
              {{R"(,"path":"pointer")", R"(},"targ\u0065t":{"path":"pointer")"}});
    b = fixture();
    auto again = clip(b)["channels"][0];
    clip(b)["channels"].push_back(again);
    cases.bad("same material twice after decoding", b,
              {{base, R"(\/materials\/10\/pbrMetallicRoughness\/baseColorFactor)"}});

    for (const char* token : {"null", "false", "-1", "0.5", "1e-500", "4294967296"})
        cases.bad(std::string("sampler index ") + token, fixture(),
                  {{"\"sampler\":0", std::string("\"sampler\":") + token}});
    cases.bad("fractional input", fixture(), {{"\"input\":1", "\"input\":1.00000000000000001"}});
    cases.bad("fractional output", fixture(), {{"\"output\":2", "\"output\":2.1"}});
    b = fixture();
    sampler(b)["interpolation"] = "linear";
    cases.bad("unrecognized interpolation", b);
    sampler(b)["interpolation"] = "CUBICSPLINE";
    cases.bad("cubic missing tangent triplets", b);
    b.doc["accessors"][1]["count"] = 1;
    b.doc["accessors"][1]["max"] = {0};
    sampler(b)["output"] = b.floats(rigchecks::Floats(12, 0), 4);
    cases.bad("single-key cubic with three vectors", b);
    b = fixture();
    b.doc["accessors"][2]["count"] = 1;
    cases.bad("short linear stream", b);
    b = fixture();
    b.doc["accessors"][1]["componentType"] = 5123;
    cases.bad("integer clock", b);

    // The cap applies to the encoded extension object, not the whole GLB.
    b = fixture();
    auto& object = target(b)["extensions"][ext];
    object["extras"] = "";
    object["extras"] = std::string(65536 - object.dump().size(), 'x');
    rigchecks::expect(object.dump().size() == 65536, "invalid object-size control");
    cases.good("exactly 64 KiB", b);
    object["extras"].get_ref<std::string&>().push_back('x');
    cases.bad("one byte above 64 KiB", b);
}
} // namespace

int main() {
    try {
        Cases cases;
        valid(cases);
        invalid(cases);
        std::cout << "Color import QA accepted " << accepted << " controls and verified " << rejected
                  << " API rejections. Failures " << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << "Color import QA stopped. " << error.what() << '\n';
        return 1;
    }
}
