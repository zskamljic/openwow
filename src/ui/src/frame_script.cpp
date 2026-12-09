/// @file frame_script.cpp
/// Frame and region tables, script handlers and running them. The rules are the client's
/// (docs/re/ui.md "Frame scripts"); the methods are in frame_methods.cpp, the glue API in glue_api.cpp.

#include "ow/ui/frame_script.hpp"

#include "lua_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/core/utf8.hpp"
#include "ow/ui/frame_draw.hpp"
#include "ow/ui/layout.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

namespace {

// A handler name and the function header its text is compiled into ("" = the default
// "return function(self) %s end").
struct Handler {
    std::string_view name;
    std::string_view format;
};
constexpr std::string_view kDefaultFormat = "return function(self) %s end";

// The edit box's cursor texture is 4 x 16 UI units on the login screen (GetWidth/GetHeight on the client's
// AccountLoginAccountEdit, T-0395/T-0518); the client reports its own width to OnCursorChanged (0x009627E0).
constexpr float kEditCursorWidth = 4.0f;

// CScriptObject (orig: 0x00816830).
constexpr auto kObjectHandlers =
    std::to_array<Handler>({{.name = "OnEvent", .format = "return function(self,event,...) %s end"}});
// CSimpleFrame (orig: 0x0048E680).
constexpr auto kFrameHandlers = std::to_array<Handler>({
    {.name = "OnLoad", .format = ""},
    {.name = "OnSizeChanged", .format = "return function(self,w,h) %s end"},
    {.name = "OnUpdate", .format = "return function(self,elapsed) %s end"},
    {.name = "OnShow", .format = ""},
    {.name = "OnHide", .format = ""},
    {.name = "OnEnter", .format = "return function(self,motion) %s end"},
    {.name = "OnLeave", .format = "return function(self,motion) %s end"},
    {.name = "OnMouseDown", .format = "return function(self,button) %s end"},
    {.name = "OnMouseUp", .format = "return function(self,button) %s end"},
    {.name = "OnMouseWheel", .format = "return function(self,delta) %s end"},
    {.name = "OnDragStart", .format = "return function(self,button) %s end"},
    {.name = "OnDragStop", .format = ""},
    {.name = "OnReceiveDrag", .format = ""},
    {.name = "OnChar", .format = "return function(self,text) %s end"},
    {.name = "OnKeyDown", .format = "return function(self,key) %s end"},
    {.name = "OnKeyUp", .format = "return function(self,key) %s end"},
    {.name = "OnAttributeChanged", .format = "return function(self,name,value) %s end"},
    {.name = "OnEnable", .format = ""},
    {.name = "OnDisable", .format = ""},
});
// Button and CheckButton (orig: 0x0096F200).
constexpr auto kButtonHandlers = std::to_array<Handler>({
    {.name = "PreClick", .format = "return function(self,button,down) %s end"},
    {.name = "OnClick", .format = "return function(self,button,down) %s end"},
    {.name = "PostClick", .format = "return function(self,button,down) %s end"},
    {.name = "OnDoubleClick", .format = "return function(self,button) %s end"},
});
// EditBox (orig: 0x009628F0).
constexpr auto kEditBoxHandlers = std::to_array<Handler>({
    {.name = "OnEnterPressed", .format = ""},
    {.name = "OnEscapePressed", .format = ""},
    {.name = "OnSpacePressed", .format = ""},
    {.name = "OnTabPressed", .format = ""},
    {.name = "OnTextChanged", .format = "return function(self, userInput) %s end"},
    {.name = "OnTextSet", .format = ""},
    {.name = "OnCursorChanged", .format = "return function(self,x,y,w,h) %s end"},
    {.name = "OnInputLanguageChanged", .format = "return function(self,language) %s end"},
    {.name = "OnEditFocusGained", .format = ""},
    {.name = "OnEditFocusLost", .format = ""},
    {.name = "OnCharComposition", .format = "return function(self,text) %s end"},
});
// Slider (0x0096BCA0) and StatusBar (0x00961630) have the same two.
constexpr auto kValueHandlers = std::to_array<Handler>({
    {.name = "OnValueChanged", .format = "return function(self,value) %s end"},
    {.name = "OnMinMaxChanged", .format = "return function(self,min,max) %s end"},
});
// ScrollFrame (orig: 0x0096B0B0).
constexpr auto kScrollFrameHandlers = std::to_array<Handler>({
    {.name = "OnHorizontalScroll", .format = "return function(self,offset) %s end"},
    {.name = "OnVerticalScroll", .format = "return function(self,offset) %s end"},
    {.name = "OnScrollRangeChanged", .format = "return function(self,xrange,yrange) %s end"},
});
// ColorSelect (orig: 0x0096DC50).
constexpr auto kColorSelectHandlers =
    std::to_array<Handler>({{.name = "OnColorSelect", .format = "return function(self,r,g,b) %s end"}});
// SimpleHTML and MessageFrame (orig: 0x00978610); ScrollingMessageFrame adds one (0x00969040).
constexpr auto kHyperlinkHandlers = std::to_array<Handler>({
    {.name = "OnHyperlinkEnter", .format = "return function(self,link,text) %s end"},
    {.name = "OnHyperlinkLeave", .format = "return function(self,link,text) %s end"},
    {.name = "OnHyperlinkClick", .format = "return function(self,link,text,button) %s end"},
});
constexpr auto kScrollingMessageHandlers = std::to_array<Handler>({{.name = "OnMessageScrollChanged", .format = ""}});
// GameTooltip (orig: 0x0061A280).
constexpr auto kTooltipHandlers = std::to_array<Handler>({
    {.name = "OnTooltipSetDefaultAnchor", .format = ""},
    {.name = "OnTooltipCleared", .format = ""},
    {.name = "OnTooltipAddMoney", .format = "return function(self,cost,maxcost) %s end"},
    {.name = "OnTooltipSetUnit", .format = ""},
    {.name = "OnTooltipSetItem", .format = ""},
    {.name = "OnTooltipSetSpell", .format = ""},
    {.name = "OnTooltipSetQuest", .format = ""},
    {.name = "OnTooltipSetAchievement", .format = ""},
    {.name = "OnTooltipSetEquipmentSet", .format = ""},
    {.name = "OnTooltipSetFrameStack", .format = ""},
});
// MovieFrame (orig: 0x0095DB80).
constexpr auto kMovieHandlers = std::to_array<Handler>({
    {.name = "OnMovieFinished", .format = ""},
    {.name = "OnMovieShowSubtitle", .format = "return function(self,text) %s end"},
    {.name = "OnMovieHideSubtitle", .format = ""},
});
// Model and the types built on it (orig: 0x0095F420, in five vtables).
constexpr auto kModelHandlers = std::to_array<Handler>({
    {.name = "OnUpdateModel", .format = ""},
    {.name = "OnAnimFinished", .format = ""},
});
// AnimationGroup (orig: GetScriptByName 0x00497800) and an Animation (0x00497500). The templates
// in the client's tables are reproduced exactly, so the handler arguments match the original's.
constexpr auto kAnimationGroupHandlers = std::to_array<Handler>({
    {.name = "OnLoad", .format = ""},
    {.name = "OnPlay", .format = ""},
    {.name = "OnPause", .format = ""},
    {.name = "OnStop", .format = "return function(self,requested) %s end"},
    {.name = "OnFinished", .format = "return function(self,requested) %s end"},
    {.name = "OnUpdate", .format = "return function(self,elapsed) %s end"},
    {.name = "OnLoop", .format = "return function(self,loopState) %s end"},
});
constexpr auto kAnimationHandlers = std::to_array<Handler>({
    {.name = "OnLoad", .format = ""},
    {.name = "OnPlay", .format = ""},
    {.name = "OnPause", .format = ""},
    {.name = "OnStop", .format = "return function(self,requested) %s end"},
    {.name = "OnFinished", .format = ""},
    {.name = "OnUpdate", .format = "return function(self,elapsed) %s end"},
});

// The handlers a frame type adds to the Frame ones (its GetScriptByName override).
std::span<const Handler> typeHandlers(std::string_view type) {
    struct TypeHandlers {
        std::string_view type;
        std::span<const Handler> handlers;
    };
    static const std::array<TypeHandlers, 23> kTable{
        TypeHandlers{.type = "Button", .handlers = kButtonHandlers},
        TypeHandlers{.type = "CheckButton", .handlers = kButtonHandlers},
        TypeHandlers{.type = "EditBox", .handlers = kEditBoxHandlers},
        TypeHandlers{.type = "Slider", .handlers = kValueHandlers},
        TypeHandlers{.type = "StatusBar", .handlers = kValueHandlers},
        TypeHandlers{.type = "ScrollFrame", .handlers = kScrollFrameHandlers},
        TypeHandlers{.type = "ColorSelect", .handlers = kColorSelectHandlers},
        TypeHandlers{.type = "SimpleHTML", .handlers = kHyperlinkHandlers},
        TypeHandlers{.type = "MessageFrame", .handlers = kHyperlinkHandlers},
        TypeHandlers{.type = "ScrollingMessageFrame", .handlers = kHyperlinkHandlers},
        TypeHandlers{.type = "GameTooltip", .handlers = kTooltipHandlers},
        TypeHandlers{.type = "MovieFrame", .handlers = kMovieHandlers},
        TypeHandlers{.type = "Model", .handlers = kModelHandlers},
        TypeHandlers{.type = "ModelFFX", .handlers = kModelHandlers},
        TypeHandlers{.type = "PlayerModel", .handlers = kModelHandlers},
        TypeHandlers{.type = "DressUpModel", .handlers = kModelHandlers},
        TypeHandlers{.type = "TabardModel", .handlers = kModelHandlers},
        TypeHandlers{.type = "AnimationGroup", .handlers = kAnimationGroupHandlers},
        TypeHandlers{.type = "Animation", .handlers = kAnimationHandlers},
        TypeHandlers{.type = "Alpha", .handlers = kAnimationHandlers},
        TypeHandlers{.type = "Scale", .handlers = kAnimationHandlers},
        TypeHandlers{.type = "Rotation", .handlers = kAnimationHandlers},
        TypeHandlers{.type = "Translation", .handlers = kAnimationHandlers},
    };
    for (const auto& entry : kTable) {
        if (core::iequals(entry.type, type)) {
            return entry.handlers;
        }
    }
    return {};
}

std::optional<std::string_view> find(std::span<const Handler> handlers, std::string_view script) {
    for (const auto& h : handlers) {
        if (core::iequals(h.name, script)) {
            return h.format.empty() ? kDefaultFormat : h.format;
        }
    }
    return std::nullopt;
}

// "arg<n>" without allocating: a trivially destructible buffer, reused for every name.
class ArgName {
public:
    const char* operator()(int n) {
        const std::span<char> digits = std::span(m_text).subspan(3, m_text.size() - 4);
        char* const first = std::to_address(digits.begin());
        const auto [end, ec] = std::to_chars(first, std::to_address(digits.end()), n);
        *(ec == std::errc{} ? end : first) = '\0';
        return m_text.data();
    }

private:
    std::array<char, 16> m_text{"arg"};
};

void restoreGlobal(lua_State* L, const char* name, int savedIndex) {
    lua_pushvalue(L, savedIndex);
    lua_setfield(L, LUA_GLOBALSINDEX, name);
}

} // namespace

