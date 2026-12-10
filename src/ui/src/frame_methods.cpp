/// @file frame_methods.cpp
/// The Lua methods of frames and regions (the client's per-type method tables: Frame 0x00AC1550,
/// region 0x00AC1480, Texture 0x00AC1028, FontString 0x00AC1118, Button 0x00B2D418, ...; names in
/// docs/re/lua-api.md). What scripts read back - shown, text, values, attributes, events, handlers -
/// is kept. What only changes the look or the layout is accepted and has no effect until regions,
/// layout and drawing exist (T-0114); those setters are listed as such below.

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/core/utf8.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace ow::ui {

namespace {

using lua::accept, lua::owner, lua::returnFalse, lua::returnNil;
using lua::self, lua::frameSelf, lua::regionSelf, lua::displayName;

// Defined with the other animation methods below; the object table installs them too (T-0337).
int objectStopAnimating(lua_State* L);
int objectCreateAnimationGroup(lua_State* L);
int objectGetAnimationGroups(lua_State* L);

void pushString(lua_State* L, std::string_view s) {
    if (s.empty()) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, s.data(), s.size());
    }
}

// The client's frame/region predicates answer the number 1 or nil (the two Lua push helpers
// 0x0084E2A0 and 0x0084E280), not a Lua boolean (0x0084E4D0). lua::pushFlag is that pair; the methods
// that really push a boolean, e.g. IsMouseOver (0x0049E100) and HasFocus (0x00976490), keep pushBoolean.

// --- every object ------------------------------------------------------------------------------

int getName(lua_State* L) {
    pushString(L, self(L).name());
    return 1;
}
// A glue ModelFFX answers "Model": it has no type name of its own (the original's AccountLogin and
// CharacterSelect, checked live, T-0218).
int getObjectType(lua_State* L) {
    const std::string& type = self(L).type();
    lua_pushstring(L, type == "ModelFFX" ? "Model" : type.c_str());
    return 1;
}
int isObjectType(lua_State* L) {
    const ScriptObject& object = self(L);
    // orig: CSimpleTexture_Script_IsObjectType @ 0x0048BE30 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, ui::isObjectType(object.type(), luaL_checkstring(L, 2)));
    return 1;
}
int getParent(lua_State* L) {
    const ScriptObject& object = self(L);
    if (object.parent() == nullptr) {
        lua_pushnil(L);
    } else {
        owner(L).push(*object.parent());
    }
    return 1;
}

// Show/Hide: OnShow/OnHide run on every frame whose visibility changes, the frame before its
// children (the client's order between siblings is not reversed yet). The children are the ones the
// frame had before its handler ran: a handler that adds or reparents children changes the list. The
// copy is a Lua userdata on the stack, not a vector, because Lua raises by longjmp.
// NOLINTBEGIN(misc-no-recursion) one level per frame-tree level, bounded by luaL_checkstack (Lua's stack limit)
void visibilityChanged(FrameScript& script, Frame& frame, bool nowVisible) {
    lua_State* L = script.state();
    // A child's own shown flag did not change when its parent did; link/unlink it here as the client's
    // OnFrameShow/OnFrameHide recursion does (orig: 0x004902D0/0x00490300, T-0401).
    script.registry().updateFrameLink(frame);
    script.run(frame, nowVisible ? "OnShow" : "OnHide");
    const std::size_t count = frame.children().size();
    luaL_checkstack(L, 1, "frame tree too deep");
    auto* copy = static_cast<Frame**>(lua_newuserdata(L, count * sizeof(Frame*)));
    std::ranges::copy(frame.children(), copy);
    for (Frame* child : std::span(copy, count)) {
        if (child->parent() == &frame && child->shown()) {
            visibilityChanged(script, *child, nowVisible);
        }
    }
    lua_pop(L, 1);
    // An edit box that hides with the keyboard focus loses it (OnEditFocusLost), after OnHide and its children
    // (orig: CSimpleEditBox::OnFrameHide @ 0x009655F0, vtable 0x00A9FD20 +0x74, after CSimpleFrame's
    // 0x00490300). Otherwise the hidden glue login box keeps every key from CharacterSelect (T-0361).
    if (!nowVisible && script.focus() == &frame) {
        script.setFocus(nullptr);
    }
    // An autoFocus edit box that shows while nothing has the focus takes it, after OnShow and its children
    // (orig: CSimpleEditBox_OnFrameShow @ 0x009655C0, vtable +0x70, after CSimpleFrame's 0x004902D0).
    if (nowVisible && script.focus() == nullptr && frame.type() == "EditBox" && frame.edit.autoFocus) {
        log::debug("ui: {} takes the keyboard focus (autoFocus)", frame.name().empty() ? "an edit box" : frame.name());
        script.setFocus(&frame);
    }
}
// NOLINTEND(misc-no-recursion)
void setShown(lua_State* L, bool shown) {
    ScriptObject& object = self(L);
    if (!object.isFrame()) {
        object.setShown(shown);
        return;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast) guarded by isFrame()
    owner(L).setShown(static_cast<Frame&>(object), shown);
}
int show(lua_State* L) {
    setShown(L, true);
    return 0;
}
int hide(lua_State* L) {
    setShown(L, false);
    return 0;
}
int isShown(lua_State* L) {
    // orig: CSimpleFrame_Script_IsShown @ 0x0049FE90 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, self(L).shown());
    return 1;
}
int isVisible(lua_State* L) {
    ScriptObject& object = self(L);
    const Frame* frame = asFrame(&object);
    const bool visible = frame != nullptr
                             ? frame->visible()
                             : object.shown() && (object.parent() == nullptr || object.parent()->visible());
    // orig: CSimpleFrame_Script_IsVisible @ 0x0049FE30 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, visible);
    return 1;
}
// IsProtected (orig: Script_IsProtected @ 0x0049CAD0) answers two 1-or-nil flags: the object's
// protected flag (FUN_00489BB0 reads object bits 0x100/0x200, set by 0x00489690 from XML
// `protected="true"`) and the global taint/timer flag at timer+0x60 bit 0x10000. We do not model the
// latter, so the second answer stays nil as in the original outside a protected state (T-0508).
int isProtected(lua_State* L) {
    const Frame* frame = asFrame(&self(L));
    lua::pushFlag(L, frame != nullptr && frame->protectedState);
    lua_pushnil(L);
    return 2;
}
// CanChangeProtectedState (orig: 0x0049CB60): 1 unless the frame is protected and the caller is secure.
// The client's taint bit is g_simpleTop+0x124c; ours is ow_taint_get (T-0101).
int canChangeProtectedState(lua_State* L) {
    const Frame* frame = asFrame(&self(L));
    lua::pushFlag(L, frame == nullptr || !frame->protectedState || ow_taint_get(L) != OW_TAINT_SECURE);
    return 1;
}
int setAlpha(lua_State* L) {
    ScriptObject& object = self(L);
    object.setAlpha(static_cast<float>(luaL_checknumber(L, 2)));
    if (auto* region = dynamic_cast<Region*>(&object); region != nullptr && region->type() == "Texture") {
        region->vertexColor.a = object.alpha(); // one byte for both (Region::vertexColor)
    }
    return 0;
}
int getAlpha(lua_State* L) {
    lua_pushnumber(L, self(L).alpha());
    return 1;
}

// The object a parent/anchor argument names: a table, a name, or nil.
ScriptObject* objectArgument(lua_State* L, int index) {
    if (lua_isstring(L, index) != 0) {
        lua_getfield(L, LUA_GLOBALSINDEX, lua_tostring(L, index));
        ScriptObject* object = FrameScript::toObject(L, -1);
        lua_pop(L, 1);
        return object;
    }
    return FrameScript::toObject(L, index);
}

// --- layout (docs/re/ui.md "Layout") ------------------------------------------------------------

constexpr std::string_view kSetPointUsage =
    R"(Usage: {}:SetPoint("point" [, region or nil] [, "relativePoint"] [, offsetX, offsetY]))";

Screen screenOf(lua_State* L) {
    const auto& environment = owner(L).environment();
    return {.width = environment.screenWidth, .height = environment.screenHeight};
}

// The anchor target at `index` for SetPoint/SetAllPoints: nil or absent is the parent, a name may
// start with $parent (the object's parent, as in XML); a name that names nothing, or the object
// itself, or one placed relative to it, is the client's error.
ScriptObject* anchorArgument(lua_State* L, int index, ScriptObject& object, std::string_view method) {
    if (lua_isnoneornil(L, index)) {
        return object.parent();
    }
    ScriptObject* relative = nullptr;
    if (lua_type(L, index) == LUA_TSTRING) {
        const std::string name = resolveParentName(lua_tostring(L, index), object.parent());
        lua_getfield(L, LUA_GLOBALSINDEX, name.c_str());
        relative = FrameScript::toObject(L, -1);
        lua_pop(L, 1);
        if (relative == nullptr) {
            lua::raise(L, "{}:{}(): Couldn't find region named '{}'", displayName(object), method,
                       lua_tostring(L, index));
        }
    } else {
        relative = FrameScript::toObject(L, index);
    }
    if (relative == &object) {
        lua::raise(L, "{}:{}(): trying to anchor to itself", displayName(object), method);
    }
    if (relative != nullptr && dependsOn(*relative, object)) {
        lua::raise(L, "{}:{}(): {} is dependent on this", displayName(object), method, displayName(*relative));
    }
    return relative;
}

// SetPoint("point" [, region or nil] [, "relativePoint"] [, offsetX, offsetY]): the region may be
// left out entirely when offsets follow the point. orig: Script_SetPoint (region table 0x00AC1480).
int setPoint(lua_State* L) {
    ScriptObject& object = self(L);
    const auto point = lua_type(L, 2) == LUA_TSTRING ? parseFramePoint(lua_tostring(L, 2)) : std::nullopt;
    if (!point.has_value()) {
        return lua::raise(L, kSetPointUsage, displayName(object));
    }
    int next = 3;
    ScriptObject* relative = object.parent();
    if (lua_type(L, 3) != LUA_TNUMBER) { // SetPoint("point", x, y) leaves the region out
        relative = anchorArgument(L, 3, object, "SetPoint");
        next = 4;
    }
    FramePoint relativePoint = *point;
    if (lua_type(L, next) == LUA_TSTRING) {
        const auto parsed = parseFramePoint(lua_tostring(L, next));
        if (!parsed.has_value()) {
            return lua::raise(L, kSetPointUsage, displayName(object));
        }
        relativePoint = *parsed;
        ++next;
    }
    const auto x = static_cast<float>(luaL_optnumber(L, next, 0.0));
    const auto y = static_cast<float>(luaL_optnumber(L, next + 1, 0.0));
    object.setPoint(*point, Anchor{.relativeTo = relative, .relativePoint = relativePoint, .x = x, .y = y});
    return 0;
}
int clearAllPoints(lua_State* L) {
    self(L).clearPoints();
    return 0;
}
int setAllPoints(lua_State* L) {
    ScriptObject& object = self(L);
    ScriptObject* relative = anchorArgument(L, 2, object, "SetAllPoints");
    object.clearPoints();
    object.setPoint(FramePoint::TopLeft, Anchor{.relativeTo = relative});
    object.setPoint(FramePoint::BottomRight, Anchor{.relativeTo = relative, .relativePoint = FramePoint::BottomRight});
    return 0;
}
int setWidth(lua_State* L) {
    ScriptObject& object = self(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetWidth(width)", displayName(object));
    }
    object.layout.width = static_cast<float>(lua_tonumber(L, 2));
    if (auto* region = dynamic_cast<Region*>(&object)) {
        owner(L).updateTextSize(*region); // it wraps to it
    }
    return 0;
}
int setHeight(lua_State* L) {
    ScriptObject& object = self(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetHeight(height)", displayName(object));
    }
    object.layout.height = static_cast<float>(lua_tonumber(L, 2));
    return 0;
}
// The size SetWidth/SetHeight (or <Size>) asked for, else a Texture's image's; only when that is 0,
// the rectangle's, which may then be 0 too. orig: Script_GetWidth @ 0x0049D3B0.
int getWidth(lua_State* L) {
    const ScriptObject& object = self(L);
    float width = object.layout.sizedWidth();
    if (width == 0.0f) {
        width = modelExtent(object, screenOf(L), 0);
    }
    if (width == 0.0f) {
        if (const auto rect = layoutRect(object, screenOf(L))) {
            width = rect->right - rect->left;
        }
    }
    lua_pushnumber(L, width);
    return 1;
}
int getHeight(lua_State* L) {
    const ScriptObject& object = self(L);
    float height = object.layout.sizedHeight();
    if (height == 0.0f) {
        height = modelExtent(object, screenOf(L), 1);
    }
    if (height == 0.0f) {
        if (const auto rect = layoutRect(object, screenOf(L))) {
            height = rect->top - rect->bottom;
        }
    }
    lua_pushnumber(L, height);
    return 1;
}
// One edge of the rectangle, or nil while the anchors don't place it (orig: Script_GetLeft @ 0x0049D0B0).
template <float UiRect::* Edge> int getEdge(lua_State* L) {
    const auto rect = layoutRect(self(L), screenOf(L));
    if (rect) {
        lua_pushnumber(L, (*rect).*Edge);
    } else {
        lua_pushnil(L);
    }
    return 1;
}
int getCenter(lua_State* L) {
    const auto rect = layoutRect(self(L), screenOf(L));
    if (!rect) {
        return 0;
    }
    lua_pushnumber(L, (rect->left + rect->right) * 0.5f);
    lua_pushnumber(L, (rect->bottom + rect->top) * 0.5f);
    return 2;
}
// IsMouseOver([top, bottom, left, right]) (orig: Script_IsMouseOver 0x0049E100 -> 0x00488570): the mouse inside the
// rectangle grown by the offsets (UI units; the client normalises them the same way for every frame).
int isMouseOver(lua_State* L) {
    const auto offset = [L](int index) {
        return lua_isnumber(L, index) != 0 ? static_cast<float>(lua_tonumber(L, index)) : 0.0f;
    };
    const auto& env = owner(L).environment();
    const LayoutPass layout(screenOf(L));
    const auto rect = layout.screenRect(self(L));
    const bool over = rect && env.mouseX >= rect->left + offset(4) && env.mouseX <= rect->right + offset(5) &&
                      env.mouseY >= rect->bottom + offset(3) && env.mouseY <= rect->top + offset(2);
    lua::pushBoolean(L, over ? 1 : 0);
    return 1;
}
int getRect(lua_State* L) { // orig: Script_GetRect @ 0x0049CE50: left, bottom, width, height
    const auto rect = layoutRect(self(L), screenOf(L));
    if (!rect) {
        return 0;
    }
    lua_pushnumber(L, rect->left);
    lua_pushnumber(L, rect->bottom);
    lua_pushnumber(L, rect->right - rect->left);
    lua_pushnumber(L, rect->top - rect->bottom);
    return 4;
}
int getNumPoints(lua_State* L) {
    lua_pushnumber(L, self(L).pointCount());
    return 1;
}
// GetPoint(n): the n-th set point in the client's slot order: point, relativeTo, relativePoint, x, y.
// As in the original, n is truncated, any n below 1 is the first point and one past the last returns
// nothing (checked with tools/orig-lua.sh: GetPoint(0), (-1) and (1.7) give the first, (2^40) nothing).
int getPoint(lua_State* L) {
    const ScriptObject& object = self(L);
    const double wanted = luaL_optnumber(L, 2, 1);
    if (wanted > static_cast<double>(kFramePointCount)) { // and keeps the cast below defined
        return 0;
    }
    int n = wanted >= 1.0 ? static_cast<int>(wanted) : 1; // NaN too
    for (std::size_t slot = 0; slot < kFramePointCount; ++slot) {
        const auto& anchor = object.points()[slot];
        if (!anchor.has_value() || --n > 0) {
            continue;
        }
        const std::string_view point = framePointName(static_cast<FramePoint>(slot));
        lua_pushlstring(L, point.data(), point.size());
        ScriptObject* relative = anchor->relativeTo != nullptr ? anchor->relativeTo : object.parent();
        if (relative != nullptr) {
            owner(L).push(*relative);
        } else {
            lua_pushnil(L);
        }
        const std::string_view relativePoint = framePointName(anchor->relativePoint);
        lua_pushlstring(L, relativePoint.data(), relativePoint.size());
        lua_pushnumber(L, anchor->x);
        lua_pushnumber(L, anchor->y);
        return 5;
    }
    return 0;
}

int setParent(lua_State* L) {
    ScriptObject& object = self(L);
    ScriptObject* parent = objectArgument(L, 2);
    Frame* newParent = asFrame(parent);
    if (!object.isFrame()) {
        // A FontString or Texture: no nil parent; a loop cannot form below a region, which has no children.
        if (newParent == nullptr) {
            return lua::raise(L, "{}:SetParent(): Cannot set a 'nil' parent for fonts or textures",
                              displayName(object));
        }
        if (auto* region = dynamic_cast<Region*>(&object)) {
            region->reparent(*newParent);
        }
        return 0;
    }
    auto& frame = *asFrame(&object);
    // orig: CScriptRegion_Script_SetParent @ 0x0049CBD0, which walks up from the new parent and refuses to meet the
    // frame.
    if (!frame.reparent(newParent)) {
        return lua::raise(L, "{}:SetParent(): Would create a loop parenting to {}", displayName(frame),
                          newParent != nullptr ? displayName(*newParent) : "nil"); // no parent never loops
    }
    return 0;
}

