#pragma once
#include "engine/scene.hpp"
#include <array>
#include <memory>
namespace meridian {
struct Vertex {
    Vec3 position, normal;
    float u = 0, v = 0;
    Vec3 tangent;
    float handedness = 1;
    float u1 = 0, v1 = 0;
    uint32_t color = 0xffffffff;
};
struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
};
enum class Wrap { Repeat, Clamp, Mirror };
enum MapIndex : unsigned { Base, Normal, MetalRough, Occlusion, Emissive, MapCount };
struct TextureMap {
    std::shared_ptr<const Image> image;
    Vec3 u{1, 0, 0}, v{0, 1, 0}; // affine UV rows, offset in z
    int channel = 0;
    Wrap addressU = Wrap::Repeat, addressV = Wrap::Repeat;
};
struct Material {
    // All scalar factors, including the GLB base color, are linear.
    Vec3 color{1, 1, 1};
    Vec3 emissive{};
    float metallic = 0, roughness = 1, opacity = 1, cutoff = .5f;
    float normalScale = 1, occlusionStrength = 1;
    Alpha alpha = Alpha::Opaque;
    bool unlit = false, doubleSided = true;
    std::array<TextureMap, MapCount> maps;
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    Material material;
};
struct Rig;
struct Model {
    std::vector<Mesh> meshes;
    Vec3 size;
    std::shared_ptr<const Rig> rig; // Only allocated for models with animation clips.
};
// Image I/O on Windows requires COM initialized on the calling thread.
Image loadImage(const std::string& path);
// Probe first-frame metadata only. Returns false and zeros on a missing
// or unsupported source. Pixel decoding is checked at load time.
bool imageDimensions(const std::string& path, int& width, int& height) noexcept;
// Top-down, tightly packed RGBA8 with straight alpha.
std::vector<uint8_t> encodePNG(const Image&);
void savePNG(const Image&, const std::string& path, bool replace = false);
Mesh primitive(Shape shape, int segments);
void generateTangents(Mesh& mesh);
// Collected only on request, never retained by a cached Model.
struct ModelImportInfo {
    struct Channels {
        size_t kept = 0, skipped = 0;
    };
    std::vector<Channels> clips;
    std::vector<std::string> unsupportedExtensions;
    size_t unlistedExtensions = 0, skippedChannels = 0;
};
// Centered and normalized to unit bounds. Read the report only on success.
Model loadModel(const std::string& path, ModelImportInfo* report = nullptr);
} // namespace meridian
