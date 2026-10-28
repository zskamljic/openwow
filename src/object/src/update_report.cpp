#include "ow/object/update_report.hpp"

#include "ow/net/update_fields.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace ow::object {
namespace {

// One watched field of a report line.
constexpr ReportField tracked(std::uint16_t index, std::uint8_t words, std::string_view label, ReportValue how) {
    return ReportField{
        .index = index,
        .words = words,
        .label = label,
        .how = how,
    };
}

// The fields each object type reports (`owtool pkt objects`: "a few fields by type").
constexpr std::array kUnitFields{
    tracked(net::uf::UNIT_FIELD_DISPLAYID, 1, "display", ReportValue::Number),
    tracked(net::uf::UNIT_FIELD_HEALTH, 1, "health", ReportValue::Number),
    tracked(net::uf::UNIT_FIELD_BYTES_1, 1, "stand", ReportValue::StandState),
};

constexpr std::array kPlayerFields{
    tracked(net::uf::UNIT_FIELD_DISPLAYID, 1, "display", ReportValue::Number),
    tracked(net::uf::UNIT_FIELD_HEALTH, 1, "health", ReportValue::Number),
    tracked(net::uf::UNIT_FIELD_BYTES_1, 1, "stand", ReportValue::StandState),
    tracked(net::uf::UNIT_FIELD_BYTES_0, 1, "race/class", ReportValue::RaceClass),
};

// GAMEOBJECT_BYTES_1 byte 0 is the state (0 active, 1 closed, 2 destroyed - src/app/online.cpp).
constexpr std::array kGameObjectFields{
    tracked(net::uf::GAMEOBJECT_DISPLAYID, 1, "display", ReportValue::Number),
    tracked(net::uf::GAMEOBJECT_BYTES_1, 1, "state", ReportValue::Byte0),
};

constexpr std::array kCorpseFields{
    tracked(net::uf::CORPSE_FIELD_OWNER, 2, "owner", ReportValue::Guid),
    tracked(net::uf::CORPSE_FIELD_DISPLAY_ID, 1, "display", ReportValue::Number),
    tracked(net::uf::CORPSE_FIELD_FLAGS, 1, "flags", ReportValue::CorpseFlags),
};

// Nothing to watch on the types the task does not name (items, containers, dynamic objects): the
// creation line still carries their guid, type and position.
std::span<const ReportField> fieldsOf(ObjectTypeId type) {
    switch (type) {
    case ObjectTypeId::Unit: return kUnitFields;
    case ObjectTypeId::Player: return kPlayerFields;
    case ObjectTypeId::GameObject: return kGameObjectFields;
    case ObjectTypeId::Corpse: return kCorpseFields;
    default: return {};
    }
}

std::string_view nameOf(ObjectTypeId type) {
    switch (type) {
    case ObjectTypeId::Object: return "object";
    case ObjectTypeId::Item: return "item";
    case ObjectTypeId::Container: return "container";
    case ObjectTypeId::Unit: return "unit";
    case ObjectTypeId::Player: return "player";
    case ObjectTypeId::GameObject: return "gameobject";
    case ObjectTypeId::DynamicObject: return "dynamicobject";
    case ObjectTypeId::Corpse: return "corpse";
    }
    return "object";
}

// UNIT_FIELD_BYTES_1 byte 0 (docs/re/stand-state.md).
constexpr std::array<std::string_view, 10> kStandStates = {
    "stand", "sit", "chair", "sleep", "chair-low", "chair-mid", "chair-high", "dead", "kneel", "submerged",
};

constexpr std::uint32_t kCorpseBones = 0x01; // CORPSE_FLAG_BONES (docs/protocol/update-fields.md)

std::string valueOf(const ReportField& field, const Object& object) {
    switch (field.how) {
    case ReportValue::Number: return std::format("{}", object.u32(field.index));
    case ReportValue::Byte0: return std::format("{}", object.byte(field.index, 0));
    case ReportValue::Guid: return std::format("{:#x}", object.u64(field.index));
    case ReportValue::StandState: {
        const auto state = object.byte(field.index, 0);
        if (state < kStandStates.size()) {
            return std::string(kStandStates[state]);
        }
        return std::format("{}", state);
    }
    case ReportValue::RaceClass: return std::format("{}/{}", object.byte(field.index, 0), object.byte(field.index, 1));
    case ReportValue::CorpseFlags: {
        const auto flags = object.u32(field.index);
        return std::format("{:#x}{}", flags, (flags & kCorpseBones) != 0 ? " bones" : "");
    }
    }
    return std::format("{}", object.u32(field.index)); // gcc's -Wreturn-type: the enum may hold another value
}

// The `create` line: guid, type, where it is (when the block says), then every watched field.
std::string createLine(const net::UpdateBlock& block, const Object& object, std::span<const ReportField> fields) {
    std::string line = std::format("{:#018x} create {}", block.guid, nameOf(block.objectType));
    const bool placed =
        block.movement.has_value() && (block.movement->movement.has_value() || block.movement->position.has_value());
    if (placed) {
        const auto at = object.position();
        line += std::format(" at ({:.1f}, {:.1f}, {:.1f})", at.x, at.y, at.z);
    }
    for (const auto& field : fields) {
        line += std::format(" {}={}", field.label, valueOf(field, object));
    }
    return line;
}

} // namespace

std::vector<std::string> ObjectReport::apply(std::span<const net::UpdateBlock> blocks) {
    std::vector<std::string> lines;
    for (const auto& block : blocks) {
        if (block.type == net::UpdateType::CreateObject || block.type == net::UpdateType::CreateObject2) {
            Object object(block.guid, block.objectType);
            object.applyValues(block.values);
            if (block.movement.has_value()) {
                object.applyMovement(*block.movement, 0);
            }
            const auto fields = fieldsOf(block.objectType);
            lines.push_back(createLine(block, object, fields));
            m_entries.insert_or_assign(block.guid, Entry{.object = std::move(object), .fields = fields});
            continue;
        }
        if (block.type != net::UpdateType::Values) {
            continue;
        }
        const auto entry = m_entries.find(block.guid);
        if (entry == m_entries.end()) {
            continue; // created before the capture: nothing to update it against
        }
        entry->second.object.applyValues(block.values);
        for (const auto& field : entry->second.fields) {
            // A guid spans two words: any of them changing is this field's update.
            const bool touched = std::ranges::any_of(block.values, [&](const auto& changed) {
                return changed.first >= field.index &&
                       changed.first < static_cast<std::uint16_t>(field.index + field.words);
            });
            if (!touched) {
                continue;
            }
            lines.push_back(
                std::format("{:#018x} update {}={}", block.guid, field.label, valueOf(field, entry->second.object)));
        }
    }
    return lines;
}

} // namespace ow::object
