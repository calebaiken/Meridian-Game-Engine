// Windows-only. All containers originate in this test. No external media, codecs
// outside Media Foundation, command interpreters or playback devices are needed.
#include "engine/aac_preroll.hpp"
#include "engine/media.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<std::uint8_t>;
using I = std::int64_t;
using U = std::uint32_t;
using meridian::detail::trimAacPreroll;
constexpr U rate = 48000, packet = 1024;
constexpr int early = 16, later = 23808, width = 256;
unsigned checks;

void require(bool ok, std::string_view label) {
    ++checks;
    if (!ok)
        throw std::runtime_error(std::string(label));
}
void hr(HRESULT value) {
    if (FAILED(value))
        throw std::runtime_error("Media Foundation readback failed " + std::to_string(value));
}
std::string utf8(const fs::path& p) {
    const auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
Bytes load(const fs::path& file) {
    const auto size = fs::file_size(file);
    require(size < 8 * 1024 * 1024, "Unexpected test movie size");
    Bytes data(static_cast<std::size_t>(size));
    std::ifstream in(file, std::ios::binary);
    in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()));
    require(bool(in), "Cannot read test movie");
    return data;
}
void store(const fs::path& file, const Bytes& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    out.close();
    require(bool(out), "Cannot write temporary test movie");
}

