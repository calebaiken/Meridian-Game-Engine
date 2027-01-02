#include "engine/scene.hpp"
#include "engine/camera.hpp"
#include "engine/dependencies.hpp"
#include "engine/fields.hpp"
#include "engine/input_map.hpp"
#include "engine/lens.hpp"
#include "engine/responses.hpp"
#include "engine/sprites.hpp"
#include "engine/files.hpp"
#include "vendor/json.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>
using json = nlohmann::json;
namespace meridian {
using std::runtime_error;
#define MAP_ENUM(T, ...)                                                                                     \
    static void to_json(json& j, T v) {                                                                      \
        static constexpr const char* names[] = {__VA_ARGS__};                                                \
        if (size_t(v) >= std::size(names))                                                                   \
            throw runtime_error("Bad " #T);                                                                  \
        j = names[int(v)];                                                                                   \
    }                                                                                                        \
    static void from_json(const json& j, T& v) {                                                             \
        static constexpr const char* names[] = {__VA_ARGS__};                                                \
        for (int i = 0; i < int(std::size(names)); ++i)                                                      \
            if (j == names[i]) {                                                                             \
                v = T(i);                                                                                    \
                return;                                                                                      \
            }                                                                                                \
        throw runtime_error("Unknown " #T);                                                                  \
    }
MAP_ENUM(Dimension, "2D", "2.5D", "3D")
MAP_ENUM(Style, "pixel16", "pixel32", "clean", "cartoon", "realistic", "cinematic")
MAP_ENUM(Shape, "box", "sphere", "cylinder", "plane", "sprite", "model")
MAP_ENUM(BoxFace, "negativeX", "positiveX", "negativeY", "positiveY", "negativeZ", "positiveZ")
MAP_ENUM(Body, "none", "static", "dynamic", "kinematic")
MAP_ENUM(Collider, "box", "sphere")
MAP_ENUM(LightKind, "off", "point", "spot")
MAP_ENUM(Alpha, "opaque", "mask", "blend")
MAP_ENUM(FieldKind, "inverseSquare", "radial", "directional", "vortex")
MAP_ENUM(ResponseKind, "accelerate", "onPress", "onRelease")
#undef MAP_ENUM
static void to_json(json& j, const Vec3& v) {
    j = {v.x, v.y, v.z};
}
static void from_json(const json& j, Vec3& v) {
    if (!j.is_array() || j.size() != 3 || !j[0].is_number() || !j[1].is_number() || !j[2].is_number())
        throw runtime_error("Expected [x,y,z]");
    v = {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()};
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TransformKey, time, position, rotation, size, cut)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Animation, clip, speed, offset, loop, nextClip,
                                                transitionStart, transitionDuration, nextOffset)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Light, kind, color, intensity, range, radius, inner, outer,
                                                shadows, hideMesh)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SurfaceMaterial, id, name, albedo, normal, orm, emissive,
                                                uScale, vScale, normalScale, occlusion, opacity, cutoff, glow,
                                                glowColor, alpha, unlit)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SpriteFrame, cell, ticks)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SpriteClip, id, name, columns, rows, fps, frames)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Action, id, name, bindings)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Response, action, kind, vector)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BoxTaper, face, scale)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BoxBevel, radius, segments)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Entity, id, name, path, shape, position, rotation, size,
                                                velocity, color, roughness, metallic, emission, body,
                                                collider, mass, friction, restitution, rotateBody,
                                                angularVelocity, enabled, locked, segments, keys, animation,
                                                light, material, castShadow, category, mask, sensor,
                                                spriteClip, flipX, flipY, responses, taper, detailPixels,
                                                bevel, gravityScale)
