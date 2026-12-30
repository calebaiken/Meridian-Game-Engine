#include "engine/sprites.hpp"
#include "engine/scene.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace meridian {
namespace {
constexpr std::size_t maxClips = 4096, maxFrames = 4096, maxAuthored = 65536;
constexpr int maxTicks = 1000000;
static_assert(uint64_t(maxFrames) * maxTicks <= std::numeric_limits<uint32_t>::max());

void require(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}

// Check the UTF-8 itself for callers that create scenes without a JSON decoder.
bool validName(std::string_view name) {
    if (name.empty() || name.size() > 128)
        return false;
    for (std::size_t i = 0; i < name.size();) {
        unsigned lead = uint8_t(name[i++]);
        if (lead < 0x80) {
            if (lead < 0x20 || lead == 0x7f)
                return false;
            continue;
        }
        if (lead < 0xc2 || lead > 0xf4)
            return false;
        unsigned n = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (name.size() - i < n)
            return false;
        unsigned value = lead & (0x3fu >> n);
        for (unsigned j = 0; j < n; ++j) {
            unsigned next = uint8_t(name[i++]);
            if ((next & 0xc0u) != 0x80u)
                return false;
            value = (value << 6) | (next & 0x3fu);
        }
        if (value <= 0x9f || (n == 2 && value < 0x800) || (n == 3 && value < 0x10000) ||
            (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff)
            return false;
    }
    return true;
}

void checkClock(double seconds, const Animation& a) {
    require(std::isfinite(seconds), "Invalid sprite sample time");
    require(a.speed >= -100 && a.speed <= 100 && a.offset >= -86400 && a.offset <= 86400,
            "Invalid sprite speed or offset");
}

void checkShape(const Entity& e) {
    require(e.shape == Shape::Sprite || !(e.spriteClip || e.flipX || e.flipY),
            "Sprite clips and flips require a sprite entity");
}

// Use the transformed clock for an estimate, then compare the input against
// the canonical scene-clock boundary. (29.0 / 100) * 100 rounds down and
// 1 - 17.0 / 24 falls just short of 7.0 / 24. An epsilon would also promote
// the representable instant immediately preceding the boundary.
int64_t tickAt(double local, int fps, double seconds, const Animation& a) {
    const int64_t tick = int64_t(std::floor(local * fps));
    const double rate = a.speed == 0 ? double(fps) : double(a.speed) * fps;
    const double offset = a.speed == 0 ? 0 : double(a.offset) * fps;
    if (a.speed == 0)
        seconds = local;
    auto reached = [&](int64_t k) {
        double boundary = (double(k) - offset) / rate;
        return rate > 0 ? seconds >= boundary : seconds <= boundary;
    };
    if (!reached(tick))
        return tick - 1;
    return tick + reached(tick + 1);
}

// Beyond 2^52 scaled ticks a double can lose individual ticks, or the entire
// offset. Split the product into high and residual terms, reducing whole
// seconds modulo the integer period in ticks before multiplying by fps.
int64_t largeTick(double seconds, const Animation& a, int fps, uint32_t ticks) {
    // Power-of-two scaling keeps even DBL_MAX times the largest speed finite.
    const double scaled = seconds / 128;
    const double high = scaled * a.speed, low = std::fma(scaled, double(a.speed), -high);
    double hiWhole, loWhole, offsetWhole;
    const double fraction = (std::modf(high, &hiWhole) + std::modf(low, &loWhole)) * 128 +
                            std::modf(double(a.offset), &offsetWhole);
    const auto whole = int64_t(std::fmod(hiWhole, ticks)) + int64_t(std::fmod(loWhole, ticks));
    return (whole * 128 + int64_t(offsetWhole)) * fps + tickAt(fraction, fps, fraction, {});
}

uint32_t phase(double seconds, const Animation& a, int fps, uint32_t ticks) {
    // A finite clock can exceed the range of a double after speed scaling.
    const bool huge = std::abs(seconds) > std::numeric_limits<double>::max() / 128 && a.speed != 0;
    if (huge && !a.loop)
        return (seconds < 0) == (a.speed < 0) ? ticks - 1 : 0;
    const double local = huge ? 0 : std::fma(seconds, double(a.speed), double(a.offset));
    if (!a.loop) {
        if (local <= 0)
            return 0;
        if (local >= double(ticks) / fps)
            return ticks - 1;
        return uint32_t(std::clamp<int64_t>(tickAt(local, fps, seconds, a), 0, ticks - 1));
    }
    int64_t tick = (huge || std::abs(local) >= 0x1p52 / fps) ? largeTick(seconds, a, fps, ticks)
                                                             : tickAt(local, fps, seconds, a);
    tick %= int64_t(ticks);
    return uint32_t(tick < 0 ? tick + ticks : tick);
}

SpriteSample rectangle(int frame, int cell, int columns, int rows, bool flipX, bool flipY) {
    int x = cell % columns, y = cell / columns;
    SpriteSample out{frame, cell, columns, rows, flipX, flipY};
    out.u0 = float(x) / float(columns);
    out.v0 = float(y) / float(rows);
    out.u1 = float(x + 1) / float(columns);
    out.v1 = float(y + 1) / float(rows);
    if (flipX)
        std::swap(out.u0, out.u1);
    if (flipY)
        std::swap(out.v0, out.v1);
    return out;
}
} // namespace

SpriteTimeline::SpriteTimeline(const SpriteClip& clip)
    : id_(clip.id), ticks_(0), columns_(clip.columns), rows_(clip.rows), fps_(clip.fps) {
    require(id_ > 0 && id_ <= 0x7fffffffu, "Invalid sprite clip ID");
    require(validName(clip.name), "Sprite clip name must be 1 to 128 UTF-8 bytes without controls");
    require(columns_ >= 1 && columns_ <= 256 && rows_ >= 1 && rows_ <= 256, "Invalid sprite sheet grid");
    require(fps_ >= 1 && fps_ <= 1000, "Invalid sprite frame rate");
    require(clip.frames.size() <= maxFrames, "Sprite clip exceeds 4096 authored frames");
    name_ = clip.name;
    if (clip.frames.empty()) {
        ticks_ = uint32_t(columns_ * rows_);
        return;
    }
    steps_.reserve(clip.frames.size());
    for (auto frame : clip.frames) {
        require(frame.cell >= 0 && frame.cell < columns_ * rows_, "Sprite cell outside sheet grid");
        require(frame.ticks >= 1 && frame.ticks <= maxTicks, "Invalid sprite frame duration");
        ticks_ += uint32_t(frame.ticks);
        steps_.push_back({ticks_, frame.cell});
    }
}

bool SpriteTimeline::matches(const SpriteClip& clip) const noexcept {
    if (clip.id != id_ || clip.columns != columns_ || clip.rows != rows_ || clip.fps != fps_ ||
        clip.frames.size() != steps_.size() || clip.name != name_)
        return false;
    uint32_t previous = 0;
    for (std::size_t i = 0; i < steps_.size(); ++i) {
        if (clip.frames[i].cell != steps_[i].cell || clip.frames[i].ticks != int(steps_[i].end - previous))
            return false;
        previous = steps_[i].end;
    }
    return true;
}

SpriteSample SpriteTimeline::sample(double seconds, const Animation& a, bool flipX, bool flipY) const {
    checkClock(seconds, a);
    auto tick = phase(seconds, a, fps_, ticks_);
    if (steps_.empty())
        return rectangle(int(tick), int(tick), columns_, rows_, flipX, flipY);
    auto step = std::upper_bound(steps_.begin(), steps_.end(), tick,
                                 [](uint32_t t, const Step& s) { return t < s.end; });
    return rectangle(int(step - steps_.begin()), step->cell, columns_, rows_, flipX, flipY);
}

void SpriteLibrary::sync(const std::vector<SpriteClip>& clips) {
    require(clips.size() <= maxClips, "Scene exceeds 4096 sprite clips");
    if (clips.size() == timelines_.size() &&
        std::equal(timelines_.begin(), timelines_.end(), clips.begin(),
                   [](const SpriteTimeline& t, const SpriteClip& c) { return t.matches(c); }))
        return;

    std::vector<Index> index;
    index.reserve(clips.size());
    std::size_t remaining = maxAuthored;
    for (std::size_t i = 0; i < clips.size(); ++i) {
        require(clips[i].frames.size() <= remaining, "Scene exceeds 65536 authored sprite frames");
        remaining -= clips[i].frames.size();
        index.push_back({clips[i].id, i});
    }
    std::sort(index.begin(), index.end(), [](Index a, Index b) { return a.id < b.id; });
    for (std::size_t i = 1; i < index.size(); ++i)
        require(index[i].id != index[i - 1].id, "Duplicate sprite clip ID");

    std::vector<SpriteTimeline> timelines;
    timelines.reserve(clips.size());
    for (auto& clip : clips)
        timelines.emplace_back(clip);
    index_.swap(index);
    timelines_.swap(timelines);
}

void SpriteLibrary::clear() noexcept {
    std::vector<Index>().swap(index_);
    std::vector<SpriteTimeline>().swap(timelines_);
}

const SpriteTimeline* SpriteLibrary::find(uint32_t id) const noexcept {
    auto it = std::lower_bound(index_.begin(), index_.end(), id,
                               [](Index entry, uint32_t key) { return entry.id < key; });
    return it == index_.end() || it->id != id ? nullptr : &timelines_[it->slot];
}

SpriteSample SpriteLibrary::sample(const Entity& e, double seconds) const {
    checkShape(e);
    if (!e.spriteClip) {
        checkClock(seconds, e.animation);
        return rectangle(0, 0, 1, 1, e.flipX, e.flipY);
    }
    auto* timeline = find(e.spriteClip);
    require(timeline != nullptr, "Missing sprite clip ID");
    return timeline->sample(seconds, e.animation, e.flipX, e.flipY);
}

void validateSprites(const Scene& scene) {
    SpriteLibrary library;
    library.sync(scene.spriteClips);
    for (auto& e : scene.entities) {
        checkShape(e);
        if (e.shape == Shape::Sprite) {
            checkClock(scene.sampleTime, e.animation);
            require(!e.spriteClip || library.find(e.spriteClip), "Missing sprite clip ID");
        }
    }
}
} // namespace meridian
