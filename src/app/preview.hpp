#pragma once

// The character select screen's 3D model (T-0119): the selected character from SMSG_CHAR_ENUM,
// standing in a world::World of its own with no map, sky or terrain, so the front end's clear colour
// is the backdrop. A stand-in like the rest of screens.hpp: the original draws the character in the
// race's glue background model (Interface\Glues\Models\UI_<race>) through GlueXML's model frame,
// which is T-0114's to reproduce.

#include "ow/gx/renderer.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/world/camera.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>

namespace ow::db {
class Database;
}
namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class World;
}

namespace ow::app {

class CharacterPreview {
public:
    // `device`, `fs` and `db` must outlive the preview.
    static std::expected<std::unique_ptr<CharacterPreview>, std::string>
    create(const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs, const db::Database& db);
    ~CharacterPreview();
    CharacterPreview(const CharacterPreview&) = delete;
    CharacterPreview& operator=(const CharacterPreview&) = delete;

    // Shows `c` (or nothing). Rebuilds the model only when the character changes; a model that fails
    // to build is logged and leaves the stage empty.
    void show(const net::CharacterInfo* c);
    // Turns the model by `radians` (dragging with the mouse, like the original's rotate buttons).
    void turn(float radians);
    // Draws the model so it stands in the horizontal band [left, right) of the frame (fractions of
    // its width), feet near the bottom. Call before the 2D overlay.
    void draw(const gx::FrameContext& frame, float left, float right);

private:
    explicit CharacterPreview(std::unique_ptr<world::World> world);

    std::unique_ptr<world::World> m_world;
    std::optional<std::uint64_t> m_shown; // guid of the character on stage
    std::uint32_t m_unit = 0;
    float m_height = 2.0f; // the model's collision height, for framing
    float m_scale = 1.0f;
    float m_orientation = 0.0f; // relative to facing the camera
};

} // namespace ow::app
