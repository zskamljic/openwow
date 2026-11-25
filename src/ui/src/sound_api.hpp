#pragma once

// The Lua sound functions both the glue and the game register (sound_api.cpp, T-0127).

struct lua_State;

namespace ow::ui::sound_api {

int playSound(lua_State* L);     // PlaySound(id or "kit name") (orig: Script_PlaySound 0x009858B0)
int playSoundFile(lua_State* L); // PlaySoundFile("file") (orig: Script_PlaySoundFile 0x009859B0)
int playMusic(lua_State* L);     // PlayMusic("file") (orig: Script_PlayMusic 0x00985950)
int stopMusic(lua_State* L);     // StopMusic() (orig: Script_StopMusic 0x00985A10)

} // namespace ow::ui::sound_api
