#include "ow/world/equipment.hpp"

#include "ow/world/character.hpp"

#include <algorithm>

namespace ow::world {

namespace {

constexpr std::size_t slot(ComponentSlot s) { return static_cast<std::size_t>(s); }

// orig: the table at 0x009F6A00 - the layer each component slot's texture takes in each body region
// (ArmUpper .. Foot; the two face regions are never used by items), -1 = none. Higher layers are
// composited later (FUN_004ED6D0). Head and shoulders have no textures; the cape is its own texture.
constexpr std::array<std::array<std::int8_t, 8>, 10> kLayers{{
    {-1, -1, -1, -1, -1, -1, -1, -1}, // head
    {-1, -1, -1, -1, -1, -1, -1, -1}, // shoulder
    {0, 0, -1, 0, 0, -1, -1, -1},     // shirt
    {1, 1, -1, 1, 1, 1, 1, -1},       // chest
    {-1, -1, -1, -1, 5, 2, -1, -1},   // belt
    {-1, -1, -1, -1, -1, 0, 0, -1},   // legs
    {-1, -1, -1, -1, -1, -1, 2, 0},   // feet
    {-1, 2, -1, -1, -1, -1, -1, -1},  // wrist
    {-1, 3, 0, -1, -1, -1, -1, -1},   // hands
    {-1, -1, -1, 4, 4, -1, -1, -1},   // tabard
}};

// Region directory names (0x00AC4680) and gender letters (0x00AC46A0: M, F; unisex U first).
constexpr std::array<const char*, 8> kRegionDirs{"ArmUpperTexture",   "ArmLowerTexture",   "HandTexture",
                                                 "TorsoUpperTexture", "TorsoLowerTexture", "LegUpperTexture",
                                                 "LegLowerTexture",   "FootTexture"};

std::uint16_t value(std::uint32_t group) { return static_cast<std::uint16_t>(1 + group); }

// orig: FUN_004EFFA0 - where the layer table is overridden.
int layerFor(const Dressed& d, std::size_t s, std::size_t region) {
    int layer = kLayers[s][region];
    const ItemDisplay* item = d[s];
    if (region == 1 && item->geosetGroups[0] != 0) { // ArmLower: sleeves/gloves with a geoset draw on top
        if (s == slot(ComponentSlot::Chest))
            layer = 5;
        else if (s == slot(ComponentSlot::Hands))
            layer = 6;
    } else if (region == 6) { // LegLower: robes and boots with a geoset
        const ItemDisplay* chest = d[slot(ComponentSlot::Chest)];
        if (s == slot(ComponentSlot::Chest) && item->geosetGroups[2] != 0)
            layer = 4;
        else if (s == slot(ComponentSlot::Legs) && item->geosetGroups[2] != 0)
            layer = (chest && chest->geosetGroups[2] != 0) ? 3 : 4;
        else if (s == slot(ComponentSlot::Feet) && item->geosetGroups[0] != 0)
            layer = 3;
    }
    return layer;
}

} // namespace

std::optional<ComponentSlot> componentSlot(std::size_t equipmentSlot) {
    switch (equipmentSlot) {
    case 0: return ComponentSlot::Head;
    case 2: return ComponentSlot::Shoulder;
    case 3: return ComponentSlot::Shirt;
    case 4: return ComponentSlot::Chest;
    case 5: return ComponentSlot::Belt;
    case 6: return ComponentSlot::Legs;
    case 7: return ComponentSlot::Feet;
    case 8: return ComponentSlot::Wrist;
    case 9: return ComponentSlot::Hands;
    case 14: return ComponentSlot::Cape;
    case 18: return ComponentSlot::Tabard;
    default: return std::nullopt;
    }
}

void applyEquipmentGeosets(GeosetSelection& g, const Dressed& d) {
    const auto group = [&](ComponentSlot s, std::size_t i) -> std::uint32_t {
        const ItemDisplay* item = d[slot(s)];
        return item ? item->geosetGroups[i] : 0;
    };
    // Gloves (group 4), else the chest's sleeves (group 8).
    if (group(ComponentSlot::Hands, 0) != 0)
        g.values[4] = value(group(ComponentSlot::Hands, 0));
    else if (group(ComponentSlot::Chest, 0) != 0)
        g.values[8] = value(group(ComponentSlot::Chest, 0));
    // The shirt's sleeves only when no other item textures the lower arm (orig: region 1, layers 1..6).
    const bool armCovered =
        std::ranges::any_of(std::array{ComponentSlot::Chest, ComponentSlot::Wrist, ComponentSlot::Hands},
                            [&](ComponentSlot s) { return d[slot(s)] && !d[slot(s)]->textures[1].empty(); });
    if (!armCovered && group(ComponentSlot::Shirt, 0) != 0) g.values[8] = value(group(ComponentSlot::Shirt, 0));

    // A robe (chest, else legs) replaces boots, kneepads and trousers.
    bool chestRobe = false, legsRobe = false, tabard = false;
    const auto robe = [&](std::uint32_t v) {
        g.values[5] = g.values[9] = g.values[11] = 0;
        g.values[13] = value(v);
    };
    if (group(ComponentSlot::Chest, 2) != 0) {
        robe(group(ComponentSlot::Chest, 2));
        chestRobe = true;
    } else if (group(ComponentSlot::Legs, 2) != 0) {
        robe(group(ComponentSlot::Legs, 2));
        legsRobe = true;
    } else {
        if (group(ComponentSlot::Feet, 0) != 0) { // boots, and the plain kneepads
            g.values[5] = value(group(ComponentSlot::Feet, 0));
            g.values[9] = 1;
        } else {
            g.values[9] = value(group(ComponentSlot::Legs, 1)); // kneepads from the legs (1 = plain)
        }
        if (group(ComponentSlot::Tabard, 0) != 0) {
            g.values[12] = value(group(ComponentSlot::Tabard, 0));
            tabard = true;
        }
    }
    if (!chestRobe) {
        if (!tabard && group(ComponentSlot::Shirt, 1) != 0) g.values[10] = value(group(ComponentSlot::Shirt, 1));
        if (const auto pants = group(ComponentSlot::Legs, 0); pants != 0 && !(pants < 3 && tabard)) {
            if (pants >= 3) g.values[13] = 0;
            g.values[11] = value(pants);
        }
    }
    (void)legsRobe; // orig: only feeds component flag 0x40's extra geoset (1202), not RE'd
    if (group(ComponentSlot::Cape, 0) != 0) g.values[15] = value(group(ComponentSlot::Cape, 0));
    if (group(ComponentSlot::Belt, 0) != 0) g.values[18] = value(group(ComponentSlot::Belt, 0));
}

void applyHelmGeosets(GeosetSelection& g, const std::array<std::uint32_t, 7>& masks, std::uint8_t race) {
    const auto hides = [&](std::size_t i) { return race < 32 && (masks[i] & (1u << race)) != 0; };
    if (hides(0)) g.hair = 1; // the bald scalp cap
    constexpr std::array<std::size_t, 6> groups{1, 2, 3, 7, 16, 17};
    for (std::size_t i = 0; i < groups.size(); ++i)
        if (hides(i + 1)) g.values[groups[i]] = 1;
}

std::vector<BodyLayer> equipmentBodyLayers(const Dressed& d, std::uint8_t gender) {
    struct Entry {
        int layer;
        std::size_t region;
        std::string unisex, gendered;
    };
    std::vector<Entry> entries;
    for (std::size_t s = 0; s < kLayers.size(); ++s) {
        if (!d[s]) continue;
        for (std::size_t region = 0; region < kRegionDirs.size(); ++region) {
            const auto& name = d[s]->textures[region];
            const int layer = layerFor(d, s, region);
            if (name.empty() || layer < 0) continue;
            const auto path = [&](char suffix) {
                return std::format("Item\\TextureComponents\\{}\\{}_{}.blp", kRegionDirs[region], name, suffix);
            };
            entries.push_back({layer, region, path('U'), path(gender == 0 ? 'M' : 'F')});
        }
    }
    // Per region the layers are drawn from low to high; regions don't overlap, so one stable sort
    // by layer gives the client's result.
    std::ranges::stable_sort(entries, {}, &Entry::layer);
    std::vector<BodyLayer> layers;
    for (auto& e : entries)
        layers.push_back({std::move(e.unisex), static_cast<BodyRegion>(e.region), std::move(e.gendered)});
    return layers;
}

std::string capeTexture(const Dressed& d) {
    // orig: FUN_004F21E0 - "Item\ObjectComponents\Cape\" + the record's model texture.
    const ItemDisplay* cape = d[slot(ComponentSlot::Cape)];
    if (!cape || cape->modelTextures[0].empty()) return {};
    return "Item\\ObjectComponents\\Cape\\" + cape->modelTextures[0] + ".blp";
}

std::vector<ItemModel> equipmentModels(const Dressed& d, const HeldItems& held, std::string_view racePrefix,
                                       std::uint8_t gender) {
    std::vector<ItemModel> out;
    const auto add = [&](std::uint32_t attachment, std::string_view dir, const std::string& model,
                         const std::string& texture) {
        if (model.empty()) return;
        out.push_back(
            {attachment, std::format("Item\\ObjectComponents\\{}\\{}", dir, model),
             texture.empty() ? std::string() : std::format("Item\\ObjectComponents\\{}\\{}.blp", dir, texture)});
    };
    if (const ItemDisplay* head = d[slot(ComponentSlot::Head)]; head && !head->models[0].empty()) {
        // "<name without extension>_<race prefix><M|F>.mdx" (FUN_004E7800)
        std::string_view name = head->models[0];
        if (const auto dot = name.rfind('.'); dot != std::string_view::npos) name = name.substr(0, dot);
        add(11, "Head", std::format("{}_{}{}.mdx", name, racePrefix, gender == 0 ? 'M' : 'F'), head->modelTextures[0]);
    }
    if (const ItemDisplay* shoulder = d[slot(ComponentSlot::Shoulder)]) {
        add(6, "Shoulder", shoulder->models[0], shoulder->modelTextures[0]);
        add(5, "Shoulder", shoulder->models[1], shoulder->modelTextures[1]);
    }
    if (held.mainHand) add(1, "Weapon", held.mainHand->models[0], held.mainHand->modelTextures[0]);
    if (held.offHand) {
        if (held.offHandIsShield)
            add(0, "Shield", held.offHand->models[0], held.offHand->modelTextures[0]);
        else
            add(2, "Weapon", held.offHand->models[0], held.offHand->modelTextures[0]);
    }
    return out;
}

} // namespace ow::world
