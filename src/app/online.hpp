#pragma once

// Glue between the game session (ow::client) and the rendered world (ow::world): which map to
// load, what our character looks like, and keeping a world unit for every unit and player the
// object manager knows about.

#include "ow/client/movement_sender.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/world/character.hpp"
#include "ow/world/player.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class World;
}

namespace ow::app {

// Map.dbc: the directory under World\Maps for a map id.
std::optional<std::string> mapDirectory(const vfs::FileSystem& fs, std::uint32_t mapId);

world::CharacterAppearance appearanceOf(const net::CharacterInfo& c);

// The player controller's state in network terms.
client::MoverState moverState(const world::PlayerController& player);

// Spawns, moves, animates and removes world units for the remote units and players in the object
// manager (everything but `self`, which the player controller draws).
class UnitPresenter {
public:
    void sync(const object::ObjectManager& objects, world::World& world, std::uint64_t self, std::uint32_t now);
    // The world was recreated (map change): every unit id is gone.
    void clear() { m_units.clear(); }
    std::size_t count() const { return m_units.size(); }

private:
    struct Shown {
        std::uint32_t unit = 0; // 0: the model failed; don't retry until the look changes
        std::uint64_t lookKey = 0;
        float lookScale = 1.0f;
        std::uint16_t animation = 0xFFFF;
        bool seen = false;
    };
    std::unordered_map<std::uint64_t, Shown> m_units; // by GUID
};

} // namespace ow::app
