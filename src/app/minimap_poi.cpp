#include "ow/app/minimap_poi.hpp"

#include "ow/client/session.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <algorithm>

namespace ow::app {

std::span<const ui::MinimapPoi> MinimapPois::update(const db::Database* db, std::uint32_t mapId,
                                                    const std::flat_map<std::uint32_t, std::uint32_t>& states,
                                                    const Dynamic& dynamic) {
    using P = db::schema::AreaPOI;
    constexpr std::uint32_t kListed = 0x1;
    constexpr std::uint32_t kBlip = 0x2;
    constexpr std::uint32_t kIndoors = 0x100;
    if (mapId != m_mapId) {
        m_mapId = mapId;
        m_rows.clear();
        const auto table = db != nullptr ? db->table<P>() : std::unexpected(std::string());
        if (table) {
            const auto* file = table->get().file();
            for (std::uint32_t i = file->recordCount(); i-- > 0;) { // orig: 0x007F6730 walks from the last row
                const auto r = file->record(i);
                if (r.getUInt32(P::kContinentId) != mapId || (r.getUInt32(P::kFlags) & kListed) == 0) {
                    continue;
                }
                Row row{
                    .world = {r.getFloat(P::kX), r.getFloat(P::kY)},
                    .importance = r.getInt32(P::kImportance),
                    .icons = {},
                    .flags = r.getUInt32(P::kFlags),
                    .worldState = r.getUInt32(P::kWorldStateId),
                    .name = std::string(r.getLocString(P::kName)),
                };
                for (std::size_t k = 0; k < row.icons.size(); ++k) {
                    row.icons.at(k) = r.getInt32(static_cast<std::uint32_t>(P::kIcon0 + (k * 4)));
                }
                m_rows.push_back(std::move(row));
            }
        }
        m_pois.reserve(m_rows.size() + 2);
    }
    m_pois.clear();
    for (const Row& row : m_rows) {
        const auto state = states.find(row.worldState);
        const std::uint32_t value = state != states.end() ? state->second : 0;
        if (row.worldState != 0 && value == 0) {
            continue; // orig: 0x007F44A0: FUN_00548D10(+0x50) == 0 hides it
        }
        const auto cell = std::clamp(static_cast<int>(value) - 1, 0, 8);
        m_pois.push_back(ui::MinimapPoi{
            .world = row.world,
            .importance = row.importance,
            .icon = row.icons.at(static_cast<std::size_t>(cell)),
            .blip = (row.flags & kBlip) != 0,
            .indoors = (row.flags & kIndoors) != 0,
            .name = row.name,
        });
    }
    // orig: 0x007F4990 (our corpse: icon 8, importance -1, flag 0x2, "CORPSE_RED") and 0x007F4A00 (the spirit healer:
    // the same, "SPIRIT_HEALER_RELEASE_RED"); a slot at (0, 0) is empty (0x007F44A0). The corpse's arrow comes at any
    // distance and is drawn indoors; the tooltip names are not given yet.
    constexpr int kTombstone = 8;
    if (dynamic.corpse) {
        m_pois.push_back(ui::MinimapPoi{
            .world = *dynamic.corpse,
            .importance = -1,
            .icon = kTombstone,
            .blip = true,
            .indoors = true,
            .name = {},
            .arrowType = 2,
            .anyDistance = true,
        });
    }
    if (dynamic.spiritHealer) {
        m_pois.push_back(ui::MinimapPoi{
            .world = *dynamic.spiritHealer,
            .importance = -1,
            .icon = kTombstone,
            .blip = true,
            .indoors = false,
            .name = {},
            .arrowType = 3,
            .anyDistance = false,
        });
    }
    return m_pois;
}

MinimapPois::Dynamic minimapDynamicPois(const client::Session& session) {
    MinimapPois::Dynamic out;
    const auto& death = session.deathState();
    if (const auto& q = death.corpseQuery; q && q->found && q->map == session.mapId()) {
        out.corpse = glm::dvec2(q->x, q->y);
    }
    if (const auto& r = death.releaseLocation; r && session.ghost() && r->map == session.mapId()) {
        out.spiritHealer = glm::dvec2(r->x, r->y);
    }
    return out;
}

} // namespace ow::app
