#pragma once

// ADT liquids (MH2O): rivers, lakes, ocean, magma and slime surfaces. Original counterpart:
// CChunkLiquid plus Liquid::CMaterialWater / CMaterialMagma (docs/re/liquids.md).
//
// Per tile: one vertex buffer with every liquid instance's surface (positions relative to the
// tile origin) and one draw per liquid type. Water is coloured by the zone light's river/ocean
// close/far colours and LightParams' shallow/deep alpha, blended by the per-vertex depth;
// magma and slime are their texture only. Textures are LiquidType's animated "%d" sequence.

#include "ow/formats/adt.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

// LiquidType.dbc, the parts we use.
struct LiquidTypes {
    enum class Kind : std::uint8_t { Water = 0, Ocean = 1, Magma = 2, Slime = 3 };
    struct Type {
        Kind kind = Kind::Water;
        std::string texture;          // printf pattern, e.g. XTextures\river\lake_a.%d.blp
        float textureScale = 1.0f;    // float 0
        float textureRotation = 0.0f; // float 1 (degrees)
        std::uint32_t periodMs = 1250; // int 1: one pass through the animation frames
    };
    std::unordered_map<std::uint32_t, Type> types;

    static std::optional<LiquidTypes> load(const vfs::FileSystem& fs);
    // The client falls back to water for unknown types ("Liquid type [%d] not found").
    const Type& find(std::uint32_t id) const;
};

class LiquidRenderer {
public:
    LiquidRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                   const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat, LiquidTypes types);
    ~LiquidRenderer();

    void addTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader);
    // `timeMs` drives the texture animation; `light` gives the water colours.
    void draw(const gx::FrameContext& frame, const Camera& camera, const LightState& light, std::uint64_t timeMs) const;

    std::size_t tileCount() const { return m_tiles.size(); }

private:
    struct Animation {
        std::vector<std::uint32_t> frames; // texture slots
        std::uint32_t periodMs = 1250;
    };
    struct Tile;
    const Animation& animation(std::uint32_t typeId, gx::Uploader& uploader);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    LiquidTypes m_types;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::unordered_map<std::uint32_t, Animation> m_animations; // by LiquidType id
    std::vector<std::unique_ptr<Tile>> m_tiles;
};

} // namespace ow::world