static void to_json(json& j, CameraView v) {
    j = std::string(viewName(v));
}
static void from_json(const json& j, CameraView& v) {
    v = parseView(j.get_ref<const std::string&>());
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Camera, position, target, fov, span, view, apertureMm,
                                                focusMeters)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Environment, sun, background, intensity, ambient, exposure,
                                                shadows, sunColor, bloom, threshold, fog, fogColor, sky,
                                                skyGain, skyYaw, showSky, sunDiameter)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(PhysicsSettings, gravity, damping, hz, iterations,
                                                angularDamping, maxSubsteps, continuous)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(AudioClip, path, start, trim, duration, gain, fadeIn, fadeOut,
                                                balance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Keyframe, time, camera, cut)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ForceField, id, kind, enabled, center, direction, radius,
                                                feather, strength, softening, accelerationLimit, response,
                                                speedLimit, start, propagationSpeed, rise, mask)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Scene, name, dimension, style, camera, environment, physics,
                                                entities, duration, keys, audio, renderScale, materials,
                                                fields, spriteClips, actions)

Camera defaultCamera(Dimension dim) {
    if (dim == Dimension::Flat)
        return {{0, 0, -12}, {0, 0, 0}, 45, 10};
    if (dim == Dimension::Layered)
        return {{0, 2.6f, -13}, {0, 0, 0}, 42, 10};
    return {};
}
static Vec3 mix(Vec3 a, Vec3 b, float u) {
    return {std::lerp(a.x, b.x, u), std::lerp(a.y, b.y, u), std::lerp(a.z, b.z, u)};
}
template <class Key> struct Interval {
    const Key& from;
    const Key& to;
    float weight;
};
// Caller supplies a nonempty, time-ordered track. Cuts belong to the incoming key.
template <class Key> static Interval<Key> interval(const std::vector<Key>& keys, double t) {
    auto i = std::upper_bound(keys.begin(), keys.end(), t,
                              [](double time, const Key& k) { return time < k.time; });
    if (i == keys.begin())
        return {*i, *i, 0};
    const auto& a = *(i - 1);
    if (i == keys.end() || i->cut)
        return {a, a, 0};
    const float u = float((t - a.time) / (double(i->time) - a.time));
    return {a, *i, u * u * (3 - 2 * u)};
}
Camera sampleCamera(const Scene& s, double t) {
    if (!std::isfinite(t))
        throw runtime_error("Invalid camera sample time");
    if (s.keys.empty())
        return s.camera;
    const auto [a, b, u] = interval(s.keys, t);
    // A change of view is a cut, even when a dimension
    // currently ignores the destination view. The incoming key owns its time.
    if (u == 0 || a.camera.view != b.camera.view)
        return a.camera;
    auto& x = a.camera;
    auto& y = b.camera;
    Camera result{mix(x.position, y.position, u),
                  mix(x.target, y.target, u),
                  std::lerp(x.fov, y.fov, u),
                  std::lerp(x.span, y.span, u),
                  x.view,
                  std::lerp(x.apertureMm, y.apertureMm, u),
                  std::lerp(x.focusMeters, y.focusMeters, u)};
    // Avoid an undefined look vector during an exact crossing through the target.
    if (!validCameraDirection(result))
        result.position.z = result.target.z + (result.target.z < 0 ? .125f : -.125f);
    return result;
}
void sampleTransforms(Scene& s, double t) {
    if (!std::isfinite(t))
        throw runtime_error("Invalid transform sample time");
    s.sampleTime = t;
    for (auto& e : s.entities) {
        if (e.keys.empty())
            continue;
        const auto [a, b, u] = interval(e.keys, t);
        e.position = mix(a.position, b.position, u);
        // Unwrapped Euler components preserve intentional multi-turn spins.
        e.rotation = mix(a.rotation, b.rotation, u);
        e.size = mix(a.size, b.size, u);
    }
}
template <class Key> static void storeKey(std::vector<Key>& keys, Key key, float duration) {
    const float t = key.time;
    if (!std::isfinite(t) || t < 0 || t > duration)
        throw runtime_error("Key outside the sequence");
    auto i =
        std::lower_bound(keys.begin(), keys.end(), t, [](const Key& k, float time) { return k.time < time; });
    if (i != keys.end() && std::abs(i->time - t) < .0001f)
        *i = key;
    else if (i != keys.begin() && std::abs((i - 1)->time - t) < .0001f)
        *(i - 1) = key;
    else
        keys.insert(i, key);
}
void setKey(Scene& s, float t, const Camera& c, bool cut) {
    storeKey(s.keys, Keyframe{t, c, cut}, s.duration);
}
Entity* find(Scene& s, uint32_t id) {
    for (auto& e : s.entities)
        if (e.id == id)
            return &e;
    return nullptr;
}
uint32_t nextId(const Scene& s) {
    uint32_t id = 1;
    for (auto& e : s.entities)
        id = std::max(id, e.id + 1);
    if (id > 0x7fffffff) {
        std::unordered_set<uint32_t> used;
        for (const auto& e : s.entities)
            used.insert(e.id);
        id = 1;
        while (used.contains(id))
            ++id;
    }
    return id;
}

