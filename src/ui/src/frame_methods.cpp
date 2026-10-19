/// @file frame_methods.cpp
/// The Lua methods of frames and regions (the client's per-type method tables: Frame 0x00AC1550,
/// region 0x00AC1480, Texture 0x00AC1028, FontString 0x00AC1118, Button 0x00B2D418, ...; names in
/// docs/re/lua-api.md). What scripts read back - shown, text, values, attributes, events, handlers -
/// is kept. What only changes the look or the layout is accepted and has no effect until regions,
/// layout and drawing exist (T-0114); those setters are listed as such below.

#include "ow/ui/frame_script.hpp"

#include "ow/core/strings.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <string>

namespace ow::ui {

namespace {

FrameScript& owner(lua_State* L) { return *static_cast<FrameScript*>(lua_touserdata(L, lua_upvalueindex(1))); }

// The object a method was called on (argument 1), with the client's messages for a bad call.
ScriptObject& self(lua_State* L) {
    if (!lua_istable(L, 1)) luaL_error(L, "Attempt to find 'this' in non-table object (used '.' instead of ':' ?)");
    ScriptObject* object = FrameScript::toObject(L, 1);
    if (object == nullptr) luaL_error(L, "Attempt to find 'this' in non-framescript object");
    return *object;
}
Frame& frameSelf(lua_State* L) {
    ScriptObject& object = self(L);
    if (!object.isFrame()) luaL_error(L, "Attempt to find 'this' in non-framescript object");
    return static_cast<Frame&>(object);
}
Region& regionSelf(lua_State* L) {
    ScriptObject& object = self(L);
    if (object.isFrame()) luaL_error(L, "Attempt to find 'this' in non-framescript object");
    return static_cast<Region&>(object);
}

void pushString(lua_State* L, const std::string& s) {
    if (s.empty())
        lua_pushnil(L);
    else
        lua_pushlstring(L, s.data(), s.size());
}

// Accepted, without effect until there is layout and drawing (T-0114).
int accept(lua_State*) { return 0; }

// --- every object ------------------------------------------------------------------------------

int getName(lua_State* L) {
    pushString(L, self(L).name());
    return 1;
}
int getObjectType(lua_State* L) {
    lua_pushstring(L, self(L).type().c_str());
    return 1;
}
int isObjectType(lua_State* L) {
    const ScriptObject& object = self(L);
    lua_pushboolean(L, ui::isObjectType(object.type(), luaL_checkstring(L, 2)));
    return 1;
}
int getParent(lua_State* L) {
    ScriptObject& object = self(L);
    if (object.parent() == nullptr)
        lua_pushnil(L);
    else
        owner(L).push(*object.parent());
    return 1;
}
int returnFalse(lua_State* L) {
    lua_pushboolean(L, 0);
    return 1;
}
int returnTrue(lua_State* L) {
    lua_pushboolean(L, 1);
    return 1;
}
int returnZero(lua_State* L) {
    lua_pushnumber(L, 0);
    return 1;
}
int returnOne(lua_State* L) {
    lua_pushnumber(L, 1);
    return 1;
}
int returnNil(lua_State* L) {
    lua_pushnil(L);
    return 1;
}

// Show/Hide: OnShow/OnHide run on every frame whose visibility changes, the frame before its
// children (the client's order between siblings is not reversed yet).
void visibilityChanged(FrameScript& script, Frame& frame, bool nowVisible) {
    script.run(frame, nowVisible ? "OnShow" : "OnHide");
    for (Frame* child : frame.children())
        if (child->shown) visibilityChanged(script, *child, nowVisible);
}
void setShown(lua_State* L, bool shown) {
    ScriptObject& object = self(L);
    if (!object.isFrame()) {
        object.shown = shown;
        return;
    }
    auto& frame = static_cast<Frame&>(object);
    const bool wasVisible = frame.visible();
    frame.shown = shown;
    if (frame.visible() != wasVisible) visibilityChanged(owner(L), frame, !wasVisible);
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
    lua_pushboolean(L, self(L).shown);
    return 1;
}
int isVisible(lua_State* L) {
    ScriptObject& object = self(L);
    const bool visible = object.isFrame() ? static_cast<Frame&>(object).visible()
                                          : object.shown && (object.parent() == nullptr || object.parent()->visible());
    lua_pushboolean(L, visible);
    return 1;
}
int setAlpha(lua_State* L) {
    self(L).alpha = static_cast<float>(luaL_checknumber(L, 2));
    return 0;
}
int getAlpha(lua_State* L) {
    lua_pushnumber(L, self(L).alpha);
    return 1;
}

// The object a parent/anchor argument names: a table, a name, or nil.
ScriptObject* objectArgument(lua_State* L, int index) {
    if (lua_isstring(L, index)) {
        lua_getfield(L, LUA_GLOBALSINDEX, lua_tostring(L, index));
        ScriptObject* object = FrameScript::toObject(L, -1);
        lua_pop(L, 1);
        return object;
    }
    return FrameScript::toObject(L, index);
}
int setParent(lua_State* L) {
    ScriptObject& object = self(L);
    if (!object.isFrame()) return 0; // a region keeps its frame until T-0114 moves regions
    ScriptObject* parent = objectArgument(L, 2);
    static_cast<Frame&>(object).reparent(parent != nullptr && parent->isFrame() ? static_cast<Frame*>(parent)
                                                                                : nullptr);
    return 0;
}

constexpr luaL_Reg kObjectMethods[] = {
    {"GetName", getName},
    {"GetObjectType", getObjectType},
    {"IsObjectType", isObjectType},
    {"GetParent", getParent},
    {"IsForbidden", returnFalse},
    {"Show", show},
    {"Hide", hide},
    {"IsShown", isShown},
    {"IsVisible", isVisible},
    {"SetAlpha", setAlpha},
    {"GetAlpha", getAlpha},
    {"SetParent", setParent},
    {"IsProtected", returnFalse},
    {"CanChangeProtectedState", returnTrue},
    // Layout: accepted, measured as nothing until T-0114.
    {"SetPoint", accept},
    {"ClearAllPoints", accept},
    {"SetAllPoints", accept},
    {"SetWidth", accept},
    {"SetHeight", accept},
    {"GetWidth", returnZero},
    {"GetHeight", returnZero},
    {"GetLeft", returnNil},
    {"GetRight", returnNil},
    {"GetTop", returnNil},
    {"GetBottom", returnNil},
    {"GetCenter", returnNil},
    {"GetNumPoints", returnZero},
};

// --- regions -----------------------------------------------------------------------------------

int setTexture(lua_State* L) {
    Region& region = regionSelf(L);
    region.texture = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    lua_pushboolean(L, 1);
    return 1;
}
int getTexture(lua_State* L) {
    pushString(L, regionSelf(L).texture);
    return 1;
}
int setRegionText(lua_State* L) {
    regionSelf(L).text = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    return 0;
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
    out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    return 0;
}
int setRegionFormattedText(lua_State* L) {
    Region& region = regionSelf(L);
    return formatText(L, region.text);
}

constexpr luaL_Reg kRegionMethods[] = {
    {"SetDrawLayer", accept},
    {"GetDrawLayer", returnNil},
    {"SetVertexColor", accept},
};
constexpr luaL_Reg kTextureMethods[] = {
    {"SetTexture", setTexture},   {"GetTexture", getTexture},          {"SetTexCoord", accept},
    {"SetBlendMode", accept},     {"SetDesaturated", accept},          {"SetGradient", accept},
    {"SetGradientAlpha", accept}, {"SetTexCoordModifiesRect", accept},
};
constexpr luaL_Reg kFontStringMethods[] = {
    {"SetText", setRegionText}, {"GetText", getRegionText},     {"SetFormattedText", setRegionFormattedText},
    {"SetTextColor", accept},   {"SetFontObject", accept},      {"SetFont", accept},
    {"SetJustifyH", accept},    {"SetJustifyV", accept},        {"SetNonSpaceWrap", accept},
    {"SetShadowColor", accept}, {"SetShadowOffset", accept},    {"SetSpacing", accept},
    {"SetTextHeight", accept},  {"GetStringWidth", returnZero}, {"GetStringHeight", returnZero},
};

// --- frames ------------------------------------------------------------------------------------

int registerEvent(lua_State* L) {
    Frame& frame = frameSelf(L);
    const std::string event = luaL_checkstring(L, 2);
    if (std::ranges::none_of(frame.events, [&](const std::string& e) { return core::iequals(e, event); }))
        frame.events.push_back(event);
    lua_pushnumber(L, 1);
    return 1;
}
int unregisterEvent(lua_State* L) {
    Frame& frame = frameSelf(L);
    const std::string event = luaL_checkstring(L, 2);
    std::erase_if(frame.events, [&](const std::string& e) { return core::iequals(e, event); });
    return 0;
}
int unregisterAllEvents(lua_State* L) {
    frameSelf(L).events.clear();
    return 0;
}
int isEventRegistered(lua_State* L) {
    Frame& frame = frameSelf(L);
    const std::string event = luaL_checkstring(L, 2);
    lua_pushboolean(L,
                    std::ranges::any_of(frame.events, [&](const std::string& e) { return core::iequals(e, event); }));
    return 1;
}

int setScript(lua_State* L) {
    Frame& frame = frameSelf(L);
    const char* name = luaL_checkstring(L, 2);
    if (!FrameScript::handlerFormat(frame.type(), name))
        return luaL_error(L, "%s:SetScript(): %s doesn't have a \"%s\" script",
                          frame.name().empty() ? "<unnamed>" : frame.name().c_str(), frame.type().c_str(), name);
    if (const int old = frame.script(name); old != 0) luaL_unref(L, LUA_REGISTRYINDEX, old);
    if (lua_isfunction(L, 3)) {
        lua_pushvalue(L, 3);
        frame.setScript(name, luaL_ref(L, LUA_REGISTRYINDEX));
    } else {
        frame.setScript(name, 0);
    }
    return 0;
}
int getScript(lua_State* L) {
    Frame& frame = frameSelf(L);
    const int ref = frame.script(luaL_checkstring(L, 2));
    if (ref == 0)
        lua_pushnil(L);
    else
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    return 1;
}
int hasScript(lua_State* L) {
    Frame& frame = frameSelf(L);
    lua_pushboolean(L, FrameScript::handlerFormat(frame.type(), luaL_checkstring(L, 2)).has_value());
    return 1;
}
// HookScript: the old handler, then the hook, with the same arguments.
int hookedHandler(lua_State* L) {
    const int n = lua_gettop(L);
    for (int which = 1; which <= 2; ++which) {
        lua_pushvalue(L, lua_upvalueindex(which));
        for (int i = 1; i <= n; ++i) lua_pushvalue(L, i);
        lua_call(L, n, 0);
    }
    return 0;
}
int hookScript(lua_State* L) {
    Frame& frame = frameSelf(L);
    const char* name = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    if (!FrameScript::handlerFormat(frame.type(), name))
        return luaL_error(L, "%s:HookScript(): %s doesn't have a \"%s\" script",
                          frame.name().empty() ? "<unnamed>" : frame.name().c_str(), frame.type().c_str(), name);
    const int old = frame.script(name);
    if (old == 0) {
        lua_pushvalue(L, 3);
    } else {
        lua_rawgeti(L, LUA_REGISTRYINDEX, old);
        lua_pushvalue(L, 3);
        lua_pushcclosure(L, hookedHandler, 2);
        luaL_unref(L, LUA_REGISTRYINDEX, old);
    }
    frame.setScript(name, luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

int setId(lua_State* L) {
    frameSelf(L).id = static_cast<int>(luaL_checknumber(L, 2));
    return 0;
}
int getId(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).id);
    return 1;
}

// Attributes live in a table of the frame's own; OnAttributeChanged runs on every set.
void pushAttributes(lua_State* L, Frame& frame) {
    if (frame.attributes == 0) {
        lua_newtable(L);
        frame.attributes = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, frame.attributes);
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
int getAttribute(lua_State* L) {
    Frame& frame = frameSelf(L);
    luaL_checkstring(L, 2);
    pushAttributes(L, frame);
    lua_pushvalue(L, 2);
    lua_gettable(L, -2);
    return 1;
}

int getChildren(lua_State* L) {
    Frame& frame = frameSelf(L);
    FrameScript& script = owner(L);
    const auto children = frame.children();
    lua_checkstack(L, static_cast<int>(children.size()) + 1);
    for (Frame* child : children) script.push(*child);
    return static_cast<int>(children.size());
}
int getRegions(lua_State* L) {
    Frame& frame = frameSelf(L);
    FrameScript& script = owner(L);
    const auto regions = frame.regions();
    lua_checkstack(L, static_cast<int>(regions.size()) + 1);
    for (Region* region : regions) script.push(*region);
    return static_cast<int>(regions.size());
}
int getNumChildren(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).children().size()));
    return 1;
}
int getNumRegions(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).regions().size()));
    return 1;
}

