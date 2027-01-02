#pragma once
#include "engine/scene.hpp"
#include "engine/lens.hpp"
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

namespace meridian {
struct Model;
struct Exposure;

// Visibility counts enabled entities intersecting the camera frustum. Draws
// and triangles count geometry submissions before rasterization, excluding
// full-screen passes and the independent shadow pass.
struct RenderStats {
    uint32_t draws = 0, shadowDraws = 0, visible = 0, culled = 0;
    uint64_t triangles = 0;
    // One count per adaptive entity submitted to any pass. The selected
    // fields describe the primary selection and are zero when it was absent.
    struct CurveStats {
        uint32_t meshes = 0, saturated = 0, clipped = 0;
        int minSegments = 0, maxSegments = 0;
        uint32_t selectedId = 0;
        int selectedSegments = 0;
        bool selectedClipped = false, selectedSaturated = false;
    } curves;
    int width = 0, height = 0, shadowSize = 0;
    uint32_t instances = 0, shadowInstances = 0;
    uint64_t uploadBytes = 0;
    // Logical payload, excluding resource padding, heaps and driver memory.
    uint64_t assetBytes = 0;
    uint32_t assetLoads = 0, mapLoads = 0, materialUpdates = 0;
    uint32_t skyLoads = 0;
    uint64_t skyBytes = 0;
    uint32_t localLights = 0, culledLights = 0, lightTileReferences = 0;
    uint32_t shadowFaces = 0, shadowFaceDraws = 0, unshadowedByBudget = 0;
    uint64_t lightGridBytes = 0, shadowAtlasBytes = 0;
    uint64_t bloomBytes = 0, targetBytes = 0;
    uint32_t bloomPasses = 0;
    uint32_t posesEvaluated = 0;
    uint64_t animatedBytes = 0, rigBytes = 0;
    uint64_t poseScratchBytes = 0; // Reusable rig temporaries at the end of this draw.
    // Geometry and visibility describe the union at the final time. The
    // exposure totals count time samples, maximum views at one time, actual
    // color passes, pose evaluations and animated bytes for the entire image.
    uint32_t exposureSamples = 1;
    uint32_t lensSamples = 1, exposureViews = 1;
    uint32_t spatialSamples = 1; // Per internal pixel, independent of lens and shutter counts.
    uint64_t exposurePoses = 0, exposureAnimatedBytes = 0;
    uint64_t accumulationBytes = 0;
};

// CPU elapsed time includes driver calls. The GPU timestamp interval may
// include queue gaps. Neither measures presentation or the editor UI.
inline constexpr int profileCapacity = 240;
enum class GpuTiming { Pending, Ready, Disjoint, Unavailable, Busy };
struct FrameTiming {
    uint64_t serial = 0;
    double cpuMs = 0, prepareMs = 0, gpuMs = 0; // gpuMs is valid only for Ready.
    GpuTiming gpu = GpuTiming::Pending;
    RenderStats stats;
};

// Owns the off-screen viewport. Call all methods on the immediate context's
// thread. draw() unbinds the viewport when done; bind the UI target afterwards.
class Renderer {
  public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void init(ID3D11Device*, ID3D11DeviceContext*);
    // Profiling is opt-in for ordinary viewport draws. Turning it off drops
    // all history and releases its resources. Repeated calls are idempotent.
    // Reserve a larger GPU queue for offline bursts without presentation.
    // The queue depth is selected when starting a new session (1..240).
    void setProfiling(bool enabled, int gpuQueueDepth = 16);
    [[nodiscard]] bool profiling() const noexcept;
    // Oldest first. No flush or wait. Borrowed until the next renderer mutation.
    [[nodiscard]] std::span<const FrameTiming> profile();
    void clearAssets();
    void reloadAsset(const std::string& path);
    // Seed the same path cache used by draw from a validated import. No file
    // I/O, no retained copy of the decoded bind mesh, and no change on failure.
    void primeModel(const std::string& path, const Model& decoded);
    // A taper preview affects only the selected box. A style preview affects
    // this entire draw. Neither changes scene data or carries over to exports.
    void draw(const Scene&, int width, int height, bool grid, uint32_t selected = 0,
              const std::unordered_set<uint32_t>* group = nullptr, const BoxTaper* selectedTaper = nullptr,
              std::optional<Style> styleOverride = std::nullopt);
    // Export from an already validated scratch scene. Each tap updates its
    // camera, transforms and clock in place. The first warning stops export
    // and invalidates the unfinished image. Multi-tap images have no pick ID.
    void drawExposure(Scene& scratch, int width, int height, const Exposure&);
    // Current pose, including unkeyed edits. No sampling of recorded tracks.
    void drawStill(const Scene&, int width, int height, int lensSamples = defaultLensSamples,
                   int spatialSamples = 1);
    ID3D11ShaderResourceView* view() const;
    // Explicitly load a sheet outside the viewport, reusing a resident asset.
    // Throws on failure. Leaves the latest draw and its statistics untouched.
    void prepareSprite(const std::string& path);
    // Borrowed UNORM view of a resident sheet or shared sRGB color map for
    // the editor. Returns null and zeros on a cache miss. Retain before eviction.
    ID3D11ShaderResourceView* spriteView(const std::string& path, int& width, int& height) const;
    // Both read operations refer to the last completed draw. Only pick()'s
    // requested texel is transferred. Caller coordinates are normalized top-left.
    uint32_t pick(const Scene&, float normalizedX, float normalizedY) const;
    std::vector<uint8_t> pixels() const; // output size, RGBA8, top-down
    const std::string& warning() const;
    RenderStats stats() const;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace meridian