static void require(bool ok, const char* what) {
    if (!ok)
        throw runtime_error(std::string("Invalid ") + what);
}
static bool range(float x, float a, float b) {
    return x >= a && x <= b;
}
static bool valid(Vec3 v, float a = -1000000, float b = 1000000) {
    return range(v.x, a, b) && range(v.y, a, b) && range(v.z, a, b);
}
static void check(const TransformKey& k) {
    require(valid(k.position) && valid(k.rotation) && valid(k.size, .0001f, 100000), "transform key");
}
void setTransformKey(Entity& e, float t, bool cut) {
    const TransformKey key{t, e.position, e.rotation, e.size, cut};
    check(key);
    storeKey(e.keys, key, 3600);
}
static void checkLens(double apertureMm, double focusMeters) {
    require(apertureMm >= minApertureMm && apertureMm <= maxApertureMm, "camera apertureMm (0 to 250 mm)");
    require(focusMeters >= minFocusMeters && focusMeters <= maxFocusMeters,
            "camera focusMeters (0.05 to 3500 m)");
}
static void checkSunDiameter(double degrees) {
    require(degrees >= 0 && degrees <= maxSunDiameter && (degrees == 0 || float(degrees) > 0),
            "environment sunDiameter (0 to 5 degrees)");
}
static void check(const Camera& c) {
    require(valid(c.position) && valid(c.target) && range(c.fov, 5, 145) && range(c.span, .01f, 10000),
            "camera or lens");
    require(supportsView(Dimension::Space, c.view), "camera view");
    require(validCameraDirection(c), "camera direction");
    checkLens(c.apertureMm, c.focusMeters);
}
static bool label(const std::string& t) {
    return !t.empty() && t.size() <= 160 && t.find('\0') == t.npos;
}
float transitionWeight(const Animation& a, double seconds) {
    if (a.nextClip < 0 || seconds < a.transitionStart)
        return 0;
    const double time = seconds - a.transitionStart;
    if (time >= a.transitionDuration)
        return 1;
    const double u = time / a.transitionDuration;
    return float(u * u * (3 - 2 * u));
}

static void checkTransition(int clip, int target, double start, double duration, double offset) {
    constexpr Animation defaults{};
    if (target == -1) {
        require(start == defaults.transitionStart && duration == defaults.transitionDuration &&
                    offset == defaults.nextOffset,
                "transition timing without a destination clip");
        return;
    }
    require(clip >= 0 && target >= 0 && target < 4096, "source and destination clips");
    auto seconds = [](double t) { return t >= 0 && t <= maxTransitionSeconds && (t == 0 || float(t) > 0); };
    require(seconds(start) && seconds(duration) && seconds(std::abs(offset)), "model transition timing");
}

float bevelRadius(const Entity& e) {
    return std::min(e.bevel.radius, maxBevelFraction * std::min({e.size.x, e.size.y, e.size.z}));
}