// CreateTexture / CreateFontString([name[, layer[, inherits]]]). Region templates are T-0114's.
int createRegion(lua_State* L, std::string_view type) {
    Frame& frame = frameSelf(L);
    FrameScript& script = owner(L);
    const std::string name = lua_isstring(L, 2) ? resolveParentName(lua_tostring(L, 2), &frame) : std::string{};
    Region& region = script.registry().createRegion(type, name, frame);
    script.push(region);
    return 1;
}
int createTexture(lua_State* L) { return createRegion(L, "Texture"); }
int createFontString(lua_State* L) { return createRegion(L, "FontString"); }

constexpr luaL_Reg kFrameMethods[] = {
    {"RegisterEvent", registerEvent},
    {"UnregisterEvent", unregisterEvent},
    {"UnregisterAllEvents", unregisterAllEvents},
    {"IsEventRegistered", isEventRegistered},
    {"SetScript", setScript},
    {"GetScript", getScript},
    {"HasScript", hasScript},
    {"HookScript", hookScript},
    {"SetID", setId},
    {"GetID", getId},
    {"SetAttribute", setAttribute},
    {"GetAttribute", getAttribute},
    {"GetChildren", getChildren},
    {"GetRegions", getRegions},
    {"GetNumChildren", getNumChildren},
    {"GetNumRegions", getNumRegions},
    {"CreateTexture", createTexture},
    {"CreateFontString", createFontString},
    {"IsMouseOver", returnFalse},
    {"GetScale", returnOne},
    {"GetEffectiveScale", returnOne},
    {"GetFrameLevel", returnZero},
    {"GetFrameStrata", returnNil},
    {"IsMouseEnabled", returnFalse},
    {"IsKeyboardEnabled", returnFalse},
    {"IsUserPlaced", returnFalse},
    // Input, stacking and backdrop: accepted until there is input routing and drawing (T-0114).
    {"SetFrameLevel", accept},
    {"SetFrameStrata", accept},
    {"SetScale", accept},
    {"EnableMouse", accept},
    {"EnableKeyboard", accept},
    {"EnableMouseWheel", accept},
    {"SetBackdrop", accept},
    {"SetBackdropColor", accept},
    {"SetBackdropBorderColor", accept},
    {"SetMovable", accept},
    {"SetResizable", accept},
    {"RegisterForDrag", accept},
    {"SetToplevel", accept},
    {"Raise", accept},
    {"Lower", accept},
    {"SetClampedToScreen", accept},
    {"SetHitRectInsets", accept},
    {"StartMoving", accept},
    {"StopMovingOrSizing", accept},
    {"SetUserPlaced", accept},
    {"SetMinResize", accept},
    {"SetMaxResize", accept},
};

