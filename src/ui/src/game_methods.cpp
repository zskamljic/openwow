/// @file game_methods.cpp
/// The methods of the game's own frame types, beside Frame's (orig: GameTooltip 0x00AD2AE0, Minimap
/// 0x00ACEBB8, PlayerModel 0x00ACF514, QuestPOIFrame 0x00ACF180; names in docs/re/lua-api.md). What FrameXML
/// calls while it loads; the tooltip's content setters, the minimap's blips and the POI blobs wait for the
/// systems behind them.

#include "lua_helpers.hpp"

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

// SetOwner(frame[, anchor[, x, y]]) (orig: 0x0061EB40): the anchor is one of the ANCHOR_ names, x and y
// its offsets; a tooltip cannot own itself.
int setOwner(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    if (lua_type(L, 2) != LUA_TTABLE) {
        return lua::raise(L, "Usage: {}:SetOwner(frame)", displayName(tooltip));
    }
    Frame& frame = frameArgument(L, 2, "SetOwner");
    if (&frame == &tooltip) {
        return lua::raise(L, "{}:SetOwner(): Can't set owner to self", displayName(tooltip));
    }
    tooltip.tooltip.owner = &frame;
    tooltip.tooltip.anchor = lua_isstring(L, 3) != 0 ? lua_tostring(L, 3) : "ANCHOR_LEFT";
    tooltip.tooltip.offsetX = lua_isnumber(L, 4) != 0 ? static_cast<float>(lua_tonumber(L, 4)) : 0.0f;
    tooltip.tooltip.offsetY = lua_isnumber(L, 5) != 0 ? static_cast<float>(lua_tonumber(L, 5)) : 0.0f;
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

constexpr auto kGameTooltipMethods = std::to_array<luaL_Reg>({
    {.name = "SetOwner", .func = setOwner},
    {.name = "GetOwner", .func = getOwner},
    {.name = "IsOwned", .func = isOwned},
    {.name = "GetAnchorType", .func = getAnchorType},
    {.name = "SetPadding", .func = setPadding},
    {.name = "GetPadding", .func = getPadding},
    {.name = "NumLines", .func = returnZero}, // no lines are added yet
    {.name = "ClearLines", .func = accept},
    {.name = "SetMinimumWidth", .func = accept},
    {.name = "GetMinimumWidth", .func = returnZero},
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

constexpr auto kMinimapMethods = std::to_array<luaL_Reg>({
    {.name = "SetPlayerTextureHeight", .func = setPlayerTextureSize},
    {.name = "SetPlayerTextureWidth", .func = setPlayerTextureSize},
    {.name = "SetMaskTexture", .func = accept},
    {.name = "SetIconTexture", .func = accept},
    {.name = "SetBlipTexture", .func = accept},
    {.name = "SetClassBlipTexture", .func = accept},
    {.name = "SetPOIArrowTexture", .func = accept},
    {.name = "SetStaticPOIArrowTexture", .func = accept},
    {.name = "SetCorpsePOIArrowTexture", .func = accept},
    {.name = "SetPlayerTexture", .func = accept},
    {.name = "GetZoom", .func = returnZero},
});

// --- PlayerModel ---------------------------------------------------------------------------------

// SetUnit("unit") (orig: 0x005978E0): shows the unit's model; a unit that does not resolve leaves the
// model as it is, which is every unit until the UI sees objects.
int setUnit(lua_State* L) {
    frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, "Usage: SetUnit(\"unit\")");
    }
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
    {.name = "RefreshUnit", .func = accept},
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
