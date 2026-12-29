#include "engine/files.hpp"
#include "engine/media.hpp"
#include "engine/renderer.hpp"
#include "rig-fixtures.hpp"
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

namespace {
using namespace meridian;
using Microsoft::WRL::ComPtr;
constexpr int width = 320, height = 180, fps = 24, count = 18;
constexpr LONGLONG ticks = 10'000'000;
enum class Subject { Camera, Skin };
using Image = std::array<int, (width / 4) * (height / 4)>;
using Sequence = std::vector<Image>;

void expect(bool result, const char* message) {
    if (!result)
        throw std::runtime_error(message);
}
void check(HRESULT hr, const char* message) {
    if (FAILED(hr))
        throw std::runtime_error(std::string(message) + " HRESULT " + std::to_string(hr));
}

struct Fixture {
    fs::path dir = fs::temp_directory_path() / (L"meridian-film-" + std::to_wstring(GetCurrentProcessId()) +
                                                L"-" + std::to_wstring(GetTickCount64()));
    fs::path sound = dir / L"silence.wav", movie = dir / L"capture.mp4", model = dir / L"skin.glb";
    Fixture() { expect(fs::create_directory(dir), "Temporary file collision"); }
    ~Fixture() {
        std::error_code ec;
        fs::remove(movie, ec);
        fs::remove(sound, ec);
        fs::remove(model, ec);
        fs::remove(dir, ec);
    }
    void writeSilence() const {
        constexpr uint32_t hz = 48000, bytes = 2 * hz * count / fps;
        std::ofstream out(sound, std::ios::binary);
        auto put = [&](auto n) { out.write(reinterpret_cast<const char*>(&n), sizeof n); };
        out.write("RIFF", 4);
        put(uint32_t(36 + bytes));
        out.write("WAVEfmt ", 8);
        put(uint32_t(16));
        put(uint16_t(1));
        put(uint16_t(1));
        put(hz);
        put(uint32_t(hz * 2));
        put(uint16_t(2));
        put(uint16_t(16));
        out.write("data", 4);
        put(bytes);
        out.write(std::string(bytes, 0).data(), bytes);
        out.close();
        expect(bool(out), "Failed to write silence fixture");
    }
};

// Compare a regular grid of luma samples. H.264 is lossy, so a byte hash
// would depend on the local encoder. A frame-order error must still fail.
template <class Pixel> Image sample(Pixel pixel) {
    Image result{};
    size_t i = 0;
    for (int y = 2; y < height; y += 4)
        for (int x = 2; x < width; x += 4)
            result[i++] = pixel(x, y);
    return result;
}

double error(const Image& a, const Image& b) {
    int sum = 0;
    for (size_t i = 0; i < a.size(); ++i)
        sum += std::abs(a[i] - b[i]);
    return double(sum) / a.size();
}

void cameraScene(Scene& scene) {
    scene.style = Style::Cinematic;
    for (int n = 0; n < 2; ++n) {
        auto& e = scene.entities.emplace_back();
        e.id = n + 1;
        e.shape = n ? Shape::Sphere : Shape::Box;
        // The decoder checks luma. Keep both subjects distinct from the dark
        // background even after chroma subsampling and limited-range encoding.
        e.color = n ? Vec3{.05f, 1, .05f} : Vec3{1, .78f, .03f};
        e.size = {1.85f, 1.85f, 1.85f};
        e.emission = .5f;
        e.position = n ? Vec3{1.5f, -.22f, 0} : Vec3{-1.5f, .22f, 0};
    }
    const Camera left{{-1.5f, 0, -4}, {-1.5f, 0, 0}}, right{{1.5f, 0, -4}, {1.5f, 0, 0}};
    setKey(scene, 0, left);
    setKey(scene, 8.f / fps, right);
    setKey(scene, 12.f / fps, left, true);
    auto& moving = scene.entities.front();
    setTransformKey(moving, 12.f / fps);
    moving.position.y += 1.5f;
    setTransformKey(moving, 17.f / fps);
}

void skinScene(Scene& scene, const Fixture& fixture) {
    rigchecks::skin(false).save(fixture.model);
    scene.dimension = Dimension::Flat;
    scene.style = Style::Clean;
    scene.camera = defaultCamera(scene.dimension);
    scene.camera.span = 6;
    scene.environment.background = {0, 0, 0};
    auto& e = scene.entities.emplace_back();
    e.id = 23;
    e.shape = Shape::Model;
    e.path = utf8(fixture.model.wstring());
    e.size = {2, 2, .001f};
    e.color = {1, 1, 1};
    e.animation = {0, 2, 0, true}; // One-second clip loops at output frame 12.
}

Sequence record(const Fixture& fixture, Subject subject) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device,
                            nullptr, &context),
          "WARP");
    Renderer renderer;
    renderer.init(device.Get(), context.Get());
    Scene scene;
    scene.duration = float(count) / fps;
    scene.environment.shadows = false;
    scene.audio.push_back({utf8(fixture.sound.wstring()), 0, 0, scene.duration, 1});
    if (subject == Subject::Skin)
        skinScene(scene, fixture);
    else
        cameraScene(scene);
    validate(scene);
    MovieWriter writer(utf8(fixture.movie.wstring()), width, height, fps, scene.audio);
    Sequence original;
    for (int frame = 0; frame < count; ++frame) {
        scene.camera = sampleCamera(scene, float(frame) / fps);
        sampleTransforms(scene, float(frame) / fps);
        renderer.draw(scene, width, height, false);
        if (subject == Subject::Skin) {
            if (frame == 0 || frame == 11 || frame == 12)
                expect(renderer.pick(scene, 167.5f / width, 72.f / height) == (frame == 11 ? 23u : 0u),
                       "Skinned preview pick disagrees with the expected loop phase");
        } else {
            if (frame == 12)
                expect(renderer.pick(scene, .5f, .5f) == 1, "Before motion, object must cover center");
            if (frame == 17)
                expect(renderer.pick(scene, .5f, .5f) == 0, "After motion, object must clear center");
        }
        expect(renderer.warning().empty(), "Renderer warning");
        const auto rgba = renderer.pixels();
        expect(rgba.size() == width * height * 4, "Wrong viewport size");
        original.push_back(sample([&](int x, int y) {
            const auto p = rgba.data() + 4 * (y * width + x);
            return int(std::lround(16 + 219.0 * (.2126 * p[0] + .7152 * p[1] + .0722 * p[2]) / 255));
        }));
        writer.add(rgba);
    }
    writer.finish();
    return original;
}

