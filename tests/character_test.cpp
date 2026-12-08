#include "test_env.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/character.hpp"
#include "ow/world/model_prep.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

// The original's 11-id loop at FUN_00730100 0x00730207 maps CreatureDisplayInfoExtra +0x20 + 4*i to component
// slot i; slot 0 is the head. This is one real row, not a synthetic display id: CreatureDisplayInfo 1278 ->
// CreatureDisplayInfoExtra 46 (Scourge male), whose NPCItemDisplay0 is ItemDisplayInfo 15911.
TEST_CASE("character: NPCItemDisplay0 hangs a real helm on a baked-body NPC" * doctest::skip(!ow::test::clientDir())) {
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

// T-0551: the other ten NPCItemDisplay ids go through the same loop (0x00730100 -> 0x004F2640 component slot i).
// CreatureDisplayInfo 16024 -> CreatureDisplayInfoExtra 11015 (human male, baked): no helm, shoulders 52736
// (case 1, 0x004EF840: model 0 on the left point, model 1 on the right) and cape 53263 (case 10, 0x004F21E0).
TEST_CASE("character: NPCItemDisplay shoulders and cape on a baked-body NPC (T-0551)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));

    auto look = lib->creature(16024);
    REQUIRE_MESSAGE(look.has_value(), (look ? "" : look.error()));
    CHECK(look->bakedBody.ends_with("CreatureDisplayExtra-11015.blp"));
    CHECK(look->body.empty());
    REQUIRE(look->attachments.size() == 2);
    CHECK(look->attachments[0].attachment == AttachmentPoint::ShoulderLeft);
    CHECK(look->attachments[0].model.ends_with(R"(LShoulder_Robe_RaidMage_G_01.mdx)"));
    CHECK(look->attachments[1].attachment == AttachmentPoint::ShoulderRight);
    CHECK(look->attachments[1].model.ends_with(R"(RShoulder_Robe_RaidMage_G_01.mdx)"));
    CHECK(look->cape == R"(Item\ObjectComponents\Cape\Cape_Robe_Sunwell_D_02Purple.blp)");
    CHECK(fs.read(look->cape).has_value());
}

namespace {
// Item.dbc rows as LookResolver::virtualEquipment reads them (12340): 25 Worn Shortsword (1H sword, display 1542,
// main hand 21, sheathe 3), 647 a two-handed sword (subclass 8, display 20190, 17, sheathe 1) and 2209 a dagger
// (subclass 15, display 22139, 13, sheathe 3).
void virtualWeapon(ow::world::Equipment& eq, ow::world::EquipmentSlot slot, std::uint32_t display,
                   std::uint8_t inventoryType, std::uint8_t subclass, std::uint8_t sheathe) {
    const auto s = std::to_underlying(slot);
    eq.displayIds[s] = display;
    eq.inventoryTypes[s] = inventoryType;
    eq.itemClasses[s] = 2;
    eq.itemSubclasses[s] = subclass;
    eq.sheatheTypes[s] = sheathe;
}
} // namespace

// orig: 0x00730100 calls Player_RefreshWeaponSlot(0..2) for every creature, with or without a character component;
// 0x0072DBC0 returns first when CreatureModelData flag 0x10 is set. Display 123 is GnollMelee (model flags 0),
// display 161 the Wolf (model 43, flags 0x10).
TEST_CASE("character: a creature's virtual weapons, and the models that take none (T-0551)" *
          doctest::skip(!ow::test::clientDir())) {
    using ow::world::EquipmentSlot;
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));

    ow::world::Equipment sword;
    virtualWeapon(sword, EquipmentSlot::MainHand, 1542, 21, 7, 3);
    auto gnoll = lib->creature(123, sword, 1);
    REQUIRE_MESSAGE(gnoll.has_value(), (gnoll ? "" : gnoll.error()));
    REQUIRE(gnoll->attachments.size() == 1);
    CHECK(gnoll->attachments[0].attachment == AttachmentPoint::HandRight);
    CHECK(gnoll->attachments[0].model.ends_with("Sword_1H_Short_A_02.mdx"));
    // Sheathed (state 0) the sword hangs on sheathe type 3's point instead of the hand.
    auto sheathed = lib->creature(123, sword, 0);
    REQUIRE(sheathed.has_value());
    REQUIRE(sheathed->attachments.size() == 1);
    CHECK(sheathed->attachments[0].attachment != AttachmentPoint::HandRight);

    auto wolf = lib->creature(161, sword, 1);
    REQUIRE(wolf.has_value());
    CHECK(wolf->attachments.empty());

    // A creature is not TYPEMASK_PLAYER, so a two-hander hides its off hand (0x0072DBC0).
    ow::world::Equipment pair;
    virtualWeapon(pair, EquipmentSlot::MainHand, 20190, 17, 8, 1);
    virtualWeapon(pair, EquipmentSlot::OffHand, 22139, 13, 15, 3);
    auto twoHanded = lib->creature(123, pair, 1);
    REQUIRE(twoHanded.has_value());
    REQUIRE(twoHanded->attachments.size() == 1);
    CHECK(twoHanded->attachments[0].model.ends_with("Sword_2H_Claymore_C_01.mdx"));
    pair.player = true;
    auto both = lib->creature(123, pair, 1);
    REQUIRE(both.has_value());
    CHECK(both->attachments.size() == 2);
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

