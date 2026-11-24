/// @file game_methods.cpp
/// The methods of the game's own frame types, beside Frame's (orig: GameTooltip 0x00AD2AE0, Minimap
/// 0x00ACEBB8, PlayerModel 0x00ACF514, QuestPOIFrame 0x00ACF180; names in docs/re/lua-api.md). What FrameXML
/// calls while it loads; the tooltip's content setters, the minimap's blips and the POI blobs wait for the
/// systems behind them.

#include "lua_helpers.hpp"
#include "ow/net/query.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/minimap.hpp"

#include <glm/vec4.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

using lua::accept, lua::displayName, lua::frameSelf, lua::owner, lua::returnNil, lua::returnZero;

// The frame argument at `index` of a tooltip method, or the client's errors for it (orig: 0x0061D210,
// 0x0061EB40).
Frame& frameArgument(lua_State* L, int index, const char* method) {
    const Frame& tooltip = frameSelf(L);
    ScriptObject* object = FrameScript::toObject(L, index);
    if (object == nullptr) {
        lua::raise(L, "{}:{}(): Couldn't find 'this' in frame object", displayName(tooltip), method);
    }
    auto* frame = dynamic_cast<Frame*>(object);
    if (frame == nullptr) {
        lua::raise(L, "{}:{}(): Wrong object type, expected frame", displayName(tooltip), method);
    }
    return *frame;
}

// --- GameTooltip ---------------------------------------------------------------------------------

// SetOwner(frame[, anchor[, x, y]]) (orig: 0x0061EB40 -> 0x0061EA00): hidden and emptied, then placed on the frame
// by the anchor (one of the ANCHOR_ names, ANCHOR_LEFT for another or none) and the offsets; a tooltip cannot own
// itself.
int setOwner(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    if (lua_type(L, 2) != LUA_TTABLE) {
        return lua::raise(L, "Usage: {}:SetOwner(frame)", displayName(tooltip));
    }
    Frame& frame = frameArgument(L, 2, "SetOwner");
    if (&frame == &tooltip) {
        return lua::raise(L, "{}:SetOwner(): Can't set owner to self", displayName(tooltip));
    }
    const std::string_view anchor = lua_isstring(L, 3) != 0 ? lua_tostring(L, 3) : "ANCHOR_LEFT";
    const float x = lua_isnumber(L, 4) != 0 ? static_cast<float>(lua_tonumber(L, 4)) : 0.0f;
    const float y = lua_isnumber(L, 5) != 0 ? static_cast<float>(lua_tonumber(L, 5)) : 0.0f;
    owner(L).setTooltipOwner(tooltip, &frame, anchor, x, y);
    return 0;
}
// GetOwner() (orig: 0x0061D350): the owner's table, else nil.
int getOwner(lua_State* L) {
    const Frame& tooltip = frameSelf(L);
    if (tooltip.tooltip.owner == nullptr) {
        return returnNil(L);
    }
    owner(L).push(*tooltip.tooltip.owner);
    return 1;
}
// IsOwned(frame) (orig: 0x0061D210): 1 when the frame owns the tooltip, else nil.
int isOwned(lua_State* L) {
    const Frame& tooltip = frameSelf(L);
    if (lua_type(L, 2) != LUA_TTABLE) {
        return lua::raise(L, "Usage: {}:IsOwned(frame)", displayName(tooltip));
    }
    const Frame& frame = frameArgument(L, 2, "IsOwned");
    if (tooltip.tooltip.owner == &frame) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
    return 1;
}
// GetAnchorType() (orig: GetAnchorType, the table 0x00AD2AE0).
int getAnchorType(lua_State* L) {
    lua_pushstring(L, frameSelf(L).tooltip.anchor.c_str());
    return 1;
}
// SetPadding(padding) (orig: 0x0061D150): extra room on the tooltip's right; GetPadding reads it back.
int setPadding(lua_State* L) {
    frameSelf(L).tooltip.padding = static_cast<float>(lua_tonumber(L, 2));
    return 0;
}
int getPadding(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).tooltip.padding);
    return 1;
}

// A colour from three numbers at `first` (orig: 0x0061BE50), else `fallback`.
glm::vec4 colorAt(lua_State* L, int first, glm::vec4 fallback) {
    if (lua_isnumber(L, first) == 0) {
        return fallback;
    }
    return {static_cast<float>(lua_tonumber(L, first)), static_cast<float>(lua_tonumber(L, first + 1)),
            static_cast<float>(lua_tonumber(L, first + 2)), 1.0f};
}
// The tooltip's default text colour (orig: 0x00AD2D2C, 0xFFFFD200).
constexpr glm::vec4 kTooltipGold{1.0f, 210.0f / 255.0f, 0.0f, 1.0f};

