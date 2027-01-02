#pragma once
#include "engine/scene.hpp"
#include "engine/box_types.hpp"
#include "engine/renderer.hpp"
#include "engine/rig.hpp"
#include "engine/runtime.hpp"
#include "engine/button_devices.hpp"
#include "engine/shutter.hpp"
#include "engine/sprites.hpp"
#include "engine/media.hpp"
#include "engine/package.hpp"
#include "editor/actions.hpp"
#include "editor/platform.hpp"
#include "imgui.h"
#include <d3d11.h>
#include "engine/com_ptr.hpp"
#include <array>
#include <deque>
#include <memory>
#include <unordered_set>
#include <filesystem>
#include <future>
#include <optional>
#include <span>

namespace meridian {
// Window input and swap-chain buffers use physical pixels. Layout, hit areas and
// gestures use one 96-DPI coordinate space, including on mixed-density desktops.
struct DisplayScale {
    static constexpr int minWidth = 904, minHeight = 571;
    float density = 1;
    static DisplayScale fit(unsigned dpi, int pixelWidth, int pixelHeight);
    ImVec2 logical(ImVec2 pixels) const { return {pixels.x / density, pixels.y / density}; }
    void apply(ImGuiIO& io) const {
        io.DisplaySize = logical(io.DisplaySize);
        io.DisplayFramebufferScale = {density, density};
    }
};

class Studio {
    friend struct StudioChecks;

  public:
    void init(NativeWindow, ID3D11Device*, ID3D11DeviceContext*);
    void frame(double dt);
    void open(const std::string&);
    void import(const std::string&);
    const std::string& snapshotError() const noexcept {
        return error.empty() ? viewportError : error;
    }
    bool mayClose();
    bool simulationKey(unsigned virtualKey, uint32_t flags, bool down);
    void suspendSimulation() noexcept;
    void devicesChanged() noexcept { devices.devicesChanged(); }
#ifndef _WIN32
    void deviceEvent(const SDL_Event& event) noexcept {
        if (simulating)
            devices.deviceEvent(runtime.input, event);
    }
#endif
    bool packaging() const noexcept { return project.job.valid(); }
    // A negative timeout sleeps until input. The first frame at the hover
    // threshold measures the tooltip, so wake once more to paint its contents.
    int idleWaitMs(ImGuiID hoverId, float hoverTime) const noexcept {
        const int worker = !wideView && profilePolls ? 16 : (packaging() ? 100 : -1);
        if (!hoverId) {
            // ImGui shares its delay across short gaps. Let that timer clear
            // before sleeping, or a different row after a long idle opens instantly.
            return hoverTime > 0 && worker < 0 ? 100 : worker;
        }
        const float remaining = ImGui::GetStyle().HoverDelayNormal - hoverTime;
        if (remaining <= 0)
            return remaining > -ImGui::GetIO().DeltaTime ? 1 : worker;
        const int delay = int(1000 * remaining) + 1;
        return worker < 0 || delay < worker ? delay : worker;
    }
    bool busy() const {
        return (simulating && !paused) || playing || writer != nullptr || !pendingPNG.empty() ||
               shot.pending || lightingShot.pending || spriteEdit.playing;
    }
    void alert(const std::string&);

