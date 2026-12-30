#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "engine/media.hpp"
#include "engine/renderer.hpp"
#include "engine/runtime.hpp"
#include "engine/sprites.hpp"
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;
using Microsoft::WRL::ComPtr;
using RGB = std::array<int, 3>;
using RGBA = std::array<uint8_t, 4>;
using Pixels = std::vector<uint8_t>;
constexpr uint32_t largestID = 0x7fffffff;
constexpr RGB red{255, 0, 0}, green{0, 255, 0}, blue{0, 0, 255}, yellow{255, 255, 0}, black{};
int passed = 0, failures = 0;
void expect(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
    ++passed;
}
void check(HRESULT hr, const char* reason) {
    if (FAILED(hr))
        throw std::runtime_error(std::string(reason) + " HRESULT " + std::to_string(hr));
}
template <class F> void group(const char* name, F run) {
    try {
        run();
        std::cout << "PASS " << name << '\n';
    } catch (const std::exception& e) {
        ++failures;
        std::cout << "FAIL " << name << " | " << e.what() << '\n';
    }
}
template <class F> void reject(const char* reason, F run) {
    try {
        run();
    } catch (const std::runtime_error&) {
        ++passed;
        return;
    }
    throw std::runtime_error(reason);
}
SpriteClip grid() {
    SpriteClip c;
    c.id = largestID;
    c.name = "Δ grid";
    c.columns = 3;
    c.rows = 2;
    c.fps = 8;
    return c;
}
int mod(int k, int n) {
    return (k % n + n) % n;
}
void address(const SpriteSample& s, int index, int cell, int w, int h, bool x, bool y) {
    const int col = cell % w, row = cell / w;
    const auto close = [](double a, double b) { return std::abs(a - b) <= 1e-6; };
    expect(s.frame == index && s.cell == cell && s.columns == w && s.rows == h && s.flipX == x &&
               s.flipY == y && close(s.u0, double(col + x) / w) && close(s.u1, double(col + !x) / w) &&
               close(s.v0, double(row + y) / h) && close(s.v1, double(row + !y) / h),
           "Wrong frame, cell, grid or UV endpoints");
}
void schedule() {
    auto c = grid();
    c.frames = {{4, 2}, {1, 3}, {4, 1}, {0, 2}};
    constexpr int frame[]{0, 0, 1, 1, 1, 2, 3, 3};
    constexpr int cell[]{4, 4, 1, 1, 1, 4, 0, 0};
    SpriteTimeline t(c);
    expect(t.duration() == 1 && t.totalTicks() == 8 && t.frameCount() == 4, "Explicit duration");
    // n/32 seconds at rate r/2 with offset p/16 gives (n*r+4*p)/8 local ticks.
    int count = 0;
    for (int r : {-4, 0, 1, 2})
        for (int p : {-5, 0, 13})
            for (bool loop : {false, true})
                for (int n = -96; n <= 96; ++n) {
                    const int value = n * r + 4 * p;
                    const int tick = (value - mod(value, 8)) / 8;
                    const int j = loop ? mod(tick, 8) : std::clamp(tick, 0, 7);
                    Animation a{-1, r / 2.f, p / 16.f, loop};
                    const bool x = mod(n, 2) == 1, y = mod(n, 4) >= 2;
                    address(t.sample(n / 32., a, x, y), frame[j], cell[j], 3, 2, x, y);
                    ++count;
                }
    for (double base : {-0x1p40, 0x1p40})
        for (int j = 0; j < 8; ++j) {
            const int k = mod(3 - j, 8);
            address(t.sample(base + j / 8., {-1, -1, .375f, true}), frame[k], cell[k], 3, 2, false, false);
        }
    Scene s;
    Runtime rt;
    s.physics.hz = 120;
    for (int i = 0; i < 3480; ++i)
        rt.step(s);
    expect(s.sampleTime == 29 && t.sample(s.sampleTime, {}).frame == 0, "Fixed tick boundary at 29 s");
    std::cout << "  " << count << " rational samples, runtime tick " << rt.ticks() << " at " << s.sampleTime
              << " s\n";
}
void boundaries() {
    auto c = grid();
    int count = 0, errors = 0;
    for (int fps : {1, 7, 24, 60, 1000}) {
        c.fps = fps;
        const SpriteTimeline t(c);
        expect(t.frameCount() == 6 && t.totalTicks() == 6 && t.duration() == 6. / fps, "Implicit sequence");
        for (int k = -72; k <= 72; ++k) {
            const double edge = double(k) / fps;
            for (int shift : {-1, 0, 1}) {
                const double time = !shift ? edge : std::nextafter(edge, edge + shift);
                const int expected = mod(k - (shift < 0), 6);
                auto sample = t.sample(time, {});
                if (sample.frame != expected || sample.cell != expected) {
                    if (++errors <= 6)
                        std::cout << "  fps " << fps << " tick " << k << " side " << shift << " expected "
                                  << expected << " saw " << sample.frame << ' ' << sample.cell << '\n';
                }
                ++count;
            }
        }
    }
    std::cout << "  " << count << " binary64 boundary samples, " << errors << " mismatches\n";
    expect(errors == 0, "Tick boundary selected an adjacent frame");
}
void inverseBoundaries() {
    auto c = grid();
    c.fps = 24;
    const SpriteTimeline t(c);
    // One second of offset gives tick k at the scene time (k-24)/(24*rate).
    // For reverse playback that instant still belongs to k, as does the
    // representable instant to its left. The instant to its right is k-1.
    int count = 0, errors = 0;
    for (int rate : {-2, -1, 1, 2})
        for (int k = -48; k <= 48; ++k) {
            const double edge = double(k - 24) / (24 * rate);
            for (int side : {-1, 0, 1}) {
                const double time = side ? std::nextafter(edge, edge + side) : edge;
                const int expected = mod(k - (side * rate < 0), 6);
                const auto sample = t.sample(time, {-1, float(rate), 1, true});
                if (sample.frame != expected || sample.cell != expected) {
                    if (++errors <= 4 || (rate == -1 && k == 7))
                        std::cout << "  rate " << rate << " tick " << k << " side " << side << " expected "
                                  << expected << " saw " << sample.frame << ' ' << sample.cell << '\n';
                }
                ++count;
            }
        }
    std::cout << "  " << count << " transformed boundary samples, " << errors << " mismatches\n";
    expect(!errors, "Transformed clock merged adjacent scene instants");
}
void largeClocks() {
    auto c = grid();
    c.fps = 7;
    const SpriteTimeline t(c);
    // Modulo six, powers of two alternate between two and four. The largest
    // finite binary64, (2^53 - 1) * 2^971, therefore has residue two.
    for (auto [seconds, residue] : {std::pair{0x1p60, 4}, std::pair{std::numeric_limits<double>::max(), 2}})
        for (int sign : {-1, 1})
            for (int speed : {-100, 100}) {
                const int k = mod(sign * residue * speed * 7 + 3, 6);
                const Animation loop{-1, float(speed), .5f, true};
                address(t.sample(sign * seconds, loop), k, k, 3, 2, false, false);
                const Animation hold{-1, float(speed), .5f, false};
                const int endpoint = speed * sign > 0 ? 5 : 0;
                address(t.sample(sign * seconds, hold), endpoint, endpoint, 3, 2, false, false);
            }
}
void limits() {
    auto c = grid();
    c.columns = c.rows = 256;
    c.fps = 1;
    c.name = std::string(126, 'a') + "Δ";
    SpriteTimeline implicit(c);
    expect(implicit.frameCount() == 65536, "Maximum implicit frame count");
    address(implicit.sample(65535, {}, true, false), 65535, 65535, 256, 256, true, false);
    c.frames.assign(4096, {0, 1'000'000});
    c.frames.back().cell = 65535;
    SpriteTimeline full(c);
    expect(full.totalTicks() == 4'096'000'000ULL && full.duration() == 4'096'000'000.,
           "Maximum duration overflow");
    expect(full.sample(2'148'000'000., {}).frame == 2148 && full.sample(4'095'999'999., {}).cell == 65535 &&
               full.sample(4'096'000'000., {}).frame == 0,
           "Signed tick overflow or missed wrap");
    auto bad = [&](const char* reason, auto mutate) {
        auto b = c;
        mutate(b);
        reject(reason, [&] { SpriteTimeline invalid(b); });
    };
    bad("Reserved ID", [](auto& b) { b.id = 0; });
    bad("ID high bit", [](auto& b) { b.id = 0x80000000u; });
    bad("129 byte name", [](auto& b) { b.name += 'z'; });
    for (std::string text : {"", "a\nb", "\x7f", "\xc2\x85", "\x80", "\xc0\xaf", "\xed\xa0\x80"})
        bad("Invalid UTF-8 or control", [&](auto& b) { b.name = text; });
    for (int d : {0, 257}) {
        bad("Invalid columns", [&](auto& b) {
            b.frames.clear();
            b.columns = d;
        });
        bad("Invalid rows", [&](auto& b) {
            b.frames.clear();
            b.rows = d;
        });
    }
    for (int f : {0, 1001})
        bad("Invalid frame rate", [&](auto& b) { b.fps = f; });
    for (int k : {0, 1'000'001})
        bad("Invalid hold", [&](auto& b) { b.frames[1].ticks = k; });
    bad("Out of bounds cell", [](auto& b) { b.frames[1].cell = 65536; });
    bad("Too many frames", [](auto& b) { b.frames.push_back({1, 1}); });
    Scene s;
    s.spriteClips.resize(16, c);
    for (unsigned i = 0; i < 16; ++i)
        s.spriteClips[i].id = i + 1;
    validateSprites(s);
    s.spriteClips.push_back(grid());
    s.spriteClips.back().frames = {{0, 1}};
    reject("Scene frame limit", [&] { validateSprites(s); });
    s.spriteClips.assign(4096, grid());
    for (unsigned i = 0; i < 4096; ++i)
        s.spriteClips[i].id = i + 1;
    validateSprites(s);
    s.spriteClips.push_back(grid());
    reject("Scene clip limit", [&] { validateSprites(s); });
    for (double v : {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
        reject("Nonfinite time", [&] { (void)full.sample(v, {}); });
    for (float v : {-101.f, 101.f, std::numeric_limits<float>::quiet_NaN()})
        reject("Invalid speed", [&] { (void)full.sample(0, {-1, v}); });
    for (float v : {-86401.f, 86401.f, std::numeric_limits<float>::infinity()})
        reject("Invalid offset", [&] { (void)full.sample(0, {-1, 0, v}); });
}
void library() {
    Scene s;
    auto c = grid();
    s.spriteClips = {c};
    auto& e = s.entities.emplace_back();
    e.id = 1;
    e.shape = Shape::Sprite;
    e.path = "grid.png";
    e.spriteClip = c.id;
    e.flipX = true;
    e.animation = {-1, -1, .25f, true};
    s.sampleTime = .125;
    auto restored = parseScene(serializeScene(s));
    expect(restored.sampleTime == 0 && restored.spriteClips.size() == 1 && restored.entities.size() == 1,
           "Scene lost the clip or saved transient time");
    SpriteLibrary lib;
    lib.sync(restored.spriteClips);
    address(lib.sample(restored.entities[0], .125), 1, 1, 3, 2, true, false);
    s.spriteClips[0].frames = {{4, 1}, {3, 1}};
    lib.sync(s.spriteClips);
    address(lib.sample(e, .125), 1, 3, 3, 2, true, false);
    const auto cached = lib.find(c.id);
    lib.sync(s.spriteClips);
    expect(cached && lib.find(c.id) == cached, "Unchanged library replaced its snapshot");
    e.spriteClip = 0;
    e.flipY = true;
    address(lib.sample(e, .125), 0, 0, 1, 1, true, true);
    e.shape = Shape::Plane;
    reject("Flipping a nonsprite", [&] { validate(s); });
    e.shape = Shape::Sprite;
    e.spriteClip = 7;
    reject("Unknown clip", [&] { validate(s); });
    reject("Unknown library clip", [&] { (void)lib.sample(e, 0); });
    e.spriteClip = c.id;
    s.spriteClips.push_back(c);
    reject("Duplicate clip ID", [&] { validate(s); });
    reject("Invalid replacement accepted", [&] { lib.sync(s.spriteClips); });
    address(lib.sample(e, .125), 1, 3, 3, 2, true, true);
    lib.clear();
    expect(!lib.find(c.id), "Library retained an erased clip");
    const auto old = parseScene(R"({"version":1,"entities":[{"id":1,"shape":"sprite","path":"grid.png"}]})");
    expect(old.spriteClips.empty() && !old.entities[0].spriteClip && !old.entities[0].flipX &&
               !old.entities[0].flipY,
           "Old sprite scene did not keep full texture");
    for (const std::string field :
         {R"("columns":1.5)", R"("rows":true)", R"("fps":5.5)", R"("frames":[{"cell":0.5,"ticks":1}])",
          R"("frames":[{"cell":0,"ticks":1.5}])", R"("frames":[{"cell":0,"ticks":1,"extra":0}])"}) {
        const auto text = R"({"version":1,"entities":[],"spriteClips":[{"id":1,"name":"a",)" + field + "}]}";
        reject("Malformed typed scene accepted", [&] { parseScene(text); });
    }
}

// No repository assets. All inputs live in one exclusively created scratch directory.
struct Files {
    fs::path dir =
        fs::temp_directory_path() / (L"meridian-qa-sprites-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64()));
    std::vector<fs::path> paths;
    Files() { expect(fs::create_directory(dir), "Scratch directory collision"); }
    ~Files() {
        std::error_code ec;
        for (const auto& p : paths)
            fs::remove(p, ec);
        fs::remove(dir, ec);
    }
    std::string path(const wchar_t* extension) {
        paths.push_back(dir / (L"Δ-" + std::to_wstring(paths.size()) + extension));
        return utf8(paths.back().wstring());
    }
    template <class F> std::string make(int width, int height, F texel) {
        Image im{width, height};
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const RGBA p = texel(x, y);
                im.rgba.insert(im.rgba.end(), p.begin(), p.end());
            }
        auto file = path(L".png");
        savePNG(im, file);
        return file;
    }
    std::string sheet(int w = 9, int h = 7) {
        return make(w * 3, h * 2, [=](int x, int y) -> RGBA {
            constexpr RGBA inks[]{{255, 0, 0, 255}, {0, 255, 255, 0},  {0, 255, 0, 128}, {},
                                  {0, 0, 255, 255}, {255, 255, 0, 255}};
            const int cell = x / w + 3 * (y / h);
            if (cell != 3)
                return inks[cell];
            if (y % h < h / 2)
                return x % w < w / 2 ? inks[0] : RGBA{0, 255, 0, 255};
            return x % w < w / 2 ? inks[5] : inks[1];
        });
    }
};
struct Device {
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> dc;
    Renderer renderer;
    explicit Device(bool warp) {
        auto driver = warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
        check(D3D11CreateDevice(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &dc),
              "D3D11 sprite driver");
        renderer.init(d.Get(), dc.Get());
        std::cout << "D3D11 sprites on " << (warp ? "WARP" : "hardware") << '\n';
    }
    Pixels draw(const Scene& s, int w = 128, int h = 128, uint32_t selected = 0,
                const std::unordered_set<uint32_t>* selection = nullptr) {
        validate(s);
        renderer.draw(s, w, h, false, selected, selection);
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        auto out = renderer.pixels();
        expect(out.size() == size_t(w) * h * 4, "Invalid readback size");
        return out;
    }
    uint32_t pick(const Scene& s, int x, int y) { return renderer.pick(s, (x + .5f) / 128, (y + .5f) / 128); }
};
int error(const Pixels& pixels, int x, int y, RGB expected, int width = 128) {
    int worst = 0;
    for (int k = 0; k < 3; ++k)
        worst = std::max(worst, std::abs(expected[k] - pixels[4 * (y * width + x) + k]));
    return worst;
}
int srgb(double x) {
    return int(std::lround(255 * (x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055)));
}
Scene flat() {
    Scene s;
    s.dimension = Dimension::Flat;
    s.style = Style::Clean;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 128;
    s.environment.shadows = false;
    s.spriteClips = {grid()};
    return s;
}
Entity tile(const std::string& path, int cell, uint32_t id = largestID) {
    Entity e;
    e.id = id;
    e.shape = Shape::Sprite;
    e.path = path;
    e.size = {90, 70, .1f};
    e.animation = {-1, 0, cell / 8.f, true};
    e.spriteClip = largestID;
    e.color = {1, 1, 1};
    return e;
}
Entity plane() {
    Entity p;
    p.id = 1;
    p.shape = Shape::Plane;
    p.size = {200, 128, .1f};
    p.color = {0, 0, 1};
    return p;
}
void edges(Device& d, Files& files, const std::string& sheet) {
    auto s = flat();
    int probes = 0, bleed = 0, badID = 0, worst = 0;
    for (const auto& file : {sheet, files.sheet(1, 1)})
        for (auto style : {Style::Clean, Style::Pixel16, Style::Pixel32})
            for (int cell : {0, 1, 5})
                for (auto [w, h] : {std::pair{90, 70}, std::pair{6, 4}, std::pair{2, 2}, std::pair{1, 1}}) {
                    s.style = style;
                    s.entities = {plane(), tile(file, cell)};
                    auto& e = s.entities.back();
                    e.size = {float(w), float(h), .1f};
                    e.position = {(w % 2) * .5f, (h % 2) * -.5f, 0};
                    const int left = 64 - w / 2, top = 64 - h / 2;
                    const auto out = d.draw(s);
                    const RGB color = cell == 0 ? red : cell == 1 ? blue : yellow;
                    for (int y = top; y < top + h; ++y)
                        for (int x = left; x < left + w; ++x) {
                            const int diff = error(out, x, y, color);
                            worst = std::max(worst, diff);
                            if (diff && ++bleed <= 3)
                                std::cout << "  edge mismatch at " << x << ',' << y << " cell " << cell
                                          << " size " << w << 'x' << h << " style " << int(style)
                                          << " difference " << diff << '\n';
                            ++probes;
                        }
                    for (int x : {left, left + w - 1})
                        for (int y : {top, top + h - 1})
                            badID += d.pick(s, x, y) != (cell == 1 ? 1u : largestID);
                }
    std::cout << "  " << probes << " covered pixels, " << bleed << " changed, worst error " << worst << ", "
              << badID << " wrong corner IDs\n";
    expect(!bleed && !badID, "Atlas bleed, missing coverage or incorrect alpha pick");
}
void filtering(Device& d, const std::string& sheet) {
    auto s = flat();
    s.entities = {plane(), tile(sheet, 3)};
    auto& e = s.entities.back();
    constexpr std::array corners{red, green, yellow, blue};
    for (auto style : {Style::Clean, Style::Pixel16, Style::Pixel32}) {
        s.style = style;
        for (int flip = 0; flip < 4; ++flip) {
            e.flipX = (flip & 1) != 0;
            e.flipY = (flip & 2) != 0;
            const auto out = d.draw(s);
            for (int i = 0; i < 4; ++i) {
                const int x = i & 1 ? 89 : 39, y = i & 2 ? 84 : 44;
                const int j = i ^ flip;
                expect(!error(out, x, y, corners[j]) && d.pick(s, x, y) == (j == 3 ? 1u : largestID),
                       "Flipped quadrant RGB or alpha pick");
            }
            if (flip)
                continue;
            // Local pixel centers 39.5 and 40.5 straddle the boundary between
            // red texel 3 and green texel 4. Each texel spans ten display pixels.
            for (int k = 0; k < 2; ++k) {
                const double u = .45 + .1 * k;
                const bool linear = style == Style::Clean;
                const RGB expected = linear ? RGB{srgb(1 - u), srgb(u), 0} : (k ? green : red);
                const int diff = error(out, 58 + k, 44, expected);
                if (diff > (linear ? 3 : 0))
                    std::cout << "  interior filter style " << int(style) << " x " << 58 + k << " error "
                              << diff << '\n';
                expect(diff <= (linear ? 3 : 0), "Wrong interpolation inside selected cell");
            }
        }
    }
}
void packedCorners(Device& d, Files& files) {
    const auto sheet = files.make(256, 256, [](int x, int y) -> RGBA {
        if ((x != 0 && x != 255) || (y != 0 && y != 255))
            return {255, 0, 255, 0};
        return {uint8_t(x), uint8_t(y), uint8_t(255 - y), 255};
    });
    auto s = flat();
    s.spriteClips[0].columns = s.spriteClips[0].rows = 256;
    constexpr int cells[]{0, 255, 65280, 65535};
    for (int i = 0; i < 4; ++i) {
        auto& e = s.entities.emplace_back(tile(sheet, cells[i], i + 1));
        e.position.x = float(i * 32 - 48);
        e.size = {24, 24, .1f};
        e.flipX = i & 1;
        e.flipY = (i & 2) != 0;
    }
    const auto out = d.draw(s);
    for (int i = 0; i < 4; ++i) {
        const int x = 16 + i * 32, u = cells[i] % 256, v = cells[i] / 256;
        expect(!error(out, x, 64, {u, v, 255 - v}) && d.pick(s, x, 64) == uint32_t(i + 1),
               "Maximum grid truncated a corner or cell number");
    }
}
void layers(Device& d, const std::string& sheet) {
    auto s = flat();
    s.entities = {tile(sheet, 4, 3), plane(), tile(sheet, 2)};
    s.entities[1].color = {1, 0, 0};
    s.entities[1].position.z = -1;
    s.entities[2].position.z = 2;
    // The top sprite is farther from the camera. Sorting by Z or regrouping
    // the two sprites across the intervening plane would produce solid red.
    auto out = d.draw(s);
    const auto draws = d.renderer.stats().draws, id = d.pick(s, 64, 64);
    const auto center = 4 * (64 * 128 + 64);
    std::cout << "  Flat layers " << draws << " draws, center ID " << id << " RGB " << int(out[center]) << ' '
              << int(out[center + 1]) << ' ' << int(out[center + 2]) << '\n';
    expect(draws == 3 && id == largestID, "Flat painter order or blend ID");
    expect(error(out, 64, 64, {srgb(127. / 255), srgb(128. / 255), 0}) <= 3, "Partial alpha over red");
    s.entities[2].animation.offset = 3 / 8.f;
    const std::unordered_set<uint32_t> selection{largestID, 1};
    out = d.draw(s, 128, 128, largestID, &selection);
    expect(d.pick(s, 89, 44) == largestID && d.pick(s, 89, 84) == 1 && d.pick(s, 14, 44) == 1,
           "Selection remap or transparent quadrant lost underlying ID");
    expect(error(out, 19, 44, {255, 196, 92}) <= 1 && !error(out, 89, 84, red),
           "Selection outline missing or leaked into a transparent region");
    std::swap(s.entities[1], s.entities[2]);
    out = d.draw(s);
    expect(d.pick(s, 89, 44) == 1 && !error(out, 89, 44, red) && d.renderer.stats().draws == 2,
           "Reordered plane did not cover both sprites");
}
void batches(Device& d, const std::string& sheet) {
    auto s = flat();
    d.renderer.clearAssets();
    constexpr int cells[]{0, 4, 5};
    for (int i = 0; i < 64; ++i) {
        auto& e = s.entities.emplace_back(tile(sheet, cells[i % 3], 1000 + i));
        e.size = {12, 12, .1f};
        e.position = {float((i % 8) * 16 - 56), float(56 - (i / 8) * 16), 0};
        e.animation.speed = 1;
        e.flipX = (i & 1) != 0;
        e.flipY = (i & 2) != 0;
    }
    uint64_t bytes = 0;
    for (int pass = 0; pass < 3; ++pass) {
        s.sampleTime = pass == 1 ? .125 : 0;
        if (pass == 2)
            s.spriteClips[0].frames = {{5, 1}, {4, 3}, {0, 1}, {4, 1}};
        const auto out = d.draw(s);
        const auto stats = d.renderer.stats();
        if (!pass)
            bytes = stats.assetBytes;
        expect(stats.instances == 64 && stats.draws == 1 && stats.uploadBytes == 64 * 96 &&
                   stats.assetLoads == (pass ? 0 : 1) && bytes && stats.assetBytes == bytes,
               "Different sprite cells split a batch, reloaded or changed the instance stream");
        constexpr int expected[][3] = {{0, 4, 5}, {1, 5, 0}, {5, 0, 4}};
        for (int i = 0; i < 64; ++i) {
            const int x = (i % 8) * 16 + 8, y = (i / 8) * 16 + 8, cell = expected[pass][i % 3];
            expect(d.pick(s, x, y) == (cell == 1 ? 0u : uint32_t(1000 + i)), "Batched sprite ID");
            if (cell != 1)
                expect(!error(out, x, y, cell == 0 ? red : cell == 4 ? blue : yellow), "Stale cell in batch");
        }
    }
    std::cout << "  64 instances, one draw and 6144 uploaded bytes per pass across a seek and a clip edit\n";
}
void perspective(Device& d, const std::string& sheet) {
    auto s = flat();
    s.dimension = Dimension::Space;
    s.camera = {{0, 0, -5}, {}, 90};
    s.entities.push_back(tile(sheet, 3));
    auto& e = s.entities.back();
    e.size = {5, 5, .1f};
    e.rotation.y = 30;
    e.flipX = true;
    const auto out = d.draw(s);
    // At a 90 degree vertical field of view the focal length is 64 pixels.
    constexpr std::array corners{green, red, black, yellow};
    for (int i = 0; i < 4; ++i) {
        const double u = i & 1 ? 1.25 : -1.25, v = i & 2 ? -1.25 : 1.25;
        const double z = 5 - u / 2;
        const int x = int(64 + 64 * std::cos(std::numbers::pi / 6) * u / z), y = int(64 - 64 * v / z);
        expect(d.pick(s, x, y) == (i == 2 ? 0u : largestID), "Perspective sprite ID or flip");
        if (i != 2)
            expect(!error(out, x, y, corners[i]), "Projected quadrant color");
    }
}
void material(Device& d, Files& files, const std::string& sheet) {
    auto s = flat();
    s.entities = {plane(), tile(sheet, 2)};
    auto& e = s.entities.back();
    auto& m = s.materials.emplace_back();
    m.id = e.material = 17;
    m.albedo = sheet;
    m.alpha = Alpha::Mask;
    m.unlit = true;
    m.cutoff = .5f;
    expect(!error(d.draw(s), 64, 64, green) && d.pick(s, 64, 64) == largestID, "Alpha 128 failed mask 0.5");
    m.cutoff = .51f;
    expect(!error(d.draw(s), 64, 64, blue) && d.pick(s, 64, 64) == 1, "Masked pixel overwrote lower ID");
    m.uScale = m.vScale = 2;
    e.animation.offset = 3 / 8.f;
    auto out = d.draw(s);
    constexpr std::array colors{red, green, yellow, blue};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            const int x = 19 + (col / 2) * 45 + (col % 2 ? 35 : 9);
            const int y = 29 + (row / 2) * 35 + (row % 2 ? 27 : 7);
            const int k = (row % 2) * 2 + col % 2;
            expect(!error(out, x, y, colors[k]) && d.pick(s, x, y) == (k == 3 ? 1u : largestID),
                   "Material scale escaped the selected cell");
        }
    m.uScale = m.vScale = 1;
    m.emissive = files.make(
        9, 10, [](int x, int y) { return x < 3 && y < 5 ? RGBA{0, 0, 255, 255} : RGBA{0, 255, 0, 255}; });
    e.animation.offset = 0;
    expect(!error(d.draw(s), 64, 64, {255, 0, 255}), "Emission map used the wrong grid or texture size");
}
void surfaceMaps(Device& d, Files& files, const std::string& sheet) {
    auto s = flat();
    s.dimension = Dimension::Space;
    s.camera = {{0, 0, -5}, {}, 90};
    s.environment.sun = {0, 0, -1};
    s.environment.sunColor = {1, 1, 1};
    s.environment.intensity = 2;
    s.environment.ambient = 0;
    auto& e = s.entities.emplace_back(tile(sheet, 0));
    e.size = {5, 5, .1f};
    auto& m = s.materials.emplace_back();
    m.id = e.material = 15;
    m.normal = files.make(3, 2, [](int x, int y) {
        return x == 0 && y == 0 ? RGBA{128, 128, 255, 255} : RGBA{255, 128, 128, 255};
    });
    auto channel = [&](int cell) {
        e.animation.offset = cell / 8.f;
        return int(d.draw(s)[4 * (64 * 128 + 64)]);
    };
    const int normal = channel(0), tangent = channel(5);
    expect(normal > tangent + 100, "Normal map did not follow the selected cell");
    s.style = Style::Realistic;
    s.environment.intensity = 0;
    s.environment.ambient = 1;
    m.normal.clear();
    m.orm = files.make(
        3, 2, [](int x, int y) { return x == 0 && y == 0 ? RGBA{0, 255, 0, 255} : RGBA{255, 255, 0, 255}; });
    const int dark = channel(0), lit = channel(5);
    std::cout << "  Red channel for normal and tangent " << normal << ' ' << tangent
              << ", AO blocked and open " << dark << ' ' << lit << '\n';
    expect(dark <= 2 && lit > dark + 50, "ORM occlusion did not follow the selected cell");
}
void warnings(Device& d, Files& files, const std::string& sheet) {
    auto fill = [](int, int) { return RGBA{255, 255, 255, 255}; };
    for (const auto& wrong : {files.make(28, 14, fill), files.make(27, 15, fill)}) {
        auto s = flat();
        s.entities.push_back(tile(sheet, 0));
        auto& m = s.materials.emplace_back();
        m.id = 10;
        auto& e = s.entities.front();
        for (auto file : {&e.path, &m.albedo, &m.emissive, &m.normal, &m.orm}) {
            const auto original = *file;
            e.material = file == &e.path ? 0 : 10;
            *file = wrong;
            validate(s);
            d.renderer.draw(s, 128, 128, false);
            auto message = d.renderer.warning();
            *file = original;
            expect(!message.empty() && (message.find("grid") != std::string::npos ||
                                        message.find("divis") != std::string::npos),
                   "Nondivisible source or material map needs a grid diagnostic");
            d.draw(s);
        }
    }
}

constexpr int movieWidth = 192, movieHeight = 128, movieFrames = 14, fps = 24;
constexpr int levels[]{48, 105, 167, 231};
// Use output frame numbers and projected positions directly. No call to a clip
// sampler, renderer preview or decoded previous frame supplies expected values.
template <class F> int motionError(int frame, F diff) {
    constexpr int cells[]{0, 2, 2, 1, 3, 1};
    // Retain the original screen probes. The animation uses cubic easing,
    // with endpoints 44 and 236 at frames 0 and 24. The unique cubic with
    // zero slope at those endpoints has x = 44 + i*i*(36-i)/36. Integer
    // multiples of 1/36 pixel represent the projected center and pixel centers.
    const int anchor = 44 + 8 * frame;
    const int center36 = 44 * 36 + frame * frame * (36 - frame);
    int worst = 0;
    for (int dy = -32; dy <= 32; dy += 16)
        for (int dx = -32; dx <= 32; dx += 16) {
            const int x = anchor + dx, y = 64 + dy;
            const bool inside = std::abs(x * 36 + 18 - center36) < 24 * 36 && std::abs(2 * dy + 1) < 48;
            worst = std::max(worst, diff(x, y, inside ? levels[cells[frame % 6]] : 0));
        }
    return worst;
}
int decodedError(IMFSample* sample, int frame) {
    ComPtr<IMFMediaBuffer> pixels;
    check(sample->ConvertToContiguousBuffer(&pixels), "Decoded image");
    ComPtr<IMF2DBuffer> surface;
    BYTE* data = nullptr;
    LONG pitch = movieWidth;
    if (SUCCEEDED(pixels.As(&surface))) {
        check(surface->Lock2D(&data, &pitch), "Lock image");
    } else {
        DWORD size = 0;
        check(pixels->GetCurrentLength(&size), "Video size");
        expect(size >= movieWidth * movieHeight * 3 / 2, "Truncated NV12 frame");
        check(pixels->Lock(&data, nullptr, nullptr), "Lock NV12 buffer");
    }
    const int worst = motionError(frame, [&](int x, int y, int gray) {
        const int limited = 16 + int(std::lround(219. * gray / 255));
        return std::abs(int(data[pitch * y + x]) - limited);
    });
    check(surface ? surface->Unlock2D() : pixels->Unlock(), "Unlock frame");
    return worst;
}
void movie(Device& d, Files& files) {
    Media media;
    const auto atlas = files.make(36, 8, [](int x, int) {
        const auto g = uint8_t(levels[x / 9]);
        return RGBA{g, g, g, 255};
    });
    auto s = flat();
    s.duration = 1;
    auto& clip = s.spriteClips.front();
    clip.columns = 4;
    clip.rows = 1;
    clip.fps = fps;
    clip.frames = {{0, 1}, {2, 2}, {1, 1}, {3, 1}, {1, 1}};
    s.entities = {plane(), tile(atlas, 0)};
    s.entities.front().color = {};
    auto& card = s.entities.back();
    card.animation.speed = 1;
    card.size = {48, 48, .1f};
    card.position.x = -52;
    setTransformKey(card, 0);
    card.position.x = 140;
    setTransformKey(card, 1);
    const auto output = files.path(L".mp4");
    int preview = 0, decoded = 0, frames = 0;
    {
        MovieWriter writer(output, movieWidth, movieHeight, fps, {});
        for (int i = 0; i < movieFrames; ++i) {
            sampleTransforms(s, double(i) / fps);
            const auto out = d.draw(s, movieWidth, movieHeight);
            const auto diff =
                motionError(i, [&](int x, int y, int g) { return error(out, x, y, {g, g, g}, movieWidth); });
            if (diff > 3)
                std::cout << "  Motion preview frame " << i << " RGB error " << diff << '\n';
            preview = std::max(preview, diff);
            writer.add(out);
        }
        writer.finish(false);
    }
    constexpr DWORD video = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromURL(wide(output).c_str(), nullptr, &reader), "Open movie");
    ComPtr<IMFMediaType> type;
    check(reader->GetNativeMediaType(video, 0, &type), "Read video track");
    GUID codec{};
    check(type->GetGUID(MF_MT_SUBTYPE, &codec), "Read codec");
    expect(codec == MFVideoFormat_H264, "Wrong video codec");
    check(MFCreateMediaType(type.ReleaseAndGetAddressOf()), "Create decoder type");
    check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "Select video");
    check(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12), "Select NV12");
    check(reader->SetCurrentMediaType(video, nullptr, type.Get()), "Configure decoder");
    for (;;) {
        DWORD flags = 0;
        LONGLONG stamp = 0;
        ComPtr<IMFSample> sample;
        check(reader->ReadSample(video, 0, nullptr, &flags, &stamp, &sample), "Read movie frame");
        if (sample) {
            expect(frames < movieFrames && std::abs(stamp - frames * 10'000'000LL / fps) < 1000,
                   "Movie count or timestamp");
            decoded = std::max(decoded, decodedError(sample.Get(), frames++));
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
    }
    std::cout << "  " << frames << " H.264 frames at 24 fps, " << frames * 25
              << " probes per sequence, peak preview RGB error " << preview << ", decoded luma error "
              << decoded << '\n';
    expect(frames == movieFrames && preview <= 3 && decoded <= 12, "Movie frame or position mismatch");
}
} // namespace