// SetSize(width, height) (orig: Script_SetSize 0x0049D7A0): both at once, SetWidth and SetHeight's way.
int setSize(lua_State* L) {
    ScriptObject& object = self(L);
    if (lua_isnumber(L, 2) == 0 || lua_isnumber(L, 3) == 0) {
        return lua::raise(L, "Usage: {}:SetSize(width, height)", displayName(object));
    }
    object.layout.width = static_cast<float>(lua_tonumber(L, 2));
    object.layout.height = static_cast<float>(lua_tonumber(L, 3));
    if (auto* region = dynamic_cast<Region*>(&object)) {
        owner(L).updateTextSize(*region);
    }
    return 0;
}
// GetSize() (orig: Script_GetSize, the region table 0x00AC1480): GetWidth and GetHeight.
int getSize(lua_State* L) {
    getWidth(L);
    getHeight(L);
    return 2;
}

// Script_IsDragging 0x0049E0B0: the frame's CSimpleFrame +0x120, 1 or nil (regions never drag).
int objectIsDragging(lua_State* L) {
    const auto* frame = dynamic_cast<const Frame*>(&self(L));
    lua::pushFlag(L, frame != nullptr && frame->dragging);
    return 1;
}
constexpr std::array<luaL_Reg, 35> kObjectMethods{
    luaL_Reg{.name = "SetSize", .func = setSize},
    luaL_Reg{.name = "GetSize", .func = getSize},
    // orig: Script_StopAnimating, in the region table 0x00AC1480 (docs/re/lua-api.md).
    luaL_Reg{.name = "StopAnimating", .func = objectStopAnimating},
    luaL_Reg{.name = "CreateAnimationGroup", .func = objectCreateAnimationGroup},
    luaL_Reg{.name = "GetAnimationGroups", .func = objectGetAnimationGroups},
    luaL_Reg{.name = "IsDragging", .func = objectIsDragging},
    luaL_Reg{.name = "GetName", .func = getName},
    luaL_Reg{.name = "GetObjectType", .func = getObjectType},
    luaL_Reg{.name = "IsObjectType", .func = isObjectType},
    luaL_Reg{.name = "GetParent", .func = getParent},
    luaL_Reg{.name = "IsForbidden", .func = returnFalse},
    luaL_Reg{.name = "Show", .func = show},
    luaL_Reg{.name = "Hide", .func = hide},
    luaL_Reg{.name = "IsShown", .func = isShown},
    luaL_Reg{.name = "IsVisible", .func = isVisible},
    luaL_Reg{.name = "SetAlpha", .func = setAlpha},
    luaL_Reg{.name = "GetAlpha", .func = getAlpha},
    luaL_Reg{.name = "SetParent", .func = setParent},
    luaL_Reg{.name = "IsProtected", .func = isProtected},
    luaL_Reg{.name = "CanChangeProtectedState", .func = canChangeProtectedState},
    luaL_Reg{.name = "SetPoint", .func = setPoint},
    luaL_Reg{.name = "ClearAllPoints", .func = clearAllPoints},
    luaL_Reg{.name = "SetAllPoints", .func = setAllPoints},
    luaL_Reg{.name = "SetWidth", .func = setWidth},
    luaL_Reg{.name = "SetHeight", .func = setHeight},
    luaL_Reg{.name = "GetWidth", .func = getWidth},
    luaL_Reg{.name = "GetHeight", .func = getHeight},
    luaL_Reg{.name = "GetLeft", .func = getEdge<&UiRect::left>},
    luaL_Reg{.name = "GetRight", .func = getEdge<&UiRect::right>},
    luaL_Reg{.name = "GetTop", .func = getEdge<&UiRect::top>},
    luaL_Reg{.name = "GetBottom", .func = getEdge<&UiRect::bottom>},
    luaL_Reg{.name = "GetCenter", .func = getCenter},
    luaL_Reg{.name = "GetRect", .func = getRect},
    luaL_Reg{.name = "GetNumPoints", .func = getNumPoints},
    luaL_Reg{.name = "GetPoint", .func = getPoint},
};

// --- frame scale -------------------------------------------------------------------------------

int setScale(lua_State* L) { // orig: Script_SetScale @ 0x004A6650
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetScale(scale)", displayName(frame));
    }
    const auto scale = static_cast<float>(lua_tonumber(L, 2));
    if (scale <= 0.0f) {
        return lua::raise(L, "{}:SetScale(): Scale must be > 0", displayName(frame));
    }
    frame.layout.scale = scale;
    return 0;
}
int getScale(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).layout.scale);
    return 1;
}
int getEffectiveScale(lua_State* L) {
    lua_pushnumber(L, effectiveScale(frameSelf(L)));
    return 1;
}
int getEffectiveAlpha(lua_State* L) {
    // orig: Script_GetEffectiveAlpha @ 0x0049F900: the object's own alpha times its parent's effective alpha
    // (the client's bytes +0xBC and +0xBD), as a number (1/255 per byte).
    lua_pushnumber(L, effectiveAlpha(self(L)));
    return 1;
}

// --- regions -----------------------------------------------------------------------------------

// Four numbers from stack index `first` (the fourth defaulting to 1) as a colour, kept in bytes as the
// client keeps it.
glm::vec4 colorArguments(lua_State* L, int first) {
    return quantizeColor(
        {static_cast<float>(luaL_checknumber(L, first)), static_cast<float>(luaL_checknumber(L, first + 1)),
         static_cast<float>(luaL_checknumber(L, first + 2)), static_cast<float>(luaL_optnumber(L, first + 3, 1.0))});
}
int pushColor(lua_State* L, const glm::vec4& color) {
    // The client's Lua getters multiply the stored byte by _kByteToUnit (float 0.00392156 @
    // 0x009EAD78), not by the float 1/255: 1 reads 0.9999978 and 0.82 reads 0.8196061 (T-0508).
    constexpr double kByteToUnit = 0.003921560011804104; // float32 0x3B80806E read as an x87 double
    for (int i = 0; i < 4; ++i) {
        const double scaled = std::clamp(static_cast<double>(color[i]), 0.0, 1.0) * 255.0;
        const auto byte = static_cast<double>(std::lround(scaled));
        lua_pushnumber(L, byte * kByteToUnit);
    }
    return 4;
}

// SetTexture(path) or SetTexture(r, g, b[, a]), a texture of one colour.
int setTexture(lua_State* L) {
    Region& region = regionSelf(L);
    if (lua_type(L, 2) == LUA_TNUMBER) {
        region.solidColor = colorArguments(L, 2);
        owner(L).setTexture(region, "");
    } else {
        region.solidColor.reset();
        owner(L).setTexture(region, lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "");
    }
    // orig: Script_SetTexture @ 0x0048C6F0 (docs/re/lua-api.md): 1 on success, nil when the file
    // cannot be loaded. We do not load files here, so only the success answer exists (T-0451).
    lua::pushFlag(L, true);
    return 1;
}
int getTexture(lua_State* L) {
    const Region& region = regionSelf(L);
    if (region.solidColor) {
        lua_pushstring(L, "SolidTexture");
    } else if (region.texture.empty()) {
        lua_pushnil(L);
    } else {
        // Without its extension: "UI-EmptySlot.blp" reads back "UI-EmptySlot" (checked live, T-0218).
        std::string_view path = region.texture;
        if (const auto dot = path.rfind('.');
            dot != std::string_view::npos && path.find_first_of("\\/", dot) == std::string_view::npos) {
            path = path.substr(0, dot);
        }
        pushString(L, path);
    }
    return 1;
}
// SetTexCoord(left, right, top, bottom) or the eight corner coordinates (ULx, ULy, LLx, LLy, URx, URy,
// LRx, LRy), as GetTexCoord gives them back.
int setTexCoord(lua_State* L) {
    Region& region = regionSelf(L);
    const auto number = [L](int i) { return static_cast<float>(luaL_checknumber(L, i)); };
    if (lua_gettop(L) >= 9) {
        for (int i = 0; i < 8; ++i) {
            region.texCoord.at(static_cast<std::size_t>(i)) = number(i + 2);
        }
    } else if (lua_gettop(L) >= 5) {
        const float left = number(2);
        const float right = number(3);
        const float top = number(4);
        const float bottom = number(5);
        region.texCoord = {left, top, left, bottom, right, top, right, bottom};
    } else {
        return lua::raise(L,
                          "Usage: {}:SetTexCoord(left, right, top, bottom) or "
                          "SetTexCoord(ULx, ULy, LLx, LLy, URx, URy, LRx, LRy)",
                          displayName(region));
    }
    return 0;
}
int getTexCoord(lua_State* L) {
    for (const float c : regionSelf(L).texCoord) {
        lua_pushnumber(L, c);
    }
    return 8;
}
int setBlendMode(lua_State* L) {
    Region& region = regionSelf(L);
    const auto mode = parseBlendMode(luaL_checkstring(L, 2));
    if (!mode) {
        return lua::raise(L, "{}:SetBlendMode(): Unknown blend mode: {}", displayName(region), lua_tostring(L, 2));
    }
    region.blend = *mode;
    return 0;
}
int getBlendMode(lua_State* L) {
    pushString(L, blendModeName(regionSelf(L).blend));
    return 1;
}
// SetDrawLayer("layer"): an unknown name changes nothing.
int setDrawLayer(lua_State* L) {
    Region& region = regionSelf(L);
    region.layer = parseDrawLayer(luaL_checkstring(L, 2)).value_or(region.layer);
    return 0;
}
int getDrawLayer(lua_State* L) {
    pushString(L, drawLayerName(regionSelf(L).layer));
    return 1;
}
// On a FontString it is the text's colour (GetTextColor answers it; checked live, T-0239).
int setVertexColor(lua_State* L) {
    Region& region = regionSelf(L);
    if (region.type() == "FontString") {
        region.font.color = colorArguments(L, 2);
    } else {
        region.setVertexColor(colorArguments(L, 2));
    }
    return 0;
}
int getVertexColor(lua_State* L) { return pushColor(L, regionSelf(L).vertexColor); }
int setRegionText(lua_State* L) {
    Region& region = regionSelf(L);
    // Script_SetText 0x0048D780 -> 0x00483910 resolves |4 before storing the text (GetText reads the
    // stored string; docs/re/ui.md "The plural escape", T-0507).
    region.text = resolvePluralText(lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "");
    region.gradientText = {};
    owner(L).updateTextSize(region);
    return 0;
}
// SetAlphaGradient(start, length) (orig: 0x0048D0F0 -> 0x00482230 -> 0x006C78F0): keeps both (truncated, as
// shorts) for the drawing and answers 1, or nil when the string's text object (Region::gradientText) refuses them:
// either negative, or `start` past its glyphs. A string without one (empty, hidden, not drawn since SetText) and a
// repeat of the values it took last answer 1. All measured on the original (docs/re/ui.md "SetAlphaGradient").
int setAlphaGradient(lua_State* L) {
    Region& region = regionSelf(L);
    if (lua_isnumber(L, 2) == 0 || lua_isnumber(L, 3) == 0) {
        return lua::raise(L, "Usage: {}:SetAlphaGradient(start, length)", displayName(region));
    }
    const int start = static_cast<int>(lua_tonumber(L, 2));
    const int length = static_cast<int>(lua_tonumber(L, 3));
    region.gradientStart = static_cast<std::int16_t>(start);
    region.gradientLength = static_cast<std::int16_t>(length);
    bool fading = true;
    auto& text = region.gradientText;
    if (!region.text.empty() && text.built) {
        if (start < 0 || length < 0) {
            fading = false;
        } else if (text.applied != std::pair{start, length}) {
            text.applied = {start, length};
            thread_local std::vector<TextPiece> pieces;
            fading = start < gradientGlyphCount(region.text, pieces);
        }
    }
    if (fading) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
    return 1;
}
int getRegionText(lua_State* L) {
    pushString(L, regionSelf(L).text);
    return 1;
}
// SetFormattedText(format, ...) is string.format into SetText.
int formatText(lua_State* L, std::string& out) {
    lua_getfield(L, LUA_GLOBALSINDEX, "string");
    lua_getfield(L, -1, "format");
    lua_remove(L, -2);
    lua_insert(L, 2);
    lua_call(L, lua_gettop(L) - 2, 1);
    out = (lua_isstring(L, -1) != 0) ? lua_tostring(L, -1) : "";
    return 0;
}
int setRegionFormattedText(lua_State* L) {
    Region& region = regionSelf(L);
    std::string formatted;
    const int results = formatText(L, formatted);
    region.text = resolvePluralText(formatted);
    region.gradientText = {};
    owner(L).updateTextSize(region);
    return results;
}

// --- fonts (a FontString's own, and <Font> objects) ----------------------------------------------

// The FontSpec a FontString, a Font object or a ScrollingMessageFrame (its lines') at stack index 1 has.
FontSpec& fontSpecSelf(lua_State* L) {
    ScriptObject& object = self(L);
    if (auto* font = dynamic_cast<FontObject*>(&object)) {
        return font->spec;
    }
    if (auto* frame = dynamic_cast<Frame*>(&object); frame != nullptr && frame->type() == "ScrollingMessageFrame") {
        return frame->messageLog.font;
    }
    return regionSelf(L).font; // anything else is the client's "non-framescript object" error
}
void fontChanged(lua_State* L) {
    if (auto* region = dynamic_cast<Region*>(&self(L))) {
        owner(L).updateTextSize(*region);
    } else if (auto* frame = dynamic_cast<Frame*>(&self(L))) {
        for (auto& message : frame->messageLog.messages) {
            message.measuredWidth = -1.0f; // measured again in the new font
        }
        owner(L).layoutMessageLog(*frame);
    }
}

// GetFont: file, height, flags (orig: 0x0048D510); nothing without a font.
int getFont(lua_State* L) {
    const FontSpec& spec = fontSpecSelf(L);
    if (spec.file.empty()) {
        return 0;
    }
    pushString(L, spec.file);
    lua_pushnumber(L, spec.height);
    // orig: Script_FontString_GetFont 0x0048D510 pushes FUN_008151E0's C string: "" when no flag is
    // set, not nil (T-0508). The local pushString turns an empty string into nil, so push it directly.
    lua::pushString(L, outlineFlags(spec));
    return 3;
}
// SetFont(file, height[, flags]) (orig: 0x0048D5B0): flags as GetFont gives them back.
int setFont(lua_State* L) {
    FontSpec& spec = fontSpecSelf(L);
    spec.file = luaL_checkstring(L, 2);
    spec.height = static_cast<float>(luaL_checknumber(L, 3));
    const std::string_view flags = lua_isstring(L, 4) != 0 ? lua_tostring(L, 4) : "";
    spec.outline = FontOutline::None;
    if (flags.contains("THICKOUTLINE")) {
        spec.outline = FontOutline::Thick;
    } else if (flags.contains("OUTLINE")) {
        spec.outline = FontOutline::Normal;
    }
    spec.monochrome = flags.contains("MONOCHROME");
    fontChanged(L);
    lua_pushnumber(L, 1);
    return 1;
}
// The font object SetFontObject's argument names: a font object, its name, or nil; the client's
// messages for a name it cannot find and for something that is not a font (orig: 0x0048D380).
const FontObject* fontObjectArgument(lua_State* L) {
    if (lua_isstring(L, 2) != 0) {
        const FontObject* font = owner(L).registry().findFont(lua_tostring(L, 2));
        if (font == nullptr) {
            lua::raise(L, "{}:SetFontObject(): Couldn't find font named {}", displayName(self(L)), lua_tostring(L, 2));
        }
        return font;
    }
    if (lua_istable(L, 2)) {
        const auto* font = dynamic_cast<FontObject*>(FrameScript::toObject(L, 2));
        if (font == nullptr) {
            lua::raise(L, "{}:SetFontObject(): Wrong object type, expected font", displayName(self(L)));
        }
        return font;
    }
    if (!lua_isnoneornil(L, 2)) {
        lua::raise(L, "Usage: {}:SetFontObject(font or \"font\" or nil)", displayName(self(L)));
    }
    return nullptr;
}
// SetFontObject(font or "font" or nil): the font object's settings, copied.
int setFontObject(lua_State* L) {
    FontSpec& spec = fontSpecSelf(L);
    const FontObject* font = fontObjectArgument(L);
    if (font != nullptr && font == dynamic_cast<FontObject*>(&self(L))) {
        lua::raise(L, "{}:SetFontObject(): Can't create a font object loop", displayName(self(L)));
    }
    if (font != nullptr) {
        spec = font->spec;
    }
    if (auto* region = dynamic_cast<Region*>(&self(L))) {
        region->fontObject = font != nullptr ? font->name() : "";
    } else if (auto* frame = dynamic_cast<Frame*>(&self(L))) {
        frame->messageLog.fontObject = font != nullptr ? font->name() : "";
    }
    fontChanged(L);
    return 0;
}
int getFontObject(lua_State* L) {
    const std::string* name = nullptr;
    if (const auto* region = dynamic_cast<Region*>(&self(L))) {
        name = &region->fontObject;
    } else if (const auto* frame = dynamic_cast<Frame*>(&self(L))) {
        name = &frame->messageLog.fontObject;
    }
    FontObject* font = name != nullptr && !name->empty() ? owner(L).registry().findFont(*name) : nullptr;
    if (font == nullptr) {
        return 0;
    }
    owner(L).push(*font);
    return 1;
}
int setJustifyH(lua_State* L) {
    fontSpecSelf(L).justifyH = luaL_checkstring(L, 2);
    return 0;
}
int setJustifyV(lua_State* L) {
    fontSpecSelf(L).justifyV = luaL_checkstring(L, 2);
    return 0;
}
int getJustifyH(lua_State* L) {
    pushString(L, fontSpecSelf(L).justifyH);
    return 1;
}
int getJustifyV(lua_State* L) {
    pushString(L, fontSpecSelf(L).justifyV);
    return 1;
}
int setSpacing(lua_State* L) {
    fontSpecSelf(L).spacing = static_cast<float>(luaL_checknumber(L, 2));
    fontChanged(L);
    return 0;
}
int setShadowOffset(lua_State* L) {
    FontSpec& spec = fontSpecSelf(L);
    spec.shadowX = static_cast<float>(luaL_checknumber(L, 2));
    spec.shadowY = static_cast<float>(luaL_checknumber(L, 3));
    fontChanged(L);
    return 0;
}
int setTextColor(lua_State* L) {
    fontSpecSelf(L).color = colorArguments(L, 2);
    return 0;
}
int getTextColor(lua_State* L) { return pushColor(L, fontSpecSelf(L).color); }
int setShadowColor(lua_State* L) {
    fontSpecSelf(L).shadowColor = colorArguments(L, 2);
    return 0;
}
int getShadowColor(lua_State* L) { return pushColor(L, fontSpecSelf(L).shadowColor); }
int getShadowOffset(lua_State* L) {
    const FontSpec& spec = fontSpecSelf(L);
    lua_pushnumber(L, spec.shadowX);
    lua_pushnumber(L, spec.shadowY);
    return 2;
}
int getSpacing(lua_State* L) {
    lua_pushnumber(L, fontSpecSelf(L).spacing);
    return 1;
}
int setTextHeight(lua_State* L) {
    fontSpecSelf(L).height = static_cast<float>(luaL_checknumber(L, 2));
    fontChanged(L);
    return 0;
}
// GetStringWidth / GetStringHeight: the text's own size, whatever size the FontString has (orig:
// 0x0048DE90 -> 0x00483E80, 0x0048DF00 -> 0x00483FA0). The width is the text's on one line even when the FontString
// wraps it (measured, T-0333: a tooltip description wrapped to 230 answered 561).
int getStringWidth(lua_State* L) {
    const Region& region = regionSelf(L);
    // The client measures at the FontString's effective scale and divides by it (0x00483E80), so the
    // answer is in unscaled UI units whatever the parent's scale. T-0478.
    const float scale = effectiveScale(region);
    const auto size = owner(L).textSize ? owner(L).textSize(region.font, region.text, 0.0f, scale) : std::nullopt;
    lua_pushnumber(L, size ? size->first : 0.0f);
    return 1;
}
int getStringHeight(lua_State* L) {
    const Region& region = regionSelf(L);
    const float scale = effectiveScale(region);
    const auto size =
        owner(L).textSize ? owner(L).textSize(region.font, region.text, region.layout.width, scale) : std::nullopt;
    lua_pushnumber(L, size ? size->second : 0.0f);
    return 1;
}

