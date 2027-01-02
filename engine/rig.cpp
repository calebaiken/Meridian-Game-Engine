#include "engine/rig.hpp"
#include "vendor/cgltf.h"
#include "engine/color_target.hpp"
#include "vendor/json.hpp"
#include <DirectXMath.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace meridian {
using namespace DirectX;
namespace animation_detail {
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
struct Budget {
    uint64_t bytes = 0;
    static constexpr uint64_t limit = 384ull << 20;
    void reserve(size_t n, size_t stride) {
        require(n <= (limit - bytes) / stride, "GLB animation data exceeds 384 MiB");
        bytes += n * stride;
    }
};
XMVECTOR xyz(Vec3 v) {
    return XMVectorSet(v.x, v.y, v.z, 0);
}
Vec3 vec(FXMVECTOR v) {
    require(!XMVector3IsNaN(v) && !XMVector3IsInfinite(v), "Nonfinite rig vertex");
    return {XMVectorGetX(v), XMVectorGetY(v), XMVectorGetZ(v)};
}
XMVECTOR unit(FXMVECTOR a, FXMVECTOR fallback) {
    float d = XMVectorGetX(XMVector3LengthSq(a));
    return d > 1e-28f && std::isfinite(d) ? XMVector3Normalize(a) : fallback;
}
XMVECTOR quaternion(FXMVECTOR q) {
    float d = XMVectorGetX(XMVector4LengthSq(q));
    require(std::isfinite(d) && d > 1e-20f, "Degenerate animation quaternion");
    return XMQuaternionNormalize(q);
}
void checkMatrix(FXMMATRIX m) {
    require(!XMMatrixIsNaN(m) && !XMMatrixIsInfinite(m), "Nonfinite GLB joint transform");
}

// Access sparse values in their own tightly packed view. A base accessor may
// have a larger interleaved stride which does not apply to the sparse deltas.
struct Reader {
    cgltf_accessor base{}, sparse{};
    std::vector<uint32_t> indices;
    unsigned width = 0;
    explicit Reader(const cgltf_accessor& a) : base(a), width(unsigned(cgltf_num_components(a.type))) {
        if (!a.is_sparse)
            return;
        base.is_sparse = 0;
        const auto& sp = a.sparse;
        require(sp.count <= a.count && sp.count <= 16'000'000, "Excessive sparse accessor");
        cgltf_accessor index{};
        index.type = cgltf_type_scalar;
        index.component_type = sp.indices_component_type;
        index.buffer_view = sp.indices_buffer_view;
        index.offset = sp.indices_byte_offset;
        index.count = sp.count;
        index.stride = cgltf_component_size(index.component_type);
        sparse = base;
        sparse.buffer_view = sp.values_buffer_view;
        sparse.offset = sp.values_byte_offset;
        sparse.count = sp.count;
        sparse.stride = cgltf_calc_size(a.type, a.component_type);
        indices.reserve(sp.count);
        for (size_t i = 0; i < sp.count; ++i) {
            auto k = cgltf_accessor_read_index(&index, i);
            require(k < a.count && (i == 0 || k > indices.back()), "Invalid sparse indices");
            indices.push_back(uint32_t(k));
        }
    }
    void checkDecoded(float* values, size_t count) const {
        // cgltf divides signed integers by 127 or 32767. The extra negative
        // code in each format also denotes exactly -1 in glTF.
        const bool snorm = base.normalized && (base.component_type == cgltf_component_type_r_8 ||
                                               base.component_type == cgltf_component_type_r_16);
        for (size_t i = 0; i < count; ++i) {
            require(std::isfinite(values[i]), "Nonfinite GLB animation value");
            if (snorm)
                values[i] = std::clamp(values[i], -1.f, 1.f);
        }
    }
    void read(size_t index, float* out) const {
        auto* a = &base;
        if (!indices.empty()) {
            auto it = std::lower_bound(indices.begin(), indices.end(), index);
            if (it != indices.end() && *it == index) {
                index = it - indices.begin();
                a = &sparse;
            }
        }
        require(index < a->count && cgltf_accessor_read_float(a, index, out, width),
                "Unsupported GLB animation channel");
        checkDecoded(out, width);
    }
    void unpack(std::vector<float>& values, Budget& b) const {
        b.reserve(base.count, width * sizeof(float));
        values.resize(base.count * width);
        // Contiguous float animation streams dominate large multi-bone clips.
        if (indices.empty()) {
            require(cgltf_accessor_unpack_floats(&base, values.data(), values.size()) == values.size(),
                    "Invalid GLB animation samples");
            checkDecoded(values.data(), values.size());
            return;
        }
        for (size_t i = 0; i < base.count; ++i)
            read(i, values.data() + i * width);
    }
};

struct TRS {
    XMFLOAT3 translation{}, scale{1, 1, 1};
    XMFLOAT4 rotation{0, 0, 0, 1};
};
struct Node {
    XMFLOAT4X4 local{};
    uint32_t parent = UINT32_MAX, weightOffset = 0, weightCount = 0;
    bool matrix = false;
};
struct Joint {
    uint32_t node;
    XMFLOAT4X4 inverseBind;
};
struct Influence {
    uint32_t joint;
    float weight;
};
struct Deltas {
    // Sparse accessors with an implicit zero base retain only the changed
    // vertices. The empty index vector denotes a dense range in mesh order.
    std::vector<Vec3> values;
    std::vector<uint32_t> indices;
};
struct Morph {
    Deltas position, normal, tangent;
};
struct Part {
    uint32_t node = 0, nextMaterialPart = UINT32_MAX;
    std::vector<Vertex> local;
    std::vector<uint32_t> starts; // one range per vertex, then a sentinel
    std::vector<Influence> weights;
    std::vector<Morph> targets;
    std::vector<uint32_t> normalIndices;
};
struct Track {
    uint32_t target, width; // Node index or first visible part using an animated material.
    cgltf_animation_path_type path;
    cgltf_interpolation_type interpolation;
    std::shared_ptr<const std::vector<float>> times;
    std::vector<float> values;
};
struct Clip {
    std::vector<Track> tracks;
};
using BaseColor = std::array<float, 4>;
struct ColorBind {
    Vec3 min, max;
    // The renderer retains the rig after releasing imported CPU materials.
    std::vector<BaseColor> colors;
};
struct PoseState {
    std::vector<TRS> trs;
    std::vector<float> weights, incomingWeights;
    enum : uint8_t { transform = 1, morph = 2 };
    // Bits above the two initialized flags mark the incoming clip's tracks.
    static uint8_t incoming(cgltf_animation_path_type path) { return uint8_t(2u << unsigned(path)); }
    std::vector<uint8_t> changed;
    std::vector<XMMATRIX> world, palette;