// Parse box boundaries independently. Never scan the compressed payload for names.
struct Box {
    std::size_t pos{}, data{}, end{};
};
U read32(const Bytes& b, std::size_t p) {
    require(p <= b.size() && b.size() - p >= 4, "Short metadata field");
    return U(b[p]) << 24 | U(b[p + 1]) << 16 | U(b[p + 2]) << 8 | U(b[p + 3]);
}
void put(Bytes& b, std::size_t pos, U value) {
    for (unsigned i = 0; i < 4; ++i)
        b.at(pos + i) = std::uint8_t(value >> (24 - 8 * i));
}
bool named(const Bytes& b, Box box, const char* name) {
    return std::memcmp(b.data() + box.pos + 4, name, 4) == 0;
}
std::vector<Box> parts(const Bytes& b, Box parent) {
    std::vector<Box> children;
    for (auto p = parent.data; p < parent.end;) {
        require(parent.end - p >= 8, "Truncated box header");
        std::uint64_t count = read32(b, p);
        const auto header = count == 1 ? 16u : 8u;
        if (count == 1)
            count = std::uint64_t(read32(b, p + 8)) << 32 | read32(b, p + 12);
        require(count >= header && count <= parent.end - p, "Inconsistent box extent");
        children.push_back({p, p + header, p + std::size_t(count)});
        p += std::size_t(count);
    }
    return children;
}
Box one(const Bytes& b, Box parent, const char* name, bool required = true) {
    Box found;
    for (auto v : parts(b, parent)) {
        if (named(b, v, name)) {
            require(!found.end, "Repeated child box");
            found = v;
        }
    }
    if (required)
        require(found.end != 0, std::string("Missing ") + name);
    return found;
}
struct Layout {
    Box moov, mdat, mvhd, sound, audioHeader, videoHeader, mediaHeader, stsd, stsz, stts, ctts, edit, stco;
    Box mdia, minf, table, description, mapping;
};
Layout layout(const Bytes& b) {
    const Box root{0, 0, b.size()};
    Layout m{};
    m.moov = one(b, root, "moov");
    m.mdat = one(b, root, "mdat");
    require(m.mdat.end <= m.moov.pos && m.moov.end == b.size(), "Expected terminal movie metadata");
    m.mvhd = one(b, m.moov, "mvhd");
    for (auto track : parts(b, m.moov)) {
        if (!named(b, track, "trak"))
            continue;
        const auto media = one(b, track, "mdia");
        const auto kind = read32(b, one(b, media, "hdlr").data + 8);
        if (kind == 0x76696465) { // vide
            require(!m.videoHeader.end && !one(b, track, "edts", false).end, "Unexpected video edit");
            m.videoHeader = one(b, track, "tkhd");
        } else {
            require(kind == 0x736f756e && !m.sound.end, "Expected one sound track");
            m.sound = track;
            m.audioHeader = one(b, track, "tkhd");
            m.mediaHeader = one(b, media, "mdhd");
            m.edit = one(b, track, "edts", false);
            m.mdia = media;
            m.minf = one(b, media, "minf");
            const auto table = one(b, m.minf, "stbl");
            m.table = table;
            m.description = one(b, table, "sgpd", false);
            m.mapping = one(b, table, "sbgp", false);
            m.stsd = one(b, table, "stsd");
            m.stsz = one(b, table, "stsz");
            m.stts = one(b, table, "stts");
            m.ctts = one(b, table, "ctts", false);
            m.stco = one(b, table, "stco", false);
        }
    }
    require(m.sound.end && m.videoHeader.end, "Expected audio and video tracks");
    return m;
}
void verify(const Bytes& b, U pairs) {
    const auto m = layout(b);
    require(m.edit.end && m.edit.end - m.edit.pos == 36, "Missing single-entry audio edit");
    const auto list = one(b, m.edit, "elst");
    const auto p = list.data;
    require(list.end - p == 20 && read32(b, p) == 0 && read32(b, p + 4) == 1, "Edit list version or count");
    require(read32(b, p + 8) == pairs && read32(b, p + 12) == packet && read32(b, p + 16) == 0x10000,
            "Audio edit must skip 1024 and play the requested duration at rate one");
    require(read32(b, m.mvhd.data + 12) == rate && read32(b, m.mediaHeader.data + 12) == rate,
            "Both clocks must use stereo sample pairs");
    const U video = read32(b, m.videoHeader.data + 20);
    require(read32(b, m.audioHeader.data + 20) == pairs &&
                read32(b, m.mvhd.data + 16) == std::max(pairs, video),
            "Track and movie presentation durations");
    const U packets = 1 + (pairs + packet - 1) / packet;
    require(read32(b, m.stsz.data + 8) == packets, "Incorrect packet count");
    // Roll distance is signed int16. Read both bytes so an unsigned +1
    // or a little-endian misread of the surrounding fields cannot pass.
    const auto desc = m.description, map = m.mapping;
    require(desc.end - desc.pos == 26 && map.end - map.pos == 28 && desc.end == map.pos &&
                map.end == m.table.end,
            "Expected a single terminal pair of roll boxes");
    require(read32(b, desc.data) == 0x01000000 && read32(b, desc.data + 4) == 0x726f6c6c &&
                read32(b, desc.data + 8) == 2 && read32(b, desc.data + 12) == 1 &&
                b.at(desc.data + 16) == 0xff && b.at(desc.data + 17) == 0xff,
            "Expected one version-one roll description with signed distance minus one");
    require(read32(b, map.data) == 0 && read32(b, map.data + 4) == 0x726f6c6c &&
                read32(b, map.data + 8) == 1 && read32(b, map.data + 12) == packets &&
                read32(b, map.data + 16) == 1,
            "All coded packets must use the same roll description");
    const auto table = m.stts.data;
    U total = 0;
    for (U i = 0; i < read32(b, table + 4); ++i) {
        require(read32(b, table + 12 + 8 * i) == packet, "Unexpected AAC packet duration");
        total += read32(b, table + 8 + 8 * i);
    }
    require(total == packets && read32(b, m.mediaHeader.data + 16) == total * packet,
            "Decoded media extent must retain preroll and final packet padding");
}

void dropGroup(Bytes& b, const Layout& m, Box group) {
    require(group.end > group.pos && group.pos >= m.table.data && group.end <= m.table.end,
            "Missing roll group to remove");
    for (auto parent : {m.table, m.minf, m.mdia, m.sound, m.moov})
        put(b, parent.pos, read32(b, parent.pos) - U(group.end - group.pos));
    b.erase(b.begin() + std::ptrdiff_t(group.pos), b.begin() + std::ptrdiff_t(group.end));
}

