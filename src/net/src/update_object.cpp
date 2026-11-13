#include "ow/net/update_object.hpp"

#include "ow/net/compression.hpp"
#include "ow/net/opcodes.hpp"

#include "ow/core/bytes.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>

namespace ow::net {

// Packed GUID: a mask byte, then one byte for every set mask bit (low byte first).
std::uint64_t readPackedGuid(core::ByteReader& r) {
    const auto mask = r.getOr<std::uint8_t>(0);
    std::uint64_t guid = 0;
    for (int i = 0; i < 8; ++i) {
        if ((mask & (1u << i)) != 0u) {
            guid |= static_cast<std::uint64_t>(r.getOr<std::uint8_t>(0)) << (8 * i);
        }
    }
    return guid;
}

Vec3 readVec3(core::ByteReader& r) {
    Vec3 v;
    v.x = r.getOr<float>(0);
    v.y = r.getOr<float>(0);
    v.z = r.getOr<float>(0);
    return v;
}

MovementInfo readMovementInfo(core::ByteReader& r) {
    using namespace movement_flag;
    MovementInfo m;
    m.flags = r.getOr<std::uint32_t>(0);
    m.flags2 = r.getOr<std::uint16_t>(0);
    m.time = r.getOr<std::uint32_t>(0);
    m.position = readVec3(r);
    m.orientation = r.getOr<float>(0);
    if ((m.flags & OnTransport) != 0u) {
        TransportInfo t;
        t.guid = readPackedGuid(r);
        t.offset = readVec3(r);
        t.orientation = r.getOr<float>(0);
        t.time = r.getOr<std::uint32_t>(0);
        t.seat = r.getOr<std::uint8_t>(0);
        if ((m.flags2 & InterpolatedMovement2) != 0) {
            t.time2 = r.getOr<std::uint32_t>(0);
        }
        m.transport = t;
    }
    if (((m.flags & (Swimming | Flying)) != 0u) || ((m.flags2 & AlwaysAllowPitching2) != 0)) {
        m.pitch = r.getOr<float>(0);
    }
    m.fallTime = r.getOr<std::uint32_t>(0);
    if ((m.flags & Falling) != 0u) {
        MovementInfo::Jump j;
        j.zSpeed = r.getOr<float>(0);
        j.cosAngle = r.getOr<float>(0);
        j.sinAngle = r.getOr<float>(0);
        j.xySpeed = r.getOr<float>(0);
        m.jump = j;
    }
    if ((m.flags & SplineElevation) != 0u) {
        m.splineElevation = r.getOr<float>(0);
    }
    return m;
}

SplineInfo readSpline(core::ByteReader& r) {
    constexpr std::uint32_t kFinalPoint = 0x00008000;
    constexpr std::uint32_t kFinalTarget = 0x00010000;
    constexpr std::uint32_t kFinalAngle = 0x00020000;
    SplineInfo s;
    s.flags = r.getOr<std::uint32_t>(0);
    if ((s.flags & kFinalAngle) != 0u) {
        s.finalAngle = r.getOr<float>(0);
    } else if ((s.flags & kFinalTarget) != 0u) {
        s.finalTarget = r.getOr<std::uint64_t>(0);
    } else if ((s.flags & kFinalPoint) != 0u) {
        s.finalPoint = readVec3(r);
    }
    s.timePassed = r.getOr<std::uint32_t>(0);
    s.duration = r.getOr<std::uint32_t>(0);
    s.id = r.getOr<std::uint32_t>(0);
    s.durationMod = r.getOr<float>(0);
    s.durationModNext = r.getOr<float>(0);
    s.verticalAcceleration = r.getOr<float>(0);
    s.effectStartTime = r.getOr<std::uint32_t>(0);
    const auto count = r.getOr<std::uint32_t>(0);
    if (count > 0x10000 || count * 12ull > r.remaining()) {
        r.skip(r.remaining() + 1); // poison the reader
        return s;
    }
    s.points.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        s.points.push_back(readVec3(r));
    }
    s.mode = r.getOr<std::uint8_t>(0);
    s.finalDestination = readVec3(r);
    return s;
}

