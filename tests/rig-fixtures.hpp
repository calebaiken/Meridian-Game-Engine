#pragma once

#include "engine/rig.hpp"
#include "engine/files.hpp"
#include "vendor/json.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <span>

namespace rigchecks {
using namespace meridian;
using Json = nlohmann::json;
using Floats = std::vector<float>;
int checks = 0;
void expect(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
    ++checks;
}
template <class F> void reject(F f, const char* msg) {
    try {
        f();
    } catch (const std::exception&) {
        ++checks;
        return;
    }
    throw std::runtime_error(msg);
}
void close(double a, double b, const char* msg, double eps = 1e-5) {
    if (!(std::abs(a - b) <= eps))
        throw std::runtime_error(std::string(msg) + " expected " + std::to_string(b) + " got " +
                                 std::to_string(a));
    ++checks;
}
void position(const Pose& pose, int vertex, Vec3 p) {
    auto v = pose.vertices.at(0).at(vertex).position;
    close(v.x, p.x, "Vertex x");
    close(v.y, p.y, "Vertex y");
    close(v.z, p.z, "Vertex z", 5e-4);
}
struct Builder {
    Json doc = {{"asset", {{"version", "2.0"}}},
                {"meshes", Json::array({{{"primitives", Json::array({Json::object()})}}})},
                {"nodes", Json::array({{{"mesh", 0}}})},
                {"scenes", Json::array({{{"nodes", {0}}}})},
                {"scene", 0}};
    std::vector<uint8_t> data;
    Json& prim() { return doc["meshes"][0]["primitives"][0]; }
    int view(const void* raw, size_t n) {
        auto& views = doc["bufferViews"];
        views.push_back({{"buffer", 0}, {"byteOffset", data.size()}, {"byteLength", n}});
        auto p = static_cast<const uint8_t*>(raw);
        data.insert(data.end(), p, p + n);
        while (data.size() % 4)
            data.push_back(0);
        return int(views.size()) - 1;
    }
    static std::string type(int width) {
        return width == 16 ? "MAT4" : width == 1 ? "SCALAR" : ("VEC" + std::to_string(width));
    }
    int floats(const Floats& v, int width) {
        int i = view(v.data(), v.size() * 4);
        auto& a = doc["accessors"];
        a.push_back(
            {{"bufferView", i}, {"componentType", 5126}, {"count", v.size() / width}, {"type", type(width)}});
        return int(a.size()) - 1;
    }
    int bytes(const std::vector<uint8_t>& v, bool normalized = false) {
        int i = view(v.data(), v.size());
        auto& a = doc["accessors"];
        a.push_back({{"bufferView", i},
                     {"componentType", 5121},
                     {"count", v.size() / 4},
                     {"type", "VEC4"},
                     {"normalized", normalized}});
        return int(a.size()) - 1;
    }
    int sparse(int index, const Floats& delta) {
        uint8_t v = uint8_t(index);
        int ids = view(&v, 1), values = view(delta.data(), delta.size() * 4);
        auto& a = doc["accessors"];
        auto s = Json{{"count", 1},
                      {"indices", {{"bufferView", ids}, {"componentType", 5121}}},
                      {"values", {{"bufferView", values}}}};
        a.push_back({{"componentType", 5126},
                     {"type", "VEC3"},
                     {"count", 3},
                     {"sparse", s},
                     {"min", {0, 0, 0}},
                     {"max", delta}});
        return int(a.size()) - 1;
    }
    Builder(bool frame = true) {
        int pos = floats({0, 0, 0, 2, 0, 0, 0, 2, 0}, 3);
        doc["accessors"][pos]["min"] = {0, 0, 0};
        doc["accessors"][pos]["max"] = {2, 2, 0};
        prim()["attributes"]["POSITION"] = pos;
        if (frame) {
            prim()["attributes"]["NORMAL"] = floats({0, 0, 1, 0, 0, 1, 0, 0, 1}, 3);
            prim()["attributes"]["TANGENT"] = floats({1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1}, 4);
        }
    }
    int track(const std::string& name, int node, const std::string& property, const Floats& times,
              const Floats& values, const std::string& mode = "LINEAR", int append = -1) {
        int input = floats(times, 1);
        doc["accessors"][input]["min"] = Json::array({times.front()});
        doc["accessors"][input]["max"] = Json::array({times.back()});
        int output = floats(values, property == "weights" ? 1 : property == "rotation" ? 4 : 3);
        auto& clips = doc["animations"];
        if (append < 0) {
            clips.push_back({{"name", name}});
            append = int(clips.size()) - 1;
        }
        auto& c = clips[append];
        auto& samplers = c["samplers"];
        c["channels"].push_back(
            {{"sampler", samplers.size()}, {"target", {{"node", node}, {"path", property}}}});
        samplers.push_back({{"input", input}, {"output", output}, {"interpolation", mode}});
        return append;
    }
    void save(const fs::path& file) {
        doc["buffers"] = Json::array({{{"byteLength", data.size()}}});
        std::string json = doc.dump();
        while (json.size() % 4)
            json.push_back(' ');
        uint32_t h[] = {0x46546c67, 2, uint32_t(28 + json.size() + data.size()), uint32_t(json.size()),
                        0x4e4f534a};
        uint32_t b[] = {uint32_t(data.size()), 0x004e4942};
        std::vector<uint8_t> bytes;
        auto append = [&](const void* ptr, size_t n) {
            auto p = static_cast<const uint8_t*>(ptr);
            bytes.insert(bytes.end(), p, p + n);
        };
        append(h, sizeof(h));
        append(json.data(), json.size());
        append(b, sizeof(b));
        append(data.data(), data.size());
        publish(file, bytes.data(), bytes.size());
    }
};
struct Temp {
    fs::path folder;
    int version = 0;
    Temp() {
        const auto root = fs::temp_directory_path();
        const auto seed = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
        // Keep the test root short on Windows. Exclusive creation separates
        // simultaneous test processes even when they read the same clock.
        for (unsigned attempt = 0; attempt < 32; ++attempt) {
            folder = root / ("meridian-rig-" + std::to_string((seed + attempt) % 1'000'000));
            if (fs::create_directory(folder))
                return;
        }
        throw std::runtime_error("Temporary directory collision");
    }
    std::string write(Builder b) {
        auto file = folder / (std::to_wstring(++version) + L".glb");
        b.save(file);
        return utf8(file.wstring());
    }
    Model load(Builder b) { return loadModel(write(std::move(b))); }
    ~Temp() {
        std::error_code ec;
        for (int i = 1; i <= version; ++i)
            fs::remove(folder / (std::to_wstring(i) + L".glb"), ec);
        fs::remove(folder, ec);
    }
};
Builder hierarchy() {
    Builder b;
    b.doc["nodes"][0]["translation"] = {1, 0, 0};
    b.doc["nodes"].push_back({{"children", {0}}, {"translation", {5, 2, 3}}});
    b.doc["scenes"][0]["nodes"] = {1};
    b.track("Slide", 0, "translation", {0, 2}, {1, 0, 0, 3, 0, 0});
    b.track("Pause", 0, "translation", {0, .5f, 2}, {1, 0, 0, 3, 0, 0, 2, 0, 0}, "STEP");
    b.track("Ease", 0, "translation", {0, 2}, {0, 0, 0, 1, 0, 0, 4, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0},
            "CUBICSPLINE");
    constexpr float r = .7071067812f;
    b.track("Pivot", 1, "rotation", {0, 2}, {0, 0, 0, 1, 0, 0, -r, -r});
    b.track("Spline pivot", 1, "rotation", {0, 2},
            {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0}, "CUBICSPLINE");
    b.track("Delayed", 0, "translation", {1, 2}, {2, 0, 0, 3, 0, 0});
    b.track("Lift", 0, "translation", {0, 2}, {1, 0, 0, 1, 0, 1});
    b.track("Travel", 0, "translation", {0, 2}, {1, 0, 0, 17, 0, 0});
    return b;
}

Builder skin(bool normals = true, bool invalidIndex = false) {
    Builder b(normals);
    b.doc["nodes"][0]["translation"] = {100, 0, 0};
    b.doc["nodes"][0]["skin"] = 0;
    b.doc["nodes"].push_back({{"translation", {1, 0, 0}}});
    b.doc["nodes"].push_back({{"children", {1}}, {"translation", {3, 0, 0}}});
    b.doc["scenes"][0]["nodes"] = {0, 2};
    int ib = b.floats(
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -3, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -4, 0, 0, 1},
        16);
    b.doc["skins"] = Json::array({{{"joints", {2, 1}}, {"inverseBindMatrices", ib}}});
    auto& attrs = b.prim()["attributes"];
    attrs["JOINTS_0"] = b.bytes({0, 0, 0, 0, uint8_t(invalidIndex ? 2 : 1), 0, 0, 0, 0, 0, 0, 0});
    attrs["WEIGHTS_0"] = b.bytes({255, 0, 0, 0, 255, 0, 0, 0, 64, 0, 0, 0}, true);
    attrs["JOINTS_1"] = b.bytes({0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0});
    attrs["WEIGHTS_1"] = b.bytes({0, 0, 0, 0, 0, 0, 0, 0, 191, 0, 0, 0}, true);
    if (normals) {
        constexpr float n = .7071067812f;
        attrs["NORMAL"] = b.floats({n, n, 0, n, n, 0, n, n, 0}, 3);
        attrs["TANGENT"] = b.floats({n, -n, 0, 1, n, -n, 0, 1, n, -n, 0, 1}, 4);
    }
    b.track("Child", 1, "translation", {0, 1}, {1, 0, 0, 1, 2, 0});
    b.track("Root", 2, "translation", {0, 1}, {3, 0, 0, 5, 0, 0});
    b.track("Anisotropy", 1, "scale", {0, 1}, {1, 1, 1, 2, 1, 1});
    int combined = b.track("Pivot", 1, "translation", {0, 1}, {1, 0, 0, 1, 2, 0});
    constexpr float r = .7071067812f;
    b.track("", 1, "rotation", {0, 1}, {0, 0, 0, 1, 0, 0, r, r}, "LINEAR", combined);
    return b;
}
Builder morph() {
    Builder b;
    int first = b.sparse(0, {0, 2, 0});
    int second = b.sparse(2, {4, 0, 0});
    int normal = b.floats({0, 1, -1, 0, 0, 0, 0, 0, 0}, 3);
    int tangent = b.floats({-1, 0, 1, 0, 0, 0, 0, 0, 0}, 3);
    b.prim()["targets"] = Json::array(
        {{{"POSITION", first}, {"NORMAL", normal}, {"TANGENT", tangent}}, {{"POSITION", second}}});
    b.doc["meshes"][0]["weights"] = {.25, 0};
    b.doc["nodes"][0]["weights"] = {0, 0};
    b.track("Sparse", 0, "weights", {0, 2}, {0, 0, 1, .5f});
    b.track("Spline", 0, "weights", {0, 2}, {0, 0, 0, 0, 2, 0, 0, 0, 1, 1, 0, 0}, "CUBICSPLINE");
    return b;
}
} // namespace rigchecks