// Recover an unedited, owned test fixture with genuine sample tables and data.
// Both observed pre-edit duration variants describe the same packet sequence.
Bytes unedited(Bytes b, U shorten, bool keepRoll = false) {
    const auto m = layout(b);
    const U size = U(m.edit.end - m.edit.pos);
    require(size == 36, "Expected a removable audio edit");
    const U duration = read32(b, m.stsz.data + 8) * packet - shorten;
    put(b, m.mvhd.data + 16, std::max(duration, read32(b, m.videoHeader.data + 20)));
    put(b, m.audioHeader.data + 20, duration);
    put(b, m.mediaHeader.data + 16, duration);
    if (!keepRoll) {
        // Work from the end toward the front so earlier offsets remain valid.
        require(m.mapping.pos == m.description.end && m.edit.end <= m.mdia.pos, "Unexpected group order");
        dropGroup(b, m, m.mapping);
        dropGroup(b, m, m.description);
    }
    put(b, m.moov.pos, read32(b, m.moov.pos) - size);
    put(b, m.sound.pos, read32(b, m.sound.pos) - size);
    b.erase(b.begin() + std::ptrdiff_t(m.edit.pos), b.begin() + std::ptrdiff_t(m.edit.end));
    return b;
}
void rejected(const fs::path& scratch, const Bytes& input, I pairs, std::string_view why) {
    store(scratch, input);
    bool failed = false;
    try {
        trimAacPreroll(scratch, pairs);
    } catch (const std::runtime_error&) {
        failed = true;
    }
    require(failed, why);
    require(load(scratch) == input, "Layout rejection mutated the supplied temporary");
}
void metadata(const fs::path& scratch, const Bytes& finished, const Bytes& shortFilm) {
    for (U shortBy : {0u, 1u}) {
        const auto src = unedited(finished, shortBy);
        store(scratch, src);
        trimAacPreroll(scratch, rate);
        require(load(scratch) == finished, "Round trip changed media, offsets or unrelated metadata");
    }
    rejected(scratch, finished, rate, "Applied the edit twice");
    const auto grouped = unedited(finished, 0, true);
    rejected(scratch, grouped, rate, "Duplicate roll metadata accepted");
    const auto gm = layout(grouped);
    for (auto group : {gm.mapping, gm.description}) {
        auto single = grouped;
        dropGroup(single, gm, group);
        rejected(scratch, single, rate, "An isolated sample group was accepted");
    }
    const auto src = unedited(finished, 1);
    const auto m = layout(src);
    const auto count = read32(src, m.stsz.data + 8);
    rejected(scratch, src, 0, "Empty mix accepted");
    rejected(scratch, src, -1, "Negative duration accepted");
    rejected(scratch, src, std::numeric_limits<I>::max(), "Overflowing duration accepted");
    rejected(scratch, src, (count - 1) * packet + 1, "Missing final packet accepted");
    rejected(scratch, src, (count - 2) * packet, "Extra packet accepted");
    const auto mutate = [&](std::size_t offset, U replacement, std::string_view why) {
        auto copy = src;
        put(copy, offset, replacement);
        rejected(scratch, copy, rate, why);
    };
    mutate(8, 0x71742020, "Unrecognized major brand");
    mutate(m.moov.pos, 0xffffffffu, "Overlong parent");
    mutate(m.sound.pos, 4, "Short track header");
    mutate(m.mdat.pos, 0, "Unbounded media payload");
    mutate(m.mvhd.data, 0x01000000, "Non-native version");
    mutate(m.mvhd.data + 12, 1000, "Incompatible movie time base");
    mutate(m.mediaHeader.data + 12, 44100, "Incompatible audio time base");
    mutate(m.mediaHeader.data + 16, count * packet - 2, "Inconsistent media extent");
    mutate(m.stsd.data + 12, 0x61632d33, "Unexpected audio codec");
    mutate(m.stsd.data + 32, 0x00010010, "Mono sample description");
    mutate(m.stsd.data + 40, 44100u << 16, "Inconsistent sample rate");
    mutate(m.stts.data + 12, packet - 1, "Short packet accepted");
    mutate(m.stsz.data + 8, count - 1, "Inconsistent sample count");
    if (m.stco.end) {
        mutate(m.stco.data + 8, U(m.mdat.data - 1), "Chunk starts in mdat header");
        mutate(m.stco.data + 8, U(m.mdat.end), "Chunk starts after mdat");
    }
    if (m.ctts.end)
        mutate(m.ctts.data + 12, 1, "Nonzero composition offset accepted");
    for (std::size_t n : {std::size_t(4), m.mdat.data, m.moov.pos + 7, m.stts.data + 3, src.size() - 1}) {
        auto cut = src;
        cut.resize(n);
        rejected(scratch, cut, rate, "Truncated input accepted");
    }
    auto extra = src;
    extra.insert(extra.end(), {0, 0, 0, 8, 'f', 'r', 'e', 'e'});
    rejected(scratch, extra, rate, "Non-terminal movie box accepted");
    // Media Foundation reserves eight bytes at the front of the mdat payload.
    // Reuse only that reserved space so chunk offsets remain byte-for-byte identical.
    if (m.mdat.data - m.mdat.pos == 8 && read32(src, m.mdat.data) == 0 &&
        read32(src, m.mdat.data + 4) == 16) {
        auto extended = src, expected = finished;
        for (auto b : {&extended, &expected}) {
            put(*b, m.mdat.pos, 1);
            put(*b, m.mdat.pos + 8, 0);
            put(*b, m.mdat.pos + 12, U(m.mdat.end - m.mdat.pos));
        }
        store(scratch, extended);
        trimAacPreroll(scratch, rate);
        require(load(scratch) == expected, "Extended mdat changed media or offsets");
        put(extended, m.mdat.pos + 8, 1);
        rejected(scratch, extended, rate, "Declared 4 GiB outside short file");
        std::cout << "Extended mdat header verified using the reserved MF prefix\n";
    } else {
        std::cout << "No reserved prefix for a synthetic extended mdat header\n";
    }
    const auto twoPackets = unedited(shortFilm, 0);
    for (U n : {1u, 1023u, 1024u}) {
        store(scratch, twoPackets);
        trimAacPreroll(scratch, n);
        verify(load(scratch), n);
    }
    rejected(scratch, twoPackets, 1025, "Two packets cannot hold 1025 pairs after priming");
}