Image decode(IMFSample* frame) {
    ComPtr<IMFMediaBuffer> bytes;
    check(frame->ConvertToContiguousBuffer(&bytes), "NV12 buffer");
    ComPtr<IMF2DBuffer> plane;
    BYTE* data = nullptr;
    if (SUCCEEDED(bytes.As(&plane))) {
        LONG stride = 0;
        check(plane->Lock2D(&data, &stride), "Lock decoder surface");
        auto image = sample([&](int x, int y) { return data[y * stride + x]; });
        check(plane->Unlock2D(), "Unlock decoder surface");
        return image;
    }
    DWORD length = 0;
    check(bytes->GetCurrentLength(&length), "NV12 size");
    expect(length >= width * height * 3 / 2, "Short NV12 buffer");
    check(bytes->Lock(&data, nullptr, nullptr), "Lock linear NV12");
    auto image = sample([&](int x, int y) { return data[y * width + x]; });
    check(bytes->Unlock(), "Unlock linear NV12");
    return image;
}

Sequence readMovie(const Fixture& fixture, const Sequence& original) {
    constexpr DWORD video = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    constexpr DWORD audio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromURL(fixture.movie.c_str(), nullptr, &reader), "Read movie");
    ComPtr<IMFMediaType> type;
    GUID id{};
    check(reader->GetNativeMediaType(audio, 0, &type), "Audio track");
    check(type->GetGUID(MF_MT_SUBTYPE, &id), "Audio codec");
    expect(id == MFAudioFormat_AAC, "Missing AAC");
    check(reader->SetStreamSelection(audio, FALSE), "Deselect audio");
    check(reader->GetNativeMediaType(video, 0, &type), "Video track");
    check(type->GetGUID(MF_MT_SUBTYPE, &id), "Video codec");
    expect(id == MFVideoFormat_H264, "Missing H.264");
    check(MFCreateMediaType(&type), "Decoder type");
    check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "Video output");
    check(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12), "NV12 output");
    check(reader->SetCurrentMediaType(video, nullptr, type.Get()), "Start decoder");
    check(reader->GetCurrentMediaType(video, &type), "Get decoded dimensions");
    UINT32 w, h;
    check(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h), "Frame size");
    expect(w == width && h == height, "Decoded dimensions changed");
    Sequence decoded;
    double worst = 0;
    for (;;) {
        DWORD flags = 0;
        LONGLONG stamp = 0;
        ComPtr<IMFSample> frame;
        check(reader->ReadSample(video, 0, nullptr, &flags, &stamp, &frame), "Decode video");
        if (frame) {
            const int i = int(decoded.size());
            expect(i < count && std::abs(stamp - i * ticks / fps) < 1000, "Frame count or timestamp");
            decoded.push_back(decode(frame.Get()));
            worst = std::max(worst, error(original[i], decoded.back()));
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
    }
    expect(decoded.size() == count, "Truncated video");
    expect(worst < 4, "Decoded luma does not match renderer");
    std::cout << count << " WARP frames, " << fps << " fps, H.264 + AAC. Peak mean luma error " << worst
              << '\n';
    return decoded;
}

