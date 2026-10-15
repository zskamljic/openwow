// Texture path rules (no GPU: TextureCache itself needs a device, its path helpers do not).
#include "ow/world/textures.hpp"

#include <doctest/doctest.h>

using namespace ow;

TEST_CASE("textures: specular sibling path") {
    // The client replaces the extension: MTEX "Tileset\\X.blp" loads "Tileset\\X_s.blp" when the
    // specular CVar is on (CMapArea_LoadTileTexture 0x007D6980).
    CHECK(world::specularPath("Tileset\\Azeroth\\ElwynnDirt01.blp") == "Tileset\\Azeroth\\ElwynnDirt01_s.blp");
    // MPQ paths are case-insensitive, so the extension is too (the data mixes .blp / .BLP).
    CHECK(world::specularPath("Tileset\\X.BLP") == "Tileset\\X_s.blp");
    CHECK(world::specularPath("Tileset\\X.Blp") == "Tileset\\X_s.blp");
    // A path that is not a .blp still gets a sibling rather than losing its last characters.
    CHECK(world::specularPath("X.tga") == "X.tga_s.blp");
    CHECK(world::specularPath("") == "_s.blp");
    CHECK(world::specularPath(".blp") == "_s.blp");
    // Only the last extension is replaced, not the first "blp" in the name.
    CHECK(world::specularPath("blp\\X.blp") == "blp\\X_s.blp");
}
