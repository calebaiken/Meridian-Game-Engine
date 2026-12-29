#include "engine/media.hpp"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace meridian;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

static void require(bool condition, const char* failure) {
    if (!condition)
        throw std::runtime_error(failure);
}
static void ok(HRESULT value) {
    if (FAILED(value))
        throw std::runtime_error("MF test readback failed " + std::to_string(value));
}
static std::string utf8(const fs::path& file) {
    const auto s = file.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

// 24 kHz mono. Two isolated, non-musical test pulses among four seconds of silence.
static void wave(const fs::path& file) {
    std::ofstream stream(file, std::ios::binary);
    auto put = [&](auto n) { stream.write(reinterpret_cast<const char*>(&n), sizeof n); };
    constexpr uint32_t hz = 24000, count = hz * 4;
    stream.write("RIFF", 4);
    put(uint32_t(36 + count * 2));
    stream.write("WAVEfmt ", 8);
    put(uint32_t(16));
    put(uint16_t(1));
    put(uint16_t(1));
    put(hz);
    put(uint32_t(hz * 2));
    put(uint16_t(2));
    put(uint16_t(16));
    stream.write("data", 4);
    put(uint32_t(count * 2));
    for (uint32_t i = 0; i < count; ++i) {
        const auto pos = i % hz;
        const bool pulse = (i < hz || i >= 3 * hz) && pos >= hz / 4 && pos < hz / 4 + 96;
        put(int16_t(pulse ? 12000 : 0));
    }
    require(bool(stream), "Cannot create fixture");
}

static void readback(const fs::path& movie) {
    ComPtr<IMFSourceReader> reader;
    ok(MFCreateSourceReaderFromURL(movie.c_str(), nullptr, &reader));
    constexpr DWORD video = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    constexpr DWORD audio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    ComPtr<IMFMediaType> type;
    GUID sub{};
    ok(reader->GetNativeMediaType(video, 0, &type));
    ok(type->GetGUID(MF_MT_SUBTYPE, &sub));
    require(sub == MFVideoFormat_H264, "Missing H.264 video");
    UINT32 w, h;
    ok(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h));
    require(w == 320 && h == 180, "Incorrect video size");
    ok(reader->SetStreamSelection(audio, FALSE));
    int frames = 0;
    for (;;) {
        DWORD flags = 0;
        LONGLONG stamp = 0;
        ComPtr<IMFSample> sample;
        ok(reader->ReadSample(video, 0, nullptr, &flags, &stamp, &sample));
        if (sample) {
            require(std::abs(stamp - frames * 10'000'000LL / 29) < 1000,
                    "Incorrect video presentation timestamp");
            ++frames;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
    }
    require(frames == 29, "Incorrect frame count");
    ok(MFCreateSourceReaderFromURL(movie.c_str(), nullptr, &reader));
    ok(reader->GetNativeMediaType(audio, 0, &type));
    ok(type->GetGUID(MF_MT_SUBTYPE, &sub));
    require(sub == MFAudioFormat_AAC, "Missing AAC audio");
    ok(reader->SetStreamSelection(video, FALSE));
    ok(MFCreateMediaType(&type));
    ok(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    ok(type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM));
    ok(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));
    ok(reader->SetCurrentMediaType(audio, nullptr, type.Get()));
    ok(reader->GetCurrentMediaType(audio, &type));
    UINT32 hz = 0, channels = 0;
    ok(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &hz));
    ok(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels));
    require(hz == 48000 && channels == 2, "Incorrect AAC layout");
    std::vector<int> peak;
    for (;;) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        ok(reader->ReadSample(audio, 0, nullptr, &flags, nullptr, &sample));
        if (sample) {
            ComPtr<IMFMediaBuffer> buffer;
            ok(sample->ConvertToContiguousBuffer(&buffer));
            DWORD length = 0;
            BYTE* bytes = nullptr;
            ok(buffer->Lock(&bytes, nullptr, &length));
            const auto pcm = reinterpret_cast<const int16_t*>(bytes);
            for (DWORD i = 0; i < length / 4; ++i)
                peak.push_back(std::abs(int(pcm[i * 2])));
            ok(buffer->Unlock());
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
    }
    require(peak.size() >= 45000 && peak.size() < 54000, "Incorrect audio frame count");
    auto amplitude = [&](int ms) {
        return *std::max_element(peak.begin() + 48 * (ms - 50), peak.begin() + 48 * (ms + 50));
    };
    const int a = amplitude(250), b = amplitude(550), c = amplitude(750);
    std::cout << "Decoded peaks " << a << ' ' << b << ' ' << c << "\n";
    require(a > 500 && b > 500 && c > 500, "Pulse outside requested time or missing");
    require(c > a * 1.4 && c < a * 2.7, "Overlapping clips were not mixed at their assigned gains");
    require(amplitude(90) < 100 && amplitude(405) < 100 && amplitude(885) < 100, "Expected silent sections");
}