bool isObjectType(std::string_view type, std::string_view query) {
    if (core::iequals(type, query)) {
        return true;
    }
    const auto is = [&](std::string_view t) { return core::iequals(type, t); };
    if (is("Texture") || is("FontString")) {
        return core::iequals(query, "Region");
    }
    if (core::iequals(query, "Frame")) {
        return true; // every other object here is a frame
    }
    if (core::iequals(query, "Button")) {
        return is("CheckButton");
    }
    if (core::iequals(query, "Model")) {
        return is("ModelFFX") || is("PlayerModel") || is("DressUpModel") || is("TabardModel");
    }
    if (core::iequals(query, "PlayerModel")) {
        return is("DressUpModel") || is("TabardModel");
    }
    return false;
}

std::unique_ptr<FrameScript> FrameScript::create(ScriptVm& vm, FrameRegistry& registry) {
    std::unique_ptr<FrameScript> script(new FrameScript(vm, registry));
    script->installMethods();
    script->registerFrameGlobals();
    return script;
}

FrameScript::~FrameScript() = default;

void FrameScript::bind(ScriptObject& object) const {
    lua_State* L = state();
    if (object.luaRef() != 0) {
        return;
    }
    lua_newtable(L);
    lua_pushinteger(L, 0);
    lua_pushlightuserdata(L, &object);
    lua_rawset(L, -3);
    lua_getfield(L, LUA_REGISTRYINDEX, std::format("ow.mt.{}", object.type()).c_str());
    if (lua_istable(L, -1)) {
        lua_setmetatable(L, -2);
    } else {
        lua_pop(L, 1);
    }
    if (!object.name().empty()) {
        lua_getfield(L, LUA_GLOBALSINDEX, object.name().c_str());
        const bool free = lua_isnil(L, -1);
        lua_pop(L, 1);
        if (free) {
            lua_pushvalue(L, -1);
            lua_setfield(L, LUA_GLOBALSINDEX, object.name().c_str());
        }
    }
    object.setLuaRef(luaL_ref(L, LUA_REGISTRYINDEX));
}

