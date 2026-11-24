#pragma once

// The minimap's tracked objects (T-0527, docs/re/minimap.md "Tracked objects").

#include "ow/ui/minimap.hpp"

#include <vector>

namespace ow::client {
class Session;
}
namespace ow::db {
class Database;
}
namespace ow::ui {
class GameWorld;
}

namespace ow::app {

// orig: the object visitor 0x0057F7F0 that CGMinimapFrame_Draw (0x00581E80) runs over what we see, into the 14
// ObjectIcons arrays 0x00BF80B8 + cell * 0x10 drawn by 0x00580380. `out` gets one blip per object kept, `icon` the
// array (ObjectIcons cell - 2). Range is left to the draw (the visitor's 0.8 radii are the blips' own cut). `db` may be
// null (no Lock.dbc: no tracked resources).
void trackedMinimapBlips(client::Session& session, const ui::GameWorld& world, const db::Database* db,
                         std::vector<ui::MinimapBlip>& out);

} // namespace ow::app