namespace {

MovementBlock readMovementBlock(core::ByteReader& r) {
    using namespace update_flag;
    MovementBlock b;
    b.updateFlags = r.getOr<std::uint16_t>(0);
    const auto f = b.updateFlags;
    if ((f & Living) != 0) {
        b.movement = readMovementInfo(r);
        for (std::size_t i = 0; i < net::MoveSpeeds::kCount; ++i) {
            b.speeds.setAt(i, r.getOr<float>(0));
        }
        if ((b.movement->flags & movement_flag::SplineEnabled) != 0u) {
            b.spline = readSpline(r);
        }
    } else if ((f & Position) != 0) {
        b.positionTransportGuid = readPackedGuid(r);
        b.position = readVec3(r);
        b.transportOffset = readVec3(r);
        b.orientation = r.getOr<float>(0);
        b.corpseOrientation = r.getOr<float>(0);
    } else if ((f & StationaryPosition) != 0) {
        b.position = readVec3(r);
        b.orientation = r.getOr<float>(0);
    }
    if ((f & Unknown) != 0) {
        b.unknown = r.getOr<std::uint32_t>(0);
    }
    if ((f & LowGuid) != 0) {
        b.lowGuid = r.getOr<std::uint32_t>(0);
    }
    if ((f & HasTarget) != 0) {
        b.target = readPackedGuid(r);
    }
    if ((f & Transport) != 0) {
        b.transportTime = r.getOr<std::uint32_t>(0);
    }
    if ((f & Vehicle) != 0) {
        b.vehicleId = r.getOr<std::uint32_t>(0);
        b.vehicleFacing = r.getOr<float>(0);
    }
    if ((f & Rotation) != 0) {
        b.rotation = r.getOr<std::uint64_t>(0);
    }
    return b;
}

// u8 maskBlocks, u32 mask[maskBlocks], then one u32 per set bit in index order.
ValuesUpdate readValues(core::ByteReader& r) {
    ValuesUpdate out;
    const auto blocks = r.getOr<std::uint8_t>(0);
    std::vector<std::uint32_t> mask(blocks);
    for (auto& m : mask) {
        m = r.getOr<std::uint32_t>(0);
    }
    for (std::size_t b = 0; b < mask.size(); ++b) {
        for (auto bits = mask[b]; bits != 0u; bits &= bits - 1) {
            const auto index = static_cast<std::uint16_t>(b * 32 + static_cast<std::size_t>(std::countr_zero(bits)));
            out.emplace_back(index, r.getOr<std::uint32_t>(0));
        }
    }
    return out;
}

} // namespace

std::expected<std::vector<UpdateBlock>, std::string> parseUpdateObject(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.getOr<std::uint32_t>(0);
    std::vector<UpdateBlock> blocks;
    for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
        UpdateBlock b;
        const auto rawType = r.getOr<std::uint8_t>(0xFF);
        if (rawType > 5) {
            return std::unexpected(std::format("block {}: unknown update type {}", i, rawType));
        }
        b.type = static_cast<UpdateType>(rawType);
        switch (b.type) {
        case UpdateType::Values:
            b.guid = readPackedGuid(r);
            b.values = readValues(r);
            break;
        case UpdateType::Movement:
            b.guid = readPackedGuid(r);
            b.movement = readMovementBlock(r);
            break;
        case UpdateType::CreateObject:
        case UpdateType::CreateObject2:
            b.guid = readPackedGuid(r);
            b.objectType = static_cast<ObjectTypeId>(r.getOr<std::uint8_t>(0));
            b.movement = readMovementBlock(r);
            b.values = readValues(r);
            break;
        case UpdateType::OutOfRange:
        case UpdateType::NearObjects: {
            const auto n = r.getOr<std::uint32_t>(0);
            if (n > r.remaining()) {
                return std::unexpected(std::format("block {}: bad guid count {}", i, n));
            }
            for (std::uint32_t k = 0; k < n; ++k) {
                b.guids.push_back(readPackedGuid(r));
            }
            break;
        }
        }
        if (!r.ok()) {
            return std::unexpected(std::format("block {} (type {}) is truncated", i, rawType));
        }
        blocks.push_back(std::move(b));
    }
    if (!r.ok()) {
        return std::unexpected("truncated update object");
    }
    if (r.remaining() != 0) {
        return std::unexpected(std::format("{} trailing bytes after {} blocks", r.remaining(), count));
    }
    return blocks;
}

std::expected<std::vector<std::uint8_t>, std::string> inflateUpdateObject(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto size = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("bad compressed update size");
    }
    return inflateExact(payload.subspan(4), size, 16UZ * 1024 * 1024);
}

std::expected<std::vector<UpdateBlock>, std::string> parseUpdatePacket(std::uint32_t op,
                                                                       std::span<const std::uint8_t> payload) {
    if (op != opcode::SMSG_COMPRESSED_UPDATE_OBJECT) {
        return parseUpdateObject(payload);
    }
    auto inflated = inflateUpdateObject(payload);
    if (!inflated) {
        return std::unexpected(std::format("inflate: {}", inflated.error()));
    }
    return parseUpdateObject(*inflated);
}

Quaternion unpackRotation(std::uint64_t packed) {
    const auto field = [&](int shift, int bits) {
        const auto raw = static_cast<std::int64_t>(packed << (64 - shift - bits)) >> (64 - bits); // sign-extend
        return static_cast<float>(raw);
    };
    Quaternion q;
    q.x = field(42, 22) / 2097152.0f; // 2^21
    q.y = field(21, 21) / 1048576.0f; // 2^20
    q.z = field(0, 21) / 1048576.0f;
    q.w = std::sqrt(std::max(0.0f, 1.0f - q.x * q.x - q.y * q.y - q.z * q.z));
    return q;
}

std::uint64_t packRotation(const Quaternion& q) {
    const float sign = q.w >= 0 ? 1.0f : -1.0f; // as the client: w >= 0, so it can be implied
    const auto x = static_cast<std::int64_t>(std::lround(q.x * sign * 2097152.0f));
    const auto y = static_cast<std::int64_t>(std::lround(q.y * sign * 1048576.0f));
    const auto z = static_cast<std::int64_t>(std::lround(q.z * sign * 1048576.0f));
    return (static_cast<std::uint64_t>(x) << 42) | ((static_cast<std::uint64_t>(y) & 0x1FFFFF) << 21) |
           (static_cast<std::uint64_t>(z) & 0x1FFFFF);
}

} // namespace ow::net
