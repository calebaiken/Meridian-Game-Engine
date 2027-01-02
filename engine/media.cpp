#include "engine/media.hpp"
#include "engine/aac_preroll.hpp"
#include "engine/audio_envelope.hpp"
#include "engine/movie_clock.hpp"
#include "engine/wave_mix.hpp"
#include "engine/files.hpp"
#include <windows.h>
#include <mmsystem.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <codecapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <stdexcept>
#include <thread>
#include <utility>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

namespace meridian {
namespace {
using Microsoft::WRL::ComPtr;
using Frame = int64_t;
using std::runtime_error;
constexpr int rate = AudioEnvelope::rate;
constexpr int frameBytes = 4; // two signed PCM16 channels
constexpr DWORD audioStream = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
constexpr Frame ticks = 10'000'000;

void check(HRESULT result, const char* what) {
    if (FAILED(result)) {
        char code[32];
        std::snprintf(code, sizeof code, " (0x%08lX)", static_cast<unsigned long>(result));
        throw runtime_error(std::string(what) + code);
    }
}

ComPtr<IMFMediaType> format(GUID major, GUID subtype) {
    ComPtr<IMFMediaType> type;
    check(MFCreateMediaType(&type), "Create media type");
    check(type->SetGUID(MF_MT_MAJOR_TYPE, major), "Set media type");
    check(type->SetGUID(MF_MT_SUBTYPE, subtype), "Set media subtype");
    return type;
}

ComPtr<IMFMediaType> audioType(bool compressed) {
    auto type = format(MFMediaType_Audio, compressed ? MFAudioFormat_AAC : MFAudioFormat_PCM);
    check(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2), "Stereo");
    check(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate), "Sample rate");
    check(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16), "Sample width");
    check(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, compressed ? 24000 : rate * frameBytes),
          "Audio bitrate");
    if (!compressed)
        check(type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, frameBytes), "PCM alignment");
    return type;
}

ComPtr<IMFSourceReader> openAudio(const fs::path& file, detail::AacPresentation* edit = nullptr) {
    ComPtr<IMFByteStream> stream;
    check(MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, file.c_str(),
                       &stream),
          "Open local audio file");
    if (edit)
        *edit = detail::aacPresentation(stream.Get());
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromByteStream(stream.Get(), nullptr, &reader), "Read audio file");
    check(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE), "Select media streams");
    check(reader->SetStreamSelection(audioStream, TRUE), "File has no usable audio stream");
    check(reader->SetCurrentMediaType(audioStream, nullptr, audioType(false).Get()),
          "Decode audio to 48 kHz stereo");
    return reader;
}

struct Locked {
    IMFMediaBuffer* buffer;
    BYTE* data{};
    DWORD size{};
    explicit Locked(IMFMediaBuffer* b) : buffer(b) {
        check(b->Lock(&data, nullptr, &size), "Lock media buffer");
    }
    ~Locked() { buffer->Unlock(); }
};

// Each active clip holds one decoded block. Start near the source trim for long
// files and use the actual seek timestamp to discard the resampler's preroll.
struct Track {
    fs::path file;
    AudioEnvelope envelope;
    Frame start, end, trim;
    ComPtr<IMFSourceReader> reader;
    std::vector<int16_t> block;
    detail::AacPresentation edit;
    Frame first = 0;
    bool ended = false;

    Track(const AudioClip& clip, detail::AudioTimeline timeline)
        : file(localFile(clip.path)), envelope(clip), start(detail::AudioTimeline::frame(clip.start)),
          end(timeline.stop(start, envelope.frames())), trim(detail::AudioTimeline::frame(clip.trim)) {
        if (!fs::is_regular_file(file))
            throw runtime_error("Missing audio file: " + clip.path);
    }