// Two isolated, nonmusical bipolar pulses. The entire early cue precedes the
// original 448-pair startup hole. The later cue distinguishes a shift from loss.
int cue(int index) {
    if (index < 0 || index >= width)
        return 0;
    const int triangle = 64 - std::abs(index % 128 - 64);
    return (index < 128 ? 240 : -240) * triangle;
}
void sound(const fs::path& path) {
    std::ofstream out(path, std::ios::binary);
    auto putLE = [&](auto value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
    out.write("RIFF", 4);
    putLE(U(36 + rate * 4));
    out.write("WAVEfmt ", 8);
    putLE(U{16});
    putLE(std::uint16_t{1});
    putLE(std::uint16_t{2});
    putLE(rate);
    putLE(rate * 4);
    putLE(std::uint16_t{4});
    putLE(std::uint16_t{16});
    out.write("data", 4);
    putLE(rate * 4);
    for (int i = 0; i < int(rate); ++i) {
        const auto sample = std::int16_t(cue(i - early) + cue(i - later));
        putLE(sample);
        putLE(sample);
    }
    out.close();
    require(bool(out), "Cannot write PCM source");
}

struct Decoded {
    std::vector<std::int16_t> left;
    std::vector<I> time;
};
Decoded decode(const fs::path& file, U pairs) {
    constexpr DWORD audio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    ComPtr<IMFSourceReader> reader;
    hr(MFCreateSourceReaderFromURL(file.c_str(), nullptr, &reader));
    hr(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE));
    hr(reader->SetStreamSelection(audio, TRUE));
    ComPtr<IMFMediaType> type;
    hr(MFCreateMediaType(&type));
    hr(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    hr(type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM));
    hr(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));
    hr(reader->SetCurrentMediaType(audio, nullptr, type.Get()));
    ComPtr<IMFMediaType> actual;
    hr(reader->GetCurrentMediaType(audio, &actual));
    UINT32 hz = 0, channels = 0, bits = 0;
    hr(actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &hz));
    hr(actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels));
    hr(actual->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits));
    require(hz == rate && channels == 2 && bits == 16, "Reader returned unexpected PCM format");
    Decoded decoded;
    decoded.left.reserve(pairs + 2 * packet);
    decoded.time.reserve(pairs + 2 * packet);
    bool done = false;
    for (int iteration = 0; !done && iteration < 256; ++iteration) {
        DWORD flags = 0;
        LONGLONG stamp = 0;
        ComPtr<IMFSample> sample;
        hr(reader->ReadSample(audio, 0, nullptr, &flags, &stamp, &sample));
        require(!(flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)),
                "PCM decode error or format change");
        done = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
        if (!sample)
            continue;
        ComPtr<IMFMediaBuffer> buffer;
        hr(sample->ConvertToContiguousBuffer(&buffer));
        DWORD size = 0;
        hr(buffer->GetCurrentLength(&size));
        require(size % 4 == 0 && decoded.left.size() + size / 4 <= pairs + 2 * packet,
                "Invalid PCM length or more than one extra preroll and one tail packet");
        BYTE* bytes = nullptr;
        hr(buffer->Lock(&bytes, nullptr, nullptr));
        const auto first = std::llround(double(stamp) * rate / 1e7);
        for (DWORD i = 0; i < size / 4; ++i) {
            std::int16_t left;
            std::memcpy(&left, bytes + 4 * i, sizeof(left));
            decoded.left.push_back(left);
            decoded.time.push_back(first + i);
        }
        hr(buffer->Unlock());
    }
    require(done && decoded.left.size() >= pairs, "Native reader lost the required number of stereo pairs");
    const auto extremes = std::minmax_element(decoded.left.begin(), decoded.left.end());
    require(*extremes.first < -3000 && *extremes.second > 3000, "Missing signed pulse samples");
    return decoded;
}
bool locate(const Decoded& d, int expected) {
    double energy = 0, best = 0;
    int found = -1;
    for (int i = 0; i < width; ++i)
        energy += double(cue(i)) * cue(i);
    // Search in raw output order, then convert that independent observation to
    // presentation time using the containing sample's own signed MF timestamp.
    for (int j = std::max(0, expected - 1100); j <= expected + 1100 && j + width <= int(d.left.size()); ++j) {
        double value = 0;
        for (int i = 0; i < width; ++i)
            value += double(cue(i)) * d.left[std::size_t(j + i)];
        if (value > best) {
            best = value;
            found = j;
        }
    }
    require(found >= 0 && best / energy > .45 && best / energy < 1.5, "Cannot identify signed cue");
    const I offset = d.time[std::size_t(found)] - expected;
    std::cout << " cue " << expected << " raw lag " << found - expected << " PTS lag " << offset << " gain "
              << best / energy << '\n';
    return std::abs(offset) <= 3;
}