constexpr std::array<luaL_Reg, 3> kRegionMethods{
    luaL_Reg{.name = "SetDrawLayer", .func = setDrawLayer},
    luaL_Reg{.name = "GetDrawLayer", .func = getDrawLayer},
    luaL_Reg{.name = "SetVertexColor", .func = setVertexColor},
};
// SetRotation(angle[, cx, cy]) (orig: 0x0048C860): turns the texture coordinates about (cx, cy), the
// middle by default. Kept in Region::rotation; the drawing does not turn them yet.
int setTextureRotation(lua_State* L) {
    Region& region = regionSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetRotation(angle, [cx, cy])", displayName(region));
    }
    region.rotation = static_cast<float>(lua_tonumber(L, 2));
    return 0;
}

constexpr std::array<luaL_Reg, 12> kTextureMethods{
    luaL_Reg{.name = "SetRotation", .func = setTextureRotation},
    luaL_Reg{.name = "SetTexture", .func = setTexture},
    luaL_Reg{.name = "GetTexture", .func = getTexture},
    luaL_Reg{.name = "SetTexCoord", .func = setTexCoord},
    luaL_Reg{.name = "GetTexCoord", .func = getTexCoord},
    luaL_Reg{.name = "SetBlendMode", .func = setBlendMode},
    luaL_Reg{.name = "GetBlendMode", .func = getBlendMode},
    luaL_Reg{.name = "GetVertexColor", .func = getVertexColor},
    luaL_Reg{.name = "SetDesaturated", .func = accept},
    luaL_Reg{.name = "SetGradient", .func = accept},
    luaL_Reg{.name = "SetGradientAlpha", .func = accept},
    luaL_Reg{.name = "SetTexCoordModifiesRect", .func = accept},
};
constexpr std::array<luaL_Reg, 24> kFontStringMethods{
    luaL_Reg{.name = "SetText", .func = setRegionText},
    luaL_Reg{.name = "GetText", .func = getRegionText},
    luaL_Reg{.name = "SetFormattedText", .func = setRegionFormattedText},
    luaL_Reg{.name = "SetTextColor", .func = setTextColor},
    luaL_Reg{.name = "GetTextColor", .func = getTextColor},
    luaL_Reg{.name = "SetFontObject", .func = setFontObject},
    luaL_Reg{.name = "GetFontObject", .func = getFontObject},
    luaL_Reg{.name = "SetFont", .func = setFont},
    luaL_Reg{.name = "GetFont", .func = getFont},
    luaL_Reg{.name = "SetJustifyH", .func = setJustifyH},
    luaL_Reg{.name = "SetJustifyV", .func = setJustifyV},
    luaL_Reg{.name = "GetJustifyH", .func = getJustifyH},
    luaL_Reg{.name = "GetJustifyV", .func = getJustifyV},
    luaL_Reg{.name = "SetNonSpaceWrap", .func = accept},
    luaL_Reg{.name = "SetShadowColor", .func = setShadowColor},
    luaL_Reg{.name = "GetShadowColor", .func = getShadowColor},
    luaL_Reg{.name = "SetShadowOffset", .func = setShadowOffset},
    luaL_Reg{.name = "GetShadowOffset", .func = getShadowOffset},
    luaL_Reg{.name = "SetSpacing", .func = setSpacing},
    luaL_Reg{.name = "GetSpacing", .func = getSpacing},
    luaL_Reg{.name = "SetTextHeight", .func = setTextHeight},
    luaL_Reg{.name = "GetStringWidth", .func = getStringWidth},
    luaL_Reg{.name = "GetStringHeight", .func = getStringHeight},
    luaL_Reg{.name = "SetAlphaGradient", .func = setAlphaGradient},
};
// A <Font> object's own (orig: the CSimpleFont table): the font settings, without a place or a text.
constexpr std::array kFontMethods{
    luaL_Reg{.name = "GetName", .func = getName},
    luaL_Reg{.name = "GetObjectType", .func = getObjectType},
    luaL_Reg{.name = "IsObjectType", .func = isObjectType},
    luaL_Reg{.name = "GetFont", .func = getFont},
    luaL_Reg{.name = "SetFont", .func = setFont},
    luaL_Reg{.name = "SetFontObject", .func = setFontObject},
    luaL_Reg{.name = "SetJustifyH", .func = setJustifyH},
    luaL_Reg{.name = "SetJustifyV", .func = setJustifyV},
    luaL_Reg{.name = "GetJustifyH", .func = getJustifyH},
    luaL_Reg{.name = "GetJustifyV", .func = getJustifyV},
    luaL_Reg{.name = "SetSpacing", .func = setSpacing},
    luaL_Reg{.name = "GetSpacing", .func = getSpacing},
    luaL_Reg{.name = "SetTextColor", .func = setTextColor},
    luaL_Reg{.name = "GetTextColor", .func = getTextColor},
    luaL_Reg{.name = "SetShadowColor", .func = setShadowColor},
    luaL_Reg{.name = "GetShadowColor", .func = getShadowColor},
    luaL_Reg{.name = "SetShadowOffset", .func = setShadowOffset},
    luaL_Reg{.name = "GetShadowOffset", .func = getShadowOffset},
    luaL_Reg{.name = "IsForbidden", .func = returnFalse},
};

// --- frames ------------------------------------------------------------------------------------

int registerEvent(lua_State* L) {
    Frame& frame = frameSelf(L);
    owner(L).registerEvent(frame, luaL_checkstring(L, 2));
    lua_pushnumber(L, 1);
    return 1;
}
int unregisterEvent(lua_State* L) {
    Frame& frame = frameSelf(L);
    owner(L).unregisterEvent(frame, luaL_checkstring(L, 2));
    return 0;
}
int unregisterAllEvents(lua_State* L) {
    owner(L).unregisterAllEvents(frameSelf(L));
    return 0;
}
int isEventRegistered(lua_State* L) {
    Frame& frame = frameSelf(L);
    const std::string_view event = luaL_checkstring(L, 2);
    // orig: Script_IsEventRegistered @ 0x0049F160 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L,
                  std::ranges::any_of(frame.events(), [&](const std::string& e) { return core::iequals(e, event); }));
    return 1;
}

// orig: CAnimationGroup_Script_SetScript @ 0x004A7650 (docs/re/lua-api.md), T-0337.
int setScript(lua_State* L) {
    ScriptObject& object = self(L);
    const char* name = luaL_checkstring(L, 2);
    if (!FrameScript::handlerFormat(object.type(), name)) {
        return lua::raise(L, "{}:SetScript(): {} doesn't have a \"{}\" script", displayName(object),
                          object.type().c_str(), name);
    }
    int ref = 0;
    if (lua_isfunction(L, 3)) {
        lua_pushvalue(L, 3);
        ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    owner(L).setHandler(object, name, ref);
    return 0;
}
// orig: CAnimationGroup_Script_GetScript @ 0x004A7540 (docs/re/lua-api.md), T-0337.
int getScript(lua_State* L) {
    const ScriptObject& object = self(L);
    const int ref = object.script(luaL_checkstring(L, 2));
    if (ref == 0) {
        lua_pushnil(L);
    } else {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    }
    return 1;
}
int hasScript(lua_State* L) {
    const ScriptObject& object = self(L);
    // orig: CSimpleFrame_Script_HasScript @ 0x0049EAB0 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, FrameScript::handlerFormat(object.type(), luaL_checkstring(L, 2)).has_value());
    return 1;
}
// HookScript: the old handler, then the hook, with the same arguments.
int hookedHandler(lua_State* L) {
    const int n = lua_gettop(L);
    for (int which = 1; which <= 2; ++which) {
        lua_pushvalue(L, lua_upvalueindex(which));
        for (int i = 1; i <= n; ++i) {
            lua_pushvalue(L, i);
        }
        lua_call(L, n, 0);
    }
    return 0;
}
// orig: CAnimationGroup_Script_HookScript @ 0x004A7780 (docs/re/lua-api.md), T-0337.
int hookScript(lua_State* L) {
    ScriptObject& object = self(L);
    const char* name = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    if (!FrameScript::handlerFormat(object.type(), name)) {
        return lua::raise(L, "{}:HookScript(): {} doesn't have a \"{}\" script", displayName(object),
                          object.type().c_str(), name);
    }
    const int old = object.script(name);
    if (old == 0) {
        lua_pushvalue(L, 3);
    } else {
        lua_rawgeti(L, LUA_REGISTRYINDEX, old);
        lua_pushvalue(L, 3);
        lua_pushcclosure(L, hookedHandler, 2);
    }
    owner(L).setHandler(object, name, luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

int setId(lua_State* L) {
    frameSelf(L).setId(static_cast<int>(luaL_checknumber(L, 2)));
    return 0;
}
int getId(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).id());
    return 1;
}

// Attributes live in a table of the frame's own; OnAttributeChanged runs on every set.
void pushAttributes(lua_State* L, Frame& frame) {
    if (frame.attributes() == 0) {
        lua_newtable(L);
        frame.setAttributes(luaL_ref(L, LUA_REGISTRYINDEX));
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, frame.attributes());
}
int setAttribute(lua_State* L) {
    Frame& frame = frameSelf(L);
    luaL_checkstring(L, 2);
    lua_settop(L, 3);
    pushAttributes(L, frame);
    lua_pushvalue(L, 2);
    lua_pushvalue(L, 3);
    lua_settable(L, -3);
    lua_pop(L, 1);
    lua_pushvalue(L, 2);
    lua_pushvalue(L, 3);
    owner(L).run(frame, "OnAttributeChanged", 2);
    return 0;
}
// GetAttribute("name") or GetAttribute(prefix, "name", suffix) (orig: Script_GetAttribute 0x0049F2D0). The second
// form is the secure buttons' modifier lookup: prefix..name..suffix, then "*"..name..suffix, prefix..name.."*",
// "*"..name.."*" and name, the first one set (SecureButton_GetModifiedAttribute asks "alt-ctrl-", "type", "1").
int getAttribute(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_gettop(L) == 4 && lua_isstring(L, 3) != 0) {
        const std::string_view prefix = lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "";
        const std::string_view name = lua_tostring(L, 3);
        const std::string_view suffix = lua_isstring(L, 4) != 0 ? lua_tostring(L, 4) : "";
        pushAttributes(L, frame);
        for (const auto& [before, after] : {
                 std::pair{prefix, suffix},
                 std::pair{std::string_view("*"), suffix},
                 std::pair{prefix, std::string_view("*")},
                 std::pair{std::string_view("*"), std::string_view("*")},
                 std::pair{std::string_view(), std::string_view()},
             }) {
            std::string key;
            key.reserve(before.size() + name.size() + after.size());
            key.append(before).append(name).append(after);
            lua_pushlstring(L, key.data(), key.size());
            lua_gettable(L, -2);
            if (!lua_isnil(L, -1)) {
                return 1;
            }
            lua_pop(L, 1);
        }
        lua_pushnil(L);
        return 1;
    }
    luaL_checkstring(L, 2);
    pushAttributes(L, frame);
    lua_pushvalue(L, 2);
    lua_gettable(L, -2);
    return 1;
}