void FrameScript::push(ScriptObject& object) const {
    bind(object);
    lua_rawgeti(state(), LUA_REGISTRYINDEX, object.luaRef());
}

void FrameScript::destroyRegion(Region& region) const {
    if (region.luaRef() != 0) {
        lua_State* L = state();
        lua_rawgeti(L, LUA_REGISTRYINDEX, region.luaRef());
        lua_pushnil(L);
        lua_rawseti(L, -2, 0);
        lua_pop(L, 1);
        luaL_unref(L, LUA_REGISTRYINDEX, region.luaRef());
        region.setLuaRef(0);
    }
    m_registry.destroyRegion(region);
}

void FrameScript::setParentKey(ScriptObject& object, std::string_view key) const {
    if (Frame* parent = object.parent(); parent != nullptr) {
        setParentKey(*parent, object, key);
    }
}

void FrameScript::setParentKey(ScriptObject& parent, ScriptObject& child, std::string_view key) const {
    if (key.empty()) {
        return;
    }
    lua_State* L = state();
    push(parent);
    lua_pushlstring(L, key.data(), key.size());
    push(child);
    lua_settable(L, -3);
    lua_pop(L, 1);
}

// The image's size comes with the path, synchronously, and replaces the last image's; checked in the
// original: a 16x16 file gives GetWidth 16 until SetWidth, and a second file replaces it (T-0114).
void FrameScript::setTexture(Region& region, std::string path) const {
    const auto size = imageSize && !path.empty() ? imageSize(path) : std::nullopt;
    region.layout.imageWidth = size ? size->first : 0.0f;
    region.layout.imageHeight = size ? size->second : 0.0f;
    region.texture = std::move(path);
}

bool FrameScript::setModel(Frame& frame, std::string path) const {
    auto& model = frame.model;
    auto info = modelInfo && !path.empty() ? modelInfo(path) : std::nullopt;
    model.file = info ? std::move(path) : std::string{};
    model.box = info ? info->box : std::array<float, 6>{};
    model.cameraCount = info ? info->cameras : 0;
    model.sequences = info ? std::move(info->sequences) : decltype(model.sequences){};
    // A new model (orig: 0x009600E0 takes the new CM2Model) has none of the old one's replaced textures and starts
    // its animation over.
    model.iconTexture.clear();
    model.timeMs = 0.0;
    // SetCamera with an index the model has no camera for leaves none (orig: 0x0095F9F0).
    if (model.camera >= 0 && std::cmp_greater_equal(model.camera, model.cameraCount) && info) {
        model.camera = -1;
    }
    return info.has_value();
}

// A FontString is as big as its text, and never smaller than 1 x 1: an empty one answers 1 for both
// even with points on three sides (checked in the original, T-0114; orig: 0x00483F30, 0x00484080).
// With a width of its own the text wraps to it.
void FrameScript::updateTextSize(Region& region) const {
    const auto size =
        textSize ? textSize(region.font, region.text, region.layout.width, effectiveScale(region)) : std::nullopt;
    region.layout.textWidth = std::max(size ? size->first : 0.0f, 1.0f);
    region.layout.textHeight = std::max(size ? size->second : 0.0f, 1.0f);
}

// orig: CSimpleButton's state (SetButtonState) and CSimpleCheckButton::SetChecked. A state without a
// texture of its own shows the normal one. Checked against the original's IsShown on the login screen's
// buttons and check buttons (T-0218).
void FrameScript::updateButtonLook(Frame& button) const {
    Region* normal = button.part("NormalTexture");
    Region* pushed = button.part("PushedTexture");
    Region* disabled = button.part("DisabledTexture");
    const Region* current = button.pushed ? pushed : normal;
    if (!button.enabled()) {
        current = disabled;
    }
    if (current == nullptr) {
        current = normal;
    }
    for (Region* state : {normal, pushed, disabled}) {
        if (state != nullptr) {
            state->setShown(state == current);
        }
    }
    Region* checked = button.part("CheckedTexture");
    Region* disabledChecked = button.part("DisabledCheckedTexture");
    const bool isChecked = button.value() != 0.0f;
    const Region* check = button.enabled() || disabledChecked == nullptr ? checked : disabledChecked;
    if (!isChecked) {
        check = nullptr;
    }
    for (Region* state : {checked, disabledChecked}) {
        if (state != nullptr) {
            state->setShown(state == check);
        }
    }
    if (!button.disabledFont.empty() && button.part("ButtonText") != nullptr) {
        applyButtonFont(button);
    }
}

void FrameScript::applyButtonFont(Frame& button) const {
    Region* text = button.part("ButtonText");
    if (text == nullptr) {
        // A button with a text and no <ButtonText> makes one for it, after its textures (the original's
        // GetRegions on ConnectionHelpOkay, T-0218; orig: CSimpleButton::SetText).
        if (button.text().empty() || (button.type() != "Button" && button.type() != "CheckButton")) {
            return;
        }
        text = &m_registry.createRegion("FontString", {}, button);
        button.parts().emplace_back("ButtonText", text);
        placeUnanchored(*text, text->font.justifyH);
    }
    if (!button.text().empty()) {
        text->text = button.text(); // a text= on the button is its ButtonText's
    }
    // Disabled, its text takes the DisabledFont when it has one (SecurityMatrixKeypadButtonOK, T-0218);
    // under the mouse, its HighlightFont.
    const std::string* fontName = &button.normalFont;
    if (!button.enabled() && !button.disabledFont.empty()) {
        fontName = &button.disabledFont;
    } else if (button.enabled() && button.hovered && !button.highlightFont.empty()) {
        fontName = &button.highlightFont;
    }
    if (const FontObject* font = fontName->empty() ? nullptr : m_registry.findFont(*fontName)) {
        text->font = font->spec;
        text->fontObject = font->name();
    }
    updateTextSize(*text);
}

std::string FrameScript::globalText(std::string_view name) const {
    lua_State* L = state();
    std::string out(name);
    lua_getfield(L, LUA_GLOBALSINDEX, out.c_str());
    if (lua_type(L, -1) == LUA_TSTRING) {
        out = lua_tostring(L, -1);
    }
    lua_pop(L, 1);
    return out;
}

