/// @file equipment_sets.cpp
/// The equipment manager's sets (T-0434; orig: EquipmentManager.cpp; docs/re/equipment-sets.md).

#include "ow/client/session.hpp"

#include "ow/core/log.hpp"
#include "ow/net/equipment_set.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/spell.hpp"

#include <algorithm>
#include <ranges>

namespace ow::client {

namespace opcode = net::opcode;

namespace {

// orig: 0x005AE600 / 0x005AE490: SStrNCmp, so the name's case counts.
auto byName(std::string_view name) {
    return [name](const net::EquipmentSetRecord& set) { return set.name == name; };
}

// The client's buffers: 0x80 for the name, 0x100 for the icon (ConsoleVar_StrCopyBounded keeps what fits).
std::string bounded(std::string_view text, std::size_t size) { return std::string(text.substr(0, size - 1)); }

} // namespace

// orig: 0x005AF490. A list that has as many sets as we keep, once one has come, is skipped whole (the client moves its
// read pointer to the end); any other replaces ours, at most ten sets. No event.
void Session::onEquipmentSetList(const net::WorldPacket& p, std::uint32_t /*now*/) {
    auto list = net::parseEquipmentSetList(p.payload);
    if (list.past) {
        log::warn("session: the equipment set list ends early ({} bytes for {} sets): the rest read as zero",
                  p.payload.size(), list.count);
    }
    if (m_equipmentSetsReceived && list.count == m_equipmentSets.size()) {
        log::debug("session: equipment set list of {} skipped (as many as we have)", list.count);
        return;
    }
    m_equipmentSets = std::move(list.sets);
    m_equipmentSetsReceived = true;
    log::debug("session: {} equipment sets", m_equipmentSets.size());
}

// orig: 0x005AF6C0 -> 0x005AE760: the set with that index gets its guid; guid 0 drops it.
void Session::onEquipmentSetSaved(const net::WorldPacket& p, std::uint32_t /*now*/) {
    const auto saved = net::parseEquipmentSetSaved(p.payload);
    const auto it = std::ranges::find(m_equipmentSets, saved.index, &net::EquipmentSetRecord::index);
    if (it == m_equipmentSets.end()) {
        return;
    }
    if (saved.guid != 0) {
        it->guid = saved.guid;
        it->unsaved = false;
    } else {
        m_equipmentSets.erase(it);
    }
    log::debug("session: equipment set {} saved as {:#x}", saved.index, saved.guid);
}

// orig: 0x005AF710: the use is over; the UI fires EQUIPMENT_SWAP_FINISHED with the set's name as it is now.
void Session::onEquipmentSetUseResult(const net::WorldPacket& p, std::uint32_t /*now*/) {
    const std::uint8_t result = net::parseEquipmentSetUseResult(p.payload);
    EquipmentSwapResult r{.result = result, .name = std::nullopt};
    const auto it = std::ranges::find(m_equipmentSets, m_equipmentSetUse.value_or(0), &net::EquipmentSetRecord::index);
    if (it != m_equipmentSets.end()) {
        r.name = it->name;
    }
    m_equipmentSetUse.reset();
    m_swapResults.push_back(std::move(r));
    log::debug("session: equipment set use result {}", result);
}

// orig: 0x005ADE50. Nothing while the set waits for its SMSG_EQUIPMENT_SET_SAVED (+0x230); else the items taken
// and CMSG_EQUIPMENT_SET_SAVE sent. The caller has copied the name and icon in already. Not done: the client needs
// the player's object here (the UI only saves with one).
Session::EquipmentSetSave Session::sendEquipmentSet(net::EquipmentSetRecord& set,
                                                    const std::array<std::uint64_t, net::kEquipmentSetSlots>& items) {
    if (set.unsaved) {
        return EquipmentSetSave::Held;
    }
    set.items = items;
    send(opcode::CMSG_EQUIPMENT_SET_SAVE, net::buildEquipmentSetSave(set));
    log::debug("session: equipment set {} \"{}\" saved ({:#x})", set.index, set.name, set.guid);
    return EquipmentSetSave::Sent;
}

Session::EquipmentSetSave Session::saveEquipmentSet(std::string_view name, std::string_view icon,
                                                    const std::array<std::uint64_t, net::kEquipmentSetSlots>& items) {
    if (const auto it = std::ranges::find_if(m_equipmentSets, byName(name)); it != m_equipmentSets.end()) {
        it->name = bounded(name, net::kEquipmentSetNameSize); // orig: 0x005AF8E0 -> 0x005ADE50 copies both first
        it->icon = bounded(icon, net::kEquipmentSetIconSize);
        return sendEquipmentSet(*it, items);
    }
    if (m_equipmentSets.size() >= net::kMaxEquipmentSets) {
        return EquipmentSetSave::Refused;
    }
    // orig: 0x005AE530: the first index 0..9 no set has.
    const auto free = std::ranges::find_if(std::views::iota(0U, static_cast<std::uint32_t>(net::kMaxEquipmentSets)),
                                           [this](std::uint32_t i) {
                                               return !std::ranges::contains(m_equipmentSets, i,
                                                                             &net::EquipmentSetRecord::index);
                                           });
    if (*free >= net::kMaxEquipmentSets) {
        return EquipmentSetSave::Refused;
    }
    net::EquipmentSetRecord set;
    set.index = *free;
    set.name = bounded(name, net::kEquipmentSetNameSize);
    set.icon = bounded(icon, net::kEquipmentSetIconSize);
    auto& added = m_equipmentSets.emplace_back(std::move(set));
    const auto sent = sendEquipmentSet(added, items);
    added.unsaved = true; // orig: 0x005AF7E0 marks it after the send
    return sent;
}

std::optional<Session::EquipmentSetSave>
Session::renameEquipmentSet(std::string_view oldName, std::string_view newName,
                            const std::array<std::uint64_t, net::kEquipmentSetSlots>& items) {
    const auto it = std::ranges::find_if(m_equipmentSets, byName(oldName));
    if (it == m_equipmentSets.end() || std::ranges::any_of(m_equipmentSets, byName(newName))) {
        return std::nullopt;
    }
    it->name = bounded(newName, net::kEquipmentSetNameSize);
    return sendEquipmentSet(*it, items);
}

bool Session::deleteEquipmentSet(std::string_view name) {
    const auto it = std::ranges::find_if(m_equipmentSets, byName(name));
    if (it == m_equipmentSets.end()) {
        return false;
    }
    // orig: 0x005AAE20 -> 0x005AAA90 for each slot of type 0x20 with the set's index. Not done: 0x005AAA90 clears
    // only while player +0x1954 is 0 (not read yet).
    const auto& bar = m_spells.actionBar();
    for (std::size_t slot = 0; slot < bar.size(); ++slot) {
        if (bar[slot] != 0 && net::isEquipmentSetAction(bar[slot]) && net::equipmentSetIndex(bar[slot]) == it->index) {
            setActionButton(static_cast<std::uint8_t>(slot), 0);
        }
    }
    const std::uint64_t guid = it->guid;
    log::debug("session: equipment set {} \"{}\" deleted ({:#x})", it->index, it->name, guid);
    m_equipmentSets.erase(it);
    send(opcode::CMSG_DELETEEQUIPMENT_SET, net::buildDeleteEquipmentSet(guid));
    return true;
}

void Session::useEquipmentSet(std::uint32_t index,
                              const std::array<net::EquipmentSetUseSlot, net::kEquipmentSetSlots>& slots) {
    send(opcode::CMSG_EQUIPMENT_SET_USE, net::buildEquipmentSetUse(slots));
    m_equipmentSetUse = index;
    log::debug("session: equipment set {} used", index);
}

} // namespace ow::client