void verifyCamera(const Sequence& original, const Sequence& decoded) {
    expect(error(decoded[0], decoded[4]) > 8 && error(decoded[4], decoded[8]) > 8, "Missing pan");
    expect(error(decoded[8], decoded[11]) < 3 && error(decoded[11], decoded[12]) > 8 &&
               error(decoded[12], decoded[0]) < 3,
           "Incorrect hold or cut");
    std::cout << "Object-motion luma difference, input " << error(original[12], original[17]) << ", decoded "
              << error(decoded[12], decoded[17]) << '\n';
    expect(error(decoded[12], decoded[17]) > 5, "Missing object transform animation");
    constexpr size_t center = (height / 8) * (width / 4) + width / 8;
    expect(decoded[12][center] - decoded[17][center] > 60,
           "Object did not clear the center of the decoded frame");
}

// Independent of the pose sampler. A 2-unit change of the child joint moves
// vertex B by 2t and C by 2t * 191/255. Vertex A stays fixed at (-1,-1).
// The orthographic camera projects one unit onto 30 px. Omit a 1.5 px band
// around edges where rasterization and H.264 quantization can change coverage.
void verifySkin(const Sequence& preview, const Sequence& decoded) {
    int probes = 0, previewErrors = 0, decodedErrors = 0;
    for (int frame = 0; frame < count; ++frame) {
        const double phase = (frame % 12) / 12.;
        const double by = -1 + 2 * phase, cy = 1 + 2 * phase * 191 / 255.;
        int foreground = 0, misses = 0;
        size_t index = 0;
        for (int y = 2; y < height; y += 4) {
            const double py = (90 - (y + .5)) / 30;
            for (int x = 2; x < width; x += 4, ++index) {
                const double u = (x + .5 - 130) / 60;
                if (u < .025 || u > .975)
                    continue;
                const double lower = std::lerp(-1., by, u), upper = std::lerp(cy, by, u);
                if (std::abs(py - lower) < .05 || std::abs(py - upper) < .05)
                    continue;
                const bool covered = lower < py && py < upper;
                foreground += covered;
                previewErrors += covered != (preview[frame][index] > 120);
                misses += covered != (decoded[frame][index] > 120);
                ++probes;
            }
        }
        expect(foreground >= 80, "Insufficient analytical skin probes");
        expect(misses <= 2, "Decoded skin silhouette disagrees with the analytical joint pose");
        decodedErrors += misses;
    }
    expect(!previewErrors, "Preview silhouette disagrees with the analytical joint pose");
    expect(preview[0] == preview[12] && error(decoded[0], decoded[12]) < 3,
           "The animated skin failed to return to the first pose");
    std::cout << "Two-joint GLB at 2x, loop at frame 12. " << probes << " analytical probes, "
              << previewErrors << " preview and " << decodedErrors << " H.264 mismatches\n";
}

void run(Subject subject) {
    Fixture fixture;
    fixture.writeSilence();
    const auto original = record(fixture, subject);
    const auto decoded = readMovie(fixture, original);
    if (subject == Subject::Skin)
        verifySkin(original, decoded);
    else
        verifyCamera(original, decoded);
}
} // namespace

int main() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    try {
        meridian::Media media;
        run(Subject::Camera);
        run(Subject::Skin);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        CoUninitialize();
        return 1;
    }
    CoUninitialize();
}
