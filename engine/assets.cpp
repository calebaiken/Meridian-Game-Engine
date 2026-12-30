#include "engine/assets.hpp"
#include "engine/color_target.hpp"
#include "engine/files.hpp"
#include "engine/rig.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <memory>
#include <map>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#include <utility>
#define CGLTF_IMPLEMENTATION
#include "vendor/cgltf.h"

namespace meridian {
using Microsoft::WRL::ComPtr;
using namespace DirectX;
static void verify(bool ok, const char* s) {
    if (!ok)
        throw std::runtime_error(s);
}
static bool supportedSize(UINT w, UINT h) {
    return w && h && w <= 8192 && h <= 8192;
}
bool imageDimensions(const std::string& name, int& width, int& height) noexcept {
    width = height = 0;
    try {
        const auto path = localFile(name);
        std::error_code ec;
        const auto bytes = fs::file_size(path, ec);
        if (ec || !bytes || bytes > (256u << 20))
            return false;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT w = 0, h = 0;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !supportedSize(w, h))
            return false;
        width = int(w);
        height = int(h);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
static Image decode(const uint8_t* data, size_t bytes, size_t remaining = 256u << 20) {
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    verify(bytes > 0 && bytes <= 256u << 20, "Invalid image size");
    verify(SUCCEEDED(
               CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
               SUCCEEDED(f->CreateStream(&stream)) &&
               SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(data), DWORD(bytes))) &&
               SUCCEEDED(f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                    &decoder)) &&
               SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(f->CreateFormatConverter(&conv)) &&
               SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                          nullptr, 0, WICBitmapPaletteTypeCustom)),
           "Unable to decode texture. Use a PNG or JPEG.");
    UINT w = 0, h = 0;
    verify(SUCCEEDED(conv->GetSize(&w, &h)) && supportedSize(w, h), "Image exceeds 8192 pixels per side");
    verify(size_t(w) * h * 4 <= remaining, "GLB texture budget exceeds 384 MiB");
    Image result{int(w), int(h), std::vector<uint8_t>(size_t(w) * h * 4)};
    verify(SUCCEEDED(conv->CopyPixels(nullptr, w * 4, UINT(result.rgba.size()), result.rgba.data())),
           "Incomplete image");
    return result;
}
Image loadImage(const std::string& name) {
    auto file = readBytes(name, 256u << 20);
    return decode(file.data(), file.size());
}