int getChildren(lua_State* L) {
    const Frame& frame = frameSelf(L);
    const FrameScript& script = owner(L);
    const auto children = frame.children();
    lua_checkstack(L, static_cast<int>(children.size()) + 1);
    for (Frame* child : children) {
        script.push(*child);
    }
    return static_cast<int>(children.size());
}
int getRegions(lua_State* L) {
    const Frame& frame = frameSelf(L);
    const FrameScript& script = owner(L);
    const auto regions = frame.regions();
    lua_checkstack(L, static_cast<int>(regions.size()) + 1);
    for (Region* region : regions) {
        script.push(*region);
    }
    return static_cast<int>(regions.size());
}
// SetFrameStrata("strata") (orig: 0x0049E880): the frame and its children.
int setFrameStrata(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetFrameStrata(level)", displayName(frame));
    }
    const auto strata = parseFrameStrata(lua_tostring(L, 2));
    if (!strata) {
        return lua::raise(L, "{}:SetFrameStrata(): Unknown frame strata: {}", displayName(frame), lua_tostring(L, 2));
    }
    frame.setStrata(*strata);
    return 0;
}
int getFrameStrata(lua_State* L) {
    pushString(L, frameStrataName(frameSelf(L).strata));
    return 1;
}
// SetFrameLevel(level) (orig: 0x0049E9D0).
int setFrameLevel(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetFrameLevel(level)", displayName(frame));
    }
    const int level = static_cast<int>(lua_tonumber(L, 2));
    if (level < 0) {
        return lua::raise(L, "{}:SetFrameLevel(): Passed negative frame level: {}", displayName(frame), level);
    }
    frame.setLevel(level);
    return 0;
}
int getFrameLevel(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).level);
    return 1;
}
// EnableMouse / IsMouseEnabled, EnableKeyboard / IsKeyboardEnabled: the frame's flag (no argument: off).
template <bool Frame::* Flag> int setFrameFlag(lua_State* L) {
    frameSelf(L).*Flag = lua_toboolean(L, 2) != 0;
    return 0;
}
template <bool Frame::* Flag> int getFrameFlag(lua_State* L) {
    // orig: Script_IsMouseEnabled @ 0x004A1060 / Script_IsKeyboardEnabled @ 0x004A0F60: 1 or nil.
    lua::pushFlag(L, frameSelf(L).*Flag);
    return 1;
}
int setToplevel(lua_State* L) {
    frameSelf(L).toplevel = lua_toboolean(L, 2) != 0;
    return 0;
}
int isToplevel(lua_State* L) {
    // orig: Script_IsToplevel @ 0x0049FC30 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, frameSelf(L).toplevel);
    return 1;
}
// SetMovable/SetResizable and their getters (orig: 0x004A0800/0x004A0850 and
// 0x004A0980/0x004A09D0) only touch the frame flags 0x100/0x200; the getters push 1 or nil.
int setMovable(lua_State* L) {
    frameSelf(L).movable = lua_toboolean(L, 2) != 0;
    return 0;
}
int getMovable(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).movable);
    return 1;
}
int setResizable(lua_State* L) {
    frameSelf(L).resizable = lua_toboolean(L, 2) != 0;
    return 0;
}
int getResizable(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).resizable);
    return 1;
}
// RegisterForDrag("LeftButton", ...) (orig: Script_RegisterForDrag 0x004A0E20 -> the mask at frame +0x118;
// no arguments clears it, as in 0x00A0E20's first branch).
int registerForDrag(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.dragMask = 0;
    for (int i = 2; i <= lua_gettop(L); ++i) {
        frame.dragMask |= parseMouseButtonMask(luaL_checkstring(L, i));
    }
    return 0;
}
// Script_StartMoving 0x004A0A40: the flag 0x100 is checked and the top's capture +0xD0C set to the frame;
// Script_StopMovingOrSizing 0x004A0C20 clears that capture, but only when this frame owns it.
int startMoving(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (!frame.movable) {
        return lua::raise(L, "Frame %s is not movable", displayName(frame));
    }
    owner(L).startMoving(frame);
    return 0;
}
int stopMovingOrSizing(lua_State* L) {
    if (owner(L).moving() == &frameSelf(L)) {
        owner(L).stopMoving();
    }
    return 0;
}
int setClampedToScreen(lua_State* L) {
    frameSelf(L).clampedToScreen = lua_toboolean(L, 2) != 0;
    return 0;
}
int isClampedToScreen(lua_State* L) {
    // orig: Script_IsClampedToScreen @ 0x004A0DC0 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, frameSelf(L).clampedToScreen);
    return 1;
}
int setHitRectInsets(lua_State* L) {
    auto& insets = frameSelf(L).hitRectInsets;
    for (int i = 0; i < 4; ++i) {
        insets.at(static_cast<std::size_t>(i)) = static_cast<float>(luaL_checknumber(L, i + 2));
    }
    return 0;
}
int getHitRectInsets(lua_State* L) {
    for (const float inset : frameSelf(L).hitRectInsets) {
        lua_pushnumber(L, inset);
    }
    return 4;
}
// SetBackdrop({bgFile=, edgeFile=, tile=, tileSize=, edgeSize=, insets={left=, right=, top=, bottom=}})
// or SetBackdrop(nil).
int setBackdrop(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (!lua_istable(L, 2)) {
        owner(L).setBackdrop(frame, std::nullopt);
        return 0;
    }
    const auto field = [L](int table, const char* key) {
        lua_getfield(L, table, key);
        return lua_gettop(L);
    };
    const auto string = [&](const char* key) {
        const int at = field(2, key);
        std::string out = lua_isstring(L, at) != 0 ? lua_tostring(L, at) : "";
        lua_pop(L, 1);
        return out;
    };
    const auto number = [&](int table, const char* key, float fallback) {
        const int at = field(table, key);
        const float out = lua_isnumber(L, at) != 0 ? static_cast<float>(lua_tonumber(L, at)) : fallback;
        lua_pop(L, 1);
        return out;
    };
    Backdrop b;
    b.bgFile = string("bgFile");
    b.edgeFile = string("edgeFile");
    b.tile = (lua_getfield(L, 2, "tile"), lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    b.tileSize = number(2, "tileSize", b.tileSize);
    b.edgeSize = number(2, "edgeSize", b.edgeSize);
    if (const int insets = field(2, "insets"); lua_istable(L, insets)) {
        b.insetLeft = number(insets, "left", 0.0f);
        b.insetRight = number(insets, "right", 0.0f);
        b.insetTop = number(insets, "top", 0.0f);
        b.insetBottom = number(insets, "bottom", 0.0f);
    }
    lua_pop(L, 1);
    if (frame.backdrop) { // the colours stay
        b.color = frame.backdrop->color;
        b.borderColor = frame.backdrop->borderColor;
    }
    owner(L).setBackdrop(frame, std::move(b));
    return 0;
}
// SetBackdropColor / SetBackdropBorderColor (r, g, b[, a]): the background's or the edge's pieces.
template <bool Border> int setBackdropColor(lua_State* L) {
    Frame& frame = frameSelf(L);
    const glm::vec4 color = colorArguments(L, 2);
    if (!frame.backdrop) {
        return 0;
    }
    (Border ? frame.backdrop->borderColor : frame.backdrop->color) = color;
    for (std::size_t i = 0; i < frame.backdrop->pieces.size(); ++i) {
        if (Region* piece = frame.backdrop->pieces.at(i); piece != nullptr && (i != 0) == Border) {
            piece->setVertexColor(color);
        }
    }
    return 0;
}
template <bool Border> int getBackdropColor(lua_State* L) {
    const Frame& frame = frameSelf(L);
    if (!frame.backdrop) {
        return 0;
    }
    return pushColor(L, Border ? frame.backdrop->borderColor : frame.backdrop->color);
}
int getNumChildren(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).children().size()));
    return 1;
}
int getNumRegions(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).regions().size()));
    return 1;
}

// CreateTexture / CreateFontString([name[, layer[, inherits]]]) (orig: Script_CreateTexture 0x004A2010,
// Script_CreateFontString 0x004A2240; docs/re/ui.md). The layer is parsed by FrameXML_ParseDrawLayer
// (0x00814F60) and defaults to ARTWORK; an unknown name leaves that default. Argument 4 counts only when
// it is a string (lua_type 4): a FontString first tries a Font object (0x00496F70), then both try a
// virtual region template (0x00812CE0), with the client's two Lua errors.
int createRegion(lua_State* L, std::string_view type) {
    Frame& frame = frameSelf(L);
    const FrameScript& script = owner(L);
    const std::string name = (lua_isstring(L, 2) != 0) ? resolveParentName(lua_tostring(L, 2), &frame) : std::string{};
    DrawLayer layer = DrawLayer::Artwork;
    if (lua_isstring(L, 3) != 0) {
        layer = parseDrawLayer(lua_tostring(L, 3)).value_or(layer);
    }
    const bool hasInherits = lua_type(L, 4) == LUA_TSTRING;
    const std::string inherits = hasInherits ? lua_tostring(L, 4) : std::string{};
    const FontObject* font = type == "FontString" && hasInherits ? script.registry().findFont(inherits) : nullptr;
    const char* method = type == "Texture" ? "CreateTexture" : "CreateFontString";
    if (hasInherits && font == nullptr) {
        const Template* entry = script.registry().findTemplate(inherits);
        if (entry == nullptr) {
            return lua::raise(L, "{}:{}(): Couldn't find inherited node \"{}\"", displayName(frame), method, inherits);
        }
        if (entry->inUse) {
            return lua::raise(L, "{}:{}(): Recursively inherited node \"{}\"", displayName(frame), method, inherits);
        }
    }
    // The loader is the client's creation path for a templated region: it applies the template's font,
    // look and layout, then the region's PostLoadXML. Plain regions and font objects do neither.
    FrameFactory* factory = script.frameFactory();
    Region* region = nullptr;
    if (hasInherits && font == nullptr && factory != nullptr) {
        region = factory->createRegionFromLua(type, name, frame, layer, inherits);
    } else {
        region = &script.registry().createRegion(type, name, frame);
        region->layer = layer;
        if (font != nullptr) {
            region->font = font->spec;
            region->fontObject = font->name();
            script.updateTextSize(*region);
        }
    }
    script.push(*region);
    return 1;
}
int createTexture(lua_State* L) { return createRegion(L, "Texture"); }
int createFontString(lua_State* L) { return createRegion(L, "FontString"); }

// GetBoundsRect(): left, bottom, width and height of what the frame covers - its rectangle, its shown regions' and
// its shown children's, recursively. The client asks a virtual (0x0049E700 -> vfunc +0x64) that was not followed
// further; GlueDialog sizes itself to an HTML text this way (its blocks hang below the frame's own rectangle).
// NOLINTNEXTLINE(misc-no-recursion) down the frame tree, which has no cycles (reparent refuses them)
void addBounds(const Frame& frame, const Screen& screen, std::optional<UiRect>& bounds) {
    const auto add = [&](const ScriptObject& object) {
        const auto rect = layoutRect(object, screen);
        if (!rect) {
            return;
        }
        if (!bounds) {
            bounds = *rect;
            return;
        }
        bounds->left = std::min(bounds->left, rect->left);
        bounds->right = std::max(bounds->right, rect->right);
        bounds->bottom = std::min(bounds->bottom, rect->bottom);
        bounds->top = std::max(bounds->top, rect->top);
    };
    add(frame);
    for (const Region* region : frame.regions()) {
        if (region->shown()) {
            add(*region);
        }
    }
    for (const Frame* child : frame.children()) {
        if (child->shown()) {
            addBounds(*child, screen, bounds);
        }
    }
}
int getBoundsRect(lua_State* L) {
    std::optional<UiRect> bounds;
    addBounds(frameSelf(L), screenOf(L), bounds);
    if (!bounds) {
        return 0;
    }
    lua_pushnumber(L, bounds->left);
    lua_pushnumber(L, bounds->bottom);
    lua_pushnumber(L, bounds->right - bounds->left);
    lua_pushnumber(L, bounds->top - bounds->bottom);
    return 4;
}

// SetClampRectInsets(left, right, top, bottom) (orig: 0x004A0310) and its getter: how far past its
// edges a clamped frame may go. Applied by the moving capture in InputRouter::moveFrame (T-0504).
int setClampRectInsets(lua_State* L) {
    Frame& frame = frameSelf(L);
    for (int i = 0; i < 4; ++i) {
        if (lua_isnumber(L, i + 2) == 0) {
            return lua::raise(L, "Usage: {}:SetClampRectInsets(left, right, top, bottom)", displayName(frame));
        }
        frame.clampInsets[static_cast<std::size_t>(i)] = static_cast<float>(lua_tonumber(L, i + 2));
    }
    return 0;
}
int getClampRectInsets(lua_State* L) {
    for (const float inset : frameSelf(L).clampInsets) {
        lua_pushnumber(L, inset);
    }
    return 4;
}
// IgnoreDepth(ignore) (orig: 0x004A1D80): a boolean, else the usage error. Stereo depth is not drawn.
int ignoreDepth(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_type(L, 2) != LUA_TBOOLEAN) {
        return lua::raise(L, "Usage: {}:IgnoreDepth(ignore)", displayName(frame));
    }
    frame.ignoreDepth = lua_toboolean(L, 2) != 0;
    return 0;
}
int isIgnoringDepth(lua_State* L) {
    // orig: Script_IsIgnoringDepth @ 0x004A1E00 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, frameSelf(L).ignoreDepth);
    return 1;
}
int setDepth(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetDepth(depth)", displayName(frame));
    }
    frame.depth = static_cast<float>(lua_tonumber(L, 2));
    return 0;
}
int getDepth(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).depth);
    return 1;
}

constexpr std::array<luaL_Reg, 66> kFrameMethods{
    luaL_Reg{.name = "SetClampRectInsets", .func = setClampRectInsets},
    luaL_Reg{.name = "GetClampRectInsets", .func = getClampRectInsets},
    luaL_Reg{.name = "IgnoreDepth", .func = ignoreDepth},
    luaL_Reg{.name = "IsIgnoringDepth", .func = isIgnoringDepth},
    luaL_Reg{.name = "SetDepth", .func = setDepth},
    luaL_Reg{.name = "GetDepth", .func = getDepth},
    luaL_Reg{.name = "GetEffectiveDepth", .func = getDepth}, // no parent adds depth: nothing is drawn in stereo
    luaL_Reg{.name = "EnableDrawLayer", .func = accept},     // every layer draws
    luaL_Reg{.name = "DisableDrawLayer", .func = accept},
    luaL_Reg{.name = "GetBoundsRect", .func = getBoundsRect},
    luaL_Reg{.name = "RegisterEvent", .func = registerEvent},
    luaL_Reg{.name = "UnregisterEvent", .func = unregisterEvent},
    luaL_Reg{.name = "UnregisterAllEvents", .func = unregisterAllEvents},
    luaL_Reg{.name = "IsEventRegistered", .func = isEventRegistered},
    luaL_Reg{.name = "SetScript", .func = setScript},
    luaL_Reg{.name = "GetScript", .func = getScript},
    luaL_Reg{.name = "HasScript", .func = hasScript},
    luaL_Reg{.name = "HookScript", .func = hookScript},
    luaL_Reg{.name = "SetID", .func = setId},
    luaL_Reg{.name = "GetID", .func = getId},
    luaL_Reg{.name = "SetAttribute", .func = setAttribute},
    luaL_Reg{.name = "GetAttribute", .func = getAttribute},
    luaL_Reg{.name = "GetChildren", .func = getChildren},
    luaL_Reg{.name = "GetRegions", .func = getRegions},
    luaL_Reg{.name = "GetNumChildren", .func = getNumChildren},
    luaL_Reg{.name = "GetNumRegions", .func = getNumRegions},
    luaL_Reg{.name = "CreateTexture", .func = createTexture},
    luaL_Reg{.name = "CreateFontString", .func = createFontString},
    luaL_Reg{.name = "IsMouseOver", .func = isMouseOver},
    luaL_Reg{.name = "GetScale", .func = getScale},
    luaL_Reg{.name = "GetEffectiveScale", .func = getEffectiveScale},
    luaL_Reg{.name = "GetEffectiveAlpha", .func = getEffectiveAlpha},
    luaL_Reg{.name = "GetFrameLevel", .func = getFrameLevel},
    luaL_Reg{.name = "GetFrameStrata", .func = getFrameStrata},
    luaL_Reg{.name = "IsMouseEnabled", .func = getFrameFlag<&Frame::mouseEnabled>},
    luaL_Reg{.name = "IsKeyboardEnabled", .func = getFrameFlag<&Frame::keyboardEnabled>},
    // orig: Script_IsUserPlaced @ 0x004A0D00: 1 or nil, so our static "no" is nil (T-0451).
    luaL_Reg{.name = "IsUserPlaced", .func = returnNil},
    // Stacking, input and backdrop; moving and sizing flags are kept, the frames do not move or resize yet.
    luaL_Reg{.name = "SetFrameLevel", .func = setFrameLevel},
    luaL_Reg{.name = "SetFrameStrata", .func = setFrameStrata},
    luaL_Reg{.name = "SetScale", .func = setScale},
    luaL_Reg{.name = "EnableMouse", .func = setFrameFlag<&Frame::mouseEnabled>},
    luaL_Reg{.name = "EnableKeyboard", .func = setFrameFlag<&Frame::keyboardEnabled>},
    luaL_Reg{.name = "EnableMouseWheel", .func = accept},
    luaL_Reg{.name = "SetBackdrop", .func = setBackdrop},
    luaL_Reg{.name = "SetBackdropColor", .func = setBackdropColor<false>},
    luaL_Reg{.name = "GetBackdropColor", .func = getBackdropColor<false>},
    luaL_Reg{.name = "SetBackdropBorderColor", .func = setBackdropColor<true>},
    luaL_Reg{.name = "GetBackdropBorderColor", .func = getBackdropColor<true>},
    luaL_Reg{.name = "SetMovable", .func = setMovable},
    luaL_Reg{.name = "IsMovable", .func = getMovable},
    luaL_Reg{.name = "SetResizable", .func = setResizable},
    luaL_Reg{.name = "IsResizable", .func = getResizable},
    luaL_Reg{.name = "RegisterForDrag", .func = registerForDrag},
    luaL_Reg{.name = "SetToplevel", .func = setToplevel},
    luaL_Reg{.name = "IsToplevel", .func = isToplevel},
    luaL_Reg{.name = "Raise", .func = accept},
    luaL_Reg{.name = "Lower", .func = accept},
    luaL_Reg{.name = "SetClampedToScreen", .func = setClampedToScreen},
    luaL_Reg{.name = "IsClampedToScreen", .func = isClampedToScreen},
    luaL_Reg{.name = "SetHitRectInsets", .func = setHitRectInsets},
    luaL_Reg{.name = "GetHitRectInsets", .func = getHitRectInsets},
    luaL_Reg{.name = "StartMoving", .func = startMoving},
    luaL_Reg{.name = "StopMovingOrSizing", .func = stopMovingOrSizing},
    luaL_Reg{.name = "SetUserPlaced", .func = accept},
    luaL_Reg{.name = "SetMinResize", .func = accept},
    luaL_Reg{.name = "SetMaxResize", .func = accept},
};

// --- buttons -----------------------------------------------------------------------------------