void FrameScript::update(float elapsed) {
    // The client walks the 9 strata from the bottom, each level from 0 up, and each level's frames in the
    // order they joined it (orig: CSimpleTop 0x00495320 -> CFrameStrataLevel 0x00494A10; docs/re/ui.md
    // "Frame scripts"). Only frames with an OnUpdate handler are visited (T-0399): their ref is cached, so
    // neither the script list nor the ancestors' visibility is scanned here.
    m_registry.prepareUpdateLists();
    const auto& levels = m_registry.updateLevels();
    for (std::size_t strata = 0; strata < levels.size(); ++strata) {
        for (std::size_t level = 0; level < levels[strata].size(); ++level) {
            m_registry.beginUpdateWalk(strata, level, m_updateSnapshot, m_updateSerials);
            for (std::size_t i = 0; i < m_updateSnapshot.size(); ++i) {
                Frame& frame = *m_updateSnapshot[i];
                m_registry.setUpdateWalkPosition(frame.linkSerial());
                // Hide or a strata/level change unlinks the old node (0x00493E90): the next pointer saved
                // before the callback skips it, and the re-linked frame goes to the side list at level+0xC.
                if (frame.linkSerial() != m_updateSerials[i] || frame.onUpdateRef() == 0) {
                    continue;
                }
                lua_pushnumber(state(), elapsed);
                run(frame, "OnUpdate", 1);
            }
            m_registry.endUpdateWalk();
        }
    }
    stepAnimations(elapsed);
    stepItemEvents();
    stepCooldowns();
    stepModels(elapsed);
}

// orig: Item_LockByGuid 0x00513740 / Item_UnlockByGuid 0x00513770 and their 0x0060BFE0 event formatter;
// ITEM_TEXT_BEGIN/READY/CLOSED (0x114/0x116/0x117) and BANKFRAME_OPENED/CLOSED (T-0368).
void FrameScript::stepItemEvents() {
    GameWorld* world = m_environment.world;
    if (world == nullptr) {
        return;
    }
    for (const auto& e : world->takeItemEvents()) {
        using Kind = GameWorld::ItemEvent::Kind;
        switch (e.kind) {
        case Kind::LockChanged:
        case Kind::Locked:
        case Kind::Unlocked: {
            const auto args = itemEventArgs(*world, e.guid);
            const char* name = "ITEM_UNLOCKED";
            if (e.kind == Kind::LockChanged) {
                name = "ITEM_LOCK_CHANGED";
            } else if (e.kind == Kind::Locked) {
                name = "ITEM_LOCKED";
            }
            fireEvent(name, args);
            break;
        }
        case Kind::TextBegin: fireEvent("ITEM_TEXT_BEGIN"); break;
        case Kind::TextReady: fireEvent("ITEM_TEXT_READY"); break;
        case Kind::TextClosed: fireEvent("ITEM_TEXT_CLOSED"); break;
        case Kind::BankOpened: fireEvent("BANKFRAME_OPENED"); break;
        case Kind::BankClosed: fireEvent("BANKFRAME_CLOSED"); break;
        }
    }
}

// Pushes the `requested` argument a group's OnStop/OnFinished takes and runs it.
void FrameScript::runGroupScript(AnimationGroup& group, std::string_view script, bool value) {
    lua::pushBoolean(state(), value);
    run(group, script, 1);
}

// An animation's OnStop takes `requested` too; OnFinished does not (the client's two table formats).
void FrameScript::runAnimationScript(Animation& animation, std::string_view script, bool value) {
    lua::pushBoolean(state(), value);
    run(animation, script, 1);
}

// The value an animation writes to its parent frame. Alpha and Scale are kept as the frame's alpha/scale
// (GetAlpha/GetScale); Translation and Rotation change the layout only in the client's renderer, which
// openwow does not use for a script object's own drawing yet (T-0337). The kind is the one parsed when the
// object was created, not a string lookup on every frame (T-0534).
void FrameScript::applyAnimation(Animation& animation, float progress) {
    ScriptObject* target = animation.parent();
    if (target == nullptr) {
        return;
    }
    const float t = animation.reversing ? 1.0f - progress : progress;
    switch (animation.kind) {
    case AnimationKind::Alpha: target->setAlpha(animation.from + animation.change * t); break;
    case AnimationKind::Scale: target->layout.scale = animation.from + animation.change * t; break;
    case AnimationKind::Rotation:
    case AnimationKind::Translation:
    case AnimationKind::None: break;
    }
}

void FrameScript::beginGroupOrder(AnimationGroup& group, int order) {
    group.currentOrder = order;
    // orig: 0x0049A8F0 starts only the children of the current order bucket through 0x0049AD80, which
    // also fires their OnPlay. Later orders stay reset until their bucket becomes current.
    for (Animation* animation : group.animations) {
        if (animation != nullptr && animation->order == order) {
            animation->begin();
            run(*animation, "OnPlay");
        }
    }
}

// The playing groups' step (orig: CScriptRegionScript::OnUpdate 0x0049C350; order advance 0x0049B470;
// child advance 0x00498D50/0x004985F0). The client steps only the current order bucket: earlier orders are
// forced to their final value, later ones are not started. When all of the current order's children are
// done it advances the bucket and spends the unused part of `elapsed` there, so an order-2 animation never
// overlaps order 1. NONE/REPEAT/BOUNCE are group-wide (T-0534).
void FrameScript::stepAnimations(float elapsed) {
    for (const auto& owned : m_registry.animations()) {
        auto* group = dynamic_cast<AnimationGroup*>(owned.get());
        if (group != nullptr && group->playing && !group->paused) {
            stepAnimationGroup(*group, elapsed);
        }
    }
    // An animation played directly (Animation:Play, without a group) advances on its own.
    for (const auto& owned : m_registry.animations()) {
        auto* animation = dynamic_cast<Animation*>(owned.get());
        if (animation != nullptr && animation->group == nullptr && animation->playing && !animation->paused &&
            !animation->finished) {
            float spent = 0.0f;
            stepAnimation(*animation, elapsed, spent);
        }
    }
}

bool FrameScript::stepCurrentAnimationOrder(AnimationGroup& group, int order, float elapsed, float& spent) {
    bool allDone = true;
    for (Animation* animation : group.animations) {
        if (animation == nullptr || animation->order != order || !animation->playing || animation->paused ||
            animation->finished) {
            continue;
        }
        float used = 0.0f;
        if (!stepAnimation(*animation, elapsed, used)) {
            allDone = false;
        }
        spent = std::max(spent, used);
    }
    return allDone;
}

bool FrameScript::loopAnimationGroup(AnimationGroup& group) {
    // The whole group restarts on a loop (0x0049B470): every child is reset, but only the new
    // current order is started. OnLoop belongs to the group's handler table, not an animation's.
    for (Animation* animation : group.animations) {
        if (animation == nullptr) {
            continue;
        }
        animation->playing = false;
        animation->paused = false;
        animation->elapsed = 0.0f;
        animation->delayLeft = animation->startDelay;
        animation->finished = false;
        animation->reversing = false;
        animation->from = 0.0f;
    }
    if (group.loop == AnimationLoop::Bounce) {
        group.reverseOrder = !group.reverseOrder;
    }
    const auto first = firstAnimationOrder(group, group.reverseOrder);
    if (!first) {
        return false;
    }
    lua_pushnumber(state(), group.reverseOrder ? 2.0 : 1.0);
    run(group, "OnLoop", 1);
    beginGroupOrder(group, *first);
    return true;
}