void render(const fs::path& path, int fps, int frames, const std::vector<meridian::AudioClip>& clips) {
    constexpr int w = 320, h = 180;
    std::vector<std::uint8_t> rgba(w * h * 4, 255);
    meridian::MovieWriter movie(utf8(path), w, h, fps, clips);
    for (int i = 0; i < frames; ++i) {
        rgba[0] = std::uint8_t(i);
        movie.add(rgba);
    }
    require(movie.audioFrames() == (clips.empty() ? 0 : I(frames) * rate / fps),
            "Writer counted preroll or lost content");
    movie.finish(false);
}

// Measure the engine's returned signal without consulting MF timestamps.
// The stripped and edited files contain identical AAC packets. Only the edit
// should change where the pulse is presented, or where decoding stops.
using Stereo = std::vector<std::int16_t>;
void returnedCue(const Stereo& pcm, int expected) {
    double reference = 0;
    for (int i = 0; i < width; ++i)
        reference += double(cue(i)) * cue(i);
    for (int channel = 0; channel < 2; ++channel) {
        double best = 0, gain = 0;
        int found = -1;
        const int last = std::min(int(pcm.size() / 2) - width, expected + 1100);
        for (int n = std::max(0, expected - 1100); n <= last; ++n) {
            double dot = 0, power = 0;
            for (int i = 0; i < width; ++i) {
                const double sample = pcm[2 * std::size_t(n + i) + channel];
                dot += sample * cue(i);
                power += sample * sample;
            }
            const double score = power > 0 ? dot / std::sqrt(reference * power) : 0;
            if (score > best) {
                best = score;
                found = n;
                gain = dot / reference;
            }
        }
        std::cout << " channel " << channel << " expected " << expected << " found " << found
                  << " signed correlation " << best << " gain " << gain << '\n';
        require(best > .95 && gain > .8 && gain < 1.2, "Returned cue missing, distorted or inverted");
        require(std::abs(found - expected) <= 3, "Returned PCM cue is out of time");
    }
}

