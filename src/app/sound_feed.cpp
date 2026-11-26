/// @file sound_feed.cpp
/// The area and screen effect sounds into the sound system (sound_feed.hpp).

#include "ow/app/sound_feed.hpp"

#include "ow/app/screen_effect.hpp"
#include "ow/sound/sound_system.hpp"
#include "ow/world/world.hpp"

namespace ow::app {

std::optional<std::uint32_t> SoundFeed::update(sound::SoundSystem& sound, const db::Database& db,
                                               const world::World& world, const glm::dvec3& player, std::uint32_t mapId,
                                               std::uint32_t screenEffect) {
    const auto row = screenEffectRow(db, screenEffect);
    sound.setScreenEffectSounds(row ? row->ambience : 0, row ? row->music : 0);
    // orig: 0x006D7BB0: every tenth frame (the counter goes up to 9, then back by 9).
    if (m_frames + 1 <= 9) {
        ++m_frames;
        return std::nullopt;
    }
    m_frames -= 9;
    std::optional<sound::WmoAreaKey> wmo;
    if (const auto link = world.wmoAreaLink(player)) {
        wmo = sound::WmoAreaKey{
            .wmoId = link->wmoId,
            .nameSet = link->nameSet,
            .groupId = link->groupId,
            .interior = link->interior,
        };
    }
    // orig: 0x0077FA00 drops a segment from just above the player to the WMO or the terrain; the WMO group the
    // player links to and the terrain chunk under it stand in for that (a WMO's area wins when it names one).
    const auto area = sound::areaUnderPlayer(db, mapId, wmo, world.terrainAreaId(player.x, player.y));
    sound.setAreaSounds(sound::areaSounds(db, area, wmo));
    return area;
}

} // namespace ow::app