// A button's text is its ButtonText's (orig: CSimpleButton::SetText into its font string).
void buttonTextChanged(lua_State* L, Frame& frame) {
    if (Region* text = frame.part("ButtonText")) {
        text->text = frame.text();
        owner(L).updateTextSize(*text);
    } else {
        owner(L).applyButtonFont(frame); // makes it
    }
}
int setFrameText(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.text() = lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "";
    buttonTextChanged(L, frame);
    return 0;
}
int getFrameText(lua_State* L) {
    pushString(L, frameSelf(L).text());
    return 1;
}
int setFrameFormattedText(lua_State* L) {
    Frame& frame = frameSelf(L);
    const int results = formatText(L, frame.text());
    buttonTextChanged(L, frame);
    return results;
}
// GetTextWidth / GetTextHeight on a button: its text's own size, unwrapped (its ButtonText's
// GetStringWidth); 0 without one. The glue sizes buttons with it: SetWidth(self:GetTextWidth() + 50).
std::pair<float, float> buttonTextSize(lua_State* L) {
    const Region* text = frameSelf(L).part("ButtonText");
    if (text == nullptr || !owner(L).textSize) {
        return {0.0f, 0.0f};
    }
    return owner(L).textSize(text->font, text->text, 0.0f, effectiveScale(*text)).value_or(std::pair{0.0f, 0.0f});
}
int getButtonTextWidth(lua_State* L) {
    lua_pushnumber(L, buttonTextSize(L).first);
    return 1;
}
int getButtonTextHeight(lua_State* L) {
    lua_pushnumber(L, buttonTextSize(L).second);
    return 1;
}
// SetNormalFontObject / SetDisabledFontObject / SetHighlightFontObject(font or "font").
template <std::string Frame::* Font> int setButtonFontObject(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isstring(L, 2) != 0) {
        frame.*Font = lua_tostring(L, 2);
    } else if (const auto* font = dynamic_cast<FontObject*>(FrameScript::toObject(L, 2))) {
        frame.*Font = font->name();
    }
    owner(L).applyButtonFont(frame);
    return 0;
}
int enable(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (!frame.enabled()) {
        frame.setEnabled(true);
        owner(L).updateButtonLook(frame);
        owner(L).run(frame, "OnEnable");
    }
    return 0;
}
int disable(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (frame.enabled()) {
        frame.setEnabled(false);
        owner(L).updateButtonLook(frame);
        owner(L).run(frame, "OnDisable");
    }
    return 0;
}
// IsEnabled on a Slider (orig: CSimpleSlider_Script_IsEnabled @ 0x00972050, table 0x00b2ce20) pushes 1 or nil;
// a Button (orig: CSimpleButton_Script_IsEnabled @ 0x00977170, table 0x00b2d418) always pushes a number, 1 or 0
// (T-0451).
int isEnabled(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).enabled());
    return 1;
}
int isButtonEnabled(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).enabled() ? 1.0 : 0.0);
    return 1;
}
// Click([button[, down]]): PreClick, OnClick, PostClick on an enabled button.
int click(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (!frame.enabled()) {
        return 0;
    }
    FrameScript& script = owner(L);
    const char* button = luaL_optstring(L, 2, "LeftButton");
    const bool down = lua_toboolean(L, 3) != 0;
    for (const char* handler : {"PreClick", "OnClick", "PostClick"}) {
        lua_pushstring(L, button);
        lua::pushBoolean(L, static_cast<int>(down));
        script.run(frame, handler, 2);
    }
    return 0;
}
int setChecked(lua_State* L) {
    Frame& frame = frameSelf(L);
    // A number, as the original reads it: SetChecked(0) and SetChecked("0") uncheck (checked live, T-0218).
    const bool checked = lua_isboolean(L, 2) ? lua_toboolean(L, 2) != 0 : lua_tonumber(L, 2) != 0.0;
    frame.setValue(checked ? 1.0f : 0.0f);
    owner(L).updateButtonLook(frame);
    return 0;
}
// SetButtonState("NORMAL" or "PUSHED"[, locked]); GetButtonState answers "DISABLED" for a disabled one.
int setButtonState(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.pushed = core::iequals(luaL_checkstring(L, 2), "PUSHED");
    owner(L).updateButtonLook(frame);
    return 0;
}
int getButtonState(lua_State* L) {
    const Frame& frame = frameSelf(L);
    const char* state = frame.pushed ? "PUSHED" : "NORMAL";
    lua_pushstring(L, frame.enabled() ? state : "DISABLED");
    return 1;
}
// RegisterForClicks("LeftButtonUp", "RightButtonDown", "AnyUp", ...): which presses and releases click the
// button; none registered, none do (orig: CSimpleButton::RegisterForClicks).
int registerForClicks(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.clickUp = 0;
    frame.clickDown = 0;
    constexpr std::array<std::string_view, 5> kButtons{
        "LeftButton", "RightButton", "MiddleButton", "Button4", "Button5",
    };
    for (int i = 2; i <= lua_gettop(L); ++i) {
        const std::string_view name = luaL_checkstring(L, i);
        const bool up = name.ends_with("Up");
        if (!up && !name.ends_with("Down")) {
            continue;
        }
        const std::string_view which = name.substr(0, name.size() - (up ? 2 : 4));
        std::uint8_t bits = 0;
        if (core::iequals(which, "Any")) {
            bits = 0x1F;
        }
        for (std::size_t b = 0; b < kButtons.size(); ++b) {
            if (core::iequals(which, kButtons[b])) {
                bits = static_cast<std::uint8_t>(1U << b);
            }
        }
        (up ? frame.clickUp : frame.clickDown) |= bits;
    }
    return 0;
}
template <bool Locked> int lockHighlight(lua_State* L) {
    frameSelf(L).highlightLocked = Locked;
    return 0;
}
int getChecked(lua_State* L) {
    if (frameSelf(L).value() != 0) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

// The part getters: GetNormalTexture, GetFontString, GetThumbTexture, ... (nil without that part).
template <const char* Role> int getPart(lua_State* L) {
    const Frame& frame = frameSelf(L);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-array-to-pointer-decay) Role names a static char array
    if (Region* region = frame.part(Role)) {
        owner(L).push(*region);
    } else {
        lua_pushnil(L);
    }
    return 1;
}
// SetNormalTexture and friends (orig: 0x00977A70(state, name)): a path makes the part's texture if the
// button has none (in the part's layer, over the whole button, as <NormalTexture> does) and sets its file;
// a texture object becomes the part; nil removes the part. Anything else is the usage error.
template <const char* Role, DrawLayer Layer> int setPart(lua_State* L) {
    Frame& frame = frameSelf(L);
    const std::string_view role = Role; // NOLINT(cppcoreguidelines-pro-bounds-array-to-pointer-decay) a char[] NTTP
    const auto it = std::ranges::find_if(frame.parts(), [&](const auto& p) { return core::iequals(p.first, role); });
    if (lua_istable(L, 2)) {
        auto* texture = dynamic_cast<Region*>(FrameScript::toObject(L, 2));
        if (texture == nullptr || texture->type() != "Texture") {
            return lua::raise(L, "{}:Set{}(): Wrong object type, expected texture", displayName(frame), role);
        }
        if (it != frame.parts().end()) {
            it->second = texture;
        } else {
            frame.parts().emplace_back(std::string(role), texture);
        }
        return 0;
    }
    if (lua_isnoneornil(L, 2)) {
        if (it != frame.parts().end()) {
            frame.parts().erase(it);
        }
        return 0;
    }
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:Set{}(texture or \"texture\")", displayName(frame), role);
    }
    Region* texture = it != frame.parts().end() ? it->second : nullptr;
    if (texture == nullptr) {
        texture = &owner(L).registry().createRegion("Texture", {}, frame);
        texture->layer = Layer;
        texture->setPoint(FramePoint::TopLeft, Anchor{});
        texture->setPoint(FramePoint::BottomRight, Anchor{.relativePoint = FramePoint::BottomRight});
        frame.parts().emplace_back(std::string(role), texture);
    }
    texture->texture = lua_tostring(L, 2);
    return 0;
}

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays) these are the frame part names, and they are
// non-type template arguments (getPart<kNormalTexture>): a std::string_view is not a structural
// type, so the character arrays stay.
constexpr char kNormalTexture[] = "NormalTexture", kPushedTexture[] = "PushedTexture",
               kDisabledTexture[] = "DisabledTexture", kHighlightTexture[] = "HighlightTexture",
               kCheckedTexture[] = "CheckedTexture", kDisabledCheckedTexture[] = "DisabledCheckedTexture",
               kButtonText[] = "ButtonText", kThumbTexture[] = "ThumbTexture", kBarTexture[] = "BarTexture";
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)

constexpr std::array<luaL_Reg, 27> kButtonMethods{
    luaL_Reg{.name = "GetNormalTexture", .func = getPart<kNormalTexture>},
    luaL_Reg{.name = "GetPushedTexture", .func = getPart<kPushedTexture>},
    luaL_Reg{.name = "GetDisabledTexture", .func = getPart<kDisabledTexture>},
    luaL_Reg{.name = "GetHighlightTexture", .func = getPart<kHighlightTexture>},
    luaL_Reg{.name = "GetFontString", .func = getPart<kButtonText>},
    luaL_Reg{.name = "SetText", .func = setFrameText},
    luaL_Reg{.name = "GetText", .func = getFrameText},
    luaL_Reg{.name = "SetFormattedText", .func = setFrameFormattedText},
    luaL_Reg{.name = "Enable", .func = enable},
    luaL_Reg{.name = "Disable", .func = disable},
    luaL_Reg{.name = "IsEnabled", .func = isButtonEnabled},
    luaL_Reg{.name = "Click", .func = click},
    luaL_Reg{.name = "GetTextWidth", .func = getButtonTextWidth},
    luaL_Reg{.name = "GetTextHeight", .func = getButtonTextHeight},
    luaL_Reg{.name = "GetButtonState", .func = getButtonState},
    luaL_Reg{.name = "RegisterForClicks", .func = registerForClicks},
    luaL_Reg{.name = "SetNormalTexture", .func = setPart<kNormalTexture, DrawLayer::Artwork>},
    luaL_Reg{.name = "SetPushedTexture", .func = setPart<kPushedTexture, DrawLayer::Artwork>},
    luaL_Reg{.name = "SetHighlightTexture", .func = setPart<kHighlightTexture, DrawLayer::Highlight>},
    luaL_Reg{.name = "SetDisabledTexture", .func = setPart<kDisabledTexture, DrawLayer::Artwork>},
    luaL_Reg{.name = "SetNormalFontObject", .func = setButtonFontObject<&Frame::normalFont>},
    luaL_Reg{.name = "SetHighlightFontObject", .func = setButtonFontObject<&Frame::highlightFont>},
    luaL_Reg{.name = "SetDisabledFontObject", .func = setButtonFontObject<&Frame::disabledFont>},
    luaL_Reg{.name = "SetButtonState", .func = setButtonState},
    luaL_Reg{.name = "LockHighlight", .func = lockHighlight<true>},
    luaL_Reg{.name = "UnlockHighlight", .func = lockHighlight<false>},
    luaL_Reg{.name = "SetFontString", .func = accept},
};
constexpr std::array<luaL_Reg, 6> kCheckButtonMethods{
    luaL_Reg{.name = "SetChecked", .func = setChecked},
    luaL_Reg{.name = "GetChecked", .func = getChecked},
    luaL_Reg{.name = "SetCheckedTexture", .func = accept},
    luaL_Reg{.name = "SetDisabledCheckedTexture", .func = accept},
    luaL_Reg{.name = "GetCheckedTexture", .func = getPart<kCheckedTexture>},
    luaL_Reg{.name = "GetDisabledCheckedTexture", .func = getPart<kDisabledCheckedTexture>},
};

// --- edit boxes --------------------------------------------------------------------------------

int setFocus(lua_State* L) {
    owner(L).setFocus(&frameSelf(L));
    return 0;
}
int clearFocus(lua_State* L) {
    Frame& frame = frameSelf(L);
    FrameScript& script = owner(L);
    if (script.focus() == &frame) {
        script.setFocus(nullptr);
    }
    return 0;
}
int hasFocus(lua_State* L) {
    Frame& frame = frameSelf(L);
    lua::pushBoolean(L, static_cast<int>(owner(L).focus() == &frame));
    return 1;
}
// SetText on an edit box (orig: Script_SetText 0x00975E80): a string (or a number) else the usage error, then
// 0x00966580 with userInput false. The same text runs no OnTextChanged: the help frame's empty ticket box gets
// SetText("") at every UPDATE_TICKET, and its ScrollingEdit_OnTextChanged would read a cursorOffset no
// OnCursorChanged has set yet (UIPanelTemplates.lua:365).
int setEditText(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetText(\"text\")", lua::displayName(frame));
    }
    owner(L).replaceEditText(frame, lua_tostring(L, 2), false);
    return 0;
}
int getEditText(lua_State* L) {
    const std::string& text = frameSelf(L).text();
    lua_pushlstring(L, text.data(), text.size()); // "" rather than nil, like the client
    return 1;
}
// Characters, not bytes.
int getNumLetters(lua_State* L) {
    const std::string& text = frameSelf(L).text();
    std::size_t letters = 0;
    for (std::size_t at = 0; at < text.size(); at += core::utf8Length(text, at)) {
        ++letters;
    }
    lua_pushnumber(L, static_cast<double>(letters));
    return 1;
}
int getNumber(lua_State* L) {
    lua_pushnumber(L, std::strtod(frameSelf(L).text().c_str(), nullptr));
    return 1;
}
int insertText(lua_State* L) {
    owner(L).insertEditText(frameSelf(L), luaL_checkstring(L, 2), false);
    return 0;
}
template <int Frame::EditBox::* Limit> int setEditLimit(lua_State* L) {
    frameSelf(L).edit.*Limit = std::max(0, static_cast<int>(luaL_checknumber(L, 2)));
    return 0;
}
template <int Frame::EditBox::* Limit> int getEditLimit(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).edit.*Limit);
    return 1;
}
template <bool Frame::EditBox::* Flag> int setEditFlag(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.edit.*Flag = lua_toboolean(L, 2) != 0;
    owner(L).showEditText(frame); // a password box shows its text again as '*'
    return 0;
}
template <bool Frame::EditBox::* Flag> int getEditFlag(lua_State* L) {
    // orig: Script_IsAutoFocus @ 0x00975A20 / Script_IsNumeric @ 0x00975C30 /
    // Script_IsPassword @ 0x00975CE0 (docs/re/lua-api.md): 1 or nil, T-0451.
    lua::pushFlag(L, frameSelf(L).edit.*Flag);
    return 1;
}
// 1 or nil, as the client answers IsMultiLine (0x00975B80) and GetAltArrowKeyMode (0x009768E0).
template <bool Frame::EditBox::* Flag> int getEditFlagOne(lua_State* L) {
    if (frameSelf(L).edit.*Flag) {
        lua_pushnumber(L, 1.0);
    } else {
        lua_pushnil(L);
    }
    return 1;
}
// SetMultiLine(on) (orig: 0x00975B30 -> 0x00965F20): Up and Down move between lines instead of through the history.
// The client also wraps the box's FontString and gives it the box's height; our FontString already wraps to the
// resolved box width, and the edit box's caret and selection follow those visual lines (T-0504).
// SetAltArrowKeyMode(on) (orig: 0x00976890 -> 0x00962C30): the ignoreArrows flag.
template <bool Frame::EditBox::* Flag> int setEditKeyFlag(lua_State* L) {
    frameSelf(L).edit.*Flag = lua_toboolean(L, 2) != 0;
    return 0;
}
// AddHistoryLine("text") (orig: 0x00976110 -> 0x00964690): exactly one argument after the box.
int addHistoryLine(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_gettop(L) != 2) {
        return lua::raise(L, R"(Usage: {}:AddHistoryLine("text"))", displayName(frame));
    }
    const char* line = lua_tostring(L, 2);
    frame.edit.history.add(line != nullptr ? line : "");
    return 0;
}
// ClearHistory() (orig: 0x009761A0 -> 0x00964720).
int clearHistory(lua_State* L) {
    frameSelf(L).edit.history.clear();
    return 0;
}
// GetHistoryLines() (orig: 0x00976720): the ring's size.
int getHistoryLines(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).edit.history.size()));
    return 1;
}
// SetHistoryLines(n) (orig: 0x00976770 -> 0x00966FD0): a number above 0, truncated.
int setHistoryLines(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) != 0) {
        if (const auto lines = static_cast<long long>(lua_tonumber(L, 2)); lines > 0) {
            frame.edit.history.resize(static_cast<std::size_t>(lines));
            return 0;
        }
    }
    return lua::raise(L, "Usage: {}:SetHistoryLines(numLines)", displayName(frame));
}
// SetCursorPosition(n): n bytes in, kept inside the text on a UTF-8 codepoint boundary (cursor unit not
// checked against the client, T-0294); GetCursorPosition answers it.
int setCursorPosition(lua_State* L) {
    Frame& frame = frameSelf(L);
    const auto at = static_cast<std::size_t>(std::max(0.0, luaL_checknumber(L, 2)));
    frame.edit.cursor = core::utf8Floor(frame.text(), at);
    owner(L).updateEditLook(frame);
    owner(L).editCursorChanged(frame);
    return 0;
}
int getCursorPosition(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).edit.cursor));
    return 1;
}
// HighlightText([start[, end]]) (orig: 0x00976080 -> 0x00963140): select bytes start..end, truncated numbers, start
// clamped to the text, an end below 0 or past the text or before start meaning the text's end; no arguments: all.
int highlightText(lua_State* L) {
    Frame& frame = frameSelf(L);
    const auto size = static_cast<double>(frame.text().size());
    const double start = lua_isnumber(L, 2) != 0 ? std::trunc(lua_tonumber(L, 2)) : 0.0;
    const double end = lua_isnumber(L, 3) != 0 ? std::trunc(lua_tonumber(L, 3)) : -1.0;
    const double from = std::clamp(start, 0.0, size);
    const double to = end < 0.0 || end >= size || end < from ? size : end;
    frame.edit.selStart = static_cast<std::size_t>(from);
    frame.edit.selEnd = static_cast<std::size_t>(to);
    owner(L).updateEditLook(frame);
    return 0;
}

// GetUTF8CursorPosition() (orig: 0x00976A70 -> 0x0076EEE0): the characters before the cursor, not its bytes.
int getUtf8CursorPosition(lua_State* L) {
    const Frame& frame = frameSelf(L);
    const std::size_t at = core::utf8Floor(frame.text(), frame.edit.cursor);
    const std::string_view before = std::string_view(frame.text()).substr(0, at);
    const auto characters =
        std::ranges::count_if(before, [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; });
    lua_pushnumber(L, static_cast<double>(characters));
    return 1;
}
int setTextInsets(lua_State* L) {
    auto& insets = frameSelf(L).edit.textInsets;
    for (std::size_t i = 0; i < insets.size(); ++i) {
        insets[i] = static_cast<float>(luaL_optnumber(L, static_cast<int>(i) + 2, 0.0));
    }
    owner(L).placeEditText(frameSelf(L));
    return 0;
}
int getTextInsets(lua_State* L) {
    for (const float inset : frameSelf(L).edit.textInsets) {
        lua_pushnumber(L, inset);
    }
    return 4;
}

// GetInputLanguage() (orig: 0x00976800): the name of the edit box's input language (the table at
// 0x00B2CBE0 by its index, 0 = "ROMAN"); nothing switches it yet.
int getInputLanguage(lua_State* L) {
    frameSelf(L);
    lua_pushstring(L, "ROMAN");
    return 1;
}

