#pragma once
#include "rig-fixtures.hpp"

namespace crossfade {
inline void tint(rigchecks::Builder& b, int clip, int material, int input, const rigchecks::Floats& rgba) {
    const auto path = "/materials/" + std::to_string(material) + "/pbrMetallicRoughness/baseColorFactor";
    rigchecks::Json target = {{"path", "pointer"}};
    target["extensions"]["KHR_animation_pointer"]["pointer"] = path;
    auto& a = b.doc["animations"][clip];
    auto& samplers = a["samplers"];
    a["channels"].push_back({{"sampler", samplers.size()}, {"target", target}});
    samplers.push_back({{"input", input}, {"output", b.floats(rgba, 4)}, {"interpolation", "LINEAR"}});
}

// Opaque 2 m right triangle. Normalized vertices (-.5,-.5),(.5,-.5),(-.5,.5)
// move along X by -.5+t/4 for West or +.5-t/4 for East in clip-local seconds.
// RGBA is (1,.125+t/8,0,1) or (0,.375+t/2,1,1), all factors linear.
inline rigchecks::Builder triangle() {
    using rigchecks::Json;
    rigchecks::Builder b;
    b.doc["extensionsUsed"] = {"KHR_animation_pointer", "KHR_materials_unlit"};
    b.prim()["material"] = 0;
    auto& m = b.doc["materials"][0];
    m["doubleSided"] = true;
    m["extensions"]["KHR_materials_unlit"] = Json::object();
    m["pbrMetallicRoughness"]["baseColorFactor"] = {.25, .5, .75, 1};
    b.track("West", 0, "translation", {0, 2}, {-1, 0, 0, 0, 0, 0});
    b.track("East", 0, "translation", {0, 1}, {1, 0, 0, .5f, 0, 0});
    const auto input = [&](int i) { return b.doc["animations"][i]["samplers"][0]["input"].get<int>(); };
    tint(b, 0, 0, input(0), {1, .125f, 0, 1, 1, .375f, 0, 1});
    tint(b, 1, 0, input(1), {0, .375f, 1, 1, 0, .875f, 1, 1});
    return b;
}
} // namespace crossfade
