#include "engine/movie_clock.hpp"
#include <iostream>

namespace {
using namespace meridian;
using detail::MovieAudioClock;
int checks = 0;

void expect(bool pass, const char* message) {
    ++checks;
    if (!pass)
        throw std::runtime_error(message);
}

template <class Error = std::invalid_argument> void rejects(auto call) {
    try {
        call();
    } catch (const Error&) {
        ++checks;
        return;
    }
    throw std::runtime_error("Invalid clock request accepted");
}

void verify(float duration, int fps, int expected) {
    const int count = movieFrameCount(duration, fps);
    expect(count == expected, "Frame count mismatch");
    expect(count > 0 && double(count - 1) / fps <= duration, "Final shutter time out of bounds");
    const auto nominal = [=](int64_t n) { return n * 48000 / fps; };
    const int64_t wanted = std::llround(48000. * duration);
    const MovieAudioClock clock(fps, duration);
    expect(clock.boundary(0) == 0 && clock.boundary(count - 1) == nominal(count - 1), "Previous boundary");
    expect(clock.boundary(count) == std::max(nominal(count), wanted), "Lost tail or shortened padding");
    expect(clock.boundary(count) - nominal(count) <= 7, "Scene correction too large");
    expect(clock.boundary(count + 1) == nominal(count + 1) && clock.boundary(count) < nominal(count + 1),
           "Continuing after a corrected boundary");
    expect(MovieAudioClock(fps).boundary(count) == nominal(count), "Standalone fallback changed");
}

void examples() {
    verify(.1f, 30, 3);
    verify(.3f, 30, 9);
    expect(std::ceil(double(.3f) * 30) == 10, "Naive double-ceil witness");
    constexpr float almost = float(241. / 60);
    expect(std::ceil(almost * 60) == 242, "Legacy overrun witness");
    verify(almost, 60, 241);
    verify(.25f, 29, 8);
    verify(.25f, 5, 2);
    verify(float(6. / 23), 23, 6);
    expect(MovieAudioClock(23, float(6. / 23)).boundary(6) == 12522, "Short nearest-vs-floor tail");
    verify(float(71. / 208), 208, 71);
    expect(MovieAudioClock(208, float(71. / 208)).boundary(71) == 16385, "One-sample partial AAC block");
    verify(3599.890625f, 73, 262793);
    expect(std::ceil(3599.890625f * 73) == 262792, "Legacy underrun witness");
    verify(3000.793212890625f, 29, 87023);
    verify(3599.185302734375f, 27, 97178);
    expect(MovieAudioClock(27, 3599.185302734375).boundary(97178) == 172760895, "Seven-pair tail");
    expect(MovieAudioClock(63, 3599.5081787109366).boundary(226769) == 172776393,
           "Direct writer preserves double end");
    expect(MovieAudioClock(240, 86400.).boundary(20736000) == 4147200000LL, "Standalone day uses int64");
    expect(MovieAudioClock(24, 1.e-100).boundary(1) == 2000, "Sub-float end has zero PCM extent");
}

void bounds() {
    for (int fps : {0, -1, 241}) {
        rejects([&] { (void)movieFrameCount(.3f, fps); });
        rejects([&] { (void)MovieAudioClock(fps); });
    }
    for (float d : {0.f, -.1f, std::nextafter(3600.f, 4000.f), std::numeric_limits<float>::quiet_NaN(),
                    std::numeric_limits<float>::infinity()})
        rejects([&] { (void)movieFrameCount(d, 30); });
    for (double d : {-1., 86401., std::numeric_limits<double>::quiet_NaN()})
        rejects<std::runtime_error>([&] { (void)MovieAudioClock(30, d); });
    rejects([] { (void)MovieAudioClock(1).boundary(-1); });
    rejects([] { (void)MovieAudioClock(240).boundary(std::numeric_limits<int64_t>::max()); });
}

} // namespace

int main() {
    try {
        examples();
        bounds();
        for (int fps = 1; fps <= 240; ++fps) {
            // Three canonical boundaries per rate and their immediate float neighbors.
            for (int n : {fps, 13 * fps + 1, 3600 * fps - 1}) {
                const float cut = float(double(n) / fps);
                verify(std::nextafter(cut, 0.f), fps, n);
                verify(cut, fps, n);
                verify(std::nextafter(cut, 3600.f), fps, n + 1);
            }
            verify(3600.f, fps, 3600 * fps);
        }
        std::cout << checks << " movie clock checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "Movie clock failed after " << checks << " checks: " << e.what() << '\n';
        return 1;
    }
}
