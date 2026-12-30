// Local non-musical pulse fixtures. SDL's dummy backend exercises queueing
// without opening a real device. Readback uses the libav APIs independently.
#include "engine/media.hpp"
#include "engine/files.hpp"
#include <SDL.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace meridian;
constexpr int width = 320, height = 180;
int checks = 0;
void expect(bool good, const char* why) {
    if (!good)
        throw std::runtime_error(why);
    ++checks;
}
void ok(int result, const char* what) {
    if (result < 0) {
        char message[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(result, message, sizeof message);
        throw std::runtime_error(std::string(what) + " (" + message + ")");
    }
}
void reject(auto action, const char* why) {
    try {
        action();
    } catch (const std::runtime_error&) {
        ++checks;
        return;
    }
    throw std::runtime_error(why);
}
struct Scratch {
    fs::path root;
    Scratch() {
        auto name = (fs::current_path() / "media-XXXXXX").string();
        if (!::mkdtemp(name.data()))
            throw std::runtime_error("Cannot create test directory");
        root = name;
    }
    ~Scratch() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};
std::vector<uint8_t> wave() {
    // Four seconds of mono 24 kHz PCM, with 4 ms pulses at 0.25 and 3.25.
    constexpr int hz = 24000, n = 4 * hz;
    std::vector<uint8_t> bytes;
    auto put = [&](unsigned v, int count) {
        for (int i = 0; i < count; ++i)
            bytes.push_back(uint8_t(v >> (8 * i)));
    };
    auto tag = [&](std::string_view s) { bytes.insert(bytes.end(), s.begin(), s.end()); };
    tag("RIFF");
    put(36 + n * 2, 4);
    tag("WAVEfmt ");
    put(16, 4);
    put(1, 2);
    put(1, 2);
    put(hz, 4);
    put(hz * 2, 4);
    put(2, 2);
    put(16, 2);
    tag("data");
    put(n * 2, 4);
    for (int i = 0; i < n; ++i) {
        const int j = i % (3 * hz);
        put(j >= hz / 4 && j < hz / 4 + 96 ? 12000 : 0, 2);
    }
    return bytes;
}
std::vector<uint8_t> image(int index = 0) {
    std::vector<uint8_t> bytes(width * height * 4);
    for (int i = 0; i < width * height; ++i) {
        const bool top = i < width * height / 2;
        bytes[i * 4] = top ? 230 : 10;
        bytes[i * 4 + 1] = uint8_t(index * 6);
        bytes[i * 4 + 2] = top ? 10 : 230;
        bytes[i * 4 + 3] = 255;
    }
    return bytes;
}

struct Session {
    AVFormatContext* file{};
    AVCodecContext* codec{};
    AVPacket* packet = av_packet_alloc();
    AVFrame* block = av_frame_alloc();
    bool writing = false;
    ~Session() {
        av_frame_free(&block);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
        if (writing && file) {
            if (file->pb)
                avio_closep(&file->pb);
            avformat_free_context(file);
        } else {
            avformat_close_input(&file);
        }
    }
    void prepare(const AVCodec* implementation) {
        expect(implementation && block && packet, "FFmpeg fixture codec or memory unavailable");
        codec = avcodec_alloc_context3(implementation);
        expect(codec, "Allocate test codec");
        codec->thread_count = 1;
    }
    void read(const fs::path& path) {
        ok(avformat_open_input(&file, path.c_str(), nullptr, nullptr), "Open exported movie");
        ok(avformat_find_stream_info(file, nullptr), "Inspect exported movie");
    }
    void decode(AVStream* stream, auto visit) {
        const auto* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        prepare(decoder);
        ok(avcodec_parameters_to_context(codec, stream->codecpar), "Set decoder parameters");
        codec->pkt_timebase = stream->time_base;
        ok(avcodec_open2(codec, decoder, nullptr), "Start readback decoder");
        auto send = [&](AVPacket* input) {
            ok(avcodec_send_packet(codec, input), "Submit readback packet");
            for (;;) {
                const int status = avcodec_receive_frame(codec, block);
                if ((input && status == AVERROR(EAGAIN)) || (!input && status == AVERROR_EOF))
                    break;
                ok(status, "Decode readback frame");
                visit(*block);
            }
        };
        for (;;) {
            const int result = av_read_frame(file, packet);
            if (result == AVERROR_EOF)
                break;
            ok(result, "Read MP4 packet");
            if (packet->stream_index == stream->index)
                send(packet);
            av_packet_unref(packet);
        }
        send(nullptr);
    }
};

// Author whole compressed blocks to avoid relying on any external files,
// command-line programs or codec-specific partial-block treatment.
double compressed(const fs::path& path, const char* name, AVSampleFormat format) {
    Session s;
    s.writing = true;
    ok(avformat_alloc_output_context2(&s.file, nullptr, nullptr, path.c_str()), "Select fixture container");
    auto* stream = avformat_new_stream(s.file, nullptr);
    expect(stream, "Create fixture audio track");
    const auto* encoder = avcodec_find_encoder_by_name(name);
    s.prepare(encoder);
    auto& codec = *s.codec;
    constexpr int hz = 44100;
    codec.sample_fmt = format;
    codec.sample_rate = hz;
    codec.time_base = {1, hz};
    codec.bit_rate = 128000;
    av_channel_layout_default(&codec.ch_layout, 1);
    if (s.file->oformat->flags & AVFMT_GLOBALHEADER)
        codec.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    ok(avcodec_open2(&codec, encoder, nullptr), "Open fixture encoder");
    stream->time_base = codec.time_base;
    ok(avcodec_parameters_from_context(stream->codecpar, &codec), "Set fixture stream parameters");
    ok(avio_open(&s.file->pb, path.c_str(), AVIO_FLAG_WRITE), "Open local fixture");
    ok(avformat_write_header(s.file, nullptr), "Write fixture header");
    auto& block = *s.block;
    block.format = format;
    block.sample_rate = hz;
    block.nb_samples = codec.frame_size;
    expect(block.nb_samples > 0, "Unexpected variable fixture block size");
    av_channel_layout_default(&block.ch_layout, 1);
    ok(av_frame_get_buffer(&block, 0), "Allocate test audio");
    auto send = [&](AVFrame* input) {
        ok(avcodec_send_frame(&codec, input), "Submit fixture audio");
        for (;;) {
            const int status = avcodec_receive_packet(&codec, s.packet);
            if ((input && status == AVERROR(EAGAIN)) || (!input && status == AVERROR_EOF))
                break;
            ok(status, "Encode fixture audio");
            s.packet->stream_index = stream->index;
            av_packet_rescale_ts(s.packet, codec.time_base, stream->time_base);
            ok(av_interleaved_write_frame(s.file, s.packet), "Write fixture packet");
        }
    };
    int i = 0;
    for (; i < hz; i += block.nb_samples) {
        ok(av_frame_make_writable(&block), "Prepare fixture audio");
        block.pts = i;
        for (int j = 0; j < block.nb_samples; ++j) {
            const bool pulse = i + j >= hz / 4 && i + j < hz / 4 + 176;
            if (format == AV_SAMPLE_FMT_FLTP)
                reinterpret_cast<float*>(block.data[0])[j] = pulse ? .375f : 0.f;
            else
                reinterpret_cast<int16_t*>(block.data[0])[j] = pulse ? 12288 : 0;
        }
        send(&block);
    }
    send(nullptr);
    ok(av_write_trailer(s.file), "Finalize fixture audio");
    ok(avio_closep(&s.file->pb), "Close fixture audio");
    return double(i) / hz;
}

void videoCheck(const fs::path& path, int fps, int frames, bool audio) {
    Session s;
    s.read(path);
    expect(s.file->nb_streams == (audio ? 2u : 1u), "Unexpected MP4 track count");
    auto* stream = s.file->streams[0];
    const auto& v = *stream->codecpar;
    expect(v.codec_id == AV_CODEC_ID_H264 && v.width == width && v.height == height,
           "H.264 format and dimensions");
    expect(v.color_space == AVCOL_SPC_BT709 && v.color_range == AVCOL_RANGE_MPEG &&
               v.color_primaries == AVCOL_PRI_BT709 && v.color_trc == AVCOL_TRC_BT709,
           "Limited-range BT.709 metadata");
    expect(stream->start_time == 0 &&
               av_compare_ts(stream->duration, stream->time_base, frames, {1, fps}) == 0,
           "Video time extent");
    int n = 0;
    s.decode(stream, [&](const AVFrame& frame) {
        expect(av_compare_ts(frame.pts, stream->time_base, n, {1, fps}) == 0, "Video frame PTS");
        expect(frame.format == AV_PIX_FMT_YUV420P && frame.pict_type != AV_PICTURE_TYPE_B,
               "Progressive 4:2:0 without B frames");
        if (!n) {
            const auto at = [&](int plane, int row) {
                return frame.data[plane][row * frame.linesize[plane] + 20];
            };
            expect(at(2, 15) > 185 && at(1, 15) < 130 && at(1, 70) > 185 && at(2, 70) < 130,
                   "Reversed image or chroma planes");
            expect(std::abs(at(0, 30) - 59) <= 6 && std::abs(at(0, 140) - 32) <= 6, "BT.709 luma levels");
        }
        ++n;
    });
    expect(n == frames, "Decoded frame count");
}
std::vector<float> audioCheck(const fs::path& path, int samples) {
    Session s;
    s.read(path);
    expect(s.file->nb_streams == 2, "Missing AAC stream");
    AVStream* stream = s.file->streams[1];
    const auto& a = *stream->codecpar;
    expect(a.codec_id == AV_CODEC_ID_AAC && a.sample_rate == 48000 && a.ch_layout.nb_channels == 2,
           "48 kHz stereo AAC");
    expect(stream->start_time == 0 &&
               av_compare_ts(stream->duration, stream->time_base, samples, {1, 48000}) == 0,
           "AAC edit list must expose exactly the authored sample clock");
    std::vector<float> pcm;
    s.decode(stream, [&](const AVFrame& frame) {
        expect(frame.format == AV_SAMPLE_FMT_FLTP && frame.ch_layout.nb_channels == 2, "AAC readback layout");
        const auto* left = reinterpret_cast<const float*>(frame.data[0]);
        const auto* right = reinterpret_cast<const float*>(frame.data[1]);
        for (int j = 0; j < frame.nb_samples; ++j)
            pcm.push_back(std::abs(left[j] + right[j]) * .5f);
    });
    expect(pcm.size() >= std::size_t(samples) && pcm.size() < std::size_t(samples) + 1024,
           "Unexpected AAC final block padding");
    return pcm;
}
float pulse(const std::vector<float>& pcm, int ms, int tolerance = 6) {
    const int start = 48 * (ms - 40), end = 48 * (ms + 40);
    const auto peak = std::max_element(pcm.begin() + start, pcm.begin() + end);
    const double position = double(peak - pcm.begin()) / 48;
    std::cout << "Pulse at " << position << " ms, amplitude " << *peak << '\n';
    expect(*peak > .03f && std::abs(position - ms) <= tolerance, "Missing or mistimed pulse");
    return *peak;
}

void movies(Media& media, const fs::path& dir, const std::string& source, const std::string& broken) {
    const auto file = dir / "frames λ ' $ ;.mp4";
    const auto path = file.native();
    const std::vector<AudioClip> clips{{source, .10f, .10f, .30f, .35f}, {source, .45f, 3.15f, .20f, .35f},
                                       {source, .60f, .10f, .30f, .35f}, {source, .60f, .10f, .30f, .35f},
                                       {source, .25f, .10f, .30f, 0},    {source, .90f, 3.99f, .10f, 1}};
    reject([&] { MovieWriter w(path, 319, height, 29, clips); }, "Odd width accepted");
    reject([&] { MovieWriter w(path, width, height, 241, {}); }, "Excessive frame rate accepted");
    reject([&] { MovieWriter w(path + ".other", width, height, 29, {}); }, "Non-MP4 destination accepted");
    reject([&] { MovieWriter w(path, width, height, 29, {{source, 0, 0, 1, -.5f}}); },
           "Negative gain accepted");
    {
        MovieWriter writer(path, width, height, 29, clips);
        reject([&] { writer.finish(false); }, "Empty movie finalized");
        reject([&] { writer.add({1, 2, 3}); }, "Invalid frame length accepted");
        for (int n = 0; n < 29; ++n)
            writer.add(image(n));
        expect(!fs::exists(file), "Unfinished output exposed");
        writer.finish(false);
        reject([&] { writer.finish(); }, "Second finish accepted");
        reject([&] { writer.add(image()); }, "Frame accepted after finish");
    }
    videoCheck(file, 29, 29, true);
    auto pcm = audioCheck(file, 48000);
    const auto a = pulse(pcm, 252), b = pulse(pcm, 552), c = pulse(pcm, 752);
    expect(b > a * .6f && b < a * 1.5f && c > a * 1.4f && c < a * 2.7f, "Seek and overlap gains");
    for (int ms : {90, 405, 885, 965}) {
        const auto start = pcm.begin() + 48 * (ms - 20);
        expect(*std::max_element(start, start + 48 * 40) < .006f,
               "Expected silence including muted and short clips");
    }
    media.verifyAudio(path);
    const auto original = readBytes(path, 4u << 20);
    {
        MovieWriter abandoned(path, width, height, 30, {});
        abandoned.add(image());
    }
    expect(readBytes(path, 4u << 20) == original, "Abandoning an export changed the destination");
    {
        MovieWriter collision(path, width, height, 30, {});
        collision.add(image());
        reject([&] { collision.finish(false); }, "No-replace export overwrote a destination");
    }
    expect(readBytes(path, 4u << 20) == original, "No-replace failure changed the destination");
    {
        MovieWriter failed(path, width, height, 29, {{broken}});
        reject([&] { failed.add(image()); }, "Truncated clip encoded");
        reject([&] { failed.finish(); }, "Failed export published a partial movie");
    }
    expect(readBytes(path, 4u << 20) == original, "Decode failure changed the destination");
    // 3 frames at 29 fps end at sample floor(144000/29) = 4965.
    // 1 frame at 240 fps ends before even the first full AAC block.
    for (auto [fps, frames, samples] : {std::array{29, 3, 4965}, std::array{240, 1, 200}}) {
        MovieWriter shortMovie(path, width, height, fps, clips);
        for (int i = 0; i < frames; ++i)
            shortMovie.add(image(i));
        shortMovie.finish(true);
        videoCheck(file, fps, frames, true);
        (void)audioCheck(file, samples);
    }
    const auto parent = dir / "folder", moved = dir / "renamed";
    fs::create_directory(parent);
    {
        MovieWriter pinned((parent / "silent.MP4").native(), width, height, 24, {});
        fs::rename(parent, moved);
        fs::create_directory(parent);
        pinned.add(image());
        reject([&] { pinned.finish(false); }, "Publication after destination directory replacement");
    }
    expect(fs::is_empty(parent) && fs::is_empty(moved), "Renamed directory retained movie output");
    {
        MovieWriter silent((moved / "silent.MP4").native(), width, height, 24, {});
        silent.add(image());
        silent.finish(false);
    }
    videoCheck(moved / "silent.MP4", 24, 1, false);
    reject([&] { media.verifyAudio((moved / "silent.MP4").native()); }, "Video-only file accepted as audio");
}

void flacLength(Media& media, const fs::path& path) {
    auto bytes = readBytes(path.native(), 4u << 20);
    expect(bytes.size() > 42 && std::string_view(reinterpret_cast<const char*>(bytes.data()), 4) == "fLaC" &&
               !(bytes[4] & 127) && bytes[5] == 0 && bytes[6] == 0 && bytes[7] == 34,
           "Expected a native FLAC with STREAMINFO first");
    Session s;
    s.read(path);
    int frames = 0;
    std::vector<uint8_t> last;
    for (;;) {
        const int result = av_read_frame(s.file, s.packet);
        if (result == AVERROR_EOF)
            break;
        ok(result, "Read complete FLAC packet");
        if (s.packet->size > 0) {
            ++frames;
            last.assign(s.packet->data, s.packet->data + s.packet->size);
        }
        av_packet_unref(s.packet);
    }
    expect(frames >= 2 && last.size() < bytes.size() &&
               std::equal(last.rbegin(), last.rend(), bytes.rbegin()),
           "FLAC fixture must end exactly at the final frame");
    const auto dir = path.parent_path();
    const auto truncated = dir / "complete-prefix.flac";
    publish(truncated, bytes.data(), bytes.size() - last.size());
    reject([&] { media.verifyAudio(truncated.native()); }, "FLAC missing its final complete frame accepted");
    // The decoded 44.1 kHz sample count must match exactly before resampling.
    bytes[25] ^= 1;
    const auto wrong = dir / "one-sample-error.flac";
    publish(wrong, bytes.data(), bytes.size());
    reject([&] { media.verifyAudio(wrong.native()); }, "Incorrect FLAC sample count accepted");
    bytes[21] &= 0xf0;
    std::fill(bytes.begin() + 22, bytes.begin() + 26, 0);
    const auto uncounted = dir / "unknown-count.flac";
    publish(uncounted, bytes.data(), bytes.size());
    media.verifyAudio(uncounted.native());
}

void otherCodecs(Media& media, const fs::path& dir) {
    std::vector<AudioClip> clips;
    struct Format {
        const char* name;
        const char* encoder;
        AVSampleFormat type;
    };
    for (const auto& f : {Format{"raw.flac", "flac", AV_SAMPLE_FMT_S16},
                          Format{"voice.mp3", "libmp3lame", AV_SAMPLE_FMT_S16P},
                          Format{"pulse.m4a", "aac", AV_SAMPLE_FMT_FLTP}}) {
        const auto file = dir / f.name;
        const double authored = compressed(file, f.encoder, f.type);
        media.verifyAudio(file.native());
        expect(std::abs(media.duration(file.native()) - authored) < .075, "Compressed duration");
        if (hasExtension(file, ".flac"))
            flacLength(media, file);
        clips.push_back({file.native(), float(clips.size()) * .3f, 0, .35f, .55f});
    }
    const auto file = dir / "imports.mp4";
    MovieWriter writer(file.native(), width, height, 24, clips);
    for (int i = 0; i < 24; ++i)
        writer.add(image(i));
    writer.finish(false);
    const auto pcm = audioCheck(file, 48000);
    for (int ms : {252, 552, 852})
        pulse(pcm, ms, 35);
}

void run(const fs::path& root) {
    const auto path = (root / "mono λ ' $ ;.wav").native();
    const auto broken = (root / "inner.wav").native();
    auto bytes = wave();
    publish(path, bytes.data(), bytes.size());
    publish(root / "outer.wav", bytes.data(), bytes.size() - 4);
    bytes[43] = 0x7f; // The outer RIFF extent still matches, the data chunk does not.
    publish(broken, bytes.data(), bytes.size());
    const std::string playlist = "ffconcat version 1.0\nfile 'inner.wav'\n";
    publish(root / "playlist.wav", playlist.data(), playlist.size());
    publish(root / "empty.wav", nullptr, 0);
    expect(::mkfifo((root / "pipe.wav").c_str(), 0600) == 0, "Create FIFO fixture");
    expect(SDL_setenv("SDL_AUDIODRIVER", "dummy", 1) == 0, "Select dummy audio device");
    {
        Media media;
        expect(std::abs(media.duration(path) - 4) < .001, "WAV duration");
        media.verifyAudio(path);
        for (const char* bad :
             {"outer.wav", "inner.wav", "empty.wav", "playlist.wav", "missing.wav", "pipe.wav"})
            reject([&] { media.verifyAudio((root / bad).native()); }, "Invalid audio accepted");
        reject([&] { media.verifyAudio("https://example.invalid/source.wav"); }, "Remote media URL accepted");
        reject([&] { media.play({{path}}, std::numeric_limits<float>::infinity()); },
               "Invalid start time accepted");
        media.play({}, 0);
        media.play({{path, 0, 0, .2f, 0}}, 1);
        movies(media, root, path, broken);
        otherCodecs(media, root);
        expect(SDL_WasInit(SDL_INIT_AUDIO) == 0,
               "Headless export or verification initialized an audio device");
        reject([&] { media.play({{broken}}, 0); }, "Playback startup failure was not reported");
        media.play({{path, 0, .5f, .25f, 0}}, .05f);
        expect(SDL_GetCurrentAudioDriver() && std::string_view(SDL_GetCurrentAudioDriver()) == "dummy",
               "Expected dummy audio driver");
        media.play({{path, 0, 3.15f, .25f, 0}}, .02f);
        media.stop();
        media.stop();
    }
    expect(SDL_WasInit(SDL_INIT_AUDIO) == 0, "Playback retained its SDL audio reference");
    for (const auto& entry : fs::recursive_directory_iterator(root))
        expect(entry.path().extension() != ".part", "Uncommitted MP4 temporary survived destruction");
}
} // namespace

int main() {
    try {
        Scratch scratch;
        run(scratch.root);
        std::cout << checks << " Linux media checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Linux media failed after " << checks << " checks. " << e.what() << '\n';
        return 1;
    }
}