    static PoseState& acquire(PoseWorkspace& workspace) {
        if (!workspace.state)
            workspace.state = std::make_unique<PoseState>();
        return *workspace.state;
    }
};
} // namespace animation_detail
using namespace animation_detail;

PoseWorkspace::PoseWorkspace() noexcept = default;
PoseWorkspace::~PoseWorkspace() = default;
PoseWorkspace::PoseWorkspace(PoseWorkspace&&) noexcept = default;
PoseWorkspace& PoseWorkspace::operator=(PoseWorkspace&&) noexcept = default;
void PoseWorkspace::clear() noexcept {
    state.reset();
}
uint64_t PoseWorkspace::bytes() const noexcept {
    if (!state)
        return 0;
    return state->trs.capacity() * sizeof(TRS) +
           (state->weights.capacity() + state->incomingWeights.capacity()) * sizeof(float) +
           state->changed.capacity() * sizeof(uint8_t) +
           (state->world.capacity() + state->palette.capacity()) * sizeof(XMMATRIX);
}

// One immutable rig per imported asset. The local vertex pools are completely
// independent of cgltf's storage and of decoded material textures.
struct Rig {
    std::vector<Node> nodes;
    std::vector<TRS> rest;
    std::vector<uint32_t> order;
    std::vector<float> defaultWeights;
    std::vector<Joint> joints;
    std::vector<Part> parts;
    std::vector<Clip> clips;
    std::vector<ClipInfo> info;
    std::unique_ptr<ColorBind> colorBind;
    XMFLOAT4X4 toModel{};
    Budget budget;
};