// --- buttons -----------------------------------------------------------------------------------

int setFrameText(lua_State* L) {
    frameSelf(L).text = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    return 0;
}
int getFrameText(lua_State* L) {
    pushString(L, frameSelf(L).text);
    return 1;
}
int setFrameFormattedText(lua_State* L) {
    Frame& frame = frameSelf(L);
    return formatText(L, frame.text);
}
int enable(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (!frame.enabled) {
        frame.enabled = true;
        owner(L).run(frame, "OnEnable");
    }
    return 0;
}
int disable(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (frame.enabled) {
        frame.enabled = false;
        owner(L).run(frame, "OnDisable");
    }
    return 0;
}
int isEnabled(lua_State* L) {
    lua_pushboolean(L, frameSelf(L).enabled);
    return 1;
}
// Click([button[, down]]): PreClick, OnClick, PostClick on an enabled button.
int click(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (!frame.enabled) return 0;
    FrameScript& script = owner(L);
    const char* button = luaL_optstring(L, 2, "LeftButton");
    const bool down = lua_toboolean(L, 3) != 0;
    for (const char* handler : {"PreClick", "OnClick", "PostClick"}) {
        lua_pushstring(L, button);
        lua_pushboolean(L, down);
        script.run(frame, handler, 2);
    }
    return 0;
}
int setChecked(lua_State* L) {
    frameSelf(L).value = lua_toboolean(L, 2) ? 1.0f : 0.0f;
    return 0;
}
int getChecked(lua_State* L) {
    if (frameSelf(L).value != 0)
        lua_pushnumber(L, 1);
    else
        lua_pushnil(L);
    return 1;
}

