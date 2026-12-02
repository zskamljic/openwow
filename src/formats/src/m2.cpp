#include "ow/formats/m2.hpp"

#include "chunks.hpp"

#include "ow/core/bytes.hpp"

#include <algorithm>
#include <bit>
#include <format>

namespace ow::formats {
namespace {

// M2Array<T>: u32 count, u32 offset (from the start of the file).
struct Array {
    std::uint32_t count = 0, offset = 0;
};

Array arrayAt(std::span<const std::uint8_t> d, std::size_t headerOffset) {
    return {
        .count = core::readAt<std::uint32_t>(d, headerOffset),
        .offset = core::readAt<std::uint32_t>(d, headerOffset + 4),
    };
}

bool fits(std::span<const std::uint8_t> d, Array a, std::size_t elementSize) {
    return static_cast<std::uint64_t>(a.offset) + static_cast<std::uint64_t>(a.count) * elementSize <= d.size();
}

template <typename T> std::vector<T> readArray(std::span<const std::uint8_t> d, Array a) {
    std::vector<T> out;
    // `fits` is true for an empty array, and then memcpy's arguments would have to be valid for length
    // 0 - but an empty vector's data() is null (UBSan flagged it in readAttachments, from a shipped .m2).
    if (a.count == 0 || !fits(d, a, sizeof(T))) {
        return out;
    }
    out.resize(a.count);
    std::memcpy(out.data(), d.subspan(a.offset, out.size() * sizeof(T)).data(), out.size() * sizeof(T));
    return out;
}

// Compressed quaternion component: the client reads the i16 as u16 and maps [0, 65535] to [-1, 1] as
// u * 0x38000080 (1/32767.5) - 1 (orig: 0x00828680, docs/re/m2-animation.md). Double keeps the one rounding of
// the client's x87 evaluation (u * k is exact in 53 bits).
float decompress(std::int16_t v) {
    constexpr double kScale = std::bit_cast<float>(0x38000080u);
    return static_cast<float>((static_cast<double>(static_cast<std::uint16_t>(v)) * kScale) - 1.0);
}

constexpr std::uint32_t kSequenceInM2 = 0x20;
// Record sizes; 0x1DC is confirmed by the client's loader (IMUL 0x1DC at 0x008309EE).
constexpr std::size_t kParticleSize = 0x1DC, kRibbonSize = 0xB0, kLightSize = 0x9C, kCameraSize = 0x64;
constexpr std::uint32_t kSequenceAlias = 0x40;

// Reads M2Track headers from the .m2 and their per-sequence keys from the .m2 or an .anim file.
// M2Track (20 bytes): u16 interpolation, i16 globalSequence, M2Array<M2Array<u32>> times,
// M2Array<M2Array<T>> values. The inner arrays of external sequences point into the .anim file.
class TrackReader {
public:
    // All sequences stored in the .m2 (initial parse).
    TrackReader(std::span<const std::uint8_t> m2, const std::vector<M2Sequence>& sequences)
        : m_m2(m2), m_sequences(&sequences) {}
    // Only `sequence`, from its .anim file.
    TrackReader(std::span<const std::uint8_t> m2, std::size_t sequence, std::span<const std::uint8_t> anim)
        : m_m2(m2), m_only(sequence), m_anim(anim) {}

    [[nodiscard]] bool initial() const { return !m_only; }
    [[nodiscard]] std::size_t errors() const { return m_errors; }

    // `spline`: the keys are M2SplineKey (value, in-tangent, out-tangent) whatever the interpolation, as
    // the cameras' are; other tracks have tangents only when they interpolate with them.
    template <typename T, typename Decode>
    void operator()(std::size_t header, M2Track<T>& track, std::size_t elementSize, Decode decode,
                    bool spline = false) {
        if (initial()) {
            track.interpolation = core::readAt<std::uint16_t>(m_m2, header);
            track.globalSequence = core::readAt<std::int16_t>(m_m2, header + 2);
        }
        const auto times = arrayAt(m_m2, header + 4);
        const auto values = arrayAt(m_m2, header + 12);
        if (!fits(m_m2, times, 8) || !fits(m_m2, values, 8)) {
            ++m_errors;
            return;
        }
        const std::size_t count = std::min(times.count, values.count);
        if (initial()) {
            track.sequences.resize(count);
        }
        // Spline keys store value, in-tangent, out-tangent. The tangents are kept for the camera tracks, the
        // only ones the client evaluates as splines (0x0082B460, 0x0082B8A0); elsewhere only the value.
        const std::size_t stride = elementSize * (spline || track.interpolation >= 2 ? 3 : 1);
        const bool tangents = spline && track.interpolation >= 2;
        const std::size_t first = m_only.value_or(0);
        const std::size_t last = m_only ? *m_only + 1 : count;
        for (std::size_t s = first; s < std::min(last, count); ++s) {
            const auto src = source(s);
            if (src.empty() || s >= track.sequences.size()) {
                continue;
            }
            const auto t = arrayAt(m_m2, times.offset + s * 8);
            const auto v = arrayAt(m_m2, values.offset + s * 8);
            if (!fits(src, t, 4) || !fits(src, v, stride)) {
                ++m_errors;
                continue;
            }
            auto& keys = track.sequences[s];
            const std::size_t n = std::min(t.count, v.count);
            keys.times.resize(n);
            keys.values.resize(n);
            keys.inTangents.resize(tangents ? n : 0);
            keys.outTangents.resize(tangents ? n : 0);
            for (std::size_t i = 0; i < n; ++i) {
                keys.times[i] = core::readAt<std::uint32_t>(src, t.offset + i * 4);
                keys.values[i] = decode(src, v.offset + i * stride);
                if (tangents) {
                    keys.inTangents[i] = decode(src, v.offset + i * stride + elementSize);
                    keys.outTangents[i] = decode(src, v.offset + i * stride + (2 * elementSize));
                }
            }
        }
    }