namespace {

using ow::db::schema::Item;

// A character's equipment from real Item.dbc rows: display, inventory type, sheathe type (@28, the fallback of
// VisibleItem_SheatheType 0x00758F50 when the item cache has no record).
Equipment itemsFromDbc(const ow::db::DbcStore<Item>& items,
                       std::initializer_list<std::pair<EquipmentSlot, std::uint32_t>> worn) {
    Equipment e;
    for (const auto& [slot, entry] : worn) {
        const auto row = items.find(entry);
        REQUIRE_MESSAGE(row.has_value(), entry);
        const auto s = std::to_underlying(slot);
        e.displayIds[s] = row->getUInt32(Item::kDisplayInfoId);
        e.inventoryTypes[s] = static_cast<std::uint8_t>(row->getUInt32(Item::kInventoryType));
        e.itemClasses[s] = static_cast<std::uint8_t>(row->getUInt32(Item::kClass));
        e.itemSubclasses[s] = static_cast<std::uint8_t>(row->getUInt32(Item::kSubclass));
        e.sheatheTypes[s] = static_cast<std::uint8_t>(row->getUInt32(Item::kSheatheType));
    }
    return e;
}

struct Hung {
    int point;
    std::string dir; // "Weapon" or "Shield"
};

// The weapons and shields hung on a human male, in the order equipmentModels adds them.
std::vector<Hung> weaponsOf(const CharacterLibrary& lib, const Equipment& e, std::uint8_t sheathState) {
    const auto look = lib.character({.race = 1, .gender = 0}, e, sheathState, std::nullopt);
    REQUIRE_MESSAGE(look.has_value(), (look ? "" : look.error()));
    std::vector<Hung> out;
    for (const auto& item : look->attachments) {
        for (const std::string_view dir : {"Weapon", "Shield"}) {
            if (item.model.starts_with(std::format(R"(Item\ObjectComponents\{}\)", dir))) {
                out.push_back({.point = std::to_underlying(item.attachment), .dir = std::string(dir)});
            }
        }
    }
    return out;
}

} // namespace

