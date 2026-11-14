#include "ow/net/equipment_set.hpp"

#include "lenient_reader.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"

#include <algorithm>
#include <utility>

namespace ow::net {

EquipmentSetList parseEquipmentSetList(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    EquipmentSetList list;
    list.count = r.read<std::uint32_t>();
    // orig: 0x005AF490 reads min(count, 10) sets; the eleventh ends the read.
    const std::size_t n = std::min<std::size_t>(list.count, kMaxEquipmentSets);
    list.sets.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        EquipmentSetRecord set;
        set.guid = r.packedGuid();
        set.index = r.read<std::uint32_t>();
        set.name = r.string(kEquipmentSetNameSize);
        set.icon = r.string(kEquipmentSetIconSize);
        for (auto& item : set.items) {
            item = r.packedGuid();
        }
        list.sets.push_back(std::move(set));
    }
    list.past = r.past();
    return list;
}

EquipmentSetSaved parseEquipmentSetSaved(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    EquipmentSetSaved saved;
    saved.index = r.read<std::uint32_t>();
    saved.guid = r.packedGuid();
    return saved;
}

std::uint8_t parseEquipmentSetUseResult(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    return r.read<std::uint8_t>();
}

std::vector<std::uint8_t> buildEquipmentSetSave(const EquipmentSetRecord& set) {
    core::ByteWriter w;
    writePackedGuid(w, set.guid);
    w.put(set.index);
    w.cstring(set.name);
    w.cstring(set.icon);
    for (const std::uint64_t item : set.items) {
        writePackedGuid(w, item);
    }
    return std::move(w).data();
}

std::vector<std::uint8_t> buildDeleteEquipmentSet(std::uint64_t guid) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildEquipmentSetUse(const std::array<EquipmentSetUseSlot, kEquipmentSetSlots>& slots) {
    core::ByteWriter w;
    for (const auto& s : slots) {
        writePackedGuid(w, s.item);
        w.put(s.bag);
        w.put(s.slot);
    }
    return std::move(w).data();
}

} // namespace ow::net