// The part getters: GetNormalTexture, GetFontString, GetThumbTexture, ... (nil without that part).
template <const char* Role> int getPart(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (Region* region = frame.part(Role))
        owner(L).push(*region);
    else
        lua_pushnil(L);
    return 1;
}
constexpr char kNormalTexture[] = "NormalTexture", kPushedTexture[] = "PushedTexture",
               kDisabledTexture[] = "DisabledTexture", kHighlightTexture[] = "HighlightTexture",
               kCheckedTexture[] = "CheckedTexture", kDisabledCheckedTexture[] = "DisabledCheckedTexture",
               kButtonText[] = "ButtonText", kThumbTexture[] = "ThumbTexture", kBarTexture[] = "BarTexture";

constexpr luaL_Reg kButtonMethods[] = {
    {"GetNormalTexture", getPart<kNormalTexture>},
    {"GetPushedTexture", getPart<kPushedTexture>},
    {"GetDisabledTexture", getPart<kDisabledTexture>},
    {"GetHighlightTexture", getPart<kHighlightTexture>},
    {"GetFontString", getPart<kButtonText>},
    {"SetText", setFrameText},
    {"GetText", getFrameText},
    {"SetFormattedText", setFrameFormattedText},
    {"Enable", enable},
    {"Disable", disable},
    {"IsEnabled", isEnabled},
    {"Click", click},
    {"GetTextWidth", returnZero},
    {"GetTextHeight", returnZero},
    {"GetButtonState", returnNil},
    {"RegisterForClicks", accept},
    {"SetNormalTexture", accept},
    {"SetPushedTexture", accept},
    {"SetHighlightTexture", accept},
    {"SetDisabledTexture", accept},
    {"SetNormalFontObject", accept},
    {"SetHighlightFontObject", accept},
    {"SetDisabledFontObject", accept},
    {"SetButtonState", accept},
    {"LockHighlight", accept},
    {"UnlockHighlight", accept},
    {"SetFontString", accept},
};
constexpr luaL_Reg kCheckButtonMethods[] = {
    {"SetChecked", setChecked},
    {"GetChecked", getChecked},
    {"SetCheckedTexture", accept},
    {"SetDisabledCheckedTexture", accept},
    {"GetCheckedTexture", getPart<kCheckedTexture>},
    {"GetDisabledCheckedTexture", getPart<kDisabledCheckedTexture>},
};

