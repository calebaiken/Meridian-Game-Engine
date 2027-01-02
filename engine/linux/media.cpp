#include "engine/media.hpp"
#include "engine/audio_envelope.hpp"
#include "engine/movie_clock.hpp"
#include "engine/wave_mix.hpp"
#include "engine/files.hpp"
#include <SDL.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <limits>
#include <numeric>
#include <thread>
#include <utility>

namespace meridian {
namespace {
using Frame = int64_t;
using std::runtime_error;
constexpr int rate = AudioEnvelope::rate;
constexpr int frameBytes = 2 * sizeof(int16_t);
constexpr AVRational sampleClock{1, rate};
constexpr Frame maxSamples = Frame(2 * 86400) * rate;

void check(int result, const char* operation) {
    if (result >= 0)
        return;
    char explanation[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(result, explanation, sizeof explanation);
    throw runtime_error(std::string(operation) + " (" + explanation + ")");
}
template <class T> T* allocated(T* p) {
    if (!p)
        throw std::bad_alloc{};
    return p;
}
template <class T, void (*Free)(T**)> struct Release {
    void operator()(T* p) const noexcept { Free(&p); }
};
template <class T, void (*Free)(T**)> using Handle = std::unique_ptr<T, Release<T, Free>>;
using Codec = Handle<AVCodecContext, avcodec_free_context>;
using Packet = Handle<AVPacket, av_packet_free>;
using Samples = Handle<AVFrame, av_frame_free>;
using Container = std::unique_ptr<AVFormatContext, decltype(&avformat_free_context)>;

// Borrow a pinned, seekable descriptor. FFmpeg never resolves a user-supplied
// URL or opens the output path. All callbacks return errno-style AVERRORs.
struct FileIO {
    int fd;
    AVIOContext* context;
    static int readBytes(void* opaque, uint8_t* dst, int bytes) {
        const int fd = static_cast<FileIO*>(opaque)->fd;
        ssize_t n;
        do {
            n = ::read(fd, dst, bytes);
        } while (n < 0 && errno == EINTR);
        return n < 0 ? AVERROR(errno) : n ? int(n) : AVERROR_EOF;
    }
#if LIBAVFORMAT_VERSION_MAJOR >= 61
    using Byte = const uint8_t;
#else
    using Byte = uint8_t;
#endif
    static int writeBytes(void* opaque, Byte* src, int bytes) {
        const int fd = static_cast<FileIO*>(opaque)->fd;
        for (int done = 0; done < bytes;) {
            const auto n = ::write(fd, src + done, bytes - done);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return AVERROR(n < 0 ? errno : EIO);
            done += int(n);
        }
        return bytes;
    }
    static int64_t seek(void* opaque, int64_t offset, int whence) {
        const int fd = static_cast<FileIO*>(opaque)->fd;
        whence &= ~AVSEEK_FORCE;
        if (whence == AVSEEK_SIZE) {
            struct stat st{};
            return ::fstat(fd, &st) < 0 ? AVERROR(errno) : st.st_size;
        }
        const auto pos = ::lseek(fd, offset, whence);
        return pos < 0 ? AVERROR(errno) : pos;
    }
    explicit FileIO(int file, bool writing) : fd(file) {
        constexpr int bytes = 64 * 1024;
        auto* buffer = allocated(static_cast<uint8_t*>(av_malloc(bytes)));
        context = avio_alloc_context(buffer, bytes, writing, this, writing ? nullptr : readBytes,
                                     writing ? writeBytes : nullptr, seek);
        if (!context) {
            av_free(buffer);
            throw std::bad_alloc{};
        }
    }
    FileIO(const FileIO&) = delete;
    ~FileIO() {
        // The probing code can replace the original buffer.
        av_freep(&context->buffer);
        avio_context_free(&context);
    }
};

int openSource(const fs::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
    if (fd < 0)
        linux_files::fail("Cannot open audio", path);
    return fd;
}
// A WAV demuxer can recover a playable prefix of a truncated container.
// Inspect the outer length and every advertised chunk on the same descriptor.
void validateSource(int fd, const fs::path& path) {
    struct stat st{};
    if (::fstat(fd, &st) < 0)
        linux_files::fail("Cannot inspect audio", path);
    if (!S_ISREG(st.st_mode) || st.st_size <= 0)
        throw runtime_error("Expected a nonempty regular audio file");
    uint8_t header[12];
    auto readAt = [&](off_t at, std::size_t len) {
        ssize_t n;
        do {
            n = ::pread(fd, header, len, at);
        } while (n < 0 && errno == EINTR);
        if (n != ssize_t(len))
            throw runtime_error("Incomplete audio header");
    };
    if (st.st_size < 12)
        throw runtime_error("Audio file is too short");
    readAt(0, 12);
    if (std::memcmp(header, "RIFF", 4) || std::memcmp(header + 8, "WAVE", 4))
        return;
    const int64_t end = int64_t(AV_RL32(header + 4)) + 8;
    if (end < 12 || end > st.st_size)
        throw runtime_error("Truncated RIFF audio container");
    int64_t at = 12;
    for (unsigned chunk = 0; at < end; ++chunk) {
        if (chunk >= 65536 || end - at < 8)
            throw runtime_error("Invalid or excessive RIFF audio chunks");
        readAt(at, 8);
        const auto length = AV_RL32(header + 4);
        at += 8 + int64_t(length);
        if (at > end)
            throw runtime_error("Truncated RIFF audio chunk");
        if (at < end)
            at += length % 2;
    }
}

struct Layout {
    AVChannelLayout value{};
    ~Layout() { av_channel_layout_uninit(&value); }
};

// One decoder and resampler per active clip. The sample cursor is counted
// from the beginning of the decoded source, not accumulated wall time.
struct Decoder {
    linux_files::Descriptor file;
    FileIO io;
    Handle<AVFormatContext, avformat_close_input> input;
    AVStream* stream{};
    Codec codec;
    Packet packet{allocated(av_packet_alloc())};
    Samples frame{allocated(av_frame_alloc())};
    Handle<SwrContext, swr_free> resampler;
    Layout source;
    int hz = 0, format = -1;
    Frame total = 0, sourceSamples = 0;
    unsigned packets = 0, idle = 0;
    bool flushed = false, drained = false;
    int64_t firstStamp = AV_NOPTS_VALUE;

    explicit Decoder(const fs::path& path) : file(openSource(path)), io(file.fd, false) {
        validateSource(file.fd, path);
        Container setup(allocated(avformat_alloc_context()), avformat_free_context);
        setup->pb = io.context;
        setup->flags |= AVFMT_FLAG_CUSTOM_IO;
        setup->max_streams = 64;
        setup->io_open = [](AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) {
            return AVERROR(EACCES);
        };
        check(av_opt_set(setup.get(), "format_whitelist", "wav,mp3,flac,mov,mp4,m4a,3gp,3g2,mj2,aac", 0),
              "Restrict audio containers");
        auto* opened = setup.release();
        const int result = avformat_open_input(&opened, "", nullptr, nullptr);
        input.reset(opened);
        check(result, "Open local audio stream");
        for (unsigned i = 0; i < input->nb_streams; ++i)
            if (input->streams[i]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
                input->streams[i]->discard = AVDISCARD_ALL;
        check(avformat_find_stream_info(input.get(), nullptr), "Inspect audio stream");
        const AVCodec* decoder = nullptr;
        const int index = av_find_best_stream(input.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
        check(index, "Missing decodable audio stream");
        stream = input->streams[index];
        codec.reset(allocated(avcodec_alloc_context3(decoder)));
        check(avcodec_parameters_to_context(codec.get(), stream->codecpar), "Read audio format");
        codec->pkt_timebase = stream->time_base;
        codec->thread_count = 1;
        codec->err_recognition = AV_EF_EXPLODE | AV_EF_CRCCHECK;
        check(avcodec_open2(codec.get(), decoder, nullptr), "Open audio decoder");
    }

    float duration() const {
        const double seconds = stream->duration > 0 ? stream->duration * av_q2d(stream->time_base)
                                                    : double(input->duration) / AV_TIME_BASE;
        if (!std::isfinite(seconds) || seconds <= 0)
            throw runtime_error("Audio duration unavailable");
        return float(seconds);
    }
    bool decode() {
        for (;;) {
            const int status = avcodec_receive_frame(codec.get(), frame.get());
            if (status == AVERROR_EOF)
                return false;
            if (status != AVERROR(EAGAIN)) {
                check(status, "Decode audio block");
                if (frame->decode_error_flags || (frame->flags & AV_FRAME_FLAG_CORRUPT) ||
                    frame->nb_samples <= 0)
                    throw runtime_error("Invalid decoded audio frame");
                sourceSamples += frame->nb_samples;
                idle = 0;
                return true;
            }
            if (flushed || ++idle > 256)
                throw runtime_error("Audio decoder made no progress");
            for (;;) {
                if (++packets > (32u << 20))
                    throw runtime_error("Audio packet limit exceeded");
                const int result = av_read_frame(input.get(), packet.get());
                if (result == AVERROR_EOF) {
                    if (io.context->error != AVERROR_EOF)
                        check(io.context->error, "Read audio file");
                    check(avcodec_send_packet(codec.get(), nullptr), "Drain audio decoder");
                    flushed = true;
                    break;
                }
                check(result, "Read audio packet");
                if (packet->stream_index != stream->index) {
                    av_packet_unref(packet.get());
                    continue;
                }
                if (packet->flags & AV_PKT_FLAG_CORRUPT)
                    throw runtime_error("Corrupt audio packet");
                const int sent = avcodec_send_packet(codec.get(), packet.get());
                av_packet_unref(packet.get());
                check(sent, "Send audio packet");
                break;
            }
        }
    }
    void prepare() {
        auto& layout = frame->ch_layout;
        if (layout.nb_channels < 1 || layout.nb_channels > 64 || frame->sample_rate <= 0)
            throw runtime_error("Unsupported audio layout or sample rate");
        if (resampler) {
            if (hz != frame->sample_rate || format != frame->format ||
                av_channel_layout_compare(&source.value, &layout) != 0)
                throw runtime_error("Audio stream changed format while decoding");
            return;
        }
        firstStamp = frame->best_effort_timestamp;
        hz = frame->sample_rate;
        format = frame->format;
        check(av_channel_layout_copy(&source.value, &layout), "Copy audio layout");
        Layout stereo;
        av_channel_layout_default(&stereo.value, 2);
        SwrContext* raw = nullptr;
        const int result = swr_alloc_set_opts2(&raw, &stereo.value, AV_SAMPLE_FMT_S16, rate, &layout,
                                               AVSampleFormat(format), hz, 0, nullptr);
        resampler.reset(raw);
        check(result, "Configure stereo resampling");
        check(swr_init(resampler.get()), "Initialize stereo resampling");
    }
    bool next(std::vector<int16_t>& pcm) {
        pcm.clear();
        for (;;) {
            if (!drained)
                drained = !decode();
            if (!drained)
                prepare();
            if (!resampler)
                return false;
            const int n = drained ? 0 : frame->nb_samples;
            const int capacity = swr_get_out_samples(resampler.get(), n);
            check(capacity, "Size resampled block");
            if (capacity > (32 << 20) / frameBytes)
                throw runtime_error("Oversized PCM block");
            pcm.resize(std::size_t(2) * std::max(1, capacity));
            uint8_t* out = reinterpret_cast<uint8_t*>(pcm.data());
            const uint8_t* planes[64]{};
            if (!drained) {
                const int count =
                    av_sample_fmt_is_planar(AVSampleFormat(format)) ? frame->ch_layout.nb_channels : 1;
                std::copy_n(frame->extended_data, count, planes);
            }
            const int produced =
                swr_convert(resampler.get(), &out, std::max(1, capacity), drained ? nullptr : planes, n);
            check(produced, "Convert to 48 kHz stereo");
            pcm.resize(std::size_t(produced) * 2);
            total += produced;
            if (total > maxSamples)
                throw runtime_error("Audio exceeds the 48-hour package limit");
            if (produced || drained)
                return produced != 0;
        }
    }
    // Start one second early. On failed or ambiguous seeks, the caller
    // reopens from sample zero rather than assuming a packet landed exactly.
    bool preroll(Frame target, std::vector<int16_t>& pcm, Frame& first) {
        const auto base = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        const auto offset = av_rescale_q(target - rate, sampleClock, stream->time_base);
        if (offset < 0 || base > std::numeric_limits<int64_t>::max() - offset ||
            av_seek_frame(input.get(), stream->index, base + offset, AVSEEK_FLAG_BACKWARD) < 0)
            return false;
        avcodec_flush_buffers(codec.get());
        if (!next(pcm) || firstStamp == AV_NOPTS_VALUE)
            return false;
        const double at = (double(firstStamp) - double(base)) * av_q2d(stream->time_base) * rate;
        if (!(at >= 0 && at <= target))
            return false;
        first = std::llround(at);
        return true;
    }
};

struct Track {
    fs::path file;
    AudioEnvelope envelope;
    Frame start, end, trim;
    std::unique_ptr<Decoder> reader;
    std::vector<int16_t> block;
    Frame first = 0;
    bool ended = false;

    Track(const AudioClip& clip, detail::AudioTimeline timeline)
        : file(localFile(clip.path)), envelope(clip), start(detail::AudioTimeline::frame(clip.start)),
          end(timeline.stop(start, envelope.frames())), trim(detail::AudioTimeline::frame(clip.trim)) {
        if (!fs::is_regular_file(file))
            throw runtime_error("Missing regular audio file " + clip.path);
    }
    void read(Frame target) {
        first += Frame(block.size() / 2);
        if (!reader) {
            reader = std::make_unique<Decoder>(file);
            if (target > 2 * rate) {
                if (reader->preroll(target, block, first))
                    return;
                reader = std::make_unique<Decoder>(file);
            }
        }
        ended = !reader->next(block);
        if (ended)
            reader.reset();
    }
    void mix(Frame from, Frame until, std::vector<float>& sum, std::stop_token stop) {
        Frame at = std::max(start, from);
        const Frame limit = std::min(end, until);
        while (at < limit && !stop.stop_requested()) {
            const Frame target = trim + at - start;
            const Frame next = first + Frame(block.size() / 2);
            if (target >= next) {
                if (ended)
                    break; // A short source contributes silence.
                read(target);
            } else if (target < first) {
                at += first - target;
            } else {
                const Frame n = std::min(limit - at, next - target);
                const auto samples = std::size_t(2 * n);
                envelope.mix(at - start, std::span(block).subspan(std::size_t(2 * (target - first)), samples),
                             std::span(sum).subspan(std::size_t(2 * (at - from)), samples));
                at += n;
            }
        }
        if (until >= end && from < end) {
            reader.reset();
            std::vector<int16_t>().swap(block);
        }
    }
};
struct Mixer {
    std::vector<Track> tracks;
    std::vector<float> sum;
    Frame end = 0;
    Mixer(const std::vector<AudioClip>& clips, detail::AudioTimeline timeline) {
        tracks.reserve(clips.size());
        for (const auto& clip : clips)
            end = std::max(end, tracks.emplace_back(clip, timeline).end);
    }
    void render(Frame from, Frame until, int16_t* out, std::stop_token stop = {}) {
        sum.assign(std::size_t(2 * (until - from)), 0.f);
        for (auto& track : tracks)
            track.mix(from, until, sum, stop);
        std::transform(sum.begin(), sum.end(), out,
                       [](float s) { return int16_t(std::lrint(std::clamp(s, -32768.f, 32767.f))); });
    }
};

[[noreturn]] void sdlError(const char* operation) {
    throw runtime_error(std::string(operation) + " (" + SDL_GetError() + ")");
}
struct Device {
    SDL_AudioDeviceID id{};
    Uint32 periodMs{};
    Device() {
        SDL_AudioSpec desired{};
        desired.freq = rate;
        desired.format = AUDIO_S16SYS;
        desired.channels = 2;
        desired.samples = 1024;
        SDL_AudioSpec actual{};
        id = SDL_OpenAudioDevice(nullptr, 0, &desired, &actual, 0);
        if (!id)
            sdlError("Open stereo audio device");
        periodMs = (1000u * actual.samples + rate - 1) / rate;
    }
    ~Device() { SDL_CloseAudioDevice(id); }
};
void preview(Mixer& mixer, Frame cursor, std::promise<void>& started, std::stop_token stop) {
    Device device;
    constexpr int frames = 2048;
    std::array<int16_t, 2 * frames> pcm{};
    bool playing = false;
    while (!stop.stop_requested()) {
        const auto queued = SDL_GetQueuedAudioSize(device.id);
        if (!queued && cursor >= mixer.end) {
            // Empty means SDL has handed off the last buffer. Allow one
            // device period for playback unless the host requests a stop.
            for (Uint32 ms = 0; ms < device.periodMs && !stop.stop_requested(); ms += 5)
                SDL_Delay(5);
            break;
        }
        if (playing && SDL_GetAudioDeviceStatus(device.id) == SDL_AUDIO_STOPPED)
            throw runtime_error("Audio output stopped unexpectedly");
        if (cursor >= mixer.end || queued > 3 * frames * frameBytes) {
            SDL_Delay(5);
            continue;
        }
        const Frame until = std::min(mixer.end, cursor + frames);
        mixer.render(cursor, until, pcm.data(), stop);
        if (SDL_QueueAudio(device.id, pcm.data(), Uint32((until - cursor) * frameBytes)) < 0)
            sdlError("Queue stereo audio");
        if (!playing) {
            SDL_PauseAudioDevice(device.id, 0);
            started.set_value();
            playing = true;
        }
        cursor = until;
    }
}
} // namespace

struct Media::Impl {
    std::jthread worker;
    std::exception_ptr error;
    bool initialized = false;
    void halt() {
        worker.request_stop();
        if (worker.joinable())
            worker.join();
    }
    ~Impl() {
        halt();
        if (initialized)
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
};
Media::Media() : impl(std::make_unique<Impl>()) {
}
Media::~Media() = default;
int64_t Media::mixWave(const std::string& path, const std::vector<AudioClip>& clips, double duration) {
    return detail::writeMix<Mixer>(path, clips, duration);
}
float Media::duration(const std::string& path) {
    return Decoder(localFile(path)).duration();
}
void Media::verifyAudio(const std::string& path) {
    Decoder decoder(localFile(path));
    std::vector<int16_t> pcm;
    while (decoder.next(pcm)) {
    }
    if (!decoder.total)
        throw runtime_error("Audio contains no decoded samples");
    // An intact prefix of a FLAC file can end at a frame boundary with no
    // decoder error. RFC 9639 section 8.2 gives the exact interchannel count
    // in the low 36 bits of STREAMINFO bytes 10..17. Zero means unknown.
    const auto& p = *decoder.stream->codecpar;
    if (p.codec_id == AV_CODEC_ID_FLAC && !std::strcmp(decoder.input->iformat->name, "flac") && p.extradata &&
        p.extradata_size == 34) {
        const auto expected = AV_RB64(p.extradata + 10) & ((uint64_t(1) << 36) - 1);
        if (expected && expected != uint64_t(decoder.sourceSamples))
            throw runtime_error("Decoded FLAC length disagrees with STREAMINFO");
    }
}
void Media::play(const std::vector<AudioClip>& clips, double time, std::optional<double> timelineEnd) {
    stop();
    if (clips.empty())
        return;
    const Frame cursor = detail::AudioTimeline::frame(time);
    Mixer mixer(clips, detail::AudioTimeline(timelineEnd));
    if (cursor >= mixer.end)
        return;
    if (!impl->initialized) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0)
            sdlError("Initialize audio playback");
        impl->initialized = true;
    }
    std::promise<void> started;
    auto result = started.get_future();
    impl->worker = std::jthread(
        [this, cursor, mix = std::move(mixer), start = std::move(started)](std::stop_token token) mutable {
            try {
                preview(mix, cursor, start, token);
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

namespace {
fs::path moviePath(const std::string& path, int width, int height, int fps) {
    if (width < 2 || height < 2 || width > 8192 || height > 8192 || width % 2 || height % 2 || fps < 1 ||
        fps > 240)
        throw runtime_error("Movie requires even dimensions and 1 to 240 fps");
    const auto file = localFile(path);
    if (!hasExtension(file, ".mp4"))
        throw runtime_error("Use a .mp4 movie path");
    return file;
}

// The same limited-range BT.709 conversion as the Windows NV12 path, but
// libx264 consumes separate U and V planes. Average the full 2x2 cell.
void yuv420(const uint8_t* rgba, AVFrame& frame) {
    for (int y = 0; y < frame.height; y += 2) {
        uint8_t* u = frame.data[1] + (y / 2) * frame.linesize[1];
        uint8_t* v = frame.data[2] + (y / 2) * frame.linesize[2];
        for (int x = 0; x < frame.width; x += 2) {
            int red = 0, green = 0, blue = 0;
            for (int j = 0; j < 2; ++j) {
                auto* luma = frame.data[0] + (y + j) * frame.linesize[0];
                for (int i = 0; i < 2; ++i) {
                    const auto* p = rgba + 4 * ((y + j) * frame.width + x + i);
                    red += p[0];
                    green += p[1];
                    blue += p[2];
                    luma[x + i] = uint8_t(16 + ((2991 * p[0] + 10064 * p[1] + 1016 * p[2] + 8192) >> 14));
                }
            }
            *u++ = uint8_t(128 + ((-1649 * red - 5547 * green + 7196 * blue + 32768) >> 16));
            *v++ = uint8_t(128 + ((7196 * red - 6536 * green - 660 * blue + 32768) >> 16));
        }
    }
}

struct Encoder {
    AVStream* stream{};
    Codec codec;
    Samples frame;
    Packet packet;
    void open(AVFormatContext& movie, int width, int height, int fps, bool video) {
        const auto* encoder = avcodec_find_encoder_by_name(video ? "libx264" : "aac");
        if (!encoder)
            throw runtime_error(video ? "FFmpeg has no libx264 encoder" : "FFmpeg has no AAC encoder");
        stream = allocated(avformat_new_stream(&movie, nullptr));
        codec.reset(allocated(avcodec_alloc_context3(encoder)));
        if (movie.oformat->flags & AVFMT_GLOBALHEADER)
            codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        // Suppress per-file encoder statistics without changing FFmpeg's
        // global logger or disturbing other media clients in this process.
        codec->log_level_offset = AV_LOG_INFO;
        if (video) {
            codec->width = width;
            codec->height = height;
            codec->pix_fmt = AV_PIX_FMT_YUV420P;
            codec->sample_aspect_ratio = {1, 1};
            codec->time_base = {1, fps};
            codec->framerate = {fps, 1};
            codec->color_range = AVCOL_RANGE_MPEG;
            codec->color_primaries = AVCOL_PRI_BT709;
            codec->colorspace = AVCOL_SPC_BT709;
            codec->color_trc = AVCOL_TRC_BT709;
            codec->bit_rate = int64_t(std::clamp(double(width) * height * fps * .18, 1e6, 80e6));
            codec->max_b_frames = 0;
            codec->gop_size = 2 * fps;
            codec->thread_count = 4;
            check(av_opt_set(codec->priv_data, "preset", "veryfast", 0), "Select H.264 preset");
            check(av_opt_set(codec->priv_data, "profile", "high", 0), "Select H.264 profile");
            check(av_opt_set(codec->priv_data, "tune", "zerolatency", 0), "Disable video lookahead");
            stream->avg_frame_rate = codec->framerate;
        } else {
            codec->sample_fmt = AV_SAMPLE_FMT_FLTP;
            codec->sample_rate = rate;
            codec->time_base = sampleClock;
            codec->bit_rate = 160000;
            av_channel_layout_default(&codec->ch_layout, 2);
        }
        check(avcodec_open2(codec.get(), encoder, nullptr),
              video ? "Open H.264 encoder" : "Open AAC encoder");
        stream->time_base = codec->time_base;
        check(avcodec_parameters_from_context(stream->codecpar, codec.get()), "Set movie stream parameters");
        frame.reset(allocated(av_frame_alloc()));
        packet.reset(allocated(av_packet_alloc()));
        if (video) {
            frame->width = width;
            frame->height = height;
            frame->format = codec->pix_fmt;
            frame->color_range = codec->color_range;
            frame->colorspace = codec->colorspace;
            frame->color_primaries = codec->color_primaries;
            frame->color_trc = codec->color_trc;
        } else {
            if (codec->frame_size <= 0 || !(encoder->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME))
                throw runtime_error("AAC encoder lacks partial final block support");
            frame->format = codec->sample_fmt;
            frame->sample_rate = rate;
            frame->nb_samples = codec->frame_size;
            check(av_channel_layout_copy(&frame->ch_layout, &codec->ch_layout), "Set stereo AAC layout");
        }
        check(av_frame_get_buffer(frame.get(), 0), "Allocate movie frame");
    }
    void send(AVFormatContext& movie, AVFrame* data) {
        check(avcodec_send_frame(codec.get(), data), "Submit movie frame");
        for (;;) {
            const int status = avcodec_receive_packet(codec.get(), packet.get());
            if ((status == AVERROR(EAGAIN) && data) || (status == AVERROR_EOF && !data))
                return;
            check(status, "Encode movie packet");
            if (codec->codec_type == AVMEDIA_TYPE_VIDEO && packet->duration <= 0)
                packet->duration = 1;
            av_packet_rescale_ts(packet.get(), codec->time_base, stream->time_base);
            packet->stream_index = stream->index;
            check(av_interleaved_write_frame(&movie, packet.get()), "Mux MP4 packet");
            check(movie.pb->error, "Write MP4 data");
        }
    }
};
} // namespace

struct MovieWriter::Impl {
    int width, height, fps;
    detail::MovieAudioClock movieClock;
    linux_files::AtomicFile file;
    FileIO io;
    Mixer mixer;
    Container movie{nullptr, avformat_free_context};
    Encoder video, audio;
    std::vector<int16_t> pcm;
    Frame frames = 0, submitted = 0;
    int filled = 0;
    bool closed = false;

    Impl(const std::string& path, int w, int h, int speed, const std::vector<AudioClip>& clips,
         std::optional<double> end)
        : width(w), height(h), fps(speed), movieClock(speed, end), file(moviePath(path, w, h, speed)),
          io(file.fd(), true), mixer(clips, detail::AudioTimeline(end)) {
        AVFormatContext* output = nullptr;
        const int status = avformat_alloc_output_context2(&output, nullptr, "mp4", nullptr);
        movie.reset(output);
        check(status, "Create MP4 container");
        movie->pb = io.context;
        movie->flags |= AVFMT_FLAG_CUSTOM_IO;
        // Both video frames and audio samples have exact boundaries on
        // this movie timeline. Preserve negative AAC priming PTS for edits.
        movie->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
        check(av_opt_set_int(movie->priv_data, "movie_timescale", std::lcm(rate, fps), 0),
              "Set MP4 timeline");
        check(av_opt_set_int(movie->priv_data, "use_editlist", 1, 0), "Set AAC priming edits");
        video.open(*movie, width, height, fps, true);
        if (!clips.empty())
            audio.open(*movie, width, height, fps, false);
        check(avformat_write_header(movie.get(), nullptr), "Write MP4 header");
    }
    void audioBlock() {
        audio.frame->pts = submitted;
        audio.frame->nb_samples = filled;
        audio.send(*movie, audio.frame.get());
        submitted += filled;
        filled = 0;
    }
    void append(const uint8_t* rgba) {
        check(av_frame_make_writable(video.frame.get()), "Prepare video frame");
        yuv420(rgba, *video.frame);
        video.frame->pts = frames;
        video.send(*movie, video.frame.get());
        if (audio.codec) {
            const Frame first = movieClock.boundary(frames), last = movieClock.boundary(frames + 1);
            pcm.resize(std::size_t(2 * (last - first)));
            mixer.render(first, last, pcm.data());
            // AAC block boundaries are independent of the video clock.
            for (int i = 0; i < last - first; ++i) {
                if (!filled)
                    check(av_frame_make_writable(audio.frame.get()), "Prepare AAC block");
                for (int ch = 0; ch < 2; ++ch)
                    reinterpret_cast<float*>(audio.frame->data[ch])[filled] = pcm[2 * i + ch] / 32768.f;
                if (++filled == audio.codec->frame_size)
                    audioBlock();
            }
        }
        ++frames;
    }
    void finish(bool replace) {
        if (closed || !frames)
            throw runtime_error("Cannot finalize closed or empty movie");
        closed = true;
        video.send(*movie, nullptr);
        if (audio.codec) {
            if (filled)
                audioBlock();
            audio.send(*movie, nullptr);
        }
        check(av_write_trailer(movie.get()), "Finalize MP4");
        avio_flush(io.context);
        check(io.context->error, "Flush MP4 output");
        movie.reset();
        file.finish(replace);
    }
};
MovieWriter::MovieWriter(const std::string& path, int width, int height, int fps,
                         const std::vector<AudioClip>& clips, std::optional<double> timelineEnd)
    : impl(std::make_unique<Impl>(path, width, height, fps, clips, timelineEnd)) {
}
MovieWriter::~MovieWriter() = default;
int64_t MovieWriter::audioFrames() const noexcept {
    return impl->submitted + impl->filled;
}
void MovieWriter::add(const std::vector<uint8_t>& rgba) {
    if (impl->closed)
        throw runtime_error("Movie already closed");
    if (rgba.size() != std::size_t(impl->width) * impl->height * 4)
        throw runtime_error("Expected tightly packed RGBA8 frame");
    try {
        impl->append(rgba.data());
    } catch (...) {
        // The video packet may already be in the muxer if mixing failed.
        impl->closed = true;
        throw;
    }
}
void MovieWriter::finish(bool replace) {
    impl->finish(replace);
}
} // namespace meridian
