/// @file sound_api.cpp
/// PlaySound, PlaySoundFile, PlayMusic and StopMusic (T-0127; docs/re/sound.md "Lua"). Without a sound system
/// (tests, no device setup) they check their arguments and play nothing.

#include "sound_api.hpp"

#include "lua_helpers.hpp"

#include "ow/sound/sound_system.hpp"

namespace ow::ui::sound_api {
namespace {

sound::SoundSystem* soundOf(lua_State* L) { return lua::owner(L).environment().sound; }

// orig: 0x004C9110 through the two script functions, which answer 1 whatever happened.
int playFile(lua_State* L, const char* usage, sound::Category category) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "{}", usage);
    }
    if (auto* sound = soundOf(L)) {
        (void)sound->playFile(lua_tostring(L, 1), category);
    }
    lua_pushnumber(L, 1);
    return 1;
}

} // namespace

// orig: a number is the kit id (truncated); a string a kit name (0x004CCAA0: 0, nothing, for an unknown one);
// then 0x004C8FC0, a UI sound.
int playSound(lua_State* L) {
    auto* sound = soundOf(L);
    if (lua_isnumber(L, 1) != 0) {
        if (sound != nullptr) {
            sound->playUiKit(static_cast<std::uint32_t>(static_cast<std::int32_t>(lua_tonumber(L, 1))));
        }
        return 0;
    }
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: PlaySound(\"sound\")");
    }
    if (sound != nullptr) {
        sound->playUiKit(sound->kitId(lua_tostring(L, 1)));
    }
    return 0;
}

int playSoundFile(lua_State* L) {
    return playFile(L, "Usage: PlaySoundFile(\"soundfile\")", sound::Category::ScriptSound);
}

int playMusic(lua_State* L) { return playFile(L, "Usage: PlayMusic(\"musicfile\")", sound::Category::ScriptMusic); }

int stopMusic(lua_State* L) {
    if (auto* sound = soundOf(L)) {
        sound->stopScriptMusic();
    }
    return 0;
}

} // namespace ow::ui::sound_api
