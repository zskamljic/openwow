#pragma once

// The Minimap frame's map (T-0340, docs/re/minimap.md): the terrain tiles of the 2x2 ADT block around the player
// (ui::minimapBlock), through the minimap's mask, tinted by the world's light, drawn into the frame's rect where the
// draw list puts it (after the frame's BACKGROUND layer; orig: CGMinimapFrame's draw 0x00581E80), then the player's
// arrow, a centre-anchored texture turned with the facing (orig: 0x0057C6A0 / 0x00483120). rotateMinimap turns
// the whole view (T-0426). Indoors the WMO's own tiles instead (T-0528, T-0650); the remaining blip sources are not
// drawn yet; the blips drawn here are also hit-tested for tooltips (orig: 0x0057C720, T-0494; docs/re/minimap.md).

#include "ow/app/minimap_indoor.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/minimap.hpp"
#include "ow/world/wmo_minimap.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace ow::gx {
class Device;
}
namespace ow::vfs {
class FileSystem;
}
namespace ow::ui {
struct DrawItem;
}

namespace ow::app {

class IconCache;

// Where the map is looked at from this frame: the host's player and the light the world was drawn with.
struct MinimapView {
    std::string_view mapDirectory; // Map.dbc's ("Azeroth"); must stay alive until the draw
    glm::dvec3 position{0.0};      // the player, world coordinates
    float facing = 0.0f;           // the player's facing, radians; turns the arrow (orig: this+0x2A4)
    glm::vec3 ambient{0.0f};       // LightIntBand 1
    glm::vec3 direct{0.0f};        // LightIntBand 0
    // Party/raid class blips, rebuilt each frame (T-0425); their positions are world coordinates.
    std::vector<ui::MinimapBlip> blips;
    // Static POIs (T-0527, MinimapPois): a blip on the map (0x00581E80), a ring arrow beyond it (0x0057D860).
    // Non-owning; the host keeps them for the frame. Tracked objects (0x00580380): the client's object-info arrays
    // (0x00BF80BC) are not filled yet (docs/re/minimap.md).
    std::span<const ui::MinimapPoi> pois;
    // Indoors (T-0528; orig: 0x00D39434): the WMO's tiles around the player and the inside zoom's radius, instead of
    // the map's.
    bool indoors = false;
    float indoorRadius = 0.0f;
    std::vector<world::WmoMinimapTile> indoorTiles;
    std::vector<ui::MinimapBlip> trackedBlips;
    // The WMO group the indoor rule was last worked out for, and its answer (minimapIndoorRule; looked up again only
    // when the group changes).
    std::optional<world::WmoAreaLink> indoorLink;
    MinimapIndoorRule indoorRule;
};

class MinimapMap {
public:
    // All three are non-owning and must outlive the map. Reads Textures\Minimap\md5translate.trs (orig: at world
    // load, 0x007F6540); without it no tile is drawn.
    MinimapMap(const gx::Device& device, const vfs::FileSystem& fs, ui::Draw2d& draw);

    // This frame's view, before the UI is drawn; nullptr draws no map (no player yet). The host owns it and keeps
    // it alive until the next setView, so its vectors can be refilled instead of copied every frame.
    void setView(const MinimapView* view) noexcept { m_view = view; }
    [[nodiscard]] const MinimapView* view() const noexcept { return m_view; }
    [[nodiscard]] float facing() const { return m_view != nullptr ? m_view->facing : 0.0f; }
    // Draws the map of `item` (a DrawItem::minimap) into `pixels`, at `zoom`, through `mask`, then the arrow from
    // `playerTexture` (both images from `masks`), turned with `facing`.
    void paint(const ui::DrawItem& item, const ui::Rect& pixels, int zoom, std::string_view mask,
               std::string_view playerTexture, float facing, bool rotate, IconCache& masks);

private:
    // One of the four tiles' textures (orig: the tile slots at 0x00BEBB10, +0x90): which tile it holds, and the
    // Draw2d image it is in (replaced when the slot takes another tile).
    struct Slot {
        std::string directory;
        int col = -1, row = -1;
        ui::ImageId image = 0; // the slot's Draw2d image, made on its first tile
        bool loaded = false;   // the tile's texture is in `image`
        bool wanted = false;   // this frame's block shows it
    };
    // The image showing (col, row), loading it into a slot the block no longer shows; 0 when the tile has no texture.
    ui::ImageId tile(std::string_view directory, int col, int row);

    const gx::Device* m_device;
    const vfs::FileSystem* m_fs;
    ui::Draw2d* m_draw;
    ui::MinimapTextures m_textures;
    std::array<Slot, 4> m_slots;
    const MinimapView* m_view = nullptr; // non-owning; filled in place by the host (T-0537)
    // The indoor map (orig: 0x00581290 into the 256x256 MinimapRenderTarget, shown by 0x00581740): each tile's quad
    // through the mask, untinted, the half-texel-inset UVs of 0x0057E7F0.
    void paintIndoorTiles(const MinimapView& view, const ui::Rect& pixels, float radius, float alpha, float facing,
                          bool rotate, IconCache& masks, ui::ImageId maskImage);
    void paintOverlays(const MinimapView& view, const ui::Rect& pixels, float w, float radius, float alpha,
                       float facing, bool rotate, IconCache& masks);
    std::vector<ui::MinimapBlip> m_poiBlips; // draw()'s, reused each frame
};

} // namespace ow::app
