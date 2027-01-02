#include "engine/aac_preroll.hpp"
#include <windows.h>
#include <mfobjects.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace meridian::detail {
namespace {
using Bytes = std::span<uint8_t>;
constexpr uint32_t rate = 48000, block = aacPrerollPairs, editBytes = 36;
constexpr uint32_t groupBytes = 26 + 28, exportGrowth = editBytes + groupBytes;
constexpr uint32_t maxMetadata = 32u << 20;

void require(bool ok) {
    if (!ok)
        throw std::runtime_error("Unexpected Media Foundation MP4 layout for AAC preroll");
}

struct Temporary {
    HANDLE handle;
    ~Temporary() {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }

    uint64_t size() const {
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle, &info) ||
            info.nNumberOfLinks != 1 || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            throw std::runtime_error("Cannot access temporary MP4 for AAC preroll");
        if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            FILE_ATTRIBUTE_TAG_INFO tag{};
            require(GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag)) &&
                    !IsReparseTagNameSurrogate(tag.ReparseTag));
        }
        return (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    }

    void seek(uint64_t offset) const {
        LARGE_INTEGER pos{};
        pos.QuadPart = int64_t(offset);
        if (!SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN))
            throw std::runtime_error("Cannot seek in temporary MP4");
    }
    void read(uint64_t at, Bytes bytes) const {
        seek(at);
        DWORD n = 0;
        if (!ReadFile(handle, bytes.data(), DWORD(bytes.size()), &n, nullptr) || n != bytes.size())
            throw std::runtime_error("Cannot read temporary MP4 metadata");
    }
    void commit(uint64_t at, Bytes bytes) {
        seek(at);
        DWORD n = 0;
        if (!WriteFile(handle, bytes.data(), DWORD(bytes.size()), &n, nullptr) || n != bytes.size() ||
            !FlushFileBuffers(handle))
            throw std::runtime_error("Cannot write temporary MP4 metadata");
        if (!CloseHandle(std::exchange(handle, INVALID_HANDLE_VALUE)))
            throw std::runtime_error("Cannot close temporary MP4");
    }
};

// All box views include their eight-byte length/type header.
uint32_t word(Bytes b, size_t at) {
    require(at <= b.size() && b.size() - at >= 4);
    return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
}
uint64_t wide(Bytes b, size_t at) {
    return uint64_t(word(b, at)) << 32 | word(b, at + 4);
}
void put(Bytes b, size_t at, uint32_t value) {
    require(at <= b.size() && b.size() - at >= 4);
    for (unsigned i = 0; i < 4; ++i)
        b[at + i] = uint8_t(value >> (24 - 8 * i));
}
std::string_view type(Bytes b, size_t at = 4) {
    require(at <= b.size() && b.size() - at >= 4);
    return {reinterpret_cast<const char*>(b.data() + at), 4};
}

struct Layout {
    uint64_t dataStart = 0, dataEnd = 0, movie = 0;
};

Layout locate(const Temporary& file, uint64_t size) {
    require(size <= uint64_t(INT64_MAX) - exportGrowth);
    Layout layout;
    uint64_t at = 0;
    for (unsigned i = 0; i < 64 && at < size; ++i) {
        require(size - at >= 16);
        std::array<uint8_t, 16> header{};
        file.read(at, header);
        const auto name = type(header);
        const bool extended = word(header, 0) == 1;
        require(!extended || name == "mdat");
        const uint64_t length = extended ? wide(header, 8) : word(header, 0);
        require(length >= (extended ? 16u : 8u) && length <= size - at);
        if (!at)
            require(name == "ftyp" && length >= 16 && type(header, 8) == "mp42");
        else if (name == "mdat") {
            require(!layout.dataStart);
            layout.dataStart = at + (extended ? 16 : 8);
            layout.dataEnd = at + length;
            require(layout.dataStart < layout.dataEnd);
        } else if (name == "moov") {
            // The entire media payload precedes the metadata. No sample
            // offsets change, even if the mdat spans more than four GiB.
            require(layout.dataStart && length == size - at && length <= maxMetadata);
            layout.movie = at;
            return layout;
        } else
            require(name == "free" || (name == "uuid" && length >= 24));
        at += length;
    }
    throw std::runtime_error("Missing final Media Foundation movie header");
}