constexpr std::array<luaL_Reg, 36> kEditBoxMethods{
    luaL_Reg{.name = "GetInputLanguage", .func = getInputLanguage},
    luaL_Reg{.name = "SetText", .func = setEditText},
    luaL_Reg{.name = "GetText", .func = getEditText},
    luaL_Reg{.name = "Insert", .func = insertText},
    luaL_Reg{.name = "SetFocus", .func = setFocus},
    luaL_Reg{.name = "ClearFocus", .func = clearFocus},
    luaL_Reg{.name = "HasFocus", .func = hasFocus},
    luaL_Reg{.name = "GetNumLetters", .func = getNumLetters},
    luaL_Reg{.name = "GetNumber", .func = getNumber},
    luaL_Reg{.name = "SetMaxLetters", .func = setEditLimit<&Frame::EditBox::maxLetters>},
    luaL_Reg{.name = "GetMaxLetters", .func = getEditLimit<&Frame::EditBox::maxLetters>},
    luaL_Reg{.name = "SetMaxBytes", .func = setEditLimit<&Frame::EditBox::maxBytes>},
    luaL_Reg{.name = "GetMaxBytes", .func = getEditLimit<&Frame::EditBox::maxBytes>},
    luaL_Reg{.name = "SetNumeric", .func = setEditFlag<&Frame::EditBox::numeric>},
    luaL_Reg{.name = "IsNumeric", .func = getEditFlag<&Frame::EditBox::numeric>},
    luaL_Reg{.name = "SetPassword", .func = setEditFlag<&Frame::EditBox::password>},
    luaL_Reg{.name = "IsPassword", .func = getEditFlag<&Frame::EditBox::password>},
    luaL_Reg{.name = "SetAutoFocus", .func = setEditFlag<&Frame::EditBox::autoFocus>},
    luaL_Reg{.name = "IsAutoFocus", .func = getEditFlag<&Frame::EditBox::autoFocus>},
    luaL_Reg{.name = "SetCursorPosition", .func = setCursorPosition},
    luaL_Reg{.name = "GetCursorPosition", .func = getCursorPosition},
    luaL_Reg{.name = "GetUTF8CursorPosition", .func = getUtf8CursorPosition},
    luaL_Reg{.name = "SetTextInsets", .func = setTextInsets},
    luaL_Reg{.name = "GetTextInsets", .func = getTextInsets},
    luaL_Reg{.name = "SetHistoryLines", .func = setHistoryLines},
    luaL_Reg{.name = "GetHistoryLines", .func = getHistoryLines},
    luaL_Reg{.name = "AddHistoryLine", .func = addHistoryLine},
    luaL_Reg{.name = "ClearHistory", .func = clearHistory},
    luaL_Reg{.name = "SetMultiLine", .func = setEditKeyFlag<&Frame::EditBox::multiLine>},
    luaL_Reg{.name = "IsMultiLine", .func = getEditFlagOne<&Frame::EditBox::multiLine>},
    luaL_Reg{.name = "SetAltArrowKeyMode", .func = setEditKeyFlag<&Frame::EditBox::ignoreArrows>},
    luaL_Reg{.name = "GetAltArrowKeyMode", .func = getEditFlagOne<&Frame::EditBox::ignoreArrows>},
    // The selection is not drawn yet.
    luaL_Reg{.name = "HighlightText", .func = highlightText},
    luaL_Reg{.name = "SetTextColor", .func = accept},
    luaL_Reg{.name = "SetFontObject", .func = accept},
    luaL_Reg{.name = "SetBlinkSpeed", .func = accept},
};

// --- sliders and status bars -------------------------------------------------------------------

int setMinMaxValues(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.setMinValue(static_cast<float>(luaL_checknumber(L, 2)));
    frame.setMaxValue(static_cast<float>(luaL_checknumber(L, 3)));
    lua_pushnumber(L, frame.minValue());
    lua_pushnumber(L, frame.maxValue());
    owner(L).run(frame, "OnMinMaxChanged", 2);
    const float clamped = std::clamp(frame.value(), frame.minValue(), std::max(frame.minValue(), frame.maxValue()));
    if (clamped != frame.value()) {
        frame.setValue(clamped);
        lua_pushnumber(L, frame.value());
        owner(L).run(frame, "OnValueChanged", 1);
    }
    return 0;
}
int getMinMaxValues(lua_State* L) {
    const Frame& frame = frameSelf(L);
    lua_pushnumber(L, frame.minValue());
    lua_pushnumber(L, frame.maxValue());
    return 2;
}
int setValue(lua_State* L) {
    Frame& frame = frameSelf(L);
    const float value = std::clamp(static_cast<float>(luaL_checknumber(L, 2)), frame.minValue(),
                                   std::max(frame.minValue(), frame.maxValue()));
    if (value == frame.value()) {
        return 0;
    }
    frame.setValue(value);
    lua_pushnumber(L, value);
    owner(L).run(frame, "OnValueChanged", 1);
    return 0;
}
int getValue(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).value());
    return 1;
}

// SetStatusBarColor(r, g, b[, a]) and GetStatusBarColor(): the bar texture's vertex colour, kept for a texture set
// later (orig: vfunc +0xE8, as <BarColor>).
int setStatusBarColor(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.barColor = colorArguments(L, 2);
    if (Region* bar = frame.part("BarTexture")) {
        bar->setVertexColor(*frame.barColor);
    }
    return 0;
}
int getStatusBarColor(lua_State* L) { return pushColor(L, frameSelf(L).barColor.value_or(glm::vec4(1.0f))); }
// SetStatusBarTexture("file") sets the bar texture's image; given a texture object, that texture becomes the bar,
// its corners pinned to the bar (orig: 0x00971650 -> 0x00961720). A file for a bar with no texture would make one
// (not wired: FrameXML's bars all have theirs).
int setStatusBarTexture(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (auto* region = dynamic_cast<Region*>(FrameScript::toObject(L, 2));
        region != nullptr && region->type() == "Texture") {
        region->clearPoints();
        for (const FramePoint p :
             {FramePoint::BottomLeft, FramePoint::BottomRight, FramePoint::TopLeft, FramePoint::TopRight}) {
            region->setPoint(p, Anchor{.relativeTo = &frame, .relativePoint = p});
        }
        if (frame.barColor) {
            region->setVertexColor(*frame.barColor);
        }
        std::erase_if(frame.parts(), [](const auto& part) { return part.first == "BarTexture"; });
        frame.parts().emplace_back("BarTexture", region);
    } else if (Region* bar = frame.part("BarTexture"); bar != nullptr && lua_isstring(L, 2) != 0) {
        bar->solidColor.reset();
        owner(L).setTexture(*bar, lua_tostring(L, 2));
    }
    return 0;
}

constexpr std::array<luaL_Reg, 12> kValueMethods{
    luaL_Reg{.name = "SetMinMaxValues", .func = setMinMaxValues},
    luaL_Reg{.name = "GetMinMaxValues", .func = getMinMaxValues},
    luaL_Reg{.name = "SetValue", .func = setValue},
    luaL_Reg{.name = "GetValue", .func = getValue},
    luaL_Reg{.name = "SetValueStep", .func = accept},
    luaL_Reg{.name = "SetOrientation", .func = accept},
    luaL_Reg{.name = "SetStatusBarColor", .func = setStatusBarColor},
    luaL_Reg{.name = "GetStatusBarColor", .func = getStatusBarColor},
    luaL_Reg{.name = "SetStatusBarTexture", .func = setStatusBarTexture},
    luaL_Reg{.name = "SetThumbTexture", .func = accept},
    luaL_Reg{.name = "GetThumbTexture", .func = getPart<kThumbTexture>},
    luaL_Reg{.name = "GetStatusBarTexture", .func = getPart<kBarTexture>},
};

// A slider can be disabled too (a status bar cannot; checked live, T-0239).
constexpr std::array kSliderMethods{
    luaL_Reg{.name = "Enable", .func = enable},
    luaL_Reg{.name = "Disable", .func = disable},
    luaL_Reg{.name = "IsEnabled", .func = isEnabled},
};

// --- scroll frames, models, message frames -----------------------------------------------------

// SetScrollChild(frame) and GetScrollChild() (orig: 0x00972210 / 0x00972410: the child's table, else
// nil). The internal helper 0x0096B3A0 clears the old child's parent, parents the new one and pins
// its TOPLEFT with the current offsets (0x0096B1C0) before marking the ranges dirty.
int setScrollChild(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnoneornil(L, 2)) {
        if (frame.scrollChild != nullptr) {
            std::ignore = frame.scrollChild->reparent(nullptr);
        }
        frame.scrollChild = nullptr;
        frame.scrollFrame.rangeDirty = true;
        return 0;
    }
    auto* child = dynamic_cast<Frame*>(FrameScript::toObject(L, 2));
    if (child == nullptr) {
        return lua::raise(L, "Usage: {}:SetScrollChild(frame)", displayName(frame));
    }
    for (const Frame* at = &frame; at != nullptr; at = at->parent()) {
        if (at == child) {
            return lua::raise(L, "%s:SetScrollChild(): Would create a loop adding child %s", displayName(frame),
                              displayName(*child));
        }
    }
    if (frame.scrollChild == child) {
        return 0;
    }
    if (frame.scrollChild != nullptr) {
        std::ignore = frame.scrollChild->reparent(nullptr);
    }
    frame.scrollChild = child;
    std::ignore = child->reparent(&frame);
    positionScrollChild(frame);
    frame.scrollFrame.rangeDirty = true;
    return 0;
}
int getScrollChild(lua_State* L) {
    const Frame& frame = frameSelf(L);
    if (frame.scrollChild == nullptr) {
        return returnNil(L);
    }
    owner(L).push(*frame.scrollChild);
    return 1;
}

// The offsets and ranges (orig: the Lua table at 0x00B2CE90). The client keeps them in rect units
// (+0x2AC/+0x2B0 and +0x2A4/+0x2A8) and only converts on the way in and out through DDC; ours are
// kept in the UI units the getters answer (docs/re/ui.md "Layout"). The setters ignore a change
// smaller than the original's 0x009F1224 = 2^-20 (0x0096B440 / 0x0096B480); like the client they do
// not clamp to the range - the slider's SetValue does that.
constexpr float kScrollEpsilon = 0x1p-20f;

int setHorizontalScroll(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetHorizontalScroll(offset)", displayName(frame));
    }
    const auto offset = static_cast<float>(luaL_checknumber(L, 2));
    if (std::abs(offset - frame.scrollFrame.horizontalOffset) < kScrollEpsilon) {
        return 0;
    }
    frame.scrollFrame.horizontalOffset = offset;
    positionScrollChild(frame);
    lua_pushnumber(L, offset);
    owner(L).run(frame, "OnHorizontalScroll", 1);
    return 0;
}
int setVerticalScroll(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: {}:SetVerticalScroll(offset)", displayName(frame));
    }
    const auto offset = static_cast<float>(luaL_checknumber(L, 2));
    if (std::abs(offset - frame.scrollFrame.verticalOffset) < kScrollEpsilon) {
        return 0;
    }
    frame.scrollFrame.verticalOffset = offset;
    positionScrollChild(frame);
    lua_pushnumber(L, offset);
    owner(L).run(frame, "OnVerticalScroll", 1);
    return 0;
}
int getHorizontalScroll(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).scrollFrame.horizontalOffset);
    return 1;
}
int getVerticalScroll(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).scrollFrame.verticalOffset);
    return 1;
}

// UpdateScrollChildRect (0x009727B0) only sets the flag at +0x29C. The range is worked out on the
// frame's next layer update (0x0096B5A0), which also fires OnScrollRangeChanged; the Lua call returns
// nothing and the getters read the cached ranges (0x009726F0/0x00972750). Do not consume the flag here:
// a script that asks for the range straight after FrameXML resizes the child sees the old answer.
int scriptUpdateScrollChildRect(lua_State* L) {
    frameSelf(L).scrollFrame.rangeDirty = true;
    return 0;
}
int getHorizontalScrollRange(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).scrollFrame.horizontalRange);
    return 1;
}
int getVerticalScrollRange(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).scrollFrame.verticalRange);
    return 1;
}

// Cooldown frames (orig: CGCooldown's methods, table 0x00AD13A4): the sweep DrawList draws over the frame.
int setCooldown(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0 || lua_isnumber(L, 3) == 0) {
        return lua::raise(L, "Usage: {}:SetCooldown(start, duration)", lua::displayName(frame));
    }
    // orig: 0x005ECE80 rounds both to whole ms (a 64-bit integer, kept as 32 bits); 0x005ECD70 starts the sweep
    // over (not in the star's second), loads the textures and shows the frame.
    const auto ms = [&](int index) {
        return static_cast<std::uint32_t>(static_cast<std::int64_t>(std::llround(lua_tonumber(L, index) * 1000.0)));
    };
    auto& c = frame.cooldown;
    c.startMs = ms(2);
    c.durationMs = ms(3);
    c.elapsedMs = 0;
    c.finishing = false;
    c.set = true;
    owner(L).setShown(frame, true);
    return 0;
}
int setReverse(lua_State* L) {
    frameSelf(L).cooldown.reverse = lua_toboolean(L, 2) != 0;
    return 0;
}
int getReverse(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).cooldown.reverse);
    return 1;
}
int setDrawEdge(lua_State* L) {
    frameSelf(L).cooldown.drawEdge = lua_toboolean(L, 2) != 0;
    return 0;
}
int getDrawEdge(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).cooldown.drawEdge);
    return 1;
}
constexpr auto kCooldownMethods = std::to_array<luaL_Reg>({
    {.name = "SetCooldown", .func = setCooldown},
    {.name = "SetReverse", .func = setReverse},
    {.name = "GetReverse", .func = getReverse},
    {.name = "SetDrawEdge", .func = setDrawEdge},
    {.name = "GetDrawEdge", .func = getDrawEdge},
});

constexpr std::array<luaL_Reg, 9> kScrollFrameMethods{
    luaL_Reg{.name = "SetScrollChild", .func = setScrollChild},
    luaL_Reg{.name = "GetScrollChild", .func = getScrollChild},
    luaL_Reg{.name = "SetVerticalScroll", .func = setVerticalScroll},
    luaL_Reg{.name = "SetHorizontalScroll", .func = setHorizontalScroll},
    luaL_Reg{.name = "GetVerticalScroll", .func = getVerticalScroll},
    luaL_Reg{.name = "GetHorizontalScroll", .func = getHorizontalScroll},
    luaL_Reg{.name = "GetVerticalScrollRange", .func = getVerticalScrollRange},
    luaL_Reg{.name = "GetHorizontalScrollRange", .func = getHorizontalScrollRange},
    luaL_Reg{.name = "UpdateScrollChildRect", .func = scriptUpdateScrollChildRect},
};
// Model frames (orig: CSimpleModel's methods, table 0x00B2CB10). The host draws the scene from Frame::model.