const char* stringAt(lua_State* L, int index) { return lua_isstring(L, index) != 0 ? lua_tostring(L, index) : ""; }

// AddLine(text[, r, g, b[, wrap]]) (orig: 0x00620340).
int addLine(lua_State* L) {
    owner(L).addTooltipLine(frameSelf(L), stringAt(L, 2), {}, colorAt(L, 3, kTooltipGold), kTooltipGold,
                            lua_toboolean(L, 6) != 0);
    return 0;
}
// AddDoubleLine(left, right[, lr, lg, lb[, rr, rg, rb]]) (orig: 0x006203F0); its 10th argument is a wrap that a line
// with a right text drops.
int addDoubleLine(lua_State* L) {
    owner(L).addTooltipLine(frameSelf(L), stringAt(L, 2), stringAt(L, 3), colorAt(L, 4, kTooltipGold),
                            colorAt(L, 7, kTooltipGold), lua_toboolean(L, 10) != 0);
    return 0;
}
// SetText(text[, r, g, b[, a[, wrap]]]) (orig: 0x006204E0): the lines cleared, this one added, then Show.
int setText(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:SetText("text" [, color]))", displayName(tooltip));
    }
    glm::vec4 color = colorAt(L, 3, kTooltipGold);
    if (lua_isnumber(L, 6) != 0) {
        color.a = static_cast<float>(lua_tonumber(L, 6));
    }
    FrameScript& script = owner(L);
    script.clearTooltip(tooltip);
    script.addTooltipLine(tooltip, lua_tostring(L, 2), {}, color, color, lua_toboolean(L, 7) != 0);
    script.showTooltip(tooltip);
    return 0;
}
// AppendText(text) (orig: 0x0061EE90 -> 0x0061EAB0): onto the first line's left text (measured: "ab" + "cd").
int appendText(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:AppendText("text"))", displayName(tooltip));
    }
    FrameScript& script = owner(L);
    FrameScript::bindTooltipLines(tooltip);
    auto& tip = tooltip.tooltip;
    if (tip.numLines != 0) {
        tip.lines.front().left->text += lua_tostring(L, 2);
        script.updateTextSize(*tip.lines.front().left);
        script.showTooltip(tooltip);
    }
    return 0;
}
int clearLines(lua_State* L) {
    owner(L).clearTooltip(frameSelf(L));
    return 0;
}
int numLines(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).tooltip.numLines));
    return 1;
}
// Show (the tooltip's own: 0x0061CFF0): laid out first; hidden without an owner or a line.
int showTooltip(lua_State* L) {
    owner(L).showTooltip(frameSelf(L));
    return 0;
}
int setMinimumWidth(lua_State* L) {
    frameSelf(L).tooltip.minWidth = static_cast<float>(luaL_checknumber(L, 2));
    return 0;
}
int getMinimumWidth(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).tooltip.minWidth);
    return 1;
}
// SetAnchorType(anchor[, x, y]) (orig: 0x0061D3D0): the anchor kept, the owner kept.
int setAnchorType(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    const auto& tip = tooltip.tooltip;
    owner(L).setTooltipOwner(tooltip, tip.owner, stringAt(L, 2),
                             lua_isnumber(L, 3) != 0 ? static_cast<float>(lua_tonumber(L, 3)) : 0.0f,
                             lua_isnumber(L, 4) != 0 ? static_cast<float>(lua_tonumber(L, 4)) : 0.0f);
    return 0;
}
// AddFontStrings(left, right) (orig: 0x006201F0 -> 0x0061FE30): a pair of FontStrings for the next lines.
int addFontStrings(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    std::array<Region*, 2> pair{};
    for (int i = 0; i < 2; ++i) {
        if (lua_type(L, 2 + i) != LUA_TTABLE) {
            return lua::raise(L, "Usage: {}:AddFontStrings(leftstring, rightstring)", displayName(tooltip));
        }
        auto* region = dynamic_cast<Region*>(FrameScript::toObject(L, 2 + i));
        if (region == nullptr || region->type() != "FontString") {
            return lua::raise(L, "{}:AddFontStrings(): Wrong object type, expected fontstring", displayName(tooltip));
        }
        pair[static_cast<std::size_t>(i)] = region;
    }
    FrameScript::bindTooltipLines(tooltip);
    tooltip.tooltip.lines.push_back({.left = pair[0], .right = pair[1], .wrap = false});
    return 0;
}
// GetItem() (orig: 0x0061EF10): the item's name and link; nothing for none.
int getItem(lua_State* L) {
    const auto& tip = frameSelf(L).tooltip;
    if (tip.itemLink.empty()) {
        return 0;
    }
    lua_pushstring(L, tip.itemName.c_str());
    lua_pushstring(L, tip.itemLink.c_str());
    return 2;
}
// FadeOut() (orig: 0x0061D940): fades over a second (not done: hidden at once).
int fadeOut(lua_State* L) {
    owner(L).setShown(frameSelf(L), false);
    return 0;
}