// orig: Player_RefreshWeaponSlot 0x0072DBC0 -> CCharacterComponent_WeaponAttachment 0x004EACD0. Sheathed (state 0,
// or melee at state 2) by sheathe type: main-hand branch 1->26, 2->30, 3->32, 4->28; off-hand branch 1->27, 2->31,
// 3->33, 4->28; any other type -> -1, nothing attached. The ranged slot is drawn only at state 2, in hand 1 for
// inventory types 25/26 (`param_7`) and in hand 2 otherwise (0x0072B7F0). Item rows are from Item.dbc (names from
// AzerothCore's item_template): entry, display, inventory type, sheathe type.
// NOLINTBEGIN(readability-trailing-comma) doctest's CHECK expansion of a string comparison
TEST_CASE("character: equipmentModels hides weapons on disarm and behind a two-hander (T-0602)") {
    ow::world::ItemDisplay weapon;
    weapon.models[0] = "Axe_1H_Horde_A_01.mdx";
    ow::world::ItemDisplay twoHand;
    twoHand.models[0] = "Sword_2H_Claymore_A_01.mdx";
    const ow::world::Dressed dressed;
    ow::world::HeldItems held;
    held.mainHand = &weapon;
    held.offHand = &weapon;
    held.sheathState = 1;
    const auto hasAttachment = [](const auto& items, ow::world::AttachmentPoint point) {
        return std::ranges::any_of(items, [&](const auto& item) { return item.attachment == point; });
    };

    constexpr std::uint32_t kDisarmed = 0x00200000;
    constexpr std::uint32_t kDisarmOffhand = 0x00000080;

    SUBCASE("main hand hidden when disarmed and main hand is a weapon (0x0072DBC0/0x00718FC0)") {
        held.unitFlags = kDisarmed;
        held.mainHandClass = 2;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(!hasAttachment(a, ow::world::AttachmentPoint::HandRight));
        CHECK(hasAttachment(a, ow::world::AttachmentPoint::HandLeft));
    }
    SUBCASE("main hand stays when disarmed flag set but main hand is not a weapon class") {
        held.unitFlags = kDisarmed;
        held.mainHandClass = 4;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(hasAttachment(a, ow::world::AttachmentPoint::HandRight));
    }
    SUBCASE("off hand hidden by UNIT_FIELD_FLAGS_2 disarm offhand (0x0072DBC0)") {
        held.unitFlags2 = kDisarmOffhand;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(hasAttachment(a, ow::world::AttachmentPoint::HandRight));
        CHECK(!hasAttachment(a, ow::world::AttachmentPoint::HandLeft));
    }
    SUBCASE("a creature's off hand hidden behind a two-hander main hand (0x0072DBC0)") {
        held.mainHand = &twoHand;
        held.mainHandClass = 2;
        held.mainHandSubclass = 1;
        held.player = false;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(hasAttachment(a, ow::world::AttachmentPoint::HandRight));
        CHECK(!hasAttachment(a, ow::world::AttachmentPoint::HandLeft));
    }
    SUBCASE("a player's off hand remains with a two-hander (TYPEMASK_PLAYER, 0x0072DBC0)") {
        held.mainHand = &twoHand;
        held.mainHandClass = 2;
        held.mainHandSubclass = 8;
        held.player = true;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(hasAttachment(a, ow::world::AttachmentPoint::HandRight));
        CHECK(hasAttachment(a, ow::world::AttachmentPoint::HandLeft));
    }
    SUBCASE("off hand hidden behind a fishing pole (subclass 20, 0x0072DBC0)") {
        held.mainHand = &twoHand;
        held.mainHandClass = 2;
        held.mainHandSubclass = 20;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(!hasAttachment(a, ow::world::AttachmentPoint::HandLeft));
    }
    SUBCASE("off hand hidden when disarmed and only the off-hand slot has a weapon") {
        held.unitFlags = kDisarmed;
        held.mainHandClass = 0;
        held.offHandClass = 2;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(!hasAttachment(a, ow::world::AttachmentPoint::HandLeft));
    }
    SUBCASE("off hand hidden behind an exotic two-hander (subclass 12, 0x0072DBC0)") {
        held.mainHand = &twoHand;
        held.mainHandClass = 2;
        held.mainHandSubclass = 12;
        const auto a = ow::world::equipmentModels(dressed, held, "Hu", 0);
        CHECK(!hasAttachment(a, ow::world::AttachmentPoint::HandLeft));
    }
}