void children(Bytes box, auto visit) {
    auto rest = box.subspan(8);
    unsigned count = 0;
    while (!rest.empty()) {
        const auto length = word(rest, 0);
        require(++count <= 64 && length >= 8 && length <= rest.size());
        visit(rest.first(length));
        rest = rest.subspan(length);
    }
}

Bytes child(Bytes parent, std::string_view name, bool optional = false) {
    Bytes found;
    children(parent, [&](Bytes b) {
        if (type(b) == name) {
            require(found.empty());
            found = b;
        }
    });
    require(optional || !found.empty());
    return found;
}

void checkChunks(Bytes table, Layout layout) {
    const auto stco = child(table, "stco", true), co64 = child(table, "co64", true);
    require(stco.empty() != co64.empty());
    const auto offsets = stco.empty() ? co64 : stco;
    const uint32_t stride = stco.empty() ? 8 : 4;
    const uint32_t count = word(offsets, 12);
    require(count && 16 + uint64_t(count) * stride == offsets.size());
    for (size_t at = 16; at < offsets.size(); at += stride) {
        const uint64_t chunk = stride == 8 ? wide(offsets, at) : word(offsets, at);
        require(chunk >= layout.dataStart && chunk < layout.dataEnd);
    }
}

// Interpret only one unambiguous AAC presentation. Multi-edit cuts,
// empty leading segments, other codecs and fragmented files stay with MF.
struct Clock {
    uint32_t hz;
    uint64_t duration;
};
Clock clockFields(Bytes header) {
    const uint32_t version = word(header, 8) >> 24;
    require(version <= 1);
    const auto hz = word(header, version ? 28 : 20);
    const auto duration = version ? wide(header, 32) : word(header, 24);
    require(hz && hz <= 1'000'000'000 && duration && duration <= 2ull * 86400 * hz);
    return {hz, duration};
}

AacPresentation presentation(Bytes movie) {
    require(child(movie, "mvex", true).empty());
    const auto timeline = clockFields(child(movie, "mvhd"));
    Bytes sound;
    children(movie, [&](Bytes track) {
        if (type(track) == "trak" && type(child(child(track, "mdia"), "hdlr"), 16) == "soun") {
            require(sound.empty());
            sound = track;
        }
    });
    if (sound.empty())
        return {};
    const auto mdia = child(sound, "mdia");
    const auto media = clockFields(child(mdia, "mdhd"));
    const auto table = child(child(mdia, "minf"), "stbl");
    const auto desc = child(table, "stsd");
    require(word(desc, 12) == 1 && word(desc, 16) == desc.size() - 16 && type(desc, 20) == "mp4a" &&
            media.hz <= 65535 && word(desc, 48) == media.hz << 16);
    const auto offsets = child(table, "ctts", true);
    require(offsets.empty() || (offsets.size() == 24 && word(offsets, 12) == 1 && !word(offsets, 20)));
    const auto toFrames = [](uint64_t t, uint32_t hz) { return (t * rate + hz / 2) / hz; };
    // No edit means no leading skip. The final packet can still be
    // partially filled, so honor the media duration instead of its padding.
    const auto edits = child(sound, "edts", true);
    if (edits.empty())
        return {0, int64_t(toFrames(media.duration, media.hz))};
    const auto list = child(edits, "elst");
    const auto version = word(list, 8) >> 24;
    require(version <= 1 && list.size() == (version ? 36 : 28) && word(list, 12) == 1 &&
            word(list, list.size() - 4) == 0x10000);
    const uint64_t duration = version ? wide(list, 16) : word(list, 16);
    const uint64_t offset = version ? wide(list, 24) : word(list, 20);
    // A negative media_time represents an empty segment. This also rejects
    // unknown or excessive lengths before either integer multiplication.
    require(duration && duration <= timeline.duration && offset < media.duration &&
            (version || offset <= INT32_MAX));
    const auto frames = toFrames(duration, timeline.hz);
    const auto available = toFrames(media.duration - offset, media.hz);
    require(frames && available && frames <= available + (rate + timeline.hz - 1) / timeline.hz);
    return {int64_t(toFrames(offset, media.hz)), int64_t(std::min(frames, available))};
}

AacPresentation readMovie(IMFByteStream* source, uint64_t size) {
    auto read = [source](uint64_t offset, Bytes bytes) {
        ULONG n = 0;
        require(SUCCEEDED(source->SetCurrentPosition(offset)) &&
                SUCCEEDED(source->Read(bytes.data(), ULONG(bytes.size()), &n)) && n == bytes.size());
    };
    // Read only the top-level headers and the bounded metadata. A large
    // mdat can precede the movie header, or follow it in fast-start files.
    uint64_t at = 0;
    for (unsigned i = 0; i < 64 && size - at >= 16; ++i) {
        std::array<uint8_t, 16> box{};
        read(at, box);
        if (!at && type(box) != "ftyp")
            return {};
        const bool extended = word(box, 0) == 1;
        const auto length = extended ? wide(box, 8) : word(box, 0);
        require(length >= (extended ? 16u : 8u) && length <= size - at);
        if (type(box) == "moov") {
            require(!extended && length <= maxMetadata);
            std::vector<uint8_t> metadata(static_cast<size_t>(length));
            read(at, metadata);
            return presentation(metadata);
        }
        at += length;
    }
    return {};
}

void edit(Bytes buffer, Layout layout, uint32_t pairs) {
    Bytes movie = buffer.first(buffer.size() - exportGrowth);
    require(word(movie, 0) == movie.size() && type(movie) == "moov");
    const auto mvhd = child(movie, "mvhd");
    require(mvhd.size() == 108 && word(mvhd, 8) == 0 && word(mvhd, 20) == rate);
    Bytes audio, audioHeader, audioMedia, videoHeader;
    Bytes audioMdia, audioMinf, audioTable;
    const uint32_t packets = 1 + (pairs + block - 1) / block;
    const uint32_t coded = packets * block;
    children(movie, [&](Bytes track) {
        if (type(track) != "trak") {
            require(type(track) == "mvhd" || type(track) == "udta" || type(track) == "free");
            return;
        }
        const auto tkhd = child(track, "tkhd"), mdia = child(track, "mdia");
        require(tkhd.size() == 92 && (word(tkhd, 8) >> 24) == 0 && tkhd.data() < mdia.data() &&
                child(track, "edts", true).empty());
        const auto mdhd = child(mdia, "mdhd");
        require(mdhd.size() == 32 && word(mdhd, 8) == 0 && word(mdhd, 20) > 0);
        const auto handler = type(child(mdia, "hdlr"), 16);
        const auto minf = child(mdia, "minf"), table = child(minf, "stbl");
        checkChunks(table, layout);
        const auto desc = child(table, "stsd");
        require(word(desc, 12) == 1 && word(desc, 16) == desc.size() - 16);
        if (handler == "vide") {
            require(videoHeader.empty() && type(desc, 20) == "avc1" && word(tkhd, 28) > 0);
            videoHeader = tkhd;
            return;
        }
        require(handler == "soun" && audio.empty() && type(desc, 20) == "mp4a" &&
                word(desc, 40) == 0x00020010 && word(desc, 48) == (rate << 16) && word(mdhd, 20) == rate);
        require(child(table, "sgpd", true).empty() && child(table, "sbgp", true).empty());
        const auto runs = child(table, "stts"), sizes = child(table, "stsz"),
                   offsets = child(table, "ctts", true);
        require(runs.size() == 24 && word(runs, 12) == 1 && word(runs, 16) == packets &&
                word(runs, 20) == block);
        require(word(sizes, 16) == packets && sizes.size() == 20 + (word(sizes, 12) ? 0 : 4 * packets));
        require(offsets.empty() || (offsets.size() == 24 && word(offsets, 12) == 1 &&
                                    word(offsets, 16) == packets && word(offsets, 20) == 0));
        // MF can truncate the media duration by one pair when converting
        // from 100 ns units. The complete AAC packet table is authoritative.
        const uint32_t old = word(mdhd, 24);
        require((old == coded || old == coded - 1) && word(tkhd, 28) == old);
        audio = track;
        audioHeader = tkhd;
        audioMedia = mdhd;
        audioMdia = mdia;
        audioMinf = minf;
        audioTable = table;
    });
    require(!audio.empty() && !videoHeader.empty());
    const auto videoDuration = word(videoHeader, 28);
    require(word(mvhd, 24) == std::max(word(audioHeader, 28), videoDuration));

    // Keep all decoded AAC media available for overlap. Present only the
    // requested interval on the common 48 kHz movie and media clocks.
    put(mvhd, 24, std::max(pairs, videoDuration));
    put(audioHeader, 28, pairs);
    put(audioMedia, 24, coded);
    put(movie, 0, uint32_t(buffer.size()));
    put(audio, 0, uint32_t(audio.size() + exportGrowth));
    for (auto box : {audioMdia, audioMinf, audioTable})
        put(box, 0, uint32_t(box.size() + groupBytes));

    // Open both gaps from the end, moving each byte at most once.
    const size_t where = size_t(audioHeader.data() - movie.data()) + audioHeader.size();
    const size_t tail = size_t(audioTable.data() - movie.data()) + audioTable.size();
    require(where <= tail && tail <= movie.size());
    std::memmove(buffer.data() + tail + exportGrowth, buffer.data() + tail, movie.size() - tail);
    std::memmove(buffer.data() + where + editBytes, buffer.data() + where, tail - where);
    // edts / elst v0, one segment, media_time 1024, playback rate 1.0.
    const std::array<uint32_t, 9> words{editBytes, 0x65647473, 28,    0x656c7374, 0,
                                        1,         pairs,      block, 0x00010000};
    for (size_t i = 0; i < words.size(); ++i)
        put(buffer, where + 4 * i, words[i]);

    // One roll group for all coded AAC packets, including the preroll packet.
    auto groups = buffer.subspan(tail + editBytes, groupBytes);
    constexpr uint32_t roll = 0x726f6c6c;
    constexpr std::array<uint32_t, 6> sgpd{26, 0x73677064, 0x01000000, roll, 2, 1};
    const std::array<uint32_t, 7> sbgp{28, 0x73626770, 0, roll, 1, packets, 1};
    for (size_t i = 0; i < sgpd.size(); ++i)
        put(groups, 4 * i, sgpd[i]);
    groups[24] = groups[25] = 0xff; // signed 16-bit roll_distance = -1
    for (size_t i = 0; i < sbgp.size(); ++i)
        put(groups, 26 + 4 * i, sbgp[i]);
}
} // namespace