constexpr auto kGameTooltipMethods = std::to_array<luaL_Reg>({
    {.name = "SetOwner", .func = setOwner},
    {.name = "GetOwner", .func = getOwner},
    {.name = "IsOwned", .func = isOwned},
    {.name = "GetAnchorType", .func = getAnchorType},
    {.name = "SetPadding", .func = setPadding},
    {.name = "GetPadding", .func = getPadding},
    {.name = "NumLines", .func = numLines},
    {.name = "ClearLines", .func = clearLines},
    {.name = "SetMinimumWidth", .func = setMinimumWidth},
    {.name = "GetMinimumWidth", .func = getMinimumWidth},
    {.name = "SetAnchorType", .func = setAnchorType},
    {.name = "AddLine", .func = addLine},
    {.name = "AddDoubleLine", .func = addDoubleLine},
    {.name = "SetText", .func = setText},
    {.name = "AppendText", .func = appendText},
    {.name = "AddFontStrings", .func = addFontStrings},
    {.name = "AddTexture", .func = accept}, // orig: 0x0061D810; a line's icon (not drawn yet)
    {.name = "FadeOut", .func = fadeOut},
    {.name = "Show", .func = showTooltip},
    {.name = "GetItem", .func = getItem},
});

// --- Minimap -------------------------------------------------------------------------------------

// The texture setters (orig: SetPlayerTextureHeight 0x0057E1C0 and the rest of 0x00ACEBB8) check their
// argument and keep nothing: the minimap is not drawn from them yet.
int setPlayerTextureSize(lua_State* L) {
    const Frame& minimap = frameSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetPlayerTextureHeight(height)", displayName(minimap));
    }
    return 0;
}

// GetZoom (orig: 0x0057BF90 -> 0x007F3B40): the indoor zoom indoors, else the outdoor one.
int getZoom(lua_State* L) {
    const auto& minimap = owner(L).environment().minimap;
    lua_pushnumber(L, minimap.indoors ? minimap.insideZoom : minimap.zoom);
    return 1;
}
// SetZoom(level) (orig: 0x0057BFD0 -> 0x007F3AE0): minimapZoomLevel's level, indoors or outdoors; when it changes, its
// CVar too.
int setZoom(lua_State* L) {
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: SetZoom(level)");
    }
    FrameScript& script = owner(L);
    const int level = minimapZoomLevel(lua_tonumber(L, 2));
    auto& minimap = script.environment().minimap;
    int& zoom = minimap.indoors ? minimap.insideZoom : minimap.zoom; // orig: 0x007F3AE0 picks by 0x00D39434
    if (level != zoom) {
        zoom = level;
        if (script.environment().cvars != nullptr) {
            (void)script.environment().cvars->set(minimap.indoors ? "minimapInsideZoom" : "minimapZoom",
                                                  std::to_string(level));
        }
    }
    return 0;
}
// GetZoomLevels (orig: 0x0057BF50 -> 0x007F3B60): 6.
int getZoomLevels(lua_State* L) {
    lua_pushnumber(L, kMinimapZoomLevels);
    return 1;
}
// SetMaskTexture("file") (orig: 0x00583860): the mask every minimap draws its map through; a file that does not load
// is kept all the same, with an error.
int setMaskTexture(lua_State* L) {
    const Frame& minimap = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetMaskTexture(\"file\")", displayName(minimap));
    }
    FrameScript& script = owner(L);
    script.environment().minimap.mask = lua_tostring(L, 2);
    if (script.imageSize && !script.imageSize(script.environment().minimap.mask)) {
        return lua::raise(L, "{}:SetMaskTexture(): Couldn't load the file {}", displayName(minimap),
                          script.environment().minimap.mask);
    }
    return 0;
}