void FrameScript::finishAnimationGroup(AnimationGroup& group) {
    group.playing = false;
    group.currentOrder.reset();
    runGroupScript(group, "OnFinished", false);
}

void FrameScript::stepAnimationGroup(AnimationGroup& group, float elapsed) {
    group.elapsed += elapsed;
    lua_pushnumber(state(), static_cast<lua_Number>(elapsed));
    run(group, "OnUpdate", 1);

    float left = elapsed;
    // Zero-duration orders (AlertFrames.xml:57) can advance several times in one update, but a looping
    // group of zero-duration orders must not keep the frame loop alive.
    constexpr int kMaxOrderSteps = 64;
    for (int steps = 0; left > 0.0f && steps < kMaxOrderSteps; ++steps) {
        if (!group.currentOrder) {
            const auto first = firstAnimationOrder(group, group.reverseOrder);
            if (!first) {
                finishAnimationGroup(group);
                return;
            }
            beginGroupOrder(group, *first);
        }

        float spent = 0.0f;
        const int order = group.currentOrder.value_or(0);
        if (!stepCurrentAnimationOrder(group, order, left, spent)) {
            return;
        }

        // The client subtracts the time consumed by the slowest child of the finished order from the
        // frame's elapsed before stepping the next one (0x0049C350's `local_c -= local_10`).
        left = std::max(0.0f, left - spent);
        const auto next = nextAnimationOrder(group, order, group.reverseOrder);
        if (next) {
            beginGroupOrder(group, *next);
        } else if (group.loop == AnimationLoop::None || !loopAnimationGroup(group)) {
            finishAnimationGroup(group);
            return;
        }
    }
}

bool FrameScript::stepAnimation(Animation& animation, float elapsed, float& spent) {
    const float duration = effectiveDuration(animation.duration);
    float left = elapsed;
    if (animation.delayLeft > 0.0f) {
        const float used = std::min(animation.delayLeft, left);
        animation.delayLeft -= used;
        left -= used;
        spent += used;
        if (animation.delayLeft > 0.0f) {
            return false;
        }
    }
    if (left > 0.0f) {
        const float before = animation.elapsed;
        animation.elapsed += left;
        spent += std::min(left, std::max(0.0f, duration - before));
        lua_pushnumber(state(), static_cast<lua_Number>(left));
        run(animation, "OnUpdate", 1);
        applyAnimation(animation, std::clamp(animation.elapsed / duration, 0.0f, 1.0f));
    }
    if (animation.elapsed < duration) {
        return false;
    }
    completeAnimation(animation);
    return true;
}

void FrameScript::completeAnimation(Animation& animation) {
    // The client leaves the child's start flag (+0x34) set after OnFinished: IsPlaying stays true until
    // Stop/Finish or a group loop resets it (hooked sample, 2026-11-27). IsDone reads `finished`.
    animation.finished = true;
    // The last frame's value, not the start's: the client leaves the final change applied.
    applyAnimation(animation, 1.0f);
    run(animation, "OnFinished");
}

// The shown Cooldown frames' step (orig: CGCooldown's OnLayerUpdate 0x005EC8F0, after the frame's own OnUpdate; ours
// after every frame's), on GetTime's millisecond clock. One whose star has finished hides itself (0x0048F620),
// which runs OnHide: a handler may show or hide others, so this walks by index over the list, which only grows.
void FrameScript::stepCooldowns() {
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch());
    const auto nowMs = static_cast<std::uint32_t>(ms.count());
    for (std::size_t i = 0; i < m_registry.cooldowns().size(); ++i) {
        Frame& frame = *m_registry.cooldowns()[i];
        if (frame.cooldown.set && frame.visible() && stepCooldown(frame, nowMs)) {
            setShown(frame, false);
        }
    }
}

// The shown Model frames' animation time (orig: CSimpleModel's OnLayerUpdate 0x00960280 advances the frame's scene by
// the frame's elapsed seconds * 1000, 0x0081C9C0). At the end of the sequence the model's end callback runs
// (CM2Model_OnSequenceEnd 0x0082E790 queues it with its fourth argument 0); the frame's, 0x0095F370 (set by
// 0x009600E0), runs OnAnimFinished then. The sequence keeps looping: ItemAnimTemplate's handler hides the frame, which
// stops it. Ours fires once per frame however many ends one step crosses, and only for a model loaded from a file (a
// PlayerModel's unit copy is animated by the host). A handler may show or hide others, so this walks by index.
void FrameScript::stepModels(float elapsed) {
    for (std::size_t i = 0; i < m_registry.models().size(); ++i) {
        Frame& frame = *m_registry.models()[i];
        auto& model = frame.model;
        if (model.file.empty() || !frame.visible()) {
            continue;
        }
        model.timeMs += static_cast<double>(elapsed) * 1000.0;
        const auto duration = model.sequenceDuration();
        if (duration == 0 || model.timeMs < static_cast<double>(duration)) {
            continue;
        }
        model.timeMs = std::fmod(model.timeMs, static_cast<double>(duration));
        run(frame, "OnAnimFinished");
    }
}

// orig: CSimpleEditBox_SetFocus 0x00965120 / CSimpleEditBox_ClearFocus 0x009651F0: after its focus script each box
// sets the caret flag (+0x2A4 |= 4), so the next layer update runs its OnCursorChanged; ours run it at once. That is
// what gives a scrolling edit box shown with the focus (HelpFrameOpenTicketEditBox) its cursorOffset before any text.
void FrameScript::setFocus(Frame* edit) {
    if (m_focus == edit) {
        return;
    }
    if (Frame* old = std::exchange(m_focus, nullptr)) {
        updateEditLook(*old);
        run(*old, "OnEditFocusLost");
        editCursorChanged(*old);
    }
    // OnEditFocusLost may have given the focus to another box already: that one keeps it.
    if (edit == nullptr || m_focus != nullptr) {
        return;
    }
    m_focus = edit;
    edit->edit.blink = 0.0f;
    updateEditLook(*edit);
    run(*edit, "OnEditFocusGained");
    editCursorChanged(*edit);
}

void FrameScript::placeEditText(Frame& edit) const {
    Region* text = edit.part("FontString");
    if (text == nullptr) {
        return;
    }
    const auto& [left, right, top, bottom] = edit.edit.textInsets;
    text->clearPoints();
    text->setPoint(FramePoint::TopLeft,
                   Anchor{.relativeTo = &edit, .relativePoint = FramePoint::TopLeft, .x = left, .y = -top});
    text->setPoint(FramePoint::BottomRight,
                   Anchor{.relativeTo = &edit, .relativePoint = FramePoint::BottomRight, .x = -right, .y = bottom});
    updateEditLook(edit);
}

