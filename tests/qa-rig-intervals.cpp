#include "rig-fixtures.hpp"
#include "vendor/cgltf.h"
#include <array>
#include <bit>
#include <iomanip>
#include <memory>
#include <numbers>
#include <set>
#include <string_view>

// A standalone GLB and samplePose client for matched baseline and candidate runs.
// There are no sampler internals, temporary files or test-only hooks.
namespace {
using namespace meridian;
using rigchecks::Builder;
using rigchecks::expect;
using rigchecks::Floats;
using rigchecks::Json;

constexpr int nodeCount = 32, channelCount = 4 * nodeCount;
constexpr double tolerance = 2e-5;
constexpr uint64_t seed = 14695981039346656037ull;
using Triple = std::array<double, 3>;
using Clocks = std::array<Floats, 3>;
enum Path { moveXYZ, scaleXYZ, turnZ, morph };
constexpr Path paths[]{moveXYZ, scaleXYZ, turnZ, morph};
constexpr const char* properties[]{"translation", "scale", "rotation", "weights"};
constexpr const char* methods[]{"STEP", "LINEAR", "CUBICSPLINE"};
constexpr int lane[]{0, 1, 0, 2}; // A, B, A, C, with C a different accessor containing the same floats as A.
constexpr Triple corners[]{{-1, -1, -1}, {1, -1, -1}, {-1, 1, 1}};
size_t fixtureBytes = 0;
double peakError = 0;
int compared = 0;

int width(int node, Path p) {
    return p == morph ? 1 + node % 5 : p == turnZ ? 4 : 3;
}
int mode(int node, Path p) {
    return (node + int(p)) % 3;
}
double angle(int node, int key) {
    return ((7 * node + 5 * key) % 13 - 6) * std::numbers::pi / 18;
}
// The generated values are deliberately unrelated between paths. The signs
// alternate for linear rotations only. The analytic angle stays in [-60,60].
float component(int node, Path p, int key, int k, int derivative = 0) {
    if (p == turnZ && k < 2)
        return 0;
    if (derivative)
        return float((node + 3 * key + 2 * k + int(p) + 2 * derivative + 11) % 9 - 4) / 32;
    if (p == turnZ) {
        const float sign = mode(node, p) == 1 && (key & 1) ? -1.f : 1.f;
        const double halfAngle = angle(node, key) / 2;
        return sign * float(k == 2 ? std::sin(halfAngle) : k == 3 ? std::cos(halfAngle) : 0);
    }
    const int pattern = (node * 5 + 7 * key + 3 * k + 2 * int(p)) % 11 - 5;
    if (p == scaleXYZ)
        return 1.f + float(pattern) / 16;
    if (p == morph)
        return float(pattern) / 8;
    return float((k + 1) * pattern) / 16;
}
// Each target shifts the whole triangle, preserving its normal and tangent.
Triple shift(int i) {
    return {(i + 1) / 32., (i % 2 ? 1. : -1.) / 16., (i * i + 1) / 64.};
}

std::vector<uint8_t> binary(Builder& b) {
    b.doc["buffers"] = Json::array({{{"byteLength", b.data.size()}}});
    auto text = b.doc.dump();
    while (text.size() % 4)
        text.push_back(' ');
    std::vector<uint8_t> bytes;
    auto put = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i)
            bytes.push_back(uint8_t(v >> (8 * i)));
    };
    put(0x46546c67);
    put(2);
    put(uint32_t(28 + text.size() + b.data.size()));
    put(uint32_t(text.size()));
    put(0x4e4f534a);
    bytes.insert(bytes.end(), text.begin(), text.end());
    put(uint32_t(b.data.size()));
    put(0x004e4942);
    bytes.insert(bytes.end(), b.data.begin(), b.data.end());
    fixtureBytes += bytes.size();
    expect(fixtureBytes < 5u * 1024 * 1024, "Aggregate GLB fixture budget exceeded");
    return bytes;
}
int positions(Builder& b, const Floats& values, const Triple& lo, const Triple& hi) {
    int id = b.floats(values, 3);
    b.doc["accessors"][id]["min"] = lo;
    b.doc["accessors"][id]["max"] = hi;
    return id;
}
std::vector<uint8_t> makeGLB(const Clocks& clocks, bool shared, bool dense) {
    Builder b;
    b.prim()["attributes"]["POSITION"] =
        positions(b, {-1, -1, -1, 1, -1, -1, -1, 1, 1}, {-1, -1, -1}, {1, 1, 1});
    constexpr float n = .7071067811865475f;
    b.prim()["attributes"]["NORMAL"] = b.floats({0, -n, n, 0, -n, n, 0, -n, n}, 3);
    auto mesh = b.doc["meshes"][0];
    b.doc["meshes"] = Json::array();
    for (int i = 0; i < 5; ++i) {
        const auto delta = shift(i);
        Floats values;
        for (int v = 0; v < 3; ++v)
            for (double x : delta)
                values.push_back(float(x));
        const int id = positions(b, values, delta, delta);
        mesh["primitives"][0]["targets"].push_back({{"POSITION", id}});
        mesh["weights"].push_back(0.f);
        b.doc["meshes"].push_back(mesh);
    }
    b.doc["nodes"] = Json::array();
    auto& roots = b.doc["scenes"][0]["nodes"];
    roots = Json::array();
    Json clip = {{"name", "Interleaved"}};
    std::array<int, 3> inputs{-1, -1, -1};
    for (int i = 0; i < nodeCount; ++i) {
        b.doc["nodes"].push_back({{"mesh", i % 5}});
        roots.push_back(i);
        for (auto path : paths) {
            const int clock = dense ? 0 : lane[path];
            const auto& times = clocks[clock];
            auto& input = inputs[clock];
            if (!shared || input < 0) {
                input = b.floats(times, 1);
                b.doc["accessors"][input]["min"] = Json::array({times.front()});
                b.doc["accessors"][input]["max"] = Json::array({times.back()});
            }
            const int count = width(i, path), method = mode(i, path), tangent = method == 2 ? 1 : 0;
            Floats values;
            values.reserve(times.size() * count * (1 + 2 * tangent));
            for (int j = 0; j < int(times.size()); ++j)
                for (int d = -tangent; d <= tangent; ++d)
                    for (int k = 0; k < count; ++k)
                        values.push_back(component(i, path, j, k, d));
            const int output = b.floats(values, path == morph ? 1 : count);
            const int index = int(clip["samplers"].size());
            clip["samplers"].push_back(
                {{"input", input}, {"output", output}, {"interpolation", methods[method]}});
            clip["channels"].push_back(
                {{"sampler", index}, {"target", {{"node", i}, {"path", properties[path]}}}});
        }
    }
    b.doc["animations"] = Json::array({clip});
    if (!dense) {
        clip["name"] = "Reversed channels";
        std::reverse(clip["channels"].begin(), clip["channels"].end());
        b.doc["animations"].push_back(clip);
    }
    return binary(b);
}