void reimport(meridian::Media& media, const fs::path& root, std::vector<fs::path>& owned, const Bytes& full,
              const Bytes& oneFrame) {
    auto path = [&](const std::string& name) {
        const auto file = root / name;
        owned.push_back(file);
        return file;
    };
    auto mix = [&](const fs::path& source, const std::string& name, U count, U trim = 0, U start = 0) {
        std::cout << "Reimport " << name << " pairs " << count << " trim " << trim << " start " << start
                  << '\n';
        meridian::AudioClip clip;
        clip.path = utf8(source);
        clip.trim = float(double(trim) / rate);
        clip.start = float(double(start) / rate);
        // Ask for the full output length, including intentional reads past
        // the source. A short clip must not hide a missing end-of-edit check.
        clip.duration = float(double(count) / rate);
        const auto dest = path(name + ".wav");
        require(media.mixWave(utf8(dest), {clip}, double(count) / rate) == count, "Returned pair count");
        const auto bytes = load(dest);
        const auto word = [&](std::size_t p) {
            U value;
            std::memcpy(&value, bytes.data() + p, sizeof(value));
            return value;
        };
        require(bytes.size() == 44 + 4 * count && std::memcmp(bytes.data(), "RIFF", 4) == 0 &&
                    word(4) == 36 + 4 * count && std::memcmp(bytes.data() + 8, "WAVEfmt ", 8) == 0 &&
                    word(16) == 16 && word(20) == 0x00020001 && word(24) == rate && word(28) == 4 * rate &&
                    word(32) == 0x00100004 && std::memcmp(bytes.data() + 36, "data", 4) == 0 &&
                    word(40) == 4 * count,
                "Unexpected stereo PCM16 layout or data length");
        Stereo pcm(2 * count);
        std::memcpy(pcm.data(), bytes.data() + 44, count * 4);
        return pcm;
    };
    auto silentFrom = [](const Stereo& pcm, U n) {
        require(2 * n <= pcm.size() &&
                    std::all_of(pcm.begin() + 2 * n, pcm.end(), [](auto sample) { return sample == 0; }),
                "Decoded PCM continued past the edited source");
    };
    const auto wav = root / "cue.wav";
    const auto clean = mix(wav, "pcm-control", rate);
    require(load(wav) == load(root / "pcm-control.wav"), "Unedited PCM changed during reimport");
    returnedCue(clean, early);
    returnedCue(clean, later);

    const auto raw = path("no-edit.mp4");
    store(raw, unedited(full, 0));
    const auto delayed = mix(raw, "no-edit", 48 * packet);
    returnedCue(delayed, early + int(packet));
    returnedCue(delayed, later + int(packet));
    const auto grouped = path("roll-without-edit.mp4");
    store(grouped, unedited(full, 0, true));
    const auto stillDelayed = mix(grouped, "roll-without-edit", 48 * packet);
    returnedCue(stillDelayed, early + int(packet));
    returnedCue(stillDelayed, later + int(packet));

    for (U n : {rate, 400u, 5120u, 4097u}) {
        const auto stem = std::to_string(n);
        const auto source = root / (stem + ".mp4");
        require(std::llround(double(media.duration(utf8(source))) * rate) == n,
                "Reported duration disagrees with the requested audio presentation");
        const auto pcm = mix(source, "return-" + stem, n + 2 * packet);
        returnedCue(pcm, early);
        if (n == rate)
            returnedCue(pcm, later);
        silentFrom(pcm, n);
    }

    // End exactly at the positive peak, not in codec padding or silence.
    // The same underlying AAC packet must be audible on both sides of the
    // boundary when the edit is longer, and only up to pair 79 otherwise.
    constexpr U stop = early + 64;
    const auto shortened = path("end-at-peak.mp4");
    store(shortened, unedited(oneFrame, 0));
    trimAacPreroll(shortened, stop);
    verify(load(shortened), stop);
    require(std::llround(double(media.duration(utf8(shortened))) * rate) == stop,
            "Audio duration inherited a longer video track");
    const auto longer = mix(root / "400.mp4", "uncut-peak", 400);
    const auto shorter = mix(shortened, "cut-peak", 400);
    for (int channel = 0; channel < 2; ++channel) {
        require(longer[2 * (stop - 1) + channel] > 9000 && longer[2 * stop + channel] > 9000 &&
                    shorter[2 * (stop - 1) + channel] > 9000,
                "Last audible sample was lost");
    }
    silentFrom(shorter, stop);
    // Put the last playable pair immediately before the 4096-pair mixer seam.
    const auto finalPair = mix(shortened, "last-pair", 4097, stop - 1, 4095);
    require(std::all_of(finalPair.begin(), finalPair.begin() + 8190, [](auto x) { return x == 0; }) &&
                finalPair[8190] > 9000 && finalPair[8191] > 9000,
            "Trim or delayed start lost last pair");
    silentFrom(finalPair, 4096);
    silentFrom(mix(shortened, "at-end", 256, stop), 0);
    silentFrom(mix(shortened, "past-end", 256, stop + 1), 0);

    // Exercise the seek path separately from sequential playback. The source
    // cue starts 16 pairs after a trim beyond two seconds, not after a packet.
    const auto longFilm = path("long-trim.mp4");
    meridian::AudioClip placed;
    placed.path = utf8(wav);
    placed.start = 2.125f;
    render(longFilm, 5, 15, {placed});
    const auto resumed = mix(longFilm, "seek", 30000, 102000, 4091);
    returnedCue(resumed, 4091 + early);
    returnedCue(resumed, 4091 + later);
}