// --- edit boxes --------------------------------------------------------------------------------

int setFocus(lua_State* L) {
    Frame& frame = frameSelf(L);
    FrameScript& script = owner(L);
    if (script.focus == &frame) return 0;
    if (Frame* old = script.focus) {
        script.focus = nullptr;
        script.run(*old, "OnEditFocusLost");
    }
    script.focus = &frame;
    script.run(frame, "OnEditFocusGained");
    return 0;
}
int clearFocus(lua_State* L) {
    Frame& frame = frameSelf(L);
    FrameScript& script = owner(L);
    if (script.focus != &frame) return 0;
    script.focus = nullptr;
    script.run(frame, "OnEditFocusLost");
    return 0;
}
int hasFocus(lua_State* L) {
    Frame& frame = frameSelf(L);
    lua_pushboolean(L, owner(L).focus == &frame);
    return 1;
}
// SetText on an edit box: OnTextChanged with userInput false, as the client fires it.
int setEditText(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.text = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    lua_pushboolean(L, 0);
    owner(L).run(frame, "OnTextChanged", 1);
    return 0;
}
int getEditText(lua_State* L) {
    const std::string& text = frameSelf(L).text;
    lua_pushlstring(L, text.data(), text.size()); // "" rather than nil, like the client
    return 1;
}
int getNumLetters(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).text.size()));
    return 1;
}
int getNumber(lua_State* L) {
    lua_pushnumber(L, std::strtod(frameSelf(L).text.c_str(), nullptr));
    return 1;
}
int insertText(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.text += luaL_checkstring(L, 2);
    return 0;
}