Model readGLB(const std::vector<uint8_t>& bytes, int expectedClocks) {
    cgltf_options options{};
    cgltf_data* raw = nullptr;
    expect(cgltf_parse(&options, bytes.data(), bytes.size(), &raw) == cgltf_result_success, "Fixture parse");
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> file(raw, &cgltf_free);
    expect(raw->file_type == cgltf_file_type_glb && raw->buffers_count == 1 && !raw->buffers[0].uri &&
               cgltf_load_buffers(&options, raw, nullptr) == cgltf_result_success &&
               cgltf_validate(raw) == cgltf_result_success,
           "Invalid embedded GLB");
    const auto& a = raw->animations[0];
    std::set<const cgltf_accessor*> inputs;
    for (size_t j = 0; j < a.channels_count; ++j)
        inputs.insert(a.channels[j].sampler->input);
    expect(a.channels_count == channelCount && int(inputs.size()) == expectedClocks,
           "Wrong timeline topology");
    if (expectedClocks == 3)
        expect(a.channels[0].sampler->input == a.channels[2].sampler->input &&
                   a.channels[0].sampler->input != a.channels[3].sampler->input,
               "Lost interleaved clocks");
    // The file-based loadModel entry point also handles images. This fixture
    // decodes its single triangle per node from the GLB, then enters buildRig.
    Model model;
    std::vector<detail::RigSource> sources;
    for (uint32_t j = 0; j < raw->nodes_count; ++j) {
        const auto& prim = raw->nodes[j].mesh->primitives[0];
        auto& part = model.meshes.emplace_back();
        for (size_t v = 0; v < 3; ++v) {
            auto read = [&](cgltf_attribute_type type) {
                const auto* ptr = cgltf_find_accessor(&prim, type, 0);
                std::array<float, 4> data{};
                expect(ptr && cgltf_accessor_read_float(ptr, v, data.data(), 4), "Triangle attribute");
                return data;
            };
            auto p = read(cgltf_attribute_type_position), n = read(cgltf_attribute_type_normal),
                 t = read(cgltf_attribute_type_tangent);
            auto& vertex = part.vertices.emplace_back();
            vertex.position = {p[0], p[1], p[2]};
            vertex.normal = {n[0], n[1], n[2]};
            vertex.tangent = {t[0], t[1], t[2]};
            vertex.handedness = t[3];
        }
        part.indices = {0, 1, 2};
        sources.push_back({j, 0});
    }
    detail::buildRig(model, *raw, sources);
    expect(model.size == Vec3{2, 2, 2} && !animationClips(model).empty() &&
               animationClips(model).front().duration == 4,
           "Rest bounds or clip duration");
    return model;
}

