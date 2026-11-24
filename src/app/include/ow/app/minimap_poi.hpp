#pragma once

// The minimap's static POIs (T-0527, docs/re/minimap.md "Static POIs"): AreaPOI.dbc's rows of our map.

#include "ow/ui/minimap.hpp"

#include <array>
#include <cstdint>
#include <flat_map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace ow::client {
class Session;
}
namespace ow::db {
class Database;
}

namespace ow::app {

// orig: Minimap_WorldInit 0x007F6730 lists AreaPOI.dbc's rows whose ContinentID is the map and whose flags have 0x1,
// walking the table from its last row; each frame 0x007F44A0 hides a row whose WorldStateID is set but whose world
// state is 0, and 0x00581E80 picks its icon by that state's value. After the rows come four dynamic slots (0x00D39490,
// stride 0x58): 2 our corpse and 3 the spirit healer we were released to (`Dynamic`); 0 (the quest log's selected
// quest, 0x007F4930) and 1 (SMSG_GOSSIP_POI, 0x007F4870) are not done.
class MinimapPois {
public:
    // This frame's POIs for `mapId` (rows read again when the map changes); `states` the world states we know.
    // Non-owning: valid until the next call. `db` may be null (none).
    // The dynamic slots' places on our map, nullopt for an empty slot.
    struct Dynamic {
        std::optional<glm::dvec2> corpse, spiritHealer;
    };
    std::span<const ui::MinimapPoi> update(const db::Database* db, std::uint32_t mapId,
                                           const std::flat_map<std::uint32_t, std::uint32_t>& states,
                                           const Dynamic& dynamic = {});

private:
    struct Row {
        glm::dvec2 world{};
        int importance = 0;
        std::array<int, 9> icons{};
        std::uint32_t flags = 0, worldState = 0;
        std::string name;
    };
    std::vector<Row> m_rows;
    std::vector<ui::MinimapPoi> m_pois; // reused each frame
    std::uint32_t m_mapId = 0xFFFFFFFF;
};

// The corpse and spirit healer slots from what the session knows (orig: 0x00523DB0 from MSG_CORPSE_QUERY: our corpse
// when the answer found one on our map; 0x0051F690 from Player_OnGhostChanged: the release place
// (SMSG_DEATH_RELEASE_LOC) while we are a ghost, on our map).
[[nodiscard]] MinimapPois::Dynamic minimapDynamicPois(const client::Session& session);

} // namespace ow::app
