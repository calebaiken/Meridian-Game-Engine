#pragma once
#include "engine/actions.hpp"
#include "engine/box_types.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace meridian {
struct Vec3 {
    bool operator==(const Vec3&) const = default;
    float x = 0, y = 0, z = 0;
    float& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
    const float& operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
};
enum class Dimension { Flat, Layered, Space };
enum class Style { Pixel16, Pixel32, Clean, Cartoon, Realistic, Cinematic };
enum class Shape { Box, Sphere, Cylinder, Plane, Sprite, Model };
enum class Body { None, Static, Dynamic, Kinematic };
enum class Collider { Box, Sphere };
enum class LightKind { Off, Point, Spot };
enum class Alpha { Opaque, Mask, Blend };
struct Light {
    LightKind kind = LightKind::Off;
    Vec3 color{1, .92f, .82f};
    float intensity = 12, range = 8, radius = .06f;
    float inner = 22, outer = 35; // half angles in degrees, spot axis is local +Z
    bool shadows = true, hideMesh = true;
};
struct SurfaceMaterial {
    bool operator==(const SurfaceMaterial&) const = default;
    uint32_t id = 0;
    std::string name = "Material";
    std::string albedo, normal, orm, emissive;
    float uScale = 1, vScale = 1, normalScale = 1, occlusion = 1;
    float opacity = 1, cutoff = .5f, glow = 1;
    Vec3 glowColor{1, 1, 1};
    Alpha alpha = Alpha::Opaque;
    bool unlit = false;
};
struct TransformKey {
    float time = 0;
    Vec3 position{}, rotation{}, size{1, 1, 1};
    bool cut = false;
};
inline constexpr double maxTransitionSeconds = 86400;
struct Animation {
    int clip = -1; // -1 keeps the imported rest pose.
    float speed = 1, offset = 0;
    bool loop = true;
    int nextClip = -1; // Only -1 disables the transition.
    float transitionStart = 0, transitionDuration = .25f, nextOffset = 0;
};
// Timing belongs to the scene. Clip speed and loop mode only affect local time.
[[nodiscard]] float transitionWeight(const Animation&, double seconds);
struct SpriteFrame {
    int cell = 0, ticks = 1;
    bool operator==(const SpriteFrame&) const = default;
};
struct SpriteClip {
    uint32_t id = 0;
    std::string name = "Clip";
    int columns = 1, rows = 1, fps = 12;
    std::vector<SpriteFrame> frames;
    bool operator==(const SpriteClip&) const = default;
};
enum class FieldKind { InverseSquare, Radial, Directional, Vortex };
struct ForceField {
    bool operator==(const ForceField&) const = default;
    uint32_t id = 0;
    FieldKind kind = FieldKind::InverseSquare;
    bool enabled = true;
    Vec3 center{}, direction{0, -1, 0};
    float radius = 10, feather = 1, strength = 10, softening = .5f;
    float accelerationLimit = 100, response = 2, speedLimit = 25;
    float start = 0, propagationSpeed = 0, rise = 0;
    uint32_t mask = 0x7fffffffu;
};
struct Response {
    uint32_t action = 0;
    ResponseKind kind = ResponseKind::Accelerate;
    Vec3 vector{};
    bool operator==(const Response&) const = default;
};
struct Entity {
    uint32_t id = 0;
    std::string name = "Entity", path;
    Shape shape = Shape::Box;
    Vec3 position{}, rotation{}, size{1, 1, 1}, velocity{};
    Vec3 color{0.76f, 0.42f, 0.48f};
    float roughness = 0.45f, metallic = 0.1f, emission = 0;
    Body body = Body::None;
    Collider collider = Collider::Box;
    float mass = 1, friction = 0.5f, restitution = 0.15f;
    bool rotateBody = false;
    Vec3 angularVelocity{}; // world degrees per second, Z only in 2D and 2.5D
    bool enabled = true;
    bool locked = false; // editing guard, does not disable rendering or simulation
    int segments = 32;
    std::vector<TransformKey> keys;
    Animation animation;
    Light light;
    uint32_t material = 0; // zero keeps the primitive or imported surface
    bool castShadow = true;
    uint32_t category = 1, mask = 0x7fffffffu;
    bool sensor = false;
    uint32_t spriteClip = 0;
    bool flipX = false, flipY = false;
    std::vector<Response> responses;
    BoxTaper taper;         // Local visual geometry. Primitive colliders keep the object's full size.
    float detailPixels = 0; // Zero preserves the authored sphere or cylinder segment count.
    BoxBevel bevel;
    float gravityScale = 1; // Uniform gravity only. Independent of fields and inertial mass.
};
inline constexpr float maxGravityScale = 10.f;
// Retain a flat patch on each face. Animated sizing leaves the authored value intact.
[[nodiscard]] float bevelRadius(const Entity&);
inline constexpr float minDetailPixels = .125f, maxDetailPixels = 16.f;
enum class CameraView { Free, Isometric, TopDown };
struct Camera {
    Vec3 position{6, 4.5f, -9}, target{0, 0, 0};
    float fov = 48, span = 10;
    CameraView view = CameraView::Free;
    float apertureMm = 0, focusMeters = 5; // Pupil diameter and axial focus. Zero diameter stays sharp.
};
inline constexpr float maxSunDiameter = 5;
struct Environment {
    Vec3 sun{-0.6f, 0.85f, -0.45f}, background{0.145f, 0.144f, 0.18f};
    float intensity = 3.0f, ambient = 0.45f, exposure = 1;
    bool shadows = true;
    Vec3 sunColor{1, .964f, .916f};
    float bloom = 0, threshold = 1, fog = 0;
    Vec3 fogColor{.53f, .61f, .72f};
    std::string sky;
    float skyGain = 1, skyYaw = 0;
    bool showSky = true;
    float sunDiameter = 0; // Full apparent diameter in degrees. Zero keeps the original filter.
};
struct PhysicsSettings {
    Vec3 gravity{0, -9.81f, 0};
    float damping = 0.01f;
    int hz = 120, iterations = 6;
    float angularDamping = 0.01f;
    int maxSubsteps = 16;
    bool continuous = false;
};
struct AudioClip {
    std::string path;
    float start = 0, trim = 0, duration = 1, gain = 1;
    float fadeIn = 0, fadeOut = 0, balance = 0; // Seconds, seconds, then left (-1) to right (+1).
};
struct Keyframe {
    float time = 0;
    Camera camera;
    bool cut = false;
};
struct Scene {
    std::string name = "Untitled";
    Dimension dimension = Dimension::Space;
    Style style = Style::Realistic;
    Camera camera;
    Environment environment;
    PhysicsSettings physics;
    std::vector<Entity> entities;
    float duration = 8;
    std::vector<Keyframe> keys;
    std::vector<AudioClip> audio;
    float renderScale = 1;
    std::vector<SurfaceMaterial> materials;
    std::vector<ForceField> fields;
    std::vector<SpriteClip> spriteClips;
    double sampleTime = 0; // Transient playback clock in seconds. Never saved.
    std::vector<Action> actions;
};
Camera defaultCamera(Dimension);
Camera sampleCamera(const Scene&, double time);
void setKey(Scene&, float time, const Camera&, bool cut = false);
void setTransformKey(Entity&, float time, bool cut = false);
void sampleTransforms(Scene&, double time);
void validate(const Scene&);
void resolveAssets(Scene&, const std::string& sceneFile);
bool referencesAsset(const Scene&, const std::string& path);
Scene loadScene(const std::string& path);
inline constexpr std::size_t maxSceneBytes = 128u << 20;
// Disk documents omit entity defaults. serializeScene keeps every JSON Patch path.
// Consumes a validated copy and preserves its paths verbatim for a package manifest.
std::string sceneDocument(Scene&&, std::size_t byteBudget = maxSceneBytes);
void saveScene(const Scene&, const std::string& path, bool replace = true,
               std::size_t byteBudget = maxSceneBytes);
std::string serializeScene(const Scene&);
Scene parseScene(const std::string& json);
Entity* find(Scene&, uint32_t id);
uint32_t nextId(const Scene&);
} // namespace meridian