// Independent evaluation walks forward from the first key every time.
// Use a Bezier polygon and de Casteljau reduction for cubic data, without
// reusing production interval selection or the sampler's Hermite polynomial.
std::array<double, 5> expected(const Floats& keys, int node, Path p, float t) {
    int l = 0;
    while (l + 1 < int(keys.size()) && keys[l + 1] <= t)
        ++l;
    const auto interpolation = mode(node, p);
    const int r = (t <= keys[0] || !interpolation || l + 1 == int(keys.size())) ? l : l + 1;
    const double dt = double(keys[r]) - keys[l], u = dt ? (double(t) - keys[l]) / dt : 0.;
    auto mix = [u](double x, double y) { return (1 - u) * x + u * y; };
    std::array<double, 5> out{};
    if (p == turnZ && interpolation == 1) {
        // Along the same axis with less than a half turn between keys,
        // shortest-arc SLERP is linear in angle, even for opposite quaternion signs.
        out[0] = mix(angle(node, l), angle(node, r));
        return out;
    }
    for (int k = 0; k < width(node, p); ++k) {
        const double a = component(node, p, l, k), b = component(node, p, r, k);
        if (interpolation == 2 && dt) {
            const double q = a + dt * component(node, p, l, k, 1) / 3;
            const double z = b - dt * component(node, p, r, k, -1) / 3;
            const double mid = mix(q, z);
            out[k] = mix(mix(mix(a, q), mid), mix(mid, mix(z, b)));
        } else
            out[k] = mix(a, b);
    }
    if (p == turnZ)
        out[0] = 2 * std::atan2(out[2], out[3]);
    return out;
}
void compare(float seen, double ref, int node, float t, const char* field) {
    const double delta = std::abs(seen - ref);
    if (!(delta <= tolerance)) {
        std::cerr << std::setprecision(10) << "At " << t << " node " << node << " " << field << " expected "
                  << ref << " got " << seen << '\n';
        throw std::runtime_error("Analytic geometry mismatch");
    }
    peakError = std::max(peakError, delta);
    ++compared;
}
void verify(const Pose& pose, const Clocks& clocks, float time) {
    expect(pose.vertices.size() == nodeCount, "Pose node count");
    Triple lo{10, 10, 10}, hi{-10, -10, -10};
    for (int i = 0; i < nodeCount; ++i) {
        auto move = expected(clocks[0], i, moveXYZ, time);
        auto size = expected(clocks[1], i, scaleXYZ, time);
        auto weights = expected(clocks[2], i, morph, time);
        const double radians = expected(clocks[0], i, turnZ, time)[0];
        const double cs = std::cos(radians), sn = std::sin(radians);
        Triple offset{};
        for (int j = 0; j < width(i, morph); ++j)
            for (int k = 0; k < 3; ++k)
                offset[k] += shift(j)[k] * weights[j];
        const double norm = std::hypot(1 / size[1], 1 / size[2]);
        const Triple normal{sn / size[1] / norm, -cs / size[1] / norm, -1 / size[2] / norm};
        const Triple tangent{cs, sn, 0};
        expect(pose.vertices[i].size() == 3, "Triangle vertex count");
        for (int j = 0; j < 3; ++j) {
            const auto& v = pose.vertices[i][j];
            const auto& base = corners[j];
            const double x = (base[0] + offset[0]) * size[0], y = (base[1] + offset[1]) * size[1];
            // Centered rest extents of two in each axis, with glTF Z reflected.
            const Triple position{.5 * (cs * x - sn * y + move[0]), .5 * (sn * x + cs * y + move[1]),
                                  -.5 * ((base[2] + offset[2]) * size[2] + move[2])};
            for (int k = 0; k < 3; ++k) {
                compare(v.position[k], position[k], i, time, "position");
                compare(v.normal[k], normal[k], i, time, "normal");
                compare(v.tangent[k], tangent[k], i, time, "tangent");
                lo[k] = std::min(lo[k], position[k]);
                hi[k] = std::max(hi[k], position[k]);
            }
            compare(v.handedness, -1, i, time, "handedness");
        }
    }
    for (int i = 0; i < 3; ++i) {
        compare(pose.min[i], lo[i], -1, time, "minimum");
        compare(pose.max[i], hi[i], -1, time, "maximum");
    }
}
// Hash ordered binary32 components, never structure padding or addresses.
// Exact fingerprints compare like-for-like binaries on one platform. The
// analytic tolerance allows 2e-5 in unit-bounds geometry for float TRS,
// normalized quaternion, trigonometric and normal-frame rounding.
uint64_t fingerprint(const Pose& p, uint64_t h = seed) {
    auto add = [&](float x) { h = (h ^ std::bit_cast<uint32_t>(x)) * 1099511628211ull; };
    auto vector = [&](Vec3 v) {
        add(v.x);
        add(v.y);
        add(v.z);
    };
    for (const auto& mesh : p.vertices)
        for (const auto& v : mesh) {
            vector(v.position);
            vector(v.normal);
            vector(v.tangent);
            add(v.handedness);
        }
    vector(p.min);
    vector(p.max);
    return h;
}