  private:
    NativeWindow window{};
    ImFont *ui = nullptr, *serif = nullptr, *bold = nullptr, *symbols = nullptr;
    Renderer renderer;
    struct RigLabel {
        std::string text;
        uint32_t colorChannels = 0;
        bool operator==(const RigLabel&) const = default;
    };
    static std::vector<RigLabel> clipLabels(std::span<const ClipInfo> clips);
    std::string rigPath;
    std::vector<RigLabel> rigLabels;
    Runtime runtime;
    ButtonDevices devices;
    std::unique_ptr<Media> media;
    Scene scene, base, preview, motion;
    struct Snapshot {
        Scene data;
        uint64_t revision;
        size_t bytes;
        bool styleOnly = false;
    };
    std::deque<Snapshot> history, future;
    size_t historyBytes = 0;
    uint64_t revision = 1, nextRevision = 1, savedRevision = 1;
    std::filesystem::file_time_type sourceTime{};
    uintmax_t sourceBytes = 0;
    bool sourceRecorded = false, liveEdit = false;
    double lastZoom = -1;
    std::string path, status = "New scene", error, filter, viewportError;
    bool dirty = false, repaint = true, grid = true, snap = false, simulating = false, paused = false,
         playing = false;
    bool showHelp = false, showExport = false, wideView = false, showNew = false;
    bool showCommands = false, showStill = false, showLighting = false, focusFilter = false;
    bool showActions = false, showProject = false, lensExpanded = false;
    bool styleMenuOpen = false;
    std::optional<Style> stylePreview;
    uint64_t profilePin = 0, profileSerial = 0;
    int profileWindow = 0, profileScale = 4, profilePolls = 0;
    struct TaperDraft {
        uint32_t entity = 0;
        size_t index = 0;
        BoxTaper original, draft;
        bool picking = false, reveal = false;
        std::optional<BoxFace> hover;
        ImVec2 pixel{-1, -1};
    } taperEdit;
    ActionDraft actionEdit;
    ResponsePanel responsePanel;
    struct ProjectDialog {
        enum Focus { None, Name, Browse, Done } focus = None;
        bool active = false;
        PlaybackMode mode = PlaybackMode::Simulation;
        std::string name, parent, destination, error;
        std::optional<ProjectReport> report;
        std::future<ProjectReport> job;
    } project;
    int commandIndex = 0, stillPreset = 2, stillWidth = 1920, stillHeight = 1080;
    std::string query, pendingPNG;
    struct ShutterControls {
        bool enabled = false;
        int samples = 8;
        float angle = 180;
        int lensSamples = defaultLensSamples;
        int spatialSamples = 1;
        Shutter settings() const noexcept {
            return {enabled ? samples : 1, angle, lensSamples, spatialSamples};
        }
        int draws() const noexcept { return enabled && angle > 0 ? samples : 1; }
    } movieShutter, frameShutter;
    ShutterPlan moviePlan;
    bool recordedFrame = false, movieUsesLens = false;
    struct ShotSampling {
        double time = 0;
        int samples = 1, fps = 0, lensSamples = 1, spatialSamples = 1;
        float angle = 0, apertureMm = 0, focusMeters = 0;
        bool recorded = false;
        bool operator==(const ShotSampling&) const = default;
    };
    struct ShotPreview {
        ComPtr<ID3D11ShaderResourceView> texture;
        int width = 0, height = 0;
        uint64_t revision = 0;
        ShotSampling sampling;
        bool pending = false;
        std::string error;
        RenderStats stats;
    } shot, lightingShot;
    struct {
        SpriteClip clip;
        uint32_t entity = 0;
        uint64_t revision = 0;
        int step = -1, cell = 0, ticks = 1, users = 0;
        bool create = false, playing = false, reveal = false, confirmDelete = false;
        double start = 0;
        std::unique_ptr<SpriteTimeline> timeline;
        ComPtr<ID3D11ShaderResourceView> texture;
        int width = 0, height = 0;
        std::string error, imageError;
    } spriteEdit;
    struct {
        std::vector<size_t> rows;
        uint64_t revision = 0;
        uint32_t id = 0;
        bool open = false;
    } unusedClips;
    bool showSprite = false;
    ComPtr<ID3D11ShaderResourceView> spriteAtlas;
    SpriteLibrary spriteLibrary;
    uint64_t spriteRevision = 0;
    bool viewMoved = false, wasDirty = false;
    Camera initialView;
    float translationSnap = .25f, angleSnap = 15.f, scaleSnap = .1f;
    bool individualOrigins = false;
    struct Target {
        size_t index;
        uint32_t id;
        Vec3 position, rotation, size;
    };
    struct Gesture {
        int mode = 0, axis = -1;
        bool changed = false, wasDirty = false, append = false, individualOrigins = false;
        ImVec2 start{}, direction{}, center{}, ringX{}, ringY{};
        float units = 1, angle = 0, previous = 0;
        Vec3 pivot{}, side{}, up{};
        std::vector<Target> targets;
    } drag;
    int workspace = 0, tool = 0, viewWidth = 0, viewHeight = 0, clipIndex = -1;
    uint32_t selection = 0;
    uint32_t anchor = 0, inspectedLight = 0;
    uint32_t fieldSelection = 0;
    bool revealField = false;
    struct {
        uint32_t viewport = 0, hierarchy = 0;
    } firstPick;
    std::unordered_set<uint32_t> chosen;
    std::vector<size_t> matches;
    std::string appliedFilter;
    uint64_t filterRevision = 0;
    bool scrollToSelection = false;
    double time = 0;
    inline static constexpr int movieHz[] = {24, 30, 60};
    inline static constexpr int movieHeights[] = {480, 720, 1080, 1440, 2160};
    int output = 1, fpsIndex = 0, exportIndex = 0, frameCount = 0;
    bool savingMovie = false;
    double playStart = 0;
    std::unique_ptr<MovieWriter> writer;
    std::string moviePath;
    void commit(const char* label = "Modified", std::optional<Style> style = {});
    void recordStyle(std::deque<Snapshot>&, Style);
    void pushSnapshot(std::deque<Snapshot>&, Scene&&);
    void rememberFile();
    void zoomChanged();
    void undo(bool redo);
    void loaded(Scene, const std::string&);
    void changeDimension(Dimension);
    void select(uint32_t id, bool toggle = false);
    void rangeSelect(size_t row, bool append);
    void selectAll();
    void refreshFilter();
    void setVisibility(uint32_t id);
    void setLocked(uint32_t id);
    void switchWorkspace(int next);
    void cancelGesture();
    void beginTransform(int mode, int axis, ImVec2 mouse);
    void applyTransform(Vec3 offset, float angle, Vec3 scale);
    void endTransform();
    void deleteKey();
    void add(Entity, bool frameOnAdd = false);
    void cacheImportedModel(const std::string& file, const Model& decoded);
    void primitive(Shape);
    void addLight(LightKind);
    ForceField* selectedField();
    void selectField(uint32_t id);
    void addField(FieldKind kind, const ForceField* copy = nullptr);
    bool fieldRows(bool accept);
    void fieldControls(ForceField&);
    void clearFields();
    void toggleField();
    void remove();
    void duplicate();
    static bool placeCamera(Camera&, Vec3 target, Vec3 offset, bool frame = false);
    void frameSelection();
    void focus();
    void simulate();
    bool simulationBound(std::string_view token) const noexcept;
    void togglePause();
    void singleStep();
    void sampleDevices();
    void endPlay();
    void seek(double t);
    void toggleMovie();
    bool protectedOutput(const std::string& file) const;
    bool startMovie(const std::string& file);
    void exportFrame();
    void exportPNG();
    void drawRecordedFrame(int width, int height);
    bool shutterControls(ShutterControls&, bool available);
    void beginActionEdit(uint32_t id = 0);
    bool applyActionEdit();
    void actionDialog();
    void responseControls(Entity&);
    bool addResponse(Entity&);
    void projectDialog();
    static const char* projectNameIssue(const std::string& name);
    bool startProject();
    void pollProject();
    void renderShotPreview(bool lighting);
    void showShotPreview(ShotPreview&, int targetWidth, int targetHeight, float height, bool changing = false,
                         int lensSamples = 1);
    void palette();
    void snapOptions();
    void setIndividualOrigins(bool enabled);
    void groupInspector();
    Entity* taperBox();
    bool beginTaper();
    bool applyTaper();
    void cancelTaper();
    void taperControls(Entity&);
    const BoxTaper* previewTaper();
    std::optional<BoxFace> taperHit(float u, float v);
    std::optional<std::array<Vec3, 4>> taperPointer(float u, float v, bool hover);
    bool reorderLayers(int amount);
    void layerActions();
    void spriteControls(Entity&);
    void spriteTiming(const Entity&, bool sequence);
    void spriteDialog();
    void spriteSheetPanel(const Entity&, int width, int height);
    void spriteOrderPanel();
    void selectSpriteStep(int index);
    void beginSpriteEdit(Entity&, bool create);
    bool applySpriteEdit();
    bool assignSpriteClip(Entity&, uint32_t id);
    bool deleteSpriteClip(Entity&);
    void unusedClipDialog();
    bool deleteUnusedClip(uint32_t id);
    const SpriteTimeline* spriteTimeline(uint32_t id);
    bool jumpSpriteFrame(uint32_t entity, int frame, int cycleDelta = 0);
    void save(bool copy);
    void key(bool cut);
    Media& audio();
    void header(float w);
    void section(const char* title);
    float footerControl(float w);
    void footer(float w, float controlWidth);
    bool canProfile() const;
    void togglePerformance(bool restart = false);
    void performancePanel();
    void sidebar(float w);
    void inspector();
    void settings();
    void cameraViewMenu(float available, bool shelf);
    void setCameraView(CameraView);
    void cameraControls();
    void resetCamera();
    void dynamics(Entity*);
    void setSky(const std::string& file);
    void rigControls(Entity&);
    void lightingControls(Entity*);
    void previewLighting();
    void surfaceControls(Entity&);
    void timeline();
    void soundControls();
    void soundLane(ImVec2 origin, float length);
    void styleSelector(float width);
    void drawViewport(int w, int h);
    void viewportFailed(const char* reason);
    void retryPanel(ImVec2 origin, int width, int height);
    void screen();
    void modals();
    void actions();
    void changed(bool live);
    std::string choose(bool save, desktop::FileFilter filter);
};
} // namespace meridian
