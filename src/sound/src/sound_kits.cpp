/// @file sound_kits.cpp
/// SoundEntries.dbc and the client's file pick (sound_kits.hpp; docs/re/sound.md).

#include "ow/sound/sound_kits.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

namespace ow::sound {

namespace sch = db::schema;

// orig: 0x004CBAC0 with mode 2 and no forced index. `tries` is the function's refill counter: the first empty bag
// refills from the weights and keeps the last pick out; a second refill lets the last pick in again; a third gives
// up (no file).
std::optional<std::size_t> pickKitFile(SoundKit& kit, std::mt19937& random) {
    const auto count = static_cast<std::int32_t>(kit.files.size());
    if (count <= 0) {
        return std::nullopt;
    }
    if (count == 1) {
        kit.last = 0;
        return 0;
    }
    for (int tries = 0;; ++tries) {
        if (tries == 2) {
            kit.last = -1;
        } else if (tries > 2) {
            return std::nullopt;
        }
        std::int64_t sum = 0;
        for (std::int32_t i = 0; i < count; ++i) {
            if (i != kit.last) {
                sum += kit.remaining[static_cast<std::size_t>(i)];
            }
        }
        if (sum > 0) {
            std::int64_t r = std::uniform_int_distribution<std::int64_t>(0, sum - 1)(random);
            for (std::int32_t i = 0; i < count; ++i) {
                if (i == kit.last) {
                    continue;
                }
                r -= kit.remaining[static_cast<std::size_t>(i)];
                if (r < 0) {
                    --kit.remaining[static_cast<std::size_t>(i)];
                    kit.last = i;
                    return static_cast<std::size_t>(i);
                }
            }
            return std::nullopt; // unreachable: r < sum
        }
        for (std::int32_t i = 0; i < count; ++i) {
            kit.remaining[static_cast<std::size_t>(i)] = static_cast<std::int32_t>(kit.weights[static_cast<std::size_t>(i)]);
        }
    }
}

SoundKits::SoundKits(const db::Database& db) {
    const auto table = db.table<sch::SoundEntries>();
    if (!table) {
        log::warn("sound: no SoundEntries.dbc: {}", table.error());
        return;
    }
    for (const auto& row : table->get()) {
        SoundKit kit;
        kit.id = row.getUInt32(sch::SoundEntries::kId);
        kit.type = row.getUInt32(sch::SoundEntries::kSoundType);
        kit.name = std::string(row.getString(sch::SoundEntries::kName));
        const auto dir = row.getString(sch::SoundEntries::kDirectory);
        // The files that have a name, in order: the runtime kit's paths (+4..) and count (+0x40); how the client
        // builds them from the row (0x004CC180's table) was not decompiled.
        for (std::size_t i = 0; i < kit.weights.size(); ++i) {
            const auto file = row.getString(sch::SoundEntries::kFile0 + (i * 4));
            if (file.empty()) {
                continue;
            }
            const auto at = kit.files.size();
            kit.files.push_back(dir.empty() ? std::string(file) : std::string(dir) + "\\" + std::string(file));
            kit.weights[at] = row.getUInt32(sch::SoundEntries::kFreq0 + (i * 4));
            kit.remaining[at] = static_cast<std::int32_t>(kit.weights[at]);
        }
        kit.volume = row.getFloat(sch::SoundEntries::kVolume);
        kit.flags = row.getUInt32(sch::SoundEntries::kFlags);
        kit.minDistance = row.getFloat(sch::SoundEntries::kMinDistance);
        kit.distanceCutoff = row.getFloat(sch::SoundEntries::kDistanceCutoff);
        if (!kit.name.empty()) {
            m_names.try_emplace(kit.name, kit.id);
        }
        const auto id = kit.id;
        m_kits.insert_or_assign(id, std::move(kit));
    }
}

SoundKit* SoundKits::find(std::uint32_t id) {
    const auto it = m_kits.find(id);
    return it == m_kits.end() ? nullptr : &it->second;
}

std::uint32_t SoundKits::idByName(std::string_view name) const {
    const auto it = m_names.find(name);
    return it == m_names.end() ? 0 : it->second;
}

} // namespace ow::sound
