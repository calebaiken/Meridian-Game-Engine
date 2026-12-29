#include "rig-fixtures.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include <wrl/client.h>

using namespace rigchecks;
using namespace meridian;
using Microsoft::WRL::ComPtr;

namespace {
constexpr int side = 256;
void draw(Renderer& r, Scene& s, float time) {
    sampleTransforms(s, time);
    r.draw(s, side, side, false);
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
}
uint32_t at(Renderer& r, const Scene& s, float x, float y) {
    return r.pick(s, .5f + x / 8, .5f - y / 8);
}
void visibility(Renderer& r, Temp& tmp) {
    Scene s;
    s.style = Style::Clean;
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 8;
    s.environment.shadows = false;
    Entity first;
    first.id = 103;
    first.shape = Shape::Model;
    first.size = {2, 2, .001f};
    first.color = {1, .1f, .2f};
    first.path = tmp.write(hierarchy());
    s.entities = {first};
    draw(r, s, 0);
    expect(at(r, s, -.5f, -.5f) == 103 && !at(r, s, 1.5f, -.5f), "Static triangle rest pose");
    auto rest = r.pixels();
    s.entities[0].animation = {0, 1, 0, false};
    draw(r, s, 2);
    expect(!at(r, s, -.5f, -.5f) && at(r, s, 1.5f, -.5f) == 103,
           "Animated pose affected neither silhouette nor picking");
    expect(rest != r.pixels(), "No frame change from clip");
    draw(r, s, 0);
    expect(rest == r.pixels(), "Scrub to zero did not return to bind");
    s.entities[0].animation = {7, 1, 0, false};
    draw(r, s, 1);
    expect(r.stats().visible == 0 && r.stats().culled == 1 && !at(r, s, -.5f, -.5f),
           "Animated bounds moved outside camera");
    // A fresh asset starts entirely outside the bind frustum. Its sampled
    // bounds are inside. Pre-culling would wrongly skip decoding the clip.
    r.clearAssets();
    s.entities[0].position.x = -8;
    draw(r, s, 1);
    expect(r.stats().visible == 1 && at(r, s, -.5f, -.5f) == 103,
           "Animated bounds entering camera were discarded");
    s.entities = {first, first};
    s.entities[0].animation = {0, 1, 0, false};
    s.entities[1].animation = {0, 1, 2, false};
    s.entities[1].id = 107;
    s.entities[1].color = {.1f, 1, .1f};
    draw(r, s, 0);
    expect(at(r, s, -.5f, -.5f) == 103 && at(r, s, 1.5f, -.5f) == 107,
           "Shared asset with independent clip offsets");
    auto pixels = r.pixels();
    size_t a = 4 * (144 * side + 112), b = 4 * (144 * side + 176);
    expect(pixels[a] > pixels[a + 1] + 100 && pixels[b + 1] > pixels[b] + 100,
           "Per-instance tint or pose buffer overwrite");
    std::swap(s.entities[0].animation, s.entities[1].animation);
    draw(r, s, 0);
    expect(at(r, s, -.5f, -.5f) == 107 && at(r, s, 1.5f, -.5f) == 103,
           "Clip swap reused another instance's pose");
    s.entities = {first};
    draw(r, s, 2);
    expect(rest == r.pixels(), "Switching to rest retained animation");
    s.entities[0].path = tmp.write(skin(false));
    s.entities[0].animation = {0, 1, 0, false};
    draw(r, s, 0);
    expect(!at(r, s, .25f, .6f), "Skin probe already occupied");
    draw(r, s, 1);
    expect(at(r, s, .25f, .6f) == 103, "Skinned joints did not deform silhouette");
    s.entities[0].path = tmp.write(morph());
    draw(r, s, 0);
    expect(at(r, s, -.5f, -.5f) == 103 && !at(r, s, .5f, .5f), "Rest morph triangle");
    draw(r, s, 2);
    expect(!at(r, s, -.5f, -.5f) && at(r, s, .5f, .5f) == 103, "Sparse morph offsets ignored");
}
void shadows(Renderer& r, Temp& tmp) {
    Scene s;
    s.style = Style::Realistic;
    s.dimension = Dimension::Space;
    s.camera.position = {0, 0, -8};
    s.environment.sun = {-1.5f, 0, -1};
    s.environment.ambient = .2f;
    Entity plane;
    plane.shape = Shape::Plane;
    plane.size = {16, 16, .1f};
    plane.id = 201;
    plane.position = {0, 0, 2};
    plane.color = {.75f, .75f, .75f};
    Entity actor;
    actor.id = 204;
    actor.shape = Shape::Model;
    actor.path = tmp.write(hierarchy());
    actor.position = {-2, 0, 0};
    actor.size = {2, 2, .001f};
    actor.animation = {0, 1, 0, false};
    s.entities = {plane, actor};
    auto shadow = [&](float time) {
        s.environment.shadows = false;
        draw(r, s, time);
        auto lit = r.pixels();
        s.environment.shadows = true;
        draw(r, s, time);
        auto dark = r.pixels();
        expect(r.stats().shadowInstances == 2, "Animated mesh missing from shadow pass");
        // At z=2 a sun direction ratio dx/dz of 1.5 moves the cast
        // silhouette three metres to the right of its projected center.
        double sum = 0;
        unsigned count = 0;
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                auto i = (y * side + x) * 4;
                if (lit[i] > dark[i] + 25) {
                    sum += x + .5;
                    ++count;
                }
            }
        expect(count > 300, "Animated mesh produced no shadow on the plane");
        return sum / count;
    };
    const auto before = shadow(0), after = shadow(2);
    double delta = after - before;
    double expected = side / (10. * std::tan(s.camera.fov * 3.141592653589793 / 360.));
    close(delta, expected, "Projected animated shadow displacement", 2.5);
}
} // namespace
int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 1;
    int code = 0;
    try {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        auto init = [&](D3D_DRIVER_TYPE type) {
            return D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr,
                                     context.ReleaseAndGetAddressOf());
        };
        bool software = argc > 1 && std::string_view(argv[1]) == "--warp";
        if (software || FAILED(init(D3D_DRIVER_TYPE_HARDWARE))) {
            software = true;
            if (FAILED(init(D3D_DRIVER_TYPE_WARP)))
                throw std::runtime_error("No D3D11 rendering device");
        }
        Temp tmp;
        Renderer r;
        r.init(device.Get(), context.Get());
        visibility(r, tmp);
        shadows(r, tmp);
        std::cout << checks << " GPU animation checks passed (" << (software ? "WARP" : "hardware") << ")\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " GPU animation checks: " << e.what() << '\n';
        code = 1;
    }
    CoUninitialize();
    return code;
}
