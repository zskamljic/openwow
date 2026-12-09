#pragma once

// Per-instance look of an M2: textures for its replaceable texture types and which skin sections
// (geosets) are drawn. Characters and creatures fill this in (character.hpp); doodads have none.

#include "ow/world/texture_ref.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ow::world {

// Character geoset groups (a skin section id is group * 100 + value). The names follow what each
// group is used for in CCharacterComponent (docs/re/character.md, "Geosets").
enum class GeosetGroup : std::uint8_t {
    Body = 0,        // 0 plus the hair geoset (GeosetSelection::hair)
    FacialHair1 = 1, // CharacterFacialHairStyles geoset 0
    FacialHair2 = 2, // ... geoset 2
    FacialHair3 = 3, // ... geoset 1
    Gloves = 4,
    Boots = 5,
    Ears = 7,
    Sleeves = 8,
    Kneepads = 9,
    Undershirt = 10, // the shirt's second geoset group, under a doublet
    Pants = 11,
    Tabard = 12,
    Robe = 13, // the skirt of a robe or kilt
    Cape = 15,
    FacialExtra1 = 16, // CharacterFacialHairStyles geoset 3
    FacialExtra2 = 17, // ... geoset 4
    Belt = 18,
};

// Visible geosets of a character. A skin section id is group * 100 + value; per group one value
// is shown. Group 0 always shows 0 (the body) plus the hair geoset.
struct GeosetSelection {
    std::array<std::uint16_t, 32> values{}; // by group; 0 = nothing from that group
    std::uint16_t hair = 1;

    std::uint16_t& operator[](GeosetGroup g) { return values[std::to_underlying(g)]; }
    std::uint16_t operator[](GeosetGroup g) const { return values[std::to_underlying(g)]; }

    [[nodiscard]] bool visible(std::uint16_t sectionId) const {
        const auto group = sectionId / 100u;
        const auto value = sectionId % 100u;
        if (group == 0) {
            return value == 0 || value == hair;
        }
        return group < values.size() && values[group] != 0 && value == values[group];
    }
    // Naked character: no gloves/boots/sleeves/..., ears shown (702), legs 1301, no cape.
    static GeosetSelection naked();
};

// M2 texture types (M2Texture::type) that are replaced per instance.
enum class TextureType : std::uint8_t {
    Filename = 0,
    Body = 1,       // composited character skin
    ObjectSkin = 2, // capes and item models (helm, shoulders, weapons)
    Hair = 6,
    SkinExtra = 8, // fur etc. (CharSections skin texture 2)
    Monster1 = 11, // CreatureDisplayInfo texture variations
    Monster2 = 12,
    Monster3 = 13,
    ItemIcon = 14, // the UI's item animations (orig: Model:ReplaceIconTexture 0x00961120)
};

// An image for one replaceable texture type of a model (World::addModel).
struct ReplacedTexture {
    TextureType type = TextureType::Filename;
    std::string path; // a .blp path
};

struct ModelAppearance {
    static constexpr std::size_t kTypes = 16;
    std::array<std::uint32_t, kTypes> textures{}; // TextureCache slot per texture type; 0 = not set
    std::vector<TextureRef> held;                 // keeps those slots
    std::optional<GeosetSelection> geosets;       // nullopt = draw every section
};

} // namespace ow::world
