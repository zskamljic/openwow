#pragma once

// What the world tells the sound system (T-0127; docs/re/sound.md "Zone sounds"): every tenth frame the area under
// the player and its sounds (orig: 0x006D7BB0 counts the frames, then 0x0078F020), and the screen effect's
// ambience and music when the effect changes (CGWorldFrame_SetScreenEffect 0x004F7020 -> 0x004C8FA0).

#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>

namespace ow::db {
class Database;
}
namespace ow::sound {
class SoundSystem;
}
namespace ow::world {
class World;
}

namespace ow::app {

class SoundFeed {
public:
    // Returns the area id found on this tenth-frame tick (orig: 0x006D7BB0 -> 0x0078F020 -> 0x0077FA00), so the
    // zone text can follow it too (T-0542); nullopt on the other nine frames.
    [[nodiscard]] std::optional<std::uint32_t> update(sound::SoundSystem& sound, const db::Database& db,
                                                      const world::World& world, const glm::dvec3& player,
                                                      std::uint32_t mapId, std::uint32_t screenEffect);

private:
    int m_frames = 0; // 0x00C9EC68
};

} // namespace ow::app
