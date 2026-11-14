/// @file session_equipment_set_test.cpp
/// The equipment manager's packets (T-0434; EquipmentManager.cpp: 0x005AF490 the list, 0x005AF6C0 saved, 0x005AF710 the
/// use's result, 0x005ADE50 / 0x005AE260 / 0x005ADA20 what the client sends). The layouts are net/equipment_set.hpp's.

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/equipment_set.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;
using ow::net::EquipmentSetRecord;
using Items = std::array<std::uint64_t, ow::net::kEquipmentSetSlots>;

namespace {

void writeSet(ow::core::ByteWriter& w, const EquipmentSetRecord& set) {
    ow::net::writePackedGuid(w, set.guid);
    w.put(set.index);
    w.cstring(set.name);
    w.cstring(set.icon);
    for (const std::uint64_t item : set.items) {
        ow::net::writePackedGuid(w, item);
    }
}

std::vector<std::uint8_t> list(const std::vector<EquipmentSetRecord>& sets, std::uint32_t count) {
    ow::core::ByteWriter w;
    w.put(count);
    for (const auto& s : sets) {
        writeSet(w, s);
    }
    return std::move(w).data();
}

EquipmentSetRecord set(std::uint64_t guid, std::uint32_t index, std::string name) {
    EquipmentSetRecord s;
    s.guid = guid;
    s.index = index;
    s.name = std::move(name);
    s.icon = "INV_Sword_04";
    s.items[0] = 0x4000000000000010ULL;
    s.items[1] = ow::net::kIgnoredSlot;
    return s;
}

std::vector<std::uint8_t> saved(std::uint32_t index, std::uint64_t guid) {
    ow::core::ByteWriter w;
    w.put(index);
    ow::net::writePackedGuid(w, guid);
    return std::move(w).data();
}

} // namespace

TEST_CASE("net: the equipment set packets") {
    auto a = set(0x30, 2, "Tank");
    const auto parsed = ow::net::parseEquipmentSetList(list({a}, 1));
    CHECK_FALSE(parsed.past);
    REQUIRE(parsed.sets.size() == 1);
    CHECK(parsed.sets[0].guid == 0x30);
    CHECK(parsed.sets[0].index == 2);
    CHECK(parsed.sets[0].name == "Tank");
    CHECK(parsed.sets[0].icon == "INV_Sword_04");
    CHECK(parsed.sets[0].items[0] == 0x4000000000000010ULL);
    CHECK(parsed.sets[0].items[1] == 1);
    CHECK(parsed.sets[0].items[18] == 0);

    // A count past what the packet holds: the client reads zeros (and at most ten sets).
    const auto truncated = ow::net::parseEquipmentSetList(list({a}, 40));
    CHECK(truncated.past);
    CHECK(truncated.sets.size() == 10);
    CHECK(truncated.sets[1].name.empty());

    // A name with no room for its terminator in the 0x80 buffer leaves the reader past the end.
    a.name = std::string(0x80, 'x');
    const auto longName = ow::net::parseEquipmentSetList(list({a}, 1));
    CHECK(longName.past);
    CHECK(longName.sets[0].name.empty());

    // CMSG_EQUIPMENT_SET_USE: 19 x (packed guid, bag, slot). An ignored slot is guid 1: mask 0x01, byte 0x01.
    std::array<ow::net::EquipmentSetUseSlot, 19> slots{};
    slots[0] = {.item = 0x0102, .bag = 255, .slot = 23};
    slots[1] = {.item = 0, .bag = 0, .slot = 0};
    const auto use = ow::net::buildEquipmentSetUse(slots);
    REQUIRE(use.size() == 5 + 3 + (17 * 4));
    CHECK(std::vector(use.begin(), use.begin() + 8) ==
          std::vector<std::uint8_t>{0x03, 0x02, 0x01, 255, 23, 0x00, 0, 0});
    CHECK(std::vector(use.begin() + 8, use.begin() + 12) == std::vector<std::uint8_t>{0x01, 0x01, 0, 0});
}

TEST_CASE("session: the equipment set list (0x005AF490)") {
    SessionFixture f;
    const auto& session = f.session();
    CHECK_FALSE(session.equipmentSetsReceived());

    f.deliver(opcode::SMSG_EQUIPMENT_SET_LIST, list({set(0x30, 2, "Tank"), set(0x31, 0, "Heal")}, 2));
    REQUIRE(session.equipmentSets().size() == 2);
    CHECK(session.equipmentSetsReceived());
    CHECK(session.equipmentSets()[0].name == "Tank"); // the packet's order, not the index's
    CHECK(session.equipmentSets()[1].index == 0);

    // As many sets as we keep: the client skips the packet whole.
    f.deliver(opcode::SMSG_EQUIPMENT_SET_LIST, list({set(0x40, 5, "A"), set(0x41, 6, "B")}, 2));
    CHECK(session.equipmentSets()[0].name == "Tank");

    // Any other count replaces the list.
    f.deliver(opcode::SMSG_EQUIPMENT_SET_LIST, list({set(0x40, 5, "PvP")}, 1));
    REQUIRE(session.equipmentSets().size() == 1);
    CHECK(session.equipmentSets()[0].name == "PvP");
}