constexpr auto kMinimapMethods = std::to_array<luaL_Reg>({
    {.name = "SetPlayerTextureHeight", .func = setPlayerTextureSize},
    {.name = "SetPlayerTextureWidth", .func = setPlayerTextureSize},
    {.name = "SetMaskTexture", .func = setMaskTexture},
    {.name = "SetIconTexture", .func = accept},
    {.name = "SetBlipTexture", .func = accept},
    {.name = "SetClassBlipTexture", .func = accept},
    {.name = "SetPOIArrowTexture", .func = accept},
    {.name = "SetStaticPOIArrowTexture", .func = accept},
    {.name = "SetCorpsePOIArrowTexture", .func = accept},
    {.name = "SetPlayerTexture", .func = accept},
    {.name = "GetZoom", .func = getZoom},
    {.name = "SetZoom", .func = setZoom},
    {.name = "GetZoomLevels", .func = getZoomLevels},
});

// --- PlayerModel ---------------------------------------------------------------------------------

/// The unit's model copied into a PlayerModel (orig: 0x005977E0): the GUID kept, and when the unit is there (any
/// unit: type mask 8) a new copy.
void showUnit(lua_State* L, Frame& frame, std::uint64_t guid) {
    frame.model.unit = guid;
    const GameWorld* world = lua::worldOf(L);
    const auto* unit = world != nullptr ? world->objects().find(guid) : nullptr;
    if (unit != nullptr && object::isUnit(*unit)) {
        ++frame.model.unitSerial;
    }
}
// SetUnit("unit") (orig: 0x005978E0): the unit's GUID (0x0060C1C0: none for a token that is not one, which changes
// nothing), its model shown.
int setUnit(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, "Usage: SetUnit(\"unit\")");
    }
    const GameWorld* world = lua::worldOf(L);
    const std::uint64_t guid = world != nullptr ? resolveUnit(*world, lua_tostring(L, 2)).guid : 0;
    if (guid != 0) {
        showUnit(L, frame, guid);
    }
    return 0;
}
// RefreshUnit() (orig: 0x00597B00): the kept unit's model copied again.
int refreshUnit(lua_State* L) {
    Frame& frame = frameSelf(L);
    showUnit(L, frame, frame.model.unit);
    return 0;
}
// SetRotation(radians) (orig: 0x00597A10): the model's facing.
int setModelRotation(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: SetRotation(rotation (in radians))");
    }
    frame.model.facing = static_cast<float>(lua_tonumber(L, 2));
    return 0;
}

constexpr auto kPlayerModelMethods = std::to_array<luaL_Reg>({
    {.name = "SetUnit", .func = setUnit},
    {.name = "SetRotation", .func = setModelRotation},
    {.name = "RefreshUnit", .func = refreshUnit},
    {.name = "SetCreature", .func = accept},
});

// --- DressUpModel --------------------------------------------------------------------------------

// The equipment slot an item of this inventory type goes into (orig: 0x005980D0's switch from ItemStats+0x28 to
// CCharacterComponent's slot; the protocol slots here are PLAYER_VISIBLE_ITEM_n's). The types the switch does not
// handle - neck, rings, trinkets, bags - have no slot; neither do weapons the model cannot attach.
std::optional<std::size_t> dressSlot(std::uint32_t inventoryType) {
    switch (inventoryType) {
    case 1: return 0; // INVTYPE_HEAD
    case 3: return 2; // INVTYPE_SHOULDER
    case 4: return 3; // INVTYPE_BODY (shirt)
    case 5:
    case 20: return 4;  // INVTYPE_CHEST, INVTYPE_ROBE
    case 6: return 5;   // INVTYPE_WAIST
    case 7: return 6;   // INVTYPE_LEGS
    case 8: return 7;   // INVTYPE_FEET
    case 9: return 8;   // INVTYPE_WRIST
    case 10: return 9;  // INVTYPE_HAND
    case 16: return 14; // INVTYPE_CLOAK -> component slot 10 (0x005980D0 case 0x10)
    case 19: return 18; // INVTYPE_TABARD -> component slot 9 (case 0x13)
    case 13:
    case 17:
    case 21:
    case 25: return 15; // weapon, 2-hand, main hand, thrown: the main-hand record (0xf)
    case 14:
    case 22:
    case 23: return 16; // shield, off hand, holdable: the off-hand record (0x10)
    case 15:
    case 26: return 15; // ranged, ranged-right also attach to the main-hand record (0xf)
    default: return std::nullopt;
    }
}

// GameError_Show(0x15) (ERR_NOT_EQUIPPABLE): the error table 0x00AC8AF0's kind 2 (UI_ERROR_MESSAGE).
void notEquippable(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->postChatLine(uiErrorLine("ERR_NOT_EQUIPPABLE"));
    }
}