namespace animation_detail {
uint32_t indexOf(const cgltf_data& data, const cgltf_node* node) {
    require(node != nullptr, "Missing GLB animation node");
    return uint32_t(cgltf_node_index(&data, node));
}
void readNodes(Rig& rig, const cgltf_data& data) {
    auto count = data.nodes_count;
    require(count > 0 && count <= 131072, "GLB rig exceeds 131072 nodes");
    rig.budget.reserve(count, sizeof(Node) + sizeof(TRS) + sizeof(uint32_t));
    rig.nodes.resize(count);
    rig.rest.resize(count);
    rig.order.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& src = data.nodes[i];
        auto& node = rig.nodes[i];
        auto& trs = rig.rest[i];
        node.matrix = src.has_matrix != 0;
        if (src.parent)
            node.parent = indexOf(data, src.parent);
        else
            rig.order.push_back(i);
        cgltf_node_transform_local(&src, &node.local.m[0][0]);
        checkMatrix(XMLoadFloat4x4(&node.local));
        if (src.has_translation)
            std::memcpy(&trs.translation, src.translation, sizeof(trs.translation));
        if (src.has_scale)
            std::memcpy(&trs.scale, src.scale, sizeof(trs.scale));
        if (src.has_rotation) {
            std::memcpy(&trs.rotation, src.rotation, sizeof(trs.rotation));
            XMStoreFloat4(&trs.rotation, quaternion(XMLoadFloat4(&trs.rotation)));
        }
        if (src.mesh && src.mesh->primitives_count) {
            auto n = src.mesh->primitives[0].targets_count;
            require(n <= 1024, "GLB primitive exceeds 1024 morph targets");
            node.weightOffset = uint32_t(rig.defaultWeights.size());
            node.weightCount = uint32_t(n);
            rig.budget.reserve(n, sizeof(float));
            const auto* initial = src.weights ? src.weights : src.mesh->weights;
            if (initial)
                require((src.weights ? src.weights_count : src.mesh->weights_count) == n,
                        "Incomplete GLB morph weights");
            for (size_t j = 0; j < n; ++j) {
                float value = initial ? initial[j] : 0;
                require(std::isfinite(value), "Invalid morph weight");
                rig.defaultWeights.push_back(value);
            }
        }
    }
    // Breadth first avoids recursion on deeply nested authoring hierarchies.
    for (size_t i = 0; i < rig.order.size(); ++i) {
        auto& n = data.nodes[rig.order[i]];
        for (size_t j = 0; j < n.children_count; ++j) {
            require(rig.order.size() < count, "Invalid GLB node hierarchy");
            rig.order.push_back(indexOf(data, n.children[j]));
        }
    }
    require(rig.order.size() == count, "Cyclic GLB node hierarchy");
}
std::vector<uint32_t> readSkins(Rig& rig, const cgltf_data& data) {
    std::vector<uint32_t> offsets;
    if (!data.skins_count)
        return offsets;
    std::vector<uint32_t> roots(rig.nodes.size()), lastSkin(rig.nodes.size(), UINT32_MAX);
    for (auto node : rig.order) {
        auto parent = rig.nodes[node].parent;
        roots[node] = parent == UINT32_MAX ? node : roots[parent];
    }
    offsets.reserve(data.skins_count);
    for (size_t i = 0; i < data.skins_count; ++i) {
        auto& src = data.skins[i];
        require(src.joints_count > 0 && src.joints_count <= 65536 &&
                    rig.joints.size() + src.joints_count <= 262144,
                "GLB skin joint budget exceeded");
        rig.budget.reserve(src.joints_count, sizeof(Joint));
        offsets.push_back(uint32_t(rig.joints.size()));
        auto* matrices = src.inverse_bind_matrices;
        if (matrices)
            require(matrices->type == cgltf_type_mat4 &&
                        matrices->component_type == cgltf_component_type_r_32f &&
                        matrices->count >= src.joints_count,
                    "Invalid GLB inverse bind matrices");
        Reader read(matrices ? *matrices : cgltf_accessor{});
        for (size_t j = 0; j < src.joints_count; ++j) {
            auto& joint = rig.joints.emplace_back();
            joint.node = indexOf(data, src.joints[j]);
            require(lastSkin[joint.node] != i, "Repeated joint in GLB skin");
            lastSkin[joint.node] = uint32_t(i);
            require(roots[joint.node] == roots[rig.joints[offsets.back()].node],
                    "GLB skin joints must share a common root");
            if (matrices) {
                read.read(j, &joint.inverseBind.m[0][0]);
                const auto& m = joint.inverseBind;
                require(m._14 == 0 && m._24 == 0 && m._34 == 0 && m._44 == 1,
                        "Nonaffine GLB inverse bind matrix");
            } else
                XMStoreFloat4x4(&joint.inverseBind, XMMatrixIdentity());
        }
    }
    return offsets;
}
bool unsignedJointType(cgltf_component_type t) {
    return t == cgltf_component_type_r_8u || t == cgltf_component_type_r_16u;
}
void readInfluences(Rig& rig, Part& part, const cgltf_primitive& prim, const cgltf_skin& skin,
                    uint32_t offset) {
    std::vector<Reader> joints, weights;
    size_t sets = 0;
    for (size_t k = 0; k < prim.attributes_count; k++) {
        auto& a = prim.attributes[k];
        if (a.type == cgltf_attribute_type_joints || a.type == cgltf_attribute_type_weights) {
            require(a.index >= 0 && a.index < 4, "GLB skin supports up to 16 influences per vertex");
            sets = std::max(sets, size_t(a.index) + 1);
        }
    }
    require(sets != 0, "Missing JOINTS_0 / WEIGHTS_0");
    for (int k = 0; k < int(sets); ++k) {
        auto* j = cgltf_find_accessor(&prim, cgltf_attribute_type_joints, k);
        auto* w = cgltf_find_accessor(&prim, cgltf_attribute_type_weights, k);
        require(j && w && j->count == part.local.size() && w->count == part.local.size() &&
                    j->type == cgltf_type_vec4 && unsignedJointType(j->component_type) && !j->normalized &&
                    w->type == cgltf_type_vec4 &&
                    (w->component_type == cgltf_component_type_r_32f ||
                     (unsignedJointType(w->component_type) && w->normalized)),
                "Invalid GLB joint/weight pair");
        joints.emplace_back(*j);
        weights.emplace_back(*w);
    }
    rig.budget.reserve(part.local.size() + 1, sizeof(uint32_t));
    part.starts.reserve(part.local.size() + 1);
    for (size_t i = 0; i < part.local.size(); ++i) {
        part.starts.push_back(uint32_t(part.weights.size()));
        float sum = 0;
        for (size_t k = 0; k < sets; ++k) {
            float js[4], ws[4];
            joints[k].read(i, js);
            weights[k].read(i, ws);
            for (int a = 0; a < 4; ++a) {
                require(js[a] >= 0 && js[a] < skin.joints_count && ws[a] >= 0 && ws[a] <= 1,
                        "Invalid GLB skin index or weight");
                if (ws[a] == 0)
                    continue;
                auto joint = offset + uint32_t(js[a]);
                for (size_t q = part.starts.back(); q < part.weights.size(); ++q)
                    require(part.weights[q].joint != joint, "Repeated nonzero joint weight on one vertex");
                rig.budget.reserve(1, sizeof(Influence));
                part.weights.push_back({joint, ws[a]});
                sum += ws[a];
            }
        }
        require(sum > 1e-12f, "GLB skinned vertex has no positive weights");
        for (size_t k = part.starts.back(); k < part.weights.size(); ++k)
            part.weights[k].weight /= sum;
    }
    part.starts.push_back(uint32_t(part.weights.size()));
}
void readMorphs(Rig& rig, Part& part, const cgltf_primitive& prim) {
    rig.budget.reserve(prim.targets_count, sizeof(Morph));
    part.targets.resize(prim.targets_count);
    for (size_t j = 0; j < prim.targets_count; ++j) {
        auto& dst = part.targets[j];
        const auto& source = prim.targets[j];
        for (size_t k = 0; k < source.attributes_count; ++k) {
            const auto& attribute = source.attributes[k];
            auto* values = attribute.type == cgltf_attribute_type_position  ? &dst.position
                           : attribute.type == cgltf_attribute_type_normal  ? &dst.normal
                           : attribute.type == cgltf_attribute_type_tangent ? &dst.tangent
                                                                            : nullptr;
            if (!values)
                continue;
            auto& src = *attribute.data;
            require(values->values.empty() && src.count == part.local.size() && src.type == cgltf_type_vec3,
                    "Invalid GLB morph target attribute");
            const bool sparse = src.is_sparse && !src.buffer_view;
            const size_t count = sparse ? src.sparse.count : src.count;
            rig.budget.reserve(count, sizeof(Vec3) + (sparse ? sizeof(uint32_t) : 0));
            values->values.resize(count);
            Reader read(src);
            if (sparse) {
                values->indices = std::move(read.indices);
                read = Reader(read.sparse);
            }
            for (size_t i = 0; i < count; ++i) {
                float v[3];
                read.read(i, v);
                values->values[i] = {v[0], v[1], v[2]};
            }
        }
    }
}
void readParts(Rig& rig, Model& model, const cgltf_data& data, std::span<const detail::RigSource> sources) {
    auto offsets = readSkins(rig, data);
    require(sources.size() == model.meshes.size(), "GLB rig part mismatch");
    rig.parts.reserve(sources.size());
    rig.budget.reserve(sources.size(), sizeof(Part));
    if (rig.colorBind) {
        rig.budget.reserve(sources.size(), sizeof(BaseColor));
        rig.colorBind->colors.reserve(sources.size());
    }
    std::map<uint32_t, uint32_t> materialHeads;
    for (size_t i = 0; i < sources.size(); ++i) {
        auto& src = sources[i];
        auto& n = data.nodes[src.node];
        const auto& prim = n.mesh->primitives[src.primitive];
        auto& mesh = model.meshes[i];
        auto& part = rig.parts.emplace_back();
        part.node = src.node;
        if (rig.colorBind) {
            const auto c = mesh.material.color;
            rig.colorBind->colors.push_back({c.x, c.y, c.z, mesh.material.opacity});
        }
        // Link every visible use of a material once, even when several nodes
        // instance the same mesh. Implicit materials have no glTF index.
        if (rig.colorBind && prim.material) {
            auto id = uint32_t(cgltf_material_index(&data, prim.material));
            auto& head = materialHeads.try_emplace(id, UINT32_MAX).first->second;
            part.nextMaterialPart = std::exchange(head, uint32_t(i));
        }
        rig.budget.reserve(mesh.vertices.size(), sizeof(Vertex));
        part.local = std::move(mesh.vertices);
        if (n.skin)
            readInfluences(rig, part, prim, *n.skin, offsets[cgltf_skin_index(&data, n.skin)]);
        readMorphs(rig, part, prim);
        if ((n.skin || !part.targets.empty()) &&
            !cgltf_find_accessor(&prim, cgltf_attribute_type_normal, 0)) {
            rig.budget.reserve(mesh.indices.size(), sizeof(uint32_t));
            part.normalIndices = mesh.indices;
        }
    }
    if (rig.colorBind) {
        // Resolve before releasing cgltf. An off-scene target still contributes
        // its keys to clip duration but has no visible parts to update.
        for (auto& clip : rig.clips) {
            for (auto& track : clip.tracks) {
                if (track.path != cgltf_animation_path_type_pointer)
                    continue;
                auto it = materialHeads.find(track.target);
                track.target = it != materialHeads.end() ? it->second : UINT32_MAX;
            }
        }
    }
}