void FrameScript::editTextChanged(Frame& edit, bool userInput) {
    showEditText(edit);
    lua::pushBoolean(state(), userInput ? 1 : 0);
    run(edit, "OnTextChanged", 1);
}

// orig: CSimpleEditBox_FireCursorChanged @ 0x009627E0 (docs/re/ui.md). The caret update 0x00964A90 calls it
// when CSimpleEditBox_OnLayerUpdate 0x00967020 sees the caret-moved flag (+0x2A4 & 4): it passes the caret's
// x, its negative y from the top of the text, and the caret's width and height, converted to UI units. Our
// edit boxes have no layer-update queue, so the callers run it as soon as the caret moves.
void FrameScript::editCursorChanged(Frame& edit) {
    const Region* shown = edit.part("FontString");
    if (shown == nullptr) {
        return;
    }
    const float height = std::max(shown->font.height, 1.0f);
    const EditPoint point = editPointAt(edit, edit.edit.cursor);
    lua_pushnumber(state(), point.x);
    lua_pushnumber(state(), -static_cast<float>(point.line) * (height + shown->font.spacing));
    lua_pushnumber(state(), kEditCursorWidth);
    lua_pushnumber(state(), height);
    run(edit, "OnCursorChanged", 4);
}

void FrameScript::showEditText(Frame& edit) const {
    edit.edit.cursor = core::utf8Floor(edit.text(), edit.edit.cursor);
    if (Region* shown = edit.part("FontString")) {
        if (edit.edit.password) {
            std::size_t letters = 0;
            for (std::size_t at = 0; at < edit.text().size(); at += core::utf8Length(edit.text(), at)) {
                ++letters;
            }
            shown->text.assign(letters, '*');
        } else {
            shown->text = edit.text();
        }
        updateTextSize(*shown);
    }
    updateEditLook(edit);
}

// orig: CSimpleEditBox's insert, which keeps to letters= (characters) and SetMaxBytes; numeric= takes digits only.
void FrameScript::insertEditText(Frame& edit, std::string_view text, bool userInput) {
    std::size_t letters = 0;
    for (std::size_t at = 0; at < edit.text().size(); at += core::utf8Length(edit.text(), at)) {
        ++letters;
    }
    std::size_t& cursor = edit.edit.cursor;
    cursor = core::utf8Floor(edit.text(), cursor);
    const std::size_t before = edit.text().size();
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t length = core::utf8Length(text, at);
        const std::string_view letter = text.substr(at, length);
        at += length;
        if (edit.edit.numeric && (letter.size() != 1 || letter[0] < '0' || letter[0] > '9')) {
            continue;
        }
        if (edit.edit.maxLetters > 0 && std::cmp_greater_equal(letters, edit.edit.maxLetters)) {
            break;
        }
        if (edit.edit.maxBytes > 0 && std::cmp_greater(edit.text().size() + letter.size(), edit.edit.maxBytes)) {
            break;
        }
        edit.text().insert(cursor, letter);
        cursor += letter.size();
        ++letters;
    }
    if (edit.text().size() != before) {
        editTextChanged(edit, userInput);
        editCursorChanged(edit);
    }
}

// orig: 0x00966580. The client then runs a handler of its own (the function pointer at +0x3A8 of the box, not
// identified): not run here.
void FrameScript::replaceEditText(Frame& edit, std::string_view text, bool userInput) {
    if (text == edit.text()) {
        return;
    }
    const bool had = !edit.text().empty();
    edit.text().clear();
    edit.edit.cursor = 0;
    const bool numeric = std::exchange(edit.edit.numeric, false);
    insertEditText(edit, text, userInput); // OnTextChanged and OnCursorChanged when anything went in
    edit.edit.numeric = numeric;
    if (edit.text().empty() && had) {
        // Emptied: the caret moved once (the client's layer update gives one OnCursorChanged however often it moved).
        editTextChanged(edit, userInput);
        editCursorChanged(edit);
    }
}

// The client's wrapped lines for an edit box come from its FontString's layout (0x00966710's line array at
// +0x308). Our layout carries byte offsets now; the fallback is the '\n' bytes alone.
namespace {

bool laidEdit(const FrameScript& script, const Frame& edit, TextLayout& out) {
    const Region* shown = edit.part("FontString");
    if (shown == nullptr || edit.edit.password || !script.textLayout) {
        return false;
    }
    const float wrap = std::max(shown->layout.width, edit.layout.width);
    return script.textLayout(shown->font, edit.text(), wrap, effectiveScale(*shown), out) && !out.lines.empty();
}

} // namespace

std::vector<FrameScript::EditLineSpan> FrameScript::editLines(const Frame& edit) const {
    std::vector<EditLineSpan> lines;
    TextLayout laid;
    if (laidEdit(*this, edit, laid)) {
        for (const TextLayout::Line& line : laid.lines) {
            lines.push_back(
                {.firstByte = line.firstByte, .endByte = line.endByte, .width = static_cast<float>(line.width)});
        }
        return lines;
    }
    std::size_t start = 0;
    const std::string_view text = edit.text();
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            lines.push_back({.firstByte = start, .endByte = i});
            start = i + 1;
        }
    }
    lines.push_back({.firstByte = start, .endByte = text.size()});
    return lines;
}

FrameScript::EditPoint FrameScript::editPointAt(const Frame& edit, std::size_t at) const {
    at = std::min(at, edit.text().size());
    const std::string_view text = edit.text();
    TextLayout laid;
    if (laidEdit(*this, edit, laid)) {
        std::size_t index = laid.lines.size() - 1;
        for (std::size_t i = 0; i < laid.lines.size(); ++i) {
            const std::size_t endByte = laid.lines[i].endByte;
            // A byte on a line break belongs to the line being left, not to the next line's left edge:
            // the first highlight of a selection through '\n' reaches this line's text width (T-0504).
            // A wrapped line's end is the next line's first byte, so that case still moves down.
            const bool atBreak = at == endByte && (at == text.size() || (at < text.size() && text[at] == '\n'));
            if (at < endByte || atBreak || i + 1 == laid.lines.size()) {
                index = i;
                break;
            }
        }
        const TextLayout::Line& line = laid.lines[index];
        auto x = static_cast<float>(line.width);
        for (std::size_t g = line.first; g < line.first + line.count; ++g) {
            if (laid.glyphs[g].byte >= at) {
                x = static_cast<float>(laid.glyphs[g].x);
                break;
            }
        }
        if (at <= line.firstByte) {
            x = 0.0f;
        }
        return {.line = index, .x = x};
    }
    const std::size_t lastBreak = at > 0 ? text.rfind('\n', at - 1) : std::string_view::npos;
    const std::size_t start = lastBreak == std::string_view::npos ? 0 : lastBreak + 1;
    const std::size_t line = static_cast<std::size_t>(std::ranges::count(text.substr(0, at), '\n'));
    const Region* shown = edit.part("FontString");
    if (shown == nullptr) {
        return {.line = line, .x = 0.0f};
    }
    float x = editPrefixWidth(edit, *shown, at) - editPrefixWidth(edit, *shown, start);
    if (x <= 0.0f && at > start) {
        x = static_cast<float>(at - start); // no font host: keep the byte column, as the client does for ASCII
    }
    return {.line = line, .x = x};
}