    void read(Frame target) {
        bool seek = false;
        if (!reader) {
            reader = openAudio(file, &edit);
            // The MF source reader returns the coded AAC timeline, including
            // encoder priming. Clip trims are on the edited presentation.
            first = -edit.preroll;
            if (target > 2 * rate) {
                PROPVARIANT pos{};
                pos.vt = VT_I8;
                pos.hVal.QuadPart = (target + edit.preroll - rate) * ticks / rate;
                seek = SUCCEEDED(reader->SetCurrentPosition(GUID_NULL, pos));
            }
        }
        first += Frame(block.size() / 2);
        block.clear();
        while (!ended && block.empty()) {
            ComPtr<IMFSample> sample;
            DWORD flags{};
            LONGLONG timestamp{};
            check(reader->ReadSample(audioStream, 0, nullptr, &flags, &timestamp, &sample),
                  "Decode audio block");
            if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))
                throw runtime_error("Audio stream changed format while decoding");
            ended = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
            if (!sample)
                continue;
            if (seek)
                first = std::llround(double(timestamp) * rate / ticks) - edit.preroll;
            ComPtr<IMFMediaBuffer> buffer;
            check(sample->ConvertToContiguousBuffer(&buffer), "Read PCM samples");
            Locked lock(buffer.Get());
            if (lock.size % frameBytes)
                throw runtime_error("Misaligned PCM block");
            block.resize(lock.size / sizeof(int16_t));
            std::memcpy(block.data(), lock.data, lock.size);
        }
    }

    void mix(Frame from, Frame until, std::vector<float>& sum) {
        Frame at = std::max(start, from);
        const Frame limit = std::min(end, until);
        while (at < limit) {
            const Frame target = trim + (at - start);
            if (edit.frames && target >= edit.frames)
                break;
            const Frame next = first + Frame(block.size() / 2);
            if (target >= next) {
                if (ended)
                    break; // pad short sources with silence
                read(target);
            } else if (target < first) {
                at += first - target;
            } else {
                const Frame sourceEnd = edit.frames ? std::min(next, edit.frames) : next;
                const Frame count = std::min(limit - at, sourceEnd - target);
                const auto samples = std::size_t(2 * count);
                envelope.mix(at - start, std::span(block).subspan(std::size_t(2 * (target - first)), samples),
                             std::span(sum).subspan(std::size_t(2 * (at - from)), samples));
                at += count;
            }
        }
        if (until >= end) {
            reader.Reset();
            block.clear();
        }
    }
};

struct Mixer {
    std::vector<Track> tracks;
    std::vector<float> sum;
    Frame end = 0;
    Mixer(const std::vector<AudioClip>& clips, detail::AudioTimeline timeline) {
        for (const auto& clip : clips) {
            auto& track = tracks.emplace_back(clip, timeline);
            end = std::max(end, track.end);
        }
    }
    void render(Frame from, Frame until, int16_t* out) {
        sum.assign(size_t(2 * (until - from)), 0.f);
        for (auto& track : tracks)
            track.mix(from, until, sum);
        std::transform(sum.begin(), sum.end(), out, [](float sample) {
            return int16_t(std::lrint(std::clamp(sample, -32768.f, 32767.f)));
        });
    }
};

// The playback thread owns the decoder COM objects and all waveOut buffers.
struct Playback {
    static constexpr int frames = 2048;
    struct Block {
        WAVEHDR header{};
        std::array<int16_t, frames * 2> samples{};
    };
    std::array<Block, 4> queue{};
    HANDLE ready{};
    HWAVEOUT device{};
    Playback() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "Initialize audio thread"); }
    ~Playback() {
        if (device) {
            waveOutReset(device);
            for (auto& b : queue)
                if (b.header.dwFlags & WHDR_PREPARED)
                    waveOutUnprepareHeader(device, &b.header, sizeof(WAVEHDR));
            waveOutClose(device);
        }
        if (ready)
            CloseHandle(ready);
        CoUninitialize();
    }
    void run(std::stop_token stop, const std::vector<AudioClip>& clips, Frame cursor,
             detail::AudioTimeline timeline, std::promise<void>& started) {
        Mixer mix(clips, timeline);
        if (cursor >= mix.end) {
            started.set_value();
            return;
        }
        ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ready)
            throw runtime_error("Cannot allocate playback event");
        WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, rate, rate * frameBytes, frameBytes, 16, 0};
        if (waveOutOpen(&device, WAVE_MAPPER, &format, DWORD_PTR(ready), 0, CALLBACK_EVENT))
            throw runtime_error("Cannot open the default audio output");
        bool playing = false;
        while (!stop.stop_requested()) {
            bool queued = false;
            for (auto& b : queue) {
                auto& h = b.header;
                if (h.dwFlags & WHDR_INQUEUE) {
                    queued = true;
                    continue;
                }
                if (cursor >= mix.end)
                    continue;
                const Frame until = std::min(mix.end, cursor + frames);
                mix.render(cursor, until, b.samples.data());
                h.lpData = reinterpret_cast<char*>(b.samples.data());
                h.dwBufferLength = DWORD((until - cursor) * frameBytes);
                if (!(h.dwFlags & WHDR_PREPARED) && waveOutPrepareHeader(device, &h, sizeof h))
                    throw runtime_error("Cannot prepare playback buffer");
                if (waveOutWrite(device, &h, sizeof h))
                    throw runtime_error("Cannot queue playback");
                if (!playing) {
                    started.set_value();
                    playing = true;
                }
                cursor = until;
                queued = true;
            }
            if (!queued)
                break;
            WaitForSingleObject(ready, 20);
        }
    }
};

