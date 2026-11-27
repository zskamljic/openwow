#pragma once

// The minimap's party members (T-0516, docs/re/minimap.md "Party and raid blips").

#include "ow/ui/minimap.hpp"

#include <cstdint>
#include <vector>

namespace ow::client {
class Session;
}
namespace ow::db {
class Database;
}

namespace ow::app {

// orig: Minimap_FillPartyRaidRecord 0x007F3F40 for the four party slots (FUN_007F4320): a member we have is placed
// where its object is, with its class byte; one out of sight where SMSG_PARTY_MEMBER_STATS last put it (the record's
// i16 x, y), when its zone is on our map (AreaTable's ContinentID), it is online (status 0x1) and not flagged 0x20,
// with the class from the name cache. Members beyond 0.8 radii are drawn as ring arrows by MinimapMap (T-0493). Not
// done: the raid records (0x00BF8398) and the vehicle-passenger skips. `db` may be null (no AreaTable: out of sight
// members are left out).
// `out` is cleared and refilled so its capacity survives between frames (T-0537).
void partyMinimapBlips(client::Session& session, const db::Database* db, std::uint32_t now,
                       std::vector<ui::MinimapBlip>& out);

} // namespace ow::app