void correctness(const Model& shared, const Model& split, const Clocks& clocks, bool dense) {
    uint64_t digest = seed;
    Pose p, q;
    int poses = 0;
    auto sample = [&](Animation a, double seconds, float local) {
        expect(samplePose(shared, a, seconds, p) && samplePose(split, a, seconds, q), "Missing sampled pose");
        verify(p, clocks, local);
        const auto h = fingerprint(p);
        expect(h == fingerprint(q), "Splitting identical timestamps changed the pose bits");
        digest = fingerprint(p, digest);
        ++poses;
        return h;
    };
    const Animation once{0, 1, 0, false}, loop{0, 1, 0, true};
    std::vector<float> times{0, .03125f, .35f, .6875f, 1.0625f, 1.8f, 3.5f, 4};
    if (!dense) {
        for (const auto& clock : clocks)
            for (float t : clock) {
                times.push_back(std::nextafter(t, -1.f));
                times.push_back(t);
                times.push_back(std::nextafter(t, 5.f));
            }
    } else {
        // Deliberately cross many key intervals and alternate exact keys with interiors.
        for (int j = 0; j < 64; ++j)
            times.push_back(float((j * 479) % 1024) / 256);
    }
    for (float t : times) {
        const float local = std::clamp(t, 0.f, 4.f);
        const auto direct = sample(once, t, local);
        const auto replay = sample({dense ? 0 : 1, 1, 0, false}, t, local);
        expect(direct == replay, "Reordering channels or repeating a sample changed geometry");
    }
    for (auto it = times.rbegin(); it != times.rend(); ++it)
        sample(once, *it, std::clamp(*it, 0.f, 4.f));
    const auto first = sample(once, .3125, .3125f);
    sample(once, 3.9453125, 3.9453125f);
    expect(first == sample(once, .3125, .3125f), "A/B/A seek retained a stale interval");
    sample(loop, -.25, 3.75f);
    sample(loop, std::nextafter(4.f, 0.f), std::nextafter(4.f, 0.f));
    sample(loop, std::nextafter(4., 0.), 0); // Double neighbor rounds to the excluded float endpoint.
    sample(loop, 4, 0);
    sample(loop, 8.25, .25f);
    sample({0, -.5f, 3.5f, true}, 1.25, 2.875f);
    sample({0, -1, 0, true}, .25, 3.75f);
    sample({0, 0, 2, false}, 9000, 2);
    std::cout << (dense ? "Dense" : "Mixed") << " verified " << poses << " query pairs, geometry 0x"
              << std::hex << digest << std::dec << '\n';
}

