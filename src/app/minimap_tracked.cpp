#include "ow/app/minimap_tracked.hpp"

#include "ow/client/session.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/unit_names.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace ow::app {

namespace {

namespace uf = net::uf;

// The ObjectIcons cells the visitor files an object under (0x0057F7F0's ESI, disassembly 0x0057F8CC..0x0057FABC).
constexpr int kCellCreatureHostilePlayer = 2;
constexpr int kCellCreatureOtherTeam = 3;
constexpr int kCellCreatureOurTeam = 4;
constexpr int kCellCreatureHostile = 5;
constexpr int kCellCreatureNeutral = 6;
constexpr int kCellCreatureFriendly = 7;
constexpr int kCellResource = 8;
constexpr int kCellQuestAvailable = 9;
constexpr int kCellQuestReward = 10;
constexpr int kCellQuestAvailableRepeatable = 11;
constexpr int kCellOurs = 15;

// The quest giver's status (orig: the object's +0x90, SMSG_QUESTGIVER_STATUS): 10 reward, 8 available, 7 available and
// repeatable. 2 and 4 (low level) need the "low level quests" tracking (0x0057BF30, the tracking menu), not done.
std::optional<int> questCell(std::uint8_t status) {
    switch (status) {
    case 10: return kCellQuestReward;
    case 8: return kCellQuestAvailable;
    case 7: return kCellQuestAvailableRepeatable;
    default: return std::nullopt;
    }
}

// The race's side (orig: 0x006D6E90: ChrRaces' FactionID -> FactionTemplate's group: 0x4 -> 0, 0x2 -> 1, else -1).
int team(const db::Database* db, const object::Object& player) {
    const auto races = db != nullptr ? db->table<db::schema::ChrRaces>() : std::unexpected(std::string());
    const auto templates = db != nullptr ? db->table<db::schema::FactionTemplate>() : std::unexpected(std::string());
    if (!races || !templates) {
        return -1;
    }
    const auto race = races->get().find(player.byte(uf::UNIT_FIELD_BYTES_0, 0));
    const auto faction = race ? templates->get().find(race->getUInt32(db::schema::ChrRaces::kFactionId)) : std::nullopt;
    if (!faction) {
        return -1;
    }
    const std::uint32_t group = faction->getUInt32(db::schema::FactionTemplate::kFactionGroup);
    if ((group & 4U) != 0) {
        return 0;
    }
    return (group & 2U) != 0 ? 1 : -1;
}

// orig: 0x006DCA00 (TrackCreatures): not with BYTES_1's untrackable flag (byte 2, 0x4); a unit of UNIT_DYNAMIC_FLAGS
// 0x2 (tracked, Hunter's Mark), or a stealthed one (byte 2, 0x2) while PLAYER_FIELD_BYTES has 0x2 (track stealthed), or
// one whose creature type's bit (type - 1) PLAYER_TRACK_CREATURES has. Not done: its first test, the unit's vtable
// +0x128.
bool tracksCreature(const ui::GameWorld& world, const object::Object& me, const object::Object& unit) {
    const std::uint8_t visibility = unit.byte(uf::UNIT_FIELD_BYTES_1, 2);
    if ((visibility & object::kVisFlagUntrackable) != 0) {
        return false;
    }
    if ((unit.u32(uf::UNIT_DYNAMIC_FLAGS) & 0x2U) != 0 ||
        ((visibility & object::kVisFlagCreep) != 0 && (me.byte(uf::PLAYER_FIELD_BYTES, 0) & 0x2U) != 0)) {
        return true;
    }
    const std::uint32_t type = ui::creatureType(world, unit);
    return type != 0 && type <= 32 && (me.u32(uf::PLAYER_TRACK_CREATURES) & (1U << (type - 1))) != 0;
}

// orig: 0x006DCA90 (TrackResources) for a game object: a fishing hole (type 25), or one the usable test passes
// (0x0070BA00 -> 0x007112A0: our reaction to it at least 2, GAMEOBJECT_FLAGS without 0x11, not locked 0x4 unless
// GAMEOBJECT_DYNAMIC has 0x1, GAMEOBJECT_DYNAMIC without 0x4); then its lock (Lock.dbc through the type's lock data
// field, 0x0070EF30 / 0x00746190) has a skill key (type 2) whose index's bit (index - 1) PLAYER_TRACK_RESOURCES has.
// Not done: the usable test's +0xBC 0x100000 and the creator-only property (0x00710410).
bool tracksResource(client::Session& session, const ui::GameWorld& world, const db::Database* db,
                    const object::Object& me, const object::Object& go) {
    constexpr std::uint8_t kFishingHole = 25;
    const std::uint8_t type = go.byte(uf::GAMEOBJECT_BYTES_1, 1);
    if (type != kFishingHole) {
        const std::uint32_t flags = go.u32(uf::GAMEOBJECT_FLAGS);
        const std::uint32_t dynamic = go.u32(uf::GAMEOBJECT_DYNAMIC) & 0xFFFFU;
        const bool locked = (flags & 0x4U) != 0 && (dynamic & 0x1U) == 0;
        if (world.reaction(go, me) < 2 || (flags & 0x11U) != 0 || (dynamic & 0x4U) != 0 || locked) {
            return false;
        }
    }
    // The lock's data field per type (0x00A36F34 property 4): door and button 1, fishing hole 4, chest, quest giver,
    // trap, goober, area damage, camera, flag stand and flag drop 0.
    std::optional<std::size_t> field;
    switch (type) {
    case 0:
    case 1: field = 1; break;
    case 25: field = 4; break;
    case 2:
    case 3:
    case 6:
    case 10:
    case 12:
    case 13:
    case 24:
    case 26: field = 0; break;
    default: return false;
    }
    const auto* stats = session.gameObjectStats(go.u32(uf::OBJECT_FIELD_ENTRY), go.guid());
    const auto locks = db != nullptr ? db->table<db::schema::Lock>() : std::unexpected(std::string());
    const auto lock = stats != nullptr && locks ? locks->get().find(stats->data.at(*field)) : std::nullopt;
    if (!lock) {
        return false;
    }
    const std::uint32_t tracked = me.u32(uf::PLAYER_TRACK_RESOURCES);
    for (std::uint32_t k = 0; k < 8; ++k) {
        const std::uint32_t keyType = lock->getUInt32(db::schema::Lock::kType0 + (k * 4));
        const std::uint32_t index = lock->getUInt32(db::schema::Lock::kIndex0 + (k * 4));
        if (keyType == 2 && index >= 1 && index <= 32 && (tracked & (1U << (index - 1))) != 0) {
            return true;
        }
    }
    return false;
}

// The unit branch of 0x0057F7F0 (types 9 and 0x19; a party or raid member is the party blips', 0x005129F0/0x00512A00).
std::optional<int> unitCell(const client::Session& session, const ui::GameWorld& world, const db::Database* db,
                            const object::Object& me, const object::Object& unit, int ourTeam) {
    const std::uint64_t ours = session.playerGuid();
    const std::uint64_t charmer = unit.u64(uf::UNIT_FIELD_CHARMEDBY);
    if ((charmer != 0 ? charmer : unit.u64(uf::UNIT_FIELD_SUMMONEDBY)) == ours) {
        return kCellOurs;
    }
    if (static_cast<std::int32_t>(unit.u32(uf::UNIT_FIELD_HEALTH)) < 1) {
        // orig: 0x00715E30: a dead creature whose template's type flags have 0x80 is still kept.
        const auto* name = world.creature(unit);
        if (name == nullptr || (name->typeFlags & 0x80U) == 0) {
            return std::nullopt;
        }
    }
    if (const auto cell = questCell(session.questGiverStatus(unit.guid()))) {
        return cell;
    }
    if (!tracksCreature(world, me, unit)) {
        return std::nullopt;
    }
    if (unit.type() == net::ObjectTypeId::Player) {
        if (world.canAttack(me, unit)) {
            return kCellCreatureHostilePlayer;
        }
        return team(db, unit) == ourTeam ? kCellCreatureOurTeam : kCellCreatureOtherTeam;
    }
    const int reaction = world.reaction(unit, me);
    if (reaction >= 4) {
        return kCellCreatureFriendly;
    }
    return reaction > 1 ? kCellCreatureNeutral : kCellCreatureHostile;
}

// orig: the tracking menu's three static modes (DAT_00BEBA64 / FUN_0057E070): type 1 marks NPCs whose
// UNIT_NPC_FLAGS match the record's flag (0x0071ACF0), type 2 marks game objects whose type matches (0x0070F850),
// and type 3 marks low-level quest givers (0x0057BF30; quest status 2/4). Not done: unit field +0x94 (cell 13),
// the transport and indoor-group split into the dimmed source 1 (0x0077F090 / 0x0077F160), and the vehicles the
// draw adds itself.
std::optional<int> trackedObjectCell(client::Session& session, const ui::GameWorld& world, const db::Database* db,
                                     const object::Object& me, const object::Object& o, int ourTeam,
                                     std::span<const net::PartyMember> party,
                                     const std::optional<ui::GameWorld::TrackingSelection>& tracking) {
    const std::uint8_t status = session.questGiverStatus(o.guid());
    const bool trivialQuest = tracking && tracking->type == 3 && (status == 2 || status == 4);
    if (o.type() == net::ObjectTypeId::GameObject) {
        if (const auto quest = questCell(status)) {
            return quest;
        }
        if (trivialQuest) {
            return kCellQuestAvailable; // low-level quest, shown by "TrivialQuests" tracking
        }
        if (tracking && tracking->type == 2 && tracking->value == o.byte(uf::GAMEOBJECT_BYTES_1, 1)) {
            return kCellResource; // orig: 0x0070F850 files matching game objects under the resource cell
        }
        if (tracksResource(session, world, db, me, o)) {
            return kCellResource;
        }
        return std::nullopt;
    }
    if (!object::isUnit(o)) {
        return std::nullopt;
    }
    const bool member = std::ranges::any_of(party, [&](const net::PartyMember& m) { return m.guid == o.guid(); });
    if (member) {
        return std::nullopt;
    }
    if (trivialQuest) {
        return kCellQuestAvailable;
    }
    if (tracking && tracking->type == 1 && (o.u32(uf::UNIT_NPC_FLAGS) & tracking->value) != 0) {
        // orig: 0x0071ACF0 - NPC tracking files a unit whose NPC flags match the selected record under ESI=8,
        // the same ObjectIcons cell as resources (not the friendly-creature cell 7).
        return kCellResource;
    }
    return unitCell(session, world, db, me, o, ourTeam);
}

} // namespace

void trackedMinimapBlips(client::Session& session, const ui::GameWorld& world, const db::Database* db,
                         std::vector<ui::MinimapBlip>& out) {
    out.clear();
    const object::Object* me = session.objects().find(session.playerGuid());
    if (me == nullptr) {
        return;
    }
    const auto tracking = world.trackingSelection();
    const auto party = world.partyMembers();
    // Our race and faction are the same for every blip: read the two DBCs once, not once per tracked player.
    const int ourTeam = team(db, *me);
    session.objects().forEach([&](const object::Object& o) {
        if (o.guid() == me->guid()) {
            return;
        }
        const auto cell = trackedObjectCell(session, world, db, *me, o, ourTeam, party, tracking);
        if (!cell) {
            return;
        }
        const auto& at = o.position();
        out.push_back(ui::MinimapBlip{.world = {at.x, at.y}, .icon = *cell - 2, .brightness = 1.0f, .name = {}});
    });
}

} // namespace ow::app