ComPtr<IMFMediaType> videoType(int w, int h, int fps, bool compressed) {
    auto type = format(MFMediaType_Video, compressed ? MFVideoFormat_H264 : MFVideoFormat_NV12);
    check(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, w, h), "Set video size");
    check(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, fps, 1), "Set frame rate");
    check(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1), "Set aspect ratio");
    check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "Set progressive video");
    check(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709), "Set BT.709 matrix");
    check(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709), "Set BT.709 primaries");
    check(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709), "Set transfer function");
    check(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235), "Set limited range");
    if (compressed) {
        const auto bits = std::clamp(double(w) * h * fps * .18, 1.e6, 80.e6);
        check(type->SetUINT32(MF_MT_AVG_BITRATE, UINT32(bits)), "Set H.264 bitrate");
        check(type->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High), "Set H.264 profile");
    }
    return type;
}

// BT.709 limited-range Y'CbCr. Chroma averages all four pixels per NV12 cell.
void nv12(const BYTE* rgba, BYTE* dst, int w, int h) {
    BYTE* uv = dst + w * h;
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 2) {
            int red = 0, green = 0, blue = 0;
            for (int i : {0, 1, w, w + 1}) {
                const int n = y * w + x + i;
                const auto p = rgba + n * 4;
                red += p[0];
                green += p[1];
                blue += p[2];
                dst[n] = BYTE(16 + ((2991 * p[0] + 10064 * p[1] + 1016 * p[2] + 8192) >> 14));
            }
            *uv++ = BYTE(128 + ((-1649 * red - 5547 * green + 7196 * blue + 32768) >> 16));
            *uv++ = BYTE(128 + ((7196 * red - 6536 * green - 660 * blue + 32768) >> 16));
        }
}
} // namespace

struct Media::Impl {
    std::jthread worker;
    std::exception_ptr error;
    Impl() { check(MFStartup(MF_VERSION), "Start Windows Media Foundation"); }
    void halt() {
        worker.request_stop();
        if (worker.joinable())
            worker.join();
    }
    ~Impl() {
        halt();
        MFShutdown();
    }
};

Media::Media() : impl(std::make_unique<Impl>()) {
}
Media::~Media() = default;

float Media::duration(const std::string& path) {
    detail::AacPresentation edit;
    auto reader = openAudio(localFile(path), &edit);
    if (edit.frames)
        return float(double(edit.frames) / rate);
    PROPVARIANT value{};
    check(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &value),
          "Read audio duration");
    const auto length = (value.vt == VT_UI8) ? value.uhVal.QuadPart : 0;
    PropVariantClear(&value);
    if (!length)
        throw runtime_error("Audio duration unavailable");
    return float(double(length) / ticks);
}