void validate(const Scene& s) {
    require(label(s.name) && s.entities.size() <= 100000, "scene name or object count");
    validateFields(s.fields, s.dimension);
    validateSprites(s);
    validateActions(s.actions);
    validateResponses(s);
    require(range(s.renderScale, .25f, 2), "render scale");
    check(s.camera);
    const auto& p = s.physics;
    require(valid(p.gravity, -1000, 1000) && range(p.damping, 0, 100) && p.hz >= 1 && p.hz <= 1000 &&
                p.iterations >= 1 && p.iterations <= 64 && range(p.angularDamping, 0, 100) &&
                p.maxSubsteps >= 1 && p.maxSubsteps <= 128,
            "physics settings");
    const auto& w = s.environment;
    checkSunDiameter(w.sunDiameter);
    require(valid(w.sun, -10, 10) && std::hypot(w.sun.x, w.sun.y, w.sun.z) > .001f &&
                valid(w.background, 0, 1) && range(w.exposure, .01f, 10) && range(w.intensity, 0, 100) &&
                range(w.ambient, 0, 10),
            "environment");
    require(range(s.duration, .25f, 3600), "duration");
    require(valid(w.sunColor, 0, 1) && valid(w.fogColor, 0, 1) && range(w.bloom, 0, 3) &&
                range(w.threshold, 0, 100) && range(w.fog, 0, 10),
            "post processing");
    require(range(w.skyGain, 0, 1000) && range(w.skyYaw, -36000, 36000), "sky environment");
    if (!w.sky.empty())
        localFile(w.sky);
    require(s.materials.size() <= 8192, "material library size");
    std::unordered_set<uint32_t> materialIds;
    for (const auto& m : s.materials) {
        require(m.id && m.id <= 0x7fffffff && materialIds.insert(m.id).second && label(m.name),
                "material identity");
        require(range(m.uScale, .001f, 4096) && range(m.vScale, .001f, 4096) && range(m.normalScale, 0, 10) &&
                    range(m.occlusion, 0, 1) && range(m.opacity, 0, 1) && range(m.cutoff, 0, 1) &&
                    range(m.glow, 0, 1000) && valid(m.glowColor, 0, 1),
                "material controls");
        for (auto* file : {&m.albedo, &m.normal, &m.orm, &m.emissive})
            if (!file->empty())
                localFile(*file);
    }
    int activeLights = 0;
    std::unordered_set<uint32_t> ids;
    for (const auto& e : s.entities) {
        require(e.id && e.id <= 0x7fffffff && ids.insert(e.id).second, "or duplicate entity ID");
        require(label(e.name) && valid(e.position) && valid(e.rotation) && valid(e.velocity) &&
                    valid(e.size, .0001f, 100000),
                "transform or name");
        require(valid(e.color, 0, 1) && range(e.roughness, 0, 1) && range(e.metallic, 0, 1) &&
                    range(e.emission, 0, 100),
                "material");
        require(range(e.mass, .0001f, 1e6f) && range(e.friction, 0, 10) && range(e.restitution, 0, 1) &&
                    valid(e.angularVelocity),
                "body");
        require(e.segments >= 6 && e.segments <= 128, "mesh detail");
        require(e.detailPixels == 0 || range(e.detailPixels, minDetailPixels, maxDetailPixels),
                "detailPixels must be zero or between 0.125 and 16");
        require(e.detailPixels == 0 || e.shape == Shape::Sphere || e.shape == Shape::Cylinder,
                "automatic mesh detail requires a sphere or cylinder");
        require(validBoxTaper(e.taper), "box taper face or scale (0.05 to 1)");
        require(e.shape == Shape::Box || e.taper == BoxTaper{}, "taper on a non-box shape");
        require(validBoxBevel(e.bevel), "box bevel radius (0 to 49000 m) or segments (1 to 8)");
        require(e.shape == Shape::Box || e.bevel == BoxBevel{}, "bevel on a non-box shape");
        require(range(e.gravityScale, -maxGravityScale, maxGravityScale), "gravityScale (-10 to 10)");
        require(e.category > 0 && e.category <= 0x7fffffffu && e.mask <= 0x7fffffffu, "collision filters");
        require(!e.material || materialIds.contains(e.material), "unknown material ID");
        const auto& l = e.light;
        require(valid(l.color, 0, 1) && range(l.intensity, 0, 1e6f) && range(l.range, .05f, 20000) &&
                    range(l.radius, .001f, 100) && range(l.inner, 0, 88) &&
                    range(l.outer, l.inner + .01f, 89),
                "local light");
        if (e.enabled && l.kind != LightKind::Off)
            require(++activeLights <= 128, "more than 128 local lights");
        const auto& anim = e.animation;
        checkTransition(anim.clip, anim.nextClip, anim.transitionStart, anim.transitionDuration,
                        anim.nextOffset);
        require(anim.clip >= -1 && anim.clip < 4096 && range(anim.speed, -100, 100) &&
                    range(anim.offset, -86400, 86400) && (anim.clip < 0 || e.shape == Shape::Model),
                "model animation");
        float previous = -1;
        for (const auto& k : e.keys) {
            require(range(k.time, 0, s.duration) && k.time > previous, "transform key time or order");
            check(k);
            previous = k.time;
        }
        if (e.shape == Shape::Model || e.shape == Shape::Sprite)
            localFile(e.path);
    }
    float prev = -1;
    for (const auto& k : s.keys) {
        check(k.camera);
        require(range(k.time, 0, s.duration) && k.time > prev, "key time or order");
        prev = k.time;
    }
    for (const auto& c : s.audio) {
        localFile(c.path);
        require(range(c.start, 0, 3600) && range(c.trim, 0, 86400) && range(c.duration, .001f, 86400) &&
                    range(c.gain, 0, 8),
                "audio clip");
        require(range(c.fadeIn, 0, c.duration) && range(c.fadeOut, 0, c.duration) && range(c.balance, -1, 1),
                "audio fades or balance");
    }
}
std::string serializeScene(const Scene& scene) {
    validate(scene);
    json j = scene;
    j["version"] = 1;
    return j.dump(2);
}
static void fields(const json& j, const json& defaults) {
    require(j.is_object(), "object");
    for (const auto& [k, v] : j.items()) {
        if (!defaults.contains(k))
            throw runtime_error("Unknown field " + k);
        auto& d = defaults[k];
        if (d.is_object()) {
            fields(v, d);
            // Reject out-of-range JSON values before narrowing them to a float
            // could turn a small negative diameter into zero or round to a limit.
            if (k == "camera")
                checkLens(v.value("apertureMm", Lens{}.apertureMm),
                          v.value("focusMeters", Lens{}.focusMeters));
            if (k == "environment")
                checkSunDiameter(v.value("sunDiameter", 0.));
        }
        if (d.is_number_integer()) {
            // A mixed signed/unsigned JSON comparison can alias UINT64_MAX to -1.
            if (v.is_number_unsigned())
                require(v.get<json::number_unsigned_t>() <= 0x7fffffff, "integer field");
            else
                require(v.is_number_integer() && v >= std::min(0, d.get<int>()) && v <= 0x7fffffff,
                        "integer field");
        } else if (d.is_number())
            require(v.is_number(), "numeric field");
        else
            require(d.type() == v.type(), "field type");
    }
}
Scene parseScene(const std::string& text) {
    const auto j = json::parse(text);
    require(j.is_object() && j.contains("version") && j.at("version") == 1 && j.contains("entities"),
            "version or missing entities");
    json defaults = Scene{};
    defaults["version"] = 1;
    fields(j, defaults);
    if (j.contains("actions")) {
        const auto& actions = j.at("actions");
        require(actions.size() <= maxActions, "action count");
        const json action = Action{};
        for (const auto& entry : actions) {
            fields(entry, action);
            if (entry.contains("bindings")) {
                const auto& bindings = entry.at("bindings");
                require(bindings.size() <= maxActionBindings, "binding count");
                for (const auto& binding : bindings)
                    require(binding.is_string(), "binding name");
            }
        }
    }
    const json e = Entity{}, k = Keyframe{}, a = AudioClip{}, transform = TransformKey{};
    const json response = Response{};
    size_t responseCount = 0;
    for (auto& v : j.at("entities")) {
        fields(v, e);
        if (auto it = v.find("animation"); it != v.end()) {
            constexpr Animation d{};
            checkTransition(it->value("clip", d.clip), it->value("nextClip", d.nextClip),
                            it->value("transitionStart", double(d.transitionStart)),
                            it->value("transitionDuration", double(d.transitionDuration)),
                            it->value("nextOffset", double(d.nextOffset)));
        }
        // Check the JSON numbers before binary32 conversion can round an
        // out-of-range value onto a limit or erase a nonzero setting.
        if (v.contains("bevel")) {
            const double radius = v.at("bevel").value("radius", 0.);
            require(radius >= 0 && radius <= maxBevelRadius && (radius == 0 || float(radius) > 0),
                    "box bevel radius (0 to 49000 m)");
        }
        if (v.contains("gravityScale")) {
            const double scale = v.at("gravityScale");
            require(scale >= -maxGravityScale && scale <= maxGravityScale &&
                        (scale == 0 || float(scale) != 0),
                    "gravityScale (-10 to 10)");
        }
        if (v.contains("responses")) {
            const auto& responses = v.at("responses");
            responseCount += responses.size();
            require(responses.size() <= maxEntityResponses && responseCount <= maxSceneResponses,
                    "response count");
            for (const auto& entry : responses)
                fields(entry, response);
        }
        if (v.contains("keys"))
            for (const auto& key : v.at("keys"))
                fields(key, transform);
    }
    if (j.contains("keys"))
        for (auto& v : j.at("keys"))
            fields(v, k);
    if (j.contains("audio"))
        for (auto& v : j.at("audio")) {
            fields(v, a);
            // Catch invalid edits on either side of a float rounding boundary.
            const double duration = v.value("duration", double(AudioClip{}.duration));
            for (const char* key : {"fadeIn", "fadeOut", "balance"}) {
                const double value = v.value(key, 0.);
                const bool pan = std::string_view(key) == "balance";
                require((pan ? std::abs(value) <= 1 : value >= 0 && value <= duration) &&
                            (value == 0 || float(value) != 0),
                        "audio fades or balance");
            }
        }
    if (j.contains("materials")) {
        const json m = SurfaceMaterial{};
        for (auto& v : j.at("materials"))
            fields(v, m);
    }
    if (j.contains("fields")) {
        const auto& sources = j.at("fields");
        require(sources.size() <= maxFields, "field count");
        const json source = ForceField{};
        for (const auto& v : sources)
            fields(v, source);
    }
    if (j.contains("spriteClips")) {
        const auto& clips = j.at("spriteClips");
        require(clips.size() <= 4096, "sprite clip count");
        const json clip = SpriteClip{}, entry = SpriteFrame{};
        size_t count = 0;
        for (const auto& c : clips) {
            fields(c, clip);
            if (c.contains("frames")) {
                const auto& frames = c.at("frames");
                count += frames.size();
                require(frames.size() <= 4096 && count <= 65536, "sprite frame count");
                for (const auto& v : frames)
                    fields(v, entry);
            }
        }
    }
    Scene s = j.get<Scene>();
    if (!j.contains("camera"))
        s.camera = defaultCamera(s.dimension);
    validate(s);
    return s;
}
void resolveAssets(Scene& s, const std::string& sceneFile) {
    auto base = localFile(sceneFile).parent_path();
    visitAssetPaths(s, [&](std::string& p) { p = utf8((base / nativePath(p)).lexically_normal().native()); });
    validate(s);
}
bool referencesAsset(const Scene& s, const std::string& path) {
    auto dest = localFile(path);
    bool found = false;
    visitAssetPaths(s, [&](const auto& p) {
        if (found)
            return;
        auto asset = localFile(p);
        std::error_code ec;
        found = samePath(dest, asset) || fs::equivalent(dest, asset, ec);
    });
    return found;
}
Scene loadScene(const std::string& path) {
    auto b = readBytes(path, maxSceneBytes);
    auto s = parseScene(std::string(b.begin(), b.end()));
    resolveAssets(s, path);
    return s;
}
static void omitDefaults(json& value, const json& defaults) {
    for (auto it = value.begin(); it != value.end();) {
        if (it.value() == defaults.at(it.key()))
            it = value.erase(it);
        else
            ++it;
    }
}
// Keep only one object's document tree alive. A compact file can contain
// many ordinary objects and keys whose expanded defaults exceed the read limit.
std::string sceneDocument(Scene&& scene, size_t byteBudget) {
    const auto limit = std::min(byteBudget, maxSceneBytes);
    validate(scene);
    auto objects = std::exchange(scene.entities, {});
    json header = scene;
    header.erase("entities");
    if (scene.environment.sunDiameter == 0)
        header.at("environment").erase("sunDiameter");
    for (auto& clip : header.at("audio"))
        for (const char* key : {"fadeIn", "fadeOut", "balance"})
            if (clip.at(key) == 0)
                clip.erase(key);
    // Preserve the legacy shape of a sharp, default-focus camera on disk.
    const auto compactCamera = [](json& camera) {
        if (camera.at("view") == "free")
            camera.erase("view");
        if (camera.at("apertureMm") == Camera{}.apertureMm)
            camera.erase("apertureMm");
        if (camera.at("focusMeters") == Camera{}.focusMeters)
            camera.erase("focusMeters");
    };
    compactCamera(header.at("camera"));
    for (auto& key : header["keys"])
        compactCamera(key.at("camera"));
    if (scene.actions.empty())
        header.erase("actions");
    else {
        const json defaults = Action{};
        for (auto& action : header["actions"])
            omitDefaults(action, defaults);
    }
    // Older readers can still load files that do not use field sources.
    if (scene.fields.empty())
        header.erase("fields");
    else {
        const json defaults = ForceField{};
        for (auto& source : header["fields"])
            omitDefaults(source, defaults);
    }
    if (scene.spriteClips.empty())
        header.erase("spriteClips");
    else {
        const json defaults = SpriteClip{}, frame = SpriteFrame{};
        for (auto& clip : header["spriteClips"]) {
            omitDefaults(clip, defaults);
            if (auto i = clip.find("frames"); i != clip.end())
                for (auto& entry : *i)
                    omitDefaults(entry, frame);
        }
    }
    header["version"] = 1;
    std::string text = "{\n";
    const auto append = [&](std::string_view part) {
        if (text.size() > limit || part.size() > limit - text.size())
            throw runtime_error("Scene exceeds the save budget (" + std::to_string(limit) + " bytes)");
        text.append(part);
    };
    for (const auto& [key, value] : header.items()) {
        append("  ");
        append(json(key).dump());
        append(": ");
        append(value.dump());
        append(",\n");
    }
    append("  \"entities\": [");
    const json defaults = Entity{}, keyDefaults = TransformKey{}, responseDefaults = Response{};
    bool first = true;
    for (const auto& object : objects) {
        json entry = object;
        omitDefaults(entry, defaults);
        // Retain the original four-field animation record for single clips.
        if (auto it = entry.find("animation"); it != entry.end() && object.animation.nextClip == -1) {
            for (const char* field : {"nextClip", "transitionStart", "transitionDuration", "nextOffset"})
                it->erase(field);
        }
        if (auto i = entry.find("keys"); i != entry.end())
            for (auto& key : *i)
                omitDefaults(key, keyDefaults);
        if (auto i = entry.find("responses"); i != entry.end())
            for (auto& response : *i)
                omitDefaults(response, responseDefaults);
        append(first ? "\n    " : ",\n    ");
        append(entry.dump());
        first = false;
    }
    append(first ? "]\n}\n" : "\n  ]\n}\n");
    return text;
}
void saveScene(const Scene& source, const std::string& path, bool replace, size_t byteBudget) {
    const auto dest = localFile(path);
    auto scene = source;
    if (referencesAsset(scene, path))
        throw runtime_error("Cannot overwrite a referenced asset");
    visitAssetPaths(scene, [&](auto& p) {
        auto src = localFile(p);
        auto rel = src.lexically_relative(dest.parent_path());
        p = genericPath(rel.empty() ? src : rel);
    });
    const auto text = sceneDocument(std::move(scene), byteBudget);
    publish(dest, text.data(), text.size(), replace);
}
} // namespace meridian