static Vec3 store(FXMVECTOR v) {
    XMFLOAT3 p;
    XMStoreFloat3(&p, v);
    verify(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z), "Invalid vertex");
    return {p.x, p.y, p.z};
}
static XMVECTOR load(Vec3 p) {
    return XMVectorSet(p.x, p.y, p.z, 0);
}
namespace {
Wrap wrap(cgltf_wrap_mode mode) {
    if (mode == cgltf_wrap_mode_clamp_to_edge)
        return Wrap::Clamp;
    if (mode == cgltf_wrap_mode_mirrored_repeat)
        return Wrap::Mirror;
    return Wrap::Repeat;
}
struct TexturePool {
    std::map<const cgltf_image*, std::shared_ptr<const Image>> images;
    size_t bytes = 0;
    TextureMap get(const cgltf_texture_view& view) {
        TextureMap result;
        if (!view.texture)
            return result;
        auto img = view.texture->image;
        verify(img && img->buffer_view && !img->uri, "Embed PNG or JPEG textures in the GLB");
        auto& stored = images[img];
        if (!stored) {
            const auto& data = *img->buffer_view;
            auto src = cgltf_buffer_view_data(&data);
            verify(src && data.size, "Missing texture data");
            auto decoded = decode(src, data.size, (384u << 20) - bytes);
            bytes += decoded.rgba.size();
            stored = std::make_shared<const Image>(std::move(decoded));
        }
        result.image = stored;
        result.channel = view.texcoord;
        if (view.has_transform) {
            const auto& tr = view.transform;
            if (tr.has_texcoord)
                result.channel = tr.texcoord;
            float c = std::cos(tr.rotation), s = std::sin(tr.rotation);
            result.u = store(XMVectorSet(c * tr.scale[0], -s * tr.scale[1], tr.offset[0], 0));
            result.v = store(XMVectorSet(s * tr.scale[0], c * tr.scale[1], tr.offset[1], 0));
        }
        verify(result.channel == 0 || result.channel == 1, "GLB materials support TEXCOORD_0 and TEXCOORD_1");
        if (auto sampler = view.texture->sampler) {
            result.addressU = wrap(sampler->wrap_s);
            result.addressV = wrap(sampler->wrap_t);
        }
        return result;
    }
    void surface(Material& dst, const cgltf_material& mat) {
        const auto& mr = mat.pbr_metallic_roughness;
        auto f = mr.base_color_factor;
        dst.color = {f[0], f[1], f[2]};
        dst.opacity = f[3];
        dst.metallic = mr.metallic_factor;
        dst.roughness = mr.roughness_factor;
        dst.normalScale = mat.normal_texture.texture ? mat.normal_texture.scale : 1;
        dst.occlusionStrength = mat.occlusion_texture.texture ? mat.occlusion_texture.scale : 1;
        dst.alpha = mat.alpha_mode == cgltf_alpha_mode_mask    ? Alpha::Mask
                    : mat.alpha_mode == cgltf_alpha_mode_blend ? Alpha::Blend
                                                               : Alpha::Opaque;
        dst.cutoff = mat.alpha_cutoff;
        dst.doubleSided = mat.double_sided != 0;
        dst.unlit = mat.unlit != 0;
        float strength = mat.has_emissive_strength ? mat.emissive_strength.emissive_strength : 1;
        auto em = mat.emissive_factor;
        dst.emissive = store(XMVectorSet(em[0] * strength, em[1] * strength, em[2] * strength, 0));
        for (float value : {f[0], f[1], f[2], f[3], dst.metallic, dst.roughness, dst.occlusionStrength, em[0],
                            em[1], em[2]})
            verify(value >= 0 && value <= 1, "GLB material parameter out of bounds");
        verify(std::isfinite(dst.normalScale) && std::isfinite(dst.cutoff) && dst.cutoff >= 0 &&
                   std::isfinite(strength) && strength >= 0,
               "Invalid GLB material");
        dst.maps[Base] = get(mr.base_color_texture);
        dst.maps[Normal] = get(mat.normal_texture);
        dst.maps[MetalRough] = get(mr.metallic_roughness_texture);
        dst.maps[Occlusion] = get(mat.occlusion_texture);
        dst.maps[Emissive] = get(mat.emissive_texture);
    }
};
bool supportedExtension(std::string_view name) {
    return name == "KHR_texture_transform" || name == "KHR_materials_unlit" ||
           name == "KHR_materials_emissive_strength";
}
std::string extensionLabel(std::string_view name) {
    // Keep file-supplied labels on one line in both the status bar and CLI.
    std::string label(name.substr(0, 128));
    for (char& c : label)
        if (c < ' ' || c > '~')
            c = '?';
    if (name.size() > label.size())
        label += "...";
    return label.empty() ? "(unnamed)" : label;
}
// Each declaration is a separate mutable JSON string owned by cgltf. Decode
// it once, using the length so an escaped NUL cannot turn a prefix into a match.
std::string_view decodeDeclaration(char* declaration) {
    return {declaration, cgltf_decode_string(declaration)};
}
void checkExtensions(cgltf_data& data) {
    // cgltf parses several extensions which the engine cannot render.
    // Optional alternatives can fall back to their core glTF representations.
    std::string missing;
    for (size_t i = 0; i < data.extensions_required_count; ++i) {
        auto name = decodeDeclaration(data.extensions_required[i]);
        verify(!name.empty(), "Empty GLB required extension name");
        if (supportedExtension(name))
            continue;
        if (!missing.empty())
            missing += ", ";
        missing += extensionLabel(name);
        if (missing.size() > 512) {
            missing += "...";
            break;
        }
    }
    if (!missing.empty())
        throw std::runtime_error("Unsupported required GLB extensions include " + missing);
}
void checkAccessor(const cgltf_accessor& a, size_t bytes) {
    const size_t size = cgltf_calc_size(a.type, a.component_type);
    const size_t alignment = cgltf_component_size(a.component_type);
    verify(a.count > 0 && a.count <= 64u * 1024 * 1024 && size && alignment && a.offset <= bytes &&
               a.stride >= size && a.stride <= 252 && a.offset % alignment == 0 &&
               (a.buffer_view ? a.buffer_view->offset % alignment == 0 : a.offset == 0),
           "Invalid GLB accessor layout or alignment");
    verify(!a.normalized || alignment < 4, "Only byte and short GLB accessors can be normalized");
    if (!a.is_sparse)
        return;
    const auto& s = a.sparse;
    const size_t indexSize = cgltf_component_size(s.indices_component_type);
    verify(s.count > 0 && s.count <= a.count && s.indices_buffer_view && s.values_buffer_view &&
               s.indices_byte_offset <= bytes && s.values_byte_offset <= bytes && indexSize &&
               s.indices_byte_offset % indexSize == 0 && s.indices_buffer_view->offset % indexSize == 0 &&
               s.values_byte_offset % alignment == 0 && s.values_buffer_view->offset % alignment == 0 &&
               !s.indices_buffer_view->stride && !s.values_buffer_view->stride,
           "Invalid sparse GLB accessor layout or alignment");
}
void checkNode(cgltf_node& node) {
    verify(!node.skin || node.mesh, "GLB skin requires a mesh on its node");
    if (node.has_matrix) {
        verify(!node.has_scale && !node.has_translation && !node.has_rotation,
               "GLB node mixes matrix and TRS transforms");
        const auto& m = node.matrix;
        verify(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1, "Nonaffine GLB node matrix");
        for (float value : m)
            verify(std::isfinite(value), "Nonfinite GLB node matrix");
        return;
    }
    for (size_t k = 0; k < 3; ++k)
        verify(std::isfinite(node.translation[k]) && std::isfinite(node.scale[k]), "Nonfinite GLB node TRS");
    if (node.has_rotation) {
        float length2 = 0;
        for (float value : node.rotation)
            length2 += value * value;
        verify(std::abs(length2 - 1) <= .002f, "Invalid GLB node rotation quaternion");
        // Use the same unit rotation for static geometry and animated rest poses.
        const float inverseLength = 1 / std::sqrt(length2);
        for (float& value : node.rotation)
            value *= inverseLength;
    }
}
// A preorder interval makes both scene membership and explicit skeleton
// ancestry cheap to check, even for skins shared by many mesh nodes.
std::vector<uint8_t> sceneMembership(const cgltf_data& data) {
    auto id = [&](const cgltf_node* node) { return uint32_t(cgltf_node_index(&data, node)); };
    std::vector<uint8_t> visible(data.nodes_count, !data.scene), activeSkin(data.skins_count);
    if (data.scene)
        for (size_t j = 0; j < data.scene->nodes_count; ++j) {
            const uint32_t root = id(data.scene->nodes[j]);
            verify(!visible[root], "Repeated GLB scene root");
            visible[root] = 1;
        }
    struct Range {
        uint32_t begin, end;
    };
    std::vector<Range> range(data.nodes_count);
    std::vector<std::pair<uint32_t, size_t>> stack;
    uint32_t index = 0;
    for (uint32_t i = 0; i < data.nodes_count; ++i) {
        if (data.nodes[i].parent)
            continue;
        stack.emplace_back(i, 0);
        while (!stack.empty()) {
            auto& [current, next] = stack.back();
            const auto& node = data.nodes[current];
            if (next == 0) {
                range[current].begin = index++;
                if (visible[current] && node.skin)
                    activeSkin[cgltf_skin_index(&data, node.skin)] = 1;
            }
            if (next < node.children_count) {
                const uint32_t child = id(node.children[next++]);
                visible[child] = visible[current];
                stack.emplace_back(child, 0);
            } else {
                range[current].end = index;
                stack.pop_back();
            }
        }
    }
    verify(index == data.nodes_count, "Cyclic GLB node hierarchy");
    size_t totalJoints = 0;
    for (size_t i = 0; i < data.skins_count; ++i) {
        const auto& skin = data.skins[i];
        verify(skin.joints_count && skin.joints_count <= 65536 && skin.joints_count <= 262144 - totalJoints,
               "GLB skin joint budget exceeded");
        totalJoints += skin.joints_count;
        for (size_t j = 0; j < skin.joints_count; ++j) {
            uint32_t joint = id(skin.joints[j]);
            verify(!activeSkin[i] || visible[joint], "GLB skin joint is outside the selected scene");
            if (skin.skeleton) {
                auto root = range[id(skin.skeleton)];
                verify(root.begin <= range[joint].begin && range[joint].begin < root.end,
                       "GLB skin skeleton is not an ancestor of every joint");
            }
        }
    }
    return visible;
}
// Optional extensions can own channels without a core target node. Keep the
// original channel objects intact for cgltf_free, including extension strings.
struct ReleaseGLB {
    std::vector<std::pair<cgltf_animation*, size_t>> fullCounts;
    void operator()(cgltf_data* data) const noexcept {
        for (auto [clip, count] : fullCounts)
            clip->channels_count = count;
        cgltf_free(data);
    }
};
using ParsedGLB = std::unique_ptr<cgltf_data, ReleaseGLB>;
// cgltf's decoded views borrow the bytes. Their owner lives in the calling
// stack frame until all mesh, clip and image data have been copied.
ParsedGLB parseGLB(const std::vector<uint8_t>& bytes, std::vector<uint8_t>* visible = nullptr,
                   ModelImportInfo* report = nullptr) {
    uint32_t declaredSize;
    verify(bytes.size() >= 20, "Incomplete GLB header");
    std::memcpy(&declaredSize, bytes.data() + 8, sizeof(declaredSize));
    verify(declaredSize == bytes.size(), "GLB header length does not match file size");
    cgltf_options opts{};
    opts.type = cgltf_file_type_glb;
    cgltf_data* data = nullptr;
    verify(cgltf_parse(&opts, bytes.data(), bytes.size(), &data) == cgltf_result_success,
           "Use a binary glTF 2.0 model");
    ParsedGLB owner(data);
    checkExtensions(*data);
    verify(data->asset.version && std::string_view(data->asset.version) == "2.0" &&
               (!data->asset.min_version || std::string_view(data->asset.min_version) == "2.0"),
           "This importer supports glTF 2.0 assets");
    verify(data->json_size % 4 == 0 && data->bin_size % 4 == 0, "Unaligned GLB chunks");
    verify(data->buffers_count == 1 && !data->buffers[0].uri && data->buffers[0].size &&
               data->buffers[0].size <= data->bin_size && data->bin_size - data->buffers[0].size <= 3,
           "Use a self-contained GLB file");
    verify(data->animations_count <= 4096 && data->nodes_count <= 131072 && data->skins_count <= 131072,
           "GLB node, skin or clip budget exceeded");
    // Verify buffer ranges before cgltf walks any sparse or mesh index streams.
    for (size_t i = 0; i < data->buffer_views_count; ++i) {
        const auto& view = data->buffer_views[i];
        verify(view.buffer && view.size && view.offset <= view.buffer->size &&
                   view.size <= view.buffer->size - view.offset,
               "GLB buffer view outside its buffer");
        verify(view.stride <= 252 && view.stride % 4 == 0, "Invalid GLB buffer view stride");
        if (view.has_meshopt_compression) {
            // An optional compressed stream leaves ordinary uncompressed data
            // at the core view's offset. cgltf reads that fallback directly.
            const auto& m = view.meshopt_compression;
            verify(m.buffer && m.offset <= m.buffer->size && m.size <= m.buffer->size - m.offset &&
                       m.stride && m.count <= view.size / m.stride,
                   "Invalid GLB meshopt alternative");
        }
    }
    for (size_t i = 0; i < data->accessors_count; ++i)
        checkAccessor(data->accessors[i], bytes.size());
    for (size_t i = 0; i < data->nodes_count; ++i)
        checkNode(data->nodes[i]);
    for (size_t i = 0; i < data->animations_count; ++i)
        verify(data->animations[i].channels_count && data->animations[i].samplers_count,
               "Empty GLB animation");
    auto selection = sceneMembership(*data);
    if (visible)
        *visible = std::move(selection);
    verify(cgltf_load_buffers(&opts, data, nullptr) == cgltf_result_success &&
               cgltf_validate(data) == cgltf_result_success,
           "Invalid GLB contents");
    const auto colors = detail::resolveColorTargets(*data);
    bool declared = false;
    if (report)
        *report = {};
    for (size_t i = 0; i < data->extensions_used_count; ++i) {
        auto extension = decodeDeclaration(data->extensions_used[i]);
        if (extension == "KHR_animation_pointer") {
            verify(!declared, "Repeated KHR_animation_pointer in GLB extensionsUsed");
            declared = true;
            if (colors == detail::ColorTargets::All)
                continue;
        }
        if (!report || supportedExtension(extension))
            continue;
        if (report->unsupportedExtensions.size() < 256)
            report->unsupportedExtensions.emplace_back(extensionLabel(extension));
        else
            ++report->unlistedExtensions;
    }
    verify(declared || colors == detail::ColorTargets::None, "Undeclared GLB KHR_animation_pointer");
    for (size_t i = 0; i < data->animations_count; ++i) {
        auto& clip = data->animations[i];
        auto end = clip.channels + clip.channels_count;
        auto kept = std::partition(clip.channels, end, [](const cgltf_animation_channel& channel) {
            return channel.target_node || !channel.extensions_count ||
                   channel.target_path == cgltf_animation_path_type_pointer;
        });
        if (kept != end) {
            owner.get_deleter().fullCounts.emplace_back(&clip, clip.channels_count);
            clip.channels_count = size_t(kept - clip.channels);
        }
    }
    return owner;
}
void checkGeometry(const cgltf_primitive& prim) {
    verify(prim.type == cgltf_primitive_type_triangles, "Use GLB triangle lists");
    verify(prim.targets_count <= 1024, "GLB primitive exceeds 1024 morph targets");
    if (prim.indices) {
        verify(!prim.indices->normalized && !prim.indices->is_sparse,
               "Use dense unnormalized GLB triangle indices");
        if (prim.has_draco_mesh_compression)
            verify(prim.indices->buffer_view, "KHR_draco_mesh_compression needs fallback indices");
    }
    for (size_t k = 0; k < prim.attributes_count; ++k) {
        const auto& attribute = prim.attributes[k];
        const auto& a = *attribute.data;
        if (prim.has_draco_mesh_compression)
            verify(a.buffer_view || a.is_sparse, "KHR_draco_mesh_compression needs fallback attributes");
        const bool vector = attribute.type == cgltf_attribute_type_position ||
                            attribute.type == cgltf_attribute_type_normal ||
                            attribute.type == cgltf_attribute_type_tangent;
        const bool map =
            attribute.type == cgltf_attribute_type_texcoord || attribute.type == cgltf_attribute_type_color;
        if (!vector && !map)
            continue;
        const bool packed = a.normalized && (a.component_type == cgltf_component_type_r_8u ||
                                             a.component_type == cgltf_component_type_r_16u);
        verify(a.component_type == cgltf_component_type_r_32f || (map && packed),
               "Use float GLB geometry and float or unsigned normalized texture coordinates and colors");
        verify(!a.is_sparse, "Use dense GLB base geometry attributes");
    }
    for (size_t i = 0; i < prim.targets_count; ++i) {
        const auto& target = prim.targets[i];
        verify(target.attributes_count, "Empty GLB morph target");
        for (size_t k = 0; k < target.attributes_count; ++k) {
            const auto& a = target.attributes[k];
            if (a.type == cgltf_attribute_type_normal || a.type == cgltf_attribute_type_tangent ||
                a.type == cgltf_attribute_type_position) {
                verify(a.data->component_type == cgltf_component_type_r_32f, "Use float GLB morph deltas");
                verify(cgltf_find_accessor(&prim, a.type, a.index),
                       "GLB morph has no matching base attribute");
            }
        }
    }
}
} // namespace
std::vector<ClipInfo> animationClips(const std::string& path) {
    auto bytes = readBytes(path, 256u << 20);
    auto data = parseGLB(bytes);
    return detail::readClipInfo(*data);
}
Model loadModel(const std::string& name, ModelImportInfo* report) {
    auto bytes = readBytes(name, 256u << 20);
    std::vector<uint8_t> visible;
    auto data = parseGLB(bytes, &visible, report);
    if (report) {
        report->clips.resize(data->animations_count);
        for (size_t i = 0; i < data->animations_count; ++i)
            report->clips[i].kept = data->animations[i].channels_count;
        for (auto [clip, original] : data.get_deleter().fullCounts) {
            const auto skipped = original - clip->channels_count;
            report->clips[size_t(clip - data->animations)].skipped = skipped;
            report->skippedChannels += skipped;
        }
    }
    bool rigged = data->animations_count != 0 || data->skins_count != 0;
    for (size_t i = 0; !rigged && i < data->meshes_count; ++i)
        rigged = data->meshes[i].primitives_count && data->meshes[i].primitives[0].targets_count;
    std::vector<detail::RigSource> sources;
    Model model;
    constexpr float limit = std::numeric_limits<float>::max();
    Vec3 lo{limit, limit, limit}, hi{-limit, -limit, -limit};
    size_t vertices = 0, indices = 0;
    TexturePool textures;
    for (size_t ni = 0; ni < data->nodes_count; ni++) {
        auto& node = data->nodes[ni];
        if (!node.mesh || !visible[ni])
            continue;
        XMMATRIX world = XMMatrixIdentity();
        if (!rigged) {
            XMFLOAT4X4 local;
            cgltf_node_transform_world(&node, &local.m[0][0]);
            world = XMLoadFloat4x4(&local) * XMMatrixScaling(1, 1, -1);
        }
        float determinant = XMVectorGetX(XMMatrixDeterminant(world));
        verify(std::isfinite(determinant) && std::abs(determinant) > 1e-24f, "Degenerate node transform");
        auto normal = XMMatrixTranspose(XMMatrixInverse(nullptr, world));
        bool flip = determinant < 0;
        for (size_t i = 0; i < node.mesh->primitives_count; i++) {
            auto& prim = node.mesh->primitives[i];
            checkGeometry(prim);
            if (rigged)
                sources.push_back({uint32_t(ni), uint32_t(i)});
            auto get = [&](cgltf_attribute_type kind) { return cgltf_find_accessor(&prim, kind, 0); };
            auto pos = get(cgltf_attribute_type_position), nor = get(cgltf_attribute_type_normal),
                 uv = get(cgltf_attribute_type_texcoord),
                 uv1 = cgltf_find_accessor(&prim, cgltf_attribute_type_texcoord, 1),
                 tan = get(cgltf_attribute_type_tangent), color = get(cgltf_attribute_type_color);
            verify((!nor || nor->type == cgltf_type_vec3) && (!tan || tan->type == cgltf_type_vec4) &&
                       (!uv || uv->type == cgltf_type_vec2) && (!uv1 || uv1->type == cgltf_type_vec2) &&
                       (!color || color->type == cgltf_type_vec3 || color->type == cgltf_type_vec4),
                   "Invalid normal, tangent, texture or color data");
            verify(pos && pos->count && pos->type == cgltf_type_vec3, "Missing vertex positions");
            const size_t count = prim.indices ? prim.indices->count : pos->count;
            vertices += pos->count;
            indices += count;
            verify(vertices <= 4000000 && indices <= 12000000 && count % 3 == 0 && model.meshes.size() < 4096,
                   "Mesh exceeds import budget");
            auto& mesh = model.meshes.emplace_back();
            if (prim.material)
                textures.surface(mesh.material, *prim.material);
            for (const auto& map : mesh.material.maps)
                if (map.image)
                    verify(map.channel ? uv1 != nullptr : uv != nullptr, "Missing texture coordinates");
            mesh.vertices.resize(pos->count);
            for (size_t j = 0; j < pos->count; j++) {
                float p[3], n[3], t[2];
                auto& v = mesh.vertices[j];
                verify(cgltf_accessor_read_float(pos, j, p, 3), "Unsupported position stream");
                v.position = store(XMVector3TransformCoord(XMVectorSet(p[0], p[1], p[2], 1), world));
                for (int k = 0; k < 3; k++) {
                    lo[k] = std::min(lo[k], v.position[k]);
                    hi[k] = std::max(hi[k], v.position[k]);
                }
                if (nor) {
                    verify(cgltf_accessor_read_float(nor, j, n, 3), "Unsupported normals");
                    v.normal = store(XMVector3Normalize(
                        XMVector3TransformNormal(XMVectorSet(n[0], n[1], n[2], 0), normal)));
                }
                if (uv) {
                    verify(cgltf_accessor_read_float(uv, j, t, 2), "Unsupported UV");
                    v.u = t[0];
                    v.v = t[1];
                    verify(std::isfinite(v.u) && std::isfinite(v.v), "Invalid UVs");
                }
                if (uv1) {
                    verify(cgltf_accessor_read_float(uv1, j, t, 2) && std::isfinite(t[0]) &&
                               std::isfinite(t[1]),
                           "Invalid UV1");
                    v.u1 = t[0];
                    v.v1 = t[1];
                }
                if (tan) {
                    float a[4]{};
                    verify(cgltf_accessor_read_float(tan, j, a, 4) && std::abs(a[3]) == 1,
                           "Unsupported tangent data");
                    v.tangent = store(XMVector3Normalize(
                        XMVector3TransformNormal(XMVectorSet(a[0], a[1], a[2], 0), world)));
                    v.handedness = flip ? -a[3] : a[3];
                }
                if (color) {
                    float a[4] = {1, 1, 1, 1};
                    verify(cgltf_accessor_read_float(color, j, a, 4), "Invalid vertex color");
                    if (color->type == cgltf_type_vec3)
                        a[3] = 1;
                    v.color = 0;
                    for (int k = 0; k < 4; ++k) {
                        verify(a[k] >= 0 && a[k] <= 1, "Vertex color out of bounds");
                        v.color |= uint32_t(a[k] * 255 + .5f) << (k * 8);
                    }
                }
            }
            mesh.indices.resize(count);
            for (size_t j = 0; j < count; j++) {
                size_t index = prim.indices ? cgltf_accessor_read_index(prim.indices, j) : j;
                verify(index < pos->count, "Out-of-range index");
                mesh.indices[j] = uint32_t(index);
            }
            for (size_t j = 0; j < count; j += 3) {
                if (flip)
                    std::swap(mesh.indices[j + 1], mesh.indices[j + 2]);
                if (!nor) {
                    auto& a = mesh.vertices[mesh.indices[j]];
                    auto& b = mesh.vertices[mesh.indices[j + 1]];
                    auto& c = mesh.vertices[mesh.indices[j + 2]];
                    auto n = XMVector3Cross(load(b.position) - load(a.position),
                                            load(c.position) - load(a.position));
                    for (auto* q : {&a, &b, &c})
                        q->normal = store(n + load(q->normal));
                }
            }
            if (!tan)
                generateTangents(mesh);
        }
    }
    verify(vertices > 0, "No visible mesh in this GLB");
    if (rigged) {
        detail::buildRig(model, *data, sources);
        return model;
    }
    Vec3 midpoint;
    for (int k = 0; k < 3; k++) {
        model.size[k] = std::max(.001f, hi[k] - lo[k]);
        midpoint[k] = .5f * hi[k] + .5f * lo[k];
        verify(std::isfinite(model.size[k]), "GLB mesh bounds overflow");
    }
    for (auto& mesh : model.meshes)
        for (auto& v : mesh.vertices) {
            for (int k = 0; k < 3; k++) {
                v.position[k] = (v.position[k] - midpoint[k]) / model.size[k];
                v.normal[k] *= model.size[k];
                v.tangent[k] /= model.size[k];
            }
            v.normal = store(XMVector3Normalize(load(v.normal)));
            v.tangent = store(XMVector3Normalize(load(v.tangent)));
        }
    return model;
}
} // namespace meridian