void run(bool keep, bool strict) {
    meridian::Media media;
    GUID id{};
    hr(CoCreateGuid(&id));
    wchar_t unique[40]{};
    require(StringFromGUID2(id, unique, 40) > 0, "Cannot create unique fixture directory");
    const auto root = fs::current_path() / (std::wstring(L"Meridian-AAC-") + unique);
    require(fs::create_directory(root), "Cannot create private test directory");
    if (keep)
        std::cout << "AAC fixtures " << utf8(root) << '\n';
    const auto wav = root / L"cue.wav", scratch = root / L"working.mp4";
    sound(wav);
    meridian::AudioClip clip;
    clip.path = utf8(wav);
    clip.duration = 1;
    const std::vector<meridian::AudioClip> tracks{clip};
    std::vector<fs::path> owned{wav, scratch};
    bool aligned = true;
    Bytes oneFrame, full;
    struct Case {
        int frames, fps;
        U pairs;
    };
    constexpr Case cases[] = {{17, 17, 48000}, {1, 120, 400}, {8, 75, 5120}, {7, 82, 4097}};
    for (auto c : cases) {
        const auto file = root / (std::to_wstring(c.pairs) + L".mp4");
        owned.push_back(file);
        std::cout << "Rendering " << c.frames << " frames at " << c.fps << " fps\n";
        render(file, c.fps, c.frames, tracks);
        const auto bytes = load(file);
        verify(bytes, c.pairs);
        const U videoDuration = read32(bytes, layout(bytes).videoHeader.data + 20);
        require(std::abs(double(videoDuration) - double(c.frames) * rate / c.fps) <= 1.01,
                "Video duration drifted by more than one movie tick");
        if (c.pairs == 400)
            oneFrame = bytes;
        if (c.pairs == rate)
            full = bytes;
    }
    metadata(scratch, full, oneFrame);
    const auto prior = root / L"48000.mp4";
    bool refused = false;
    try {
        render(prior, 120, 1, tracks);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    require(refused && load(prior) == full, "Failed publication changed the existing export");
    const auto silent = root / L"silent.mp4";
    owned.push_back(silent);
    render(silent, 30, 1, {});
    const auto b = load(silent);
    const auto movie = one(b, Box{0, 0, b.size()}, "moov");
    const auto video = one(b, movie, "trak");
    require(!one(b, video, "edts", false).end, "Video-only output received an audio edit");
    for (auto c : cases) {
        const auto file = root / (std::to_wstring(c.pairs) + L".mp4");
        std::cout << "Reading " << c.pairs << " requested pairs\n";
        const auto decoded = decode(file, c.pairs);
        std::cout << decoded.left.size() << " MF decoded pairs, first PTS " << decoded.time.front() << '\n';
        aligned = locate(decoded, early) && aligned;
        if (c.pairs == rate)
            aligned = locate(decoded, later) && aligned;
    }
    std::cout << "MF edit presentation within three sample pairs " << (aligned ? "yes" : "no") << '\n';
    if (strict)
        require(aligned, "MF presentation disagrees with the authored cue time");
    reimport(media, root, owned, full, oneFrame);
    if (!keep) {
        for (const auto& path : owned)
            require(fs::remove(path), "Could not clean up owned fixture");
        require(fs::remove(root), "Unpublished temporary remained in private directory");
    }
}
} // namespace

int main(int argc, char** argv) {
    bool keep = false, strict = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (option == "--keep")
            keep = true;
        else if (option == "--strict-mf")
            strict = true;
        else
            return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    int code = 0;
    try {
        run(keep, strict);
        std::cout << checks << " AAC preroll metadata and decode checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        code = 1;
    }
    CoUninitialize();
    return code;
}