TEST_CASE("character: sheathed weapons hang on the client's points by sheathe type" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));
    const auto table = db.table<Item>();
    REQUIRE(table.has_value());
    const auto& items = table->get();

    // Every point used below exists on the human male, so the client's FUN_008273D0 check passes.
    const auto bytes = fs.read(R"(Character\Human\Male\HumanMale.m2)");
    REQUIRE(bytes.has_value());
    const auto m2 = ow::formats::parseM2(*bytes);
    REQUIRE(m2.has_value());
    for (const std::uint32_t id : {0u, 1u, 2u, 26u, 27u, 28u, 30u, 31u, 32u, 33u}) {
        CHECK_MESSAGE(std::ranges::any_of(m2->attachments, [&](const auto& a) { return a.id == id; }), id);
    }
    const auto points = [](const std::vector<Hung>& hung) {
        std::vector<int> out;
        out.reserve(hung.size());
        for (const auto& h : hung) {
            out.push_back(h.point);
        }
        return out;
    };
    using enum EquipmentSlot;

    SUBCASE("type 1: Battleworn Hammer (2361, display 8690, two-hand, 1) on the back hides the Heavy Copper "
            "Longsword (33791, display 46839, one-hand, 1) in the off hand") {
        const auto e = itemsFromDbc(items, {{MainHand, 2361}, {OffHand, 33791}});
        CHECK(points(weaponsOf(*lib, e, 0)) == std::vector{26});
        CHECK(points(weaponsOf(*lib, e, 1)) == std::vector{1});
    }
    SUBCASE("type 2: Handcrafted Staff (3661, display 18530, 2) hides the Prophetic Cane (6803, display 15430) "
            "in the off hand") {
        const auto e = itemsFromDbc(items, {{MainHand, 3661}, {OffHand, 6803}});
        CHECK(points(weaponsOf(*lib, e, 0)) == std::vector{30});
    }
    SUBCASE("type 3: Worn Shortsword (25, display 1542, 3) and Worn Dagger (2092, display 6442, 3) at the hips") {
        const auto e = itemsFromDbc(items, {{MainHand, 25}, {OffHand, 2092}});
        CHECK(points(weaponsOf(*lib, e, 0)) == std::vector{32, 33});
    }
    SUBCASE("type 4: Worn Wooden Shield (2362, display 18730, shield, 4) on the back, still under Shield") {
        const auto e = itemsFromDbc(items, {{OffHand, 2362}});
        const auto sheathed = weaponsOf(*lib, e, 0);
        REQUIRE(sheathed.size() == 1);
        CHECK(sheathed[0].point == 28);
        CHECK(sheathed[0].dir == "Shield");
        CHECK(points(weaponsOf(*lib, e, 1)) == std::vector{0});
    }
    SUBCASE("types 0 and 7: Blacksmith Hammer (5956, display 8568, 0) and Smoky Torch (2410, display 12312, 7) "
            "vanish when sheathed") {
        const auto e = itemsFromDbc(items, {{MainHand, 5956}, {OffHand, 2410}});
        CHECK(weaponsOf(*lib, e, 0).empty());
        CHECK(points(weaponsOf(*lib, e, 1)) == std::vector{1, 2});
    }
    SUBCASE("state 2: the melee sheathed, Worn Shortbow (2504, display 8106, ranged 15) in hand 2") {
        const auto e = itemsFromDbc(items, {{MainHand, 25}, {OffHand, 2092}, {Ranged, 2504}});
        CHECK(points(weaponsOf(*lib, e, 2)) == std::vector{32, 33, 2});
        CHECK(points(weaponsOf(*lib, e, 1)) == std::vector{1, 2}); // no ranged weapon unless drawn
        CHECK(points(weaponsOf(*lib, e, 0)) == std::vector{32, 33});
    }
    SUBCASE("state 2: Old Blunderbuss (2508, display 6606, ranged right 26) in hand 1") {
        const auto e = itemsFromDbc(items, {{Ranged, 2508}});
        CHECK(points(weaponsOf(*lib, e, 2)) == std::vector{1});
        CHECK(weaponsOf(*lib, e, 1).empty());
    }
    SUBCASE("disarmed main hand hidden; off hand remains, using Item.dbc weapon classes") {
        auto e = itemsFromDbc(items, {{MainHand, 25}, {OffHand, 2092}});
        e.unitFlags = 0x00200000;
        CHECK(points(weaponsOf(*lib, e, 1)) == std::vector{2});
    }
    SUBCASE("off-hand disarm flag hides the off-hand weapon, using Item.dbc") {
        auto e = itemsFromDbc(items, {{MainHand, 25}, {OffHand, 2092}});
        e.unitFlags2 = 0x80;
        CHECK(points(weaponsOf(*lib, e, 1)) == std::vector{1});
    }
    SUBCASE("two-handed Item.dbc row hides an off-hand weapon") {
        const auto e = itemsFromDbc(items, {{MainHand, 2361}, {OffHand, 33791}});
        CHECK(points(weaponsOf(*lib, e, 1)) == std::vector{1});
    }
    SUBCASE("disarm hides an off-hand weapon when the main slot is not a weapon") {
        auto e = itemsFromDbc(items, {{OffHand, 2092}});
        e.unitFlags = 0x00200000;
        CHECK(weaponsOf(*lib, e, 1).empty());
    }
}
// NOLINTEND(readability-trailing-comma)