void Media::verifyAudio(const std::string& path) {
    const auto file = localFile(path);
    // Some WAV readers accept a playable prefix of a truncated RIFF file.
    // Check the advertised container extent before asking the decoder.
    {
        std::ifstream in(file, std::ios::binary);
        char header[12];
        if (in.read(header, sizeof header) && std::memcmp(header, "RIFF", 4) == 0 &&
            std::memcmp(header + 8, "WAVE", 4) == 0) {
            uint32_t length;
            std::memcpy(&length, header + 4, sizeof length);
            if (length < 4 || uint64_t(length) + 8 > fs::file_size(file))
                throw runtime_error("Truncated RIFF audio container");
            // Check each declared chunk against its parent. A data chunk can
            // be truncated even if the outer RIFF length matches the file.
            uint64_t remaining = length - 4;
            for (unsigned chunk = 0; remaining; ++chunk) {
                if (chunk >= 65536 || remaining < 8 || !in.read(header, 8))
                    throw runtime_error("Invalid or excessive RIFF audio chunks");
                uint32_t size;
                std::memcpy(&size, header + 4, sizeof size);
                remaining -= 8;
                if (size > remaining)
                    throw runtime_error("Truncated RIFF audio chunk");
                auto extent = uint64_t(size) + (size < remaining ? size % 2 : 0);
                remaining -= extent;
                if (remaining)
                    in.seekg(std::streamoff(extent), std::ios::cur);
            }
        }
    }
    auto reader = openAudio(file);
    // The scene schema permits up to one day of trim plus one day of audio.
    constexpr Frame maxFrames = Frame(2 * 86400) * rate;
    Frame frames = 0;
    unsigned empty = 0;
    for (unsigned packet = 0; packet < (32u << 20); ++packet) {
        ComPtr<IMFSample> sample;
        DWORD flags = 0, bytes = 0;
        LONGLONG timestamp{};
        check(reader->ReadSample(audioStream, 0, nullptr, &flags, &timestamp, &sample), "Verify audio block");
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))
            throw runtime_error("Audio stream changed format or failed while decoding");
        if (sample)
            check(sample->GetTotalLength(&bytes), "Measure decoded audio block");
        if (bytes % frameBytes || bytes > (32u << 20))
            throw runtime_error("Invalid or oversized PCM block");
        frames += bytes / frameBytes;
        if (frames > maxFrames)
            throw runtime_error("Audio exceeds the 48-hour package limit");
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (!frames)
                throw runtime_error("Audio contains no decoded samples");
            return;
        }
        empty = bytes ? 0 : empty + 1;
        if (empty > 256)
            throw runtime_error("Audio decoder made no progress");
    }
    throw runtime_error("Audio exceeds the package decoder packet limit");
}

void Media::play(const std::vector<AudioClip>& clips, double time, std::optional<double> timelineEnd) {
    stop();
    if (clips.empty())
        return;
    std::promise<void> started;
    auto result = started.get_future();
    impl->worker = std::jthread([this, clips, cursor = detail::AudioTimeline::frame(time),
                                 timeline = detail::AudioTimeline(timelineEnd),
                                 start = std::move(started)](std::stop_token token) mutable {
        try {
            Playback playback;
            playback.run(token, clips, cursor, timeline, start);
        } catch (...) {
            const auto error = std::current_exception();
            try {
                start.set_exception(error);
            } catch (const std::future_error&) {
                impl->error = error;
            }
        }
    });
    result.get();
}

void Media::stop() {
    impl->halt();
    if (auto error = std::exchange(impl->error, {}))
        std::rethrow_exception(error);
}

int64_t Media::mixWave(const std::string& path, const std::vector<AudioClip>& clips, double duration) {
    return detail::writeMix<Mixer>(path, clips, duration);
}

