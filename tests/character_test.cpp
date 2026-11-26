#include "test_env.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/character.hpp"
#include "ow/world/model_prep.hpp"

#include <doctest/doctest.h>

using namespace ow::world;

TEST_CASE("character: geoset selection") {
    auto g = GeosetSelection::naked();
    g.hair = 11;
    CHECK(g.visible(0));  // body
    CHECK(g.visible(11)); // hair style
    CHECK_FALSE(g.visible(5));
    CHECK(g.visible(401)); // bare hands
    CHECK_FALSE(g.visible(402));
    CHECK(g.visible(702)); // ears
    CHECK_FALSE(g.visible(701));
    CHECK(g.visible(1301));
    CHECK_FALSE(g.visible(1703)); // no eye glow
    g.values[1] = 0;
    CHECK_FALSE(g.visible(101));
}

TEST_CASE("character: body regions tile the 512x512 texture without overlap") {
    std::uint32_t area = 0;
    for (const auto& r : kBodyRegions) {
        CHECK(r.x + r.width <= kBodyTextureSize);
        CHECK(r.y + r.height <= kBodyTextureSize);
        area += r.width * r.height;
    }
    CHECK(area == kBodyTextureSize * kBodyTextureSize);
}

TEST_CASE("character: looks from the real DBCs" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));

    // The test character Owbot: human female, skin 9, face 12, hair 9 (colour 4), facial 3.
    auto look = lib->character(
        {.race = 1, .gender = 1, .skin = 9, .face = 12, .hairStyle = 9, .hairColor = 4, .facialHair = 3});
    REQUIRE(look.has_value());
    CHECK(look->model == "Character\\Human\\Female\\HumanFemale.m2");
    REQUIRE(look->body.size() >= 3);
    CHECK_FALSE(look->body[0].region.has_value()); // the skin is the base layer
    CHECK(look->body[0].texture.find("HumanFemaleSkin00_09") != std::string::npos);
    CHECK(look->hair.find("Hair") != std::string::npos);
    REQUIRE(look->geosets.has_value());
    CHECK(look->geosets->hair == 11);
    CHECK(look->geosets->values[3] == 4);
    CHECK(look->geosets->values[1] == 0);
    for (const auto& layer : look->body) {
        CHECK_MESSAGE(fs.read(layer.texture).has_value(), layer.texture);
    }

    const auto image = compositeBody(fs, look->body);
    CHECK(image.width == kBodyTextureSize);

    // A plain creature: the white rabbit uses its texture variation as monster skin 1.
    auto rabbit = lib->creature(328);
    REQUIRE(rabbit.has_value());
    CHECK(rabbit->model.ends_with(".m2"));
    CHECK(rabbit->monster[0].ends_with("RabbitSkinwhite.blp"));
    CHECK(fs.read(rabbit->model).has_value());
    CHECK(fs.read(rabbit->monster[0]).has_value());
    CHECK_FALSE(rabbit->geosets.has_value());

    CHECK_FALSE(lib->character({200, 0, 0, 0, 0, 0, 0}).has_value());
    CHECK_FALSE(lib->creature(0xFFFFFF).has_value());
}

// The original's 11-id loop at FUN_00730100 0x007301ca maps CreatureDisplayInfoExtra +0x20 + 4*i to component
// slot i; slot 0 is the head. This is one real row, not a synthetic display id: CreatureDisplayInfo 1278 ->
// CreatureDisplayInfoExtra 46 (Scourge male), whose NPCItemDisplay0 is ItemDisplayInfo 15911.
TEST_CASE("character: NPCItemDisplay0 hangs a real helm on a baked-body NPC" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));

    auto look = lib->creature(1278);
    REQUIRE_MESSAGE(look.has_value(), (look ? "" : look.error()));
    CHECK(look->bakedBody.ends_with("CreatureDisplayExtra-00046.blp"));
    CHECK(look->body.empty());
    REQUIRE(look->attachments.size() == 1);
    CHECK(look->attachments[0].attachment == AttachmentPoint::Helm);
    CHECK(look->attachments[0].model == R"(Item\ObjectComponents\Head\Helm_Robe_C_01_ScM.mdx)");
    CHECK(look->attachments[0].texture == R"(Item\ObjectComponents\Head\Helm_Robe_C_01Purple.blp)");
    CHECK(fs.read("Item\\ObjectComponents\\Head\\Helm_Robe_C_01_ScM.m2").has_value());
    CHECK(fs.read(look->attachments[0].texture).has_value());
}

// What World's unit loader prepares on its thread (T-0398): the files realizeLook and M2Renderer::addUnit load, by
// the keys they take them by, and nothing the renderers hold already.
TEST_CASE("character: prepareLook prepares a unit's files" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));

    auto look = lib->character(
        {.race = 1, .gender = 1, .skin = 9, .face = 12, .hairStyle = 9, .hairColor = 4, .facialHair = 3});
    REQUIRE(look.has_value());
    TileAssets out;
    AssetPreparer prepare(fs, nullptr, out);
    prepareLook(*look, prepare, out);
    const auto model = out.m2s.find(m2Key(look->model));
    REQUIRE(model != out.m2s.end());
    CHECK(model->second.has_value());
    REQUIRE(out.images.contains(bodyCompositeKey(look->body))); // the composite, as TextureCache::acquire's key
    CHECK(out.images.at(bodyCompositeKey(look->body)).width == kBodyTextureSize);
    const auto hair = out.textures.find(ow::core::toLowerAscii(look->hair));
    REQUIRE(hair != out.textures.end());
    CHECK(hair->second.has_value());

    // The rabbit's skin; with its model and composite-free look already loaded, only what is new is read.
    auto rabbit = lib->creature(328);
    REQUIRE(rabbit.has_value());
    ResidentKeys resident;
    resident.add(m2Key(rabbit->model));
    TileAssets second;
    AssetPreparer again(fs, &resident, second);
    prepareLook(*rabbit, again, second);
    CHECK(second.m2s.empty());
    CHECK(second.images.empty());
    CHECK(second.textures.contains(ow::core::toLowerAscii(rabbit->monster[0])));

    // A body made before is not made again.
    resident.add("generated:" + bodyCompositeKey(look->body));
    TileAssets third;
    AssetPreparer once(fs, &resident, third);
    prepareLook(*look, once, third);
    CHECK(third.images.empty());
}
