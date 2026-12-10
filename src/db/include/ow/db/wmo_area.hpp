#pragma once

// WMOAreaTable lookups shared by the modules that key on a WMO group (sound, minimap).

#include "ow/db/database.hpp"

#include <cstdint>
#include <optional>

namespace ow::db {

// The WMOAreaTable row with this WMO id, nameSet and group id (-1: the WMO's own row), nullopt when none has them
// (orig: WmoAreaTable_FindRow 0x00990560, which compares fields 1..3).
[[nodiscard]] std::optional<RecordView> wmoAreaRow(const Database& db, std::uint32_t wmoId, std::uint32_t nameSet,
                                                   std::int32_t groupId);

} // namespace ow::db