void benchmark(const Model& shared, const Model& split) {
    // Each reported value is a batch mean over 64 fresh CPU poses. Alternate
    // trial order and keep GLB creation, sampling checks, hashing and I/O out
    // of timed regions. This measures complete poses, not isolated lookups.
    constexpr int batch = 64, runs = 81;
    using Clock = std::chrono::steady_clock;
    std::array<std::array<double, runs>, 2> us{};
    std::array<std::array<Pose, batch>, 2> out{};
    std::array<uint64_t, 2> hash{seed, seed};
    const Animation a{0, 1, 0, false};
    for (int run = -4; run < runs; ++run) {
        std::array<double, batch> seconds{};
        for (int k = 0; k < batch; ++k)
            seconds[k] = (((run + 4) * batch + k) * 6151 % 8192 + .5) / 2048;
        for (int j = 0; j < 2; ++j) {
            const int side = (run + 4 + j) % 2;
            const auto& model = side ? split : shared;
            const auto start = Clock::now();
            for (int k = 0; k < batch; ++k)
                samplePose(model, a, seconds[k], out[side][k]);
            const auto stop = Clock::now();
            if (run < 0)
                continue;
            us[side][run] = std::chrono::duration<double, std::micro>(stop - start).count() / batch;
            for (const auto& pose : out[side])
                hash[side] = fingerprint(pose, hash[side]);
        }
        expect(hash[0] == hash[1], "Timed batches disagreed on geometry");
    }
    std::cout
        << "128 tracks, 513 keys, 32 nodes, 96 vertices. 4 warm-up and 81 measured batches of 64 poses.\n";
    for (int side : {0, 1}) {
        auto& dt = us[side];
        std::sort(dt.begin(), dt.end());
        std::cout << (side ? "128 distinct inputs" : "1 shared input") << " median " << dt[40]
                  << " us/pose, p95 " << dt[76] << " us/pose, retained " << rigBytes(side ? split : shared)
                  << " bytes, geometry 0x" << std::hex << hash[side] << std::dec << '\n';
    }
}
void run(bool dense) {
    Clocks clocks;
    if (dense) {
        for (int j = 0; j <= 512; ++j)
            clocks[0].push_back(j / 128.f);
        clocks[1] = clocks[0];
    } else {
        clocks[0] = {0, .0625f, .375f, .75f, 1, 1.5f, 2.625f, 3.5f, 4};
        clocks[1] = {.125f, .25f, .9375f, 1.875f, 3.625f};
    }
    clocks[2] = clocks[0];
    const auto shared = readGLB(makeGLB(clocks, true, dense), dense ? 1 : 3);
    const auto split = readGLB(makeGLB(clocks, false, dense), channelCount);
    correctness(shared, split, clocks, dense);
    if (dense)
        benchmark(shared, split);
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--benchmark")) {
        std::cerr << "Usage: test-qa-rig-intervals [--benchmark]\n";
        return 2;
    }
    try {
        run(false);
        if (argc == 2)
            run(true);
        std::cout << rigchecks::checks << " checks, " << compared
                  << " analytic components, peak absolute error " << peakError << ", aggregate GLB bytes "
                  << fixtureBytes << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Rig intervals failed after " << compared << " components. " << e.what() << '\n';
        return 1;
    }
}