int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    group("Rational playback, flips and fixed ticks", schedule);
    group("Before, at and after tick boundaries", boundaries);
    group("Rate and offset boundary neighbors", inverseBoundaries);
    group("Very large finite times", largeClocks);
    group("Maximum sheet, tick and validation limits", limits);
    group("Scene, snapshot and malformed fields", library);
    try {
        Device d(argc > 1 && std::string_view(argv[1]) == "--warp");
        Files files;
        const auto sheet = files.sheet();
        group("Magnification, minification and one-texel cells", [&] { edges(d, files, sheet); });
        group("Point, linear and mirrored sampling", [&] { filtering(d, sheet); });
        group("Maximum grid addressing", [&] { packedCorners(d, files); });
        group("Painter order, picking and outline", [&] { layers(d, sheet); });
        group("Instance stream and clip edits", [&] { batches(d, sheet); });
        group("Perspective projection", [&] { perspective(d, sheet); });
        group("Mask, repeat and emission", [&] { material(d, files, sheet); });
        group("Normal and ORM maps", [&] { surfaceMaps(d, files, sheet); });
        group("Grid warnings and recovery", [&] { warnings(d, files, sheet); });
        group("Motion and H.264 timing", [&] { movie(d, files); });
    } catch (const std::exception& e) {
        ++failures;
        std::cout << "FAIL Sprite setup | " << e.what() << '\n';
    }
    CoUninitialize();
    std::cout << passed << " sprite assertions passed, " << failures << " cases failed\n";
    return failures ? 1 : 0;
}