    // The track reader takes a callable, so this cannot be core::readVec3At<M2Vec3> directly.
    static M2Vec3 readVec3At(std::span<const std::uint8_t> d, std::size_t o) { return core::readVec3At<M2Vec3>(d, o); }

    void vec3(std::size_t header, M2Track<M2Vec3>& t, bool spline = false) {
        (*this)(header, t, 12, readVec3At, spline);
    }
    void real(std::size_t header, M2Track<float>& t, bool spline = false) {
        (*this)(header, t, 4, [](auto d, std::size_t o) { return core::readAt<float>(d, o); }, spline);
    }
    template <typename T> void integer(std::size_t header, M2Track<T>& t) {
        (*this)(header, t, sizeof(T), [](auto d, std::size_t o) { return core::readAt<T>(d, o); });
    }
    // An M2TrackBase (12 bytes): u16 interpolation, i16 globalSequence, M2Array<M2Array<u32>> times; no values.
    void timestamps(std::size_t header, std::int16_t& globalSequence, std::vector<std::vector<std::uint32_t>>& out) {
        if (initial()) {
            globalSequence = core::readAt<std::int16_t>(m_m2, header + 2);
        }
        const auto times = arrayAt(m_m2, header + 4);
        if (!fits(m_m2, times, 8)) {
            ++m_errors;
            return;
        }
        if (initial()) {
            out.resize(times.count);
        }
        const std::size_t first = m_only.value_or(0);
        const std::size_t last = m_only ? *m_only + 1 : times.count;
        for (std::size_t s = first; s < std::min<std::size_t>(last, times.count); ++s) {
            const auto src = source(s);
            if (src.empty() || s >= out.size()) {
                continue;
            }
            const auto t = arrayAt(m_m2, times.offset + s * 8);
            if (!fits(src, t, 4)) {
                ++m_errors;
                continue;
            }
            auto& keys = out[s];
            keys.resize(t.count);
            for (std::size_t i = 0; i < t.count; ++i) {
                keys[i] = core::readAt<std::uint32_t>(src, t.offset + i * 4);
            }
        }
    }
    void fixed16(std::size_t header, M2Track<float>& t) {
        (*this)(header, t, 2, [](auto d, std::size_t o) { return core::readAt<std::int16_t>(d, o) / 32767.0f; });
    }

private:
    [[nodiscard]] std::span<const std::uint8_t> source(std::size_t s) const {
        if (m_only) {
            return s == *m_only ? m_anim : std::span<const std::uint8_t>{};
        }
        if (s < m_sequences->size() && ((*m_sequences)[s].flags & kSequenceInM2) == 0) {
            return {};
        }
        return m_m2;
    }