static void test(bool keep, bool preview, const std::string& mp3) {
    Media media;
    const auto dir = fs::current_path() / ("media-check-" + std::to_string(GetCurrentProcessId()) + "-" +
                                           std::to_string(GetTickCount64()));
    require(fs::create_directory(dir), "Scratch directory already exists");
    const auto sound = dir / L"impulse-\u03bb.wav", movie = dir / L"frames-\u03bb.mp4";
    wave(sound);
    const auto path = utf8(sound);
    require(std::abs(media.duration(path) - 4) < .002f, "WAV duration");
    media.play({}, 0);
    if (preview) {
        media.play({{path, 0, .5f, .2f, 0}}, .05f);
        Sleep(80);
        media.stop();
    }
    const std::vector<AudioClip> clips = {{path, .10f, .10f, .30f, .35f},
                                          {path, .45f, 3.15f, .20f, .35f},
                                          {path, .60f, .10f, .30f, .35f},
                                          {path, .60f, .10f, .30f, .35f},
                                          {path, .25f, .10f, .30f, 0}};
    bool rejected = false;
    try {
        MovieWriter bad(utf8(movie), 319, 180, 29, clips);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    require(rejected, "Odd width accepted");
    std::vector<uint8_t> frame(320 * 180 * 4, 0);
    MovieWriter writer(utf8(movie), 320, 180, 29, clips);
    rejected = false;
    try {
        writer.add({0, 1, 2});
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    require(rejected, "Invalid frame accepted");
    for (int i = 0; i < 29; ++i) {
        for (int n = 0; n < 320 * 180; ++n) {
            frame[n * 4] = n < 320 * 90 ? 230 : 10;
            frame[n * 4 + 1] = uint8_t(i * 6);
            frame[n * 4 + 2] = n < 320 * 90 ? 10 : 230;
            frame[n * 4 + 3] = 255;
        }
        writer.add(frame);
    }
    writer.finish();
    const auto original = fs::file_size(movie);
    {
        MovieWriter aborted(utf8(movie), 320, 180, 29, {});
        aborted.add(frame);
    }
    require(original == fs::file_size(movie), "An abandoned export replaced a completed file");
    readback(movie);
    if (!mp3.empty()) {
        require(std::abs(media.duration(mp3) - 4) < .15f, "MP3 fixture duration");
        const auto output = dir / L"mp3-import.mp4";
        MovieWriter second(utf8(output), 320, 180, 30, {{mp3, 0, 0, 1, .5f}});
        for (int i = 0; i < 30; ++i)
            second.add(frame);
        second.finish();
        if (!keep)
            fs::remove(output);
    }
    if (keep)
        std::cout << "Fixtures: " << utf8(dir) << "\n";
    else {
        fs::remove(sound);
        fs::remove(movie);
        require(fs::remove(dir), "Unexpected temporary output");
    }
}

int main(int argc, char** argv) {
    bool keep = false, preview = false;
    std::string mp3;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--keep")
            keep = true;
        else if (arg == "--preview")
            preview = true;
        else
            mp3 = arg;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    try {
        test(keep, preview, mp3);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        CoUninitialize();
        return 1;
    }
    CoUninitialize();
    return 0;
}