ClipInfo clipInfo(const cgltf_data& data, size_t index) {
    const auto& clip = data.animations[index];
    std::string name = clip.name ? clip.name : "";
    // cgltf retains the original JSON escapes. Reuse the scene parser for
    // escaped strings, including UTF-16 surrogate pairs, in both metadata APIs.
    if (name.find('\\') != std::string::npos)
        name = nlohmann::json::parse('"' + name + '"').get<std::string>();
    if (name.empty())
        name = "Clip " + std::to_string(index + 1);
    size_t colors = 0;
    for (size_t i = 0; i < clip.channels_count; ++i)
        if (clip.channels[i].target_path == cgltf_animation_path_type_pointer)
            ++colors;
    require(colors <= 4096 && colors <= data.materials_count, "Too many GLB material color channels");
    require(clip.channels_count - colors <= 4 * data.nodes_count, "Too many GLB node animation channels");
    return {std::move(name), 0, uint32_t(colors)};
}
void verifyTime(const cgltf_accessor& t) {
    require(t.type == cgltf_type_scalar && t.component_type == cgltf_component_type_r_32f && t.count > 0 &&
                t.count <= 8'000'000,
            "Invalid GLB animation key times");
}
// Every accepted channel writes a distinct property. Group them once
// in file accessor order so interleaved clocks form contiguous runs. Leave
// cgltf's arrays untouched and allocate nothing for already ordered inputs.
std::vector<uint32_t> channelOrder(const cgltf_animation& clip) {
    bool ordered = true;
    for (size_t i = 0; i < clip.channels_count; ++i) {
        const auto* s = clip.channels[i].sampler;
        require(s && s->input && s->output, "Incomplete GLB animation sampler");
        if (i && s->input < clip.channels[i - 1].sampler->input)
            ordered = false;
    }
    if (ordered)
        return {};
    std::vector<uint32_t> order(clip.channels_count);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const auto* x = clip.channels[a].sampler->input;
        const auto* y = clip.channels[b].sampler->input;
        return x == y ? a < b : x < y;
    });
    return order;
}
void readAnimations(Rig& rig, const cgltf_data& data) {
    rig.budget.reserve(data.animations_count, sizeof(ClipInfo) + sizeof(Clip));
    rig.info.reserve(data.animations_count);
    rig.clips.reserve(data.animations_count);
    std::map<const cgltf_accessor*, std::shared_ptr<const std::vector<float>>> timestamps;
    std::vector<unsigned char> seen(data.nodes_count);
    for (size_t i = 0; i < data.animations_count; ++i) {
        auto& source = data.animations[i];
        auto& info = rig.info.emplace_back(clipInfo(data, i));
        auto& clip = rig.clips.emplace_back();
        rig.budget.reserve(info.name.size(), 1);
        if (info.colorChannels && !rig.colorBind) {
            rig.budget.reserve(1, sizeof(ColorBind));
            rig.colorBind = std::make_unique<ColorBind>();
        }
        // At most four properties per node plus 4096 color channels bound
        // the temporary reorder list to 2 MiB plus 16 KiB.
        const auto order = channelOrder(source);
        rig.budget.reserve(source.channels_count, sizeof(Track));
        clip.tracks.reserve(source.channels_count);
        std::fill(seen.begin(), seen.end(), 0);
        for (size_t k = 0; k < source.channels_count; ++k) {
            const auto& ch = source.channels[order.empty() ? k : order[k]];
            auto& t = clip.tracks.emplace_back();
            const auto& sampler = *ch.sampler;
            t.path = ch.target_path;
            t.interpolation = sampler.interpolation;
            const bool color = t.path == cgltf_animation_path_type_pointer;
            const bool morph = t.path == cgltf_animation_path_type_weights;
            const bool rotation = t.path == cgltf_animation_path_type_rotation;
            const bool cubic = t.interpolation == cgltf_interpolation_type_cubic_spline;
            if (color) {
                t.target = detail::baseColorTarget(ch);
                require(!ch.target_node && t.target < data.materials_count,
                        "Invalid GLB material color target");
                t.width = 4;
            } else {
                require(ch.target_node && t.path >= cgltf_animation_path_type_translation &&
                            t.path <= cgltf_animation_path_type_weights,
                        "Unsupported GLB animation target");
                t.target = indexOf(data, ch.target_node);
                auto flag = uint8_t(1u << unsigned(t.path));
                require(!(seen[t.target] & flag), "Multiple GLB channels target one property");
                seen[t.target] |= flag;
                const auto& node = rig.nodes[t.target];
                require(!node.matrix || morph, "Animation targets a matrix node");
                t.width = morph ? node.weightCount : rotation ? 4u : 3u;
            }
            auto& times = *sampler.input;
            auto& values = *sampler.output;
            verifyTime(times);
            require(!cubic || times.count >= 2, "Cubic animation needs at least two keys");
            require(t.width &&
                        values.type == (morph                 ? cgltf_type_scalar
                                        : (rotation || color) ? cgltf_type_vec4
                                                              : cgltf_type_vec3) &&
                        values.count == (morph ? t.width : 1u) * times.count * (cubic ? 3 : 1),
                    "Incorrect GLB animation output dimensions");
            const bool integer = unsignedJointType(values.component_type) ||
                                 values.component_type == cgltf_component_type_r_8 ||
                                 values.component_type == cgltf_component_type_r_16;
            require(values.component_type == cgltf_component_type_r_32f ||
                        (integer && (color || ((morph || rotation) && values.normalized))),
                    "Invalid animated property encoding");
            // Exporters commonly share a single input accessor across every
            // joint channel. Decode and validate that timeline exactly once.
            auto& shared = timestamps[&times];
            if (!shared) {
                rig.budget.reserve(1, sizeof(std::vector<float>));
                auto keys = std::make_shared<std::vector<float>>();
                Reader(times).unpack(*keys, rig.budget);
                float previous = -1;
                for (float key : *keys) {
                    require(key >= 0 && key > previous, "GLB animation times must be strictly increasing");
                    previous = key;
                }
                shared = std::move(keys);
            }
            t.times = shared;
            Reader(values).unpack(t.values, rig.budget);
            if (color) {
                // Reader checks every component for finiteness. Only value
                // tuples are unit-range factors. Cubic derivatives can be signed.
                for (size_t key = cubic ? 4 : 0; key < t.values.size(); key += cubic ? 12 : 4)
                    for (size_t j = key; j < key + 4; ++j)
                        require(t.values[j] >= 0 && t.values[j] <= 1, "GLB base color key outside [0,1]");
            } else if (rotation) {
                for (size_t j = 0; j < t.times->size(); ++j) {
                    float* q = t.values.data() + (cubic ? 3 * j + 1 : j) * 4;
                    auto value = quaternion(XMVectorSet(q[0], q[1], q[2], q[3]));
                    XMFLOAT4 normalized;
                    XMStoreFloat4(&normalized, value);
                    std::memcpy(q, &normalized, sizeof(normalized));
                }
            }
            info.duration = std::max(info.duration, t.times->back());
        }
    }
}
struct KeyInterval {
    size_t index;
    float dt = 0, u = 0; // Zero duration holds the first or last key.
};
#ifdef MERIDIAN_RIG_INTERVAL_PROBE
thread_local size_t intervalSearches = 0;
#endif
KeyInterval locate(const std::vector<float>& times, float time) {
#ifdef MERIDIAN_RIG_INTERVAL_PROBE
    ++intervalSearches;
#endif
    const auto it = std::upper_bound(times.begin(), times.end(), time);
    if (it == times.begin())
        return {0};
    const size_t i = size_t(it - times.begin() - 1);
    if (it == times.end())
        return {i};
    const float dt = times[i + 1] - times[i];
    return {i, dt, (time - times[i]) / dt};
}
// The importer keeps tracks with the same input adjacent, even when a
// single time array drives both node transforms and material factors.
struct IntervalCursor {
    const std::vector<float>* previous = nullptr;
    KeyInterval keys{};
    const KeyInterval& get(const Track& track, float time) {
        if (previous != track.times.get()) {
            previous = track.times.get();
            keys = locate(*previous, time);
        }
        return keys;
    }
};
void evaluate(const Track& track, const KeyInterval& keys, float* dst) {
    const bool cubic = track.interpolation == cgltf_interpolation_type_cubic_spline;
    const bool step = track.interpolation == cgltf_interpolation_type_step;
    const uint32_t width = track.width;
    const size_t stride = width * (cubic ? 3u : 1u);
    auto value = [&](size_t i) { return track.values.data() + i * stride + (cubic ? width : 0); };
    const size_t i = keys.index;
    if (keys.dt == 0 || step) {
        std::copy_n(value(i), width, dst);
        return;
    }
    const float dt = keys.dt, u = keys.u;
    const float* a = value(i);
    const float* b = value(i + 1);
    if (cubic) {
        // In/out tangents are derivatives in seconds. Hermite's unit
        // interval needs the duration of this particular segment.
        float u2 = u * u, u3 = u2 * u;
        float h00 = 2 * u3 - 3 * u2 + 1, h10 = (u3 - 2 * u2 + u) * dt;
        float h01 = 3 * u2 - 2 * u3, h11 = (u3 - u2) * dt;
        const float* out = a + width;
        const float* in = b - width;
        for (uint32_t j = 0; j < width; ++j)
            dst[j] = h00 * a[j] + h10 * out[j] + h01 * b[j] + h11 * in[j];
        if (track.path == cgltf_animation_path_type_rotation) {
            auto normal = quaternion(XMVectorSet(dst[0], dst[1], dst[2], dst[3]));
            XMFLOAT4 q;
            XMStoreFloat4(&q, normal);
            std::memcpy(dst, &q, sizeof(q));
        }
    } else if (track.path == cgltf_animation_path_type_rotation) {
        const auto qa = XMVectorSet(a[0], a[1], a[2], a[3]), qb = XMVectorSet(b[0], b[1], b[2], b[3]);
        XMFLOAT4 q;
        XMStoreFloat4(&q, quaternion(XMQuaternionSlerp(qa, qb, u)));
        std::memcpy(dst, &q, sizeof(q));
    } else {
        for (uint32_t j = 0; j < width; ++j)
            dst[j] = std::lerp(a[j], b[j], u);
    }
}
// Float times and derivatives multiply exactly in double. Since the times
// are ordered and nonnegative, FastTwoDiff recovers each product difference's
// low part. It can matter when very large opposing slopes nearly cancel.
double colorSlopes(double start, double time, double end, double outgoing, double incoming) {
    const double a = end * outgoing, b = time * outgoing;
    const double c = time * incoming, d = start * incoming;
    const double out = a - b, in = c - d;
    const double outLow = (a - out) - b, inLow = (c - in) - d;
    return (out - in) + (outLow - inLow);
}
void applyColor(const Rig& rig, const Track& track, const KeyInterval& keys, float time,
                std::span<BaseColor> colors, float weight, bool incoming) {
    if (track.target == UINT32_MAX)
        return;
    BaseColor rgba;
    if (track.interpolation == cgltf_interpolation_type_cubic_spline && keys.dt > 0) {
        // Use the same float playback clock, but form the two Hermite
        // contributions separately in double. Large finite derivatives can
        // cancel exactly, even when either term would overflow a float.
        const auto& times = *track.times;
        const double start = times[keys.index], end = times[keys.index + 1];
        const double left = time - start, right = end - time;
        const double dt = left + right, u = left / dt, v = right / dt;
        const double h0 = (1 + 2 * u) * v * v, h1 = (1 + 2 * v) * u * u;
        const float* a = track.values.data() + 12 * keys.index + 4;
        const float* b = a + 12;
        const float* outTangent = a + 4;
        const float* inTangent = b - 4;
        for (size_t i = 0; i < rgba.size(); ++i) {
            const double endpoints = h0 * a[i] + h1 * b[i];
            const double slopes = u * v * colorSlopes(start, time, end, outTangent[i], inTangent[i]);
            const double value = endpoints + slopes;
            require(std::isfinite(value), "Nonfinite GLB color interpolation");
            rgba[i] = float(std::clamp(value, 0., 1.));
        }
    } else {
        evaluate(track, keys, rgba.data());
    }
    if (weight > 0) {
        const auto& first = colors[track.target];
        if (incoming) {
            // The source track, or the original factor seeded for this material.
            for (size_t i = 0; i < rgba.size(); ++i)
                rgba[i] = std::lerp(first[i], rgba[i], weight);
        } else if (first[3] < 0) {
            const auto& bind = rig.colorBind->colors[track.target];
            for (size_t i = 0; i < rgba.size(); ++i)
                rgba[i] = std::lerp(rgba[i], bind[i], weight);
        }
    }
    for (uint32_t part = track.target; part != UINT32_MAX; part = rig.parts[part].nextMaterialPart)
        colors[part] = rgba;
}
XMFLOAT3 interpolate(const XMFLOAT3& a, const XMFLOAT3& b, float weight) {
    // A cubic channel can overflow despite finite keys. Check both inputs
    // before lerp, whose out-of-range protection can mask a NaN operand.
    require(std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z) && std::isfinite(b.x) &&
                std::isfinite(b.y) && std::isfinite(b.z),
            "Nonfinite GLB transform during clip transition");
    return {std::lerp(a.x, b.x, weight), std::lerp(a.y, b.y, weight), std::lerp(a.z, b.z, weight)};
}
XMFLOAT4 interpolate(const XMFLOAT4& a, const XMFLOAT4& b, float weight) {
    // XMQuaternionSlerp chooses the nearest antipodal representative.
    XMFLOAT4 result;
    XMStoreFloat4(&result, quaternion(XMQuaternionSlerp(XMLoadFloat4(&a), XMLoadFloat4(&b), weight)));
    return result;
}
template <class T> void writeProperty(T& current, T sampled, float weight, bool incoming) {
    if (weight == 0)
        current = sampled;
    else
        current = incoming ? interpolate(current, sampled, weight) : interpolate(sampled, current, weight);
}
void applyWeights(const Rig& rig, const Track& track, const KeyInterval& keys, PoseState& state, float weight,
                  bool incoming) {
    const auto offset = rig.nodes[track.target].weightOffset;
    auto* dst = state.weights.data() + offset;
    if (weight == 0) {
        evaluate(track, keys, dst);
        return;
    }
    const float* other = rig.defaultWeights.data() + offset;
    auto* sampled = dst;
    if (incoming && (state.changed[track.target] & PoseState::morph)) {
        // Only a pair of tracks on the same node needs a second range.
        // Reuse the largest overlapping channel (at most 1024 floats).
        if (state.incomingWeights.size() < track.width)
            state.incomingWeights.resize(track.width);
        other = dst;
        sampled = state.incomingWeights.data();
    }
    evaluate(track, keys, sampled);
    for (uint32_t i = 0; i < track.width; ++i) {
        require(std::isfinite(sampled[i]) && std::isfinite(other[i]), "Nonfinite animated morph weight");
        dst[i] = incoming ? std::lerp(other[i], sampled[i], weight) : std::lerp(sampled[i], other[i], weight);
    }
}
// A pure material sample needs only the output colors. For all other samples
// state holds one set of local channels, even when both clips are active.
void sampleChannels(const Rig& rig, const detail::PosePhase& phase, PoseState* state,
                    std::span<BaseColor> colors) {
    if (phase.nextClip >= 0) {
        // Mark the destination properties before the source pass. An outgoing
        // property absent there blends directly back to its authored value.
        // Linked material heads use nonnegative alpha as their presence flag.
        for (const auto& track : rig.clips[phase.nextClip].tracks) {
            if (track.path == cgltf_animation_path_type_pointer) {
                if (track.target != UINT32_MAX)
                    colors[track.target] = rig.colorBind->colors[track.target];
            } else
                state->changed[track.target] |= PoseState::incoming(track.path);
        }
    }
    auto sample = [&](int clip, float time, bool incoming) {
        IntervalCursor cursor;
        for (const auto& track : rig.clips[clip].tracks) {
            const auto& keys = cursor.get(track, time);
            if (track.path == cgltf_animation_path_type_pointer) {
                applyColor(rig, track, keys, time, colors, phase.weight, incoming);
                continue;
            }
            auto& changed = state->changed[track.target];
            const float weight = !incoming && (changed & PoseState::incoming(track.path)) ? 0 : phase.weight;
            if (track.path == cgltf_animation_path_type_weights) {
                applyWeights(rig, track, keys, *state, weight, incoming);
                changed |= PoseState::morph;
                continue;
            }
            auto& t = state->trs[track.target];
            if (!(changed & PoseState::transform)) {
                t = rig.rest[track.target];
                changed |= PoseState::transform;
            }
            float v[4]{};
            evaluate(track, keys, v);
            if (track.path == cgltf_animation_path_type_translation)
                writeProperty(t.translation, {v[0], v[1], v[2]}, weight, incoming);
            else if (track.path == cgltf_animation_path_type_rotation)
                writeProperty(t.rotation, {v[0], v[1], v[2], v[3]}, weight, incoming);
            else
                writeProperty(t.scale, {v[0], v[1], v[2]}, weight, incoming);
        }
    };
    sample(phase.clip, phase.time, false);
    if (phase.nextClip >= 0)
        sample(phase.nextClip, phase.nextTime, true);
}
void worldPose(const Rig& rig, const detail::PosePhase& phase, PoseState& state,
               std::span<BaseColor> colors) {
    // The previous call may have used a different rig or stopped partway
    // through a track. Only ranges written in this call are readable.
    state.changed.assign(rig.nodes.size(), 0);
    if (phase.clip >= 0) {
        state.trs.resize(rig.nodes.size());
        state.weights.resize(rig.defaultWeights.size());
        sampleChannels(rig, phase, &state, colors);
    }
    state.world.resize(rig.nodes.size());
    for (uint32_t i : rig.order) {
        auto& node = rig.nodes[i];
        XMMATRIX m;
        if (state.changed[i] & PoseState::transform) {
            auto& t = state.trs[i];
            m = XMMatrixScalingFromVector(XMLoadFloat3(&t.scale)) *
                XMMatrixRotationQuaternion(XMLoadFloat4(&t.rotation)) *
                XMMatrixTranslationFromVector(XMLoadFloat3(&t.translation));
        } else
            m = XMLoadFloat4x4(&node.local);
        if (node.parent != UINT32_MAX)
            m = m * state.world[node.parent];
        checkMatrix(m);
        state.world[i] = m;
    }
    // Row vectors. Skins use inverse bind followed by joint world. glTF
    // explicitly excludes the skinned mesh's own node from this product.
    auto normalized = XMLoadFloat4x4(&rig.toModel);
    state.palette.resize(rig.joints.size());
    for (size_t j = 0; j < rig.joints.size(); ++j) {
        auto& joint = rig.joints[j];
        auto m = XMLoadFloat4x4(&joint.inverseBind) * state.world[joint.node] * normalized;
        checkMatrix(m);
        state.palette[j] = m;
    }
}
XMMATRIX skinMatrix(const Part& p, size_t i, const PoseState& s) {
    auto it = p.starts[i], end = p.starts[i + 1];
    const auto& a = p.weights[it];
    auto m = s.palette[a.joint];
    if (end == it + 1)
        return m;
    m *= a.weight;
    while (++it != end) {
        const auto& b = p.weights[it];
        m += s.palette[b.joint] * b.weight;
    }
    return m;
}
// For row-vector transforms, the cofactor rows form det(M) * M^-T.
// Normalization removes magnitude. Restore orientation across reflections.
struct Frame {
    XMVECTOR a, b, c;
    float sign;
    explicit Frame(FXMMATRIX m) {
        a = XMVector3Cross(m.r[1], m.r[2]);
        b = XMVector3Cross(m.r[2], m.r[0]);
        c = XMVector3Cross(m.r[0], m.r[1]);
        sign = XMVectorGetX(XMVector3Dot(m.r[0], a)) < 0 ? -1.f : 1.f;
    }
    XMVECTOR normal(Vec3 n) const {
        auto v = (a * n.x + b * n.y + c * n.z) * sign;
        return unit(v, XMVectorSet(0, 1, 0, 0));
    }
};
XMVECTOR tangent(FXMVECTOR t, FXMVECTOR n) {
    auto v = t - n * XMVector3Dot(n, t);
    if (XMVectorGetX(XMVector3LengthSq(v)) < 1e-24f)
        v = XMVector3Cross(
            std::abs(XMVectorGetX(n)) < .8f ? XMVectorSet(1, 0, 0, 0) : XMVectorSet(0, 1, 0, 0), n);
    return unit(v, XMVectorSet(1, 0, 0, 0));
}
// Only a nonzero morph needs a mutable copy before the vertex pass.
bool applyMorphs(const Rig& rig, const Part& p, const PoseState& s, std::vector<Vertex>& result) {
    const auto offset = rig.nodes[p.node].weightOffset;
    const auto& weights = (s.changed[p.node] & PoseState::morph) ? s.weights : rig.defaultWeights;
    bool active = false;
    for (size_t k = 0; k < p.targets.size(); ++k) {
        float w = weights[offset + k];
        if (w == 0)
            continue;
        require(std::isfinite(w), "Nonfinite animated morph weight");
        if (!active) {
            result = p.local;
            active = true;
        }
        auto& m = p.targets[k];
        auto apply = [&](Vec3 Vertex::* member, const Deltas& deltas) {
            for (size_t i = 0; i < deltas.values.size(); ++i) {
                auto& dst = result[deltas.indices.empty() ? i : deltas.indices[i]].*member;
                auto v = deltas.values[i];
                dst.x += w * v.x;
                dst.y += w * v.y;
                dst.z += w * v.z;
            }
        };
        apply(&Vertex::position, m.position);
        apply(&Vertex::normal, m.normal);
        apply(&Vertex::tangent, m.tangent);
    }
    return active;
}
void geometryNormals(const Part& part, std::vector<Vertex>& dst, float sign) {
    for (auto& v : dst)
        v.normal = {};
    const auto& indices = part.normalIndices;
    for (size_t i = 0; i < indices.size(); i += 3) {
        auto& a = dst[indices[i]];
        auto& b = dst[indices[i + 1]];
        auto& c = dst[indices[i + 2]];
        auto n = XMVector3Cross(xyz(b.position) - xyz(a.position), xyz(c.position) - xyz(a.position)) * sign;
        for (auto* v : {&a, &b, &c})
            v->normal = vec(xyz(v->normal) + n);
    }
    for (auto& v : dst) {
        auto n = unit(xyz(v.normal), XMVectorSet(0, 1, 0, 0));
        v.normal = vec(n);
        v.tangent = vec(tangent(xyz(v.tangent), n));
    }
}
void deform(const Rig& rig, const detail::PosePhase& phase, Pose& out, PoseState& state,
            Model* imported = nullptr) {
    worldPose(rig, phase, state, out.baseColors);
    out.vertices.resize(rig.parts.size());
    XMVECTOR minimum = XMVectorReplicate(std::numeric_limits<float>::max());
    XMVECTOR maximum = -minimum;
    auto normalized = XMLoadFloat4x4(&rig.toModel);
    for (size_t k = 0; k < rig.parts.size(); ++k) {
        auto& part = rig.parts[k];
        auto& dst = out.vertices[k];
        // With no active morph, read the immutable vertices directly and
        // transfer their UVs and colors as we write the transformed frame.
        const bool morphed = !part.targets.empty() && applyMorphs(rig, part, state, dst);
        if (!morphed)
            dst.resize(part.local.size());
        const auto& source = morphed ? dst : part.local;
        bool skinned = !part.starts.empty();
        auto transform = state.world[part.node] * normalized;
        Frame basis(transform);
        float winding = basis.sign;
        for (size_t i = 0; i < dst.size(); ++i) {
            auto v = source[i];
            if (skinned) {
                transform = skinMatrix(part, i, state);
                basis = Frame(transform);
                if (i == 0)
                    winding = basis.sign;
            }
            auto p = XMVector3Transform(xyz(v.position), transform);
            auto n = basis.normal(v.normal);
            auto tan = tangent(XMVector3TransformNormal(xyz(v.tangent), transform), n);
            minimum = XMVectorMin(minimum, p);
            maximum = XMVectorMax(maximum, p);
            v.position = vec(p);
            v.normal = vec(n);
            v.tangent = vec(tan);
            v.handedness *= basis.sign;
            dst[i] = v;
        }
        if (!part.normalIndices.empty())
            geometryNormals(part, dst, winding);
        if (imported && winding < 0) {
            auto& indices = imported->meshes[k].indices;
            for (size_t i = 0; i < indices.size(); i += 3)
                std::swap(indices[i + 1], indices[i + 2]);
        }
    }
    out.min = vec(minimum);
    out.max = vec(maximum);
}
bool sample(const Model& model, const Animation& a, double seconds, Pose& out, bool render,
            PoseWorkspace* workspace = nullptr) {
    const auto phase = detail::posePhase(model, a, seconds);
    if (phase.clip == -1)
        return false;
    const auto& rig = *model.rig;
    const auto count = rig.info[phase.clip].colorChannels;
    const auto next = phase.nextClip < 0 ? 0u : rig.info[phase.nextClip].colorChannels;
    if (count || next) {
        out.baseColors.assign(rig.parts.size(), BaseColor{0, 0, 0, -1});
        if (render && count && count == rig.clips[phase.clip].tracks.size() &&
            (phase.nextClip < 0 || (next && next == rig.clips[phase.nextClip].tracks.size()))) {
            // The renderer already owns the static vertex and index buffers.
            // Neither local geometry nor joint matrices need to be touched.
            out.vertices.clear();
            out.min = rig.colorBind->min;
            out.max = rig.colorBind->max;
            sampleChannels(rig, phase, nullptr, out.baseColors);
            return true;
        }
    } else {
        out.baseColors.clear();
    }
    if (workspace)
        deform(rig, phase, out, PoseState::acquire(*workspace));
    else {
        PoseState local;
        deform(rig, phase, out, local);
    }
    return true;
}
} // namespace animation_detail

