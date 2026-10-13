#include "ow/world/character.hpp"
#include "ow/world/equipment.hpp"

#include <doctest/doctest.h>

using namespace ow::world;

namespace {

ItemDisplay item(std::array<std::uint32_t, 3> groups, std::array<std::string, 8> textures = {}) {
    ItemDisplay d;
    d.geosetGroups = groups;
    d.textures = std::move(textures);
    return d;
}

Dressed wearing(std::initializer_list<std::pair<ComponentSlot, const ItemDisplay*>> items) {
    Dressed d{};
    for (const auto& [slot, it] : items) d[static_cast<std::size_t>(slot)] = it;
    return d;
}

} // namespace

TEST_CASE("equipment: equipment slots map to the client's component slots") {
    CHECK(componentSlot(0) == ComponentSlot::Head);
    CHECK(componentSlot(2) == ComponentSlot::Shoulder);
    CHECK(componentSlot(4) == ComponentSlot::Chest);
    CHECK(componentSlot(9) == ComponentSlot::Hands);
    CHECK(componentSlot(14) == ComponentSlot::Cape);
    CHECK(componentSlot(18) == ComponentSlot::Tabard);
    CHECK_FALSE(componentSlot(1).has_value());  // neck
    CHECK_FALSE(componentSlot(10).has_value()); // finger
    CHECK_FALSE(componentSlot(15).has_value()); // main hand: an attachment, not a component
}

TEST_CASE("equipment: gloves, sleeves, boots and the plain kneepads") {
    const auto gloves = item({2, 0, 0});
    const auto chest = item({1, 0, 0}, {"", "ArmLow", "", "Torso"});
    const auto boots = item({3, 0, 0});
    auto g = GeosetSelection::naked();
    applyEquipmentGeosets(
        g, wearing({{ComponentSlot::Hands, &gloves}, {ComponentSlot::Chest, &chest}, {ComponentSlot::Feet, &boots}}));
    CHECK(g.values[4] == 3); // 401 + 2
    CHECK(g.values[8] == 1); // gloves win: the chest's sleeves are not shown
    CHECK(g.values[5] == 4); // 501 + 3
    CHECK(g.values[9] == 1); // 901: the plain kneepads with boots

    // Without gloves the chest's sleeves show.
    g = GeosetSelection::naked();
    applyEquipmentGeosets(g, wearing({{ComponentSlot::Chest, &chest}}));
    CHECK(g.values[8] == 2);
}

TEST_CASE("equipment: a robe hides boots, kneepads and trousers") {
    const auto robe = item({0, 0, 2});
    const auto legs = item({3, 1, 0});
    const auto boots = item({3, 0, 0});
    auto g = GeosetSelection::naked();
    applyEquipmentGeosets(
        g, wearing({{ComponentSlot::Chest, &robe}, {ComponentSlot::Legs, &legs}, {ComponentSlot::Feet, &boots}}));
    CHECK(g.values[13] == 3); // 1301 + 2
    CHECK(g.values[5] == 0);
    CHECK(g.values[9] == 0);
    CHECK(g.values[11] == 0); // a chest robe also skips the trousers
}

TEST_CASE("equipment: trousers, tabard, cape and belt") {
    const auto legs = item({1, 2, 0});
    const auto tabard = item({1, 0, 0});
    const auto cape = item({4, 0, 0});
    const auto belt = item({1, 0, 0});
    auto g = GeosetSelection::naked();
    applyEquipmentGeosets(
        g, wearing({{ComponentSlot::Legs, &legs}, {ComponentSlot::Cape, &cape}, {ComponentSlot::Belt, &belt}}));
    CHECK(g.values[9] == 3);  // 901 + 2 from the legs (no boots)
    CHECK(g.values[11] == 2); // 1101 + 1
    CHECK(g.values[15] == 5); // 1501 + 4
    CHECK(g.values[18] == 2); // 1801 + 1

    // With a tabard, trousers with a small group (< 3) are left out.
    g = GeosetSelection::naked();
    applyEquipmentGeosets(g, wearing({{ComponentSlot::Legs, &legs}, {ComponentSlot::Tabard, &tabard}}));
    CHECK(g.values[12] == 2);
    CHECK(g.values[11] == 1); // the default, not 1101 + 1
}

TEST_CASE("equipment: body texture layers follow the client's table and exceptions") {
    // Region order: ArmUpper, ArmLower, Hand, TorsoUpper, TorsoLower, LegUpper, LegLower, Foot.
    const auto shirt = item({0, 0, 0}, {"ShirtAU", "ShirtAL", "", "ShirtTU"});
    const auto gloves = item({1, 0, 0}, {"", "GloveAL", "GloveHA"});
    const auto chest = item({0, 0, 0}, {"", "ChestAL"});
    const auto layers = equipmentBodyLayers(
        wearing({{ComponentSlot::Shirt, &shirt}, {ComponentSlot::Hands, &gloves}, {ComponentSlot::Chest, &chest}}), 1);

    std::vector<std::string> armLower;
    for (const auto& l : layers)
        if (l.region == BodyRegion::ArmLower) armLower.push_back(l.texture);
    // shirt (0), chest (1), gloves with a geoset group (6 instead of 3): drawn in that order.
    REQUIRE(armLower.size() == 3);
    CHECK(armLower[0] == "Item\\TextureComponents\\ArmLowerTexture\\ShirtAL_U.blp");
    CHECK(armLower[1] == "Item\\TextureComponents\\ArmLowerTexture\\ChestAL_U.blp");
    CHECK(armLower[2] == "Item\\TextureComponents\\ArmLowerTexture\\GloveAL_U.blp");
    // Unisex first, then the gendered file.
    CHECK(layers.front().fallback.ends_with("_F.blp"));
}

TEST_CASE("equipment: the cape texture") {
    ItemDisplay cape;
    cape.modelTexture = "Cape_Basic_01";
    CHECK(capeTexture(wearing({{ComponentSlot::Cape, &cape}})) == "Item\\ObjectComponents\\Cape\\Cape_Basic_01.blp");
    CHECK(capeTexture(Dressed{}).empty());
}
