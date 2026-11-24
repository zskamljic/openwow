#include "ow/app/minimap_map.hpp"

#include "ow/app/icons.hpp"
#include "ow/app/targeting.hpp"
#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/gx/resources.hpp"
#include "ow/ui/frame_draw.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/textures.hpp"

#include <algorithm>
#include <span>
#include <string>

namespace ow::app {

namespace {

using BlipUv = std::array<glm::vec2, 4> (*)(int);

// The blip passes of CGMinimapFrame_Draw: POIs (0x00581E80), party/raid (0x0057FF70) and tracked objects
// (0x00580380). All use the same 0x00BF7FC8 corner offsets, world-to-view mapping and quad path, with a different
// atlas and UV table each.
void drawBlips(ui::Draw2d& draw, ui::ImageId image, const ui::Rect& pixels, float width, float radius,
               const glm::dvec2& center, float alpha, float facing, bool rotate, std::span<const ui::MinimapBlip> blips,
               BlipUv uv) {
    if (image == 0 || blips.empty()) {
        return;
    }
    const float size = width * ui::kMinimapBlipSize;
    for (const ui::MinimapBlip& blip : blips) {
        glm::vec2 at = ui::minimapBlipPosition(center, blip.world, radius);
        // The blip passes of 0x00581E80, 0x0057FF70 and 0x00580380 put the blip through the view matrix when
        // rotateMinimap is set (0x004C2300 with the rotated camera).
        if (rotate) {
            at = ui::minimapRotatePoint(at, facing);
        }
        if (at.x < 0.0f || at.x > 1.0f || at.y < 0.0f || at.y > 1.0f) {
            continue; // outside this zoom's square
        }
        const ui::Rect r{
            .x = pixels.x + width * at.x - size * 0.5f,
            .y = pixels.y + width * at.y - size * 0.5f,
            .w = size,
            .h = size,
        };
        draw.image(r, image, uv(blip.icon), {blip.brightness, blip.brightness, blip.brightness, alpha}, {});
    }
}

// The party/raid class-blip pass (0x0057FF70): members beyond 0.8 radii get a ring arrow instead (T-0493).
void drawPartyBlips(ui::Draw2d& draw, ui::ImageId image, const ui::Rect& pixels, float width, float radius,
                    const glm::dvec2& center, float alpha, float facing, bool rotate,
                    std::span<const ui::MinimapBlip> blips) {
    if (image == 0 || blips.empty()) {
        return;
    }
    const float size = width * ui::kMinimapBlipSize;
    for (const ui::MinimapBlip& blip : blips) {
        // 0x007F3F40 sets the record's outside flag at 0.8 radii; 0x0057FF70 then skips its class blip.
        if (glm::length(blip.world - center) > ui::kMinimapRingFrom * radius) {
            continue;
        }
        glm::vec2 at = ui::minimapBlipPosition(center, blip.world, radius);
        if (rotate) {
            at = ui::minimapRotatePoint(at, facing);
        }
        if (at.x < 0.0f || at.x > 1.0f || at.y < 0.0f || at.y > 1.0f) {
            continue;
        }
        const ui::Rect r{
            .x = pixels.x + width * at.x - size * 0.5f,
            .y = pixels.y + width * at.y - size * 0.5f,
            .w = size,
            .h = size,
        };
        draw.image(r, image, ui::minimapBlipUv(blip.icon), {blip.brightness, blip.brightness, blip.brightness, alpha},
                   {});
    }
}

// The party/raid group arrow pass of CGMinimapFrame_Draw (orig: 0x00580AE0 / 0x00580EC0): a member beyond
// 0.8 radii gets an arrow on the fixed ring, turned toward the member, instead of its class blip.
void drawGroupArrows(ui::Draw2d& draw, ui::ImageId image, const ui::Rect& pixels, float width, float radius,
                     const glm::dvec2& center, float alpha, float facing, bool rotate,
                     std::span<const ui::MinimapBlip> blips) {
    if (image == 0 || blips.empty()) {
        return;
    }
    const float size = width * ui::kMinimapRingArrowSize;
    for (const ui::MinimapBlip& blip : blips) {
        const glm::dvec2 delta = blip.world - center;
        const auto distance = static_cast<float>(glm::length(delta));
        if (distance <= ui::kMinimapRingFrom * radius) {
            continue;
        }
        // 0x007F3F40's angle is Math_AngleTo(player, member) (orig: 0x004F5130), in the world's x/y plane.
        float angle = angleTo({0.0f, 0.0f, 0.0f}, {static_cast<float>(delta.x), static_cast<float>(delta.y), 0.0f});
        // The ring pass at 0x00580AE0 subtracts the player's facing from this angle when rotateMinimap is set;
        // its position and UVs both use the adjusted angle, so the arrow stays aimed at its member.
        if (rotate) {
            angle -= facing;
        }
        const glm::vec2 at = ui::minimapRingArrowPosition(angle);
        const ui::Rect r{
            .x = pixels.x + width * at.x - size * 0.5f,
            .y = pixels.y + width * at.y - size * 0.5f,
            .w = size,
            .h = size,
        };
        draw.image(r, image, ui::minimapRingArrowUv(angle), {1.0f, 1.0f, 1.0f, alpha}, {});
    }
}

// 0x0057D860's texture by the arrow record's type: 2 the corpse's, -2 an AreaPOI's, else the guide arrow.
std::string_view poiArrowTexture(int type) {
    if (type == 2) {
        return "Interface\\Minimap\\Rotating-MinimapCorpseArrow";
    }
    return type == -2 ? "Interface\\Minimap\\Rotating-MinimapArrow" : "Interface\\Minimap\\Rotating-MinimapGuideArrow";
}

} // namespace

MinimapMap::MinimapMap(const gx::Device& device, const vfs::FileSystem& fs, ui::Draw2d& draw)
    : m_device(&device), m_fs(&fs), m_draw(&draw) {
    if (auto text = fs.read(ui::MinimapTextures::kTable)) {
        m_textures = ui::MinimapTextures::parse(core::asChars(*text));
        log::debug("minimap: {} tiles in md5translate", m_textures.size());
    } else {
        log::warn("minimap: {} not read: no terrain on the minimap", ui::MinimapTextures::kTable);
    }
}

ui::ImageId MinimapMap::tile(std::string_view directory, int col, int row) {
    const auto holds = [&](const Slot& slot) {
        return slot.col == col && slot.row == row && core::iequals(slot.directory, directory);
    };
    if (auto* it = std::ranges::find_if(m_slots, holds); it != m_slots.end()) {
        it->wanted = true;
        return it->loaded ? it->image : 0;
    }
    // A texture already in a slot stays there while the block still shows its tile (orig: 0x007F5760 moves it to
    // the tile's new slot); this one goes into a slot the block has left.
    auto* free = std::ranges::find_if(m_slots, [](const Slot& slot) { return !slot.wanted; });
    if (free == m_slots.end()) {
        return 0; // four tiles at most are asked for a frame
    }
    Slot& slot = *free;
    slot.directory = directory;
    slot.col = col;
    slot.row = row;
    slot.wanted = true;
    slot.loaded = false;
    const auto path = m_textures.tile(directory, col, row);
    if (!path) {
        log::debug("minimap: no texture for {} {} {} (MINIMAPCHUNKNOTFOUND)", directory, col, row);
        return 0;
    }
    gx::Uploader uploader(*m_device);
    auto image = world::loadBlpImage(*m_device, *m_fs, *path, uploader);
    if (!image) {
        log::warn("minimap: {}: {}", *path, image.error());
        return 0;
    }
    uploader.flush(); // before the end() that draws it
    if (slot.image == 0) {
        auto added = m_draw->addImage(std::move(*image));
        if (!added) {
            log::warn("minimap: {}: {}", *path, added.error());
            return 0;
        }
        slot.image = *added;
    } else if (auto replaced = m_draw->replaceImage(slot.image, std::move(*image)); !replaced) {
        log::warn("minimap: {}: {}", *path, replaced.error());
        return 0;
    }
    slot.loaded = true;
    return slot.image;
}

// The blip and arrow passes of CGMinimapFrame_Draw after the tiles, in its order (0x00581E80, docs/re/minimap.md).
void MinimapMap::paintOverlays(const MinimapView& view, const ui::Rect& pixels, float w, float radius, float alpha,
                               float facing, bool rotate, IconCache& masks) {
    // Static POIs are the first blip pass of CGMinimapFrame_Draw (0x00581E80), before party blips: those of flag 0x2
    // within 0.8 radii (0x007F44A0).
    m_poiBlips.clear();
    for (const ui::MinimapPoi& poi : view.pois) {
        if (poi.blip) {
            m_poiBlips.push_back(
                ui::MinimapBlip{.world = poi.world, .icon = poi.icon, .brightness = 1.0f, .name = poi.name});
        }
    }
    drawBlips(*m_draw, masks.get("Interface\\Minimap\\POIIcons"), pixels, w, radius, {view.position.x, view.position.y},
              alpha, facing, rotate, m_poiBlips, ui::minimapPoiBlipUv);

    // Party and raid members (orig: 0x0057FF70): class blips after the tiles, skipping those on the ring.
    drawPartyBlips(*m_draw, masks.get("Interface\\Minimap\\PartyRaidBlips"), pixels, w, radius,
                   {view.position.x, view.position.y}, alpha, facing, rotate, view.blips);

    // Tracked objects (orig: 0x00580380 with source 0 and 1) follow the party blips and precede the arrows; the
    // client's source-1 records are 0xB0/0xFF (MinimapBlip::brightness).
    drawBlips(*m_draw, masks.get("Interface\\Minimap\\ObjectIcons"), pixels, w, radius,
              {view.position.x, view.position.y}, alpha, facing, rotate, view.trackedBlips, ui::minimapTrackedBlipUv);

    // POI ring arrows (orig: 0x0057D860), after the tracked objects: up to three POIs beyond 0.8 radii and within
    // 694 yards (0x007F44A0), with Rotating-MinimapArrow (0x00BEBA24, the texture of type -2: every AreaPOI). The
    // client draws indoors only the arrows of flag 0x100; the indoor minimap is not done (T-0528), so always outdoors.
    std::array<std::size_t, 3> chosen{};
    const std::size_t arrows = ui::minimapPoiArrows(view.pois, {view.position.x, view.position.y}, radius, chosen);
    for (std::size_t k = 0; k < arrows; ++k) {
        const ui::MinimapPoi& poi = view.pois[chosen.at(k)];
        const std::string_view texture = poiArrowTexture(poi.arrowType);
        const std::array target{ui::MinimapBlip{.world = poi.world, .icon = 0, .brightness = 1.0f, .name = {}}};
        drawGroupArrows(*m_draw, masks.get(texture), pixels, w, radius, {view.position.x, view.position.y}, alpha,
                        facing, rotate, target);
    }

    // Group arrows (orig: 0x00580AE0 / 0x00580EC0) draw last, for members beyond 0.8 radii.
    drawGroupArrows(*m_draw, masks.get("Interface\\Minimap\\Rotating-MinimapGroupArrow"), pixels, w, radius,
                    {view.position.x, view.position.y}, alpha, facing, rotate, view.blips);
}

void MinimapMap::paint(const ui::DrawItem& item, const ui::Rect& pixels, int zoom, std::string_view mask,
                       std::string_view playerTexture, float facing, bool rotate, IconCache& masks) {
    if (!m_view || m_view->mapDirectory.empty()) {
        return;
    }
    const MinimapView& view = *m_view; // no per-frame copy of the blip vectors
    const ui::ImageId maskImage = masks.get(mask);
    if (maskImage == 0) {
        return; // orig: 0x00581E80 draws nothing without its mask
    }
    for (Slot& slot : m_slots) {
        slot.wanted = false;
    }
    const float radius = ui::minimapRadius(zoom);
    const ui::MinimapBlock block = ui::minimapBlock(view.position.x, view.position.y, radius);
    std::array<ui::MinimapQuad, 4> quads{};
    const std::size_t count = ui::minimapQuads(block, quads);
    // Mark the tiles still shown before loading any, so that a new tile never takes the slot of one still in view.
    for (std::size_t i = 0; i < count; ++i) {
        for (Slot& slot : m_slots) {
            if (slot.col == quads.at(i).col && slot.row == quads.at(i).row &&
                core::iequals(slot.directory, view.mapDirectory)) {
                slot.wanted = true;
            }
        }
    }
    const glm::vec4 tint = ui::minimapTint(view.ambient, view.direct, item.alpha);
    // The map is a square the frame's width across, up from the frame's bottom (orig: 0x0057D5F0 places it in
    // width units in the frame's viewport, y up; the height is not used).
    const float w = pixels.w;
    const float bottom = pixels.y + pixels.h;
    for (std::size_t i = 0; i < count; ++i) {
        const ui::MinimapQuad& quad = quads.at(i);
        const ui::ImageId image = tile(view.mapDirectory, quad.col, quad.row);
        if (image == 0) {
            continue;
        }
        // The four corners in y-down square fractions (UL, UR, LR, LL). 0x00581E80 turns the whole view by
        // -facing before drawing the tiles, so with rotateMinimap the positions rotate but the tile and mask
        // coordinates (computed at 0x0057D5F0 from the unrotated view) stay with their original corner.
        const std::array<glm::vec2, 4> fraction{
            glm::vec2{quad.min.x, quad.min.y},
            glm::vec2{quad.max.x, quad.min.y},
            glm::vec2{quad.max.x, quad.max.y},
            glm::vec2{quad.min.x, quad.max.y},
        };
        std::array<glm::vec2, 4> corners{};
        std::array<glm::vec2, 4> uv{};
        std::array<glm::vec2, 4> maskUv{};
        for (std::size_t c = 0; c < fraction.size(); ++c) {
            const glm::vec2 at = rotate ? ui::minimapRotatePoint(fraction.at(c), facing) : fraction.at(c);
            corners.at(c) = {pixels.x + w * at.x, bottom - w * (1.0f - at.y)};
            uv.at(c) = glm::mix(quad.uvMin, quad.uvMax, fraction.at(c));
            maskUv.at(c) = fraction.at(c); // 0x0057D5F0: (p - (centre - r)) / 2r
        }
        m_draw->maskedImage(corners, image, uv, maskImage, maskUv, tint);
    }

    paintOverlays(view, pixels, w, radius, item.alpha, facing, rotate, masks);

    // The arrow is the Minimap frame's own centre-anchored texture (not one of the map's masked quads): the
    // client turns its UVs with the player's facing and leaves the 40x40 quad where it is (0x0057BCC0 ->
    // 0x00483120). Its 1.449-pixel offset is the live Texture:GetPoint() result.
    if (const ui::ImageId arrow = masks.get(playerTexture); arrow != 0) {
        const float scale = pixels.w / (item.rect.right - item.rect.left);
        const float size = ui::kMinimapArrowSize * scale;
        const float offset = ui::kMinimapArrowOffset * scale;
        const ui::Rect r{
            .x = pixels.x + (pixels.w - size) * 0.5f + offset,
            .y = pixels.y + (pixels.h - size) * 0.5f - offset,
            .w = size,
            .h = size,
        };
        // 0x0057BCC0 passes 0 to CSimpleTexture_RotateTexCoords when rotateMinimap is set: the map turns under
        // the stationary arrow. The compass texture at frame+0x2A8 is turned by -facing (0x0057D5B0); ours has no
        // such child texture yet.
        m_draw->image(r, arrow, ui::minimapArrowUv(rotate ? 0.0f : facing), {1.0f, 1.0f, 1.0f, item.alpha}, {});
    }
}

} // namespace ow::app