// Where the caret or a selection edge stands before byte `at` of the box's text (one '*' a character in a password
// box): the pen position of the glyph there (textCaret), in the FontString's units; 0 for none or when nothing
// measures.
float FrameScript::editPrefixWidth(const Frame& edit, const Region& shown, std::size_t at) const {
    std::size_t before = core::utf8Floor(edit.text(), std::min(at, edit.text().size()));
    if (edit.edit.password) {
        std::size_t letters = 0;
        for (std::size_t i = 0; i < before; i += core::utf8Length(edit.text(), i)) {
            ++letters;
        }
        before = letters; // the shown text is one '*' a character
    }
    before = std::min(before, shown.text.size());
    if (before == 0) {
        return 0.0f;
    }
    if (textCaret) {
        return textCaret(shown.font, shown.text, before, effectiveScale(shown)).value_or(0.0f);
    }
    if (!textSize) {
        return 0.0f;
    }
    const auto size = textSize(shown.font, std::string_view(shown.text).substr(0, before), 0, effectiveScale(shown));
    return size ? size->first : 0.0f;
}

// 0x00965D70: the first texture takes the selection's first line, the second lines strictly
// between the first and the last (hidden when they are neighbours), the third the last line.
void FrameScript::updateEditSelection(Frame& edit, Region& shown, const std::array<Region*, 3>& parts, float height,
                                      float step) const {
    const std::size_t size = edit.text().size();
    const std::size_t from = std::min(edit.edit.selStart, size);
    const std::size_t to = std::min(edit.edit.selEnd, size);
    if (to <= from) {
        return;
    }
    const auto lines = editLines(edit);
    std::size_t first = lines.size();
    std::size_t last = lines.size();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (first == lines.size() && from <= lines[i].endByte) {
            first = i;
        }
        if (to <= lines[i].endByte) {
            last = i;
            break;
        }
    }
    if (first >= lines.size() || last >= lines.size()) {
        return;
    }
    const auto place = [&](Region* part, std::size_t line, std::size_t begin, std::size_t end, float rows = 1.0f) {
        if (part == nullptr || end <= begin) {
            return;
        }
        part->setShown(true);
        part->setPoint(FramePoint::Left, Anchor{
                                             .relativeTo = &shown,
                                             .relativePoint = FramePoint::Left,
                                             .x = editPointAt(edit, begin).x,
                                             .y = -static_cast<float>(line) * step,
                                         });
        part->layout.width = std::max(editPointAt(edit, end).x - editPointAt(edit, begin).x, 0.0f);
        part->layout.height = height * rows;
    };
    if (first == last) {
        place(parts[0], first, from, to);
    } else {
        place(parts[0], first, from, lines[first].endByte);
        // The client's middle texture covers every whole line between the first and the last (0x00965D70),
        // ending at the last of those lines' text width, not at the next line's left edge.
        place(parts[1], first + 1, lines[first + 1].firstByte, lines[last - 1].endByte,
              static_cast<float>(last - first - 1));
        place(parts[2], last, lines[last].firstByte, to);
    }
}

// The cursor is the edit box's OVERLAY texture (the fifth region it makes, T-0218), four units wide and the
// font's height, at the end of the text before the cursor. A selection on the line is the first highlight texture
// (0x00967020's layer update, seen in the original: LEFT to the FontString's LEFT at the width before the selection,
// as wide as the selected text, the font's height; T-0395).
void FrameScript::updateEditLook(Frame& edit) const {
    Region* shown = edit.part("FontString");
    if (shown == nullptr) {
        return;
    }
    const float height = std::max(shown->font.height, 1.0f);
    const float step = height + shown->font.spacing;
    const std::array parts{edit.part("EditHighlight"), edit.part("EditHighlight2"), edit.part("EditHighlight3")};
    for (Region* part : parts) {
        if (part != nullptr) {
            part->setShown(false);
        }
    }
    updateEditSelection(edit, *shown, parts, height, step);
    Region* cursor = edit.part("EditCursor");
    if (cursor == nullptr) {
        return;
    }
    constexpr float kBlinkSeconds = 0.5f;
    const bool on = static_cast<int>(edit.edit.blink / kBlinkSeconds) % 2 == 0;
    cursor->setShown(m_focus == &edit && on);
    if (!cursor->shown()) {
        return;
    }
    const EditPoint point = editPointAt(edit, edit.edit.cursor);
    cursor->setPoint(FramePoint::Left, Anchor{
                                           .relativeTo = shown,
                                           .relativePoint = FramePoint::Left,
                                           .x = point.x,
                                           .y = -static_cast<float>(point.line) * step,
                                       });
    cursor->layout.width = kEditCursorWidth;
    cursor->layout.height = height;
}

ScriptObject* FrameScript::toObject(lua_State* L, int index) {
    if (!lua_istable(L, index)) {
        return nullptr;
    }
    lua_rawgeti(L, index, 0);
    auto* object = static_cast<ScriptObject*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return object;
}

std::optional<std::string_view> FrameScript::handlerFormat(std::string_view frameType, std::string_view script) {
    if (auto f = find(typeHandlers(frameType), script)) {
        return f;
    }
    if (core::iequals(frameType, "ScrollingMessageFrame")) {
        if (auto f = find(kScrollingMessageHandlers, script)) {
            return f;
        }
    }
    if (auto f = find(kFrameHandlers, script)) {
        return f;
    }
    return find(kObjectHandlers, script);
}

std::expected<int, std::string> FrameScript::compileHandler(std::string_view script, std::string_view format,
                                                            std::string_view code) {
    lua_State* L = state();
    std::string source(format);
    if (const auto at = source.find("%s"); at != std::string::npos) {
        source.replace(at, 2, code);
    }
    const std::string chunk = std::format("*:{}", script);
    if (luaL_loadbuffer(L, source.data(), source.size(), chunk.c_str()) != 0) {
        std::string message = lua_tostring(L, -1) != nullptr ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        return std::unexpected(std::move(message));
    }
    if (!m_vm.call(0, 1)) {
        return std::unexpected(m_vm.errors().back());
    }
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return std::unexpected(std::format("{}: not a function", chunk));
    }
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

