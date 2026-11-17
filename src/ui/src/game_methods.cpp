/// @file game_methods.cpp
/// The methods of the game's own frame types, beside Frame's (orig: GameTooltip 0x00AD2AE0, Minimap
/// 0x00ACEBB8, PlayerModel 0x00ACF514, QuestPOIFrame 0x00ACF180; names in docs/re/lua-api.md). What FrameXML
/// calls while it loads; the tooltip's content setters, the minimap's blips and the POI blobs wait for the
/// systems behind them.

#include "lua_helpers.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/minimap.hpp"

#include <glm/vec4.hpp>

#include <array>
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

// GetZoom (orig: 0x0057BF90 -> 0x007F3B40): the outdoor zoom (the indoor one is not told apart yet).
int getZoom(lua_State* L) {
    lua_pushnumber(L, owner(L).environment().minimap.zoom);
    return 1;
}
// SetZoom(level) (orig: 0x0057BFD0 -> 0x007F3AE0): minimapZoomLevel's level; when it changes, the minimapZoom CVar too.
int setZoom(lua_State* L) {
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: SetZoom(level)");
    }
    FrameScript& script = owner(L);
    const int level = minimapZoomLevel(lua_tonumber(L, 2));
    if (level != script.environment().minimap.zoom) {
        script.environment().minimap.zoom = level;
        if (script.environment().cvars != nullptr) {
            (void)script.environment().cvars->set("minimapZoom", std::to_string(level));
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
    if (type == "PlayerModel" || type == "DressUpModel" || type == "TabardModel") {
        return kPlayerModelMethods;
    }
    if (type == "QuestPOIFrame") {
        return kQuestPoiMethods;
    }
    return {};
}

} // namespace lua

} // namespace ow::ui
