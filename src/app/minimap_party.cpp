#include "ow/app/minimap_party.hpp"

#include "ow/client/session.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/group.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/unit.hpp"

namespace ow::app {

std::vector<ui::MinimapBlip> partyMinimapBlips(client::Session& session, const db::Database* db, std::uint32_t now) {
    namespace ms = net::member_stat;
    std::vector<ui::MinimapBlip> blips;
    const auto areas = db != nullptr ? db->table<db::schema::AreaTable>() : std::unexpected(std::string());
    for (const net::PartyMember& member : session.partyMembers()) {
        if (member.empty() || member.guid == session.playerGuid()) {
            continue;
        }
        if (const auto* object = session.objects().find(member.guid); object != nullptr && object::isUnit(*object)) {
            const auto at = object->estimate(now).position;
            blips.push_back(ui::MinimapBlip{
                .world = {at.x, at.y},
                .icon = ui::minimapPartyBlipIcon(object->byte(net::uf::UNIT_FIELD_BYTES_0, 1)),
                // The client reads the name from the blip record's guids (0x0057C720); the group packet's name stays
                // alive with the session's member list for as long as this frame's view is used.
                .name = member.name,
            });
            continue;
        }
        const auto* stats = session.partyMemberStats(member.guid);
        if (stats == nullptr || !areas || (stats->status & ms::StatusOnline) == 0 ||
            (stats->status & ms::StatusFromMask) != 0) {
            continue;
        }
        const auto area = areas->get().find(stats->zone);
        if (!area || area->getUInt32(db::schema::AreaTable::kContinentId) != session.mapId()) {
            continue;
        }
        const auto* name = session.playerName(member.guid);
        blips.push_back(ui::MinimapBlip{
            .world = {static_cast<double>(stats->x), static_cast<double>(stats->y)},
            .icon = ui::minimapPartyBlipIcon(name != nullptr && name->found ? name->cls : 0),
            .name = member.name,
        });
    }
    return blips;
}

} // namespace ow::app