AacPresentation aacPresentation(IMFByteStream* source) {
    QWORD size{}, start{};
    DWORD flags{};
    if (FAILED(source->GetCapabilities(&flags)) || !(flags & MFBYTESTREAM_IS_SEEKABLE) ||
        FAILED(source->GetLength(&size)) || size < 16 || FAILED(source->GetCurrentPosition(&start)))
        return {};
    AacPresentation result;
    try {
        result = readMovie(source, size);
    } catch (const std::runtime_error&) {
        // Unsupported layout. Let the decoder decide if this file is playable.
    }
    if (FAILED(source->SetCurrentPosition(start)))
        throw std::runtime_error("Cannot rewind the local audio stream");
    return result;
}

void trimAacPreroll(const std::filesystem::path& ownedTemporary, int64_t mixedPairs) {
    require(mixedPairs > 0 && mixedPairs <= int64_t(UINT32_MAX) - 2 * block);
    Temporary file{CreateFileW(ownedTemporary.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    const auto size = file.size();
    const auto layout = locate(file, size);
    const auto length = size_t(size - layout.movie);
    require(length <= maxMetadata - exportGrowth);
    std::vector<uint8_t> metadata(length + exportGrowth);
    file.read(layout.movie, Bytes(metadata).first(length));
    edit(metadata, layout, uint32_t(mixedPairs));
    file.commit(layout.movie, metadata);
}
} // namespace meridian::detail