TEST_CASE("session: saving, renaming and deleting a set") {
    SessionFixture f;
    auto& session = f.session();
    using Save = ow::client::Session::EquipmentSetSave;
    f.deliver(opcode::SMSG_EQUIPMENT_SET_LIST, list({set(0x30, 0, "Tank")}, 1));
    f.transport().clearSent();

    Items items{};
    items[4] = 0x4000000000000077ULL;
    items[5] = ow::net::kIgnoredSlot;
    CHECK(session.saveEquipmentSet("Heal", "Spell_Holy_Heal", items) == Save::Sent);
    REQUIRE(session.equipmentSets().size() == 2);
    const auto& heal = session.equipmentSets()[1];
    CHECK(heal.index == 1); // the first index no set has (0x005AE530)
    CHECK(heal.guid == 0);
    CHECK(heal.unsaved);
    auto sent = f.sent(opcode::CMSG_EQUIPMENT_SET_SAVE);
    REQUIRE(sent.size() == 1);
    EquipmentSetRecord expected;
    expected.index = 1;
    expected.name = "Heal";
    expected.icon = "Spell_Holy_Heal";
    expected.items = items;
    CHECK(sent[0] == ow::net::buildEquipmentSetSave(expected));

    // Until the server's SMSG_EQUIPMENT_SET_SAVED the client sends nothing for it again (+0x230).
    f.transport().clearSent();
    CHECK(session.saveEquipmentSet("Heal", "Spell_Holy_Heal", items) == Save::Held);
    CHECK(f.sent(opcode::CMSG_EQUIPMENT_SET_SAVE).empty());
    f.deliver(opcode::SMSG_EQUIPMENT_SET_SAVED, saved(1, 0x55));
    CHECK(session.equipmentSets()[1].guid == 0x55);
    CHECK_FALSE(session.equipmentSets()[1].unsaved);

    // A rename to a name taken does nothing; to a free one renames and saves.
    CHECK_FALSE(session.renameEquipmentSet("Heal", "Tank", items).has_value());
    CHECK(session.renameEquipmentSet("Heal", "Holy", items) == Save::Sent);
    CHECK(session.equipmentSets()[1].name == "Holy");
    CHECK(f.sent(opcode::CMSG_EQUIPMENT_SET_SAVE).size() == 1);

    // A delete clears the action slots holding the set and sends its guid.
    session.setActionButton(7, 0x20000001);
    session.setActionButton(8, 0x20000000);
    f.transport().clearSent();
    CHECK(session.deleteEquipmentSet("Holy"));
    CHECK(session.spells().actionBar()[7] == 0);
    CHECK(session.spells().actionBar()[8] == 0x20000000);
    CHECK(f.sent(opcode::CMSG_SET_ACTION_BUTTON).size() == 1);
    REQUIRE(f.sent(opcode::CMSG_DELETEEQUIPMENT_SET).size() == 1);
    CHECK(f.sent(opcode::CMSG_DELETEEQUIPMENT_SET)[0] == std::vector<std::uint8_t>{0x01, 0x55});
    CHECK(session.equipmentSets().size() == 1);
    CHECK_FALSE(session.deleteEquipmentSet("Holy"));

    // Saved with guid 0: the set is dropped.
    f.deliver(opcode::SMSG_EQUIPMENT_SET_SAVED, saved(0, 0));
    CHECK(session.equipmentSets().empty());
}

TEST_CASE("session: ten sets at most") {
    SessionFixture f;
    auto& session = f.session();
    using Save = ow::client::Session::EquipmentSetSave;
    for (int i = 0; i < 10; ++i) {
        CHECK(session.saveEquipmentSet("S" + std::to_string(i), "I", Items{}) == Save::Sent);
    }
    CHECK(session.saveEquipmentSet("S10", "I", Items{}) == Save::Refused);
    CHECK(session.equipmentSets().size() == 10);
}

TEST_CASE("session: a set's use and its answer (0x005AF710)") {
    SessionFixture f;
    auto& session = f.session();
    f.deliver(opcode::SMSG_EQUIPMENT_SET_LIST, list({set(0x30, 3, "Tank")}, 1));
    f.transport().clearSent();
    session.useEquipmentSet(3, {});
    CHECK(session.equipmentSetUsePending());
    CHECK(f.sent(opcode::CMSG_EQUIPMENT_SET_USE).size() == 1);
    f.deliver(opcode::SMSG_EQUIPMENT_SET_USE_RESULT, {0x04});
    CHECK_FALSE(session.equipmentSetUsePending());
    auto results = session.takeEquipmentSwapResults();
    REQUIRE(results.size() == 1);
    CHECK(results[0].result == 4);
    CHECK(results[0].name == "Tank");
    // An answer with nothing pending looks up index 0 (0x00C1E958 is 0 then): no set has it.
    f.deliver(opcode::SMSG_EQUIPMENT_SET_USE_RESULT, {0x00});
    results = session.takeEquipmentSwapResults();
    REQUIRE(results.size() == 1);
    CHECK_FALSE(results[0].name.has_value());
}