struct MovieWriter::Impl {
    fs::path file, temp;
    ComPtr<IMFSinkWriter> writer;
    DWORD video{}, audio{};
    int width, height, fps;
    Frame frame = 0, submitted = 0;
    detail::MovieAudioClock movieClock;
    Mixer mix;
    Impl(int w, int h, int speed, const std::vector<AudioClip>& clips, std::optional<double> end)
        : width(w), height(h), fps(speed), movieClock(speed, end), mix(clips, detail::AudioTimeline(end)) {
        if (w < 2 || h < 2 || w > 8192 || h > 8192 || w % 2 || h % 2 || fps < 1 || fps > 240)
            throw runtime_error("Movie requires even dimensions and 1 to 240 fps");
    }
    ~Impl() {
        writer.Reset();
        if (!temp.empty())
            DeleteFileW(temp.c_str());
    }
    void open(const std::string& path) {
        file = localFile(path);
        if (_wcsicmp(file.extension().c_str(), L".mp4") != 0)
            throw runtime_error("Use a .mp4 movie path");
        GUID id{};
        check(CoCreateGuid(&id), "Create temporary filename");
        wchar_t name[40]{};
        StringFromGUID2(id, name, 40);
        temp = file.parent_path() / (std::wstring(name) + L".mp4");
        check(MFCreateSinkWriterFromURL(temp.c_str(), nullptr, nullptr, &writer), "Open MP4 output");
        check(writer->AddStream(videoType(width, height, fps, true).Get(), &video), "Add H.264 track");
        // Without this, the Windows MP4 muxer can offset the first video PTS by
        // one frame for B-picture reordering while leaving AAC at zero.
        ComPtr<IMFAttributes> parameters;
        check(MFCreateAttributes(&parameters, 1), "H.264 options");
        check(parameters->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0), "Disable B-frames");
        check(writer->SetInputMediaType(video, videoType(width, height, fps, false).Get(), parameters.Get()),
              "Configure H.264 encoder");
        if (!mix.tracks.empty()) {
            check(writer->AddStream(audioType(true).Get(), &audio), "Add AAC track");
            check(writer->SetInputMediaType(audio, audioType(false).Get(), nullptr), "Configure AAC encoder");
        }
        check(writer->BeginWriting(), "Start movie");
    }

    template <class Fill>
    void write(DWORD stream, DWORD bytes, Frame from, Frame until, Frame hz, Fill fill) {
        ComPtr<IMFMediaBuffer> buffer;
        check(MFCreateMemoryBuffer(bytes, &buffer), "Allocate movie block");
        {
            Locked lock(buffer.Get());
            fill(lock.data);
        }
        check(buffer->SetCurrentLength(bytes), "Set movie block length");
        ComPtr<IMFSample> sample;
        check(MFCreateSample(&sample), "Allocate movie sample");
        check(sample->AddBuffer(buffer.Get()), "Attach movie block");
        const Frame timestamp = from * ticks / hz;
        check(sample->SetSampleTime(timestamp), "Set timestamp");
        check(sample->SetSampleDuration(until * ticks / hz - timestamp), "Set sample duration");
        check(writer->WriteSample(stream, sample.Get()), "Encode movie sample");
    }
};

MovieWriter::MovieWriter(const std::string& path, int w, int h, int fps, const std::vector<AudioClip>& clips,
                         std::optional<double> timelineEnd)
    : impl(std::make_unique<Impl>(w, h, fps, clips, timelineEnd)) {
    impl->open(path);
}
MovieWriter::~MovieWriter() = default;
int64_t MovieWriter::audioFrames() const noexcept {
    return impl->submitted;
}

void MovieWriter::add(const std::vector<uint8_t>& rgba) {
    auto& m = *impl;
    if (!m.writer)
        throw runtime_error("Movie already closed");
    const DWORD pixels = DWORD(m.width * m.height);
    if (rgba.size() != size_t(pixels) * 4)
        throw runtime_error("Expected tightly packed RGBA8 frame");
    m.write(m.video, pixels * 3 / 2, m.frame, m.frame + 1, m.fps,
            [&](BYTE* p) { nv12(rgba.data(), p, m.width, m.height); });
    if (!m.mix.tracks.empty()) {
        // Warm the encoder's overlap window before the authored onset.
        // Only the AAC input clock includes this packet.
        constexpr Frame priming = detail::aacPrerollPairs;
        if (!m.frame)
            m.write(m.audio, DWORD(priming * frameBytes), 0, priming, rate,
                    [](BYTE* p) { std::memset(p, 0, priming * frameBytes); });
        const Frame first = m.movieClock.boundary(m.frame), last = m.movieClock.boundary(m.frame + 1);
        m.write(m.audio, DWORD((last - first) * frameBytes), first + priming, last + priming, rate,
                [&](BYTE* p) { m.mix.render(first, last, reinterpret_cast<int16_t*>(p)); });
        m.submitted += last - first;
    }
    ++m.frame;
}

void MovieWriter::finish(bool replace) {
    auto& m = *impl;
    if (!m.writer || !m.frame)
        throw runtime_error("Cannot finalize closed or empty movie");
    const HRESULT result = m.writer->Finalize();
    m.writer.Reset();
    check(result, "Finalize MP4");
    if (m.submitted)
        detail::trimAacPreroll(m.temp, m.submitted);
    if (!MoveFileExW(m.temp.c_str(), m.file.c_str(),
                     (replace ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH))
        check(HRESULT_FROM_WIN32(GetLastError()), "Publish MP4");
    m.temp.clear();
}
} // namespace meridian
