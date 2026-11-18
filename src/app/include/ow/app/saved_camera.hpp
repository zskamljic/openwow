#pragma once
// The camera a character logs in with and leaves with: cameraSavedDistance and cameraSavedPitch, saved per character
// (the character's config cache, account data 1; docs/re/camera.md "The saved camera").

#include "ow/core/cvar.hpp"
#include "ow/world/player.hpp"

namespace ow::app {

// orig: 0x005FF3E0, once the character's config is parsed (0x00518BF0): the distance held to [0, 50], the pitch in
// degrees (positive looks down).
void applySavedCamera(const core::CVarRegistry& cvars, world::PlayerController& player);
// orig: 0x005FF320, before the character's config is written when leaving the world (0x00512890): both as "%f".
void saveCamera(core::CVarRegistry& cvars, const world::PlayerController& player);

} // namespace ow::app