constexpr luaL_Reg kEditBoxMethods[] = {
    {"SetText", setEditText},         {"GetText", getEditText},    {"Insert", insertText},
    {"SetFocus", setFocus},           {"ClearFocus", clearFocus},  {"HasFocus", hasFocus},
    {"GetNumLetters", getNumLetters}, {"GetNumber", getNumber},    {"SetMaxLetters", accept},
    {"SetMaxBytes", accept},          {"SetNumeric", accept},      {"SetPassword", accept},
    {"SetAutoFocus", accept},         {"HighlightText", accept},   {"SetCursorPosition", accept},
    {"SetTextInsets", accept},        {"SetHistoryLines", accept}, {"AddHistoryLine", accept},
    {"SetTextColor", accept},         {"SetFontObject", accept},   {"SetMultiLine", accept},
    {"SetBlinkSpeed", accept},
};

// --- sliders and status bars -------------------------------------------------------------------

int setMinMaxValues(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.minValue = static_cast<float>(luaL_checknumber(L, 2));
    frame.maxValue = static_cast<float>(luaL_checknumber(L, 3));
    lua_pushnumber(L, frame.minValue);
    lua_pushnumber(L, frame.maxValue);
    owner(L).run(frame, "OnMinMaxChanged", 2);
    const float clamped = std::clamp(frame.value, frame.minValue, std::max(frame.minValue, frame.maxValue));
    if (clamped != frame.value) {
        frame.value = clamped;
        lua_pushnumber(L, frame.value);
        owner(L).run(frame, "OnValueChanged", 1);
    }
    return 0;
}
int getMinMaxValues(lua_State* L) {
    Frame& frame = frameSelf(L);
    lua_pushnumber(L, frame.minValue);
    lua_pushnumber(L, frame.maxValue);
    return 2;
}
int setValue(lua_State* L) {
    Frame& frame = frameSelf(L);
    const float value = std::clamp(static_cast<float>(luaL_checknumber(L, 2)), frame.minValue,
                                   std::max(frame.minValue, frame.maxValue));
    if (value == frame.value) return 0;
    frame.value = value;
    lua_pushnumber(L, value);
    owner(L).run(frame, "OnValueChanged", 1);
    return 0;
}
int getValue(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).value);
    return 1;
}

constexpr luaL_Reg kValueMethods[] = {
    {"SetMinMaxValues", setMinMaxValues},
    {"GetMinMaxValues", getMinMaxValues},
    {"SetValue", setValue},
    {"GetValue", getValue},
    {"SetValueStep", accept},
    {"SetOrientation", accept},
    {"SetStatusBarColor", accept},
    {"SetStatusBarTexture", accept},
    {"SetThumbTexture", accept},
    {"GetThumbTexture", getPart<kThumbTexture>},
    {"GetStatusBarTexture", getPart<kBarTexture>},
};