// TryOn(item | "item:link" | "name") (orig: 0x00598830 -> 0x00597FC0 -> 0x005980D0): a DressUpModel's own copy
// wears the item; the player's fields are not touched. A number is an item entry, a string a link or an item name
// (0x00754C30); "enchant:" links are not handled yet (they look up a SpellItemEnchantment's source item).
int tryOn(lua_State* L) {
    Frame& frame = frameSelf(L);
    const GameWorld* const world = lua::worldOf(L);
    std::uint32_t entry = 0;
    if (lua_isnumber(L, 2) != 0) {
        entry = static_cast<std::uint32_t>(lua_tonumber(L, 2));
    } else if (lua_isstring(L, 2) != 0) {
        const std::string_view text = lua_tostring(L, 2);
        if (text.starts_with("enchant:")) {
            notEquippable(L);
            return 0;
        }
        entry = world != nullptr ? itemByName(*world, text) : 0;
    }
    const net::ItemStats* stats = entry != 0 && world != nullptr ? world->item(entry) : nullptr;
    const auto slot = stats != nullptr ? dressSlot(stats->inventoryType) : std::nullopt;
    if (!slot) {
        notEquippable(L);
        return 0;
    }
    frame.model.dressItems[*slot] = entry;
    ++frame.model.dressSerial;
    return 0;
}

// Dress() (orig: 0x00597ED0 -> CGCharacterModelBase_SetUnitGuid): rebuild the copy from the kept unit's items.
int dress(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.model.dressItems.fill(std::nullopt);
    ++frame.model.dressSerial;
    return 0;
}

// Undress() (orig: 0x00597E90 -> 0x00597BA0): remove the eleven modelled CCharacterComponent items (the client also
// clears its twelfth, the quiver, which our Equipment models as bag display ids) and the two hand weapons from the
// copy; the ranged slot and the invisible neck/finger/trinket slots stay as they were.
int undress(lua_State* L) {
    Frame& frame = frameSelf(L);
    constexpr std::array<std::size_t, 13> kSlots{
        0,  2,  3, 4, 5, 6, 7, 8, 9, // the component items (head..hands)
        14, 18,                      // cape, tabard
        15, 16,                      // the two hand weapons
    };
    for (const std::size_t slot : kSlots) {
        frame.model.dressItems[slot] = 0;
    }
    ++frame.model.dressSerial;
    return 0;
}

// A DressUpModel inherits PlayerModel's methods (the client registers PlayerModel's table for it too) and adds
// these three (table 0x00ACF54C).
constexpr auto kDressUpModelMethods = std::to_array<luaL_Reg>({
    {.name = "SetUnit", .func = setUnit},
    {.name = "SetRotation", .func = setModelRotation},
    {.name = "RefreshUnit", .func = refreshUnit},
    {.name = "SetCreature", .func = accept},
    {.name = "TryOn", .func = tryOn},
    {.name = "Dress", .func = dress},
    {.name = "Undress", .func = undress},
});

// --- QuestPOIFrame -------------------------------------------------------------------------------
// The blob's looks (orig: SetFillTexture 0x0058FE50 and the rest of 0x00ACF180); no blobs are drawn yet.
constexpr auto kQuestPoiMethods = std::to_array<luaL_Reg>({
    {.name = "SetFillTexture", .func = accept},
    {.name = "SetFillAlpha", .func = accept},
    {.name = "SetBorderTexture", .func = accept},
    {.name = "SetBorderAlpha", .func = accept},
    {.name = "SetBorderScalar", .func = accept},
    {.name = "EnableSmoothing", .func = accept},
    {.name = "EnableMerging", .func = accept},
    {.name = "SetMergeThreshold", .func = accept},
    {.name = "SetNumSplinePoints", .func = accept},
    {.name = "GetNumTooltips", .func = returnZero},
});

} // namespace

namespace lua {

std::span<const luaL_Reg> gameTypeMethods(std::string_view type) {
    if (type == "GameTooltip") {
        return kGameTooltipMethods;
    }
    if (type == "Minimap") {
        return kMinimapMethods;
    }
    if (type == "PlayerModel" || type == "TabardModel") {
        return kPlayerModelMethods;
    }
    if (type == "DressUpModel") {
        return kDressUpModelMethods;
    }
    if (type == "QuestPOIFrame") {
        return kQuestPoiMethods;
    }
    return {};
}

} // namespace lua

} // namespace ow::ui