namespace detail {
PosePhase posePhase(const Model& model, const Animation& a, double seconds) {
    if (a.nextClip == -1) {
        constexpr Animation defaults{};
        require(a.transitionStart == defaults.transitionStart &&
                    a.transitionDuration == defaults.transitionDuration &&
                    a.nextOffset == defaults.nextOffset,
                "Unconfigured transition requires default timing");
        return {a.clip, poseTime(model, a, seconds)};
    }
    // Validate both IDs even when the shutter lies entirely before or after
    // the overlap. A missing clip must not appear only when playback reaches it.
    const auto clips = animationClips(model);
    require(a.clip >= 0 && size_t(a.clip) < clips.size(), "Animation clip missing in linked GLB");
    require(a.nextClip >= 0 && size_t(a.nextClip) < clips.size(),
            "Next animation clip missing in linked GLB");
    require(std::isfinite(seconds) && std::isfinite(a.offset) && std::isfinite(a.speed) &&
                std::abs(a.nextOffset) <= maxTransitionSeconds && a.transitionStart >= 0 &&
                a.transitionStart <= maxTransitionSeconds && a.transitionDuration >= 0 &&
                a.transitionDuration <= maxTransitionSeconds,
            "Invalid GLB clip transition timing");
    const float weight = transitionWeight(a, seconds);
    if (weight == 0)
        return {a.clip, poseTime(model, a, seconds)};
    const Animation target{a.nextClip, a.speed, a.nextOffset, a.loop};
    const float next = poseTime(model, target, seconds - double(a.transitionStart));
    if (weight == 1)
        return {a.nextClip, next};
    const float time = poseTime(model, a, seconds);
    if (a.clip == a.nextClip && time == next)
        return {a.clip, time};
    return {a.clip, time, a.nextClip, next, weight};
}
bool colorClipBounds(const Model& model, int clip, Vec3& minimum, Vec3& maximum) noexcept {
    const auto* rig = model.rig.get();
    if (!rig || !rig->colorBind || size_t(clip) >= rig->clips.size() || !rig->info[clip].colorChannels ||
        rig->info[clip].colorChannels != rig->clips[clip].tracks.size())
        return false;
    minimum = rig->colorBind->min;
    maximum = rig->colorBind->max;
    return true;
}
bool sampleRenderPose(const Model& model, const Animation& a, double seconds, Pose& out) {
    return animation_detail::sample(model, a, seconds, out, true);
}
bool sampleRenderPose(const Model& model, const Animation& a, double seconds, Pose& out,
                      PoseWorkspace& scratch) {
    return animation_detail::sample(model, a, seconds, out, true, &scratch);
}
std::vector<ClipInfo> readClipInfo(const cgltf_data& data) {
    std::vector<ClipInfo> info;
    info.reserve(data.animations_count);
    for (size_t i = 0; i < data.animations_count; ++i) {
        auto& source = data.animations[i];
        auto& clip = info.emplace_back(clipInfo(data, i));
        for (size_t j = 0; j < source.channels_count; ++j) {
            auto& times = *source.channels[j].sampler->input;
            verifyTime(times);
            float end;
            Reader(times).read(times.count - 1, &end);
            require(end >= 0, "Invalid clip end time");
            clip.duration = std::max(clip.duration, end);
        }
    }
    return info;
}
void buildRig(Model& model, const cgltf_data& data, std::span<const RigSource> sources) {
    auto rig = std::make_shared<Rig>();
    readNodes(*rig, data);
    readAnimations(*rig, data);
    readParts(*rig, model, data, sources);
    XMStoreFloat4x4(&rig->toModel, XMMatrixScaling(1, 1, -1));
    Pose rest;
    {
        PoseState local;
        deform(*rig, {-1, 0}, rest, local, &model);
    }
    Vec3 midpoint;
    for (int k = 0; k < 3; ++k) {
        model.size[k] = std::max(.001f, rest.max[k] - rest.min[k]);
        midpoint[k] = rest.min[k] * .5f + rest.max[k] * .5f;
        require(std::isfinite(model.size[k]), "GLB rest bounds overflow");
        if (rig->colorBind) {
            // Match the imported rest vertices on thin and flat axes too.
            rig->colorBind->min[k] = (rest.min[k] - midpoint[k]) / model.size[k];
            rig->colorBind->max[k] = (rest.max[k] - midpoint[k]) / model.size[k];
        }
    }
    auto scale = XMMatrixScaling(1 / model.size.x, 1 / model.size.y, 1 / model.size.z);
    auto center = XMMatrixTranslation(-midpoint.x, -midpoint.y, -midpoint.z) * scale;
    XMStoreFloat4x4(&rig->toModel, XMMatrixScaling(1, 1, -1) * center);
    for (size_t i = 0; i < model.meshes.size(); ++i) {
        auto& vertices = model.meshes[i].vertices;
        vertices = std::move(rest.vertices[i]);
        for (auto& v : vertices) {
            for (int k = 0; k < 3; ++k) {
                v.position[k] = (v.position[k] - midpoint[k]) / model.size[k];
                v.normal[k] *= model.size[k];
                v.tangent[k] /= model.size[k];
            }
            auto n = unit(xyz(v.normal), XMVectorSet(0, 1, 0, 0));
            v.normal = vec(n);
            v.tangent = vec(tangent(xyz(v.tangent), n));
        }
    }
    if (!rig->clips.empty())
        model.rig = std::move(rig);
}
} // namespace detail
std::span<const ClipInfo> animationClips(const Model& model) noexcept {
    if (!model.rig)
        return {};
    return model.rig->info;
}
double clipTime(const Model& model, const Animation& a, double seconds) {
    if (a.clip == -1)
        return 0;
    auto clips = animationClips(model);
    require(a.clip >= 0 && size_t(a.clip) < clips.size(), "Animation clip missing in linked GLB");
    auto t = seconds * double(a.speed) + double(a.offset);
    require(std::isfinite(t), "Nonfinite clip playback time");
    double end = clips[a.clip].duration;
    if (!a.loop || end == 0)
        return std::clamp(t, 0., end);
    double local = std::fmod(t, end);
    if (local < 0)
        local += end;
    // glTF key times are floats. A value inside the double-precision
    // interval may round to the excluded terminal key during evaluation.
    if (float(local) >= end)
        return 0;
    return local;
}
bool samplePose(const Model& model, const Animation& a, double seconds, Pose& out) {
    return animation_detail::sample(model, a, seconds, out, false);
}
bool samplePose(const Model& model, const Animation& a, double seconds, Pose& out, PoseWorkspace& scratch) {
    return animation_detail::sample(model, a, seconds, out, false, &scratch);
}
uint64_t rigBytes(const Model& model) noexcept {
    return model.rig ? model.rig->budget.bytes : 0;
}
} // namespace meridian