// --- scroll frames, models, message frames -----------------------------------------------------

constexpr luaL_Reg kScrollFrameMethods[] = {
    {"SetScrollChild", accept},
    {"SetVerticalScroll", accept},
    {"SetHorizontalScroll", accept},
    {"GetVerticalScroll", returnZero},
    {"GetHorizontalScroll", returnZero},
    {"GetVerticalScrollRange", returnZero},
    {"GetHorizontalScrollRange", returnZero},
    {"UpdateScrollChildRect", accept},
};
constexpr luaL_Reg kModelMethods[] = {
    {"SetModel", accept},        {"ClearModel", accept},    {"SetCamera", accept},   {"SetSequence", accept},
    {"SetSequenceTime", accept}, {"SetPosition", accept},   {"SetFacing", accept},   {"GetFacing", returnZero},
    {"SetLight", accept},        {"SetFogColor", accept},   {"SetFogNear", accept},  {"SetFogFar", accept},
    {"ClearFog", accept},        {"SetModelScale", accept}, {"AdvanceTime", accept}, {"SetGlow", accept},
};
constexpr luaL_Reg kMessageFrameMethods[] = {
    {"AddMessage", accept},     {"Clear", accept},         {"SetFading", accept},     {"SetMaxLines", accept},
    {"SetTimeVisible", accept}, {"ScrollUp", accept},      {"ScrollDown", accept},    {"ScrollToTop", accept},
    {"ScrollToBottom", accept}, {"SetInsertMode", accept}, {"SetFontObject", accept},
};

// The method tables a type gets, from the most general to its own (later ones win a name).
struct TypeMethods {
    std::string_view type;
    std::initializer_list<std::span<const luaL_Reg>> tables;
};

void addMethods(lua_State* L, FrameScript& script, std::span<const luaL_Reg> methods) {
    for (const auto& m : methods) {
        lua_pushlightuserdata(L, &script);
        lua_pushcclosure(L, m.func, 1);
        lua_setfield(L, -2, m.name);
    }
}

} // namespace

void FrameScript::installMethods() {
    lua_State* L = state();
    const std::span<const luaL_Reg> object = kObjectMethods, frame = kFrameMethods, button = kButtonMethods,
                                    value = kValueMethods, message = kMessageFrameMethods, model = kModelMethods;
    const TypeMethods types[] = {
        {"Texture", {object, kRegionMethods, kTextureMethods}},
        {"FontString", {object, kRegionMethods, kFontStringMethods}},
        {"Frame", {object, frame}},
        {"Button", {object, frame, button}},
        {"CheckButton", {object, frame, button, kCheckButtonMethods}},
        {"EditBox", {object, frame, kEditBoxMethods}},
        {"Slider", {object, frame, value}},
        {"StatusBar", {object, frame, value}},
        {"ScrollFrame", {object, frame, kScrollFrameMethods}},
        {"MessageFrame", {object, frame, message}},
        {"ScrollingMessageFrame", {object, frame, message}},
        {"SimpleHTML", {object, frame}},
        {"ColorSelect", {object, frame}},
        {"MovieFrame", {object, frame}},
        {"Model", {object, frame, model}},
        {"ModelFFX", {object, frame, model}},
        {"PlayerModel", {object, frame, model}},
        {"DressUpModel", {object, frame, model}},
        {"TabardModel", {object, frame, model}},
        {"GameTooltip", {object, frame}},
        {"Cooldown", {object, frame}},
        {"Minimap", {object, frame}},
        {"WorldFrame", {object, frame}},
        {"QuestPOIFrame", {object, frame}},
    };
    for (const auto& t : types) {
        lua_newtable(L); // the metatable
        lua_newtable(L); // its __index: the methods
        for (const auto& table : t.tables) addMethods(L, *this, table);
        lua_setfield(L, -2, "__index");
        lua_setfield(L, LUA_REGISTRYINDEX, std::format("ow.mt.{}", t.type).c_str());
    }
}

} // namespace ow::ui