int FrameScript::globalFunction(std::string_view name) const {
    lua_State* L = state();
    lua_getfield(L, LUA_GLOBALSINDEX, std::string(name).c_str());
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return 0;
    }
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

int FrameScript::copyRef(int ref) const {
    if (ref == 0) {
        return 0;
    }
    lua_State* L = state();
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

void FrameScript::setHandler(ScriptObject& object, std::string_view script, int ref) const {
    const int old = object.script(script);
    object.setScript(script, ref);
    if (Frame* frame = asFrame(&object); frame != nullptr && core::iequals(script, "OnUpdate")) {
        m_registry.setUpdating(*frame, ref);
    }
    if (old != 0 && old != ref) {
        luaL_unref(state(), LUA_REGISTRYINDEX, old);
    }
}

bool FrameScript::run(ScriptObject& object, std::string_view script, int nargs) {
    lua_State* L = state();
    const int function = object.script(script);
    if (function == 0) {
        lua_pop(L, nargs);
        return true;
    }
    const int first = lua_gettop(L) - nargs + 1;
    const bool isEvent = core::iequals(script, "OnEvent") && nargs > 0;
    lua_checkstack(L, 2 * nargs + 8);

    // Save and set the globals: this, event, then arg1.. for the arguments after the event. The
    // name is built in a buffer as the client does (0x00AF57F4): nothing here may need a destructor,
    // because a metamethod on _G can raise and longjmp past this frame.
    ArgName argName;
    push(object);
    const int self = lua_gettop(L);
    lua_getfield(L, LUA_GLOBALSINDEX, "this");
    const int oldThis = lua_gettop(L);
    lua_pushvalue(L, self);
    lua_setfield(L, LUA_GLOBALSINDEX, "this");
    int oldEvent = 0;
    if (isEvent) {
        lua_getfield(L, LUA_GLOBALSINDEX, "event");
        oldEvent = lua_gettop(L);
        lua_pushvalue(L, first);
        lua_setfield(L, LUA_GLOBALSINDEX, "event");
    }
    const int oldArgs = lua_gettop(L) + 1;
    const int argCount = isEvent ? nargs - 1 : nargs;
    for (int i = 0; i < argCount; ++i) {
        const char* name = argName(i + 1);
        lua_getfield(L, LUA_GLOBALSINDEX, name);
        lua_pushvalue(L, first + nargs - argCount + i);
        lua_setfield(L, LUA_GLOBALSINDEX, name);
    }

    lua_rawgeti(L, LUA_REGISTRYINDEX, function);
    lua_pushvalue(L, self);
    for (int i = 0; i < nargs; ++i) {
        lua_pushvalue(L, first + i);
    }
    const auto scope = ow_taint_begin(L);
    const bool ok = m_vm.call(nargs + 1, 0);
    ow_taint_end(L, scope);

    for (int i = argCount; i-- > 0;) {
        restoreGlobal(L, argName(i + 1), oldArgs + i);
    }
    if (isEvent) {
        restoreGlobal(L, "event", oldEvent);
    }
    restoreGlobal(L, "this", oldThis);
    lua_settop(L, first - 1);
    return ok;
}

void FrameScript::fireEvent(std::string_view event, std::span<const std::string> args) {
    const auto it = m_eventFrames.find(event);
    if (it == m_eventFrames.end()) {
        return;
    }
    // A snapshot: a handler may register or unregister frames (or fire another event) while we go.
    // It goes on the end of m_dispatch, so a nested event stacks its own above ours and the vector's
    // capacity is reused instead of a new allocation per event. By index, as a nested event may
    // reallocate it. Truncated by hand rather than by a destructor: a Lua error may longjmp past
    // this frame, which would leave a few stale entries below later snapshots and nothing worse.
    const std::size_t base = m_dispatch.size();
    m_dispatch.insert(m_dispatch.end(), it->second.begin(), it->second.end());
    const std::size_t end = m_dispatch.size();
    lua_State* L = state();
    /* The client's FrameScript_SignalEvent 0x0081B530 zeroes the taint context while it pushes the
     * event arguments: a blocked action's source must not taint its own handler (T-0101). */
    const auto scope = ow_taint_begin(L);
    for (std::size_t i = base; i < end; ++i) {
        lua_pushlstring(L, event.data(), event.size());
        for (const auto& a : args) {
            lua_pushlstring(L, a.data(), a.size());
        }
        run(*m_dispatch[i], "OnEvent", static_cast<int>(args.size()) + 1);
    }
    ow_taint_end(L, scope);
    m_dispatch.resize(base);
}

void FrameScript::fireEvent(std::string_view event, std::span<const EventArg> args) {
    const auto it = m_eventFrames.find(event);
    if (it == m_eventFrames.end()) {
        return;
    }
    // As the string overload above: a snapshot on the end of m_dispatch.
    const std::size_t base = m_dispatch.size();
    m_dispatch.insert(m_dispatch.end(), it->second.begin(), it->second.end());
    const std::size_t end = m_dispatch.size();
    lua_State* L = state();
    const auto scope = ow_taint_begin(L); // the client's event dispatch pushes secure arguments
    for (std::size_t i = base; i < end; ++i) {
        lua_pushlstring(L, event.data(), event.size());
        for (const auto& a : args) {
            lua::pushArg(L, a);
        }
        run(*m_dispatch[i], "OnEvent", static_cast<int>(args.size()) + 1);
    }
    ow_taint_end(L, scope);
    m_dispatch.resize(base);
}

void FrameScript::registerEvent(Frame& frame, std::string_view event) {
    if (std::ranges::any_of(frame.events(), [&](const std::string& e) { return core::iequals(e, event); })) {
        return;
    }
    frame.events().emplace_back(event);
    auto it = m_eventFrames.find(event);
    if (it == m_eventFrames.end()) {
        it = m_eventFrames.emplace(std::string(event), std::vector<Frame*>{}).first;
    }
    it->second.push_back(&frame);
}

void FrameScript::unregisterEvent(Frame& frame, std::string_view event) {
    if (std::erase_if(frame.events(), [&](const std::string& e) { return core::iequals(e, event); }) == 0) {
        return;
    }
    if (const auto it = m_eventFrames.find(event); it != m_eventFrames.end()) {
        std::erase(it->second, &frame);
    }
}

void FrameScript::unregisterAllEvents(Frame& frame) {
    for (const auto& event : frame.events()) {
        if (const auto it = m_eventFrames.find(event); it != m_eventFrames.end()) {
            std::erase(it->second, &frame);
        }
    }
    frame.events().clear();
}

} // namespace ow::ui