    std::span<const std::uint8_t> m_m2;
    const std::vector<M2Sequence>* m_sequences = nullptr;
    std::optional<std::size_t> m_only;
    std::span<const std::uint8_t> m_anim;
    std::size_t m_errors = 0;
};

// A life curve (16 bytes): M2Array<fixed16> times (fraction of the particle's life), M2Array<T> values.
template <typename T, typename Decode>
M2LifeCurve<T> readLifeCurve(std::span<const std::uint8_t> d, std::size_t o, std::size_t elementSize, Decode decode) {
    M2LifeCurve<T> c;
    const auto times = arrayAt(d, o);
    const auto values = arrayAt(d, o + 8);
    if (!fits(d, times, 2) || !fits(d, values, elementSize)) {
        return c;
    }
    const std::size_t n = std::min(times.count, values.count);
    for (std::size_t i = 0; i < n; ++i) {
        c.times.push_back(static_cast<float>(core::readAt<std::uint16_t>(d, times.offset + i * 2)) / 32767.0f);
        c.values.push_back(decode(d, values.offset + i * elementSize));
    }
    return c;
}

std::string stringArray(std::span<const std::uint8_t> d, std::size_t o) {
    const auto a = arrayAt(d, o);
    return a.count > 0 && fits(d, a, 1) ? stringAt(d.subspan(a.offset, a.count), 0) : std::string();
}

// M2Particle (476 bytes; layout in docs/formats/m2.md): the static fields.
void readParticleStatic(M2ParticleEmitter& p, std::span<const std::uint8_t> d, std::size_t o) {
    p.id = core::readAt<std::int32_t>(d, o);
    p.flags = core::readAt<std::uint32_t>(d, o + 0x04);
    p.position = core::readVec3At<M2Vec3>(d, o + 0x08);
    p.bone = core::readAt<std::uint16_t>(d, o + 0x14);
    p.texture = core::readAt<std::uint16_t>(d, o + 0x16);
    p.geometryModel = stringArray(d, o + 0x18);
    p.recursionModel = stringArray(d, o + 0x20);
    p.blendMode = core::readAt<std::uint8_t>(d, o + 0x28);
    p.emitterType = core::readAt<std::uint8_t>(d, o + 0x29);
    p.colorIndex = core::readAt<std::uint16_t>(d, o + 0x2A);
    p.particleType = core::readAt<std::uint8_t>(d, o + 0x2C);
    p.headOrTail = core::readAt<std::uint8_t>(d, o + 0x2D);
    p.tileRotation = core::readAt<std::int16_t>(d, o + 0x2E);
    p.tileRows = core::readAt<std::uint16_t>(d, o + 0x30);
    p.tileColumns = core::readAt<std::uint16_t>(d, o + 0x32);
    p.lifespanVariation = core::readAt<float>(d, o + 0xAC);
    p.emissionRateVariation = core::readAt<float>(d, o + 0xC4);
    const auto u16 = [](auto src, std::size_t q) { return core::readAt<std::uint16_t>(src, q); };
    p.color = readLifeCurve<M2Vec3>(d, o + 0x104, 12,
                                    [](auto src, std::size_t q) { return core::readVec3At<M2Vec3>(src, q); });
    p.alpha = readLifeCurve<float>(
        d, o + 0x114, 2, [](auto src, std::size_t q) { return core::readAt<std::int16_t>(src, q) / 32767.0f; });
    p.scale = readLifeCurve<M2Vec2>(d, o + 0x124, 8,
                                    [](auto src, std::size_t q) { return core::readVec2At<M2Vec2>(src, q); });
    p.scaleVariation = core::readVec2At<M2Vec2>(d, o + 0x134);
    p.headCell = readLifeCurve<std::uint16_t>(d, o + 0x13C, 2, u16);
    p.tailCell = readLifeCurve<std::uint16_t>(d, o + 0x14C, 2, u16);
    p.tailLength = core::readAt<float>(d, o + 0x15C);
    p.twinkleSpeed = core::readAt<float>(d, o + 0x160);
    p.twinklePercent = core::readAt<float>(d, o + 0x164);
    p.twinkleScale = core::readVec2At<M2Vec2>(d, o + 0x168);
    p.burstMultiplier = core::readAt<float>(d, o + 0x170);
    p.drag = core::readAt<float>(d, o + 0x174);
    p.baseSpin = core::readAt<float>(d, o + 0x178);
    p.baseSpinVariation = core::readAt<float>(d, o + 0x17C);
    p.spin = core::readAt<float>(d, o + 0x180);
    p.spinVariation = core::readAt<float>(d, o + 0x184);
    for (std::size_t k = 0; k < 6; ++k) {
        p.tumble[k] = core::readAt<float>(d, o + 0x188 + k * 4);
    }
    p.wind = core::readVec3At<M2Vec3>(d, o + 0x1A0);
    p.windTime = core::readAt<float>(d, o + 0x1AC);
    for (std::size_t k = 0; k < 4; ++k) {
        p.follow[k] = core::readAt<float>(d, o + 0x1B0 + k * 4);
    }
    const auto spline = arrayAt(d, o + 0x1C0);
    if (fits(d, spline, 12)) {
        for (std::size_t i = 0; i < spline.count; ++i) {
            p.splinePoints.push_back(core::readVec3At<M2Vec3>(d, spline.offset + i * 12));
        }
    }
}

// M2Ribbon (176 bytes): the static fields.
void readRibbonStatic(M2Ribbon& r, std::span<const std::uint8_t> d, std::size_t o) {
    r.id = core::readAt<std::int32_t>(d, o);
    r.bone = core::readAt<std::uint32_t>(d, o + 0x04);
    r.position = core::readVec3At<M2Vec3>(d, o + 0x08);
    r.textures = readArray<std::uint16_t>(d, arrayAt(d, o + 0x14));
    r.materials = readArray<std::uint16_t>(d, arrayAt(d, o + 0x1C));
    r.edgesPerSecond = core::readAt<float>(d, o + 0x74);
    r.edgeLifetime = core::readAt<float>(d, o + 0x78);
    r.gravity = core::readAt<float>(d, o + 0x7C);
    r.tileRows = core::readAt<std::uint16_t>(d, o + 0x80);
    r.tileColumns = core::readAt<std::uint16_t>(d, o + 0x82);
    r.priorityPlane = core::readAt<std::int16_t>(d, o + 0xAC);
}

// Lights (0x9C bytes) and cameras (0x64): their static fields on the initial walk, their tracks always.
void readLightsAndCameras(M2Model& m, std::span<const std::uint8_t> d, TrackReader& tracks, Array lights,
                          Array cameras) {
    for (std::size_t i = 0; i < lights.count; ++i) {
        const std::size_t o = lights.offset + i * kLightSize;
        auto& l = m.lights[i];
        if (tracks.initial()) {
            l.type = core::readAt<std::uint16_t>(d, o);
            l.bone = core::readAt<std::int16_t>(d, o + 0x02);
            l.position = core::readVec3At<M2Vec3>(d, o + 0x04);
        }
        tracks.vec3(o + 0x10, l.ambientColor);
        tracks.real(o + 0x24, l.ambientIntensity);
        tracks.vec3(o + 0x38, l.diffuseColor);
        tracks.real(o + 0x4C, l.diffuseIntensity);
        tracks.real(o + 0x60, l.attenuationStart);
        tracks.real(o + 0x74, l.attenuationEnd);
        tracks.integer(o + 0x88, l.visible);
    }
    for (std::size_t i = 0; i < cameras.count; ++i) {
        const std::size_t o = cameras.offset + i * kCameraSize;
        auto& c = m.cameras[i];
        if (tracks.initial()) {
            c.type = core::readAt<std::int32_t>(d, o);
            c.fov = core::readAt<float>(d, o + 0x04);
            c.farClip = core::readAt<float>(d, o + 0x08);
            c.nearClip = core::readAt<float>(d, o + 0x0C);
            c.positionBase = core::readVec3At<M2Vec3>(d, o + 0x24);
            c.targetBase = core::readVec3At<M2Vec3>(d, o + 0x44);
        }
        tracks.vec3(o + 0x10, c.position, true);
        tracks.vec3(o + 0x30, c.target, true);
        tracks.real(o + 0x50, c.roll, true);
    }
}

// Ribbons and particle emitters: their static fields on the initial walk, their tracks always.
void readEmitters(M2Model& m, std::span<const std::uint8_t> d, TrackReader& tracks, Array ribbons, Array particles) {
    for (std::size_t i = 0; i < ribbons.count; ++i) {
        const std::size_t o = ribbons.offset + i * kRibbonSize;
        auto& r = m.ribbons[i];
        if (tracks.initial()) {
            readRibbonStatic(r, d, o);
        }
        tracks.vec3(o + 0x24, r.color);
        tracks.fixed16(o + 0x38, r.alpha);
        tracks.real(o + 0x4C, r.heightAbove);
        tracks.real(o + 0x60, r.heightBelow);
        tracks.integer(o + 0x84, r.textureSlot);
        tracks.integer(o + 0x98, r.visible);
    }
    for (std::size_t i = 0; i < particles.count; ++i) {
        const std::size_t o = particles.offset + i * kParticleSize;
        auto& p = m.particleEmitters[i];
        if (tracks.initial()) {
            readParticleStatic(p, d, o);
        }
        tracks.real(o + 0x34, p.speed);
        tracks.real(o + 0x48, p.speedVariation);
        tracks.real(o + 0x5C, p.verticalRange);
        tracks.real(o + 0x70, p.horizontalRange);
        tracks.real(o + 0x84, p.gravity);
        tracks.real(o + 0x98, p.lifespan);
        tracks.real(o + 0xB0, p.emissionRate);
        tracks.real(o + 0xC8, p.areaLength);
        tracks.real(o + 0xDC, p.areaWidth);
        tracks.real(o + 0xF0, p.zSource);
        tracks.integer(o + 0x1C8, p.enabled);
    }
}

// Walks every animated block of the model: bones, colours, transparency, texture transforms,
// ribbons and particle emitters.
// The initial walk also sizes the vectors and reads the static fields.
std::expected<void, std::string> readAnimated(M2Model& m, std::span<const std::uint8_t> d, TrackReader& tracks) {
    const auto bones = arrayAt(d, 0x2C);
    const auto colors = arrayAt(d, 0x48);
    const auto transparency = arrayAt(d, 0x58);
    const auto transforms = arrayAt(d, 0x60);
    const auto lights = arrayAt(d, 0x108);
    const auto cameras = arrayAt(d, 0x110);
    const auto ribbons = arrayAt(d, 0x120);
    const auto particles = arrayAt(d, 0x128);
    if (!fits(d, bones, 88) || !fits(d, colors, 40) || !fits(d, transparency, 20) || !fits(d, transforms, 60) ||
        !fits(d, lights, kLightSize) || !fits(d, cameras, kCameraSize) || !fits(d, ribbons, kRibbonSize) ||
        !fits(d, particles, kParticleSize)) {
        return std::unexpected("M2 animation block out of range");
    }
    if (tracks.initial()) {
        m.bones.resize(bones.count);
        m.keyBoneLookup = readArray<std::int16_t>(d, arrayAt(d, 0x34));
        m.colors.resize(colors.count);
        m.transparency.resize(transparency.count);
        m.textureTransforms.resize(transforms.count);
        m.lights.resize(lights.count);
        m.cameras.resize(cameras.count);
        m.ribbons.resize(ribbons.count);
        m.particleEmitters.resize(particles.count);
    } else if (m.bones.size() != bones.count || m.colors.size() != colors.count ||
               m.transparency.size() != transparency.count || m.textureTransforms.size() != transforms.count ||
               m.lights.size() != lights.count || m.cameras.size() != cameras.count ||
               m.ribbons.size() != ribbons.count || m.particleEmitters.size() != particles.count) {
        return std::unexpected("M2 does not match the parsed model");
    }

    // M2CompBone (88 bytes): keyBoneId, flags, parent, submesh, crc/dist (4), translation, rotation, scale, pivot.
    for (std::size_t i = 0; i < bones.count; ++i) {
        const std::size_t o = bones.offset + i * 88;
        auto& b = m.bones[i];
        if (tracks.initial()) {
            b.keyBoneId = core::readAt<std::int32_t>(d, o);
            b.flags = core::readAt<std::uint32_t>(d, o + 4);
            b.parent = core::readAt<std::int16_t>(d, o + 8);
            b.submesh = core::readAt<std::uint16_t>(d, o + 10);
            b.pivot = core::readVec3At<M2Vec3>(d, o + 76);
        }
        tracks.vec3(o + 16, b.translation);
        tracks(o + 36, b.rotation, 8, [](auto src, std::size_t q) {
            return M2Quat{
                decompress(core::readAt<std::int16_t>(src, q)),
                decompress(core::readAt<std::int16_t>(src, q + 2)),
                decompress(core::readAt<std::int16_t>(src, q + 4)),
                decompress(core::readAt<std::int16_t>(src, q + 6)),
            };
        });
        tracks.vec3(o + 56, b.scale);
    }
    for (std::size_t i = 0; i < colors.count; ++i) {
        const std::size_t o = colors.offset + i * 40;
        tracks.vec3(o, m.colors[i].color);
        tracks.fixed16(o + 20, m.colors[i].alpha);
    }
    for (std::size_t i = 0; i < transparency.count; ++i) {
        tracks.fixed16(transparency.offset + i * 20, m.transparency[i]);
    }
    for (std::size_t i = 0; i < transforms.count; ++i) {
        const std::size_t o = transforms.offset + i * 60;
        auto& t = m.textureTransforms[i];
        tracks.vec3(o, t.translation);
        tracks(o + 20, t.rotation, 16, [](auto src, std::size_t q) {
            return M2Quat{
                core::readAt<float>(src, q),
                core::readAt<float>(src, q + 4),
                core::readAt<float>(src, q + 8),
                core::readAt<float>(src, q + 12),
            };
        });
        tracks.vec3(o + 40, t.scale);
    }
    readLightsAndCameras(m, d, tracks, lights, cameras);
    readEmitters(m, d, tracks, ribbons, particles);
    // The events' key times (readAttachments read the events themselves; 36 bytes each, the track base at +24).
    const auto events = arrayAt(d, 0x100);
    if (fits(d, events, 36) && events.count == m.events.size()) {
        for (std::size_t i = 0; i < events.count; ++i) {
            auto& e = m.events[i];
            tracks.timestamps(events.offset + i * 36 + 24, e.globalSequence, e.times);
        }
    }
    if (tracks.errors() > 0) {
        return std::unexpected(std::format("{} M2 tracks out of range", tracks.errors()));
    }
    return {};
}

} // namespace

std::size_t M2Model::dataSequence(std::size_t sequence) const {
    // orig: CM2Shared sequence load @ 0x83DA10 follows the same chain to pick the .anim file.
    for (std::size_t guard = 0;
         sequence < sequences.size() && (sequences[sequence].flags & kSequenceAlias) != 0 && guard < sequences.size();
         ++guard) {
        sequence = sequences[sequence].aliasNext;
    }
    return sequence;
}

const M2Attachment* M2Model::findAttachment(std::uint32_t id) const {
    if (id >= attachmentLookup.size()) {
        return nullptr;
    }
    const auto index = attachmentLookup[id];
    return index >= 0 && static_cast<std::size_t>(index) < attachments.size() ? &attachments[index] : nullptr;
}

const M2Event* M2Model::findEvent(std::uint32_t id) const {
    const auto it = std::ranges::find(events, id, &M2Event::id);
    return it != events.end() ? &*it : nullptr;
}

const M2Camera* M2Model::findCamera(std::uint32_t type) const {
    if (type >= cameraLookup.size()) {
        return nullptr;
    }
    const auto index = cameraLookup[type];
    return index != 0xFFFF && index < cameras.size() ? &cameras[index] : nullptr;
}

std::optional<std::size_t> M2Model::findKeyBone(std::uint32_t id) const {
    if (id >= keyBoneLookup.size()) {
        return std::nullopt;
    }
    const auto index = keyBoneLookup[id];
    if (index < 0 || static_cast<std::size_t>(index) >= bones.size()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(index);
}

std::optional<std::size_t> M2Model::findSequence(std::uint16_t id) const {
    if (id < sequenceLookup.size()) {
        const auto i = sequenceLookup[id];
        if (i >= 0 && static_cast<std::size_t>(i) < sequences.size()) {
            return static_cast<std::size_t>(i);
        }
        return std::nullopt;
    }
    for (std::size_t i = 0; i < sequences.size(); ++i) { // models without a lookup table
        if (sequences[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

bool M2Model::isExternal(std::size_t index) const {
    return index < sequences.size() && (sequences[index].flags & (kSequenceInM2 | kSequenceAlias)) == 0;
}

namespace {

// M2Vertex (48 bytes): position, 4 bone weights, 4 bone indices, normal, two uv sets.
std::expected<void, std::string> readVertices(M2Model& m, std::span<const std::uint8_t> d) {
    const auto vertices = arrayAt(d, 0x3C);
    if (!fits(d, vertices, 48)) {
        return std::unexpected("M2 vertex array out of range");
    }
    m.vertices.resize(vertices.count);
    for (std::uint32_t i = 0; i < vertices.count; ++i) {
        const std::size_t o = vertices.offset + static_cast<std::size_t>(i) * 48;
        auto& v = m.vertices[i];
        for (std::size_t k = 0; k < 3; ++k) {
            v.position[k] = core::readAt<float>(d, o + k * 4);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            v.boneWeights[k] = core::readAt<std::uint8_t>(d, o + 12 + k);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            v.boneIndices[k] = core::readAt<std::uint8_t>(d, o + 16 + k);
        }
        for (std::size_t k = 0; k < 3; ++k) {
            v.normal[k] = core::readAt<float>(d, o + 20 + k * 4);
        }
        for (std::size_t k = 0; k < 2; ++k) {
            v.uv0[k] = core::readAt<float>(d, o + 32 + k * 4);
        }
        for (std::size_t k = 0; k < 2; ++k) {
            v.uv1[k] = core::readAt<float>(d, o + 40 + k * 4);
        }
    }
    return {};
}

// Textures (16 bytes: type, flags, filename array), render flags/blend modes, the texture lookup.
std::expected<void, std::string> readTexturesAndMaterials(M2Model& m, std::span<const std::uint8_t> d) {
    const auto textures = arrayAt(d, 0x50);
    if (!fits(d, textures, 16)) {
        return std::unexpected("M2 texture array out of range");
    }
    for (std::uint32_t i = 0; i < textures.count; ++i) {
        const std::size_t o = textures.offset + static_cast<std::size_t>(i) * 16;
        M2Texture t;
        t.type = core::readAt<std::uint32_t>(d, o);
        t.flags = core::readAt<std::uint32_t>(d, o + 4);
        const Array fn{
            .count = core::readAt<std::uint32_t>(d, o + 8),
            .offset = core::readAt<std::uint32_t>(d, o + 12),
        };
        if (fn.count > 0 && fits(d, fn, 1)) {
            t.filename = stringAt(d.subspan(fn.offset, fn.count), 0);
        }
        m.textures.push_back(std::move(t));
    }

    const auto materials = arrayAt(d, 0x70);
    if (!fits(d, materials, 4)) {
        return std::unexpected("M2 material array out of range");
    }
    for (std::uint32_t i = 0; i < materials.count; ++i) {
        const std::size_t o = materials.offset + static_cast<std::size_t>(i) * 4;
        m.materials.push_back(
            {.flags = core::readAt<std::uint16_t>(d, o), .blendMode = core::readAt<std::uint16_t>(d, o + 2)});
    }

    const auto texLookup = arrayAt(d, 0x80);
    if (!fits(d, texLookup, 2)) {
        return std::unexpected("M2 texture lookup out of range");
    }
    for (std::uint32_t i = 0; i < texLookup.count; ++i) {
        m.textureLookup.push_back(core::readAt<std::int16_t>(d, texLookup.offset + static_cast<std::size_t>(i) * 2));
    }
    return {};
}

// The collision mesh; triangles with out-of-range indices are dropped.
void readCollision(M2Model& m, std::span<const std::uint8_t> d) {
    const auto idx = arrayAt(d, 0xD8);
    const auto pos = arrayAt(d, 0xE0);
    if (!fits(d, pos, 12)) {
        return;
    }
    for (std::uint32_t i = 0; i < pos.count; ++i) {
        m.collisionPositions.push_back(core::readVec3At<M2Vec3>(d, pos.offset + i * 12));
    }
    const auto raw = readArray<std::uint16_t>(d, idx);
    const auto nrm = arrayAt(d, 0xE8);
    const bool normals = fits(d, nrm, 12) && nrm.count >= raw.size() / 3;
    for (std::size_t i = 0; i + 2 < raw.size(); i += 3) {
        if (raw[i] < pos.count && raw[i + 1] < pos.count && raw[i + 2] < pos.count) {
            m.collisionIndices.insert(m.collisionIndices.end(), raw.begin() + static_cast<std::ptrdiff_t>(i),
                                      raw.begin() + static_cast<std::ptrdiff_t>(i + 3));
            if (normals) {
                m.collisionNormals.push_back(core::readVec3At<M2Vec3>(d, nrm.offset + (i / 3) * 12));
            }
        }
    }
}

// Attachment points (40 bytes: id, bone, unknown, position, animated track) and their lookup.
void readAttachments(M2Model& m, std::span<const std::uint8_t> d) {
    const auto att = arrayAt(d, 0xF0);
    if (fits(d, att, 40)) {
        for (std::uint32_t i = 0; i < att.count; ++i) {
            const auto o = att.offset + static_cast<std::size_t>(i) * 40;
            m.attachments.push_back({
                .id = core::readAt<std::uint32_t>(d, o),
                .bone = core::readAt<std::uint16_t>(d, o + 4),
                .position = core::readVec3At<M2Vec3>(d, o + 8),
            });
        }
    }
    m.attachmentLookup = readArray<std::int16_t>(d, arrayAt(d, 0xF8));
    const auto events = arrayAt(d, 0x100);
    if (fits(d, events, 36)) {
        for (std::uint32_t i = 0; i < events.count; ++i) {
            const auto o = events.offset + static_cast<std::size_t>(i) * 36;
            m.events.push_back({
                .id = core::readAt<std::uint32_t>(d, o),
                .data = core::readAt<std::uint32_t>(d, o + 4),
                .bone = core::readAt<std::uint16_t>(d, o + 8),
                .position = core::readVec3At<M2Vec3>(d, o + 12),
                .globalSequence = -1,
                .times = {},
            });
        }
    }
    m.cameraLookup = readArray<std::uint16_t>(d, arrayAt(d, 0x118)); // the cameras' lookup, read with these
}

// M2Sequence (64 bytes): id, variation, duration, moveSpeed, flags, frequency, pad, replay
// min/max, blendTime, bounds (6 floats), radius, variationNext, aliasNext.
std::expected<void, std::string> readSequences(M2Model& m, std::span<const std::uint8_t> d) {
    m.globalLoops = readArray<std::uint32_t>(d, arrayAt(d, 0x14));
    const auto sequences = arrayAt(d, 0x1C);
    if (!fits(d, sequences, 64)) {
        return std::unexpected("M2 sequence array out of range");
    }
    for (std::uint32_t i = 0; i < sequences.count; ++i) {
        const std::size_t o = sequences.offset + static_cast<std::size_t>(i) * 64;
        M2Sequence q;
        q.id = core::readAt<std::uint16_t>(d, o);
        q.variation = core::readAt<std::uint16_t>(d, o + 2);
        q.duration = core::readAt<std::uint32_t>(d, o + 4);
        q.moveSpeed = core::readAt<float>(d, o + 8);
        q.flags = core::readAt<std::uint32_t>(d, o + 12);
        // orig: 0x00826E60 reads the whole dword at +0x10 as an unsigned weight against rand().
        q.frequency = core::readAt<std::uint32_t>(d, o + 16);
        q.replayMin = core::readAt<std::uint32_t>(d, o + 20);
        q.replayMax = core::readAt<std::uint32_t>(d, o + 24);
        q.blendTime = core::readAt<std::uint32_t>(d, o + 28);
        for (std::size_t k = 0; k < 6; ++k) {
            q.bounds[k] = core::readAt<float>(d, o + 32 + k * 4);
        }
        q.boundsRadius = core::readAt<float>(d, o + 56);
        q.variationNext = core::readAt<std::int16_t>(d, o + 60);
        q.aliasNext = core::readAt<std::uint16_t>(d, o + 62);
        m.sequences.push_back(q);
    }
    m.sequenceLookup = readArray<std::int16_t>(d, arrayAt(d, 0x24));
    return {};
}

} // namespace

std::expected<M2Model, std::string> parseM2(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 0x138 || core::readAt<std::uint32_t>(bytes, 0) != 0x3032444D) { // "MD20"
        return std::unexpected("not an M2 (MD20) file");
    }
    M2Model m;
    m.version = core::readAt<std::uint32_t>(bytes, 0x04);
    if (m.version != 264) {
        return std::unexpected(std::format("unsupported M2 version {}", m.version));
    }

    const auto name = arrayAt(bytes, 0x08);
    if (fits(bytes, name, 1) && name.count > 0) {
        m.name = stringAt(bytes.subspan(name.offset, name.count), 0);
    }
    m.globalFlags = core::readAt<std::uint32_t>(bytes, 0x10);
    if (auto r = readVertices(m, bytes); !r) {
        return std::unexpected(r.error());
    }
    m.skinCount = core::readAt<std::uint32_t>(bytes, 0x44);
    if (auto r = readTexturesAndMaterials(m, bytes); !r) {
        return std::unexpected(r.error());
    }
    for (std::size_t k = 0; k < 6; ++k) {
        m.bounds[k] = core::readAt<float>(bytes, 0xA0 + k * 4);
    }
    m.boundsRadius = core::readAt<float>(bytes, 0xB8);
    for (std::size_t k = 0; k < 6; ++k) {
        m.collisionBox[k] = core::readAt<float>(bytes, 0xBC + k * 4);
    }
    readCollision(m, bytes);
    readAttachments(m, bytes);

    if (auto r = readSequences(m, bytes); !r) {
        return std::unexpected(r.error());
    }
    m.texCoordLookup = readArray<std::int16_t>(bytes, arrayAt(bytes, 0x88));
    m.transparencyLookup = readArray<std::int16_t>(bytes, arrayAt(bytes, 0x90));
    m.textureTransformLookup = readArray<std::int16_t>(bytes, arrayAt(bytes, 0x98));
    m.textureCombinerCombos = readArray<std::uint16_t>(bytes, arrayAt(bytes, 0x130));
    TrackReader tracks(bytes, m.sequences);
    if (auto r = readAnimated(m, bytes, tracks); !r) {
        return std::unexpected(r.error());
    }
    return m;
}

std::expected<void, std::string> loadM2Anim(M2Model& model, std::span<const std::uint8_t> m2Bytes, std::size_t sequence,
                                            std::span<const std::uint8_t> animBytes) {
    if (sequence >= model.sequences.size()) {
        return std::unexpected("sequence index out of range");
    }
    TrackReader tracks(m2Bytes, sequence, animBytes);
    return readAnimated(model, m2Bytes, tracks);
}

std::expected<M2Skin, std::string> parseM2Skin(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 48 || core::readAt<std::uint32_t>(bytes, 0) != 0x4E494B53) { // "SKIN"
        return std::unexpected("not an M2 skin (SKIN) file");
    }
    M2Skin s;
    const auto vertices = arrayAt(bytes, 0x04);
    const auto indices = arrayAt(bytes, 0x0C);
    const auto sections = arrayAt(bytes, 0x1C);
    const auto batches = arrayAt(bytes, 0x24);
    if (!fits(bytes, vertices, 2) || !fits(bytes, indices, 2) || !fits(bytes, sections, 48) ||
        !fits(bytes, batches, 24)) {
        return std::unexpected("M2 skin array out of range");
    }

    s.vertices.resize(vertices.count);
    const auto vertexBytes = bytes.subspan(vertices.offset, s.vertices.size() * 2);
    std::memcpy(s.vertices.data(), vertexBytes.data(), vertexBytes.size());
    s.indices.resize(indices.count);
    const auto indexBytes = bytes.subspan(indices.offset, s.indices.size() * 2);
    std::memcpy(s.indices.data(), indexBytes.data(), indexBytes.size());
    for (std::uint32_t i = 0; i < sections.count; ++i) {
        const std::size_t o = sections.offset + static_cast<std::size_t>(i) * 48;
        M2SkinSection sec;
        sec.id = core::readAt<std::uint16_t>(bytes, o);
        const std::uint32_t level = core::readAt<std::uint16_t>(bytes, o + 2); // high bits of the 16-bit starts
        sec.vertexStart = core::readAt<std::uint16_t>(bytes, o + 4) + (level << 16);
        sec.vertexCount = core::readAt<std::uint16_t>(bytes, o + 6);
        sec.indexStart = core::readAt<std::uint16_t>(bytes, o + 8) + (level << 16);
        sec.indexCount = core::readAt<std::uint16_t>(bytes, o + 10);
        sec.centreBone = core::readAt<std::uint16_t>(bytes, o + 0x12);
        sec.sortCentre = {
            core::readAt<float>(bytes, o + 0x20),
            core::readAt<float>(bytes, o + 0x24),
            core::readAt<float>(bytes, o + 0x28),
        };
        sec.sortRadius = core::readAt<float>(bytes, o + 0x2C);
        if (static_cast<std::uint64_t>(sec.indexStart) + sec.indexCount > s.indices.size()) {
            return std::unexpected("M2 skin section indexes past the index list");
        }
        s.sections.push_back(sec);
    }
    for (std::uint32_t i = 0; i < batches.count; ++i) {
        const std::size_t o = batches.offset + static_cast<std::size_t>(i) * 24;
        M2Batch b;
        b.flags = core::readAt<std::uint8_t>(bytes, o);
        b.priorityPlane = core::readAt<std::int8_t>(bytes, o + 1);
        b.shaderId = core::readAt<std::uint16_t>(bytes, o + 2);
        b.skinSectionIndex = core::readAt<std::uint16_t>(bytes, o + 4);
        b.geosetIndex = core::readAt<std::uint16_t>(bytes, o + 6);
        b.colorIndex = core::readAt<std::int16_t>(bytes, o + 8);
        b.materialIndex = core::readAt<std::uint16_t>(bytes, o + 10);
        b.materialLayer = core::readAt<std::uint16_t>(bytes, o + 12);
        b.textureCount = core::readAt<std::uint16_t>(bytes, o + 14);
        b.textureComboIndex = core::readAt<std::uint16_t>(bytes, o + 16);
        b.textureCoordComboIndex = core::readAt<std::uint16_t>(bytes, o + 18);
        b.transparencyComboIndex = core::readAt<std::uint16_t>(bytes, o + 20);
        b.textureTransformComboIndex = core::readAt<std::uint16_t>(bytes, o + 22);
        s.batches.push_back(b);
    }
    return s;
}

std::string m2Path(std::string_view path) {
    std::string out(path);
    const auto dot = out.rfind('.');
    if (dot != std::string::npos) {
        out.resize(dot);
    }
    return out + ".m2";
}

std::string m2SkinPath(std::string_view modelPath, std::uint32_t index) {
    std::string base = m2Path(modelPath);
    base.resize(base.size() - 3);
    return std::format("{}{:02}.skin", base, index);
}

std::string m2AnimPath(std::string_view modelPath, std::uint16_t id, std::uint16_t variation) {
    std::string base = m2Path(modelPath);
    base.resize(base.size() - 3);
    return std::format("{}{:04}-{:02}.anim", base, id, variation);
}

} // namespace ow::formats