// SetModel("file") (orig: 0x00960530): a file that is no model is the client's error, and the frame has none.
int setModel(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:SetModel("file"))", displayName(frame));
    }
    std::string path = lua_tostring(L, 2);
    if (!owner(L).setModel(frame, path)) {
        return lua::raise(L, "Invalid model file: {}", path);
    }
    return 0;
}
// GetModel() (orig: 0x009605D0) answers the model's path; without one it pushes nothing yet returns one
// value, which is whatever tops the stack (the frame itself when called with no arguments).
int getModel(lua_State* L) {
    const Frame& frame = frameSelf(L);
    if (!frame.model.file.empty()) {
        lua_pushstring(L, frame.model.file.c_str());
    }
    return 1;
}
int clearModel(lua_State* L) {
    owner(L).setModel(frameSelf(L), {});
    return 0;
}
// A number argument at 2 or the client's "Usage: <name>:<method>(<arguments>)" (the model methods' pattern).
double modelNumber(lua_State* L, std::string_view usage) {
    if (lua_isnumber(L, 2) == 0) {
        lua::raise(L, "Usage: {}:{}", displayName(self(L)), usage);
    }
    return lua_tonumber(L, 2);
}
// SetCamera(index) (orig: 0x00960970 -> 0x0095F9F0): a camera the model lacks leaves none; asked before
// the model is there, it waits for it (setModel).
int setCamera(lua_State* L) {
    auto& model = frameSelf(L).model;
    const auto index = static_cast<long long>(std::round(modelNumber(L, "SetCamera(index)")));
    const bool known = !model.file.empty();
    model.camera = index >= 0 && (!known || std::cmp_less(index, model.cameraCount)) ? static_cast<int>(index) : -1;
    return 0;
}
// SetSequence(sequence) (orig: 0x009607E0): an animation id up to 506.
int setSequence(lua_State* L) {
    Frame& frame = frameSelf(L);
    constexpr long long kLastSequence = 0x1FA;
    const auto id = static_cast<long long>(std::round(modelNumber(L, "SetSequence(sequence)")));
    if (id < 0 || id >= kLastSequence) {
        return lua::raise(L, "Error: {}:SetSequence(sequence) exceeds valid range of 0 - {}", displayName(frame),
                          kLastSequence);
    }
    frame.model.sequence = static_cast<int>(id);
    frame.model.timeMs = 0.0;
    ++frame.model.sequenceSerial;
    return 0;
}
// SetSequenceTime(sequence, time) (orig: 0x009608B0 -> 0x0095F610): the sequence rounded, the time in ms truncated,
// no range check; CM2Model_SetAnimation(-1, sequence, -1, time, 1.0, 0, 1) starts it there. Without a model
// (+0x2A0) nothing changes.
int setSequenceTime(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isnumber(L, 2) == 0 || lua_isnumber(L, 3) == 0) {
        return lua::raise(L, "Usage: {}:SetSequenceTime(sequence, time)", displayName(frame));
    }
    const double time = std::trunc(lua_tonumber(L, 3));
    const auto id = static_cast<long long>(std::nearbyint(lua_tonumber(L, 2)));
    auto& model = frame.model;
    if (model.file.empty()) {
        return 0;
    }
    model.sequence = static_cast<int>(id);
    model.timeMs = time;
    ++model.sequenceSerial;
    return 0;
}
// ReplaceIconTexture("texture") (orig: 0x00961120 -> 0x00960320): a string (or a number) or the usage error; with
// a model loaded, the image goes into the model's texture type 14 (CM2Model_ReplaceTexture 0x00825260), which
// FrameXML's ItemAnimTemplate (ForcedBackpackItem.mdx) shows. Without a model nothing is kept for a later one.
int replaceIconTexture(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:ReplaceIconTexture("texture"))", displayName(frame));
    }
    if (!frame.model.file.empty()) {
        frame.model.iconTexture = lua_tostring(L, 2);
    }
    return 0;
}
int setModelScale(lua_State* L) {
    frameSelf(L).model.scale = static_cast<float>(modelNumber(L, "SetScale(scale)"));
    return 0;
}
int getModelScale(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).model.scale);
    return 1;
}
// SetFogColor(r, g, b[, a]) turns the fog on (orig: 0x009611A0); ClearFog turns it off and keeps the rest.
int setFogColor(lua_State* L) {
    auto& model = frameSelf(L).model;
    model.fogColor = colorArguments(L, 2);
    model.fog = true;
    return 0;
}
int getFogColor(lua_State* L) { return pushColor(L, frameSelf(L).model.fogColor); }
int clearFog(lua_State* L) {
    frameSelf(L).model.fog = false;
    return 0;
}
// SetFogNear/SetFogFar take any number from Lua (the XML's are at least 0; orig: 0x009612D0, 0x009613A0).
int setFogNear(lua_State* L) {
    frameSelf(L).model.fogNear = static_cast<float>(modelNumber(L, "SetFogNear(value)"));
    return 0;
}
int getFogNear(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).model.fogNear);
    return 1;
}
int setFogFar(lua_State* L) {
    frameSelf(L).model.fogFar = static_cast<float>(modelNumber(L, "SetFogFar(value)"));
    return 0;
}
int getFogFar(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).model.fogFar);
    return 1;
}
int setGlow(lua_State* L) {
    frameSelf(L).model.glow = static_cast<float>(modelNumber(L, "SetGlow(value)"));
    return 0;
}
// SetFacing(facing) / GetFacing() (orig: 0x009606E0, 0x00961040): the model's facing in radians (+0x328), which
// PlayerModel:SetRotation sets too (the original answers 0.61 after Model_OnLoad's SetRotation(0.61)).
int setFacing(lua_State* L) {
    frameSelf(L).model.facing = static_cast<float>(modelNumber(L, "SetFacing(facing)"));
    return 0;
}
int getFacing(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).model.facing);
    return 1;
}

constexpr std::array<luaL_Reg, 22> kModelMethods{
    luaL_Reg{.name = "SetModel", .func = setModel},
    luaL_Reg{.name = "GetModel", .func = getModel},
    luaL_Reg{.name = "ClearModel", .func = clearModel},
    luaL_Reg{.name = "SetCamera", .func = setCamera},
    luaL_Reg{.name = "SetSequence", .func = setSequence},
    luaL_Reg{.name = "SetSequenceTime", .func = setSequenceTime},
    luaL_Reg{.name = "SetPosition", .func = accept},
    luaL_Reg{.name = "SetFacing", .func = setFacing},
    luaL_Reg{.name = "GetFacing", .func = getFacing},
    luaL_Reg{.name = "SetLight", .func = accept},
    luaL_Reg{.name = "SetFogColor", .func = setFogColor},
    luaL_Reg{.name = "GetFogColor", .func = getFogColor},
    luaL_Reg{.name = "SetFogNear", .func = setFogNear},
    luaL_Reg{.name = "GetFogNear", .func = getFogNear},
    luaL_Reg{.name = "SetFogFar", .func = setFogFar},
    luaL_Reg{.name = "GetFogFar", .func = getFogFar},
    luaL_Reg{.name = "ClearFog", .func = clearFog},
    luaL_Reg{.name = "SetModelScale", .func = setModelScale},
    luaL_Reg{.name = "GetModelScale", .func = getModelScale},
    luaL_Reg{.name = "AdvanceTime", .func = accept},
    luaL_Reg{.name = "ReplaceIconTexture", .func = replaceIconTexture},
    luaL_Reg{.name = "SetGlow", .func = setGlow},
};
// The glue ModelFFX's light sets (orig: the table at 0x00AC465C; GlueParent.lua's SetLighting): ResetLights
// (0x004E6BE0) empties the six sets (background, character and pet, live and ghost); AddLight, AddCharacterLight
// and AddPetLight (0x004E6C60, 0x004E6D60, 0x004E6E60) add a light to the live set, or the ghost one when the index
// (argument 1) is a number that rounds to anything but 0. A fifth light is dropped. app::GlueModelScene lights the
// background and the character with them.
int resetLights(lua_State* L) {
    for (auto& set : frameSelf(L).model.lights) {
        set.count = 0;
        set.added = false;
    }
    return 0;
}

// A colour after an intensity (orig: 0x0061BE50 -> 0x0048BD20): only when the intensity is not 0 and three numbers
// follow, each clamped to 0..1 and kept as a byte, trunc(x * 255 + 0.5) (the original keeps 0.52196 as 133); otherwise
// white, and nothing is read.
glm::vec3 lightColor(lua_State* L, int& index, float intensity) {
    if (intensity == 0.0f || lua_isnumber(L, index) == 0 || lua_isnumber(L, index + 1) == 0 ||
        lua_isnumber(L, index + 2) == 0) {
        return glm::vec3(intensity);
    }
    glm::vec3 color;
    for (int c = 0; c < 3; ++c) {
        const double v = std::clamp(lua_tonumber(L, index + c), 0.0, 1.0);
        color[c] = static_cast<float>(std::trunc((v * 255.0) + 0.5)) / 255.0f;
    }
    index += 3;
    return color * intensity;
}

// AddLight's arguments from 2 on (orig: 0x00960A10): enabled; for an enabled light omni, the direction and the
// ambient intensity must follow, then the ambient colour, the diffuse intensity and colour may. nullopt: a usage
// error.
std::optional<Frame::ModelScene::Light> lightArguments(lua_State* L) {
    constexpr int kFirst = 3; // 1 is the frame, 2 the index
    Frame::ModelScene::Light light;
    if (lua_isnumber(L, kFirst) == 0) {
        return std::nullopt;
    }
    light.enabled = std::trunc(lua_tonumber(L, kFirst)) != 0.0;
    if (!light.enabled) {
        return light;
    }
    for (int i = kFirst + 1; i <= kFirst + 5; ++i) {
        if (lua_isnumber(L, i) == 0) {
            return std::nullopt;
        }
    }
    light.omni = std::trunc(lua_tonumber(L, kFirst + 1)) != 0.0;
    light.direction =
        glm::vec3(static_cast<float>(lua_tonumber(L, kFirst + 2)), static_cast<float>(lua_tonumber(L, kFirst + 3)),
                  static_cast<float>(lua_tonumber(L, kFirst + 4)));
    int index = kFirst + 6;
    light.ambient = lightColor(L, index, static_cast<float>(lua_tonumber(L, kFirst + 5)));
    if (lua_isnumber(L, index) == 0) {
        return light;
    }
    const auto diffuse = static_cast<float>(lua_tonumber(L, index));
    ++index;
    light.diffuse = lightColor(L, index, diffuse);
    return light;
}

int addLightTo(lua_State* L, Frame::ModelScene::LightSetId live, std::string_view usage) {
    Frame& frame = frameSelf(L);
    const bool ghost = lua_isnumber(L, 2) != 0 && std::nearbyint(lua_tonumber(L, 2)) != 0.0;
    const auto light = lightArguments(L);
    if (!light) {
        return lua::raise(L,
                          "Usage: {}:{}(index, enabled[, omni, dirX, dirY, dirZ, ambIntensity[, ambR, ambG, "
                          "ambB], dirIntensity[, dirR, dirG, dirB]])",
                          displayName(frame), usage);
    }
    auto& set = frame.model.lights.at(std::to_underlying(live) + (ghost ? 1U : 0U));
    if (set.count < set.lights.size()) {
        set.lights.at(set.count) = *light;
        ++set.count;
        set.added = true;
    }
    return 0;
}
int addLight(lua_State* L) { return addLightTo(L, Frame::ModelScene::LightSetId::Background, "AddLight"); }
int addCharacterLight(lua_State* L) {
    return addLightTo(L, Frame::ModelScene::LightSetId::Character, "AddCharacterLight");
}
int addPetLight(lua_State* L) { return addLightTo(L, Frame::ModelScene::LightSetId::Pet, "AddPetLight"); }

constexpr std::array<luaL_Reg, 4> kModelFfxMethods{
    luaL_Reg{.name = "ResetLights", .func = resetLights},
    luaL_Reg{.name = "AddLight", .func = addLight},
    luaL_Reg{.name = "AddCharacterLight", .func = addCharacterLight},
    luaL_Reg{.name = "AddPetLight", .func = addPetLight},
};
// SimpleHTML (orig: its table, 0x00974A10..0x009751E0). SetText takes anything (orig: 0x009750D0, no usage
// check; nil is no text).
int setHtmlText(lua_State* L) {
    const char* text = lua_tostring(L, 2);
    owner(L).setHtml(frameSelf(L), text != nullptr ? text : "");
    return 0;
}
int setHyperlinkFormat(lua_State* L) {
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:SetHyperlinkFormat("format"))", displayName(self(L)));
    }
    frameSelf(L).html.hyperlinkFormat = lua_tostring(L, 2);
    return 0;
}
int getHyperlinkFormat(lua_State* L) {
    lua_pushstring(L, frameSelf(L).html.hyperlinkFormat.c_str());
    return 1;
}
constexpr std::array kHtmlMethods{
    luaL_Reg{.name = "SetText", .func = setHtmlText},
    luaL_Reg{.name = "SetHyperlinkFormat", .func = setHyperlinkFormat},
    luaL_Reg{.name = "GetHyperlinkFormat", .func = getHyperlinkFormat},
};

constexpr std::array<luaL_Reg, 11> kMessageFrameMethods{
    luaL_Reg{.name = "AddMessage", .func = accept},     luaL_Reg{.name = "Clear", .func = accept},
    luaL_Reg{.name = "SetFading", .func = accept},      luaL_Reg{.name = "SetMaxLines", .func = accept},
    luaL_Reg{.name = "SetTimeVisible", .func = accept}, luaL_Reg{.name = "ScrollUp", .func = accept},
    luaL_Reg{.name = "ScrollDown", .func = accept},     luaL_Reg{.name = "ScrollToTop", .func = accept},
    luaL_Reg{.name = "ScrollToBottom", .func = accept}, luaL_Reg{.name = "SetInsertMode", .func = accept},
    luaL_Reg{.name = "SetFontObject", .func = accept},
};

// A ScrollingMessageFrame's font methods (orig: table 0x00B2CEE0, its first sixteen): its lines' font.
constexpr auto kMessageFontMethods = std::to_array<luaL_Reg>({
    {.name = "SetFontObject", .func = setFontObject},
    {.name = "GetFontObject", .func = getFontObject},
    {.name = "SetFont", .func = setFont},
    {.name = "GetFont", .func = getFont},
    {.name = "SetTextColor", .func = setTextColor},
    {.name = "GetTextColor", .func = getTextColor},
    {.name = "SetShadowColor", .func = setShadowColor},
    {.name = "GetShadowColor", .func = getShadowColor},
    {.name = "SetShadowOffset", .func = setShadowOffset},
    {.name = "GetShadowOffset", .func = getShadowOffset},
    {.name = "SetSpacing", .func = setSpacing},
    {.name = "GetSpacing", .func = getSpacing},
    {.name = "SetJustifyH", .func = setJustifyH},
    {.name = "GetJustifyH", .func = getJustifyH},
    {.name = "SetJustifyV", .func = setJustifyV},
    {.name = "GetJustifyV", .func = getJustifyV},
});

// --- animation groups and animations (T-0337) ----------------------------------------------------
// The methods of the objects the client's tables at 0x00AC1AB8 share, plus the AnimationGroup ones.
// Playback itself is stepped in FrameScript::update; these only set state and fire the immediate scripts.

// orig: CAnimationGroup_Script_Play @ 0x004A6EA0 (docs/re/lua-api.md), T-0337.
int animationPlay(lua_State* L) {
    ScriptObject& object = self(L);
    FrameScript& script = owner(L);
    if (auto* group = dynamic_cast<AnimationGroup*>(&object)) {
        group->playing = true;
        group->paused = false;
        group->elapsed = 0.0f;
        group->reverseOrder = false;
        script.run(*group, "OnPlay");
        // Only the first order starts; the client's group Play (0x004A6EA0 -> 0x0049A8F0) starts the
        // children of order bucket 0 and resets the rest (T-0534).
        const auto first = firstAnimationOrder(*group);
        if (first) {
            script.beginGroupOrder(*group, *first);
        }
    } else if (auto* animation = dynamic_cast<Animation*>(&object)) {
        animation->begin();
        script.run(*animation, "OnPlay");
    }
    return 0;
}

// orig: CAnimationGroup_Script_Pause @ 0x004A6EE0 (docs/re/lua-api.md), T-0337.
int animationPause(lua_State* L) {
    ScriptObject& object = self(L);
    FrameScript& script = owner(L);
    if (auto* group = dynamic_cast<AnimationGroup*>(&object)) {
        group->paused = true;
        script.run(*group, "OnPause");
        for (Animation* animation : group->animations) {
            if (animation != nullptr) {
                animation->paused = true;
                script.run(*animation, "OnPause");
            }
        }
    } else if (auto* animation = dynamic_cast<Animation*>(&object)) {
        animation->paused = true;
        script.run(*animation, "OnPause");
    }
    return 0;
}

int animationResume(lua_State* L) {
    ScriptObject& object = self(L);
    FrameScript& script = owner(L);
    if (auto* group = dynamic_cast<AnimationGroup*>(&object)) {
        group->paused = false;
        for (Animation* animation : group->animations) {
            if (animation != nullptr) {
                animation->paused = false;
            }
        }
        script.run(*group, "OnPlay");
    } else if (auto* animation = dynamic_cast<Animation*>(&object)) {
        animation->paused = false;
        script.run(*animation, "OnPlay");
    }
    return 0;
}

// orig: CAnimationGroup_Script_Stop @ 0x004A6F20 (docs/re/lua-api.md), T-0337.
int animationStop(lua_State* L) {
    ScriptObject& object = self(L);
    FrameScript& script = owner(L);
    if (auto* group = dynamic_cast<AnimationGroup*>(&object)) {
        // orig: CAnimationGroup_Script_Stop @ 0x004A6F20 calls the stop helper (0x0049B0F0): its children's OnStop
        // first, then the group's, with the pending-finish flag set while the scripts run.
        group->pendingFinish = true;
        for (Animation* animation : group->animations) {
            if (animation == nullptr) {
                continue;
            }
            animation->playing = false;
            script.runAnimationScript(*animation, "OnStop", true);
        }
        group->playing = false;
        script.runGroupScript(*group, "OnStop", true);
        group->pendingFinish = false;
    } else if (auto* animation = dynamic_cast<Animation*>(&object)) {
        animation->playing = false;
        script.runAnimationScript(*animation, "OnStop", true);
    }
    return 0;
}

// orig: Script_Finish @ 0x004A6F60 (docs/re/lua-api.md), T-0337.
int animationFinish(lua_State* L) {
    ScriptObject& object = self(L);
    FrameScript& script = owner(L);
    if (auto* group = dynamic_cast<AnimationGroup*>(&object)) {
        for (Animation* animation : group->animations) {
            if (animation == nullptr) {
                continue;
            }
            animation->elapsed = effectiveDuration(animation->duration);
            animation->finished = true;
            animation->playing = false;
            FrameScript::applyAnimation(*animation, 1.0f);
            script.run(*animation, "OnFinished");
        }
        group->playing = false;
        script.runGroupScript(*group, "OnFinished", true);
    } else if (auto* animation = dynamic_cast<Animation*>(&object)) {
        animation->elapsed = effectiveDuration(animation->duration);
        animation->finished = true;
        animation->playing = false;
        FrameScript::applyAnimation(*animation, 1.0f);
        script.run(*animation, "OnFinished");
    }
    return 0;
}

// orig: CAnimationGroup_Script_IsPlaying @ 0x004A7AA0 (docs/re/lua-api.md), T-0337.
int animationIsPlaying(lua_State* L) {
    const ScriptObject& object = self(L);
    bool playing = false;
    if (const auto* group = dynamic_cast<const AnimationGroup*>(&object)) {
        playing = group->playing && !group->paused;
    } else if (const auto* animation = dynamic_cast<const Animation*>(&object)) {
        playing = animation->playing && !animation->paused;
    }
    lua::pushFlag(L, playing);
    return 1;
}

// orig: CAnimationGroup_Script_IsPaused @ 0x004A7040 (docs/re/lua-api.md), T-0337.
int animationIsPaused(lua_State* L) {
    const ScriptObject& object = self(L);
    bool paused = false;
    if (const auto* group = dynamic_cast<const AnimationGroup*>(&object)) {
        paused = group->paused;
    } else if (const auto* animation = dynamic_cast<const Animation*>(&object)) {
        paused = animation->paused;
    }
    lua::pushFlag(L, paused);
    return 1;
}

// orig: Script_IsPendingFinish @ 0x004A7090 (docs/re/lua-api.md), T-0337.
int animationIsPendingFinish(lua_State* L) {
    const auto* group = dynamic_cast<const AnimationGroup*>(&self(L));
    lua::pushFlag(L, group != nullptr && group->pendingFinish);
    return 1;
}

// orig: CAnimationGroup_Script_GetProgress @ 0x004A6FA0 (docs/re/lua-api.md), T-0337.
int animationProgress(lua_State* L) {
    const ScriptObject& object = self(L);
    float progress = 0.0f;
    if (const auto* animation = dynamic_cast<const Animation*>(&object)) {
        progress = animation->elapsed / effectiveDuration(animation->duration);
    } else if (const auto* group = dynamic_cast<const AnimationGroup*>(&object)) {
        float longest = 0.0f;
        for (const Animation* child : group->animations) {
            longest = std::max(longest, child != nullptr ? child->duration : 0.0f);
        }
        progress = group->elapsed / effectiveDuration(longest);
    }
    lua_pushnumber(L, static_cast<lua_Number>(std::clamp(progress, 0.0f, 1.0f)));
    return 1;
}

// orig: CAnimationGroup_Script_IsDone @ 0x004A6FF0 (docs/re/lua-api.md), T-0337.
int animationIsDone(lua_State* L) {
    const ScriptObject& object = self(L);
    bool done = false;
    if (const auto* animation = dynamic_cast<const Animation*>(&object)) {
        done = animation->finished;
    } else if (const auto* group = dynamic_cast<const AnimationGroup*>(&object)) {
        done = !group->playing;
    }
    lua::pushFlag(L, done);
    return 1;
}

// orig: CAnimationGroup_Script_GetDuration @ 0x004A70E0 (docs/re/lua-api.md), T-0337.
int animationGetDuration(lua_State* L) {
    const ScriptObject& object = self(L);
    float duration = 0.0f;
    if (const auto* animation = dynamic_cast<const Animation*>(&object)) {
        duration = animation->duration;
    } else if (const auto* group = dynamic_cast<const AnimationGroup*>(&object)) {
        for (const Animation* child : group->animations) {
            duration = std::max(duration, child != nullptr ? child->duration : 0.0f);
        }
    }
    lua_pushnumber(L, static_cast<lua_Number>(duration));
    return 1;
}

int animationSetDuration(lua_State* L) {
    const auto value = static_cast<float>(luaL_checknumber(L, 2));
    if (auto* animation = dynamic_cast<Animation*>(&self(L))) {
        animation->duration = value;
    }
    return 0;
}

int animationGetStartDelay(lua_State* L) {
    const auto* animation = dynamic_cast<const Animation*>(&self(L));
    lua_pushnumber(L, static_cast<lua_Number>(animation != nullptr ? animation->startDelay : 0.0f));
    return 1;
}

int animationSetStartDelay(lua_State* L) {
    const auto value = static_cast<float>(luaL_checknumber(L, 2));
    if (auto* animation = dynamic_cast<Animation*>(&self(L))) {
        animation->startDelay = value;
    }
    return 0;
}

// orig: Script_SetOffset @ 0x004A6980 (docs/re/lua-api.md), T-0337.
int animationSetOffset(lua_State* L) {
    if (auto* animation = dynamic_cast<Animation*>(&self(L))) {
        animation->offsetX = static_cast<float>(luaL_checknumber(L, 2));
        animation->offsetY = static_cast<float>(luaL_checknumber(L, 3));
    }
    return 0;
}

// orig: Script_GetOffset @ 0x004A6A70 (docs/re/lua-api.md), T-0337.
int animationGetOffset(lua_State* L) {
    const auto* animation = dynamic_cast<const Animation*>(&self(L));
    lua_pushnumber(L, static_cast<lua_Number>(animation != nullptr ? animation->offsetX : 0.0f));
    lua_pushnumber(L, static_cast<lua_Number>(animation != nullptr ? animation->offsetY : 0.0f));
    return 2;
}

int animationGetChange(lua_State* L) {
    const auto* animation = dynamic_cast<const Animation*>(&self(L));
    lua_pushnumber(L, static_cast<lua_Number>(animation != nullptr ? animation->change : 0.0f));
    return 1;
}

int animationSetChange(lua_State* L) {
    if (auto* animation = dynamic_cast<Animation*>(&self(L))) {
        animation->change = static_cast<float>(luaL_checknumber(L, 2));
    }
    return 0;
}

// orig: Script_SetLooping @ 0x004A7130 (docs/re/lua-api.md), T-0337.
int animationSetLooping(lua_State* L) {
    ScriptObject& object = self(L);
    const char* name = luaL_checkstring(L, 2);
    const auto loop = parseAnimationLoop(name);
    if (auto* group = dynamic_cast<AnimationGroup*>(&object)) {
        if (!loop) {
            return lua::raise(L, "{}:SetLooping(): Unknown loop type specified", displayName(object));
        }
        group->loop = *loop;
    }
    return 0;
}

// orig: Script_GetLooping @ 0x004A71F0 (docs/re/lua-api.md), T-0337.
int animationGetLooping(lua_State* L) {
    const auto* group = dynamic_cast<const AnimationGroup*>(&self(L));
    if (group == nullptr) {
        lua_pushnil(L);
    } else {
        pushString(L, animationLoopName(group->loop));
    }
    return 1;
}

// orig: Script_GetLoopState @ 0x004A7240 (docs/re/lua-api.md), T-0337.
int animationGetLoopState(lua_State* L) {
    const auto* group = dynamic_cast<const AnimationGroup*>(&self(L));
    lua_pushnumber(L, group == nullptr || group->loop == AnimationLoop::None ? 0.0 : 1.0);
    return 1;
}

// orig: CAnimationGroup_Script_GetMaxOrder @ 0x004A7290 (docs/re/lua-api.md), T-0337.
int animationGetMaxOrder(lua_State* L) {
    const auto* group = dynamic_cast<const AnimationGroup*>(&self(L));
    int order = 0;
    if (group != nullptr) {
        for (const Animation* animation : group->animations) {
            order = std::max(order, animation != nullptr ? animation->order : 0);
        }
    }
    lua_pushinteger(L, order);
    return 1;
}

// orig: CAnimControlPoint_Script_GetOrder @ 0x004A6BA0 (docs/re/lua-api.md), T-0337.
int animationGetOrder(lua_State* L) {
    const auto* animation = dynamic_cast<const Animation*>(&self(L));
    lua_pushinteger(L, animation != nullptr ? animation->order : 0);
    return 1;
}

// orig: CAnimControlPoint_Script_SetOrder @ 0x004A6B10 (docs/re/lua-api.md), T-0337.
int animationSetOrder(lua_State* L) {
    auto* animation = dynamic_cast<Animation*>(&self(L));
    if (animation == nullptr) {
        return 0;
    }
    const int order = static_cast<int>(luaL_checkinteger(L, 2));
    if (order == animation->order) {
        return 0;
    }
    AnimationGroup* group = animation->group;
    if (group != nullptr) {
        group->removeAnimation(*animation);
    }
    animation->order = order;
    if (group != nullptr) {
        group->addAnimation(*animation);
    }
    return 0;
}

// orig: Script_CreateAnimation @ 0x004A7E00 (docs/re/lua-api.md), T-0337.
int animationCreateAnimation(lua_State* L) {
    auto* group = dynamic_cast<AnimationGroup*>(&self(L));
    if (group == nullptr || group->parent() == nullptr) {
        return lua::raise(L, "{}:CreateAnimation(): no parent", displayName(self(L)));
    }
    const char* type = lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "Animation";
    std::string name;
    if (lua_isstring(L, 3) != 0) {
        name = lua_tostring(L, 3);
    }
    const FrameScript& script = owner(L);
    ScriptObject& object = script.registry().createScriptObject(type, std::move(name), *group->parent());
    if (auto* animation = dynamic_cast<Animation*>(&object)) {
        group->addAnimation(*animation);
    }
    script.push(object);
    return 1;
}

// orig: Script_GetAnimations @ 0x004A7B00 (docs/re/lua-api.md), T-0337.
int animationGetAnimations(lua_State* L) {
    const auto* group = dynamic_cast<const AnimationGroup*>(&self(L));
    std::size_t n = 0;
    if (group != nullptr) {
        for (Animation* animation : group->animations) {
            if (animation == nullptr) {
                continue;
            }
            owner(L).push(*animation);
            ++n;
        }
    }
    return static_cast<int>(n);
}

// orig: Script_CreateAnimationGroup @ 0x0049E350 (docs/re/lua-api.md), T-0337.
int objectCreateAnimationGroup(lua_State* L) {
    auto* frame = asFrame(&self(L));
    if (frame == nullptr) {
        return lua::raise(L, "{}:CreateAnimationGroup(): no frame", displayName(self(L)));
    }
    std::string name;
    if (lua_isstring(L, 2) != 0) {
        name = lua_tostring(L, 2);
    }
    const FrameScript& script = owner(L);
    ScriptObject& object = script.registry().createScriptObject("AnimationGroup", std::move(name), *frame);
    script.push(object);
    return 1;
}

// orig: Script_GetAnimationGroups @ 0x0049E260 (docs/re/lua-api.md), T-0337.
int objectGetAnimationGroups(lua_State* L) {
    const ScriptObject& object = self(L);
    std::size_t n = 0;
    for (const auto& owned : owner(L).registry().animations()) {
        auto* group = dynamic_cast<AnimationGroup*>(owned.get());
        if (group == nullptr || group->parent() != &object) {
            continue;
        }
        owner(L).push(*group);
        ++n;
    }
    return static_cast<int>(n);
}

// orig: Script_StopAnimating @ 0x0049E070 (docs/re/lua-api.md), T-0337.
int objectStopAnimating(lua_State* L) {
    const ScriptObject& object = self(L);
    for (const auto& owned : owner(L).registry().animations()) {
        auto* group = dynamic_cast<AnimationGroup*>(owned.get());
        if (group != nullptr && group->parent() == &object && group->playing) {
            group->playing = false;
            for (Animation* animation : group->animations) {
                if (animation != nullptr) {
                    animation->playing = false;
                }
            }
        }
    }
    return 0;
}

constexpr std::array<luaL_Reg, 24> kAnimationMethods{
    luaL_Reg{.name = "Play", .func = animationPlay},
    luaL_Reg{.name = "Pause", .func = animationPause},
    luaL_Reg{.name = "Resume", .func = animationResume},
    luaL_Reg{.name = "Stop", .func = animationStop},
    luaL_Reg{.name = "Finish", .func = animationFinish},
    luaL_Reg{.name = "IsPlaying", .func = animationIsPlaying},
    luaL_Reg{.name = "IsPaused", .func = animationIsPaused},
    luaL_Reg{.name = "IsPendingFinish", .func = animationIsPendingFinish},
    luaL_Reg{.name = "GetProgress", .func = animationProgress},
    luaL_Reg{.name = "IsDone", .func = animationIsDone},
    luaL_Reg{.name = "GetDuration", .func = animationGetDuration},
    luaL_Reg{.name = "SetDuration", .func = animationSetDuration},
    luaL_Reg{.name = "GetStartDelay", .func = animationGetStartDelay},
    luaL_Reg{.name = "SetStartDelay", .func = animationSetStartDelay},
    luaL_Reg{.name = "SetOffset", .func = animationSetOffset},
    luaL_Reg{.name = "GetOffset", .func = animationGetOffset},
    luaL_Reg{.name = "SetChange", .func = animationSetChange},
    luaL_Reg{.name = "GetChange", .func = animationGetChange},
    luaL_Reg{.name = "GetOrder", .func = animationGetOrder},
    luaL_Reg{.name = "SetOrder", .func = animationSetOrder},
    luaL_Reg{.name = "SetScript", .func = setScript},
    luaL_Reg{.name = "GetScript", .func = getScript},
    luaL_Reg{.name = "HasScript", .func = hasScript},
    luaL_Reg{.name = "HookScript", .func = hookScript},
};

constexpr std::array<luaL_Reg, 6> kAnimationGroupMethods{
    luaL_Reg{.name = "CreateAnimation", .func = animationCreateAnimation},
    luaL_Reg{.name = "GetAnimations", .func = animationGetAnimations},
    luaL_Reg{.name = "SetLooping", .func = animationSetLooping},
    luaL_Reg{.name = "GetLooping", .func = animationGetLooping},
    luaL_Reg{.name = "GetLoopState", .func = animationGetLoopState},
    luaL_Reg{.name = "GetMaxOrder", .func = animationGetMaxOrder},
};

// The method tables a type gets, from the most general to its own (later ones win a name); unused ones stay empty.
// Held by value: an initializer_list member's backing array need not outlive a `TypeMethods{...}` element of the
// table in installMethods, and the release build crashed in lua_setfield reading it (T-0333).
struct TypeMethods {
    std::string_view type;
    std::array<std::span<const luaL_Reg>, 4> tables;
};

} // namespace

void FrameScript::setShown(Frame& frame, bool shown) {
    const bool wasVisible = frame.visible();
    frame.setShownAndLink(shown);
    if (frame.visible() != wasVisible) {
        visibilityChanged(*this, frame, !wasVisible);
    }
}

void FrameScript::installMethods() {
    lua_State* L = state();
    const std::span<const luaL_Reg> object = kObjectMethods;
    const std::span<const luaL_Reg> frame = kFrameMethods;
    const std::span<const luaL_Reg> button = kButtonMethods;
    const std::span<const luaL_Reg> value = kValueMethods;
    const std::span<const luaL_Reg> message = kMessageFrameMethods;
    const std::span<const luaL_Reg> model = kModelMethods;
    const std::span<const luaL_Reg> messageLog = lua::messageLogMethods();  // named to keep its row one line
    const std::span<const luaL_Reg> tooltip = lua::tooltipContentMethods(); // likewise
    const std::span<const luaL_Reg> animation = kAnimationMethods;
    const std::span<const luaL_Reg> animationGroup = kAnimationGroupMethods;
    const std::array<TypeMethods, 30> types{
        TypeMethods{.type = "Texture", .tables = {object, kRegionMethods, kTextureMethods}},
        TypeMethods{.type = "FontString", .tables = {object, kRegionMethods, kFontStringMethods}},
        TypeMethods{.type = "Font", .tables = {kFontMethods}},
        TypeMethods{.type = "Frame", .tables = {object, frame}},
        TypeMethods{.type = "Button", .tables = {object, frame, button}},
        TypeMethods{.type = "CheckButton", .tables = {object, frame, button, kCheckButtonMethods}},
        TypeMethods{.type = "EditBox", .tables = {object, frame, kEditBoxMethods}},
        TypeMethods{.type = "Slider", .tables = {object, frame, value, kSliderMethods}},
        TypeMethods{.type = "StatusBar", .tables = {object, frame, value}},
        TypeMethods{.type = "ScrollFrame", .tables = {object, frame, kScrollFrameMethods}},
        TypeMethods{.type = "MessageFrame", .tables = {object, frame, message}},
        TypeMethods{.type = "ScrollingMessageFrame", .tables = {object, frame, kMessageFontMethods, messageLog}},
        TypeMethods{.type = "SimpleHTML", .tables = {object, frame, kHtmlMethods}},
        TypeMethods{.type = "ColorSelect", .tables = {object, frame}},
        TypeMethods{.type = "MovieFrame", .tables = {object, frame}},
        TypeMethods{.type = "Model", .tables = {object, frame, model}},
        TypeMethods{.type = "ModelFFX", .tables = {object, frame, model, kModelFfxMethods}},
        TypeMethods{.type = "PlayerModel", .tables = {object, frame, model, lua::gameTypeMethods("PlayerModel")}},
        TypeMethods{.type = "DressUpModel", .tables = {object, frame, model, lua::gameTypeMethods("DressUpModel")}},
        TypeMethods{.type = "TabardModel", .tables = {object, frame, model, lua::gameTypeMethods("TabardModel")}},
        TypeMethods{.type = "GameTooltip", .tables = {object, frame, lua::gameTypeMethods("GameTooltip"), tooltip}},
        TypeMethods{.type = "Cooldown", .tables = {object, frame, kCooldownMethods}},
        TypeMethods{.type = "Minimap", .tables = {object, frame, lua::gameTypeMethods("Minimap")}},
        TypeMethods{.type = "WorldFrame", .tables = {object, frame}},
        TypeMethods{.type = "QuestPOIFrame", .tables = {object, frame, lua::gameTypeMethods("QuestPOIFrame")}},
        TypeMethods{.type = "AnimationGroup", .tables = {object, animation, animationGroup}},
        TypeMethods{.type = "Alpha", .tables = {object, animation}},
        TypeMethods{.type = "Scale", .tables = {object, animation}},
        TypeMethods{.type = "Rotation", .tables = {object, animation}},
        TypeMethods{.type = "Translation", .tables = {object, animation}},
    };
    for (const auto& t : types) {
        lua_newtable(L); // the metatable
        lua_newtable(L); // its __index: the methods
        const int methods = lua_gettop(L);
        for (const auto& table : t.tables) {
            lua::setFunctions(L, methods, *this, table);
        }
        lua_setfield(L, -2, "__index");
        lua_setfield(L, LUA_REGISTRYINDEX, std::format("ow.mt.{}", t.type).c_str());
    }
}

} // namespace ow::ui
